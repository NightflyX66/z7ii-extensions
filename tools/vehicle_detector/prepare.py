# SPDX-License-Identifier: MIT
"""Prepare multi-domain zero-leakage datasets for full-frame S4 dual-scale Vehicle AF.

Core required datasets under --dataset-root:
  - CompCars/data/     (web-nature image/, label/, train_test_split/classification/test.txt)
  - StanfordCars/      (cars_train/, cars_test/, devkit/cars_{train,test}_annos.mat)
  - MBAOD/             (Train - V1 - Clean, Valid/Vaild non-vehicle negatives)

Optional extra datasets automatically included when present under --dataset-root:
  - COCO2017/ (motorized: car/motorcycle/bus/train/truck; bicycle/boat excluded from negatives)
  - openimages-v7-person-vehicle-animal-yolo/ & openimages-v7-bird-airplane-yolo/
    (34-MID vehicle/parts blacklist; 33-MID land-vehicle blacklist for Airplane only)
  - fgvc-aircraft-2013b/ (bottom 20px copyright strip cropped + pre/post dual-hash)
  - CUB_200_2011/

Note: KI4Flight is intentionally excluded because it contains explicit ground Car boxes.
"""

from __future__ import annotations

import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import struct
import time

import cv2
import numpy as np
from scipy.io import loadmat

cv2.setNumThreads(1)

WIDTH, HEIGHT = 384, 256

PSRC_COMPCARS, PSRC_STANFORD, PSRC_COCO, PSRC_OI7 = 0, 1, 2, 3
CFLAG_CAR, CFLAG_HEAVY, CFLAG_MOTO, CFLAG_TRAIN = 1, 2, 4, 8

NDOM_AIRCRAFT, NDOM_MBAOD, NDOM_COCO, NDOM_PERSON = 0, 1, 2, 3
NDOM_BIRDS, NDOM_ANIMAL = 4, 5
NDOM_NAMES = [
    "aircraft",
    "mbaod_sky",
    "coco_non_veh",
    "oi7_person",
    "birds",
    "oi7_animal",
]

SSRC_FGVC, SSRC_OI7_AIR, SSRC_MBAOD, SSRC_COCO, SSRC_OI7_PERSON = 0, 1, 2, 3, 4
SSRC_CUB, SSRC_OI7_BIRD, SSRC_OI7_ANIMAL = 5, 6, 7

OI7_MOT_MIDS = {
    "/m/0k4j": CFLAG_CAR,
    "/m/0pg52": CFLAG_CAR,
    "/m/01lcw4": CFLAG_CAR,
    "/m/0h2r6": CFLAG_CAR,
    "/m/012n7d": CFLAG_CAR,
    "/m/07r04": CFLAG_HEAVY,
    "/m/01bjv": CFLAG_HEAVY,
    "/m/04_sv": CFLAG_MOTO,
    "/m/07jdr": CFLAG_TRAIN,
}
OI7_PARENT_VEH_MIDS = {"/m/07yv9", "/m/01prls"}

# Complete 34-MID blacklist covering all non-aerial Vehicle & Auto-part descendants.
OI7_VEH_ALL_BLK = {
    "/m/0k4j", "/m/0pg52", "/m/01lcw4", "/m/0h2r6", "/m/07r04",
    "/m/01bjv", "/m/012n7d", "/m/04_sv", "/m/07jdr", "/m/04vv5k",
    "/m/07yv9", "/m/01prls",
    "/m/0199g", "/m/03kt2w", "/m/019jd", "/m/01rzcn", "/m/01btn",
    "/m/02068x", "/m/0ph39", "/m/01xs3r", "/m/074d1", "/m/018p4k",
    "/m/0323sq", "/m/076bq", "/m/01x3jk", "/m/07cmd", "/m/0f6nr", "/m/0qmmr",
    "/m/08dz3q", "/m/0dkzw", "/m/083wq", "/m/0h9mv", "/m/01bqk0", "/m/01jfm_",
}
# 33-MID blacklist strictly for OI7 Airplane negatives (Airplane is a child of /m/07yv9 Vehicle).
OI7_LAND_VEH_BLK = OI7_VEH_ALL_BLK - {"/m/07yv9"}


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


