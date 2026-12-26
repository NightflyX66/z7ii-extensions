"""Test qemu-expeed's unpack_fw_update.py --model z6ii|z7ii without Nikon firmware.

Builds synthetic update packages with the container layout and the encoder of
tools/build.py (transform_payload), filled with random bytes, and checks that
the qemu-expeed unpacker recovers the master and slave members byte-exactly.
It also checks that the XOR tables of Firmware.cs and build.py give the same
mask for every position, that the sha256 check still rejects the synthetic
files without the test flag, and that z6ii mode decodes like the unpacker of
the upstream commit (origin/main, read with git show).

Needs numpy (the unpacker uses it) and Firmware.cs from the commit pinned in
qemu-expeed's Dockerfile. Writes only to --work.

  python3 qemu_expeed_unpack_test.py --qemu-expeed PATH/TO/qemu-expeed \\
      --firmware-cs Firmware.cs --work WORKDIR

PATH/TO/qemu-expeed is a checkout with the --model patch described in
docs/advanced-pixel-shift/EMULATION_Z7II.md ("Unpacker patch").
"""
import argparse
import binascii
import hashlib
import importlib.util
from pathlib import Path
import random
import struct
import subprocess
import sys

import numpy as np

sys.dont_write_bytecode = True  # no __pycache__ next to build.py or the clone
ROOT = Path(__file__).resolve().parents[3]


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def with_crc(data):
    """Append the CRC that makes container_members() accept the member."""
    return data + binascii.crc_hqx(data, 0).to_bytes(2, 'big')


def synthetic_package(build, members, rng):
    """Same packing as build.build_package, with a random 20-byte header."""
    offset = 48 + 32 * len(members)
    directory = bytearray(struct.pack('>4I', len(members), offset, 0, 0))
    for name, value in members:
        directory.extend(struct.pack('>16s4I', name, offset, len(value), 0, 0))
        offset += len(value)
    body = b' ' * 32 + directory + b''.join(value for _, value in members)
    body += binascii.crc_hqx(body, 0).to_bytes(2, 'big') + bytes(14)
    packed = rng.randbytes(20) + bytes(12) + b' ' * 32 + build.transform_payload(body[32:])
    # build.py's own decoder must accept it, as it does for the real package.
    if build.container_members(b' ' * 32 + build.transform_payload(packed[64:])) != members:
        raise SystemExit('build.py roundtrip failed')
    return packed


def check_tables(build, tables):
    """Compare the combined masks over a full 2**24 period, by code."""
    enc = np.frombuffer(build.ENCODING_TABLES, np.uint8)
    low, middle, high = enc[:256], enc[256:512], enc[512:]
    o1, o2, o3 = tables
    deltas = [sorted(set((a ^ b).tolist())) for a, b in ((o1, low), (o2, middle), (o3, high))]
    i = np.arange(1 << 24, dtype=np.uint32)
    # qemu index i is build.py position i (package[0x20 + i] vs package[64:], position + 32)
    qemu = o1[i & 255] ^ o2[(i >> 8) & 255] ^ o3[(i >> 16) & 255]
    ours = low[i & 255] ^ middle[(i >> 8) & 255] ^ high[(i >> 16) & 255]
    same = bool(np.array_equal(qemu, ours))
    print(f'table deltas Ord1/2/3 vs build.py: {[[hex(v) for v in d] for d in deltas]}; '
          f'combined mask equal for all 2**24 positions: {same}')
    if not same:
        raise SystemExit('XOR tables differ')


