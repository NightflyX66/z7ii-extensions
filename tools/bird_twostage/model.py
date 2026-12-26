# SPDX-License-Identifier: MIT
"""Two-stage pure-integer Q9 Bird AF models (Stage 1 19L 8ch S8 + Stage 2 15L 48x48)."""

from __future__ import annotations

import copy

import numpy as np
import torch
from torch import nn
from torch.nn import functional as F

from q9_ops import (
    IMAGE_H,
    IMAGE_W,
    S8_H,
    S8_W,
    ConvNorm,
    DSBlock,
    ExpandedResidualBlock,
    add_sat_i64,
    apply_folded,
    audit_model_fixed_point,
    ensure_deployed_copy,
    extract_s8_features_int,
    fold_cn,
    fold_linear_conv,
    pw,
    q9_add,
    quantized_conv,
    rep_dw,
    up2,
    up2_i64,
)

ROI_SIZE = 48
S2_GRID = 24
_ROI_LUT_IDX = np.arange(ROI_SIZE, dtype=np.int64)
_EXTENT_LUT = np.array(
    [1, 1, 2, 2, 3, 4, 5, 6, 8, 10, 13, 17, 22, 28, 36, 46, 59, 76, 97, 125, 161, 206, 265, 340, 437],
    dtype=np.int32,
)


def extract_s8_features_gpu_q9(frames_u8: torch.Tensor) -> torch.Tensor:
    """Bit-exact GPU version of extract_s8_features_int returning (B, 8, 32, 48) in Q9 units (/512)."""
    x = frames_u8.to(torch.int32)
    b = x.shape[0]
    g = x.view(b, S8_H, 2, 4, S8_W, 2, 4)
    qsum = g.sum(dim=(3, 6)).permute(0, 1, 3, 2, 4)
    q0 = (qsum[..., 0, 0] >> 2) - 512
    q1 = (qsum[..., 0, 1] >> 2) - 512
    q2 = (qsum[..., 1, 0] >> 2) - 512
    q3 = (qsum[..., 1, 1] >> 2) - 512
    blk = x.view(b, S8_H, 8, S8_W, 8)
    lo = blk.amin(dim=(2, 4))
    hi = blk.amax(dim=(2, 4))
    c4 = 4 * (hi - lo)
    c5 = (((q1 + q3) - (q0 + q2)) >> 1).clamp(-512, 511)
    c6 = (((q2 + q3) - (q0 + q1)) >> 1).clamp(-512, 511)
    c7 = (((q0 + q1 + q2 + q3) >> 2) + 512 - 4 * lo).clamp(0, 1020)
    return torch.stack([q0, q1, q2, q3, c4, c5, c6, c7], dim=1).to(torch.float32) * (1.0 / 512.0)


def bird_extent_int(log_size_q9: np.ndarray) -> np.ndarray:
    at = np.clip(log_size_q9.astype(np.int32) + 1024, 0, 3072)
    i = at >> 7
    r = at & 127
    hi = np.minimum(i + 1, len(_EXTENT_LUT) - 1)
    val = (_EXTENT_LUT[i] * (128 - r) + _EXTENT_LUT[hi] * r + 64) >> 7
    return np.where(r != 0, val, _EXTENT_LUT[i]).astype(np.int32)