def det_hash_u64(key: str) -> int:
    return int.from_bytes(hashlib.blake2b(key.encode("utf-8"), digest_size=8).digest(), "little")


def read_gray(path: Path) -> np.ndarray | None:
    try:
        return cv2.imdecode(np.fromfile(path, np.uint8), cv2.IMREAD_GRAYSCALE)
    except Exception:
        return None


def on_canvas_canonical(image: np.ndarray, boxes=None):
    h, w = image.shape[:2]
    scale = min(WIDTH / w, HEIGHT / h)
    nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
    left, top = (WIDTH - nw) // 2, (HEIGHT - nh) // 2
    resized = cv2.resize(image, (nw, nh), interpolation=cv2.INTER_AREA)
    canvas = cv2.copyMakeBorder(resized, top, HEIGHT - nh - top, left, WIDTH - nw - left, cv2.BORDER_REPLICATE)
    if boxes is None or len(boxes) == 0:
        return canvas, np.zeros((0, 4), dtype=np.float32)
    b = np.asarray(boxes, dtype=np.float32).reshape(-1, 4).copy()
    b[:, 0::2] = (b[:, 0::2] * (nw / w) + left).clip(0.0, float(WIDTH))
    b[:, 1::2] = (b[:, 1::2] * (nh / h) + top).clip(0.0, float(HEIGHT))
    keep = ((b[:, 2] - b[:, 0]) >= 2.0) & ((b[:, 3] - b[:, 1]) >= 2.0)
    return canvas, b[keep]


def dedup_boxes_iou(boxes: list[tuple[float, float, float, float]], iou_thr: float = 0.85):
    if len(boxes) <= 1:
        return boxes
    arr = np.asarray(boxes, dtype=np.float32)
    areas = (arr[:, 2] - arr[:, 0]) * (arr[:, 3] - arr[:, 1])
    kept = []
    for i in np.argsort(-areas):
        b = arr[i]
        dup = False
        for k in kept:
            ix1, iy1 = max(b[0], k[0]), max(b[1], k[1])
            ix2, iy2 = min(b[2], k[2]), min(b[3], k[3])
            inter = max(0.0, ix2 - ix1) * max(0.0, iy2 - iy1)
            union = max(1e-6, (b[2] - b[0]) * (b[3] - b[1]) + (k[2] - k[0]) * (k[3] - k[1]) - inter)
            if inter / union >= iou_thr:
                dup = True
                break
        if not dup:
            kept.append(b)
    return [tuple(map(float, k)) for k in kept]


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


def frame_sig(gray_384: np.ndarray):
    dh, ph = compute_dhash_phash(gray_384)
    return hashlib.md5(gray_384.tobytes()).digest(), dh, ph, cv2.resize(gray_384, (24, 16), interpolation=cv2.INTER_AREA).reshape(-1)


def frame_sig_with_flip(gray_384: np.ndarray):
    return frame_sig(gray_384), frame_sig(np.ascontiguousarray(gray_384[:, ::-1]))


def _thumb_match(t1: np.ndarray, t2: np.ndarray) -> bool:
    a, b = t1.astype(np.float32), t2.astype(np.float32)
    if float(np.mean(np.abs(a - b))) > 15.0:
        return False
    a0, b0 = a - float(a.mean()), b - float(b.mean())
    na, nb = float(np.linalg.norm(a0)), float(np.linalg.norm(b0))
    return na >= 1e-4 and nb >= 1e-4 and float(np.dot(a0, b0) / (na * nb)) >= 0.90


class RefDedupIndex:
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
            dd, dp = (dh ^ self.dh_list[j]).bit_count(), (ph ^ self.ph_list[j]).bit_count()
            if dd <= 4 or dp <= 4 or (dd <= 6 and dp <= 6):
                return True
        if fsig is not None:
            fmd5, fdh, fph, fth = fsig
            if fmd5 in self.md5s:
                return True
            for j in self._query(fdh, fph):
                dd, dp = (fdh ^ self.dh_list[j]).bit_count(), (fph ^ self.ph_list[j]).bit_count()
                if (dd <= 4 or dp <= 4 or (dd <= 6 and dp <= 6)) and _thumb_match(fth, self.th_list[j]):
                    return True
        return False


