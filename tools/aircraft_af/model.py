# SPDX-License-Identifier: MIT
"""Full-frame S4 dual-scale P3/P4 pure-integer aircraft detector and bit-exact runner."""

from __future__ import annotations

import copy

import numpy as np
import torch
from torch import nn

from q9_ops import (
    IMAGE_H,
    IMAGE_W,
    DSBlock,
    ExpandedResidualBlock,
    add_sat_i64,
    apply_folded,
    audit_model_fixed_point,
    ensure_deployed_copy,
    extract_s4_unshuffle_gpu_q9,
    extract_s4_unshuffle_int,
    fold_cn,
    fold_linear_conv,
    pw,
    q9_add,
    quantized_conv,
    rep_dw,
    up2,
    up2_i64,
)

EXT_BASE_P3 = 32.0
EXT_BASE_P4 = 112.0


def build_sig_q7_lut() -> np.ndarray:
    """129-entry LUT for round(128 * sigmoid(v_q9 / 512))."""
    xs = (np.arange(129, dtype=np.float64) * 32.0 - 2048.0) / 512.0
    vals = np.rint(128.0 / (1.0 + np.exp(-xs))).astype(np.int32)
    return np.clip(vals, 0, 128).astype(np.uint8)


def build_ext_lut(base: float, min_px: int, max_px: int) -> np.ndarray:
    """193-entry LUT for clamp(round(base * exp(v_q9 / 512)), min_px, max_px)."""
    xs = (np.arange(193, dtype=np.float64) * 16.0 - 1536.0) / 512.0
    vals = np.rint(base * np.exp(xs)).astype(np.int32)
    return np.clip(vals, min_px, max_px).astype(np.uint16)


SIG_Q7_LUT = build_sig_q7_lut()
EXT_P3_LUT = build_ext_lut(EXT_BASE_P3, 4, 320)
EXT_P4_LUT = build_ext_lut(EXT_BASE_P4, 24, 383)


def decode_grid_wide_int(out_q9: np.ndarray, stride: int, ext_lut: np.ndarray) -> np.ndarray:
    """Bit-exact C decoder with wide [-0.5, +1.5] cell offset and [1, 382]/[1, 254] center clamp."""
    n, _, gh, gw = out_q9.shape
    scores = out_q9[:, 0].reshape(n, -1)
    best_idx = np.argmax(scores, axis=1)
    gy = best_idx // gw
    gx = best_idx % gw
    ar = np.arange(n)

    sc = out_q9[ar, 0, gy, gx].astype(np.int32)
    dx_v = out_q9[ar, 1, gy, gx].astype(np.int32)
    dy_v = out_q9[ar, 2, gy, gx].astype(np.int32)
    lw_v = out_q9[ar, 3, gy, gx].astype(np.int32)
    lh_v = out_q9[ar, 4, gy, gx].astype(np.int32)

    dx_i = np.clip((dx_v + 2048 + 16) >> 5, 0, 128)
    dy_i = np.clip((dy_v + 2048 + 16) >> 5, 0, 128)
    dx_px = ((2 * stride * SIG_Q7_LUT[dx_i].astype(np.int32) + 64) >> 7) - (stride >> 1)
    dy_px = ((2 * stride * SIG_Q7_LUT[dy_i].astype(np.int32) + 64) >> 7) - (stride >> 1)

    cx = np.clip(stride * gx + dx_px, 1, IMAGE_W - 2)
    cy = np.clip(stride * gy + dy_px, 1, IMAGE_H - 2)

    lw_i = np.clip((lw_v + 1536 + 8) >> 4, 0, 192)
    lh_i = np.clip((lh_v + 1536 + 8) >> 4, 0, 192)
    bw = np.clip(ext_lut[lw_i].astype(np.int32), 4, IMAGE_W - 1)
    bh = np.clip(ext_lut[lh_i].astype(np.int32), 4, IMAGE_H - 1)
    return np.stack([sc, cx, cy, bw, bh], axis=1).astype(np.int32)


