#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Randomised structure test of the in-camera NEF lens-name rewrite (plugins/lens_exif/rewrite.c).

Generates small synthetic TIFF files with a Z 7II IFD0 and an Exif IFD of random size and
content (0 to 172 entries, LensModel/LensMake/LensSpecification present, absent, of the wrong
type or count, inline or out of line, Viltrox names in other spellings, random next-IFD
words, random file tails, and random byte damage), runs the camera code on each through the
host harness (built with AddressSanitizer and UBSan by fuzz.sh) and checks:
  - no sanitizer report, no crash, a known result;
  - any result other than "written": the file is byte-identical to the input;
  - "written": the old bytes are unchanged except the 4-byte IFD0 ExifIFD pointer, which now
    points to a word-aligned IFD at the old end of file; that IFD is sorted, keeps every
    original entry except LensMake byte for byte, keeps the next-IFD word, and
    its LensMake reads back as the brand in the model; a second run
    returns "current" and leaves the file unchanged.
Host test tool, not camera code. Usage: fuzz.py HARNESS WORKDIR [CASES (500)] [SEED (1)]
"""
import os
import random
import struct
import subprocess
import sys

NAMES = [
    (["Viltrox AF 35mm f/1.2 Z", "viltrox af 35mm f1.2 z", "Viltrox AF 14mm F4.0 Z"], "Viltrox"),
    (["TAMRON 28-75mm F/2.8 Di III VXD G2 A063Z", " Tamron\t28-75mm F/2.8"], "Tamron"),
    (["NIKKOR Z 24-70mm f/4 S", "NIKON 50mm f/1.8"], "NIKON"),
]
OTHER = ["AF 50mm F1.8", "", "TamronX 28-75mm", "AF Viltrox 35mm", "X" * 95]
RESULTS = {"written", "current", "other", "layout", "open", "changed", "append", "reopen", "commit"}
MAKE, MODEL, SPEC, EXIF, MODEL0 = 0xa433, 0xa434, 0xa432, 0x8769, 0x110


class File:
    def __init__(self, size):
        self.b = bytearray(size)
        self.cursor = 0x100

    def put(self, data, align=2):
        self.cursor = (self.cursor + align - 1) & ~(align - 1)
        at = self.cursor
        self.b[at:at + len(data)] = data
        self.cursor += len(data)
        return at


def ascii_entry(f, tag, text, rng):
    raw = text.encode("latin-1") + b"\0" * rng.choice([1, 1, 1, 2, 3])
    if rng.random() < 0.05:
        raw += b" " * rng.randint(1, 4)
    if len(raw) <= 4:
        return struct.pack("<HHI", tag, 2, len(raw)) + raw.ljust(4, b"\0")
    return struct.pack("<HHII", tag, 2, len(raw), f.put(raw))


def make_case(rng):
    size = rng.choice([4096, 6000, 8192, 12288]) + rng.randint(0, 3)
    f = File(size)
    f.b[0:8] = b"II*\0" + struct.pack("<I", 8)
    lens = rng.random() < 0.8
    row = rng.choice(NAMES)
    models, brand = row if lens else (OTHER, None)
    model_text = rng.choice(models)
    body = b"NIKON Z 7_2\0" if rng.random() < 0.9 else b"NIKON Z 6_2\0"
    exif_at = rng.choice([0x800, 0x900, 0xa00]) + rng.choice([0, 0, 2])
    ifd0 = [struct.pack("<HHII", MODEL0, 2, 12, f.put(body)),
            struct.pack("<HHII", EXIF, 4 if rng.random() < 0.97 else 3, 1, exif_at)]
    f.b[8:10] = struct.pack("<H", len(ifd0))
    for i, e in enumerate(ifd0):
        f.b[10 + 12 * i:22 + 12 * i] = e
    # Exif IFD: filler tags around the lens tags, sorted unless damage is requested.
    entries = {}
    n_fill = rng.choice([0, 1, 5, 20, 30, 40, 45, 50, 60, 120, 160, 168, 169, 170, 171, 172])
    for t in rng.sample(range(0x8800, 0xa400), n_fill):
        entries[t] = struct.pack("<HHII", t, 4, 1, rng.getrandbits(32))
    if rng.random() < 0.95:
        entries[MODEL] = ascii_entry(f, MODEL, model_text, rng)
    mk = rng.random()
    if mk < 0.3:
        entries[MAKE] = ascii_entry(f, MAKE, rng.choice(["", " ", "Viltrox", "VILTROX", "Nikon"]), rng)
    elif mk < 0.4:
        entries[MAKE] = struct.pack("<HHII", MAKE, 7, 4, 0)
    sp = rng.random()
    if sp < 0.4:
        vals = [rng.choice([0, 1, 35]) for _ in range(8)]
        entries[SPEC] = struct.pack("<HHII", SPEC, 5, 4, f.put(struct.pack("<8I", *vals), 4))
    elif sp < 0.5:
        entries[SPEC] = struct.pack("<HHII", SPEC, rng.choice([3, 4, 5]), rng.choice([1, 2, 3, 8]),
                                    rng.getrandbits(32) % size)
    keys = sorted(entries)
    if len(keys) > 172:
        keys = keys[:172]
    if rng.random() < 0.05:
        rng.shuffle(keys)
    nxt = rng.choice([0] * 8 + [8, size - 1, size, 0xffffffff])
    ifd = struct.pack("<H", len(keys)) + b"".join(entries[k] for k in keys) + struct.pack("<I", nxt)
    f.b[exif_at:exif_at + len(ifd)] = ifd[:max(0, size - exif_at)]
    if rng.random() < 0.08:  # random damage in IFD0 or the Exif IFD
        for _ in range(rng.randint(1, 4)):
            at = rng.choice([8, exif_at]) + rng.randint(0, 40)
            if at < size:
                f.b[at] ^= 1 << rng.randint(0, 7)
    return bytes(f.b), brand


def ifd(b, at):
    n = struct.unpack_from("<H", b, at)[0]
    return [bytes(b[at + 2 + 12 * i:at + 14 + 12 * i]) for i in range(n)], struct.unpack_from("<I", b, at + 2 + 12 * n)[0]


def ascii_value(b, e):
    kind, count = struct.unpack_from("<HI", e, 2)
    data = e[8:8 + count] if count <= 4 else b[struct.unpack_from("<I", e, 8)[0]:][:count]
    return data.split(b"\0")[0].rstrip(b" ").decode("latin-1")


def check_written(before, after, brand):
    problems = []
    exif_ptr_at = None
    n0 = struct.unpack_from("<H", before, 8)[0]
    for i in range(n0):
        if struct.unpack_from("<H", before, 10 + 12 * i)[0] == EXIF:
            exif_ptr_at = 10 + 12 * i + 8
    old_exif = struct.unpack_from("<I", before, exif_ptr_at)[0]
    new_exif = struct.unpack_from("<I", after, exif_ptr_at)[0]
    if new_exif % 4 or not len(before) <= new_exif < len(before) + 4:
        problems.append(f"new Exif IFD at {new_exif} (old size {len(before)})")
        return problems
    diff = [i for i in range(len(before)) if before[i] != after[i]]
    if any(not exif_ptr_at <= i < exif_ptr_at + 4 for i in diff):
        problems.append(f"old bytes changed outside the pointer: {diff[:8]}")
    old_entries, old_next = ifd(before, old_exif)
    new_entries, new_next = ifd(after, new_exif)
    tags = [struct.unpack_from("<H", e)[0] for e in new_entries]
    if tags != sorted(tags) and [struct.unpack_from("<H", e)[0] for e in old_entries] == \
            sorted(struct.unpack_from("<H", e)[0] for e in old_entries):
        problems.append("new IFD not sorted")
    if new_next != old_next:
        problems.append("next-IFD word changed")
    kept_old = [e for e in old_entries if struct.unpack_from("<H", e)[0] != MAKE]
    kept_new = [e for e in new_entries if struct.unpack_from("<H", e)[0] != MAKE]
    if kept_old != kept_new:
        problems.append("Exif entries other than LensMake differ")
    old_make = next((e for e in old_entries if struct.unpack_from("<H", e)[0] == MAKE), None)
    if old_make is not None and (struct.unpack_from("<H", old_make, 2)[0] != 2 or
                                 ascii_value(before, old_make).strip()):
        problems.append("existing LensMake was overwritten")
    by = {struct.unpack_from("<H", e)[0]: e for e in new_entries}
    if MAKE not in by or ascii_value(after, by[MAKE]) != brand:
        problems.append("LensMake wrong")
    if MAKE in by:
        kind, count, value = struct.unpack_from("<HII", by[MAKE], 2)
        if kind != 2 or (count > 4 and value + count > len(after)):
            problems.append("LensMake value outside the file or invalid type")
    return problems


def run(harness, path):
    p = subprocess.run([harness, "rewrite", path], capture_output=True, text=True)
    if p.returncode or p.stderr.strip():
        return None, (p.stderr or "").strip()[-400:] or f"exit {p.returncode}"
    return p.stdout.split()[0].split("=", 1)[1], ""


def main():
    harness, work = sys.argv[1], sys.argv[2]
    cases = int(sys.argv[3]) if len(sys.argv) > 3 else 500
    seed = int(sys.argv[4]) if len(sys.argv) > 4 else 1
    rng = random.Random(seed)
    os.makedirs(work, exist_ok=True)
    path = os.path.join(work, "fuzz.NEF")
    counts, failures = {}, 0
    for case in range(cases):
        data, brand = make_case(rng)
        with open(path, "wb") as fh:
            fh.write(data)
        result, err = run(harness, path)
        after = open(path, "rb").read()
        problems = []
        if result is None:
            problems.append("harness crashed or sanitizer report: " + err)
        elif result not in RESULTS:
            problems.append("unknown result " + result)
        elif result == "written":
            problems += check_written(data, after, brand)
            again, err = run(harness, path)
            if again != "current" or open(path, "rb").read() != after:
                problems.append(f"second pass gave {again} or changed the file {err}")
        elif after != data:
            problems.append(f"result {result} but the file changed")
        counts[result] = counts.get(result, 0) + 1
        if problems:
            failures += 1
            keep = os.path.join(work, f"fail-{case}.NEF")
            with open(keep, "wb") as fh:
                fh.write(data)
            print(f"FAIL case {case} (seed {seed}): {'; '.join(problems)} (input kept: {keep})")
            if failures >= 10:
                break
    os.remove(path)
    print("results: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))
    print(f"cases: {case + 1}, failures: {failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
