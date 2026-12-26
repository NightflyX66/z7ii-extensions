# SPDX-License-Identifier: MIT
"""Pure-integer Q9 fixed-point building blocks, RepDW folding, and C header packing.

Matches the Z 7II dual-EXPEED 6 (no-NEON ARMv7 integer SIMD) convolution contract in
extensions/plugins/bird_af/bird_twostage_conv.h:
  - Activations: int16 Q9 (ReLU [0, 8191] via usat #13; linear [-8192, 8191] via ssat #14).
  - Weights: int16 with per-layer shift in [4..12] (target >= 11), max(|w|) <= 32767,
    and 32-bit accumulator worst-case bound < INT32_MAX - (scale >> 1).
  - Pointwise 1x1 layers: 4-aligned channels packed as (out/4, in/2, 4, 2) for smlad.
  - Depthwise 3x3 layers: even channels <= 48 packed as (9, ch).
"""

from __future__ import annotations

import copy
from dataclasses import asdict, dataclass
from typing import Any

import numpy as np
import torch
from torch import nn
from torch.nn import functional as F

IMAGE_W, IMAGE_H = 384, 256
S8_W, S8_H = 48, 32

Q9_SCALE = 512
RELU_MAX_INT = 8191
OUT_MIN_INT = -8192
OUT_MAX_INT = 8191
MAX_DW_CHANNELS = 48
INT16_MAX = 32767
INT32_LIMIT = 1 << 31


# ---------------------------------------------------------------------------
# Feature Extractors (Bit-Exact to Firmware C/ARM)
# ---------------------------------------------------------------------------
def extract_s8_features_int(frames_u8: np.ndarray) -> np.ndarray:
    """Bit-exact 8-channel S8 (48x32 x 8ch) Q9 integer features matching C/ARM."""
    n = frames_u8.shape[0]
    cells = frames_u8.reshape(n, S8_H, 2, 4, S8_W, 2, 4)
    q_sum = cells.sum(axis=(3, 6), dtype=np.int32)
    means = (q_sum >> 2) - 512
    means = means.transpose(0, 2, 4, 1, 3).reshape(n, 4, S8_H, S8_W)
    q0, q1, q2, q3 = means[:, 0], means[:, 1], means[:, 2], means[:, 3]
    hi = cells.max(axis=(2, 3, 5, 6)).astype(np.int32)
    lo = cells.min(axis=(2, 3, 5, 6)).astype(np.int32)
    ch4 = 4 * (hi - lo)
    ch5 = np.clip(((q1 + q3) - (q0 + q2)) >> 1, -512, 511)
    ch6 = np.clip(((q2 + q3) - (q0 + q1)) >> 1, -512, 511)
    ch7 = np.clip(((q0 + q1 + q2 + q3) >> 2) + 512 - 4 * lo, 0, 1020)
    return np.stack([q0, q1, q2, q3, ch4, ch5, ch6, ch7], axis=1).astype(np.int32)


# ---------------------------------------------------------------------------
# STE-QAT Primitives & Network Building Blocks
# ---------------------------------------------------------------------------
def _round_ste(value: torch.Tensor, scale: float, round_fn, low: int, high: int) -> torch.Tensor:
    fixed = round_fn(value * scale).clamp(low, high) / scale
    return value + (fixed - value).detach()


def _select_shift_tensor(weight: torch.Tensor, bias: torch.Tensor) -> int:
    w_abs = weight.detach().abs()
    w_max = float(w_abs.max().item())
    b_abs = bias.detach().abs()
    for shift in range(12, 3, -1):
        scale = 1 << shift
        if round(w_max * scale) > INT16_MAX:
            continue
        w_q = torch.round(w_abs * scale).flatten(1).sum(1)
        b_q = torch.round(b_abs * (scale * Q9_SCALE))
        worst = float((w_q * 8192 + b_q).max().item())
        if worst < INT32_LIMIT - (scale >> 1):
            return shift
    raise ValueError(f"No safe weight_shift in [4..12] (max|w|={w_max:.4f})")