def crop_roi_48_int(frame_u8: np.ndarray, center_x: float, center_y: float, side: int):
    """Zero-division integer 48x48 grayscale ROI crop matching bird_twostage_infer.h."""
    s = int(np.clip(int(round(side)), 16, min(IMAGE_W, IMAGE_H)))
    left = int(np.clip(int(round(center_x)) - s // 2, 0, IMAGE_W - s))
    top = int(np.clip(int(round(center_y)) - s // 2, 0, IMAGE_H - s))
    off = ((2 * _ROI_LUT_IDX + 1) * s * 683) >> 16
    return frame_u8[np.ix_(top + off, left + off)], left, top, s


def _dw_single(ch: int, stride: int = 1) -> ConvNorm:
    return ConvNorm(ch, ch, kernel=3, stride=stride, groups=ch)


class _DSBlockSingle(nn.Sequential):
    def __init__(self, cin: int, cout: int, stride: int = 1):
        super().__init__(_dw_single(cin, stride), pw(cin, cout))


class _ExpandedResidualSingle(nn.Module):
    def __init__(self, ch: int, expand: int):
        super().__init__()
        self.qat = False
        self.depth = _dw_single(ch, stride=1)
        self.expand = pw(ch, expand)
        self.project = pw(expand, ch)

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return q9_add(x, self.project(self.expand(self.depth(x))), self.qat)


class BirdStage1(nn.Module):
    """19-layer pure-integer 8ch S8 Stage 1 bird detector (P3=20 + fpn_p3_smooth + P6=96).

    Output (B, 12, 32, 48):
      [0..4]  body  (score, dx, dy, log_w, log_h)
      [5..8]  head  (score, dx, dy, log_side)
      [9..11] small (score, dx, dy)
    """

    def __init__(self, deploy: bool = False):
        super().__init__()
        self.qat = False
        self.stem = pw(8, 8)
        self.p3 = DSBlock(8, 20, stride=1, deploy=deploy)
        self.p4 = DSBlock(20, 32, stride=2, deploy=deploy)
        self.p5_down = DSBlock(32, 48, stride=2, deploy=deploy)
        self.p5_ctx = ExpandedResidualBlock(48, 64, deploy=deploy)
        self.p6_dw = rep_dw(48, stride=2, deploy=deploy)
        self.p6_exp = pw(48, 96)
        self.p6_mid = pw(96, 96)
        self.p6_prj = pw(96, 48)
        self.fpn_p5_to_p4 = pw(48, 32)
        self.fpn_p4_smooth = rep_dw(32, stride=1, deploy=deploy)
        self.fpn_p4_to_p3 = pw(32, 20)
        self.fpn_p3_smooth = rep_dw(20, stride=1, deploy=deploy)
        self.head = nn.Conv2d(20, 12, kernel_size=1, bias=True)
        nn.init.constant_(self.head.bias, 0.0)
        nn.init.constant_(self.head.bias[0], -4.6)
        nn.init.constant_(self.head.bias[5], -4.6)
        nn.init.constant_(self.head.bias[9], -4.6)

    def enable_qat(self, enabled: bool = True) -> None:
        self.qat = enabled
        for m in self.modules():
            if hasattr(m, "qat") and m is not self:
                m.qat = enabled

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        p3 = self.p3(self.stem(x))
        p4 = self.p4(p3)
        p5 = self.p5_ctx(self.p5_down(p4))
        p6 = self.p6_prj(self.p6_mid(self.p6_exp(self.p6_dw(p5))))
        p5_f = q9_add(p5, up2(p6), self.qat)
        p4_f = self.fpn_p4_smooth(q9_add(p4, up2(self.fpn_p5_to_p4(p5_f)), self.qat))
        p3_f = self.fpn_p3_smooth(q9_add(p3, up2(self.fpn_p4_to_p3(p4_f)), self.qat))
        return quantized_conv(p3_f, self.head, None) if self.qat else self.head(p3_f)


class BirdStage2(nn.Module):
    """15-layer single-branch ConvNorm 48x48 ROI bird head + eye refiner (NO RepDW).

    Input (B, 1, 48, 48) normalized as (pixel - 128) / 128 (exact match to 4*(p-128)/512).
    Output (B, 8, 24, 24):
      [0..3] head (score, dx, dy, log_side)
      [4..7] eye  (score, dx, dy, vis_logit)
    """

    def __init__(self):
        super().__init__()
        self.qat = False
        self.stem = pw(4, 12)
        self.p1 = _DSBlockSingle(12, 12, stride=1)
        self.p2 = _DSBlockSingle(12, 24, stride=2)
        self.p3_down = _DSBlockSingle(24, 48, stride=2)
        self.p3_ctx = _ExpandedResidualSingle(48, 64)
        self.fpn_p3_to_p2 = pw(48, 24)
        self.fpn_p2_smooth = _dw_single(24, stride=1)
        self.fpn_p2_to_p1 = pw(24, 12)
        self.fpn_p1_smooth = _dw_single(12, stride=1)
        self.head = nn.Conv2d(12, 8, kernel_size=1, bias=True)
        nn.init.constant_(self.head.bias, 0.0)
        nn.init.constant_(self.head.bias[0], -3.0)
        nn.init.constant_(self.head.bias[4], -3.5)
        nn.init.constant_(self.head.bias[7], -1.0)

    def enable_qat(self, enabled: bool = True) -> None:
        self.qat = enabled
        for m in self.modules():
            if hasattr(m, "qat") and m is not self:
                m.qat = enabled

    def forward(self, pixels: torch.Tensor) -> torch.Tensor:
        x = F.pixel_unshuffle(pixels, 2)
        p1 = self.p1(self.stem(x))
        p2 = self.p2(p1)
        p3 = self.p3_ctx(self.p3_down(p2))
        p2_f = self.fpn_p2_smooth(q9_add(p2, up2(self.fpn_p3_to_p2(p3)), self.qat))
        p1_f = self.fpn_p1_smooth(q9_add(p1, up2(self.fpn_p2_to_p1(p2_f)), self.qat))
        return quantized_conv(p1_f, self.head, None) if self.qat else self.head(p1_f)


def deploy_stage1(model: BirdStage1) -> BirdStage1:
    src_copy = copy.deepcopy(model).cpu().eval()
    src_copy.enable_qat(False)
    dep = BirdStage1(deploy=True).cpu().eval()
    src = ensure_deployed_copy(src_copy).cpu().eval()
    dep.load_state_dict(src.state_dict(), strict=True)
    x64 = torch.randn(2, 8, S8_H, S8_W, dtype=torch.float64)
    with torch.no_grad():
        max_err = float((src_copy.double()(x64) - dep.double()(x64)).abs().max().item())
        assert max_err < 1e-4, f"CPU float64 RepDW fusion mismatch: {max_err}"
    dep.float()
    return dep


class FixedBirdStage1Runner:
    """Bit-exact folded integer runner for 19-layer BirdStage1."""

    def __init__(self, model: BirdStage1, device: torch.device):
        self.device = device
        m = deploy_stage1(model)
        self.deployed = m
        self.audit = audit_model_fixed_point(m)
        assert self.audit["all_safe"], f"Stage 1 overflow audit failed: {self.audit}"
        self.layers = {
            "stem": fold_cn("stem", m.stem, device),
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
        }

    @torch.no_grad()
    def forward_batch_q9(self, x_q9: np.ndarray) -> np.ndarray:
        x = torch.from_numpy(x_q9.astype(np.int64)).to(self.device)
        L = self.layers
        s = apply_folded(x, L["stem"])
        p3 = apply_folded(apply_folded(s, L["p3.0"]), L["p3.1"])
        p4 = apply_folded(apply_folded(p3, L["p4.0"]), L["p4.1"])
        p5_d = apply_folded(apply_folded(p4, L["p5_down.0"]), L["p5_down.1"])
        p5 = add_sat_i64(p5_d, apply_folded(apply_folded(apply_folded(p5_d, L["p5_ctx.depth"]), L["p5_ctx.expand"]), L["p5_ctx.project"]))
        p6 = apply_folded(apply_folded(apply_folded(apply_folded(p5, L["p6_dw"]), L["p6_exp"]), L["p6_mid"]), L["p6_prj"])
        p5_f = add_sat_i64(p5, up2_i64(p6))
        p4_f = apply_folded(add_sat_i64(p4, up2_i64(apply_folded(p5_f, L["fpn_p5_to_p4"]))), L["fpn_p4_smooth"])
        p3_f = apply_folded(add_sat_i64(p3, up2_i64(apply_folded(p4_f, L["fpn_p4_to_p3"]))), L["fpn_p3_smooth"])
        return apply_folded(p3_f, L["head"]).to(torch.int32).cpu().numpy()

    def infer_frames(self, frames_u8: np.ndarray, batch_size: int = 128) -> np.ndarray:
        n = len(frames_u8)
        out = np.empty((n, 12, S8_H, S8_W), dtype=np.int32)
        for i in range(0, n, batch_size):
            batch = np.asarray(frames_u8[i : i + batch_size], dtype=np.uint8)
            out[i : i + len(batch)] = self.forward_batch_q9(extract_s8_features_int(batch))
        return out


class FixedBirdStage2Runner:
    """Bit-exact folded integer runner for 15-layer BirdStage2."""

    def __init__(self, model: BirdStage2, device: torch.device):
        self.device = device
        m = copy.deepcopy(model).cpu().eval()
        m.enable_qat(False)
        self.deployed = m
        self.audit = audit_model_fixed_point(m)
        assert self.audit["all_safe"], f"Stage 2 overflow audit failed: {self.audit}"
        self.layers = {
            "stem": fold_cn("stem", m.stem, device),
            "p1.0": fold_cn("p1.0", m.p1[0], device),
            "p1.1": fold_cn("p1.1", m.p1[1], device),
            "p2.0": fold_cn("p2.0", m.p2[0], device),
            "p2.1": fold_cn("p2.1", m.p2[1], device),
            "p3_down.0": fold_cn("p3_down.0", m.p3_down[0], device),
            "p3_down.1": fold_cn("p3_down.1", m.p3_down[1], device),
            "p3_ctx.depth": fold_cn("p3_ctx.depth", m.p3_ctx.depth, device),
            "p3_ctx.expand": fold_cn("p3_ctx.expand", m.p3_ctx.expand, device),
            "p3_ctx.project": fold_cn("p3_ctx.project", m.p3_ctx.project, device),
            "fpn_p3_to_p2": fold_cn("fpn_p3_to_p2", m.fpn_p3_to_p2, device),
            "fpn_p2_smooth": fold_cn("fpn_p2_smooth", m.fpn_p2_smooth, device),
            "fpn_p2_to_p1": fold_cn("fpn_p2_to_p1", m.fpn_p2_to_p1, device),
            "fpn_p1_smooth": fold_cn("fpn_p1_smooth", m.fpn_p1_smooth, device),
            "head": fold_linear_conv("head", m.head, device),
        }

    @torch.no_grad()
    def infer_rois(self, rois_u8: np.ndarray, batch_size: int = 256) -> np.ndarray:
        n = len(rois_u8)
        out = np.empty((n, 8, S2_GRID, S2_GRID), dtype=np.int32)
        L = self.layers
        for i in range(0, n, batch_size):
            r = np.asarray(rois_u8[i : i + batch_size], dtype=np.int32)
            q = 4 * (r - 128)
            u = np.stack([q[:, 0::2, 0::2], q[:, 0::2, 1::2], q[:, 1::2, 0::2], q[:, 1::2, 1::2]], axis=1)
            x = torch.from_numpy(u.astype(np.int64)).to(self.device)
            p1 = apply_folded(apply_folded(apply_folded(x, L["stem"]), L["p1.0"]), L["p1.1"])
            p2 = apply_folded(apply_folded(p1, L["p2.0"]), L["p2.1"])
            p3_d = apply_folded(apply_folded(p2, L["p3_down.0"]), L["p3_down.1"])
            p3 = add_sat_i64(p3_d, apply_folded(apply_folded(apply_folded(p3_d, L["p3_ctx.depth"]), L["p3_ctx.expand"]), L["p3_ctx.project"]))
            p2_f = apply_folded(add_sat_i64(p2, up2_i64(apply_folded(p3, L["fpn_p3_to_p2"]))), L["fpn_p2_smooth"])
            p1_f = apply_folded(add_sat_i64(p1, up2_i64(apply_folded(p2_f, L["fpn_p2_to_p1"]))), L["fpn_p1_smooth"])
            out[i : i + len(r)] = apply_folded(p1_f, L["head"]).to(torch.int32).cpu().numpy()
        return out
