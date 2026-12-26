#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Patch a COPY of a Z 7II NEF so its Exif IFD looks like a Viltrox lens wrote it.

Only the Exif lens fields are touched; pixel data, the MakerNote and every
other byte stay as they were. Host test tool, not camera code.

  simulate_lens.py FILE MODEL [--make-empty | --make-absent] [--spec a/b,c/d,e/f,g/h | --spec-zero | --spec-absent]
"""
import argparse
import struct
import sys


def ifd_entries(data, offset):
    count = struct.unpack_from("<H", data, offset)[0]
    return count, [struct.unpack_from("<HHII", data, offset + 2 + 12 * i) for i in range(count)]


def find(entries, tag):
    for i, e in enumerate(entries):
        if e[0] == tag:
            return i, e
    return None, None


def remove(data, exif, tag):
    count, entries = ifd_entries(data, exif)
    i, _ = find(entries, tag)
    if i is None:
        return
    nxt = struct.unpack_from("<I", data, exif + 2 + 12 * count)[0]
    kept = [e for e in entries if e[0] != tag]
    struct.pack_into("<H", data, exif, len(kept))
    for j, e in enumerate(kept):
        struct.pack_into("<HHII", data, exif + 2 + 12 * j, *e)
    struct.pack_into("<I", data, exif + 2 + 12 * len(kept), nxt)
    data[exif + 6 + 12 * len(kept):exif + 6 + 12 * count] = bytes(12)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("file")
    p.add_argument("model")
    g = p.add_mutually_exclusive_group()
    g.add_argument("--make-empty", action="store_true")
    g.add_argument("--make-absent", action="store_true")
    s = p.add_mutually_exclusive_group()
    s.add_argument("--spec")
    s.add_argument("--spec-zero", action="store_true")
    s.add_argument("--spec-absent", action="store_true")
    a = p.parse_args()
    with open(a.file, "r+b") as f:
        head = bytearray(f.read(1 << 20))
        assert head[:4] == b"II*\0", "not a little-endian TIFF"
        root = struct.unpack_from("<I", head, 4)[0]
        _, entries = ifd_entries(head, root)
        _, e = find(entries, 0x8769)
        exif = e[3]
        _, entries = ifd_entries(head, exif)
        _, model = find(entries, 0xa434)
        assert model and model[1] == 2 and model[2] > 4, "LensModel"
        text = a.model.encode("ascii")
        assert len(text) < model[2], "model longer than the stored field"
        head[model[3]:model[3] + model[2]] = text + bytes(model[2] - len(text))
        i, make = find(entries, 0xa433)
        if a.make_empty and make:
            struct.pack_into("<HHII", head, exif + 2 + 12 * i, 0xa433, 2, 1, 0)
        if a.make_absent:
            remove(head, exif, 0xa433)
        _, entries = ifd_entries(head, exif)
        i, spec = find(entries, 0xa432)
        if spec and (a.spec or a.spec_zero):
            values = [0] * 8
            if a.spec:
                values = [int(x) for pair in a.spec.split(",") for x in pair.split("/")]
            struct.pack_into("<8I", head, spec[3], *values)
        if a.spec_absent:
            remove(head, exif, 0xa432)
        f.seek(0)
        f.write(head)
    return 0


if __name__ == "__main__":
    sys.exit(main())
