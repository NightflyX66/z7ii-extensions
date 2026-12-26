# SPDX-License-Identifier: MIT
"""Mine firmware-aligned 48x48 ROIs and train/QAT Stage 2 (15-layer Bird head+eye refiner)."""

from __future__ import annotations

import argparse
import copy
import json
import math
from pathlib import Path
import time

import numpy as np
import torch
from torch.nn import functional as F

from model import (
    BirdStage1,
    BirdStage2,
    FixedBirdStage1Runner,
    FixedBirdStage2Runner,
    ROI_SIZE,
    S2_GRID,
    bird_extent_int,
    crop_roi_48_int,
)
from q9_ops import shift_safe_folded_weight_reg, update_ema


def _sample_pos_roi(frame: np.ndarray, lbl: np.ndarray, rng: np.random.Generator):
    x0, y0, x1, y1, hx, hy, hs, ex, ey, ev = lbl
    if hs <= 0:
        cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        side = max(24.0, min(96.0, 0.55 * max(x1 - x0, y1 - y0)))
    else:
        cx, cy = hx + rng.uniform(-0.18, 0.18) * hs, hy + rng.uniform(-0.18, 0.18) * hs
        side = float(np.clip(hs * rng.uniform(1.6, 2.6), 24.0, 128.0))
    roi, left, top, s = crop_roi_48_int(frame, cx, cy, int(round(side)))
    scale = ROI_SIZE / float(s)
    rhx = (hx - left) * scale if hs > 0 else -1.0
    rhy = (hy - top) * scale if hs > 0 else -1.0
    rhs = hs * scale if hs > 0 else 0.0
    rex = (ex - left) * scale if ev > 0 else -1.0
    rey = (ey - top) * scale if ev > 0 else -1.0
    rev = 1.0 if (ev > 0 and 0 <= rex < ROI_SIZE and 0 <= rey < ROI_SIZE) else 0.0
    if rng.random() < 0.5:
        roi = roi[:, ::-1].copy()
        if rhs > 0:
            rhx = ROI_SIZE - rhx
        if rev > 0:
            rex = ROI_SIZE - rex
    roi = np.clip(roi.astype(np.float32) * rng.uniform(0.8, 1.2) + rng.uniform(-14.0, 14.0), 0, 255).astype(np.uint8)
    return roi, np.array([rhx, rhy, rhs, rex, rey, rev], dtype=np.float32)


