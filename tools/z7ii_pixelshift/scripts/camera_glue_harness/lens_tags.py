#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare the lens tags of two DNG headers (little-endian TIFF, IFD0 + Exif IFD).

Usage: lens_tags.py CAMERA_HEADER DESKTOP_HEADER. Prints the OpcodeList3 summary of the
first file and "lens tags camera == desktop" when LensMake, LensModel, LensInfo,
LensSpecification and OpcodeList3 are byte-identical; exits 1 otherwise."""
import struct
import sys

TAGS = {0xA433: "LensMake", 0xA434: "LensModel", 50736: "LensInfo",
        0xA432: "LensSpecification", 51022: "OpcodeList3"}
SIZES = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 7: 1, 10: 8}


def ifd(b, off):
    n = struct.unpack_from("<H", b, off)[0]
    out = {}
    for i in range(n):
        tag, typ, cnt, val = struct.unpack_from("<HHII", b, off + 2 + 12 * i)
        size = SIZES.get(typ, 1) * cnt
        at = val if size > 4 else off + 2 + 12 * i + 8
        out[tag] = b[at:at + size]
    return out


def lens_tags(path):
    b = open(path, "rb").read()
    if b[:4] != b"II*\0":
        sys.exit("%s: not a little-endian TIFF" % path)
    root = ifd(b, struct.unpack_from("<I", b, 4)[0])
    tags = {t: root[t] for t in TAGS if t in root}
    if 0x8769 in root:
        exif = ifd(b, struct.unpack_from("<I", root[0x8769], 0)[0])
        tags.update({t: exif[t] for t in TAGS if t in exif})
    return tags


def opcodes(data):
    """Opcode ids and their double parameters (big-endian)."""
    count = struct.unpack_from(">I", data, 0)[0]
    at, out = 4, []
    for _ in range(count):
        op, _ver, _flags, size = struct.unpack_from(">IIII", data, at)
        params = data[at + 16:at + 16 + size]
        if op == 3:
            out.append("FixVignetteRadial k=" + " ".join("%.9g" % v for v in struct.unpack_from(">5d", params)))
        elif op == 14:
            planes = struct.unpack_from(">I", params, 0)[0]
            kr = struct.unpack_from(">15d", params, 4)
            last = max([i for i, v in enumerate(kr) if v] + [0])
            out.append("WarpRectilinear2 planes=%d kr=%s" % (planes, " ".join("%.9g" % v for v in kr[:last + 1])))
        else:
            out.append("opcode %d" % op)
        at += 16 + size
    return out


def main():
    cam, desk = lens_tags(sys.argv[1]), lens_tags(sys.argv[2])
    if 51022 in cam:
        for line in opcodes(cam[51022]):
            print("  camera " + line)
    else:
        print("  camera: no OpcodeList3")
    diff = [TAGS[t] for t in TAGS if cam.get(t) != desk.get(t)]
    if diff:
        print("lens tags differ: " + ", ".join(diff))
        return 1
    print("lens tags camera == desktop (%s)" % ", ".join(TAGS[t] for t in TAGS if t in cam))
    return 0


if __name__ == "__main__":
    sys.exit(main())
