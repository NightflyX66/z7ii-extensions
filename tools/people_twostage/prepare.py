# SPDX-License-Identifier: MIT
"""Prepare multi-domain zero-leakage datasets for two-stage People AF (Stage 1 + Stage 2).

Core required datasets under --dataset-root:
  - WIDER_train/, WIDER_val/, retinaface_gt_v1.1/ (faces + 5-point landmarks incl. eyes)
  - CrowdHuman/ (annotation_train.odgt, annotation_val.odgt, unpacked Images/)

Negative domains (at least one required under --dataset-root):
  - COCO2017/ (non-person images from instances_train2017.json)
  - fgvc-aircraft-2013b/, StanfordCars/, CUB_200_2011/ (cross-class negatives)
"""

from __future__ import annotations

import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import struct
import time

import cv2
import numpy as np

cv2.setNumThreads(1)

WIDTH, HEIGHT = 384, 256


class StreamingNpyU8:
    HEADER_LEN = 128

    def __init__(self, path: Path, h: int = HEIGHT, w: int = WIDTH):
        self.path = path
        self.h = h
        self.w = w
        self.count = 0
        self._f = path.open("wb")
        self._f.write(b"\x00" * self.HEADER_LEN)

    def append(self, frame_u8: np.ndarray) -> None:
        self._f.write(frame_u8.tobytes())
        self.count += 1

    def close(self) -> int:
        body = f"{{'descr': '|u1', 'fortran_order': False, 'shape': ({self.count}, {self.h}, {self.w}), }}"
        pad = self.HEADER_LEN - 10 - len(body) - 1
        assert pad >= 0
        hdr = b"\x93NUMPY\x01\x00" + struct.pack("<H", self.HEADER_LEN - 10) + (body + " " * pad + "\n").encode("ascii")
        self._f.seek(0)
        self._f.write(hdr)
        self._f.close()
        return self.count


def read_gray(path: Path) -> np.ndarray | None:
    try:
        return cv2.imdecode(np.fromfile(path, np.uint8), cv2.IMREAD_GRAYSCALE)
    except Exception:
        return None


def on_canvas_people(image: np.ndarray, recs: np.ndarray):
    """Map (N, 12) records [x0,y0,x1,y1, is_face, lx,ly,lv, rx,ry,rv, has_eye_label] onto 384x256 canvas."""
    h, w = image.shape[:2]
    scale = min(WIDTH / w, HEIGHT / h)
    nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
    left, top = (WIDTH - nw) // 2, (HEIGHT - nh) // 2
    resized = cv2.resize(image, (nw, nh), interpolation=cv2.INTER_AREA)
    canvas = cv2.copyMakeBorder(resized, top, HEIGHT - nh - top, left, WIDTH - nw - left, cv2.BORDER_REPLICATE)
    if len(recs) == 0:
        return canvas, np.zeros((0, 12), dtype=np.float32)
    r = recs.astype(np.float32).copy()
    sx, sy = nw / w, nh / h
    r[:, 0] = np.clip(r[:, 0] * sx + left, 0.0, WIDTH)
    r[:, 1] = np.clip(r[:, 1] * sy + top, 0.0, HEIGHT)
    r[:, 2] = np.clip(r[:, 2] * sx + left, 0.0, WIDTH)
    r[:, 3] = np.clip(r[:, 3] * sy + top, 0.0, HEIGHT)
    for xi, yi, vi in ((5, 6, 7), (8, 9, 10)):
        vis = r[:, vi] > 0.5
        r[vis, xi] = r[vis, xi] * sx + left
        r[vis, yi] = r[vis, yi] * sy + top
    keep = ((r[:, 2] - r[:, 0]) >= 3.0) & ((r[:, 3] - r[:, 1]) >= 3.0)
    return canvas, r[keep]


def compute_dhash_phash(gray_384: np.ndarray) -> tuple[int, int]:
    s98 = cv2.resize(gray_384, (9, 8), interpolation=cv2.INTER_AREA)
    dh = 0
    for bit in (s98[:, 1:] > s98[:, :-1]).reshape(-1):
        dh = (dh << 1) | int(bit)
    s32 = cv2.resize(gray_384, (32, 32), interpolation=cv2.INTER_AREA).astype(np.float32)
    dct = cv2.dct(s32)[:8, :8].reshape(-1)
    med = float(np.median(dct[1:]))
    ph = 0
    for bit in (dct > med):
        ph = (ph << 1) | int(bit)
    return dh, ph