def run(cmd, expect_ok):
    result = subprocess.run(cmd, capture_output=True, text=True)
    if (result.returncode == 0) != expect_ok:
        raise SystemExit(f'unexpected exit {result.returncode}: {cmd}\n{result.stdout}{result.stderr}')
    return result.stdout + result.stderr


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--qemu-expeed', type=Path, required=True)
    ap.add_argument('--firmware-cs', type=Path, required=True)
    ap.add_argument('--work', type=Path, required=True)
    ap.add_argument('--seed', type=int, default=1840)
    ap.add_argument('--upstream', default='origin/main', help='upstream ref of the clone to compare z6ii with')
    args = ap.parse_args()
    args.work.mkdir(parents=True, exist_ok=True)
    rng = random.Random(args.seed)

    build = load_module('z7ii_build', ROOT / 'tools/build.py')
    script = args.qemu_expeed / 'scripts/unpack_fw_update.py'
    unpacker = load_module('qe_unpack', script)
    original_src = subprocess.check_output(
        ['git', '-C', args.qemu_expeed, 'show', f'{args.upstream}:scripts/unpack_fw_update.py'])
    (args.work / 'unpack_original.py').write_bytes(original_src)
    original = load_module('qe_unpack_original', args.work / 'unpack_original.py')
    original.FIRMWARE_CS_PATH = str(args.firmware_cs)

    # The constants must be the ones z7ii-extensions uses (tools/build.py).
    z7 = unpacker.MODELS['z7ii']
    if z7['sha256'] != build.STOCK_PACKAGE_SHA:
        raise SystemExit('z7ii sha256 differs from build.STOCK_PACKAGE_SHA')
    if z7['components'] != ('eg1840_mas_01700', 'eg1840_sla_01700'):
        raise SystemExit('z7ii component names differ')
    z6 = unpacker.MODELS['z6ii']
    if (z6['sha256'], z6['components']) != (original.FIRMWARE_SHA256, original.COMPONENTS):
        raise SystemExit('z6ii constants changed')
    if (unpacker.FIRMWARE_SHA256, unpacker.COMPONENTS) != (original.FIRMWARE_SHA256, original.COMPONENTS):
        raise SystemExit('legacy constant names changed')

    tables = unpacker.load_tables(str(args.firmware_cs))
    check_tables(build, tables)

    for model, prefix in (('z7ii', b'eg1840'), ('z6ii', b'eg1850')):
        # Sizes cross several 64 KiB steps so Ord3 is exercised; decoys around the targets.
        members = [
            (b'decoy_head_0001'.ljust(16, b'\0'), with_crc(rng.randbytes(70_001))),
            (prefix + b'_mas_01700', with_crc(rng.randbytes(300_003))),
            (b'eg1840_mas_01600' if model == 'z7ii' else b'eg1850_mas_01600',
             with_crc(rng.randbytes(5_000))),
            (prefix + b'_sla_01700', with_crc(rng.randbytes(200_005))),
            (b'decoy_tail_0002'.ljust(16, b'\0'), with_crc(rng.randbytes(1_234))),
        ]
        package = args.work / f'synthetic_{model}.bin'
        package.write_bytes(synthetic_package(build, members, rng))
        names = [name.decode() for name, _ in members if name.startswith(prefix + b'_') and
                 name.endswith(b'01700')]
        expected = {name.decode(): value for name, value in members}

        # Without the test flag the sha256 check must refuse the synthetic file.
        out = run([sys.executable, script, '--model', model, '--firmware-cs', args.firmware_cs,
                   '-o', args.work / f'refused_{model}', package], expect_ok=False)
        if 'sha256 differs' not in out:
            raise SystemExit(f'unexpected refusal message: {out}')
        cmd = [sys.executable, script, '--model', model, '--firmware-cs', args.firmware_cs,
               '--test-skip-sha256', '-o', args.work / f'out_{model}', package]
        if model == 'z6ii':
            # z6ii is the default: also run without --model.
            run([sys.executable, script, '--firmware-cs', args.firmware_cs, '--test-skip-sha256',
                 '-o', args.work / 'out_default', package], expect_ok=True)
        print(run(cmd, expect_ok=True).rstrip())
        for name in names:
            got = (args.work / f'out_{model}' / name).read_bytes()
            ok = got == expected[name]
            print(f'{model} {name}: {len(got)} bytes, byte-exact {ok}, sha256 {hashlib.sha256(got).hexdigest()[:16]}')
            if not ok:
                raise SystemExit(f'{model} {name} mismatch')
            if model == 'z6ii' and (args.work / 'out_default' / name).read_bytes() != got:
                raise SystemExit('default model differs from --model z6ii')
        # The other model's names must not be found in this package.
        other = 'z6ii' if model == 'z7ii' else 'z7ii'
        out = run([sys.executable, script, '--model', other, '--firmware-cs', args.firmware_cs,
                   '--test-skip-sha256', '-o', args.work / f'wrong_{model}', package], expect_ok=False)
        if 'no component' not in out:
            raise SystemExit(f'unexpected error for the wrong model: {out}')

        # z6ii decoding is unchanged: the upstream functions give the same files.
        data = package.read_bytes()
        new_pkg = unpacker.decode(data, *tables)
        old_pkg = original.decode(data, *original.load_tables())
        if new_pkg != old_pkg:
            raise SystemExit('decode differs from upstream')
        if model == 'z6ii':
            original.write_components(old_pkg, str(args.work / 'out_upstream'))
            for name in names:
                if (args.work / 'out_upstream' / name).read_bytes() != expected[name]:
                    raise SystemExit('upstream z6ii output differs')
            print('z6ii: upstream unpacker functions give the same byte-exact members')
    print('OK')


if __name__ == '__main__':
    main()