def rf_prefix(key: str) -> str | None:
    return key.rsplit(":", 1)[-1].split(".rf.", 1)[0] if ".rf." in key else None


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
def index_compcars(root: Path):
    base = root / "CompCars/data"
    holdout = set((base / "train_test_split/classification/test.txt").read_text(encoding="ascii").splitlines())
    labels = base / "label"
    train_items, test_items = [], []
    for lp in sorted(labels.rglob("*.txt")):
        rel = lp.relative_to(labels).with_suffix(".jpg").as_posix()
        fields = lp.read_text(encoding="ascii", errors="ignore").split()
        if len(fields) != 6 or fields[1] != "1":
            continue
        x1, y1, x2, y2 = map(int, fields[2:])
        rec = (base / "image" / rel, [(float(x1 - 1), float(y1 - 1), float(x2), float(y2))], 0, PSRC_COMPCARS, CFLAG_CAR, f"cc:{rel}")
        (test_items if rel in holdout else train_items).append(rec)
    return train_items, test_items


def index_stanford(root: Path, split: str):
    base = root / "StanfordCars"
    records = loadmat(base / f"devkit/cars_{split}_annos.mat", simplify_cells=True)["annotations"]
    img_dir = base / f"cars_{split}"
    out = []
    for r in records:
        x1, y1, x2, y2 = int(r["bbox_x1"]), int(r["bbox_y1"]), int(r["bbox_x2"]), int(r["bbox_y2"])
        out.append((img_dir / r["fname"], [(float(x1 - 1), float(y1 - 1), float(x2), float(y2))], 0, PSRC_STANFORD, CFLAG_CAR, f"sc_{split}:{r['fname']}"))
    return out


def index_coco(root: Path, split: str):
    ann_p = root / "COCO2017/annotations" / f"instances_{split}.json"
    if not ann_p.exists():
        return {"mot_clean": [], "mot_crowd": [], "neg_clean": []}
    ann = json.loads(ann_p.read_bytes())
    img_dir = root / "COCO2017" / split
    mot_cflag = {3: CFLAG_CAR, 4: CFLAG_MOTO, 6: CFLAG_HEAVY, 7: CFLAG_TRAIN, 8: CFLAG_HEAVY}
    excl_ids = {2, 3, 4, 6, 7, 8, 9}
    boxes_mot, flags_mot = defaultdict(list), defaultdict(int)
    has_crowd, has_excl = set(), set()
    for a in ann["annotations"]:
        cid, iid = a["category_id"], a["image_id"]
        if cid in excl_ids:
            has_excl.add(iid)
        if cid in mot_cflag:
            if a.get("iscrowd", 0):
                has_crowd.add(iid)
            else:
                x, y, w, h = a["bbox"]
                if min(w, h) > 0:
                    boxes_mot[iid].append((float(x), float(y), float(x + w), float(y + h)))
                    flags_mot[iid] |= mot_cflag[cid]
    mot_clean, mot_crowd, neg_clean = [], [], []
    for im in ann["images"]:
        iid = im["id"]
        p = img_dir / im["file_name"]
        key = f"coco_{split}:{im['file_name']}"
        if iid in boxes_mot and iid not in has_crowd:
            mot_clean.append((p, boxes_mot[iid], 0, PSRC_COCO, flags_mot[iid], key))
        elif iid in has_crowd:
            mot_crowd.append((p, key))
        if iid not in has_excl:
            neg_clean.append((p, NDOM_COCO, SSRC_COCO, 0, key))
    return {"mot_clean": mot_clean, "mot_crowd": mot_crowd, "neg_clean": neg_clean}