def quantized_conv(x: torch.Tensor, layer: nn.Conv2d, bn: nn.BatchNorm2d | None = None) -> torch.Tensor:
    """STE-QAT convolution matching integer rounding and saturation."""
    weight = layer.weight
    if layer.bias is not None:
        bias = layer.bias
    elif bn is not None:
        bias = torch.zeros_like(bn.running_mean)
    else:
        bias = torch.zeros(layer.out_channels, device=weight.device, dtype=weight.dtype)

    if bn is not None:
        scale_bn = bn.weight * torch.rsqrt(bn.running_var + bn.eps)
        weight = weight * scale_bn[:, None, None, None]
        bias = (bias - bn.running_mean) * scale_bn + bn.bias

    with torch.no_grad():
        shift = _select_shift_tensor(weight, bias)
        scale = float(1 << shift)

    w_q = _round_ste(weight, scale, torch.round, -INT16_MAX, INT16_MAX)
    b_q = _round_ste(bias, scale * Q9_SCALE, torch.round, -INT32_LIMIT, INT32_LIMIT - 1)
    low = 0 if bn is not None else OUT_MIN_INT
    result = F.conv2d(x, w_q, b_q, layer.stride, layer.padding, groups=layer.groups)
    result = result.clamp(low / Q9_SCALE, RELU_MAX_INT / Q9_SCALE)
    return _round_ste(result + 0.5 / Q9_SCALE, Q9_SCALE, torch.floor, low, RELU_MAX_INT)


def q9_add(a: torch.Tensor, b: torch.Tensor, qat: bool) -> torch.Tensor:
    out = a + b
    return out.clamp(0.0, RELU_MAX_INT / Q9_SCALE) if qat else out


def up2(x: torch.Tensor) -> torch.Tensor:
    return F.interpolate(x, scale_factor=2, mode="nearest")


