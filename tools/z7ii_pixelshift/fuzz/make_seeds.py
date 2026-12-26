#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make small fuzz seeds from Z 7II NEF files (the files themselves are never copied).

For each NEF:
  nef/<name>.prefix     the file up to the end of its last metadata structure (IFDs, their
                        out-of-line values, MakerNote, NikonNEFInfo); image blobs (raw strip,
                        JPEG previews, thumbnail) are left out. The fuzz targets map offsets
                        past the end of the input back into it (fz_vfile.h), so the strip
                        offsets stay valid without the pixel data.
  nefinfo/<name>.bin    the raw SubIFD 0xc7d5 NikonNEFInfo value (ps_lens_shot_parse).
  lens_exif/<name>.*    the prefix with the Exif LensModel replaced by each lens_names.h row
                        and a few variants (make empty, LensSpecification zero), so the
                        rewrite path is reached.

usage: make_seeds.py OUTDIR NEF...
"""
import os
import struct
import sys

TYPE_SIZE = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 6: 1, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8, 13: 4}
IMAGE_TAGS = {0x111, 0x201}       # StripOffsets, JPEGInterchangeFormat: blobs, not metadata


def ifd(data, at, base, ends, subs):
    """Record the extent of the IFD at absolute offset `at` (offsets relative to `base`)."""
    if at + 2 > len(data):
        return []
    count = struct.unpack_from('<H', data, at)[0]
    ends.append(at + 6 + 12 * count)
    out = []
    for i in range(count):
        e = at + 2 + 12 * i
        tag, kind, n, value = struct.unpack_from('<HHII', data, e)
        size = TYPE_SIZE.get(kind, 1) * n
        out.append((tag, kind, n, value, e))
        if size > 4 and tag not in IMAGE_TAGS and tag != 0x927c and tag != 0xc7d5:
            ends.append(base + value + size)
        if tag in subs:
            subs[tag](tag, kind, n, value)
    return out


def scan(data):
    ends = []
    nefinfo = []
    note = []

    def sub_ifds(tag, kind, n, value):
        for k in range(n if n > 1 else 1):
            off = struct.unpack_from('<I', data, value + 4 * k)[0] if n > 1 else value
            if n > 1:
                ends.append(value + 4 * n)
            ifd(data, off, 0, ends, {0xc7d5: lambda t, k2, n2, v2: nefinfo.append((v2, n2))})

    def exif(tag, kind, n, value):
        ifd(data, value, 0, ends, {0x927c: lambda t, k2, n2, v2: note.append((v2, n2))})

    root = struct.unpack_from('<I', data, 4)[0]
    ifd(data, root, 0, ends, {0x14a: sub_ifds, 0x8769: exif})
    for at, n in nefinfo:
        ends.append(at + n)
    for at, n in note:
        # MakerNote: "Nikon\0" + version + TIFF header at +10; IFD offsets relative to +10.
        ends.append(at + 18)
        first = struct.unpack_from('<I', data, at + 14)[0]
        ifd(data, at + 10 + first, at + 10, ends, {})
        # Keep the whole note except its embedded preview JPEG (MakerNote 0x11 IFD values
        # are kept by the walk above).
        ends.append(min(at + n, at + 10 + 0xf000))
    return max(ends), nefinfo


def lens_variant(prefix, model, make_empty=False, spec_zero=False):
    data = bytearray(prefix)
    root = struct.unpack_from('<I', data, 4)[0]
    exif = None
    count = struct.unpack_from('<H', data, root)[0]
    for i in range(count):
        tag, kind, n, value = struct.unpack_from('<HHII', data, root + 2 + 12 * i)
        if tag == 0x8769:
            exif = value
    count = struct.unpack_from('<H', data, exif)[0]
    for i in range(count):
        e = exif + 2 + 12 * i
        tag, kind, n, value = struct.unpack_from('<HHII', data, e)
        if tag == 0xa434 and kind == 2 and n > len(model):
            data[value:value + n] = model.encode() + bytes(n - len(model))
        if tag == 0xa433 and make_empty:
            struct.pack_into('<HHII', data, e, 0xa433, 2, 1, 0)
        if tag == 0xa432 and spec_zero and value + 32 <= len(data):
            data[value:value + 32] = bytes(32)
    return bytes(data)


def main():
    out = sys.argv[1]
    for sub in ('nef', 'nefinfo', 'lens_exif'):
        os.makedirs(os.path.join(out, sub), exist_ok=True)
    for path in sys.argv[2:]:
        name = os.path.splitext(os.path.basename(path))[0]
        with open(path, 'rb') as f:
            head = f.read(1 << 20)
        end, nefinfo = scan(head)
        prefix = head[:max(end, 4096)]
        with open(os.path.join(out, 'nef', name + '.prefix'), 'wb') as f:
            f.write(prefix)
        for at, n in nefinfo:
            with open(os.path.join(out, 'nefinfo', name + '.bin'), 'wb') as f:
                f.write(head[at:at + n])
        models = ['Viltrox AF 35mm f/1.2 LAB Z', 'Viltrox AF 35mm f/1.2 Z', 'Viltrox AF 14mm f/4.0 Z']
        for k, model in enumerate(models):
            for v, (me, sz) in enumerate(((False, False), (True, False), (False, True))):
                with open(os.path.join(out, 'lens_exif', '%s.%d%d' % (name, k, v)), 'wb') as f:
                    f.write(lens_variant(prefix, model, me, sz))
            # power-off at the first or second stop poll (last byte 16 or 17, fuzz_lens_exif.c)
            for stop in (16, 17):
                with open(os.path.join(out, 'lens_exif', '%s.%ds%d' % (name, k, stop)), 'wb') as f:
                    f.write(lens_variant(prefix, model, False, False) + bytes([stop]))
        print('%s: prefix %d bytes, NEFInfo %s' % (name, len(prefix), [n for _, n in nefinfo]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
