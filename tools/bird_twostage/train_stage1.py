# SPDX-License-Identifier: MIT
"""Train and QAT Stage 1 (19-layer 8ch S8 RepDW) for two-stage Bird AF."""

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

from model import BirdStage1, FixedBirdStage1Runner, deploy_stage1, extract_s8_features_gpu_q9
from q9_ops import IMAGE_H, IMAGE_W, S8_H, S8_W, shift_safe_folded_weight_reg, update_ema


def _augment_pair(img: np.ndarray, lbl: np.ndarray, rng: np.random.Generator):
    out = img.copy()
    y = lbl.copy()
    if rng.random() < 0.5:
        out = out[:, ::-1].copy()
        if y[2] > y[0]:
            y[0], y[2] = IMAGE_W - y[2], IMAGE_W - y[0]
        if y[6] > 0:
            y[4] = IMAGE_W - y[4]
        if y[9] > 0:
            y[7] = IMAGE_W - y[7]
    x = out.astype(np.float32) * rng.uniform(0.75, 1.25) + rng.uniform(-18.0, 18.0)
    if rng.random() < 0.25:
        x = x + rng.normal(0.0, rng.uniform(0.8, 3.0), size=x.shape).astype(np.float32)
    return np.clip(x, 0.0, 255.0).astype(np.uint8), y


def _encode_targets(labels: np.ndarray, is_neg: np.ndarray, device: torch.device):
    b_n = len(labels)
    b_hm = np.zeros((b_n, S8_H, S8_W), dtype=np.float32)
    h_hm = np.zeros((b_n, S8_H, S8_W), dtype=np.float32)
    s_hm = np.zeros((b_n, S8_H, S8_W), dtype=np.float32)
    b_reg = np.zeros((b_n, 4, S8_H, S8_W), dtype=np.float32)
    h_reg = np.zeros((b_n, 3, S8_H, S8_W), dtype=np.float32)
    s_reg = np.zeros((b_n, 2, S8_H, S8_W), dtype=np.float32)
    b_m = np.zeros((b_n, S8_H, S8_W), dtype=np.float32)
    h_m = np.zeros((b_n, S8_H, S8_W), dtype=np.float32)
    s_m = np.zeros((b_n, S8_H, S8_W), dtype=np.float32)
    yy, xx = np.mgrid[0:S8_H, 0:S8_W]

    for i in range(b_n):
        if is_neg[i]:
            continue
        x0, y0, x1, y1, hx, hy, hs, _, _, _ = labels[i]
        bw, bh = x1 - x0, y1 - y0
        if bw >= 4.0 and bh >= 4.0:
            cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
            gx, gy = int(np.clip(cx / 8.0, 0, S8_W - 1)), int(np.clip(cy / 8.0, 0, S8_H - 1))
            sx, sy = max(0.8, min(2.0, bw / 48.0)), max(0.8, min(2.0, bh / 48.0))
            b_hm[i] = np.maximum(b_hm[i], np.exp(-0.5 * (((xx - gx) / sx) ** 2 + ((yy - gy) / sy) ** 2)))
            b_hm[i, gy, gx] = 1.0
            b_m[i, gy, gx] = 1.0
            b_reg[i, :, gy, gx] = [
                np.clip((cx - gx * 8.0) / 8.0, 0.02, 0.98),
                np.clip((cy - gy * 8.0) / 8.0, 0.02, 0.98),
                np.clip(math.log(max(bw, 4.0) / 8.0), -2.0, 4.0),
                np.clip(math.log(max(bh, 4.0) / 8.0), -2.0, 4.0),
            ]
            if max(bw, bh) < 32.0:
                s_hm[i] = np.maximum(s_hm[i], np.exp(-0.5 * (((xx - gx) / 0.9) ** 2 + ((yy - gy) / 0.9) ** 2)))
                s_hm[i, gy, gx] = 1.0
                s_m[i, gy, gx] = 1.0
                s_reg[i, :, gy, gx] = [
                    np.clip((cx - gx * 8.0) / 8.0, 0.02, 0.98),
                    np.clip((cy - gy * 8.0) / 8.0, 0.02, 0.98),
                ]
        if hs >= 4.0:
            gx, gy = int(np.clip(hx / 8.0, 0, S8_W - 1)), int(np.clip(hy / 8.0, 0, S8_H - 1))
            rad = max(0.75, min(1.8, hs / 32.0))
            h_hm[i] = np.maximum(h_hm[i], np.exp(-0.5 * (((xx - gx) / rad) ** 2 + ((yy - gy) / rad) ** 2)))
            h_hm[i, gy, gx] = 1.0
            h_m[i, gy, gx] = 1.0
            h_reg[i, :, gy, gx] = [
                np.clip((hx - gx * 8.0) / 8.0, 0.02, 0.98),
                np.clip((hy - gy * 8.0) / 8.0, 0.02, 0.98),
                np.clip(math.log(max(hs, 4.0) / 8.0), -2.0, 3.5),
            ]

    return tuple(torch.from_numpy(a).to(device) for a in (b_hm, h_hm, s_hm, b_reg, h_reg, s_reg, b_m, h_m, s_m, is_neg.astype(np.float32)))


