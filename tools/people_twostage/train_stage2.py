# SPDX-License-Identifier: MIT
"""Mine firmware-aligned 48x48 ROIs and train/QAT Stage 2 (14-layer rectangular head + dual-eye refiner)."""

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
    EXTENT_BASE_P3,
    EXTENT_BASE_P4,
    FixedPeopleStage1Runner,
    FixedPeopleStage2Runner,
    PeopleStage1S4,
    PeopleStage2Rect,
    ROI_SIZE,
    S2_GRID,
    apply_portrait_gain_u8,
    box_to_side_int,
    crop_roi_48_int,
    decode_s1_cell_box,
)
from q9_ops import shift_safe_folded_weight_reg, update_ema
from train_stage1 import CSRRecs


def _rois_to_unshuffle_gpu(rois_u8: np.ndarray, device: torch.device) -> torch.Tensor:
    q = 4.0 * (torch.from_numpy(rois_u8).to(device, dtype=torch.float32) - 128.0) / 512.0
    return torch.stack([q[:, 0::2, 0::2], q[:, 0::2, 1::2], q[:, 1::2, 0::2], q[:, 1::2, 1::2]], dim=1)


def _sample_pos_roi(frame_u8: np.ndarray, recs: np.ndarray, rng: np.random.Generator, augment: bool = True):
    gained = apply_portrait_gain_u8(frame_u8)
    row = recs[int(rng.integers(len(recs)))] if augment else recs[0]
    x0, y0, x1, y1, is_face, lx, ly, lv, rx, ry, rv = map(float, row[:11])
    has_eye = float(row[11]) if len(row) >= 12 else (1.0 if (lv > 0.5 or rv > 0.5) else 0.0)
    bw, bh = max(4.0, x1 - x0), max(4.0, y1 - y0)
    base_side = float(box_to_side_int(int(round(bw)), int(round(bh)), is_head=is_face < 0.5))
    if augment:
        cx = 0.5 * (x0 + x1) + rng.uniform(-0.15, 0.15) * bw
        cy = 0.5 * (y0 + y1) + rng.uniform(-0.15, 0.15) * bh
        side = float(np.clip(base_side * rng.uniform(0.85, 1.25), 20.0, 224.0))
    else:
        cx, cy, side = 0.5 * (x0 + x1), 0.5 * (y0 + y1), base_side
    roi, left, top, s = crop_roi_48_int(gained, cx, cy, int(round(side)))
    sc = ROI_SIZE / float(s)
    rx0, ry0, rx1, ry1 = (x0 - left) * sc, (y0 - top) * sc, (x1 - left) * sc, (y1 - top) * sc
    rlx, rly = (lx - left) * sc, (ly - top) * sc
    rrx, rry = (rx - left) * sc, (ry - top) * sc
    rlv = 1.0 if (lv > 0.5 and 0 <= rlx < ROI_SIZE and 0 <= rly < ROI_SIZE) else 0.0
    rrv = 1.0 if (rv > 0.5 and 0 <= rrx < ROI_SIZE and 0 <= rry < ROI_SIZE) else 0.0
    if augment:
        if rng.random() < 0.5:
            roi = roi[:, ::-1].copy()
            rx0, rx1 = ROI_SIZE - rx1, ROI_SIZE - rx0
            rlx, rly, rlv, rrx, rry, rrv = ROI_SIZE - rrx, rry, rrv, ROI_SIZE - rlx, rly, rlv
        roi = np.clip(roi.astype(np.float32) * rng.uniform(0.8, 1.2) + rng.uniform(-12.0, 12.0), 0, 255).astype(np.uint8)
    return roi, np.array([rx0, ry0, rx1, ry1, rlx, rly, rlv, rrx, rry, rrv, has_eye], dtype=np.float32)