def index_oi7_train(root: Path):
    pva = root / "openimages-v7-person-vehicle-animal-yolo"
    ba = root / "openimages-v7-bird-airplane-yolo"
    csv_rel = Path("cache/open-images-v7/train/labels/detections.csv")
    cls_rel = Path("cache/open-images-v7/train/metadata/classes.csv")
    csv_p = (ba / csv_rel) if (ba / csv_rel).exists() else (pva / csv_rel)
    cls_csv = (ba / cls_rel) if (ba / cls_rel).exists() else (pva / cls_rel)
    if not csv_p.exists() or not cls_csv.exists():
        return None
    name_to_mid = {}
    for line in cls_csv.read_text(encoding="utf-8").splitlines():
        if "," in line:
            mid, cname = line.split(",", 1)
            name_to_mid[cname.strip()] = mid.strip()

    person_mids: set[str] = set()
    animal_mids: set[str] = set()
    yaml_p = pva / "dataset.yaml"
    if yaml_p.exists():
        import yaml

        names = yaml.safe_load(yaml_p.read_text(encoding="utf-8"))["names"]
        person_mids = {name_to_mid[names[i]] for i in range(0, 8) if names[i] in name_to_mid}
        animal_mids = {name_to_mid[names[i]] for i in range(43, 100) if names[i] in name_to_mid}

    pva_img_dir = (pva / "images/train") if (pva / "images/train").exists() else (pva / "yolo/images/train")
    have_pva: set[str] = set()
    if pva_img_dir.exists():
        with os.scandir(pva_img_dir) as it:
            for e in it:
                if e.name.endswith(".jpg"):
                    have_pva.add(e.name[:-4])
    ba_img_dir = ba / "yolo/images/train"
    ba_lbl_dir = ba / "yolo/labels/train"
    ba_air, ba_bird, have_ba = set(), set(), set()
    if ba_lbl_dir.exists():
        for lf in ba_lbl_dir.iterdir():
            if lf.suffix != ".txt":
                continue
            stem = lf.stem
            if not (ba_img_dir / f"{stem}.jpg").exists():
                continue
            have_ba.add(stem)
            for ln in lf.read_text().splitlines():
                ps = ln.split()
                if len(ps) >= 5:
                    if int(ps[0]) == 0:
                        ba_air.add(stem)
                    elif int(ps[0]) == 1:
                        ba_bird.add(stem)

    all_have = have_pva | have_ba
    mot_boxes, mot_flags = defaultdict(list), defaultdict(int)
    mot_any, mot_bad, blk_all, blk_land, has_anim, has_pers = set(), set(), set(), set(), set(), set()
    with csv_p.open("r", encoding="utf-8") as f:
        hdr = f.readline().rstrip("\r\n").split(",")
        i_img, i_lbl = hdr.index("ImageID"), hdr.index("LabelName")
        i_x0, i_x1, i_y0, i_y1 = hdr.index("XMin"), hdr.index("XMax"), hdr.index("YMin"), hdr.index("YMax")
        i_dep, i_grp, i_ins = hdr.index("IsDepiction"), hdr.index("IsGroupOf"), hdr.index("IsInside")
        for line in f:
            p = line.rstrip("\r\n").split(",")
            if len(p) <= i_ins:
                continue
            iid = p[i_img]
            if iid not in all_have:
                continue
            lbl = p[i_lbl]
            if lbl in OI7_VEH_ALL_BLK:
                blk_all.add(iid)
                if lbl in OI7_LAND_VEH_BLK:
                    blk_land.add(iid)
            if lbl in OI7_MOT_MIDS:
                mot_any.add(iid)
                if p[i_dep] == "1" or p[i_grp] == "1" or p[i_ins] == "1":
                    mot_bad.add(iid)
                elif iid in have_pva:
                    x0, x1, y0, y1 = float(p[i_x0]), float(p[i_x1]), float(p[i_y0]), float(p[i_y1])
                    if x1 > x0 and y1 > y0:
                        mot_boxes[iid].append((x0, y0, x1, y1))
                        mot_flags[iid] |= OI7_MOT_MIDS[lbl]
            elif lbl in OI7_PARENT_VEH_MIDS and p[i_dep] == "1":
                mot_bad.add(iid)
            if iid in have_pva:
                if lbl in animal_mids:
                    has_anim.add(iid)
                if lbl in person_mids:
                    has_pers.add(iid)

    clean_mot = sorted(s for s in mot_boxes if s not in mot_bad)
    ambig_mot = sorted(s for s in (mot_any & have_pva) if s in mot_bad)
    ba_air_c = sorted(s for s in ba_air if s not in blk_land)
    ba_bird_c = sorted(s for s in (ba_bird - ba_air) if s not in blk_all)
    pva_anim_c = sorted(s for s in has_anim if s not in blk_all and s not in have_ba)
    anim_set = set(pva_anim_c)
    pva_pers_c = sorted(s for s in has_pers if s not in blk_all and s not in have_ba and s not in anim_set)
    return {
        "pva_img_dir": pva_img_dir,
        "ba_img_dir": ba_img_dir,
        "clean_mot": clean_mot,
        "mot_boxes": mot_boxes,
        "mot_flags": mot_flags,
        "ambig_mot": ambig_mot,
        "ba_air": ba_air_c,
        "ba_bird": ba_bird_c,
        "pva_anim": pva_anim_c,
        "pva_pers": pva_pers_c,
    }


