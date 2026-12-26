#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Copy a NEF and change one Exif field of IFD0's Exif IFD (harness test input only).

Usage: exif_patch.py SRC DST iso|exposure|aperture|focal|lens

  iso       ISOSpeedRatings (0x8827, SHORT): +100
  exposure  ExposureTime (0x829a, RATIONAL): denominator x2
  aperture  FNumber (0x829d, RATIONAL): numerator +10
  focal     FocalLength (0x920a, RATIONAL): numerator +10
  lens      LensModel (0xa434, ASCII): first character replaced

Only the value bytes change; offsets, sizes and pixel data stay as they are.
"""
import struct
import sys

FIELDS = {'iso': 0x8827, 'exposure': 0x829a, 'aperture': 0x829d, 'focal': 0x920a, 'lens': 0xa434}


def entries(data, order, offset):
    count = struct.unpack_from(order + 'H', data, offset)[0]
    for i in range(count):
        at = offset + 2 + 12 * i
        tag, kind, n = struct.unpack_from(order + 'HHI', data, at)
        yield tag, kind, n, at


def main():
    if len(sys.argv) != 4 or sys.argv[3] not in FIELDS:
        sys.exit(__doc__)
    src, dst, field = sys.argv[1], sys.argv[2], sys.argv[3]
    data = bytearray(open(src, 'rb').read())
    order = {b'II': '<', b'MM': '>'}[bytes(data[:2])]
    ifd0 = struct.unpack_from(order + 'I', data, 4)[0]
    exif = next(struct.unpack_from(order + 'I', data, at + 8)[0]
                for tag, _, _, at in entries(data, order, ifd0) if tag == 0x8769)
    want = FIELDS[field]
    for tag, kind, n, at in entries(data, order, exif):
        if tag != want:
            continue
        if kind == 3:                                   # SHORT, inline
            value = struct.unpack_from(order + 'H', data, at + 8)[0]
            struct.pack_into(order + 'H', data, at + 8, value + 100)
        elif kind == 5:                                 # RATIONAL, out of line
            where = struct.unpack_from(order + 'I', data, at + 8)[0]
            num, den = struct.unpack_from(order + 'II', data, where)
            if field == 'exposure':
                den *= 2
            else:
                num += 10
            struct.pack_into(order + 'II', data, where, num, den)
        elif kind == 2:                                 # ASCII
            where = at + 8 if n <= 4 else struct.unpack_from(order + 'I', data, at + 8)[0]
            data[where] = ord('X') if data[where] != ord('X') else ord('Y')
        else:
            sys.exit(f'unexpected type {kind} for {field}')
        open(dst, 'wb').write(data)
        return
    sys.exit(f'{field} (0x{want:04x}) not found in the Exif IFD')


if __name__ == '__main__':
    main()
