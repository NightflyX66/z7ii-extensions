#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the released C 1.70-r5 host members from the owner's own stock members.

The released host builder (tools/build-master/src/patch.rs) carries the exact r5 host code
and patch sites. This script applies them the way tools/build-master/src/firmware.rs does
(patch, append, CRC-16) and checks every input and output hash, so the emulator boots the
same master and slave bytes a camera flashed with 1.70-r5 runs. The stock members come from
the owner's own Z7_2_0170.bin and are never written anywhere but the output directory.
"""
import argparse
import binascii
import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PATCH_RS = Path('tools/build-master/src/patch.rs')


def patch_source(path):
    if path:
        return Path(path).read_text(encoding='utf-8')
    if (ROOT / PATCH_RS).exists():
        return (ROOT / PATCH_RS).read_text(encoding='utf-8')
    # Fall back to the committed builder when the working tree no longer has it.
    return subprocess.check_output(['git', '-C', str(ROOT), 'show', f'HEAD:{PATCH_RS.as_posix()}'],
                                   text=True)


def rust_bytes(body):
    return bytes(int(v, 16) for v in re.findall(r'0x([0-9a-fA-F]{2})\b', body))


def parse(text):
    def string(name):
        return re.search(rf'pub const {name}: &str =\s*"([0-9a-f]{{64}})"', text).group(1)

    def array(name):
        match = re.search(rf'pub const {name}: &\[u8; (\d+)\] = &\[(.*?)\];', text, re.S)
        data = rust_bytes(match.group(2))
        if len(data) != int(match.group(1)):
            raise ValueError(f'{name}: {len(data)} bytes, declared {match.group(1)}')
        return data

    def patches(name):
        body = re.search(rf'pub const {name}: &\[\(usize, &\[u8\]\)\] = &\[(.*?)\n\];', text, re.S).group(1)
        return [(int(off, 16), rust_bytes(data))
                for off, data in re.findall(r'\(\s*0x([0-9a-fA-F]+),\s*&\[(.*?)\],?\s*\)', body, re.S)]

    return dict(stock=string('STOCK_SHA'), stock_slave=string('STOCK_SLAVE_SHA'),
                master=string('MASTER_SHA'), slave=string('SLAVE_SHA'),
                master_code=array('MASTER_CODE'), slave_code=array('SLAVE_CODE'),
                master_patches=patches('MASTER_PATCHES'), slave_patches=patches('SLAVE_PATCHES'))


def member(stock, stock_sha, patches, code, result_sha, what):
    if hashlib.sha256(stock).hexdigest() != stock_sha or binascii.crc_hqx(stock, 0):
        raise SystemExit(f'{what}: not the original C 1.70 member')
    out = bytearray(stock[:-2])
    for offset, data in patches:
        if offset + len(data) > len(out):
            raise SystemExit(f'{what}: patch at {offset:#x} outside the member')
        out[offset:offset + len(data)] = data
    out += code
    out += binascii.crc_hqx(out, 0).to_bytes(2, 'big')
    if hashlib.sha256(out).hexdigest() != result_sha:
        raise SystemExit(f'{what}: result differs from the released r5 member')
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--master', type=Path, required=True, help='stock eg1840_mas_01700')
    ap.add_argument('--slave', type=Path, required=True, help='stock eg1840_sla_01700')
    ap.add_argument('--patch-rs', help='patch.rs of the released builder (default: tools/build-master)')
    ap.add_argument('--output', type=Path, required=True, help='new directory for master.bin, slave.bin')
    a = ap.parse_args()
    p = parse(patch_source(a.patch_rs))
    master = member(a.master.read_bytes(), p['stock'], p['master_patches'], p['master_code'], p['master'],
                    'master')
    slave = member(a.slave.read_bytes(), p['stock_slave'], p['slave_patches'], p['slave_code'], p['slave'],
                   'slave')
    a.output.mkdir(parents=True, exist_ok=False)
    (a.output / 'master.bin').write_bytes(master)
    (a.output / 'slave.bin').write_bytes(slave)
    print(f'master {p["master"]}\nslave  {p["slave"]}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
