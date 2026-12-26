# SPDX-License-Identifier: MIT
"""Prepare multi-domain zero-leakage datasets for full-frame S4 dual-scale Aircraft AF.

Core required datasets under --dataset-root:
  - fgvc-aircraft-2013b/      (FGVC-Aircraft, bottom 20px copyright strip cropped)
  - MBAOD/                    (Train - V1 - Clean, Valid/Vaild, Test - Clean)
  - KI4Flight_public_dataset/ (flight_1 train, flight_2 test, remaining val)

Optional extra datasets automatically included when present under --dataset-root:
  - COCO2017/
  - openimages-v7-bird-airplane-yolo/
  - StanfordCars/
  - CUB_200_2011/
  - WIDER_train/
  - FBD-SV-2024/ (split strictly at video level)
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

PSRC_FGVC, PSRC_MBAOD, PSRC_KI4, PSRC_COCO, PSRC_OI7 = 0, 1, 2, 3, 4
PSRC_NAMES = ["fgvc", "mbaod", "ki4flight", "coco", "oi7"]

NDOM_MBAOD, NDOM_OI7_BIRD, NDOM_COCO, NDOM_CARS = 0, 1, 2, 3
NDOM_BIRDS, NDOM_PEOPLE, NDOM_SKY_VID = 4, 5, 6
NDOM_NAMES = [
    "mbaod_neg",
    "oi7_bird",
    "coco_neg",
    "cars",
    "birds",
    "people",
    "sky_video",
]

# OI7 air-vehicle blacklist (Airplane, Aircraft, Helicopter) to keep negatives 100% clean.
OI7_AIR_BLACKLIST = {"/m/0cmf2", "/m/0k5j", "/m/09ct_"}


class StreamingNpyU8:
    """Sequential NPY v1.0 writer for (N, 256, 384) uint8 grayscale frames."""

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


def on_canvas_canonical(image: np.ndarray, boxes=None):
    """Aspect-preserving resize to 384x256 with BORDER_REPLICATE padding."""
    h, w = image.shape[:2]
    scale = min(WIDTH / w, HEIGHT / h)
    nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
    left = (WIDTH - nw) // 2
    top = (HEIGHT - nh) // 2
    resized = cv2.resize(image, (nw, nh), interpolation=cv2.INTER_AREA)
    canvas = cv2.copyMakeBorder(
        resized, top, HEIGHT - nh - top, left, WIDTH - nw - left, cv2.BORDER_REPLICATE
    )
    if boxes is None or len(boxes) == 0:
        return canvas, np.zeros((0, 4), dtype=np.float32)
    b = np.asarray(boxes, dtype=np.float32).reshape(-1, 4).copy()
    sx, sy = nw / w, nh / h
    b[:, 0::2] = (b[:, 0::2] * sx + left).clip(0.0, float(WIDTH))
    b[:, 1::2] = (b[:, 1::2] * sy + top).clip(0.0, float(HEIGHT))
    keep = ((b[:, 2] - b[:, 0]) > 0.0) & ((b[:, 3] - b[:, 1]) > 0.0)
    return canvas, b[keep]


def compute_dhash_phash(gray_384: np.ndarray) -> tuple[int, int]:
    s98 = cv2.resize(gray_384, (9, 8), interpolation=cv2.INTER_AREA)
    dhash = 0
    for bit in (s98[:, 1:] > s98[:, :-1]).reshape(-1):
        dhash = (dhash << 1) | int(bit)
    s32 = cv2.resize(gray_384, (32, 32), interpolation=cv2.INTER_AREA).astype(np.float32)
    dct = cv2.dct(s32)[:8, :8].reshape(-1)
    med = float(np.median(dct[1:]))
    phash = 0
    for bit in (dct > med):
        phash = (phash << 1) | int(bit)
    return dhash, phash


def frame_sig(gray_384: np.ndarray) -> tuple[bytes, int, int, np.ndarray]:
    dh, ph = compute_dhash_phash(gray_384)
    md5_b = hashlib.md5(gray_384.tobytes()).digest()
    thumb = cv2.resize(gray_384, (24, 16), interpolation=cv2.INTER_AREA).reshape(-1)
    return md5_b, dh, ph, thumb


def frame_sig_with_flip(gray_384: np.ndarray):
    return frame_sig(gray_384), frame_sig(np.ascontiguousarray(gray_384[:, ::-1]))


def _thumb_match(t1: np.ndarray, t2: np.ndarray) -> bool:
    a = t1.astype(np.float32)
    b = t2.astype(np.float32)
    if float(np.mean(np.abs(a - b))) > 15.0:
        return False
    a0, b0 = a - float(a.mean()), b - float(b.mean())
    na, nb = float(np.linalg.norm(a0)), float(np.linalg.norm(b0))
    if na < 1e-4 or nb < 1e-4:
        return False
    return float(np.dot(a0, b0) / (na * nb)) >= 0.90


class RefDedupIndex:
    """Exact MD5 + 4x16-bit LSH 64-bit dHash/pHash + verified horizontal-flip dedup index."""

    def __init__(self):
        self.md5s: set[bytes] = set()
        self.dh_list: list[int] = []
        self.ph_list: list[int] = []
        self.th_list: list[np.ndarray] = []
        self.d_tbl = [defaultdict(list) for _ in range(4)]
        self.p_tbl = [defaultdict(list) for _ in range(4)]

    def add_one(self, md5_b: bytes, dh: int, ph: int, thumb: np.ndarray) -> None:
        self.md5s.add(md5_b)
        idx = len(self.dh_list)
        self.dh_list.append(dh)
        self.ph_list.append(ph)
        self.th_list.append(thumb)
        for b in range(4):
            self.d_tbl[b][(dh >> (16 * b)) & 0xFFFF].append(idx)
            self.p_tbl[b][(ph >> (16 * b)) & 0xFFFF].append(idx)

    def _query(self, dh: int, ph: int) -> set[int]:
        cands = set()
        for b in range(4):
            cands.update(self.d_tbl[b].get((dh >> (16 * b)) & 0xFFFF, ()))
            cands.update(self.p_tbl[b].get((ph >> (16 * b)) & 0xFFFF, ()))
        return cands

    def is_collision(self, sig, fsig=None) -> bool:
        md5_b, dh, ph, _ = sig
        if md5_b in self.md5s:
            return True
        for j in self._query(dh, ph):
            dd = (dh ^ self.dh_list[j]).bit_count()
            dp = (ph ^ self.ph_list[j]).bit_count()
            if dd <= 4 or dp <= 4 or (dd <= 6 and dp <= 6):
                return True
        if fsig is not None:
            fmd5, fdh, fph, fth = fsig
            if fmd5 in self.md5s:
                return True
            for j in self._query(fdh, fph):
                dd = (fdh ^ self.dh_list[j]).bit_count()
                dp = (fph ^ self.ph_list[j]).bit_count()
                if (dd <= 4 or dp <= 4 or (dd <= 6 and dp <= 6)) and _thumb_match(fth, self.th_list[j]):
                    return True
        return False


def rf_prefix(key: str) -> str | None:
    if ".rf." in key:
        return key.rsplit(":", 1)[-1].split(".rf.", 1)[0]
    return None


def det_hash_u64(key: str) -> int:
    return int.from_bytes(hashlib.blake2b(key.encode("utf-8"), digest_size=8).digest(), "little")


def save_csr(out_dir: Path, prefix: str, box_chunks: list[np.ndarray]) -> int:
    offsets = np.zeros(len(box_chunks) + 1, dtype=np.int64)
    for i, b in enumerate(box_chunks):
        offsets[i + 1] = offsets[i] + len(b)
    np.save(out_dir / f"{prefix}-offsets.npy", offsets)
    b_flat = (
        np.concatenate([b for b in box_chunks if len(b)], axis=0).astype(np.float32)
        if offsets[-1] > 0
        else np.zeros((0, 4), dtype=np.float32)
    )
    np.save(out_dir / f"{prefix}-boxes-flat.npy", b_flat)
    return int(offsets[-1])


# ---------------------------------------------------------------------------
# Dataset Indexers
# ---------------------------------------------------------------------------
def index_fgvc(root: Path, split: str):
    folder = root / "fgvc-aircraft-2013b" / "data"
    boxes = {}
    for line in (folder / "images_box.txt").read_text(encoding="ascii").splitlines():
        key, x0, y0, x1, y1 = line.split()
        boxes[key] = [(max(0.0, int(x0) - 1.0), max(0.0, int(y0) - 1.0), float(x1), float(y1))]
    keys = (folder / f"images_{split}.txt").read_text(encoding="ascii").split()
    return [(folder / "images" / f"{k}.jpg", boxes[k], 20, PSRC_FGVC, f"fgvc:{k}") for k in keys]


def _index_coco_air(ann_path: Path, img_root: Path, src_id: int, tag: str):
    table = json.loads(ann_path.read_bytes())
    cat_id = next(c["id"] for c in table["categories"] if c["name"].lower() == "airplane")
    bmap = defaultdict(list)
    any_air_ids: set[int] = set()
    for row in table["annotations"]:
        if row["category_id"] == cat_id:
            any_air_ids.add(row["image_id"])
            if not row.get("iscrowd"):
                x, y, w, h = row["bbox"]
                if min(w, h) > 0:
                    bmap[row["image_id"]].append((float(x), float(y), float(x + w), float(y + h)))
    pos, neg = [], []
    for im in table["images"]:
        p = img_root / im["file_name"]
        bs = bmap.get(im["id"], [])
        if bs:
            pos.append((p, bs, 0, src_id, f"{tag}:{im['file_name']}"))
        elif im["id"] not in any_air_ids:
            neg.append((p, f"{tag}:{im['file_name']}"))
    return pos, neg


def index_mbaod(root: Path, split: str):
    folder = root / "MBAOD"
    lbl_map = {"train": "Train - V1 - Clean", "val": "Valid", "test": "Test - Clean"}
    img_map = {"train": "Train - V1 - Clean", "val": "Vaild", "test": "Test - Clean"}
    return _index_coco_air(
        folder / "Annotations" / "COCO" / lbl_map[split] / "_annotations.coco.json",
        folder / "Images" / img_map[split],
        PSRC_MBAOD,
        f"mbaod_{split}",
    )


def index_ki4flight(root: Path, split: str):
    folder = root / "KI4Flight_public_dataset"
    table = json.loads((folder / "boundingboxes.json").read_bytes())
    cat_id = next(c["id"] for c in table["categories"] if c["name"].lower() == "airplane")
    bmap = defaultdict(list)
    any_air_ids: set[int] = set()
    for row in table["annotations"]:
        if row["category_id"] == cat_id:
            any_air_ids.add(row["image_id"])
            if not row.get("iscrowd"):
                x, y, w, h = row["bbox"]
                if min(w, h) > 0:
                    bmap[row["image_id"]].append((float(x), float(y), float(x + w), float(y + h)))
    pos, neg = [], []
    for im in table["images"]:
        rel = im["file_name"].replace("\\", "/")
        parts = Path(rel).parts
        sp = "train" if "flight_1" in parts else "test" if "flight_2" in parts else "val"
        if sp != split:
            continue
        p = folder / rel
        bs = bmap.get(im["id"], [])
        if bs:
            pos.append((p, bs, 0, PSRC_KI4, f"ki4:{rel}"))
        elif im["id"] not in any_air_ids:
            neg.append((p, f"ki4:{rel}"))
    return pos, neg


def scan_oi7_air_detections(csv_path: Path, target_ids: set[str]) -> tuple[set[str], set[str]]:
    dep, air_blk = set(), set()
    if not csv_path.exists():
        return dep, air_blk
    with csv_path.open("r", encoding="utf-8") as f:
        header = f.readline().rstrip("\r\n").split(",")
        i_img, i_lbl, i_dep = header.index("ImageID"), header.index("LabelName"), header.index("IsDepiction")
        for line in f:
            parts = line.rstrip("\r\n").split(",")
            if len(parts) <= i_dep:
                continue
            iid = parts[i_img]
            if iid not in target_ids:
                continue
            lbl = parts[i_lbl]
            if lbl in OI7_AIR_BLACKLIST:
                air_blk.add(iid)
            if parts[i_dep] == "1" and lbl in ("/m/0cmf2", "/m/015p6"):
                dep.add(iid)
    return dep, air_blk


def index_oi7_ba(root: Path, split: str):
    ba_root = root / "openimages-v7-bird-airplane-yolo"
    img_dir = ba_root / "yolo" / "images" / split
    lbl_dir = ba_root / "yolo" / "labels" / split
    if not lbl_dir.exists():
        return [], [], set()
    air_pos, bird_neg, all_ids = [], [], set()
    for lf in sorted(lbl_dir.iterdir()):
        if lf.suffix != ".txt":
            continue
        stem = lf.stem
        ip = img_dir / f"{stem}.jpg"
        if not ip.exists():
            continue
        all_ids.add(stem)
        air_yolo, has_bird = [], False
        for line in lf.read_text().splitlines():
            parts = line.split()
            if len(parts) < 5:
                continue
            c = int(parts[0])
            if c == 0:
                air_yolo.append(tuple(map(float, parts[1:5])))
            elif c == 1:
                has_bird = True
        if air_yolo:
            air_pos.append((ip, air_yolo, stem))
        elif has_bird:
            bird_neg.append((ip, stem))
    return air_pos, bird_neg, all_ids


def sample_fbd_sky_by_video(root: Path, max_per_vid: int = 8) -> dict[str, list[np.ndarray]]:
    fbd = root / "FBD-SV-2024"
    out: dict[str, list[np.ndarray]] = {}
    if not fbd.exists():
        return out
    for split in ("train", "val"):
        vdir = fbd / "videos" / split
        if not vdir.exists():
            continue
        for vp in sorted(vdir.glob("*.mp4")):
            cap = cv2.VideoCapture(str(vp))
            n_frames = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
            if n_frames <= 0:
                cap.release()
                continue
            idxs = np.linspace(0, n_frames - 1, min(max_per_vid, n_frames), dtype=int)
            frames = []
            for fi in idxs:
                cap.set(cv2.CAP_PROP_POS_FRAMES, int(fi))
                ok, bgr = cap.read()
                if ok and bgr is not None:
                    gray = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY)
                    canvas, _ = on_canvas_canonical(gray, None)
                    frames.append(canvas)
            cap.release()
            if frames:
                out[f"{split}/{vp.stem}"] = frames
    return out


# ---------------------------------------------------------------------------
# Parallel Decode Workers
# ---------------------------------------------------------------------------
def _decode_item(item):
    path, boxes, banner, src_id, key = item
    img = read_gray(path)
    if img is None:
        return None
    had_boxes = bool(boxes)
    raw_sig = raw_fsig = None
    if banner > 0:
        if img.shape[0] <= banner:
            return None
        raw_canvas, _ = on_canvas_canonical(img, None)
        raw_sig, raw_fsig = frame_sig_with_flip(raw_canvas)
        img = img[:-banner]
        ih, iw = img.shape[:2]
        if boxes:
            boxes = [
                (max(0.0, min(float(iw), x0)), max(0.0, min(float(ih), y0)),
                 max(0.0, min(float(iw), x1)), max(0.0, min(float(ih), y1)))
                for x0, y0, x1, y1 in boxes
                if min(float(iw), x1) > max(0.0, x0) and min(float(ih), y1) > max(0.0, y0)
            ]
    canvas, b = on_canvas_canonical(img, boxes)
    if had_boxes and len(b) == 0:
        return None
    sig, fsig = frame_sig_with_flip(canvas)
    return canvas, b, src_id, sig, fsig, raw_sig, raw_fsig, key


def _decode_oi7_pos(item):
    path, yolo_boxes, stem = item
    img = read_gray(path)
    if img is None:
        return None
    ih, iw = img.shape[:2]
    xyxy = [((cx - 0.5 * bw) * iw, (cy - 0.5 * bh) * ih, (cx + 0.5 * bw) * iw, (cy + 0.5 * bh) * ih)
            for cx, cy, bw, bh in yolo_boxes]
    canvas, b = on_canvas_canonical(img, xyxy)
    if len(b) == 0:
        return None
    sig, fsig = frame_sig_with_flip(canvas)
    return canvas, b, PSRC_OI7, sig, fsig, None, None, f"oi7:{stem}"


def _decode_neg(item):
    path, dom_id, key = item
    img = read_gray(path)
    if img is None:
        return None
    canvas, _ = on_canvas_canonical(img, None)
    sig, fsig = frame_sig_with_flip(canvas)
    return canvas, dom_id, sig, fsig, key


def write_eval_pack(out_dir: Path, prefix: str, items, ref: RefDedupIndex, ref_rf: set[str], pool) -> int:
    w = StreamingNpyU8(out_dir / f"{prefix}-frames.npy")
    boxes_list, srcs = [], []
    for res in pool.map(_decode_item, items, chunksize=32):
        if res is None:
            continue
        canvas, b, src_id, sig, _, raw_sig, _, key = res
        w.append(canvas)
        boxes_list.append(b)
        srcs.append(src_id)
        ref.add_one(*sig)
        if raw_sig is not None:
            ref.add_one(*raw_sig)
        rp = rf_prefix(key)
        if rp is not None:
            ref_rf.add(rp)
    n = w.close()
    save_csr(out_dir, prefix, boxes_list)
    np.save(out_dir / f"{prefix}-src.npy", np.asarray(srcs, dtype=np.int16))
    return n


def main() -> None:
    ap = argparse.ArgumentParser(description="Prepare multi-domain zero-leakage datasets for Aircraft AF.")
    ap.add_argument("--dataset-root", type=Path, required=True, help="Root directory containing datasets.")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for prepared .npy splits.")
    ap.add_argument("--workers", type=int, default=16, help="Parallel image decode worker threads.")
    args = ap.parse_args()

    t0 = time.time()
    root = args.dataset_root
    out_dir = args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    ref = RefDedupIndex()
    pos_ref = RefDedupIndex()
    ref_rf: set[str] = set()
    pos_rf: set[str] = set()
    manifest: dict = {"eval": {}, "cal": {}, "train": {}}

    fgvc_tr, fgvc_va, fgvc_te = index_fgvc(root, "train"), index_fgvc(root, "val"), index_fgvc(root, "test")
    mb_tr_p, mb_tr_n = index_mbaod(root, "train")
    mb_va_p, mb_va_n = index_mbaod(root, "val")
    mb_te_p, mb_te_n = index_mbaod(root, "test")
    ki_tr_p, ki_tr_n = index_ki4flight(root, "train")
    ki_va_p, ki_va_n = index_ki4flight(root, "val")
    ki_te_p, ki_te_n = index_ki4flight(root, "test")

    coco_tr_p, coco_tr_n, coco_va_p, coco_va_n = [], [], [], []
    if (root / "COCO2017").exists():
        coco_tr_p, coco_tr_n = _index_coco_air(
            root / "COCO2017/annotations/instances_train2017.json", root / "COCO2017/train2017", PSRC_COCO, "coco_tr"
        )
        coco_va_p, coco_va_n = _index_coco_air(
            root / "COCO2017/annotations/instances_val2017.json", root / "COCO2017/val2017", PSRC_COCO, "coco_va"
        )

    oi7_tr_p, oi7_tr_bird, oi7_tr_ids = index_oi7_ba(root, "train")
    oi7_va_p, _, oi7_va_ids = index_oi7_ba(root, "val")
    oi7_csv_tr = root / "openimages-v7-bird-airplane-yolo/cache/open-images-v7/train/labels/detections.csv"
    oi7_csv_va = root / "openimages-v7-bird-airplane-yolo/cache/open-images-v7/validation/labels/detections.csv"
    oi7_tr_dep, oi7_tr_blk = scan_oi7_air_detections(oi7_csv_tr, oi7_tr_ids)
    oi7_va_dep, _ = scan_oi7_air_detections(oi7_csv_va, oi7_va_ids)

    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        # 1. Official val & test packs (indexed into ref first so train/cal never collide)
        ov_items = fgvc_va + mb_va_p + [(p, [], 0, PSRC_MBAOD, k) for p, k in mb_va_n] + ki_va_p + [(p, [], 0, PSRC_KI4, k) for p, k in ki_va_n]
        ot_items = fgvc_te + mb_te_p + [(p, [], 0, PSRC_MBAOD, k) for p, k in mb_te_n] + ki_te_p + [(p, [], 0, PSRC_KI4, k) for p, k in ki_te_n]
        manifest["eval"]["official_val"] = write_eval_pack(out_dir, "official_val", ov_items, ref, ref_rf, pool)
        manifest["eval"]["official_test"] = write_eval_pack(out_dir, "official_test", ot_items, ref, ref_rf, pool)

        if coco_va_p:
            manifest["eval"]["coco_val_pos"] = write_eval_pack(out_dir, "coco_val_pos", coco_va_p, ref, ref_rf, pool)
            manifest["eval"]["coco_val_neg"] = write_eval_pack(
                out_dir, "coco_val_neg", [(p, [], 0, PSRC_COCO, k) for p, k in coco_va_n], ref, ref_rf, pool
            )
        if oi7_va_p:
            w_o = StreamingNpyU8(out_dir / "oi7_val_pos-frames.npy")
            ob_list = []
            for res in pool.map(_decode_oi7_pos, [it for it in oi7_va_p if it[2] not in oi7_va_dep], chunksize=32):
                if res is None:
                    continue
                w_o.append(res[0])
                ob_list.append(res[1])
                ref.add_one(*res[3])
            manifest["eval"]["oi7_val_pos"] = w_o.close()
            save_csr(out_dir, "oi7_val_pos", ob_list)

        # 2. Seed depicted OI7 airplanes into pos_ref so they never enter negative pools
        oi7_tr_clean = [it for it in oi7_tr_p if it[2] not in oi7_tr_dep]
        oi7_tr_clean.sort(key=lambda it: det_hash_u64(f"oi7:{it[2]}"))
        for res in pool.map(_decode_oi7_pos, [it for it in oi7_tr_p if it[2] in oi7_tr_dep], chunksize=32):
            if res is not None:
                pos_ref.add_one(*res[3])

        # 3. Carve cal_oi7_pos & cal_coco_pos, then write deduplicated train_pos
        def _write_pos_split(prefix: str, items, decoder, limit: int | None, add_to_ref: bool):
            w = StreamingNpyU8(out_dir / f"{prefix}-frames.npy")
            boxes_l, srcs_l = [], []
            for res in pool.map(decoder, items, chunksize=32):
                if res is None:
                    continue
                canvas, b, src_id, sig, fsig, raw_sig, raw_fsig, key = res
                rp = rf_prefix(key)
                if (rp is not None and rp in ref_rf) or ref.is_collision(sig, fsig):
                    continue
                if raw_sig is not None and ref.is_collision(raw_sig, raw_fsig):
                    continue
                w.append(canvas)
                boxes_l.append(b)
                srcs_l.append(src_id)
                if add_to_ref:
                    ref.add_one(*sig)
                    if rp is not None:
                        ref_rf.add(rp)
                else:
                    pos_ref.add_one(*sig)
                    if raw_sig is not None:
                        pos_ref.add_one(*raw_sig)
                    if rp is not None:
                        pos_rf.add(rp)
                if limit is not None and w.count >= limit:
                    break
            n = w.close()
            save_csr(out_dir, prefix, boxes_l)
            np.save(out_dir / f"{prefix}-src.npy", np.asarray(srcs_l, dtype=np.int16))
            return n

        cal_oi7_n = min(500, len(oi7_tr_clean) // 5)
        manifest["cal"]["cal_oi7_pos"] = _write_pos_split("cal_oi7_pos", oi7_tr_clean[:cal_oi7_n * 2], _decode_oi7_pos, cal_oi7_n, True)
        coco_tr_sorted = sorted(coco_tr_p, key=lambda it: det_hash_u64(it[4]))
        cal_coco_n = min(300, len(coco_tr_sorted) // 5)
        manifest["cal"]["cal_coco_pos"] = _write_pos_split("cal_coco_pos", coco_tr_sorted[:cal_coco_n * 2], _decode_item, cal_coco_n, True)

        w_tp = StreamingNpyU8(out_dir / "train_pos-frames.npy")
        tp_boxes, tp_srcs = [], []
        tp_seen_md5: set[bytes] = set()
        for items, decoder in ((fgvc_tr + mb_tr_p + ki_tr_p + coco_tr_sorted, _decode_item), (oi7_tr_clean, _decode_oi7_pos)):
            for res in pool.map(decoder, items, chunksize=32):
                if res is None:
                    continue
                canvas, b, src_id, sig, fsig, raw_sig, raw_fsig, key = res
                rp = rf_prefix(key)
                if sig[0] in tp_seen_md5 or (rp is not None and rp in ref_rf) or ref.is_collision(sig, fsig):
                    continue
                if raw_sig is not None and ref.is_collision(raw_sig, raw_fsig):
                    continue
                tp_seen_md5.add(sig[0])
                w_tp.append(canvas)
                tp_boxes.append(b)
                tp_srcs.append(src_id)
                pos_ref.add_one(*sig)
                if raw_sig is not None:
                    pos_ref.add_one(*raw_sig)
                if rp is not None:
                    pos_rf.add(rp)
        manifest["train"]["train_pos"] = w_tp.close()
        manifest["train"]["train_pos_boxes"] = save_csr(out_dir, "train_pos", tp_boxes)
        np.save(out_dir / "train_pos-src.npy", np.asarray(tp_srcs, dtype=np.int16))

        # 4. Multi-domain negative pools -> 10% cross_cal_neg + 90% train_neg (0 leakage)
        neg_by_dom: dict[int, list[tuple[Path, int, str]]] = defaultdict(list)
        for p, k in mb_tr_n:
            neg_by_dom[NDOM_MBAOD].append((p, NDOM_MBAOD, k))
        for p, stem in oi7_tr_bird:
            if stem not in oi7_tr_blk and stem not in oi7_tr_dep:
                neg_by_dom[NDOM_OI7_BIRD].append((p, NDOM_OI7_BIRD, f"oi7b:{stem}"))
        for p, k in coco_tr_n:
            neg_by_dom[NDOM_COCO].append((p, NDOM_COCO, k))
        for p, k in ki_tr_n:
            neg_by_dom[NDOM_SKY_VID].append((p, NDOM_SKY_VID, k))
        if (root / "StanfordCars/cars_train").exists():
            for p in sorted((root / "StanfordCars/cars_train").glob("*.jpg")):
                neg_by_dom[NDOM_CARS].append((p, NDOM_CARS, f"sc:{p.name}"))
        if (root / "CUB_200_2011/images.txt").exists():
            cub_r = root / "CUB_200_2011"
            imgs = dict(l.split(maxsplit=1) for l in (cub_r / "images.txt").read_text().splitlines())
            spl = dict(l.split() for l in (cub_r / "train_test_split.txt").read_text().splitlines())
            for k in sorted(imgs):
                if spl[k] == "1":
                    neg_by_dom[NDOM_BIRDS].append((cub_r / "images" / imgs[k], NDOM_BIRDS, f"cub:{k}"))
        if (root / "WIDER_train/images").exists():
            for p in sorted((root / "WIDER_train/images").rglob("*.jpg")):
                neg_by_dom[NDOM_PEOPLE].append((p, NDOM_PEOPLE, f"wf:{p.name}"))

        w_cn = StreamingNpyU8(out_dir / "cross_cal_neg-frames.npy")
        w_tn = StreamingNpyU8(out_dir / "train_neg-frames.npy")
        cn_doms, tn_doms = [], []
        seen_md5: set[bytes] = set()

        for d, items in sorted(neg_by_dom.items()):
            items.sort(key=lambda it: det_hash_u64(it[2]))
            cal_items = [it for it in items if det_hash_u64(f"split:{it[2]}") % 10 == 0]
            tr_items = [it for it in items if det_hash_u64(f"split:{it[2]}") % 10 != 0]
            for is_cal, subset in ((True, cal_items), (False, tr_items)):
                for res in pool.map(_decode_neg, subset, chunksize=32):
                    if res is None:
                        continue
                    canvas, dom_id, sig, fsig, key = res
                    rp = rf_prefix(key)
                    if sig[0] in seen_md5 or (rp is not None and (rp in ref_rf or rp in pos_rf)):
                        continue
                    if ref.is_collision(sig, fsig) or pos_ref.is_collision(sig, fsig):
                        continue
                    seen_md5.add(sig[0])
                    if is_cal:
                        w_cn.append(canvas)
                        cn_doms.append(dom_id)
                        ref.add_one(*sig)
                        if rp is not None:
                            ref_rf.add(rp)
                    else:
                        w_tn.append(canvas)
                        tn_doms.append(dom_id)

        # Video-disjoint FBD-SV-2024 sky frames (symmetric dedup across cal/train)
        for vname, frames in sorted(sample_fbd_sky_by_video(root).items()):
            is_cal = (det_hash_u64(f"fbd_vid:{vname}") % 10 == 0)
            for canvas in frames:
                sig, fsig = frame_sig_with_flip(canvas)
                if sig[0] in seen_md5 or ref.is_collision(sig, fsig) or pos_ref.is_collision(sig, fsig):
                    continue
                seen_md5.add(sig[0])
                if is_cal:
                    w_cn.append(canvas)
                    cn_doms.append(NDOM_SKY_VID)
                else:
                    w_tn.append(canvas)
                    tn_doms.append(NDOM_SKY_VID)

        manifest["cal"]["cross_cal_neg"] = w_cn.close()
        np.save(out_dir / "cross_cal_neg-dom.npy", np.asarray(cn_doms, dtype=np.int16))
        manifest["train"]["train_neg"] = w_tn.close()
        np.save(out_dir / "train_neg-dom.npy", np.asarray(tn_doms, dtype=np.int16))

    manifest["elapsed_sec"] = round(time.time() - t0, 1)
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Prepared aircraft dataset in {out_dir}: {json.dumps(manifest)}", flush=True)


if __name__ == "__main__":
    main()