def _mine_neg_rois(stage1_path: Path, neg_frames, n_mine: int, device: torch.device, rng: np.random.Generator) -> np.ndarray:
    ck = torch.load(stage1_path, map_location="cpu", weights_only=False)
    sd = ck["model"] if isinstance(ck, dict) and "model" in ck else ck
    m1 = PeopleStage1S4(s4_ch=16, p3_ch=24, p6_ch=96, use_s4_dw=True, use_p3_smooth=True, dual_head=True, deploy=not any("rbr_3x3" in k for k in sd)).eval()
    m1.load_state_dict(sd, strict=True)
    r1 = FixedPeopleStage1Runner(m1, device)
    idx = rng.choice(len(neg_frames), size=min(len(neg_frames), max(n_mine * 2, 2000)), replace=False)
    gained = np.stack([apply_portrait_gain_u8(np.asarray(neg_frames[i], np.uint8)) for i in idx], axis=0)
    o3, o4 = r1.infer_frames(gained, batch_size=128)
    cands = []
    for j in range(len(idx)):
        # Pick top candidate across both P3 (48x32) and P4 (24x16) and both head/face channels.
        best = (-10**9, 192.0, 128.0, 48)
        for o_map, gw, stride, ext_base in ((o3[j], 48, 8, EXTENT_BASE_P3), (o4[j], 24, 16, EXTENT_BASE_P4)):
            for ch_off, is_head in ((0, True), (5, False)):
                sc_map = o_map[ch_off].reshape(-1)
                ti = int(np.argmax(sc_map))
                sv = int(sc_map[ti])
                if sv > best[0]:
                    gy, gx = ti // gw, ti % gw
                    cx, cy, w, h = decode_s1_cell_box(o_map[ch_off : ch_off + 5, gy, gx], gx, gy, stride, ext_base)
                    best = (sv, cx, cy, box_to_side_int(w, h, is_head=is_head))
        cands.append((best[0], j, best[1], best[2], best[3]))
    cands.sort(key=lambda t: -t[0])
    chosen = cands[:n_mine]
    rois = np.empty((len(chosen), ROI_SIZE, ROI_SIZE), dtype=np.uint8)
    for k, (_, j, cx, cy, side) in enumerate(chosen):
        roi, _, _, _ = crop_roi_48_int(gained[j], cx, cy, side)
        rois[k] = roi
    return rois


