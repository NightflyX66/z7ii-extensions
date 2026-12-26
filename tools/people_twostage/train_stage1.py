# SPDX-License-Identifier: MIT
"""Train and QAT Stage 1 (21-layer full-frame S4 dual-scale P3/P4) for People AF."""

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
    PeopleStage1S4,
    apply_portrait_gain_gpu,
    apply_portrait_gain_u8,
    deploy_people_stage1,
)
from q9_ops import (
    IMAGE_H,
    IMAGE_W,
    extract_s4_unshuffle_gpu_q9,
    shift_safe_folded_weight_reg,
    update_ema,
)


class CSRRecs:
    def __init__(self, data_dir: Path, prefix: str):
        self.offsets = np.load(data_dir / f"{prefix}-offsets.npy")
        self.recs = np.load(data_dir / f"{prefix}-recs.npy")

    def __len__(self) -> int:
        return len(self.offsets) - 1

    def get(self, idx: int) -> np.ndarray:
        return self.recs[int(self.offsets[idx]) : int(self.offsets[idx + 1])]


def _aug_frame(img: np.ndarray, recs: np.ndarray, rng: np.random.Generator):
    out = img.copy()
    r = recs.copy()
    if rng.random() < 0.5:
        out = out[:, ::-1].copy()
        if len(r):
            r[:, 0], r[:, 2] = IMAGE_W - r[:, 2], IMAGE_W - r[:, 0]
            lx, ly, lv = r[:, 5].copy(), r[:, 6].copy(), r[:, 7].copy()
            rx, ry, rv = r[:, 8].copy(), r[:, 9].copy(), r[:, 10].copy()
            r[:, 5], r[:, 6], r[:, 7] = np.where(rv > 0.5, IMAGE_W - rx, 0.0), ry, rv
            r[:, 8], r[:, 9], r[:, 10] = np.where(lv > 0.5, IMAGE_W - lx, 0.0), ly, lv
    gain = rng.uniform(0.35, 1.30) if rng.random() < 0.25 else rng.uniform(0.75, 1.25)
    x = out.astype(np.float32) * gain + rng.uniform(-16.0, 16.0)
    if rng.random() < 0.25:
        x = x + rng.normal(0.0, rng.uniform(0.8, 3.0), size=x.shape).astype(np.float32)
    return np.clip(x, 0.0, 255.0).astype(np.uint8), r