def _focal(logits: torch.Tensor, hm: torch.Tensor) -> torch.Tensor:
    lg = logits.clamp(-12.0, 12.0)
    p = torch.sigmoid(lg)
    pos = hm >= 0.999
    n_pos = pos.float().sum().clamp_min(1.0)
    l_p = -((1.0 - p).pow(2.0) * F.logsigmoid(lg) * pos.float()).sum()
    l_n = -(p.pow(2.0) * F.logsigmoid(-lg) * (1.0 - hm).pow(4.0) * (~pos).float()).sum()
    return (l_p + l_n) / n_pos


def compute_stage1_loss(out: torch.Tensor, tgt) -> torch.Tensor:
    b_hm, h_hm, s_hm, b_reg, h_reg, s_reg, b_m, h_m, s_m, is_neg = tgt
    loss = _focal(out[:, 0], b_hm) + _focal(out[:, 5], h_hm) + 0.5 * _focal(out[:, 9], s_hm)
    if b_m.sum() > 0:
        pred_b = torch.stack([torch.sigmoid(out[:, 1]), torch.sigmoid(out[:, 2]), out[:, 3], out[:, 4]], dim=1)
        loss = loss + (F.smooth_l1_loss(pred_b, b_reg, reduction="none").sum(dim=1) * b_m).sum() / b_m.sum().clamp_min(1.0)
    if h_m.sum() > 0:
        pred_h = torch.stack([torch.sigmoid(out[:, 6]), torch.sigmoid(out[:, 7]), out[:, 8]], dim=1)
        loss = loss + (F.smooth_l1_loss(pred_h, h_reg, reduction="none").sum(dim=1) * h_m).sum() / h_m.sum().clamp_min(1.0)
    if s_m.sum() > 0:
        pred_s = torch.stack([torch.sigmoid(out[:, 10]), torch.sigmoid(out[:, 11])], dim=1)
        loss = loss + 0.5 * (F.smooth_l1_loss(pred_s, s_reg, reduction="none").sum(dim=1) * s_m).sum() / s_m.sum().clamp_min(1.0)
    neg_mask = is_neg > 0.5
    if neg_mask.any():
        neg_pk = torch.maximum(out[neg_mask, 0], out[neg_mask, 5]).clamp(-12.0, 12.0).flatten(1).topk(2, dim=1).values
        loss = loss + 0.15 * F.softplus(neg_pk + 1.5).mean()
    return loss