def merge_p3_p4_top1(p3_pred: np.ndarray, p4_pred: np.ndarray, p4_off: int = 0) -> np.ndarray:
    """Merge P3 and P4 top-1 predictions (P4 wins strictly if sc_p4 + p4_off > sc_p3)."""
    out = p3_pred.copy()
    p4_sc = p4_pred[:, 0] + int(p4_off)
    take_p4 = p4_sc > p3_pred[:, 0]
    out[take_p4] = p4_pred[take_p4]
    out[take_p4, 0] = p4_sc[take_p4]
    return out


class AircraftS4Dual(nn.Module):
    """24-layer full-frame S4 (96x64x4) dual-scale P3/P4 aircraft detector."""

    def __init__(
        self,
        s4_ch: int = 12,
        p3_ch: int = 24,
        p6_ch: int = 96,
        use_p4_ctx: bool = True,
        deploy: bool = False,
    ):
        super().__init__()
        self.s4_ch = s4_ch
        self.p3_ch = p3_ch
        self.p6_ch = p6_ch
        self.use_p4_ctx = use_p4_ctx
        self.qat = False

        self.stem = pw(4, s4_ch)
        self.s4_dw = rep_dw(s4_ch, stride=1, deploy=deploy)
        self.p3 = DSBlock(s4_ch, p3_ch, stride=2, deploy=deploy)
        self.p4 = DSBlock(p3_ch, 32, stride=2, deploy=deploy)
        self.p4_ctx = ExpandedResidualBlock(32, 48, deploy=deploy) if use_p4_ctx else None
        self.p5_down = DSBlock(32, 48, stride=2, deploy=deploy)
        self.p5_ctx = ExpandedResidualBlock(48, 64, deploy=deploy)
        self.p6_dw = rep_dw(48, stride=2, deploy=deploy)
        self.p6_exp = pw(48, p6_ch)
        self.p6_mid = pw(p6_ch, p6_ch)
        self.p6_prj = pw(p6_ch, 48)

        self.fpn_p5_to_p4 = pw(48, 32)
        self.fpn_p4_smooth = rep_dw(32, stride=1, deploy=deploy)
        self.fpn_p4_to_p3 = pw(32, p3_ch)
        self.fpn_p3_smooth = rep_dw(p3_ch, stride=1, deploy=deploy)

        self.head = nn.Conv2d(p3_ch, 8, kernel_size=1, bias=True)
        nn.init.constant_(self.head.bias, 0.0)
        nn.init.constant_(self.head.bias[0], -4.6)

        self.head_p4 = nn.Conv2d(32, 8, kernel_size=1, bias=True)
        nn.init.constant_(self.head_p4.bias, 0.0)
        nn.init.constant_(self.head_p4.bias[0], -4.6)

    def enable_qat(self, enabled: bool = True) -> None:
        self.qat = enabled
        for m in self.modules():
            if hasattr(m, "qat") and m is not self:
                m.qat = enabled

    def forward(self, x: torch.Tensor):
        s4 = self.s4_dw(self.stem(x))
        p3 = self.p3(s4)
        p4 = self.p4(p3)
        if self.p4_ctx is not None:
            p4 = self.p4_ctx(p4)
        p5 = self.p5_ctx(self.p5_down(p4))
        p6 = self.p6_prj(self.p6_mid(self.p6_exp(self.p6_dw(p5))))
        p5_f = q9_add(p5, up2(p6), self.qat)
        p4_f = self.fpn_p4_smooth(q9_add(p4, up2(self.fpn_p5_to_p4(p5_f)), self.qat))
        p3_f = self.fpn_p3_smooth(q9_add(p3, up2(self.fpn_p4_to_p3(p4_f)), self.qat))
        if self.qat:
            return quantized_conv(p3_f, self.head, None), quantized_conv(p4_f, self.head_p4, None)
        return self.head(p3_f), self.head_p4(p4_f)


