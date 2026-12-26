#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare complete files from the two-processor model and a local reference."""
import argparse
import filecmp
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

FORMATS = ("dng", "tif", "nefx", "jpeg", "fast", "adaptive")


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as data:
        for block in iter(lambda: data.read(1 << 22), b""):
            sha.update(block)
    return sha.hexdigest()


def run(exe, fmt, root, frames, options):
    env = {k: v for k, v in os.environ.items() if not k.startswith(("HARNESS_", "DUAL_", "FAULT_"))}
    env.update(HARNESS_POOL_FREE="4800000", HARNESS_POOL1_FREE="22233024")
    env.update(options)
    start = time.monotonic()
    r = subprocess.run([exe, fmt, str(frames), root], env=env, text=True, capture_output=True, timeout=600)
    elapsed = time.monotonic() - start
    info = dict(re.findall(r"(\w+)=([^\s]+)", r.stdout + " " + r.stderr))
    cancelled = "FAULT_CANCEL_PERCENT" in options
    expected = "0x110" if cancelled else "0"
    if (r.returncode or info.get("status") != expected or
            any(info.get(k) != "0" for k in ("violations", "open_handles"))):
        raise RuntimeError(f"{fmt} {options} exit {r.returncode}\n{r.stdout}\n{r.stderr}")
    files = list((root / "B/Synthesis").iterdir())
    if cancelled and not files:
        return None, info, elapsed
    if cancelled or len(files) != 1 or files[0].suffix == ".TMP":
        raise RuntimeError(f"unexpected output {files}")
    return files[0], info, elapsed


def cases(fmt, faults):
    yield "dual", {"DUAL_EVICT": "1"} if fmt in ("nefx", "jpeg") else {}
    if not faults:
        return
    if fmt in ("dng", "fast", "adaptive"):
        yield "cancel", {"FAULT_CANCEL_PERCENT": "55"}
        yield "no-memory", {"DUAL_FAULT": "no-memory"}
        yield "late-master", {"HARNESS_POLL_US": "5000"}
        yield "no-helper", {"DUAL_CORE": "0", "HARNESS_HELPER": "0"}
    if fmt == "dng":
        for mode in ("2", "3"):
            yield f"cores-{mode}", {"DUAL_CORE": mode}
        for fault in ("no-window", "no-link", "seal", "post", "delay"):
            yield fault, {"DUAL_FAULT": fault}
        for free in ("12000000", "6000000", "4000000", "3200000", "0"):
            yield f"pool-{free}", {"HARNESS_POOL1_FREE": free}
    if fmt in ("fast", "adaptive"):
        for fault in ("align", "stream"):
            yield fault, {"DUAL_FAULT": fault}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="directory containing card_sim and dual_sim")
    parser.add_argument("frames", type=Path, nargs="+", help="4, 8, 16 or 32 NEFs in burst order")
    parser.add_argument("--reference", type=Path, help="card_sim from an earlier checkout")
    parser.add_argument("--formats", choices=FORMATS, nargs="+", default=FORMATS)
    parser.add_argument("--faults", action="store_true")
    args = parser.parse_args()
    n = len(args.frames)
    if n not in (4, 8, 16, 32):
        parser.error("expected 4, 8, 16 or 32 NEFs")
    sources = [p.resolve(strict=True) for p in args.frames]
    hashes = {p: digest(p) for p in set(sources)}
    with tempfile.TemporaryDirectory(prefix="pixel-merge-") as tmp:
        root = Path(tmp)
        dcim = root / "B/DCIM/100NZ7_2"
        dcim.mkdir(parents=True)
        (root / "B/Synthesis").mkdir()
        for i, path in enumerate(sources, 2):
            (dcim / f"DSC_{i:04d}.NEF").symlink_to(path)
        for fmt in args.formats:
            original, info, seconds = run(args.reference or args.build / "card_sim", fmt, root, n, {})
            ref = original.rename(root / "reference")
            print(f"{fmt} x{n} reference {seconds:.3f}s ops={info['ops']} bytes={ref.stat().st_size}", flush=True)
            for label, options in cases(fmt, args.faults):
                new, stats, seconds = run(args.build / "dual_sim", fmt, root, n,
                                          {"HARNESS_HELPER": "1", **options})
                if label == "cancel":
                    print(f"{fmt} x{n} clean cancellation {seconds:.3f}s", flush=True)
                    continue
                filecmp.clear_cache()
                if not filecmp.cmp(ref, new, shallow=False):
                    raise RuntimeError(f"{fmt} x{n} {label} different files, {stats}")
                active = "streams" if fmt in ("fast", "adaptive") else "commands"
                retry = int(label in ("post", "delay", "align", "stream"))
                local = label in ("no-memory", "align")
                if int(stats.get("retries", -1)) != retry or (int(stats[active]) == 0) != local:
                    raise RuntimeError(f"{fmt} x{n} {label} unexpected peer path, {stats}")
                print(f"{fmt} x{n} {label} identical {seconds:.3f}s ops={stats['ops']} "
                      f"{active}={stats[active]} assisted={stats['assisted']} retries={retry}", flush=True)
                new.unlink()
            ref.unlink()
    if any(digest(p) != h for p, h in hashes.items()):
        raise RuntimeError("a source NEF changed")
    print("all comparisons passed, source NEFs unchanged")


if __name__ == "__main__":
    main()