def _stage2_loss(out: torch.Tensor, tgts: np.ndarray, is_neg: np.ndarray, device: torch.device) -> torch.Tensor:
    b_n = len(tgts)
    o_hm = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    l_hm = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    r_hm = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    o_reg = np.zeros((b_n, 4, S2_GRID, S2_GRID), dtype=np.float32)
    l_reg = np.zeros((b_n, 2, S2_GRID, S2_GRID), dtype=np.float32)
    r_reg = np.zeros((b_n, 2, S2_GRID, S2_GRID), dtype=np.float32)
    o_m = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    l_m = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    r_m = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    lv_t = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    rv_t = np.zeros((b_n, S2_GRID, S2_GRID), dtype=np.float32)
    eye_sup = np.zeros(b_n, dtype=np.bool_)
    yy, xx = np.mgrid[0:S2_GRID, 0:S2_GRID]

    for i in range(b_n):
        if is_neg[i]:
            eye_sup[i] = True
            continue
        x0, y0, x1, y1, lx, ly, lv, rx, ry, rv, has_eye = tgts[i]
        bw, bh = max(2.0, x1 - x0), max(2.0, y1 - y0)
        cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        if 0 <= cx < ROI_SIZE and 0 <= cy < ROI_SIZE:
            gx, gy = int(np.clip(cx / 2.0, 0, S2_GRID - 1)), int(np.clip(cy / 2.0, 0, S2_GRID - 1))
            o_hm[i] = np.exp(-0.5 * (((xx - gx) / 1.5) ** 2 + ((yy - gy) / 1.5) ** 2))
            o_hm[i, gy, gx] = 1.0
            o_m[i, gy, gx] = 1.0
            o_reg[i, :, gy, gx] = [
                np.clip((cx / 2.0 - gx + 0.5) / 2.0, 0.02, 0.98),
                np.clip((cy / 2.0 - gy + 0.5) / 2.0, 0.02, 0.98),
                np.clip(math.log(max(bw, 4.0) / 24.0), -2.5, 1.5),
                np.clip(math.log(max(bh, 4.0) / 24.0), -2.5, 1.5),
            ]
        if has_eye > 0.5:
            eye_sup[i] = True
            if lv > 0.5:
                gx, gy = int(np.clip(lx / 2.0, 0, S2_GRID - 1)), int(np.clip(ly / 2.0, 0, S2_GRID - 1))
                l_hm[i] = np.exp(-0.5 * (((xx - gx) / 1.0) ** 2 + ((yy - gy) / 1.0) ** 2))
                l_hm[i, gy, gx] = 1.0
                l_m[i, gy, gx] = 1.0
                lv_t[i, gy, gx] = 1.0
                l_reg[i, :, gy, gx] = [np.clip((lx - gx * 2.0) / 2.0, 0.02, 0.98), np.clip((ly - gy * 2.0) / 2.0, 0.02, 0.98)]
            if rv > 0.5:
                gx, gy = int(np.clip(rx / 2.0, 0, S2_GRID - 1)), int(np.clip(ry / 2.0, 0, S2_GRID - 1))
                r_hm[i] = np.exp(-0.5 * (((xx - gx) / 1.0) ** 2 + ((yy - gy) / 1.0) ** 2))
                r_hm[i, gy, gx] = 1.0
                r_m[i, gy, gx] = 1.0
                rv_t[i, gy, gx] = 1.0
                r_reg[i, :, gy, gx] = [np.clip((rx - gx * 2.0) / 2.0, 0.02, 0.98), np.clip((ry - gy * 2.0) / 2.0, 0.02, 0.98)]

    ts = [torch.from_numpy(a).to(device) for a in (o_hm, l_hm, r_hm, o_reg, l_reg, r_reg, o_m, l_m, r_m, lv_t, rv_t)]
    o_hmt, l_hmt, r_hmt, o_rt, l_rt, r_rt, o_mt, l_mt, r_mt, lvt, rvt = ts
    eye_sup_t = torch.from_numpy(eye_sup).to(device)

    def _foc(lg, hm):
        lg = lg.clamp(-12.0, 12.0)
        p = torch.sigmoid(lg)
        pos = hm >= 0.999
        return (-((1.0 - p).pow(2) * F.logsigmoid(lg) * pos.float()).sum() - (p.pow(2) * F.logsigmoid(-lg) * (1.0 - hm).pow(4) * (~pos).float()).sum()) / pos.float().sum().clamp_min(1.0)

    loss = _foc(out[:, 0], o_hmt)
    if eye_sup_t.any():
        # Supervise eye heatmaps and visibility only on eye-annotated faces and negatives (not unannotated CrowdHuman heads).
        loss = loss + _foc(out[eye_sup_t, 5], l_hmt[eye_sup_t]) + _foc(out[eye_sup_t, 8], r_hmt[eye_sup_t])
        loss = loss + 0.04 * (
            F.binary_cross_entropy_with_logits(out[eye_sup_t, 11].clamp(-12, 12), lvt[eye_sup_t])
            + F.binary_cross_entropy_with_logits(out[eye_sup_t, 12].clamp(-12, 12), rvt[eye_sup_t])
        )
    if l_mt.sum() > 0:
        loss = loss + 0.5 * (F.binary_cross_entropy_with_logits(out[:, 11].clamp(-12, 12), torch.ones_like(lvt), reduction="none") * l_mt).sum() / l_mt.sum().clamp_min(1.0)
    if r_mt.sum() > 0:
        loss = loss + 0.5 * (F.binary_cross_entropy_with_logits(out[:, 12].clamp(-12, 12), torch.ones_like(rvt), reduction="none") * r_mt).sum() / r_mt.sum().clamp_min(1.0)
    if o_mt.sum() > 0:
        po = torch.stack([torch.sigmoid(out[:, 1]), torch.sigmoid(out[:, 2]), out[:, 3], out[:, 4]], dim=1)
        loss = loss + (F.smooth_l1_loss(po, o_rt, reduction="none").sum(dim=1) * o_mt).sum() / o_mt.sum().clamp_min(1.0)
    if l_mt.sum() > 0:
        pl = torch.stack([torch.sigmoid(out[:, 6]), torch.sigmoid(out[:, 7])], dim=1)
        loss = loss + (F.smooth_l1_loss(pl, l_rt, reduction="none").sum(dim=1) * l_mt).sum() / l_mt.sum().clamp_min(1.0)
    if r_mt.sum() > 0:
        pr = torch.stack([torch.sigmoid(out[:, 9]), torch.sigmoid(out[:, 10])], dim=1)
        loss = loss + (F.smooth_l1_loss(pr, r_rt, reduction="none").sum(dim=1) * r_mt).sum() / r_mt.sum().clamp_min(1.0)
    return loss