def deploy_aircraft_model(model: AircraftS4Dual) -> AircraftS4Dual:
    """Fold all RepDW branches on CPU float64 and assert numerical equivalence (<1e-4)."""
    src_copy = copy.deepcopy(model).cpu().eval()
    src_copy.enable_qat(False)
    dep = AircraftS4Dual(
        s4_ch=model.s4_ch,
        p3_ch=model.p3_ch,
        p6_ch=model.p6_ch,
        use_p4_ctx=model.use_p4_ctx,
        deploy=True,
    ).cpu().eval()
    src = ensure_deployed_copy(src_copy).cpu().eval()
    dep.load_state_dict(src.state_dict(), strict=True)
    x64 = torch.randn(2, 4, 64, 96, dtype=torch.float64)
    with torch.no_grad():
        y_ref = src_copy.double()(x64)
        y_dep = dep.double()(x64)
        max_err = max(
            float((y_ref[0] - y_dep[0]).abs().max().item()),
            float((y_ref[1] - y_dep[1]).abs().max().item()),
        )
        assert max_err < 1e-4, f"CPU float64 RepDW fusion mismatch: {max_err}"
    dep.float()
    return dep


class FixedAircraftRunner:
    """Bit-exact folded int64/int32 Q9 integer runner matching extensions/plugins/aircraft_af/aircraft_model.h."""

    def __init__(self, model: AircraftS4Dual, device: torch.device, p4_off: int = 0):
        self.device = device
        self.p4_off = int(p4_off)
        self.use_p4_ctx = bool(model.use_p4_ctx)
        m = deploy_aircraft_model(model)
        self.deployed = m
        self.audit = audit_model_fixed_point(m)
        assert self.audit["all_safe"], f"Fixed-point overflow audit failed: {self.audit}"

        self.layers = {
            "stem": fold_cn("stem", m.stem, device),
            "s4_dw": fold_cn("s4_dw", m.s4_dw, device),
            "p3.0": fold_cn("p3.0", m.p3[0], device),
            "p3.1": fold_cn("p3.1", m.p3[1], device),
            "p4.0": fold_cn("p4.0", m.p4[0], device),
            "p4.1": fold_cn("p4.1", m.p4[1], device),
            "p5_down.0": fold_cn("p5_down.0", m.p5_down[0], device),
            "p5_down.1": fold_cn("p5_down.1", m.p5_down[1], device),
            "p5_ctx.depth": fold_cn("p5_ctx.depth", m.p5_ctx.depth, device),
            "p5_ctx.expand": fold_cn("p5_ctx.expand", m.p5_ctx.expand, device),
            "p5_ctx.project": fold_cn("p5_ctx.project", m.p5_ctx.project, device),
            "p6_dw": fold_cn("p6_dw", m.p6_dw, device),
            "p6_exp": fold_cn("p6_exp", m.p6_exp, device),
            "p6_mid": fold_cn("p6_mid", m.p6_mid, device),
            "p6_prj": fold_cn("p6_prj", m.p6_prj, device),
            "fpn_p5_to_p4": fold_cn("fpn_p5_to_p4", m.fpn_p5_to_p4, device),
            "fpn_p4_smooth": fold_cn("fpn_p4_smooth", m.fpn_p4_smooth, device),
            "fpn_p4_to_p3": fold_cn("fpn_p4_to_p3", m.fpn_p4_to_p3, device),
            "fpn_p3_smooth": fold_cn("fpn_p3_smooth", m.fpn_p3_smooth, device),
            "head": fold_linear_conv("head", m.head, device),
            "head_p4": fold_linear_conv("head_p4", m.head_p4, device),
        }
        if self.use_p4_ctx:
            self.layers["p4_ctx.depth"] = fold_cn("p4_ctx.depth", m.p4_ctx.depth, device)
            self.layers["p4_ctx.expand"] = fold_cn("p4_ctx.expand", m.p4_ctx.expand, device)
            self.layers["p4_ctx.project"] = fold_cn("p4_ctx.project", m.p4_ctx.project, device)

    @torch.no_grad()
    def forward_batch_q9(self, x_q9: np.ndarray):
        x = torch.from_numpy(x_q9.astype(np.int64)).to(self.device)
        L = self.layers
        s = apply_folded(apply_folded(x, L["stem"]), L["s4_dw"])
        p3 = apply_folded(apply_folded(s, L["p3.0"]), L["p3.1"])
        p4 = apply_folded(apply_folded(p3, L["p4.0"]), L["p4.1"])
        if self.use_p4_ctx:
            p4_r = apply_folded(
                apply_folded(apply_folded(p4, L["p4_ctx.depth"]), L["p4_ctx.expand"]),
                L["p4_ctx.project"],
            )
            p4 = add_sat_i64(p4, p4_r)
        p5_d = apply_folded(apply_folded(p4, L["p5_down.0"]), L["p5_down.1"])
        p5_r = apply_folded(
            apply_folded(apply_folded(p5_d, L["p5_ctx.depth"]), L["p5_ctx.expand"]),
            L["p5_ctx.project"],
        )
        p5 = add_sat_i64(p5_d, p5_r)
        p6 = apply_folded(
            apply_folded(apply_folded(apply_folded(p5, L["p6_dw"]), L["p6_exp"]), L["p6_mid"]),
            L["p6_prj"],
        )
        p5_f = add_sat_i64(p5, up2_i64(p6))
        p4_f = apply_folded(add_sat_i64(p4, up2_i64(apply_folded(p5_f, L["fpn_p5_to_p4"]))), L["fpn_p4_smooth"])
        p3_f = apply_folded(add_sat_i64(p3, up2_i64(apply_folded(p4_f, L["fpn_p4_to_p3"]))), L["fpn_p3_smooth"])
        out_p3 = apply_folded(p3_f, L["head"]).to(torch.int32).cpu().numpy()
        out_p4 = apply_folded(p4_f, L["head_p4"]).to(torch.int32).cpu().numpy()
        return out_p3, out_p4

    def infer_top1_parts(self, frames_u8: np.ndarray, batch_size: int = 128):
        n = len(frames_u8)
        p3_out = np.empty((n, 5), dtype=np.int32)
        p4_out = np.empty((n, 5), dtype=np.int32)
        for i in range(0, n, batch_size):
            batch = np.asarray(frames_u8[i : i + batch_size], dtype=np.uint8)
            l3, l4 = self.forward_batch_q9(extract_s4_unshuffle_int(batch))
            p3_out[i : i + len(batch)] = decode_grid_wide_int(l3, 8, EXT_P3_LUT)
            p4_out[i : i + len(batch)] = decode_grid_wide_int(l4, 16, EXT_P4_LUT)
        return p3_out, p4_out

    def infer_top1(self, frames_u8: np.ndarray, batch_size: int = 128) -> np.ndarray:
        p3_o, p4_o = self.infer_top1_parts(frames_u8, batch_size=batch_size)
        return merge_p3_p4_top1(p3_o, p4_o, self.p4_off)


def count_params_and_macs(model: AircraftS4Dual) -> tuple[int, int]:
    dep = deploy_aircraft_model(model)
    params = sum(p.numel() for p in dep.parameters())
    macs = 0
    hooks = []

    def _hook(m, _inp, out):
        nonlocal macs
        if isinstance(m, nn.Conv2d):
            oh, ow = out.shape[2], out.shape[3]
            kh, kw = m.kernel_size
            macs += oh * ow * m.out_channels * (m.in_channels // m.groups) * kh * kw

    for m in dep.modules():
        if isinstance(m, nn.Conv2d):
            hooks.append(m.register_forward_hook(_hook))
    with torch.no_grad():
        dep(torch.zeros(1, 4, 64, 96))
    for h in hooks:
        h.remove()
    return int(params), int(macs)


def extract_features_gpu(frames_u8: torch.Tensor) -> torch.Tensor:
    return extract_s4_unshuffle_gpu_q9(frames_u8)
