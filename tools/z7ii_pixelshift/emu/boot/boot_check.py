#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Helpers of the emulator boot test (boot_test.sh). Standard library only.

  variants MODULE OUTDIR        damaged and wrong-version copies of a Z72APP.BIN
  loader ANCHOR.bin HEAP.bin BASE
                                the r5 host's loader result from two memory dumps
  pngdiff REF.png PNG...        mean absolute difference over the panel (screens equal?)
  dngpix DNG...                 SHA-256 of a DNG's main image pixel bytes (header ignored)
"""
import hashlib
import os
import struct
import sys
import zlib

HEADER = 64
STATUS = {1: 'NO_CARD', 2: 'NO_FILE', 3: 'BAD_SIZE', 4: 'ALLOC_FAILED', 5: 'READ_FAILED',
          6: 'CLOSE_FAILED', 7: 'BAD_HEADER', 8: 'BAD_CRC', 9: 'BAD_RELOC', 10: 'MODULE_FAILED',
          11: 'LOADED'}
# struct load_diagnostics of the released r5 host (36 words; host/diagnostics.h has grown since,
# the first 35 fields keep their places and status stays the last word).
DIAG = ['version', 'size', 'started_ms', 'elapsed_ms', 'app_wait_ms', 'card_wait_ms', 'polls', 'slot',
        'attempts', 'read_retries', 'file_bytes', 'requested_bytes', 'actual_bytes', 'read_calls',
        'read_failures', 'max_request_bytes', 'open_failures', 'close_failures', 'open_rc', 'read_rc',
        'close_rc', 'failed_read_rc', 'failed_read_actual', 'open_ms', 'read_ms', 'close_ms',
        'allocate_ms', 'image_ms', 'crc_ms', 'bss_ms', 'reloc_ms', 'cache_ms', 'entry_ms', 'module_result',
        'retained_failed_image']


def variants(module, outdir):
    """Each case is what a user could plausibly end up with on a card."""
    src = open(module, 'rb').read()
    h = list(struct.unpack('<16I', src[:HEADER]))
    os.makedirs(outdir, exist_ok=True)

    def header(words, body=src[HEADER:]):
        words = list(words)
        words[8] = 0
        words[8] = zlib.crc32(struct.pack('<16I', *words) + body) & 0xffffffff
        return struct.pack('<16I', *words) + body

    if header(h) != src:
        raise SystemExit('variants: the module CRC does not follow the host rule')
    image = h[4]
    flip = bytearray(src)
    flip[HEADER + 1000] ^= 0x40
    reloc_flip = bytearray(src)
    reloc_flip[-2] ^= 0x01
    bad_reloc = bytearray(src[HEADER:])
    struct.pack_into('<I', bad_reloc, image, image + 16)
    cases = {
        'truncated_half': src[:len(src) // 2],
        'truncated_header': src[:40],
        'truncated_tail4': src[:-4],
        'bitflip_image': bytes(flip),
        'bitflip_reloc': bytes(reloc_flip),
        'zero_length': b'',
        'garbage': hashlib.shake_256(b'z72 garbage').digest(len(src)),
        'wrong_abi': header([h[0], 2] + h[2:]),
        'wrong_target': header(h[:2] + [0x01600072] + h[3:]),
        'bss_too_large': header(h[:5] + [12 << 20] + h[6:]),
        'oversize': src + bytes(4 << 20),
        'bad_reloc_crc_ok': header(h, bytes(bad_reloc)),
        'bad_entry': header(h[:6] + [image + 2] + h[7:]),
    }
    for name, data in cases.items():
        with open(os.path.join(outdir, name + '.BIN'), 'wb') as f:
            f.write(data)
    print(' '.join(sorted(cases)))


def loader(anchor_path, heap_path, base):
    a0, a1 = struct.unpack('<II', open(anchor_path, 'rb').read(8))
    if not a0 or (a0 ^ a1) != 0xffffffff:
        print(f'loader: anchor {a0:#x} {a1:#x}: the host did not start')
        return 1
    heap = open(heap_path, 'rb').read()
    at = a0 - base
    if at < 0 or at + 200 > len(heap):
        print(f'loader: state {a0:#x} outside the dumped window {base:#x}+{len(heap):#x}')
        return 1
    w = struct.unpack_from('<50I', heap, at)
    size = w[13]
    if w[12] != 1 or size < 4 * len(DIAG) or size > 4 * 64:
        print(f'loader: unexpected diagnostics header {w[12]:#x} {size:#x}')
        return 1
    d = dict(zip(DIAG, w[12:12 + len(DIAG)]))
    status = w[12 + size // 4 - 1]
    print(f"status={STATUS.get(status, status)} slot={d['slot']} polls={d['polls']} attempts={d['attempts']} "
          f"file_bytes={d['file_bytes']} app_wait_ms={d['app_wait_ms']} elapsed_ms={d['elapsed_ms']} "
          f"module_result={d['module_result']} image={w[9]:#x} memory={w[10]:#x} "
          f"retained_failed_image={d['retained_failed_image']:#x}")
    return 0


def png(path):
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise SystemExit(f'{path}: not a PNG')
    i, idat, width, height, bpp = 8, b'', 0, 0, 0
    while i < len(data):
        n, kind = struct.unpack('>I4s', data[i:i + 8])
        chunk = data[i + 8:i + 8 + n]
        i += 12 + n
        if kind == b'IHDR':
            width, height, depth, colour = struct.unpack('>IIBB', chunk[:10])
            if depth != 8 or colour not in (2, 6) or chunk[12]:
                raise SystemExit(f'{path}: only 8-bit RGB/RGBA, not interlaced')
            bpp = 3 if colour == 2 else 4
        elif kind == b'IDAT':
            idat += chunk
    raw = zlib.decompress(idat)
    stride = width * bpp
    rows, prev, p = [], bytearray(stride), 0
    for _ in range(height):
        f, line = raw[p], bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return width, height, bpp, rows


def samples(img):
    width, height, bpp, rows = img
    return [rows[y][x * bpp + k] for y in range(0, height, 4) for x in range(0, width, 4) for k in range(3)]


def pngdiff(ref, paths):
    r = samples(png(ref))
    for path in paths:
        s = samples(png(path))
        mad = sum(abs(a - b) for a, b in zip(r, s)) / len(r) if len(s) == len(r) else 255.0
        print(f'{path}: mad={mad:.2f} {"same" if mad < 2 else "different"}')


def dng_ifds(d, off, seen):
    while off and off not in seen and off + 2 <= len(d):
        seen.add(off)
        n = struct.unpack_from('<H', d, off)[0]
        tags = {}
        for i in range(n):
            tag, kind, count, value = struct.unpack_from('<HHII', d, off + 2 + 12 * i)
            fmt = {3: 'H', 4: 'I'}.get(kind)
            if fmt and count * struct.calcsize(fmt) > 4:
                tags[tag] = list(struct.unpack_from('<%d%s' % (count, fmt), d, value))
            elif fmt == 'H':
                tags[tag] = list(struct.unpack_from('<%dH' % count, d, off + 10 + 12 * i))
            else:
                tags[tag] = [value]
        yield tags
        for sub in tags.get(0x14a, []):
            yield from dng_ifds(d, sub, seen)
        off = struct.unpack_from('<I', d, off + 2 + 12 * n)[0]


def dngpix(paths):
    for path in paths:
        d = open(path, 'rb').read()
        if d[:4] != b'II*\0':
            raise SystemExit(f'{path}: not a little-endian TIFF')
        main = max(dng_ifds(d, struct.unpack_from('<I', d, 4)[0], set()), key=lambda t: t.get(0x100, [0])[0])
        offsets = main.get(0x111) or main.get(0x144)
        counts = main.get(0x117) or main.get(0x145)
        h, total = hashlib.sha256(), 0
        for o, c in zip(offsets, counts):
            h.update(d[o:o + c])
            total += c
        print(f'{path}: {main[0x100][0]}x{main[0x101][0]} bytes={total} sha256={h.hexdigest()}')


def main(argv):
    if len(argv) >= 3 and argv[0] == 'variants':
        return variants(argv[1], argv[2])
    if len(argv) == 4 and argv[0] == 'loader':
        return loader(argv[1], argv[2], int(argv[3], 0))
    if len(argv) >= 3 and argv[0] == 'pngdiff':
        return pngdiff(argv[1], argv[2:])
    if len(argv) >= 2 and argv[0] == 'dngpix':
        return dngpix(argv[1:])
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]) or 0)