def main() -> None:
    ap = argparse.ArgumentParser(description="Train Stage 1 (19-layer 8ch S8 RepDW) for two-stage Bird AF.")
    ap.add_argument("--data-dir", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--epochs", type=int, default=38)
    ap.add_argument("--steps", type=int, default=280)
    ap.add_argument("--batch", type=int, default=96)
    ap.add_argument("--lr", type=float, default=1.5e-3)
    ap.add_argument("--qat-epochs", type=int, default=6)
    ap.add_argument("--qat-lr", type=float, default=4e-5)
    ap.add_argument("--seed", type=int, default=2701)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    torch.manual_seed(args.seed)
    rng = np.random.default_rng(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    pos_fr = np.load(args.data_dir / "train_pos-frames.npy", mmap_mode="r")
    pos_lb = np.load(args.data_dir / "train_pos-labels.npy")
    neg_fr = np.load(args.data_dir / "train_neg-frames.npy", mmap_mode="r")
    cal_fr = np.load(args.data_dir / "cub_cal-frames.npy", mmap_mode="r")
    cal_neg = np.load(args.data_dir / "cross_cal_neg-frames.npy", mmap_mode="r")
    if len(pos_fr) == 0 or len(neg_fr) == 0 or len(cal_fr) == 0 or len(cal_neg) == 0:
        raise RuntimeError(
            f"Empty dataset split in {args.data_dir}: "
            f"pos={len(pos_fr)} neg={len(neg_fr)} cal_pos={len(cal_fr)} cal_neg={len(cal_neg)}"
        )

    model = BirdStage1(deploy=False).to(device)
    ema = copy.deepcopy(model).to(device)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=2e-4)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=args.epochs * args.steps, eta_min=args.lr * 0.05)

    def _batch():
        n_pos = args.batch // 2
        fr = np.empty((args.batch, IMAGE_H, IMAGE_W), dtype=np.uint8)
        lb = np.zeros((args.batch, 10), dtype=np.float32)
        isn = np.zeros(args.batch, dtype=np.bool_)
        for i in range(n_pos):
            pi = int(rng.integers(len(pos_fr)))
            fr[i], lb[i] = _augment_pair(np.asarray(pos_fr[pi], np.uint8), pos_lb[pi], rng)
        for i in range(n_pos, args.batch):
            ni = int(rng.integers(len(neg_fr)))
            fr[i], _ = _augment_pair(np.asarray(neg_fr[ni], np.uint8), np.zeros(10, np.float32), rng)
            isn[i] = True
        return fr, lb, isn

    best_score = -1e9
    best_path = args.out_dir / "stage1_best.pt"
    step = 0
    for ep in range(1, args.epochs + 1):
        t_ep = time.time()
        model.train()
        lsum = 0.0
        for _ in range(args.steps):
            fr, lb, isn = _batch()
            feats = extract_s8_features_gpu_q9(torch.from_numpy(fr).to(device))
            tgt = _encode_targets(lb, isn, device)
            opt.zero_grad(set_to_none=True)
            loss = compute_stage1_loss(model(feats), tgt) + 0.05 * shift_safe_folded_weight_reg(model, 12.5)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            opt.step()
            sched.step()
            step += 1
            update_ema(ema, model, min(0.996, 1.0 - 1.0 / (step + 10.0)))
            lsum += float(loss.item())
        if ep % 4 == 0 or ep == args.epochs:
            runner = FixedBirdStage1Runner(ema, device)
            aud = runner.audit
            if aud["min_weight_shift"] >= 11:
                o_pos = runner.infer_frames(cal_fr)
                o_neg = runner.infer_frames(cal_neg)
                sp = np.maximum(o_pos[:, 0].max((1, 2)), o_pos[:, 5].max((1, 2)))
                sn = np.maximum(o_neg[:, 0].max((1, 2)), o_neg[:, 5].max((1, 2)))
                gate = int(np.quantile(sn, 0.95))
                rec = float((sp >= gate).mean())
                print(f"Ep {ep:02d}/{args.epochs} ({time.time()-t_ep:.1f}s) loss={lsum/args.steps:.3f} cal_rec@5%={rec*100:.2f}% sh={aud['min_weight_shift']}", flush=True)
                if rec > best_score:
                    best_score = rec
                    torch.save({"model": copy.deepcopy(deploy_stage1(ema).state_dict()), "epoch": ep, "cal_rec": rec}, best_path)

    if args.qat_epochs > 0 and best_path.exists():
        ck = torch.load(best_path, map_location="cpu", weights_only=False)
        qm = BirdStage1(deploy=True).to(device).eval()
        qm.load_state_dict(ck["model"])
        qm.enable_qat(True)
        q_ema = copy.deepcopy(qm).to(device).eval()
        opt_q = torch.optim.AdamW(qm.parameters(), lr=args.qat_lr, weight_decay=1e-4)
        q_step = 0
        for qep in range(1, args.qat_epochs + 1):
            qm.eval()
            for _ in range(max(120, args.steps // 2)):
                fr, lb, isn = _batch()
                feats = extract_s8_features_gpu_q9(torch.from_numpy(fr).to(device))
                tgt = _encode_targets(lb, isn, device)
                opt_q.zero_grad(set_to_none=True)
                loss = compute_stage1_loss(qm(feats), tgt) + 0.05 * shift_safe_folded_weight_reg(qm, 12.5)
                loss.backward()
                torch.nn.utils.clip_grad_norm_(qm.parameters(), 2.0)
                opt_q.step()
                q_step += 1
                update_ema(q_ema, qm, min(0.99, 1.0 - 1.0 / (q_step + 10.0)))
            for tag, cand in (("raw", qm), ("ema", q_ema)):
                runner = FixedBirdStage1Runner(cand, device)
                if runner.audit["min_weight_shift"] >= 11:
                    o_pos = runner.infer_frames(cal_fr)
                    o_neg = runner.infer_frames(cal_neg)
                    sp = np.maximum(o_pos[:, 0].max((1, 2)), o_pos[:, 5].max((1, 2)))
                    sn = np.maximum(o_neg[:, 0].max((1, 2)), o_neg[:, 5].max((1, 2)))
                    rec = float((sp >= int(np.quantile(sn, 0.95))).mean())
                    print(f"QAT {qep:02d}/{args.qat_epochs} [{tag}] cal_rec@5%={rec*100:.2f}%", flush=True)
                    if rec >= best_score:
                        best_score = rec
                        torch.save({"model": copy.deepcopy(cand.state_dict()), "epoch": qep, "cal_rec": rec, "phase": f"qat_{tag}"}, best_path)

    if not best_path.exists():
        raise RuntimeError("No shift-safe Stage 1 checkpoint (min_weight_shift >= 11) was saved.")

    (args.out_dir / "stage1_summary.json").write_text(json.dumps({"best_cal_rec": best_score}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