def _decode_pos(item):
    path, boxes, banner, src_id, cflag, key = item
    img = read_gray(path)
    if img is None:
        return None
    if banner > 0:
        img = img[:-banner]
    canvas, b = on_canvas_canonical(img, boxes)
    if len(b) == 0:
        return None
    sig, fsig = frame_sig_with_flip(canvas)
    return canvas, b, src_id, cflag, sig, fsig, key


def _decode_oi7_pos(item):
    path, norm_boxes, cflag, stem = item
    img = read_gray(path)
    if img is None:
        return None
    ih, iw = img.shape[:2]
    xyxy = dedup_boxes_iou([(x0 * iw, y0 * ih, x1 * iw, y1 * ih) for x0, y0, x1, y1 in norm_boxes])
    canvas, b = on_canvas_canonical(img, xyxy)
    if len(b) == 0:
        return None
    sig, fsig = frame_sig_with_flip(canvas)
    return canvas, b, PSRC_OI7, cflag, sig, fsig, f"oi7:{stem}"


def _decode_neg(item):
    path, dom_id, ssrc_id, banner, key = item
    img = read_gray(path)
    if img is None:
        return None
    raw_sig = raw_fsig = None
    if banner > 0:
        if img.shape[0] <= banner:
            return None
        raw_c, _ = on_canvas_canonical(img, None)
        raw_sig, raw_fsig = frame_sig_with_flip(raw_c)
        img = img[:-banner]
    canvas, _ = on_canvas_canonical(img, None)
    sig, fsig = frame_sig_with_flip(canvas)
    return canvas, dom_id, ssrc_id, sig, fsig, raw_sig, raw_fsig, key