class DedupIndex:
    def __init__(self):
        self.md5s: set[bytes] = set()
        self.dh_list: list[int] = []
        self.ph_list: list[int] = []
        self.d_tbl = [defaultdict(list) for _ in range(4)]
        self.p_tbl = [defaultdict(list) for _ in range(4)]

    def add(self, md5_b: bytes, dh: int, ph: int) -> None:
        self.md5s.add(md5_b)
        idx = len(self.dh_list)
        self.dh_list.append(dh)
        self.ph_list.append(ph)
        for b in range(4):
            self.d_tbl[b][(dh >> (16 * b)) & 0xFFFF].append(idx)
            self.p_tbl[b][(ph >> (16 * b)) & 0xFFFF].append(idx)

    def hit(self, md5_b: bytes, dh: int, ph: int) -> bool:
        if md5_b in self.md5s:
            return True
        cands = set()
        for b in range(4):
            cands.update(self.d_tbl[b].get((dh >> (16 * b)) & 0xFFFF, ()))
            cands.update(self.p_tbl[b].get((ph >> (16 * b)) & 0xFFFF, ()))
        for j in cands:
            dd = (dh ^ self.dh_list[j]).bit_count()
            dp = (ph ^ self.ph_list[j]).bit_count()
            if dd <= 4 or dp <= 4 or (dd <= 6 and dp <= 6):
                return True
        return False


def parse_retinaface(root: Path, split: str):
    """Parse RetinaFace WIDER train/val labels with optional eye landmarks."""
    lbl_p = root / "retinaface_gt_v1.1" / split / "label.txt"
    img_root = root / f"WIDER_{split}" / "images"
    if not lbl_p.exists() or not img_root.exists():
        return []
    out = []
    cur_path = None
    cur_recs = []
    for line in lbl_p.read_text(encoding="utf-8", errors="ignore").splitlines():
        s = line.strip()
        if not s:
            continue
        if s.startswith("#"):
            if cur_path is not None and cur_recs:
                out.append((cur_path, np.asarray(cur_recs, dtype=np.float32)))
            cur_path = img_root / s[1:].strip()
            cur_recs = []
        else:
            ps = [float(v) for v in s.split()]
            if len(ps) < 4:
                continue
            x, y, w, h = ps[0], ps[1], ps[2], ps[3]
            if w < 4 or h < 4:
                continue
            lx = ly = lv = rx = ry = rv = 0.0
            if len(ps) >= 10 and ps[4] >= 0 and ps[5] >= 0:
                lx, ly, lv = ps[4], ps[5], 1.0
            if len(ps) >= 10 and ps[7] >= 0 and ps[8] >= 0:
                rx, ry, rv = ps[7], ps[8], 1.0
            if lv > 0.5 and rv > 0.5 and lx > rx:
                lx, ly, rx, ry = rx, ry, lx, ly
            has_eye_label = 1.0 if (lv > 0.5 or rv > 0.5) else 0.0
            cur_recs.append([x, y, x + w, y + h, 1.0, lx, ly, lv, rx, ry, rv, has_eye_label])
    if cur_path is not None and cur_recs:
        out.append((cur_path, np.asarray(cur_recs, dtype=np.float32)))
    return out


def parse_crowdhuman(root: Path, split: str):
    """Parse CrowdHuman head boxes from annotation_{train,val}.odgt (unpacked Images/)."""
    odgt = root / "CrowdHuman" / f"annotation_{split}.odgt"
    img_dir = root / "CrowdHuman" / "Images"
    if not odgt.exists() or not img_dir.exists():
        return []
    out = []
    for line in odgt.read_text(encoding="utf-8", errors="ignore").splitlines():
        if not line.strip():
            continue
        row = json.loads(line)
        ip = img_dir / f"{row['ID']}.jpg"
        if not ip.exists():
            continue
        recs = []
        for g in row.get("gtboxes", []):
            if g.get("tag") != "person":
                continue
            if g.get("head_attr", {}).get("ignore", 0):
                continue
            x, y, w, h = g["hbox"]
            if w >= 4 and h >= 4:
                recs.append([x, y, x + w, y + h, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0])
        if recs:
            out.append((ip, np.asarray(recs, dtype=np.float32)))
    return out


def save_csr_recs(out_dir: Path, prefix: str, chunks: list[np.ndarray]) -> int:
    offsets = np.zeros(len(chunks) + 1, dtype=np.int64)
    for i, c in enumerate(chunks):
        offsets[i + 1] = offsets[i] + len(c)
    np.save(out_dir / f"{prefix}-offsets.npy", offsets)
    flat = np.concatenate([c for c in chunks if len(c)], axis=0).astype(np.float32) if offsets[-1] > 0 else np.zeros((0, 12), np.float32)
    np.save(out_dir / f"{prefix}-recs.npy", flat)
    return int(offsets[-1])


def _decode_pos(item):
    path, recs = item
    img = read_gray(path)
    if img is None:
        return None
    canvas, r = on_canvas_people(img, recs)
    if len(r) == 0:
        return None
    dh, ph = compute_dhash_phash(canvas)
    return canvas, r, hashlib.md5(canvas.tobytes()).digest(), dh, ph


def _decode_neg(item):
    path, banner = item
    img = read_gray(path)
    if img is None:
        return None
    if banner > 0:
        if img.shape[0] <= banner:
            return None
        img = img[:-banner]
    canvas, _ = on_canvas_people(img, np.zeros((0, 12), np.float32))
    dh, ph = compute_dhash_phash(canvas)
    return canvas, hashlib.md5(canvas.tobytes()).digest(), dh, ph


