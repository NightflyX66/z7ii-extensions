# SPDX-License-Identifier: MIT
"""Prepare multi-domain zero-leakage datasets for two-stage Bird AF (Stage 1 + Stage 2).

Core required datasets under --dataset-root:
  - CUB_200_2011/ (images/, images.txt, bounding_boxes.txt, parts/part_locs.txt, train_test_split.txt)
  - At least one negative dataset from the optional list below (COCO2017, fgvc-aircraft-2013b, StanfordCars, or WIDER_train)

Optional extra datasets automatically included when present under --dataset-root:
  - nabirds/     (images/, images.txt, bounding_boxes.txt, parts/part_locs.txt, train_test_split.txt)
  - COCO2017/    (non-bird negatives)
  - fgvc-aircraft-2013b/, StanfordCars/, WIDER_train/ (cross-class negatives)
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


def on_canvas_bird(image: np.ndarray, body_xyxy, head_cxyr, eye_xy):
    """Aspect-preserving 384x256 canvas mapping body box, head square, and eye point."""
    h, w = image.shape[:2]
    scale = min(WIDTH / w, HEIGHT / h)
    nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
    left, top = (WIDTH - nw) // 2, (HEIGHT - nh) // 2
    resized = cv2.resize(image, (nw, nh), interpolation=cv2.INTER_AREA)
    canvas = cv2.copyMakeBorder(resized, top, HEIGHT - nh - top, left, WIDTH - nw - left, cv2.BORDER_REPLICATE)
    sx, sy = nw / w, nh / h

    x0, y0, x1, y1 = body_xyxy
    bx0, by0 = float(np.clip(x0 * sx + left, 0.0, WIDTH)), float(np.clip(y0 * sy + top, 0.0, HEIGHT))
    bx1, by1 = float(np.clip(x1 * sx + left, 0.0, WIDTH)), float(np.clip(y1 * sy + top, 0.0, HEIGHT))

    hx, hy, hs = head_cxyr
    if hs > 0:
        hx, hy, hs = hx * sx + left, hy * sy + top, hs * 0.5 * (sx + sy)
    else:
        hx = hy = hs = 0.0

    ex, ey, ev = eye_xy
    if ev > 0:
        ex, ey = ex * sx + left, ey * sy + top
    else:
        ex = ey = ev = 0.0

    label = np.array([bx0, by0, bx1, by1, hx, hy, hs, ex, ey, ev], dtype=np.float32)
    return canvas, label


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


def det_hash_u64(key: str) -> int:
    return int.from_bytes(hashlib.blake2b(key.encode("utf-8"), digest_size=8).digest(), "little")


def _parse_cub_like(root: Path, is_nabirds: bool = False):
    """Parse CUB-200-2011 or NABirds annotations into train/test record lists."""
    img_map = dict(l.split(maxsplit=1) for l in (root / "images.txt").read_text().splitlines())
    spl_map = dict(l.split() for l in (root / "train_test_split.txt").read_text().splitlines())
    box_map = {}
    for l in (root / "bounding_boxes.txt").read_text().splitlines():
        k, x, y, w, h = l.split()
        box_map[k] = (float(x), float(y), float(x) + float(w), float(y) + float(h))

    # CUB 1-indexed parts: 2=beak, 5=crown, 6=forehead, 7=left_eye, 10=nape, 11=right_eye, 15=throat
    # NABirds 0-indexed parts: 0=bill, 1=crown, 2=nape, 3=left_eye, 4=right_eye
    head_ids = {0, 1, 2, 3, 4} if is_nabirds else {2, 5, 6, 7, 10, 11, 15}
    eye_ids = {3, 4} if is_nabirds else {7, 11}
    parts_by_img = defaultdict(list)
    eyes_by_img = defaultdict(list)
    part_file = root / "parts" / "part_locs.txt"
    if part_file.exists():
        for l in part_file.read_text().splitlines():
            ps = l.split()
            if len(ps) < 5 or int(float(ps[4])) != 1:
                continue
            iid, pid, px, py = ps[0], int(ps[1]), float(ps[2]), float(ps[3])
            if pid in head_ids:
                parts_by_img[iid].append((px, py))
            if pid in eye_ids:
                eyes_by_img[iid].append((px, py))

    train_recs, test_recs = [], []
    for k in sorted(img_map):
        if k not in box_map:
            continue
        bx0, by0, bx1, by1 = box_map[k]
        bw, bh = max(1.0, bx1 - bx0), max(1.0, by1 - by0)
        hpts = parts_by_img.get(k, [])
        if hpts:
            xs = [p[0] for p in hpts]
            ys = [p[1] for p in hpts]
            hx = 0.5 * (min(xs) + max(xs))
            hy = 0.5 * (min(ys) + max(ys))
            hs = max(max(xs) - min(xs), max(ys) - min(ys), 0.22 * max(bw, bh)) * 1.45
        else:
            hx = hy = hs = 0.0
        epts = eyes_by_img.get(k, [])
        if epts:
            # Pick a single visible eye rather than averaging both eyes onto the beak bridge.
            ex, ey, ev = float(epts[0][0]), float(epts[0][1]), 1.0
        else:
            ex = ey = ev = 0.0
        rec = (root / "images" / img_map[k], (bx0, by0, bx1, by1), (hx, hy, hs), (ex, ey, ev))
        (train_recs if spl_map.get(k) == "1" else test_recs).append(rec)
    return train_recs, test_recs


def _decode_pos(rec):
    path, body, head, eye = rec
    img = read_gray(path)
    if img is None:
        return None
    canvas, lbl = on_canvas_bird(img, body, head, eye)
    dh, ph = compute_dhash_phash(canvas)
    return canvas, lbl, hashlib.md5(canvas.tobytes()).digest(), dh, ph


def _decode_neg(item):
    path, banner = item
    img = read_gray(path)
    if img is None:
        return None
    if banner > 0:
        if img.shape[0] <= banner:
            return None
        img = img[:-banner]
    canvas, _ = on_canvas_bird(img, (0, 0, 0, 0), (0, 0, 0), (0, 0, 0))
    dh, ph = compute_dhash_phash(canvas)
    return canvas, hashlib.md5(canvas.tobytes()).digest(), dh, ph


def main() -> None:
    ap = argparse.ArgumentParser(description="Prepare zero-leakage datasets for two-stage Bird AF.")
    ap.add_argument("--dataset-root", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--workers", type=int, default=16)
    args = ap.parse_args()

    t0 = time.time()
    root, out_dir = args.dataset_root, args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)
    ref = DedupIndex()
    pos_ref = DedupIndex()
    manifest: dict = {"pos": {}, "neg": {}}

    cub_tr, cub_te = _parse_cub_like(root / "CUB_200_2011", is_nabirds=False)
    cub_tr.sort(key=lambda rec: det_hash_u64(str(rec[0].name)))
    nab_tr, nab_te = ([], [])
    if (root / "nabirds/images.txt").exists():
        nab_tr, nab_te = _parse_cub_like(root / "nabirds", is_nabirds=True)

    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        def _write_pos(prefix: str, recs, check_ref: bool, add_ref: bool, add_pos_ref: bool = False):
            w = StreamingNpyU8(out_dir / f"{prefix}-frames.npy")
            lbls = []
            for res in pool.map(_decode_pos, recs, chunksize=32):
                if res is None:
                    continue
                canvas, lbl, md5_b, dh, ph = res
                if check_ref and ref.hit(md5_b, dh, ph):
                    continue
                w.append(canvas)
                lbls.append(lbl)
                if add_ref:
                    ref.add(md5_b, dh, ph)
                if add_pos_ref:
                    pos_ref.add(md5_b, dh, ph)
            n = w.close()
            np.save(out_dir / f"{prefix}-labels.npy", np.stack(lbls, axis=0) if lbls else np.zeros((0, 10), np.float32))
            return n

        manifest["pos"]["cub_test"] = _write_pos("cub_test", cub_te, False, True)
        if nab_te:
            manifest["pos"]["nab_test"] = _write_pos("nab_test", nab_te[:3000], True, True)
        cal_cut = max(1, len(cub_tr) // 10)
        manifest["pos"]["cub_cal"] = _write_pos("cub_cal", cub_tr[:cal_cut], True, True)
        manifest["pos"]["train_pos"] = _write_pos("train_pos", cub_tr[cal_cut:] + nab_tr, True, False, add_pos_ref=True)

        # Multi-domain negative pools -> 2-pass split: 10% cross_cal_neg first, then 90% train_neg
        neg_items: list[tuple[Path, int]] = []
        if (root / "fgvc-aircraft-2013b/data").exists():
            fg = root / "fgvc-aircraft-2013b/data"
            for sp in ("train", "val"):
                for k in (fg / f"images_{sp}.txt").read_text(encoding="ascii").split():
                    neg_items.append((fg / "images" / f"{k}.jpg", 20))
        if (root / "StanfordCars/cars_train").exists():
            for p in sorted((root / "StanfordCars/cars_train").glob("*.jpg")):
                neg_items.append((p, 0))
        if (root / "WIDER_train/images").exists():
            for p in sorted((root / "WIDER_train/images").rglob("*.jpg")):
                neg_items.append((p, 0))
        if (root / "COCO2017/annotations/instances_train2017.json").exists():
            ann = json.loads((root / "COCO2017/annotations/instances_train2017.json").read_bytes())
            bird_cid = next(c["id"] for c in ann["categories"] if c["name"].lower() == "bird")
            has_bird = {a["image_id"] for a in ann["annotations"] if a["category_id"] == bird_cid}
            for im in ann["images"]:
                if im["id"] not in has_bird:
                    neg_items.append((root / "COCO2017/train2017" / im["file_name"], 0))

        if not neg_items:
            raise RuntimeError(
                "No negative datasets found under --dataset-root. Provide at least one of "
                "COCO2017, fgvc-aircraft-2013b, StanfordCars, or WIDER_train."
            )

        neg_items.sort(key=lambda it: det_hash_u64(str(it[0])))
        cal_negs = [it for it in neg_items if det_hash_u64(f"split:{it[0]}") % 10 == 0]
        tr_negs = [it for it in neg_items if det_hash_u64(f"split:{it[0]}") % 10 != 0]

        w_cn = StreamingNpyU8(out_dir / "cross_cal_neg-frames.npy")
        for res in pool.map(_decode_neg, cal_negs, chunksize=32):
            if res is None:
                continue
            canvas, md5_b, dh, ph = res
            if ref.hit(md5_b, dh, ph) or pos_ref.hit(md5_b, dh, ph):
                continue
            w_cn.append(canvas)
            ref.add(md5_b, dh, ph)
        manifest["neg"]["cross_cal_neg"] = w_cn.close()

        w_tn = StreamingNpyU8(out_dir / "train_neg-frames.npy")
        seen_tn: set[bytes] = set()
        for res in pool.map(_decode_neg, tr_negs, chunksize=32):
            if res is None:
                continue
            canvas, md5_b, dh, ph = res
            if md5_b in seen_tn or ref.hit(md5_b, dh, ph) or pos_ref.hit(md5_b, dh, ph):
                continue
            seen_tn.add(md5_b)
            w_tn.append(canvas)
        manifest["neg"]["train_neg"] = w_tn.close()

    manifest["elapsed_sec"] = round(time.time() - t0, 1)
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Prepared bird two-stage dataset in {out_dir}: {json.dumps(manifest)}", flush=True)


if __name__ == "__main__":
    main()