def main() -> None:
    ap = argparse.ArgumentParser(description="Prepare multi-domain zero-leakage datasets for Vehicle AF.")
    ap.add_argument("--dataset-root", type=Path, required=True, help="Root directory containing datasets.")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for prepared .npy splits.")
    ap.add_argument("--workers", type=int, default=16)
    args = ap.parse_args()

    t0 = time.time()
    root = args.dataset_root
    out_dir = args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    ref = RefDedupIndex()
    pos_ref = RefDedupIndex()
    ref_rf: set[str] = set()
    manifest: dict = {"eval": {}, "cal": {}, "train": {}}

    cc_tr, cc_te = index_compcars(root)
    sc_tr, sc_te = index_stanford(root, "train"), index_stanford(root, "test")
    coco_tr = index_coco(root, "train2017")
    coco_va = index_coco(root, "val2017")
    oi7_tr = index_oi7_train(root)

    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        def _write_pos_eval(prefix: str, items, decoder, limit: int | None = None):
            w = StreamingNpyU8(out_dir / f"{prefix}-frames.npy")
            boxes_l, flags_l = [], []
            for res in pool.map(decoder, items, chunksize=32):
                if res is None:
                    continue
                canvas, b, _, cflag, sig, fsig, _ = res
                if ref.is_collision(sig, fsig):
                    continue
                w.append(canvas)
                boxes_l.append(b)
                flags_l.append(cflag)
                ref.add_one(*sig)
                if limit is not None and w.count >= limit:
                    break
            n = w.close()
            save_csr(out_dir, prefix, boxes_l)
            np.save(out_dir / f"{prefix}-cflags.npy", np.asarray(flags_l, dtype=np.uint8))
            return n

        # 1. Official held-out tests & calibration positives (indexed into ref first)
        manifest["eval"]["test_compcars"] = _write_pos_eval("test_compcars", cc_te, _decode_pos)
        manifest["eval"]["test_stanford"] = _write_pos_eval("test_stanford", sc_te, _decode_pos)
        if coco_va["mot_clean"]:
            manifest["eval"]["coco_val_mot"] = _write_pos_eval("coco_val_mot", coco_va["mot_clean"], _decode_pos)

        cc_tr_s = sorted(cc_tr, key=lambda r: det_hash_u64(r[5]))
        sc_tr_s = sorted(sc_tr, key=lambda r: det_hash_u64(r[5]))
        manifest["cal"]["cal_compcars"] = _write_pos_eval("cal_compcars", cc_tr_s[:3600], _decode_pos, limit=1800)
        manifest["cal"]["cal_stanford"] = _write_pos_eval("cal_stanford", sc_tr_s[:2000], _decode_pos, limit=1000)

        coco_tr_s = sorted(coco_tr["mot_clean"], key=lambda r: det_hash_u64(r[5]))
        if coco_tr_s:
            manifest["cal"]["cal_coco_pos"] = _write_pos_eval("cal_coco_pos", coco_tr_s[:3000], _decode_pos, limit=min(1500, len(coco_tr_s) // 5))

        oi7_pos_items = []
        if oi7_tr is not None:
            for s in oi7_tr["clean_mot"]:
                oi7_pos_items.append((oi7_tr["pva_img_dir"] / f"{s}.jpg", oi7_tr["mot_boxes"][s], oi7_tr["mot_flags"][s], s))
            oi7_pos_items.sort(key=lambda r: det_hash_u64(f"oi7:{r[3]}"))
            manifest["cal"]["cal_oi7_pos"] = _write_pos_eval("cal_oi7_pos", oi7_pos_items[:5000], _decode_oi7_pos, limit=min(2500, len(oi7_pos_items) // 5))
            # Seed ambiguous/depicted OI7 vehicles into pos_ref
            for res in pool.map(_decode_neg, [(oi7_tr["pva_img_dir"] / f"{s}.jpg", 0, 0, 0, s) for s in oi7_tr["ambig_mot"]], chunksize=32):
                if res is not None:
                    pos_ref.add_one(*res[3])

        for res in pool.map(_decode_neg, [(p, 0, 0, 0, k) for p, k in coco_tr["mot_crowd"]], chunksize=32):
            if res is not None:
                pos_ref.add_one(*res[3])

        # 2. Build deduplicated train_pos (populates pos_ref BEFORE negative pools!)
        w_tp = StreamingNpyU8(out_dir / "train_pos-frames.npy")
        tp_boxes, tp_srcs, tp_flags = [], [], []
        seen_tp: set[bytes] = set()
        for items, dec in ((cc_tr_s + sc_tr_s + coco_tr_s, _decode_pos), (oi7_pos_items, _decode_oi7_pos)):
            for res in pool.map(dec, items, chunksize=32):
                if res is None:
                    continue
                canvas, b, src_id, cflag, sig, fsig, _ = res
                if sig[0] in seen_tp or ref.is_collision(sig, fsig):
                    continue
                seen_tp.add(sig[0])
                w_tp.append(canvas)
                tp_boxes.append(b)
                tp_srcs.append(src_id)
                tp_flags.append(cflag)
                pos_ref.add_one(*sig)
        manifest["train"]["train_pos"] = w_tp.close()
        manifest["train"]["train_pos_boxes"] = save_csr(out_dir, "train_pos", tp_boxes)
        np.save(out_dir / "train_pos-src.npy", np.asarray(tp_srcs, dtype=np.int16))
        np.save(out_dir / "train_pos-cflags.npy", np.asarray(tp_flags, dtype=np.uint8))

        # 3. Multi-domain negative pools -> 10% cross_cal_neg + 90% train_neg (with -subsrc.npy)
        neg_items: list[tuple[Path, int, int, int, str]] = []
        if (root / "MBAOD/Images").exists():
            for sp_dir in ("Train - V1 - Clean", "Vaild"):
                d = root / "MBAOD/Images" / sp_dir
                if d.exists():
                    for p in sorted(d.glob("*.jpg")):
                        neg_items.append((p, NDOM_MBAOD, SSRC_MBAOD, 0, f"mbaod:{p.name}"))
        if (root / "fgvc-aircraft-2013b/data").exists():
            fg = root / "fgvc-aircraft-2013b/data"
            for sp in ("train", "val"):
                for k in (fg / f"images_{sp}.txt").read_text(encoding="ascii").split():
                    neg_items.append((fg / "images" / f"{k}.jpg", NDOM_AIRCRAFT, SSRC_FGVC, 20, f"fgvc:{k}"))
        neg_items.extend(coco_tr["neg_clean"])
        if oi7_tr is not None:
            for s in oi7_tr["ba_air"]:
                neg_items.append((oi7_tr["ba_img_dir"] / f"{s}.jpg", NDOM_AIRCRAFT, SSRC_OI7_AIR, 0, f"oi7air:{s}"))
            for s in oi7_tr["ba_bird"]:
                neg_items.append((oi7_tr["ba_img_dir"] / f"{s}.jpg", NDOM_BIRDS, SSRC_OI7_BIRD, 0, f"oi7brd:{s}"))
            for s in oi7_tr["pva_anim"]:
                neg_items.append((oi7_tr["pva_img_dir"] / f"{s}.jpg", NDOM_ANIMAL, SSRC_OI7_ANIMAL, 0, f"oi7ani:{s}"))
            for s in oi7_tr["pva_pers"]:
                neg_items.append((oi7_tr["pva_img_dir"] / f"{s}.jpg", NDOM_PERSON, SSRC_OI7_PERSON, 0, f"oi7prs:{s}"))
        if (root / "CUB_200_2011/images.txt").exists():
            cub_r = root / "CUB_200_2011"
            imgs = dict(l.split(maxsplit=1) for l in (cub_r / "images.txt").read_text().splitlines())
            spl = dict(l.split() for l in (cub_r / "train_test_split.txt").read_text().splitlines())
            for k in sorted(imgs):
                if spl[k] == "1":
                    neg_items.append((cub_r / "images" / imgs[k], NDOM_BIRDS, SSRC_CUB, 0, f"cub:{k}"))

        neg_items.sort(key=lambda r: det_hash_u64(r[4]))
        cal_negs = [it for it in neg_items if det_hash_u64(f"split:{it[4]}") % 10 == 0]
        tr_negs = [it for it in neg_items if det_hash_u64(f"split:{it[4]}") % 10 != 0]

        w_cn = StreamingNpyU8(out_dir / "cross_cal_neg-frames.npy")
        w_tn = StreamingNpyU8(out_dir / "train_neg-frames.npy")
        cn_doms, cn_ssrc, tn_doms, tn_ssrc = [], [], [], []
        seen_n: set[bytes] = set()

        for is_cal, subset in ((True, cal_negs), (False, tr_negs)):
            for res in pool.map(_decode_neg, subset, chunksize=32):
                if res is None:
                    continue
                canvas, dom_id, ssrc_id, sig, fsig, raw_sig, raw_fsig, key = res
                rp = rf_prefix(key)
                if sig[0] in seen_n or (rp is not None and rp in ref_rf):
                    continue
                if ref.is_collision(sig, fsig) or pos_ref.is_collision(sig, fsig):
                    continue
                if raw_sig is not None and (ref.is_collision(raw_sig, raw_fsig) or pos_ref.is_collision(raw_sig, raw_fsig)):
                    continue
                seen_n.add(sig[0])
                if is_cal:
                    w_cn.append(canvas)
                    cn_doms.append(dom_id)
                    cn_ssrc.append(ssrc_id)
                    ref.add_one(*sig)
                    if raw_sig is not None:
                        ref.add_one(*raw_sig)
                    if rp is not None:
                        ref_rf.add(rp)
                else:
                    w_tn.append(canvas)
                    tn_doms.append(dom_id)
                    tn_ssrc.append(ssrc_id)

        manifest["cal"]["cross_cal_neg"] = w_cn.close()
        np.save(out_dir / "cross_cal_neg-doms.npy", np.asarray(cn_doms, dtype=np.int16))
        np.save(out_dir / "cross_cal_neg-subsrc.npy", np.asarray(cn_ssrc, dtype=np.int16))
        manifest["train"]["train_neg"] = w_tn.close()
        np.save(out_dir / "train_neg-doms.npy", np.asarray(tn_doms, dtype=np.int16))
        np.save(out_dir / "train_neg-subsrc.npy", np.asarray(tn_ssrc, dtype=np.int16))

    manifest["elapsed_sec"] = round(time.time() - t0, 1)
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Prepared vehicle dataset in {out_dir}: {json.dumps(manifest)}", flush=True)


if __name__ == "__main__":
    main()