class ConvNorm(nn.Sequential):
    """Foldable Conv2d + BatchNorm2d + ReLU with STE-QAT toggle."""

    qat: bool = False

    def __init__(self, cin: int, cout: int, kernel: int = 1, stride: int = 1, groups: int = 1):
        if groups > 1:
            assert groups == cin == cout and kernel == 3
            assert cin <= MAX_DW_CHANNELS and cin % 2 == 0
        else:
            assert kernel == 1 and cout % 4 == 0
        super().__init__(
            nn.Conv2d(cin, cout, kernel, stride, kernel // 2, groups=groups, bias=False),
            nn.BatchNorm2d(cout),
            nn.ReLU(),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        if self.qat:
            return quantized_conv(x, self[0], self[1])
        return super().forward(x)


class RepDWConvBNReLU(nn.Module):
    """Multi-branch depthwise 3x3 block that fuses losslessly into a single ConvNorm."""

    def __init__(self, channels: int, stride: int = 1):
        super().__init__()
        assert channels <= MAX_DW_CHANNELS and channels % 2 == 0
        self.channels = channels
        self.stride = stride
        self.rbr_3x3 = nn.Sequential(
            nn.Conv2d(channels, channels, 3, stride, 1, groups=channels, bias=False),
            nn.BatchNorm2d(channels),
        )
        if stride == 1:
            self.rbr_1x1: nn.Sequential | None = nn.Sequential(
                nn.Conv2d(channels, channels, 1, 1, 0, groups=channels, bias=False),
                nn.BatchNorm2d(channels),
            )
            self.rbr_id: nn.BatchNorm2d | None = nn.BatchNorm2d(channels)
        else:
            self.rbr_1x1 = None
            self.rbr_id = None
        self.act = nn.ReLU()

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        y = self.rbr_3x3(x)
        if self.rbr_1x1 is not None:
            y = y + self.rbr_1x1(x)
        if self.rbr_id is not None:
            y = y + self.rbr_id(x)
        return self.act(y)

    @staticmethod
    def _fuse_branch(weight_f64: np.ndarray, bn: nn.BatchNorm2d) -> tuple[np.ndarray, np.ndarray]:
        gamma = bn.weight.detach().cpu().numpy().astype(np.float64)
        beta = bn.bias.detach().cpu().numpy().astype(np.float64)
        mean = bn.running_mean.detach().cpu().numpy().astype(np.float64)
        var = bn.running_var.detach().cpu().numpy().astype(np.float64)
        scale = gamma / np.sqrt(var + bn.eps)
        return weight_f64 * scale[:, None, None, None], beta - mean * scale

    def to_deployed_convnorm(self) -> ConvNorm:
        device = self.rbr_3x3[0].weight.device
        dtype = self.rbr_3x3[0].weight.dtype
        w3 = self.rbr_3x3[0].weight.detach().cpu().numpy().astype(np.float64)
        w_tot, b_tot = self._fuse_branch(w3, self.rbr_3x3[1])

        if self.rbr_1x1 is not None:
            w1 = self.rbr_1x1[0].weight.detach().cpu().numpy().astype(np.float64)
            w1_pad = np.zeros_like(w_tot)
            w1_pad[:, :, 1, 1] = w1[:, :, 0, 0]
            w1_f, b1_f = self._fuse_branch(w1_pad, self.rbr_1x1[1])
            w_tot = w_tot + w1_f
            b_tot = b_tot + b1_f

        if self.rbr_id is not None:
            wid = np.zeros_like(w_tot)
            wid[:, :, 1, 1] = 1.0
            wid_f, bid_f = self._fuse_branch(wid, self.rbr_id)
            w_tot = w_tot + wid_f
            b_tot = b_tot + bid_f

        cn = ConvNorm(self.channels, self.channels, kernel=3, stride=self.stride, groups=self.channels)
        cn = cn.to(device=device, dtype=dtype)
        with torch.no_grad():
            cn[0].weight.copy_(torch.from_numpy(w_tot.astype(np.float32)).to(device=device, dtype=dtype))
            cn[1].running_mean.zero_()
            cn[1].running_var.fill_(1.0 - cn[1].eps)
            cn[1].weight.fill_(1.0)
            cn[1].bias.copy_(torch.from_numpy(b_tot.astype(np.float32)).to(device=device, dtype=dtype))
            cn[1].num_batches_tracked.copy_(self.rbr_3x3[1].num_batches_tracked)
        cn.eval()
        return cn


def deploy_rep_blocks(model: nn.Module) -> nn.Module:
    for name, child in list(model.named_children()):
        if isinstance(child, RepDWConvBNReLU):
            setattr(model, name, child.to_deployed_convnorm())
        else:
            deploy_rep_blocks(child)
    return model


def has_rep_blocks(model: nn.Module) -> bool:
    return any(isinstance(m, RepDWConvBNReLU) for m in model.modules())


def ensure_deployed_copy(model: nn.Module) -> nn.Module:
    if has_rep_blocks(model):
        return deploy_rep_blocks(copy.deepcopy(model).eval()).eval()
    return model


def pw(cin: int, cout: int) -> ConvNorm:
    return ConvNorm(cin, cout, kernel=1, stride=1, groups=1)


def rep_dw(ch: int, stride: int = 1, deploy: bool = False) -> nn.Module:
    return ConvNorm(ch, ch, kernel=3, stride=stride, groups=ch) if deploy else RepDWConvBNReLU(ch, stride=stride)


class DSBlock(nn.Sequential):
    def __init__(self, cin: int, cout: int, stride: int = 1, deploy: bool = False):
        super().__init__(rep_dw(cin, stride=stride, deploy=deploy), pw(cin, cout))


class ExpandedResidualBlock(nn.Module):
    def __init__(self, ch: int, expand: int, deploy: bool = False):
        super().__init__()
        self.qat = False
        self.depth = rep_dw(ch, stride=1, deploy=deploy)
        self.expand = pw(ch, expand)
        self.project = pw(expand, ch)

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return q9_add(x, self.project(self.expand(self.depth(x))), self.qat)


def shift_safe_folded_weight_reg(model: nn.Module, max_abs_target: float = 12.5) -> torch.Tensor:
    """Soft hinge penalty on deployed BN-folded weights to prevent weight_shift < 11."""
    reg = next(model.parameters()).new_tensor(0.0)
    seen_convs: set[int] = set()
    for mod in model.modules():
        if isinstance(mod, ConvNorm):
            c, bn = mod[0], mod[1]
            seen_convs.add(id(c))
            scale = bn.weight * torch.rsqrt(bn.running_var.detach() + bn.eps)
            wf = c.weight * scale[:, None, None, None]
            reg = reg + F.relu(wf.abs() - max_abs_target).pow(2).sum()
        elif isinstance(mod, RepDWConvBNReLU):
            c3, b3 = mod.rbr_3x3[0], mod.rbr_3x3[1]
            seen_convs.add(id(c3))
            s3 = b3.weight * torch.rsqrt(b3.running_var.detach() + b3.eps)
            wf = c3.weight * s3[:, None, None, None]
            if mod.rbr_1x1 is not None:
                c1, b1 = mod.rbr_1x1[0], mod.rbr_1x1[1]
                seen_convs.add(id(c1))
                s1 = b1.weight * torch.rsqrt(b1.running_var.detach() + b1.eps)
                wf = wf + F.pad(c1.weight * s1[:, None, None, None], (1, 1, 1, 1))
            if mod.rbr_id is not None:
                bi = mod.rbr_id
                si = bi.weight * torch.rsqrt(bi.running_var.detach() + bi.eps)
                wid = torch.zeros_like(wf)
                wid[:, 0, 1, 1] = si
                wf = wf + wid
            reg = reg + F.relu(wf.abs() - max_abs_target).pow(2).sum()
    for mod in model.modules():
        if isinstance(mod, nn.Conv2d) and id(mod) not in seen_convs:
            reg = reg + F.relu(mod.weight.abs() - max_abs_target).pow(2).sum()
    return reg


@torch.no_grad()
def update_ema(ema: nn.Module, model: nn.Module, decay: float) -> None:
    """Smooth EMA update for both parameters and floating-point BN buffers."""
    for pe, pm in zip(ema.parameters(), model.parameters()):
        pe.lerp_(pm, 1.0 - decay)
    for be, bm in zip(ema.buffers(), model.buffers()):
        if be.is_floating_point():
            be.lerp_(bm, 1.0 - decay)
        else:
            be.copy_(bm)


# ---------------------------------------------------------------------------
# Fixed-Point Folding, Overflow Audit, Bit-Exact Simulation & C Header Packing
# ---------------------------------------------------------------------------
@dataclass
class FixedLayerSpec:
    name: str
    in_channels: int
    out_channels: int
    kernel: int
    stride: int
    depthwise: bool
    relu: bool
    weight_shift: int
    max_abs_w: int
    max_acc_bound: int
    acc_utilization_pct: float
    logical_weights: int
    packed_weight_bytes: int
    bias_bytes: int


def fold_conv_bn_to_fixed(
    name: str, conv: nn.Conv2d, bn: nn.BatchNorm2d | None
) -> tuple[FixedLayerSpec, np.ndarray, np.ndarray, np.ndarray]:
    taps = conv.weight.detach().cpu().numpy().astype(np.float64)
    offset = (
        np.zeros(conv.out_channels, dtype=np.float64)
        if conv.bias is None
        else conv.bias.detach().cpu().numpy().astype(np.float64)
    )
    if bn is not None:
        scale = bn.weight.detach().cpu().numpy().astype(np.float64) / np.sqrt(
            bn.running_var.detach().cpu().numpy().astype(np.float64) + bn.eps
        )
        taps = taps * scale[:, None, None, None]
        offset = (offset - bn.running_mean.detach().cpu().numpy().astype(np.float64)) * scale + (
            bn.bias.detach().cpu().numpy().astype(np.float64)
        )

    chosen_shift = None
    w_q = b_q = None
    max_acc = limit = 0
    for shift in range(12, 3, -1):
        scale_q = 1 << shift
        w_try = np.rint(taps * scale_q).astype(np.int64)
        b_try = np.rint(offset * (scale_q * Q9_SCALE)).astype(np.int64)
        bound = np.abs(w_try).reshape(len(b_try), -1).sum(axis=1) * 8192 + np.abs(b_try)
        cur_limit = INT32_LIMIT - (scale_q >> 1)
        if int(np.abs(w_try).max()) <= INT16_MAX and int(bound.max()) < cur_limit:
            chosen_shift = shift
            w_q, b_q = w_try, b_try
            max_acc, limit = int(bound.max()), cur_limit
            break

    if chosen_shift is None or w_q is None or b_q is None:
        raise ValueError(f"Overflow: no safe weight_shift in [4..12] for layer {name}")

    depthwise = conv.groups > 1
    k = conv.kernel_size[0]
    if depthwise:
        assert k == 3 and conv.in_channels == conv.out_channels <= MAX_DW_CHANNELS
        packed = w_q.reshape(conv.out_channels, 9).T.astype(np.int16)
    else:
        assert k == 1
        mat = w_q.reshape(conv.out_channels, conv.in_channels)
        pad_out = (-mat.shape[0]) % 4
        pad_in = (-mat.shape[1]) % 4
        if pad_out or pad_in:
            mat = np.pad(mat, ((0, pad_out), (0, pad_in)))
        packed = mat.reshape(mat.shape[0] // 4, 4, mat.shape[1] // 2, 2).transpose(0, 2, 1, 3).astype(np.int16)

    spec = FixedLayerSpec(
        name=name,
        in_channels=conv.in_channels,
        out_channels=conv.out_channels,
        kernel=k,
        stride=conv.stride[0],
        depthwise=depthwise,
        relu=bn is not None,
        weight_shift=chosen_shift,
        max_abs_w=int(np.abs(w_q).max()),
        max_acc_bound=max_acc,
        acc_utilization_pct=round(100.0 * max_acc / limit, 4),
        logical_weights=int(w_q.size),
        packed_weight_bytes=int(packed.nbytes),
        bias_bytes=int(b_q.astype(np.int32).nbytes),
    )
    return spec, w_q.astype(np.int16), packed, b_q.astype(np.int32)


def audit_model_fixed_point(model: nn.Module) -> dict[str, Any]:
    m = ensure_deployed_copy(model)
    layers: list[FixedLayerSpec] = []
    seen_convs: set[int] = set()
    for name, mod in m.named_modules():
        if isinstance(mod, ConvNorm):
            spec, _, _, _ = fold_conv_bn_to_fixed(name, mod[0], mod[1])
            layers.append(spec)
            seen_convs.add(id(mod[0]))
    for name, mod in m.named_modules():
        if isinstance(mod, nn.Conv2d) and id(mod) not in seen_convs:
            spec, _, _, _ = fold_conv_bn_to_fixed(name, mod, None)
            layers.append(spec)
            seen_convs.add(id(mod))
    return {
        "num_layers": len(layers),
        "all_safe": all(
            l.max_abs_w <= INT16_MAX
            and l.acc_utilization_pct < 100.0
            and (not l.depthwise or l.in_channels <= MAX_DW_CHANNELS)
            for l in layers
        ),
        "min_weight_shift": min(l.weight_shift for l in layers),
        "max_abs_w": max(l.max_abs_w for l in layers),
        "max_acc_utilization_pct": max(l.acc_utilization_pct for l in layers),
        "folded_params": sum(l.logical_weights + l.out_channels for l in layers),
        "pytorch_params": sum(p.numel() for p in m.parameters()),
        "weight_bytes": sum(l.packed_weight_bytes for l in layers),
        "bias_bytes": sum(l.bias_bytes for l in layers),
        "payload_bytes": sum(l.packed_weight_bytes + l.bias_bytes for l in layers),
        "layers": [asdict(l) for l in layers],
    }


@dataclass
class FoldedLayer:
    w_f64: torch.Tensor
    b_f64: torch.Tensor
    stride: int
    padding: int
    groups: int
    shift: int
    relu: bool


def fold_cn(name: str, cn: ConvNorm, device: torch.device) -> FoldedLayer:
    spec, w_q, _, b_q = fold_conv_bn_to_fixed(name, cn[0], cn[1])
    return FoldedLayer(
        w_f64=torch.from_numpy(w_q.astype(np.float64)).to(device),
        b_f64=torch.from_numpy(b_q.astype(np.float64)).to(device),
        stride=spec.stride,
        padding=spec.kernel // 2,
        groups=cn[0].groups,
        shift=spec.weight_shift,
        relu=True,
    )


def fold_linear_conv(name: str, conv: nn.Conv2d, device: torch.device) -> FoldedLayer:
    spec, w_q, _, b_q = fold_conv_bn_to_fixed(name, conv, None)
    return FoldedLayer(
        w_f64=torch.from_numpy(w_q.astype(np.float64)).to(device),
        b_f64=torch.from_numpy(b_q.astype(np.float64)).to(device),
        stride=spec.stride,
        padding=spec.kernel // 2,
        groups=conv.groups,
        shift=spec.weight_shift,
        relu=False,
    )


def apply_folded(x_i64: torch.Tensor, layer: FoldedLayer) -> torch.Tensor:
    acc = F.conv2d(
        x_i64.to(torch.float64),
        layer.w_f64,
        layer.b_f64,
        stride=layer.stride,
        padding=layer.padding,
        groups=layer.groups,
    )
    acc_i64 = torch.round(acc).to(torch.int64)
    shifted = (acc_i64 + (1 << (layer.shift - 1))) >> layer.shift
    low = 0 if layer.relu else OUT_MIN_INT
    return shifted.clamp_(low, RELU_MAX_INT)


def up2_i64(x: torch.Tensor) -> torch.Tensor:
    return x.repeat_interleave(2, dim=2).repeat_interleave(2, dim=3)


def add_sat_i64(a: torch.Tensor, b: torch.Tensor) -> torch.Tensor:
    return (a + b).clamp_(0, RELU_MAX_INT)