def _encode_dual_head_face(batch_recs: list[np.ndarray], is_neg: np.ndarray, device: torch.device):
    b_n = len(batch_recs)

    def _pack(gh: int, gw: int, stride: int, min_l: float, max_l: float, ext_base: float):
        h_hm = np.zeros((b_n, gh, gw), dtype=np.float32)
        f_hm = np.zeros((b_n, gh, gw), dtype=np.float32)
        h_reg = np.zeros((b_n, 4, gh, gw), dtype=np.float32)
        f_reg = np.zeros((b_n, 4, gh, gw), dtype=np.float32)
        h_m = np.zeros((b_n, gh, gw), dtype=np.float32)
        f_m = np.zeros((b_n, gh, gw), dtype=np.float32)
        yy, xx = np.mgrid[0:gh, 0:gw]
        for i, recs in enumerate(batch_recs):
            if is_neg[i] or len(recs) == 0:
                continue
            for row in recs:
                x0, y0, x1, y1, is_face = float(row[0]), float(row[1]), float(row[2]), float(row[3]), row[4] > 0.5
                bw, bh = x1 - x0, y1 - y0
                ls = max(bw, bh)
                if not (min_l <= ls <= max_l):
                    continue
                cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
                gx, gy = int(np.clip(cx // stride, 0, gw - 1)), int(np.clip(cy // stride, 0, gh - 1))
                rad = max(0.75, min(2.0, ls / (3.0 * stride)))
                g = np.exp(-0.5 * (((xx - gx) / rad) ** 2 + ((yy - gy) / rad) ** 2))
                tgt_reg = [
                    np.clip((cx / stride - gx + 0.5) / 2.0, 0.02, 0.98),
                    np.clip((cy / stride - gy + 0.5) / 2.0, 0.02, 0.98),
                    np.clip(math.log(max(bw, 4.0) / ext_base), -2.5, 2.5),
                    np.clip(math.log(max(bh, 4.0) / ext_base), -2.5, 2.5),
                ]
                if is_face:
                    f_hm[i] = np.maximum(f_hm[i], g)
                    f_hm[i, gy, gx] = 1.0
                    f_m[i, gy, gx] = 1.0
                    f_reg[i, :, gy, gx] = tgt_reg
                else:
                    h_hm[i] = np.maximum(h_hm[i], g)
                    h_hm[i, gy, gx] = 1.0
                    h_m[i, gy, gx] = 1.0
                    h_reg[i, :, gy, gx] = tgt_reg
        return tuple(torch.from_numpy(a).to(device) for a in (h_hm, f_hm, h_reg, f_reg, h_m, f_m))

    t3 = _pack(32, 48, 8, 4.0, 128.0, EXTENT_BASE_P3)
    t4 = _pack(16, 24, 16, 48.0, 320.0, EXTENT_BASE_P4)
    return t3, t4, torch.from_numpy(is_neg.astype(np.float32)).to(device)


def _scale_loss(out: torch.Tensor, tgt, is_neg: torch.Tensor) -> torch.Tensor:
    h_hm, f_hm, h_reg, f_reg, h_m, f_m = tgt

    def _foc(lg, hm):
        lg = lg.clamp(-12.0, 12.0)
        p = torch.sigmoid(lg)
        pos = hm >= 0.999
        return (-((1.0 - p).pow(2) * F.logsigmoid(lg) * pos.float()).sum() - (p.pow(2) * F.logsigmoid(-lg) * (1.0 - hm).pow(4) * (~pos).float()).sum()) / pos.float().sum().clamp_min(1.0)

    loss = _foc(out[:, 0], h_hm) + _foc(out[:, 5], f_hm)
    if h_m.sum() > 0:
        ph = torch.stack([torch.sigmoid(out[:, 1]), torch.sigmoid(out[:, 2]), out[:, 3], out[:, 4]], dim=1)
        loss = loss + (F.smooth_l1_loss(ph, h_reg, reduction="none").sum(dim=1) * h_m).sum() / h_m.sum().clamp_min(1.0)
    if f_m.sum() > 0:
        pf = torch.stack([torch.sigmoid(out[:, 6]), torch.sigmoid(out[:, 7]), out[:, 8], out[:, 9]], dim=1)
        loss = loss + (F.smooth_l1_loss(pf, f_reg, reduction="none").sum(dim=1) * f_m).sum() / f_m.sum().clamp_min(1.0)
    neg_mask = is_neg > 0.5
    if neg_mask.any():
        neg_pk = torch.maximum(out[neg_mask, 0], out[neg_mask, 5]).clamp(-12.0, 12.0).flatten(1).topk(2, dim=1).values
        loss = loss + 0.15 * F.softplus(neg_pk + 1.5).mean()
    return loss


def main() -> None:
    ap = argparse.ArgumentParser(description="Train Stage 1 (21-layer full-frame S4 dual-scale) for People AF.")
    ap.add_argument("--data-dir", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--epochs", type=int, default=48)
    ap.add_argument("--steps", type=int, default=320)
    ap.add_argument("--batch", type=int, default=96)
    ap.add_argument("--lr", type=float, default=1.5e-3)
    ap.add_argument("--qat-epochs", type=int, default=6)
    ap.add_argument("--qat-lr", type=float, default=3e-5)
    ap.add_argument("--seed", type=int, default=3001)
    args = ap.parse_args()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    torch.manual_seed(args.seed)
    rng = np.random.default_rng(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    pos_fr = np.load(args.data_dir / "train_pos-frames.npy", mmap_mode="r")
    pos_csr = CSRRecs(args.data_dir, "train_pos")
    neg_fr = np.load(args.data_dir / "train_neg-frames.npy", mmap_mode="r")
    cal_neg = np.load(args.data_dir / "cross_cal_neg-frames.npy", mmap_mode="r")
    val_wf = np.load(args.data_dir / "val_wf-frames.npy", mmap_mode="r")
    val_ch_p = args.data_dir / "val_ch-frames.npy"
    val_ch = np.load(val_ch_p, mmap_mode="r") if val_ch_p.exists() else None
    if len(pos_fr) == 0 or len(neg_fr) == 0 or len(val_wf) == 0 or len(cal_neg) == 0:
        raise RuntimeError(
            f"Empty dataset split in {args.data_dir}: "
            f"pos={len(pos_fr)} neg={len(neg_fr)} val_wf={len(val_wf)} cal_neg={len(cal_neg)}"
        )

    def _gain_frames(arr) -> np.ndarray:
        return np.stack([apply_portrait_gain_u8(np.asarray(arr[i], np.uint8)) for i in range(len(arr))], axis=0)

    val_wf_g = _gain_frames(val_wf)
    val_ch_g = _gain_frames(val_ch) if (val_ch is not None and len(val_ch) > 0) else None
    cal_neg_g = _gain_frames(cal_neg)

    def _eval_cal(runner: FixedPeopleStage1Runner) -> float:
        p3_n, p4_n = runner.infer_frames(cal_neg_g)
        sn = np.maximum(np.maximum(p3_n[:, 0].max((1, 2)), p3_n[:, 5].max((1, 2))), np.maximum(p4_n[:, 0].max((1, 2)), p4_n[:, 5].max((1, 2))))
        gate = int(np.quantile(sn, 0.97))
        recs = []
        for vg in (val_wf_g, val_ch_g):
            if vg is None:
                continue
            p3_p, p4_p = runner.infer_frames(vg)
            sp = np.maximum(np.maximum(p3_p[:, 0].max((1, 2)), p3_p[:, 5].max((1, 2))), np.maximum(p4_p[:, 0].max((1, 2)), p4_p[:, 5].max((1, 2))))
            recs.append(float((sp >= gate).mean()))
        return float(np.mean(recs))

    model = PeopleStage1S4(s4_ch=16, p3_ch=24, p6_ch=96, use_s4_dw=True, use_p3_smooth=True, dual_head=True, deploy=False).to(device)
    ema = copy.deepcopy(model).to(device)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=2e-4)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=args.epochs * args.steps, eta_min=args.lr * 0.05)

    def _batch():
        n_pos = args.batch // 2
        fr = np.empty((args.batch, IMAGE_H, IMAGE_W), dtype=np.uint8)
        recs_l = []
        isn = np.zeros(args.batch, dtype=np.bool_)
        for i in range(n_pos):
            pi = int(rng.integers(len(pos_fr)))
            fr[i], r = _aug_frame(np.asarray(pos_fr[pi], np.uint8), pos_csr.get(pi), rng)
            recs_l.append(r)
        for i in range(n_pos, args.batch):
            ni = int(rng.integers(len(neg_fr)))
            fr[i], _ = _aug_frame(np.asarray(neg_fr[ni], np.uint8), np.zeros((0, 12), np.float32), rng)
            recs_l.append(np.zeros((0, 12), np.float32))
            isn[i] = True
        return fr, recs_l, isn

    best_score = -1e9
    best_path = args.out_dir / "stage1_best.pt"
    step = 0
    for ep in range(1, args.epochs + 1):
        t0 = time.time()
        model.train()
        lsum = 0.0
        for _ in range(args.steps):
            fr, recs_l, isn = _batch()
            x_u8 = apply_portrait_gain_gpu(torch.from_numpy(fr).to(device))
            feats = extract_s4_unshuffle_gpu_q9(x_u8)
            t3, t4, is_neg_t = _encode_dual_head_face(recs_l, isn, device)
            opt.zero_grad(set_to_none=True)
            o3, o4 = model(feats)
            loss = _scale_loss(o3, t3, is_neg_t) + _scale_loss(o4, t4, is_neg_t) + 0.05 * shift_safe_folded_weight_reg(model, 12.5)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            opt.step()
            sched.step()
            step += 1
            update_ema(ema, model, min(0.996, 1.0 - 1.0 / (step + 10.0)))
            lsum += float(loss.item())
        if ep % 4 == 0 or ep == args.epochs:
            runner = FixedPeopleStage1Runner(ema, device)
            aud = runner.audit
            if aud["min_weight_shift"] >= 11:
                rec = _eval_cal(runner)
                print(f"Ep {ep:02d}/{args.epochs} ({time.time()-t0:.1f}s) loss={lsum/args.steps:.3f} cal_rec@3%={rec*100:.2f}% sh={aud['min_weight_shift']}", flush=True)
                if rec > best_score:
                    best_score = rec
                    torch.save(copy.deepcopy(deploy_people_stage1(ema).state_dict()), best_path)

    if args.qat_epochs > 0 and best_path.exists():
        qm = PeopleStage1S4(s4_ch=16, p3_ch=24, p6_ch=96, use_s4_dw=True, use_p3_smooth=True, dual_head=True, deploy=True).to(device).eval()
        qm.load_state_dict(torch.load(best_path, map_location="cpu", weights_only=True))
        qm.enable_qat(True)
        q_ema = copy.deepcopy(qm).to(device).eval()
        opt_q = torch.optim.AdamW(qm.parameters(), lr=args.qat_lr, weight_decay=1e-4)
        q_step = 0
        for qep in range(1, args.qat_epochs + 1):
            qm.eval()
            for _ in range(max(120, args.steps // 2)):
                fr, recs_l, isn = _batch()
                feats = extract_s4_unshuffle_gpu_q9(apply_portrait_gain_gpu(torch.from_numpy(fr).to(device)))
                t3, t4, is_neg_t = _encode_dual_head_face(recs_l, isn, device)
                opt_q.zero_grad(set_to_none=True)
                o3, o4 = qm(feats)
                loss = _scale_loss(o3, t3, is_neg_t) + _scale_loss(o4, t4, is_neg_t) + 0.05 * shift_safe_folded_weight_reg(qm, 12.5)
                loss.backward()
                torch.nn.utils.clip_grad_norm_(qm.parameters(), 2.0)
                opt_q.step()
                q_step += 1
                update_ema(q_ema, qm, min(0.99, 1.0 - 1.0 / (q_step + 10.0)))
            for tag, cand in (("raw", qm), ("ema", q_ema)):
                runner = FixedPeopleStage1Runner(cand, device)
                if runner.audit["min_weight_shift"] >= 11:
                    rec = _eval_cal(runner)
                    print(f"QAT {qep:02d}/{args.qat_epochs} [{tag}] cal_rec@3%={rec*100:.2f}%", flush=True)
                    if rec >= best_score:
                        best_score = rec
                        torch.save(copy.deepcopy(cand.state_dict()), best_path)

    if not best_path.exists():
        raise RuntimeError("No shift-safe Stage 1 checkpoint (min_weight_shift >= 11) was saved.")

    (args.out_dir / "stage1_summary.json").write_text(json.dumps({"best_cal_rec": best_score}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
