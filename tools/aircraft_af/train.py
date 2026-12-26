# SPDX-License-Identifier: MIT
"""Train and QAT the full-frame S4 dual-scale P3/P4 Aircraft AF detector."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import copy
import json
import math
from pathlib import Path
import time

import cv2
import numpy as np
import torch
from torch.nn import functional as F

from model import (
    EXT_BASE_P3,
    EXT_BASE_P4,
    AircraftS4Dual,
    FixedAircraftRunner,
    count_params_and_macs,
    deploy_aircraft_model,
    extract_features_gpu,
    merge_p3_p4_top1,
)
from q9_ops import IMAGE_H, IMAGE_W, shift_safe_folded_weight_reg, update_ema

cv2.setNumThreads(1)


class CSRBoxes:
    def __init__(self, data_dir: Path, prefix: str):
        self.offsets = np.load(data_dir / f"{prefix}-offsets.npy")
        self.boxes = np.load(data_dir / f"{prefix}-boxes-flat.npy")

    def __len__(self) -> int:
        return len(self.offsets) - 1

    def get(self, idx: int) -> np.ndarray:
        return self.boxes[int(self.offsets[idx]) : int(self.offsets[idx + 1])]


def _top1_ap50(scores: np.ndarray, correct: np.ndarray, n_pos: int) -> float:
    if n_pos <= 0:
        return 0.0
    order = np.argsort(-scores, kind="stable")
    tp = correct[order].astype(np.float64).cumsum()
    prec = tp / np.arange(1, len(order) + 1, dtype=np.float64)
    rec = tp / float(n_pos)
    mrec = np.r_[0.0, rec, 1.0]
    mpre = np.r_[0.0, prec, 0.0]
    for i in range(len(mpre) - 2, -1, -1):
        mpre[i] = max(mpre[i], mpre[i + 1])
    idx = np.flatnonzero(mrec[1:] != mrec[:-1])
    return float(((mrec[idx + 1] - mrec[idx]) * mpre[idx + 1]).sum())


def eval_pos_boxes(preds: np.ndarray, csr: CSRBoxes):
    n = len(preds)
    scores = preds[:, 0].astype(np.int32)
    ious = np.zeros(n, dtype=np.float32)
    ctrs = np.zeros(n, dtype=np.bool_)
    sizes = np.zeros(n, dtype=np.float32)
    for i in range(n):
        gt = csr.get(i)
        if len(gt) == 0:
            continue
        sizes[i] = float(np.max(np.maximum(gt[:, 2] - gt[:, 0], gt[:, 3] - gt[:, 1])))
        cx, cy, bw, bh = float(preds[i, 1]), float(preds[i, 2]), float(preds[i, 3]), float(preds[i, 4])
        px1, py1, px2, py2 = cx - 0.5 * bw, cy - 0.5 * bh, cx + 0.5 * bw, cy + 0.5 * bh
        inter = np.maximum(0.0, np.minimum(px2, gt[:, 2]) - np.maximum(px1, gt[:, 0])) * np.maximum(
            0.0, np.minimum(py2, gt[:, 3]) - np.maximum(py1, gt[:, 1])
        )
        union = np.maximum(
            max(0.0, bw) * max(0.0, bh) + np.maximum(0.0, gt[:, 2] - gt[:, 0]) * np.maximum(0.0, gt[:, 3] - gt[:, 1]) - inter,
            1e-6,
        )
        ious[i] = float(np.max(inter / union))
        ctrs[i] = bool(np.any((cx >= gt[:, 0]) & (cx <= gt[:, 2]) & (cy >= gt[:, 1]) & (cy <= gt[:, 3])))
    return scores, ious, ctrs, sizes


def calibrate_gate_single(scores: np.ndarray, target_fpr: float) -> int:
    if len(scores) == 0:
        return -8192
    s = np.sort(scores)
    allowed = int(math.floor(len(s) * target_fpr))
    return int(s[0]) - 1 if allowed >= len(s) else int(s[len(s) - 1 - allowed]) + 1


def calibrate_gate_domain_weighted(scores: np.ndarray, doms: np.ndarray, target_fpr: float) -> int:
    active = [d for d in sorted(set(doms.tolist())) if np.any(doms == d)]
    dom_sorted = [np.sort(scores[doms == d]) for d in active]
    lo, hi = int(scores.min()) - 1, int(scores.max()) + 1
    while lo < hi:
        mid = (lo + hi) // 2
        fpr = float(np.mean([(len(a) - int(np.searchsorted(a, mid, side="left"))) / len(a) for a in dom_sorted]))
        if fpr <= target_fpr + 1e-12:
            hi = mid
        else:
            lo = mid + 1
    return int(lo)


def calibrate_p4_offset(p3_neg: np.ndarray, p4_neg: np.ndarray, neg_doms: np.ndarray,
                        ov_p3_neg: np.ndarray, ov_p4_neg: np.ndarray) -> int:
    if len(ov_p3_neg) > 0:
        d_ov = float(np.percentile(ov_p3_neg, 97.0) - np.percentile(ov_p4_neg, 97.0))
        dom_diffs = []
        for d in sorted(set(neg_doms.tolist())):
            m = neg_doms == d
            if int(m.sum()) >= 50:
                dom_diffs.append(float(np.percentile(p3_neg[m], 98.0) - np.percentile(p4_neg[m], 98.0)))
        return int(round(0.70 * d_ov + 0.30 * max(dom_diffs))) if dom_diffs else int(round(d_ov))
    return int(round(float(np.percentile(p3_neg, 98.0) - np.percentile(p4_neg, 98.0))))


# ---------------------------------------------------------------------------
# Pixel-Space Augmentations
# ---------------------------------------------------------------------------
def _photo_aug(img: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    x = img.astype(np.float32) * rng.uniform(0.75, 1.25) + rng.uniform(-20.0, 20.0)
    if rng.random() < 0.20:
        x = cv2.GaussianBlur(x, (3, 3), sigmaX=rng.uniform(0.4, 1.0))
    if rng.random() < 0.30:
        x = x + rng.normal(0.0, rng.uniform(0.8, 3.5), size=x.shape).astype(np.float32)
    return np.clip(x, 0.0, 255.0).astype(np.uint8)


def _aug_single(img: np.ndarray, boxes: np.ndarray, rng: np.random.Generator):
    out = img.copy()
    b = boxes.copy()
    if rng.random() < 0.5:
        out = out[:, ::-1].copy()
        if len(b):
            b[:, 0], b[:, 2] = IMAGE_W - b[:, 2], IMAGE_W - b[:, 0]
    if rng.random() < 0.88:
        sc = float(np.exp(rng.uniform(np.log(0.35), np.log(1.25))))
        nw, nh = max(16, int(round(IMAGE_W * sc))), max(16, int(round(IMAGE_H * sc)))
        rs = cv2.resize(out, (nw, nh), interpolation=cv2.INTER_AREA if sc < 1.0 else cv2.INTER_LINEAR)
        if sc <= 1.0:
            dx, dy = int(rng.integers(0, IMAGE_W - nw + 1)), int(rng.integers(0, IMAGE_H - nh + 1))
            mode = cv2.BORDER_REPLICATE if rng.random() < 0.6 else cv2.BORDER_CONSTANT
            out = cv2.copyMakeBorder(rs, dy, IMAGE_H - nh - dy, dx, IMAGE_W - nw - dx, mode, value=int(rs.mean()))
            if len(b):
                b[:, 0::2] = b[:, 0::2] * (nw / IMAGE_W) + dx
                b[:, 1::2] = b[:, 1::2] * (nh / IMAGE_H) + dy
        else:
            ox, oy = int(rng.integers(0, nw - IMAGE_W + 1)), int(rng.integers(0, nh - IMAGE_H + 1))
            out = rs[oy : oy + IMAGE_H, ox : ox + IMAGE_W].copy()
            if len(b):
                b[:, 0::2] = b[:, 0::2] * (nw / IMAGE_W) - ox
                b[:, 1::2] = b[:, 1::2] * (nh / IMAGE_H) - oy
    if len(b):
        b[:, 0::2] = np.clip(b[:, 0::2], 0.0, float(IMAGE_W))
        b[:, 1::2] = np.clip(b[:, 1::2], 0.0, float(IMAGE_H))
        bw, bh = b[:, 2] - b[:, 0], b[:, 3] - b[:, 1]
        b = b[(np.maximum(bw, bh) >= 4.0) & (np.minimum(bw, bh) >= 2.0)]
    return _photo_aug(out, rng), b


def _aug_mosaic_2x2(pos_frames, pos_csr: CSRBoxes, pos_pool: np.ndarray,
                    neg_frames, neg_pool: np.ndarray, rng: np.random.Generator):
    n_pos = int(rng.choice([1, 2, 3], p=[0.45, 0.40, 0.15]))
    slots = [True] * n_pos + [False] * (4 - n_pos)
    rng.shuffle(slots)
    canvas = np.empty((IMAGE_H, IMAGE_W), dtype=np.uint8)
    tw, th = IMAGE_W // 2, IMAGE_H // 2
    all_b = []
    for q, is_pos in enumerate(slots):
        qx, qy = (q & 1) * tw, (q >> 1) * th
        if is_pos:
            pi = int(pos_pool[rng.integers(len(pos_pool))])
            im = np.asarray(pos_frames[pi], dtype=np.uint8)
            bs = pos_csr.get(pi).copy()
            if rng.random() < 0.5:
                im = im[:, ::-1].copy()
                if len(bs):
                    bs[:, 0], bs[:, 2] = IMAGE_W - bs[:, 2], IMAGE_W - bs[:, 0]
            canvas[qy : qy + th, qx : qx + tw] = cv2.resize(im, (tw, th), interpolation=cv2.INTER_AREA)
            if len(bs):
                bs[:, 0::2] = bs[:, 0::2] * 0.5 + qx
                bs[:, 1::2] = bs[:, 1::2] * 0.5 + qy
                bw, bh = bs[:, 2] - bs[:, 0], bs[:, 3] - bs[:, 1]
                keep = (np.maximum(bw, bh) >= 4.0) & (np.minimum(bw, bh) >= 2.0)
                if np.any(keep):
                    all_b.append(bs[keep])
        else:
            ni = int(neg_pool[rng.integers(len(neg_pool))])
            im = np.asarray(neg_frames[ni], dtype=np.uint8)
            if rng.random() < 0.5:
                im = im[:, ::-1]
            canvas[qy : qy + th, qx : qx + tw] = cv2.resize(im, (tw, th), interpolation=cv2.INTER_AREA)
    boxes = np.concatenate(all_b, axis=0) if all_b else np.zeros((0, 4), dtype=np.float32)
    return _photo_aug(canvas, rng), boxes


def _aug_small_synth(pos_img: np.ndarray, pos_boxes: np.ndarray, bg_img: np.ndarray, rng: np.random.Generator):
    if len(pos_boxes) == 0:
        return _aug_single(pos_img, pos_boxes, rng)
    areas = (pos_boxes[:, 2] - pos_boxes[:, 0]) * (pos_boxes[:, 3] - pos_boxes[:, 1])
    x0, y0, x1, y1 = map(float, pos_boxes[int(np.argmax(areas))])
    bw, bh = x1 - x0, y1 - y0
    if max(bw, bh) < 20.0 or min(bw, bh) < 8.0:
        return _aug_single(pos_img, pos_boxes, rng)
    pad_x, pad_y = max(2.0, bw * 0.15), max(2.0, bh * 0.15)
    cx0, cy0 = max(0, int(np.floor(x0 - pad_x))), max(0, int(np.floor(y0 - pad_y)))
    cx1, cy1 = min(IMAGE_W, int(np.ceil(x1 + pad_x))), min(IMAGE_H, int(np.ceil(y1 + pad_y)))
    patch = pos_img[cy0:cy1, cx0:cx1].copy()
    if rng.random() < 0.5:
        patch = patch[:, ::-1].copy()
        rel_x0, rel_x1 = cx1 - x1, cx1 - x0
    else:
        rel_x0, rel_x1 = x0 - cx0, x1 - cx0
    rel_y0, rel_y1 = y0 - cy0, y1 - cy0
    ph, pw = patch.shape[:2]
    sc = float(np.exp(rng.uniform(np.log(10.0), np.log(48.0)))) / max(bw, bh)
    nw, nh = max(6, int(round(pw * sc))), max(6, int(round(ph * sc)))
    if nw >= IMAGE_W - 8 or nh >= IMAGE_H - 8:
        return _aug_single(pos_img, pos_boxes, rng)
    small = cv2.resize(patch, (nw, nh), interpolation=cv2.INTER_AREA).astype(np.float32)
    bg_f = (bg_img[:, ::-1].copy() if rng.random() < 0.5 else bg_img.copy()).astype(np.float32)
    px, py = int(rng.integers(4, IMAGE_W - nw - 4)), int(rng.integers(4, IMAGE_H - nh - 4))
    bg_roi = bg_f[py : py + nh, px : px + nw]
    bmask = np.ones((nh, nw), dtype=bool)
    if nh > 4 and nw > 4:
        bmask[2:-2, 2:-2] = False
    small = np.clip(small + 0.5 * float(bg_roi[bmask].mean() - small[bmask].mean()), 0.0, 255.0)
    yy = np.linspace(-1.0, 1.0, nh, dtype=np.float32)[:, None]
    xx = np.linspace(-1.0, 1.0, nw, dtype=np.float32)[None, :]
    alpha = np.clip((1.0 - np.maximum(np.abs(xx), np.abs(yy))) * 4.0, 0.0, 1.0)
    bg_f[py : py + nh, px : px + nw] = alpha * small + (1.0 - alpha) * bg_roi
    sx, sy = nw / pw, nh / ph
    nb = np.array([[px + rel_x0 * sx, py + rel_y0 * sy, px + rel_x1 * sx, py + rel_y1 * sy]], dtype=np.float32)
    nb[:, 0::2] = np.clip(nb[:, 0::2], 0.0, float(IMAGE_W))
    nb[:, 1::2] = np.clip(nb[:, 1::2], 0.0, float(IMAGE_H))
    return _photo_aug(bg_f.astype(np.uint8), rng), nb


# ---------------------------------------------------------------------------
# Dual-Scale Target Encoding & Loss
# ---------------------------------------------------------------------------
def _encode_scale_one(boxes: np.ndarray, gh: int, gw: int, stride: int, min_long: float, max_long: float):
    heat = np.zeros((gh, gw), dtype=np.float32)
    ign = np.zeros((gh, gw), dtype=np.float32)
    rmask = np.zeros((gh, gw), dtype=np.float32)
    rbox = np.zeros((4, gh, gw), dtype=np.float32)
    rwt = np.zeros((gh, gw), dtype=np.float32)
    pwt = np.zeros((gh, gw), dtype=np.float32)
    if len(boxes) == 0:
        return heat, ign, rmask, rbox, rwt, pwt
    bw, bh = boxes[:, 2] - boxes[:, 0], boxes[:, 3] - boxes[:, 1]
    long_s, area = np.maximum(bw, bh), bw * bh
    usable, ignored = [], []
    for k in np.argsort(-area):
        if bw[k] < 2.0 or bh[k] < 2.0 or long_s[k] < 4.0:
            continue
        (usable if min_long <= long_s[k] <= max_long else ignored).append(int(k))
    for k in ignored:
        gx = int(np.clip(0.5 * (boxes[k, 0] + boxes[k, 2]) // stride, 0, gw - 1))
        gy = int(np.clip(0.5 * (boxes[k, 1] + boxes[k, 3]) // stride, 0, gh - 1))
        rad = 1 if stride == 16 else 2
        ign[max(0, gy - rad) : min(gh, gy + rad + 1), max(0, gx - rad) : min(gw, gx + rad + 1)] = 1.0
    if not usable:
        return heat, ign, rmask, rbox, rwt, pwt
    img_bal = 1.0 / math.sqrt(float(len(usable)))
    for rank_i, k in enumerate(usable):
        x1, y1, x2, y2 = map(float, boxes[k])
        w_k, h_k = x2 - x1, y2 - y1
        cx, cy = 0.5 * (x1 + x2), 0.5 * (y1 + y2)
        gx, gy = int(np.clip(cx // stride, 0, gw - 1)), int(np.clip(cy // stride, 0, gh - 1))
        boost = (1.3 if rank_i == 0 else 1.0) * (1.35 if (stride == 8 and max(w_k, h_k) < 36.0) else 1.0)
        heat[gy, gx] = 1.0
        ign[gy, gx] = 0.0
        pwt[gy, gx] = max(pwt[gy, gx], img_bal * boost)
        rmask[gy, gx] = 1.0
        rwt[gy, gx] = max(rwt[gy, gx], img_bal * boost)
        rbox[:, gy, gx] = (x1, y1, x2, y2)
        rad_x, rad_y = max(1, min(3, int(round(w_k / (3.0 * stride))))), max(1, min(3, int(round(h_k / (3.0 * stride)))))
        sig_x, sig_y = max(0.75, rad_x / 1.8), max(0.75, rad_y / 1.8)
        for dy in range(-rad_y, rad_y + 1):
            ny = gy + dy
            if 0 <= ny < gh:
                for dx in range(-rad_x, rad_x + 1):
                    nx = gx + dx
                    if 0 <= nx < gw:
                        g = math.exp(-0.5 * ((dx / sig_x) ** 2 + (dy / sig_y) ** 2))
                        if g > heat[ny, nx]:
                            heat[ny, nx] = g
        for dy in (-1, 0, 1):
            ny = gy + dy
            if not (0 <= ny < gh):
                continue
            for dx in (-1, 0, 1):
                nx = gx + dx
                if (dx == 0 and dy == 0) or not (0 <= nx < gw) or rmask[ny, nx] > 0.5:
                    continue
                tdx, tdy = cx / stride - nx, cy / stride - ny
                cell_cx, cell_cy = (nx + 0.5) * stride, (ny + 0.5) * stride
                if -0.35 <= tdx <= 1.35 and -0.35 <= tdy <= 1.35 and x1 <= cell_cx <= x2 and y1 <= cell_cy <= y2:
                    rmask[ny, nx] = 1.0
                    rwt[ny, nx] = 0.45 * img_bal * boost
                    rbox[:, ny, nx] = (x1, y1, x2, y2)
    return heat, ign, rmask, rbox, rwt, pwt


def build_dual_targets(batch_boxes: list[np.ndarray], is_neg_flags: np.ndarray, device: torch.device):
    b_n = len(batch_boxes)

    def _pack(gh, gw, stride, min_l, max_l):
        H = np.zeros((b_n, gh, gw), dtype=np.float32)
        I = np.zeros((b_n, gh, gw), dtype=np.float32)
        M = np.zeros((b_n, gh, gw), dtype=np.float32)
        R = np.zeros((b_n, 4, gh, gw), dtype=np.float32)
        RW = np.zeros((b_n, gh, gw), dtype=np.float32)
        PW = np.zeros((b_n, gh, gw), dtype=np.float32)
        for i, bs in enumerate(batch_boxes):
            H[i], I[i], M[i], R[i], RW[i], PW[i] = _encode_scale_one(bs, gh, gw, stride, min_l, max_l)
        return tuple(torch.from_numpy(a).to(device) for a in (H, I, M, R, RW, PW))

    return _pack(32, 48, 8, 4.0, 220.0), _pack(16, 24, 16, 64.0, 420.0), torch.from_numpy(is_neg_flags.astype(np.float32)).to(device)


def dual_head_loss(pred: torch.Tensor, target, is_neg: torch.Tensor, stride: int, base_ext: float,
                   gx_grid: torch.Tensor, gy_grid: torch.Tensor, rank_w: float = 0.24):
    heat, ign, rmask, rbox, rwt, pwt = target
    logits = pred[:, 0].clamp(-12.0, 12.0)
    prob = torch.sigmoid(logits)
    pos = heat >= 0.999
    pos_m = pos.float()
    n_pos = pos_m.sum().clamp_min(1.0)
    bal_pw = (pwt * pos_m) * (n_pos / (pwt * pos_m).sum().clamp_min(1e-6))
    focal = (
        (-torch.pow(1.0 - prob, 2.0) * F.logsigmoid(logits) * bal_pw).sum()
        + (-torch.pow(prob, 2.0) * F.logsigmoid(-logits) * torch.pow(1.0 - heat, 4.0) * (~pos).float() * (1.0 - ign)).sum()
    ) / n_pos

    pos_img = (is_neg < 0.5) & pos.flatten(1).any(dim=1)
    neg_img = is_neg > 0.5
    if rank_w > 0.0 and pos_img.any() and neg_img.any():
        pos_peaks = logits[pos_img].masked_fill(~pos[pos_img], -30.0).flatten(1).max(dim=1).values
        neg_peaks = logits[neg_img].flatten(1).topk(k=2, dim=1).values.reshape(-1)
        rank_loss = F.softplus(neg_peaks[:, None] - pos_peaks[None, :] + 1.8).mean()
        neg_ceil = 0.15 * F.softplus(neg_peaks + 1.5).mean()
    else:
        rank_loss = neg_ceil = logits.new_tensor(0.0)

    act = rmask > 0.5
    box_loss = logits.new_tensor(0.0)
    if act.any():
        p_dx = 2.0 * torch.sigmoid(pred[:, 1]) - 0.5
        p_dy = 2.0 * torch.sigmoid(pred[:, 2]) - 0.5
        p_lw, p_lh = pred[:, 3].clamp(-3.0, 2.8), pred[:, 4].clamp(-3.0, 2.8)
        px, py = (gx_grid + p_dx) * stride, (gy_grid + p_dy) * stride
        pw, ph = base_ext * torch.exp(p_lw), base_ext * torch.exp(p_lh)
        px1, py1, px2, py2 = px - 0.5 * pw, py - 0.5 * ph, px + 0.5 * pw, py + 0.5 * ph
        gx1, gy1, gx2, gy2 = rbox[:, 0], rbox[:, 1], rbox[:, 2], rbox[:, 3]
        inter = (torch.minimum(px2, gx2) - torch.maximum(px1, gx1)).clamp_min(0.0) * (
            torch.minimum(py2, gy2) - torch.maximum(py1, gy1)
        ).clamp_min(0.0)
        area_p = (px2 - px1).clamp_min(1.0) * (py2 - py1).clamp_min(1.0)
        area_g = (gx2 - gx1).clamp_min(1.0) * (gy2 - gy1).clamp_min(1.0)
        union = (area_p + area_g - inter).clamp_min(1.0)
        c_area = (torch.maximum(px2, gx2) - torch.minimum(px1, gx1)).clamp_min(1.0) * (
            torch.maximum(py2, gy2) - torch.minimum(py1, gy1)
        ).clamp_min(1.0)
        giou = inter / union - (c_area - union) / c_area
        t_dx = (0.5 * (gx1 + gx2) / stride - gx_grid).clamp(-0.45, 1.45)
        t_dy = (0.5 * (gy1 + gy2) / stride - gy_grid).clamp(-0.45, 1.45)
        t_lw = torch.log((gx2 - gx1).clamp_min(4.0) / base_ext)
        t_lh = torch.log((gy2 - gy1).clamp_min(4.0) / base_ext)
        l1 = (
            F.smooth_l1_loss(p_dx, t_dx, beta=0.15, reduction="none")
            + F.smooth_l1_loss(p_dy, t_dy, beta=0.15, reduction="none")
            + 0.7 * F.smooth_l1_loss(p_lw, t_lw, beta=0.25, reduction="none")
            + 0.7 * F.smooth_l1_loss(p_lh, t_lh, beta=0.25, reduction="none")
        )
        wa = rwt[act]
        box_loss = (((1.0 - giou)[act] * 2.0 + l1[act] * 0.9) * wa).sum() / wa.sum().clamp_min(1.0)
    return focal + box_loss + rank_w * rank_loss + neg_ceil


def evaluate_dev_full(model: AircraftS4Dual, dev_cache: dict, device: torch.device) -> dict:
    runner = FixedAircraftRunner(model, device, p4_off=0)
    audit = runner.audit
    cal_p3, cal_p4 = runner.infer_top1_parts(dev_cache["cal_neg_frames"], batch_size=256)
    ov_p3, ov_p4 = runner.infer_top1_parts(dev_cache["ov_frames"], batch_size=256)
    ov_neg = dev_cache["ov_neg_mask"]
    p4_off = calibrate_p4_offset(cal_p3[:, 0], cal_p4[:, 0], dev_cache["cal_neg_doms"], ov_p3[ov_neg, 0], ov_p4[ov_neg, 0])
    runner.p4_off = p4_off
    cal_neg_sc = merge_p3_p4_top1(cal_p3, cal_p4, p4_off)[:, 0]
    ov_pred = merge_p3_p4_top1(ov_p3, ov_p4, p4_off)
    ov_sc, ov_iou, _, ov_sz = eval_pos_boxes(ov_pred, dev_cache["ov_csr"])

    g_cal = calibrate_gate_domain_weighted(cal_neg_sc, dev_cache["cal_neg_doms"], 0.03)
    g_ov = calibrate_gate_single(ov_sc[ov_neg], 0.045) if np.any(ov_neg) else -8192
    gate = max(g_cal, g_ov)

    ov_src = dev_cache["ov_src"]
    fgvc_m = ov_src == 0
    mbaod_p = (ov_src == 1) & (ov_sz > 0)
    sm_m = (ov_sz > 0) & (ov_sz < 32.0)

    fgvc_i = float(((ov_sc[fgvc_m] >= gate) & (ov_iou[fgvc_m] >= 0.5)).mean()) if np.any(fgvc_m) else 0.0
    fgvc_a = _top1_ap50(ov_sc[fgvc_m], ov_iou[fgvc_m] >= 0.5, int(fgvc_m.sum()))
    mb_i = float(((ov_sc[mbaod_p] >= gate) & (ov_iou[mbaod_p] >= 0.5)).mean()) if np.any(mbaod_p) else 0.0
    mb_a = _top1_ap50(ov_sc[mbaod_p], ov_iou[mbaod_p] >= 0.5, int(mbaod_p.sum()))
    sm_i = float(((ov_sc[sm_m] >= gate) & (ov_iou[sm_m] >= 0.5)).mean()) if np.any(sm_m) else 0.0

    oi7_i = oi7_a = coco_i = coco_a = 0.0
    if len(dev_cache["cal_oi7_frames"]) > 0:
        sc, io, _, _ = eval_pos_boxes(runner.infer_top1(dev_cache["cal_oi7_frames"], 256), dev_cache["cal_oi7_csr"])
        oi7_i, oi7_a = float(((sc >= gate) & (io >= 0.5)).mean()), _top1_ap50(sc, io >= 0.5, len(sc))
    if len(dev_cache["cal_coco_frames"]) > 0:
        sc, io, _, _ = eval_pos_boxes(runner.infer_top1(dev_cache["cal_coco_frames"], 256), dev_cache["cal_coco_csr"])
        coco_i, coco_a = float(((sc >= gate) & (io >= 0.5)).mean()), _top1_ap50(sc, io >= 0.5, len(sc))

    min_sh = int(audit["min_weight_shift"])
    iou_part = 0.20 * fgvc_i + 0.30 * mb_i + 0.25 * oi7_i + 0.15 * coco_i + 0.10 * sm_i
    ap_part = 0.20 * fgvc_a + 0.35 * mb_a + 0.25 * oi7_a + 0.20 * coco_a
    sel = 0.65 * iou_part + 0.35 * ap_part - (10.0 if min_sh < 11 else 0.0)
    return {
        "sel_score": round(sel, 5),
        "p4_off": int(p4_off),
        "gate": int(gate),
        "min_shift": min_sh,
        "max_abs_w": int(audit["max_abs_w"]),
        "max_acc_pct": round(float(audit["max_acc_utilization_pct"]), 2),
        "fgvc_val_iou50": round(fgvc_i * 100, 2),
        "mbaod_val_iou50": round(mb_i * 100, 2),
        "mbaod_val_ap50": round(mb_a * 100, 2),
    }


@torch.no_grad()
def mine_hard_neg(model: AircraftS4Dual, neg_frames, neg_idx_by_dom: dict[int, np.ndarray],
                  device: torch.device, rng: np.random.Generator, p4_off: int, use_fixed: bool):
    runner = FixedAircraftRunner(model, device, p4_off=p4_off) if use_fixed else None
    model.eval()
    hard = {}
    for d, idxs in neg_idx_by_dom.items():
        if len(idxs) == 0:
            hard[d] = np.zeros(0, dtype=np.int64)
            continue
        n_scan = min(3000, len(idxs))
        chosen = rng.choice(idxs, size=n_scan, replace=False)
        scores = np.empty(n_scan, dtype=np.float32)
        for i in range(0, n_scan, 128):
            sl = chosen[i : i + 128]
            imgs = np.asarray(neg_frames[sl], dtype=np.uint8)
            if use_fixed and runner is not None:
                scores[i : i + len(sl)] = runner.infer_top1(imgs, 128)[:, 0].astype(np.float32)
            else:
                o3, o4 = model(extract_features_gpu(torch.from_numpy(imgs).to(device)))
                s3 = o3[:, 0].flatten(1).max(dim=1).values
                s4 = o4[:, 0].flatten(1).max(dim=1).values + (p4_off / 512.0)
                scores[i : i + len(sl)] = torch.maximum(s3, s4).cpu().numpy()
        k = min(400, n_scan)
        hard[d] = chosen[np.argpartition(scores, -k)[-k:]]
    return hard


def main() -> None:
    ap = argparse.ArgumentParser(description="Train full-frame S4 dual-scale Aircraft AF detector.")
    ap.add_argument("--data-dir", type=Path, required=True, help="Prepared dataset directory from prepare.py.")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for checkpoints and logs.")
    ap.add_argument("--epochs", type=int, default=60)
    ap.add_argument("--steps", type=int, default=360)
    ap.add_argument("--batch", type=int, default=96)
    ap.add_argument("--lr", type=float, default=1.5e-3)
    ap.add_argument("--qat-epochs", type=int, default=8)
    ap.add_argument("--qat-lr", type=float, default=2.5e-5)
    ap.add_argument("--eval-every", type=int, default=4)
    ap.add_argument("--seed", type=int, default=7420)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    torch.manual_seed(args.seed)
    np.random.seed(args.seed)
    rng = np.random.default_rng(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    model = AircraftS4Dual(s4_ch=12, p3_ch=24, p6_ch=96, use_p4_ctx=True, deploy=False).to(device)
    n_params, n_macs = count_params_and_macs(model)
    print(f"AircraftS4Dual: params={n_params:,}, HW-MACs={n_macs / 1e6:.3f}M", flush=True)

    pos_frames = np.load(args.data_dir / "train_pos-frames.npy", mmap_mode="r")
    pos_csr = CSRBoxes(args.data_dir, "train_pos")
    pos_src = np.load(args.data_dir / "train_pos-src.npy")
    pos_idx_by_src = {s: np.flatnonzero(pos_src == s) for s in range(5)}
    all_pos_idx = np.arange(len(pos_frames), dtype=np.int64)

    neg_frames = np.load(args.data_dir / "train_neg-frames.npy", mmap_mode="r")
    neg_dom = np.load(args.data_dir / "train_neg-dom.npy")
    neg_idx_by_dom = {d: np.flatnonzero(neg_dom == d) for d in range(7)}
    active_neg_doms = [d for d in range(7) if len(neg_idx_by_dom[d]) > 0]
    sky_parts = [neg_idx_by_dom[d] for d in (0, 1, 2, 6) if len(neg_idx_by_dom[d])]
    sky_pool = np.concatenate(sky_parts) if sky_parts else np.arange(len(neg_frames), dtype=np.int64)

    ov_csr = CSRBoxes(args.data_dir, "official_val")
    dev_cache = {
        "cal_neg_frames": np.load(args.data_dir / "cross_cal_neg-frames.npy", mmap_mode="r"),
        "cal_neg_doms": np.load(args.data_dir / "cross_cal_neg-dom.npy"),
        "ov_frames": np.load(args.data_dir / "official_val-frames.npy", mmap_mode="r"),
        "ov_csr": ov_csr,
        "ov_neg_mask": np.array([len(ov_csr.get(i)) == 0 for i in range(len(ov_csr))], dtype=bool),
        "ov_src": np.load(args.data_dir / "official_val-src.npy"),
        "cal_oi7_frames": np.load(args.data_dir / "cal_oi7_pos-frames.npy") if (args.data_dir / "cal_oi7_pos-frames.npy").exists() else np.zeros((0, IMAGE_H, IMAGE_W), np.uint8),
        "cal_oi7_csr": CSRBoxes(args.data_dir, "cal_oi7_pos") if (args.data_dir / "cal_oi7_pos-offsets.npy").exists() else None,
        "cal_coco_frames": np.load(args.data_dir / "cal_coco_pos-frames.npy") if (args.data_dir / "cal_coco_pos-frames.npy").exists() else np.zeros((0, IMAGE_H, IMAGE_W), np.uint8),
        "cal_coco_csr": CSRBoxes(args.data_dir, "cal_coco_pos") if (args.data_dir / "cal_coco_pos-offsets.npy").exists() else None,
    }

    raw_pos_w = np.array([0.16, 0.315, 0.0005, 0.1645, 0.36], dtype=np.float64)
    for s in range(5):
        if len(pos_idx_by_src[s]) == 0:
            raw_pos_w[s] = 0.0
    pos_probs = raw_pos_w / raw_pos_w.sum()

    raw_neg_w = np.array([0.28, 0.22, 0.21, 0.11, 0.08, 0.06, 0.04], dtype=np.float64)
    for d in range(7):
        if len(neg_idx_by_dom[d]) == 0:
            raw_neg_w[d] = 0.0
    neg_probs = raw_neg_w / raw_neg_w.sum()

    gx3 = torch.arange(48, device=device, dtype=torch.float32).view(1, 1, 48).expand(1, 32, 48)
    gy3 = torch.arange(32, device=device, dtype=torch.float32).view(1, 32, 1).expand(1, 32, 48)
    gx4 = torch.arange(24, device=device, dtype=torch.float32).view(1, 1, 24).expand(1, 16, 24)
    gy4 = torch.arange(16, device=device, dtype=torch.float32).view(1, 16, 1).expand(1, 16, 24)

    pool = ThreadPoolExecutor(max_workers=6)

    def make_batch(hard_neg):
        n_pos = args.batch // 2
        n_neg = args.batch - n_pos
        n_hard = int(round(n_neg * 0.40)) if hard_neg is not None else 0
        srcs = rng.choice(5, size=n_pos, p=pos_probs)
        doms = rng.choice(7, size=n_neg, p=neg_probs)
        seeds = rng.integers(0, 2**31 - 1, size=args.batch)

        def _one(idx: int):
            lrng = np.random.default_rng(int(seeds[idx]))
            if idx < n_pos:
                s = int(srcs[idx])
                r = lrng.random()
                if r < 0.25:
                    im, bs = _aug_mosaic_2x2(pos_frames, pos_csr, all_pos_idx, neg_frames, sky_pool, lrng)
                    return im, bs, False
                if r < 0.40:
                    pi = int(pos_idx_by_src[s][lrng.integers(len(pos_idx_by_src[s]))])
                    ni = int(sky_pool[lrng.integers(len(sky_pool))])
                    im, bs = _aug_small_synth(np.asarray(pos_frames[pi], np.uint8), pos_csr.get(pi), np.asarray(neg_frames[ni], np.uint8), lrng)
                    return im, bs, False
                pi = int(pos_idx_by_src[s][lrng.integers(len(pos_idx_by_src[s]))])
                im, bs = _aug_single(np.asarray(pos_frames[pi], np.uint8), pos_csr.get(pi), lrng)
                return im, bs, False
            j = idx - n_pos
            d_i = int(doms[j])
            if j < n_hard and len(hard_neg[d_i]) > 0:
                ni = int(hard_neg[d_i][lrng.integers(len(hard_neg[d_i]))])
            else:
                ni = int(neg_idx_by_dom[d_i][lrng.integers(len(neg_idx_by_dom[d_i]))])
            im, _ = _aug_single(np.asarray(neg_frames[ni], np.uint8), np.zeros((0, 4), np.float32), lrng)
            return im, np.zeros((0, 4), np.float32), True

        res = list(pool.map(_one, range(args.batch)))
        return np.stack([r[0] for r in res], axis=0), [r[1] for r in res], np.asarray([r[2] for r in res], dtype=np.bool_)

    ema = copy.deepcopy(model).to(device)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=2e-4)
    total_steps = args.epochs * args.steps
    warmup = min(args.steps * 2, total_steps // 10)
    sched = torch.optim.lr_scheduler.LambdaLR(
        opt,
        lambda s: (s + 1) / max(1, warmup) if s < warmup else 0.05 + 0.95 * 0.5 * (1.0 + math.cos(math.pi * (s - warmup) / max(1, total_steps - warmup))),
    )

    hard_neg = None
    last_p4_off = 0
    gstep = 0
    best_ptq_sel = -999.0
    best_ptq_path = args.out_dir / "best_ptq.pt"
    history = []

    try:
        for ep in range(1, args.epochs + 1):
            t_ep = time.time()
            if ep >= 8 and (ep - 8) % 4 == 0 and active_neg_doms:
                hard_neg = mine_hard_neg(ema, neg_frames, neg_idx_by_dom, device, rng, last_p4_off, use_fixed=False)
            model.train()
            loss_sum = 0.0
            for _ in range(args.steps):
                frames_np, boxes_l, is_neg_np = make_batch(hard_neg)
                feats = extract_features_gpu(torch.from_numpy(frames_np).to(device, non_blocking=True))
                t3, t4, is_neg_t = build_dual_targets(boxes_l, is_neg_np, device)
                opt.zero_grad(set_to_none=True)
                o3, o4 = model(feats)
                loss = (
                    dual_head_loss(o3, t3, is_neg_t, 8, EXT_BASE_P3, gx3, gy3)
                    + dual_head_loss(o4, t4, is_neg_t, 16, EXT_BASE_P4, gx4, gy4)
                    + 0.05 * shift_safe_folded_weight_reg(model, max_abs_target=12.5)
                )
                loss.backward()
                torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
                opt.step()
                sched.step()
                gstep += 1
                update_ema(ema, model, min(0.996, 1.0 - 1.0 / (gstep + 10.0)))
                loss_sum += float(loss.item())

            if ep % args.eval_every == 0 or ep >= args.epochs - 4:
                m_ema = evaluate_dev_full(ema, dev_cache, device)
                m_raw = evaluate_dev_full(model, dev_cache, device)
                m_best, src_m, tag = (m_ema, ema, "ema") if m_ema["sel_score"] >= m_raw["sel_score"] else (m_raw, model, "raw")
                last_p4_off = m_best["p4_off"]
                history.append({"epoch": ep, "phase": "fp32", "tag": tag, "loss": round(loss_sum / args.steps, 4), "dev": m_best})
                print(f"Ep {ep:02d}/{args.epochs} ({time.time()-t_ep:.1f}s) [{tag}] sel={m_best['sel_score']:.4f} sh={m_best['min_shift']} p4={m_best['p4_off']:+d} g={m_best['gate']}", flush=True)
                if m_best["sel_score"] > best_ptq_sel and m_best["min_shift"] >= 11:
                    best_ptq_sel = m_best["sel_score"]
                    torch.save(
                        {"s4_ch": 12, "p3_ch": 24, "p6_ch": 96, "use_p4_ctx": True, "deployed": False,
                         "p4_off": m_best["p4_off"], "gate": m_best["gate"], "model": copy.deepcopy(src_m.state_dict()), "dev": m_best, "epoch": ep},
                        best_ptq_path,
                    )

        best_qat_sel = -999.0
        best_qat_path = args.out_dir / "best_qat.pt"
        if args.qat_epochs > 0 and best_ptq_path.exists():
            ptq_ck = torch.load(best_ptq_path, map_location="cpu", weights_only=False)
            model.load_state_dict(ptq_ck["model"])
            qmodel = deploy_aircraft_model(model).to(device).eval()
            qmodel.enable_qat(True)
            qema = copy.deepcopy(qmodel).to(device).eval()
            opt_q = torch.optim.AdamW(qmodel.parameters(), lr=args.qat_lr, weight_decay=1e-4)
            qsteps = max(160, args.steps // 2)
            sched_q = torch.optim.lr_scheduler.CosineAnnealingLR(opt_q, T_max=args.qat_epochs * qsteps, eta_min=args.qat_lr * 0.1)
            q_p4_off = int(ptq_ck["p4_off"])
            hard_neg_q = None
            qstep = 0
            for qep in range(1, args.qat_epochs + 1):
                if qep == 1 or qep % 3 == 0:
                    hard_neg_q = mine_hard_neg(qmodel, neg_frames, neg_idx_by_dom, device, rng, q_p4_off, use_fixed=True)
                qmodel.eval()
                for _ in range(qsteps):
                    frames_np, boxes_l, is_neg_np = make_batch(hard_neg_q)
                    feats = extract_features_gpu(torch.from_numpy(frames_np).to(device, non_blocking=True))
                    t3, t4, is_neg_t = build_dual_targets(boxes_l, is_neg_np, device)
                    opt_q.zero_grad(set_to_none=True)
                    o3, o4 = qmodel(feats)
                    loss = (
                        dual_head_loss(o3, t3, is_neg_t, 8, EXT_BASE_P3, gx3, gy3)
                        + dual_head_loss(o4, t4, is_neg_t, 16, EXT_BASE_P4, gx4, gy4)
                        + 0.05 * shift_safe_folded_weight_reg(qmodel, max_abs_target=12.5)
                    )
                    loss.backward()
                    torch.nn.utils.clip_grad_norm_(qmodel.parameters(), 2.0)
                    opt_q.step()
                    sched_q.step()
                    qstep += 1
                    update_ema(qema, qmodel, min(0.99, 1.0 - 1.0 / (qstep + 10.0)))
                m_qe = evaluate_dev_full(qema, dev_cache, device)
                m_qr = evaluate_dev_full(qmodel, dev_cache, device)
                m_q, src_q, qtag = (m_qe, qema, "ema") if m_qe["sel_score"] >= m_qr["sel_score"] else (m_qr, qmodel, "raw")
                q_p4_off = m_q["p4_off"]
                history.append({"epoch": qep, "phase": "qat", "tag": qtag, "dev": m_q})
                print(f"QAT {qep:02d}/{args.qat_epochs} [{qtag}] sel={m_q['sel_score']:.4f} sh={m_q['min_shift']} p4={m_q['p4_off']:+d} g={m_q['gate']}", flush=True)
                if m_q["sel_score"] > best_qat_sel and m_q["min_shift"] >= 11:
                    best_qat_sel = m_q["sel_score"]
                    torch.save(
                        {"s4_ch": 12, "p3_ch": 24, "p6_ch": 96, "use_p4_ctx": True, "deployed": True,
                         "p4_off": m_q["p4_off"], "gate": m_q["gate"], "model": copy.deepcopy(src_q.state_dict()), "dev": m_q, "epoch": qep},
                        best_qat_path,
                    )

        winner_src = best_qat_path if (best_qat_path.exists() and best_qat_sel > best_ptq_sel) else best_ptq_path
        if not winner_src.exists():
            raise RuntimeError("No checkpoint satisfied min_weight_shift >= 11 during training.")
        (args.out_dir / "winner.pt").write_bytes(winner_src.read_bytes())
        (args.out_dir / "history.json").write_text(json.dumps(history, indent=2) + "\n", encoding="utf-8")
        print(f"Saved winner.pt from {winner_src.name}", flush=True)
    finally:
        pool.shutdown(wait=True)


if __name__ == "__main__":
    main()