def main() -> None:
    ap = argparse.ArgumentParser(description="Prepare zero-leakage datasets for two-stage People AF.")
    ap.add_argument("--dataset-root", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--workers", type=int, default=16)
    args = ap.parse_args()

    t0 = time.time()
    root, out_dir = args.dataset_root, args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)
    ref = DedupIndex()
    manifest: dict = {"pos": {}, "neg": {}}

    wf_tr, wf_va = parse_retinaface(root, "train"), parse_retinaface(root, "val")
    ch_tr, ch_va = parse_crowdhuman(root, "train"), parse_crowdhuman(root, "val")

    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        pos_ref = DedupIndex()

        def _write_pos(prefix: str, items, check_ref: bool, add_ref: bool, add_pos_ref: bool = False):
            w = StreamingNpyU8(out_dir / f"{prefix}-frames.npy")
            recs_l = []
            for res in pool.map(_decode_pos, items, chunksize=32):
                if res is None:
                    continue
                canvas, r, md5_b, dh, ph = res
                if check_ref and ref.hit(md5_b, dh, ph):
                    continue
                w.append(canvas)
                recs_l.append(r)
                if add_ref:
                    ref.add(md5_b, dh, ph)
                if add_pos_ref:
                    pos_ref.add(md5_b, dh, ph)
            n = w.close()
            save_csr_recs(out_dir, prefix, recs_l)
            return n

        manifest["pos"]["val_wf"] = _write_pos("val_wf", wf_va, False, True, True)
        manifest["pos"]["val_ch"] = _write_pos("val_ch", ch_va, True, True, True)
        manifest["pos"]["train_pos"] = _write_pos("train_pos", wf_tr + ch_tr, True, False, True)

        neg_items: list[tuple[Path, int]] = []
        if (root / "fgvc-aircraft-2013b/data").exists():
            fg = root / "fgvc-aircraft-2013b/data"
            for sp in ("train", "val"):
                for k in (fg / f"images_{sp}.txt").read_text(encoding="ascii").split():
                    neg_items.append((fg / "images" / f"{k}.jpg", 20))
        if (root / "StanfordCars/cars_train").exists():
            for p in sorted((root / "StanfordCars/cars_train").glob("*.jpg")):
                neg_items.append((p, 0))
        if (root / "CUB_200_2011/images.txt").exists():
            cub_r = root / "CUB_200_2011"
            imgs = dict(l.split(maxsplit=1) for l in (cub_r / "images.txt").read_text().splitlines())
            spl = dict(l.split() for l in (cub_r / "train_test_split.txt").read_text().splitlines())
            for k in sorted(imgs):
                if spl[k] == "1":
                    neg_items.append((cub_r / "images" / imgs[k], 0))
        if (root / "COCO2017/annotations/instances_train2017.json").exists():
            ann = json.loads((root / "COCO2017/annotations/instances_train2017.json").read_bytes())
            pers_cid = next(c["id"] for c in ann["categories"] if c["name"].lower() == "person")
            has_pers = {a["image_id"] for a in ann["annotations"] if a["category_id"] == pers_cid}
            for im in ann["images"]:
                if im["id"] not in has_pers:
                    neg_items.append((root / "COCO2017/train2017" / im["file_name"], 0))

        # Two-pass split so all cross_cal_neg hashes enter ref before train_neg is filtered.
        cal_neg_items = [it for idx, it in enumerate(neg_items) if idx % 10 == 0]
        trn_neg_items = [it for idx, it in enumerate(neg_items) if idx % 10 != 0]

        w_cn = StreamingNpyU8(out_dir / "cross_cal_neg-frames.npy")
        for res in pool.map(_decode_neg, cal_neg_items, chunksize=32):
            if res is None:
                continue
            canvas, md5_b, dh, ph = res
            if ref.hit(md5_b, dh, ph) or pos_ref.hit(md5_b, dh, ph):
                continue
            w_cn.append(canvas)
            ref.add(md5_b, dh, ph)
        manifest["neg"]["cross_cal_neg"] = w_cn.close()

        w_tn = StreamingNpyU8(out_dir / "train_neg-frames.npy")
        for res in pool.map(_decode_neg, trn_neg_items, chunksize=32):
            if res is None:
                continue
            canvas, md5_b, dh, ph = res
            if ref.hit(md5_b, dh, ph) or pos_ref.hit(md5_b, dh, ph):
                continue
            w_tn.append(canvas)
        manifest["neg"]["train_neg"] = w_tn.close()

    if manifest["pos"]["train_pos"] == 0 or manifest["pos"]["val_wf"] == 0:
        raise RuntimeError(f"Missing required WIDER/CrowdHuman positive datasets under {root}")
    if manifest["neg"]["train_neg"] == 0 or manifest["neg"]["cross_cal_neg"] == 0:
        raise RuntimeError(f"No negative datasets found under {root}; provide at least one negative domain.")

    manifest["elapsed_sec"] = round(time.time() - t0, 1)
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Prepared people two-stage dataset in {out_dir}: {json.dumps(manifest)}", flush=True)


if __name__ == "__main__":
    main()