def main() -> None:
    ap = argparse.ArgumentParser(description="Mine 48x48 ROIs and train Stage 2 People head+dual-eye refiner.")
    ap.add_argument("--data-dir", type=Path, required=True)
    ap.add_argument("--stage1", type=Path, required=True, help="Trained Stage 1 checkpoint (.pt).")
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--epochs", type=int, default=36)
    ap.add_argument("--steps", type=int, default=260)
    ap.add_argument("--batch", type=int, default=128)
    ap.add_argument("--lr", type=float, default=1.5e-3)
    ap.add_argument("--qat-epochs", type=int, default=6)
    ap.add_argument("--qat-lr", type=float, default=4e-5)
    ap.add_argument("--seed", type=int, default=3002)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    torch.manual_seed(args.seed)
    rng = np.random.default_rng(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    pos_fr = np.load(args.data_dir / "train_pos-frames.npy", mmap_mode="r")
    pos_csr = CSRRecs(args.data_dir, "train_pos")
    neg_fr = np.load(args.data_dir / "train_neg-frames.npy", mmap_mode="r")
    val_wf = np.load(args.data_dir / "val_wf-frames.npy", mmap_mode="r")
    val_wf_csr = CSRRecs(args.data_dir, "val_wf")
    cal_neg = np.load(args.data_dir / "cross_cal_neg-frames.npy", mmap_mode="r")
    if len(pos_fr) == 0 or len(neg_fr) == 0 or len(val_wf) == 0 or len(cal_neg) == 0:
        raise RuntimeError(
            f"Empty dataset split in {args.data_dir}: "
            f"pos={len(pos_fr)} neg={len(neg_fr)} val_wf={len(val_wf)} cal_neg={len(cal_neg)}"
        )

    neg_rois = _mine_neg_rois(args.stage1, neg_fr, n_mine=min(8000, len(neg_fr)), device=device, rng=rng)
    val_neg_rois = _mine_neg_rois(args.stage1, cal_neg, n_mine=min(2000, len(cal_neg)), device=device, rng=np.random.default_rng(args.seed + 1))
    val_pos_list = []
    val_rng = np.random.default_rng(args.seed + 2)
    for i in range(len(val_wf)):
        recs = val_wf_csr.get(i)
        if len(recs) > 0:
            roi, _ = _sample_pos_roi(np.asarray(val_wf[i], np.uint8), recs, val_rng, augment=False)
            val_pos_list.append(roi)
    val_pos_rois = np.stack(val_pos_list, axis=0)

    def _eval_s2(runner: FixedPeopleStage2Runner) -> float:
        op = runner.infer_rois(val_pos_rois)
        on = runner.infer_rois(val_neg_rois)
        sp = op[:, 0].max((1, 2))
        sn = on[:, 0].max((1, 2))
        return float((sp >= int(np.quantile(sn, 0.95))).mean())

    model = PeopleStage2Rect().to(device)
    ema = copy.deepcopy(model).to(device)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=2e-4)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=args.epochs * args.steps, eta_min=args.lr * 0.05)

    def _batch():
        n_pos = args.batch // 2
        rois = np.empty((args.batch, ROI_SIZE, ROI_SIZE), dtype=np.uint8)
        tgts = np.zeros((args.batch, 11), dtype=np.float32)
        isn = np.zeros(args.batch, dtype=np.bool_)
        for i in range(n_pos):
            pi = int(rng.integers(len(pos_fr)))
            rois[i], tgts[i] = _sample_pos_roi(np.asarray(pos_fr[pi], np.uint8), pos_csr.get(pi), rng)
        for i in range(n_pos, args.batch):
            rois[i] = neg_rois[int(rng.integers(len(neg_rois)))]
            isn[i] = True
        return rois, tgts, isn

    best_score = -1e9
    best_path = args.out_dir / "stage2_best.pt"
    step = 0
    for ep in range(1, args.epochs + 1):
        t0 = time.time()
        model.train()
        lsum = 0.0
        for _ in range(args.steps):
            rois, tgts, isn = _batch()
            x = _rois_to_unshuffle_gpu(rois, device)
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
            runner = FixedPeopleStage2Runner(ema, device)
            aud = runner.audit
            if aud["min_weight_shift"] >= 11:
                rec = _eval_s2(runner)
                print(f"Ep {ep:02d}/{args.epochs} ({time.time()-t0:.1f}s) loss={lsum/args.steps:.3f} cal_rec@5%={rec*100:.2f}% sh={aud['min_weight_shift']} acc={aud['max_acc_utilization_pct']:.1f}%", flush=True)
                if rec > best_score:
                    best_score = rec
                    torch.save(copy.deepcopy(ema.state_dict()), best_path)

    if args.qat_epochs > 0 and best_path.exists():
        qm = PeopleStage2Rect().to(device).eval()
        qm.load_state_dict(torch.load(best_path, map_location="cpu", weights_only=True))
        qm.enable_qat(True)
        q_ema = copy.deepcopy(qm).to(device).eval()
        opt_q = torch.optim.AdamW(qm.parameters(), lr=args.qat_lr, weight_decay=1e-4)
        q_step = 0
        for qep in range(1, args.qat_epochs + 1):
            qm.eval()
            for _ in range(max(120, args.steps // 2)):
                rois, tgts, isn = _batch()
                x = _rois_to_unshuffle_gpu(rois, device)
                opt_q.zero_grad(set_to_none=True)
                loss = _stage2_loss(qm(x), tgts, isn, device) + 0.05 * shift_safe_folded_weight_reg(qm, 12.5)
                loss.backward()
                torch.nn.utils.clip_grad_norm_(qm.parameters(), 2.0)
                opt_q.step()
                q_step += 1
                update_ema(q_ema, qm, min(0.99, 1.0 - 1.0 / (q_step + 10.0)))
            for tag, cand in (("raw", qm), ("ema", q_ema)):
                runner = FixedPeopleStage2Runner(cand, device)
                aud = runner.audit
                if aud["min_weight_shift"] >= 11:
                    rec = _eval_s2(runner)
                    print(f"QAT {qep:02d}/{args.qat_epochs} [{tag}] cal_rec@5%={rec*100:.2f}% sh={aud['min_weight_shift']} acc={aud['max_acc_utilization_pct']:.1f}%", flush=True)
                    if rec >= best_score:
                        best_score = rec
                        torch.save(copy.deepcopy(cand.state_dict()), best_path)

    if not best_path.exists():
        raise RuntimeError("No shift-safe Stage 2 checkpoint (min_weight_shift >= 11) was saved.")

    (args.out_dir / "stage2_summary.json").write_text(json.dumps({"best_cal_rec": best_score, "checkpoint": str(best_path)}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