def _mine_neg_rois(stage1_path: Path, neg_frames, n_mine: int, device: torch.device, rng: np.random.Generator) -> np.ndarray:
    ck = torch.load(stage1_path, map_location="cpu", weights_only=False)
    sd = ck["model"] if isinstance(ck, dict) and "model" in ck else ck
    m1 = BirdStage1(deploy=not any("rbr_3x3" in k for k in sd)).eval()
    m1.load_state_dict(sd, strict=True)
    r1 = FixedBirdStage1Runner(m1, device)
    idx = rng.choice(len(neg_frames), size=min(len(neg_frames), max(n_mine * 2, 2000)), replace=False)
    out = r1.infer_frames(np.asarray(neg_frames[idx], np.uint8), batch_size=128)
    b_sc = out[:, 0].reshape(len(idx), -1)
    h_sc = out[:, 5].reshape(len(idx), -1)
    b_i = np.argmax(b_sc, axis=1)
    h_i = np.argmax(h_sc, axis=1)
    b_mx = b_sc[np.arange(len(idx)), b_i]
    h_mx = h_sc[np.arange(len(idx)), h_i]
    use_h = h_mx >= b_mx
    mx = np.maximum(b_mx, h_mx)
    top_i = np.where(use_h, h_i, b_i)
    order = np.argsort(-mx)[:n_mine]
    rois = np.empty((len(order), ROI_SIZE, ROI_SIZE), dtype=np.uint8)
    for k, j in enumerate(order):
        gy, gx = int(top_i[j] // 48), int(top_i[j] % 48)
        if use_h[j]:
            side = int(np.clip(int(bird_extent_int(np.array([out[j, 8, gy, gx]]))[0]) * 2, 24, 128))
        else:
            bw = int(bird_extent_int(np.array([out[j, 3, gy, gx]]))[0])
            bh = int(bird_extent_int(np.array([out[j, 4, gy, gx]]))[0])
            side = int(np.clip(max(bw, bh), 24, 128))
        roi, _, _, _ = crop_roi_48_int(np.asarray(neg_frames[idx[j]], np.uint8), gx * 8 + 4, gy * 8 + 4, side)
        rois[k] = roi
    return rois


def _stage2_loss(out: torch.Tensor, targets: np.ndarray, is_neg: np.ndarray, device: torch.device) -> torch.Tensor:
    b_n = len(targets)
    h_hm = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    e_hm = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    h_reg = np.zeros((b_n, 3, S2_GRID, S2_GRID), dtype=np.float32)
    e_reg = np.zeros((b_n, 2, S2_GRID, S2_GRID), dtype=np.float32)
    h_m = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    e_m = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    vis_t = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    yy, xx = np.mgrid[0:S2_GRID, 0:S2_GRID]
    for i in range(b_n):
        if is_neg[i]:
            continue
        hx, hy, hs, ex, ey, ev = targets[i]
        if hs > 2.0 and 0 <= hx < ROI_SIZE and 0 <= hy < ROI_SIZE:
            gx, gy = int(np.clip(hx / 2.0, 0, S2_GRID - 1)), int(np.clip(hy / 2.0, 0, S2_GRID - 1))
            h_hm[i] = np.exp(-0.5 * (((xx - gx) / 1.5) ** 2 + ((yy - gy) / 1.5) ** 2))
            h_hm[i, gy, gx] = 1.0
            h_m[i, gy, gx] = 1.0
            # Firmware bird_ts_exp_q4 decodes hs_px = exp(log_s) * side / 24 -> in 48x48 ROI pixels: hs = 2.0 * exp(log_s).
            h_reg[i, :, gy, gx] = [
                np.clip((hx - gx * 2.0) / 2.0, 0.02, 0.98),
                np.clip((hy - gy * 2.0) / 2.0, 0.02, 0.98),
                np.clip(math.log(max(hs, 2.0) / 2.0), -2.0, 4.0),
            ]
        if ev > 0.5:
            gx, gy = int(np.clip(ex / 2.0, 0, S2_GRID - 1)), int(np.clip(ey / 2.0, 0, S2_GRID - 1))
            e_hm[i] = np.exp(-0.5 * (((xx - gx) / 1.0) ** 2 + ((yy - gy) / 1.0) ** 2))
            e_hm[i, gy, gx] = 1.0
            e_m[i, gy, gx] = 1.0
            vis_t[i, gy, gx] = 1.0
            e_reg[i, :, gy, gx] = [np.clip((ex - gx * 2.0) / 2.0, 0.02, 0.98), np.clip((ey - gy * 2.0) / 2.0, 0.02, 0.98)]

    h_hm_t, e_hm_t, h_reg_t, e_reg_t, h_m_t, e_m_t, vis_tt = [torch.from_numpy(a).to(device) for a in (h_hm, e_hm, h_reg, e_reg, h_m, e_m, vis_t)]

    def _foc(lg, hm):
        lg = lg.clamp(-12.0, 12.0)
        p = torch.sigmoid(lg)
        pos = hm >= 0.999
        return (-((1.0 - p).pow(2) * F.logsigmoid(lg) * pos.float()).sum() - (p.pow(2) * F.logsigmoid(-lg) * (1.0 - hm).pow(4) * (~pos).float()).sum()) / pos.float().sum().clamp_min(1.0)

    vis_lg = out[:, 7].clamp(-12.0, 12.0)
    vis_neg = 0.04 * (F.binary_cross_entropy_with_logits(vis_lg, vis_tt, reduction="none") * (1.0 - e_m_t)).mean()
    vis_pos = (F.binary_cross_entropy_with_logits(vis_lg, torch.ones_like(vis_lg), reduction="none") * e_m_t).sum() / e_m_t.sum().clamp_min(1.0) if e_m_t.sum() > 0 else vis_neg.new_tensor(0.0)
    loss = _foc(out[:, 0], h_hm_t) + _foc(out[:, 4], e_hm_t) + vis_pos + vis_neg
    if h_m_t.sum() > 0:
        ph = torch.stack([torch.sigmoid(out[:, 1]), torch.sigmoid(out[:, 2]), out[:, 3]], dim=1)
        loss = loss + (F.smooth_l1_loss(ph, h_reg_t, reduction="none").sum(dim=1) * h_m_t).sum() / h_m_t.sum().clamp_min(1.0)
    if e_m_t.sum() > 0:
        pe = torch.stack([torch.sigmoid(out[:, 5]), torch.sigmoid(out[:, 6])], dim=1)
        loss = loss + (F.smooth_l1_loss(pe, e_reg_t, reduction="none").sum(dim=1) * e_m_t).sum() / e_m_t.sum().clamp_min(1.0)
    return loss


def main() -> None:
    ap = argparse.ArgumentParser(description="Mine 48x48 ROIs and train Stage 2 Bird head+eye refiner.")
    ap.add_argument("--data-dir", type=Path, required=True)
    ap.add_argument("--stage1", type=Path, required=True, help="Trained Stage 1 checkpoint (.pt).")
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--epochs", type=int, default=32)
    ap.add_argument("--steps", type=int, default=240)
    ap.add_argument("--batch", type=int, default=128)
    ap.add_argument("--lr", type=float, default=1.5e-3)
    ap.add_argument("--qat-epochs", type=int, default=6)
    ap.add_argument("--qat-lr", type=float, default=4e-5)
    ap.add_argument("--seed", type=int, default=2702)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    torch.manual_seed(args.seed)
    rng = np.random.default_rng(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    pos_fr = np.load(args.data_dir / "train_pos-frames.npy", mmap_mode="r")
    pos_lb = np.load(args.data_dir / "train_pos-labels.npy")
    neg_fr = np.load(args.data_dir / "train_neg-frames.npy", mmap_mode="r")
    cal_fr = np.load(args.data_dir / "cub_cal-frames.npy", mmap_mode="r")
    cal_lb = np.load(args.data_dir / "cub_cal-labels.npy")
    cal_neg = np.load(args.data_dir / "cross_cal_neg-frames.npy", mmap_mode="r")
    if len(pos_fr) == 0 or len(neg_fr) == 0 or len(cal_fr) == 0 or len(cal_neg) == 0:
        raise RuntimeError("Prepared dataset splits must be non-empty (check prepare.py output).")
    neg_rois = _mine_neg_rois(args.stage1, neg_fr, n_mine=min(8000, len(neg_fr)), device=device, rng=rng)
    cal_neg_rois = _mine_neg_rois(args.stage1, cal_neg, n_mine=min(1024, len(cal_neg)), device=device, rng=np.random.default_rng(args.seed + 1))
    cal_rng = np.random.default_rng(args.seed + 2)
    cal_pos_rois = np.stack([_sample_pos_roi(np.asarray(cal_fr[i], np.uint8), cal_lb[i], cal_rng)[0] for i in range(len(cal_fr))], axis=0)

    def _eval_stage2_cal(m: BirdStage2) -> tuple[float, dict]:
        r2 = FixedBirdStage2Runner(m, device)
        aud = r2.audit
        if aud["min_weight_shift"] < 11:
            return -1.0, aud
        op = r2.infer_rois(cal_pos_rois, batch_size=256)
        on = r2.infer_rois(cal_neg_rois, batch_size=256)
        sp = np.maximum(op[:, 0].max((1, 2)), op[:, 4].max((1, 2)))
        sn = np.maximum(on[:, 0].max((1, 2)), on[:, 4].max((1, 2)))
        rec = float((sp >= int(np.quantile(sn, 0.95))).mean())
        return rec, aud

    model = BirdStage2().to(device)
    ema = copy.deepcopy(model).to(device)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=2e-4)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=args.epochs * args.steps, eta_min=args.lr * 0.05)

    def _batch():
        n_pos = args.batch // 2
        rois = np.empty((args.batch, ROI_SIZE, ROI_SIZE), dtype=np.uint8)
        tgts = np.zeros((args.batch, 6), dtype=np.float32)
        isn = np.zeros(args.batch, dtype=np.bool_)
        for i in range(n_pos):
            pi = int(rng.integers(len(pos_fr)))
            rois[i], tgts[i] = _sample_pos_roi(np.asarray(pos_fr[pi], np.uint8), pos_lb[pi], rng)
        for i in range(n_pos, args.batch):
            ni = int(rng.integers(len(neg_rois)))
            rois[i] = neg_rois[ni]
            isn[i] = True
        return rois, tgts, isn

    best_path = args.out_dir / "stage2_best.pt"
    best_rec = -1.0
    step = 0
    for ep in range(1, args.epochs + 1):
        t0 = time.time()
        model.train()
        lsum = 0.0
        for _ in range(args.steps):
            rois, tgts, isn = _batch()
            x = (torch.from_numpy(rois).to(device, dtype=torch.float32).unsqueeze(1) - 128.0) / 128.0
            opt.zero_grad(set_to_none=True)
            loss = _stage2_loss(model(x), tgts, isn, device) + 0.05 * shift_safe_folded_weight_reg(model, 12.5)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            opt.step()
            sched.step()
            step += 1
            update_ema(ema, model, min(0.996, 1.0 - 1.0 / (step + 10.0)))
            lsum += float(loss.item())
        if ep % 4 == 0 or ep == args.epochs:
            rec, aud = _eval_stage2_cal(ema)
            print(f"Ep {ep:02d}/{args.epochs} ({time.time()-t0:.1f}s) loss={lsum/args.steps:.3f} cal_rec@5%={rec*100:.2f}% sh={aud['min_weight_shift']} acc={aud['max_acc_utilization_pct']:.1f}%", flush=True)
            if rec > best_rec and aud["min_weight_shift"] >= 11:
                best_rec = rec
                torch.save({"model": copy.deepcopy(ema.state_dict()), "epoch": ep, "cal_rec": rec}, best_path)

    if args.qat_epochs > 0 and best_path.exists():
        ck = torch.load(best_path, map_location="cpu", weights_only=False)
        qm = BirdStage2().to(device).eval()
        qm.load_state_dict(ck["model"])
        qm.enable_qat(True)
        qema = copy.deepcopy(qm).to(device).eval()
        opt_q = torch.optim.AdamW(qm.parameters(), lr=args.qat_lr, weight_decay=1e-4)
        qstep = 0
        for qep in range(1, args.qat_epochs + 1):
            qm.eval()
            for _ in range(max(120, args.steps // 2)):
                rois, tgts, isn = _batch()
                x = (torch.from_numpy(rois).to(device, dtype=torch.float32).unsqueeze(1) - 128.0) / 128.0
                opt_q.zero_grad(set_to_none=True)
                loss = _stage2_loss(qm(x), tgts, isn, device) + 0.05 * shift_safe_folded_weight_reg(qm, 12.5)
                loss.backward()
                torch.nn.utils.clip_grad_norm_(qm.parameters(), 2.0)
                opt_q.step()
                qstep += 1
                update_ema(qema, qm, min(0.99, 1.0 - 1.0 / (qstep + 10.0)))
            rec_e, aud_e = _eval_stage2_cal(qema)
            rec_r, aud_r = _eval_stage2_cal(qm)
            rec, src_m, aud = (rec_e, qema, aud_e) if rec_e >= rec_r else (rec_r, qm, aud_r)
            print(f"QAT {qep:02d}/{args.qat_epochs} cal_rec@5%={rec*100:.2f}% sh={aud['min_weight_shift']} acc={aud['max_acc_utilization_pct']:.1f}%", flush=True)
            if rec >= best_rec and aud["min_weight_shift"] >= 11:
                best_rec = rec
                torch.save({"model": copy.deepcopy(src_m.state_dict()), "epoch": qep, "cal_rec": rec, "phase": "qat"}, best_path)

    if not best_path.exists():
        raise RuntimeError("No Stage 2 checkpoint satisfied min_weight_shift >= 11.")
    (args.out_dir / "stage2_summary.json").write_text(json.dumps({"checkpoint": str(best_path), "best_cal_rec": best_rec}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
