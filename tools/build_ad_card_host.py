"""Package the four independent-memory card modules for the r5 host."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from extensions.tools.module import build


def build_card_host():
    abi = ROOT / 'extensions/sdk/abi'
    defines = ('Z72_CARD_LOADER', 'Z72_MENU_EXTRA_ROWS=1', 'Z72_CARD_DUAL_PRIVATE')
    return build(ROOT / 'host/host.c', target_cpu='cortex-a7', include_dirs=(abi, ROOT / 'extensions/sdk/menu'),
                 defines=defines)


def stage_companion(files):
    payload = files['Z72SLV.BIN']
    if payload[:4] != b'Z72S' or len(payload) < 128:
        raise ValueError('Invalid published slave image')
    size, image, bss = struct.unpack_from('<III', payload, 12)
    staging_bytes = (len(payload)+63) & ~63
    if size != len(payload) or image+bss+staging_bytes > 15 << 20:
        raise ValueError('Published slave image and file staging must fit in 15 MiB')
    loader, report = build(ROOT / 'host/card_slave.c', ROOT / 'host/slave_loader.c', slave=True)
    files['Z72SMAIN.BIN'] = payload
    files['Z72SLV.BIN'] = loader
    print(f'Companion memory {image+bss} bytes | staging {staging_bytes} bytes | entry '
          f'{report["image_bytes"]+report["bss_bytes"]} bytes')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', required=True, type=Path)
    parser.add_argument('--modules-dir', required=True, type=Path, help='Directory of freshly built feature images')
    parser.add_argument('--output-dir', required=True, type=Path)
    args = parser.parse_args()
    if args.output_dir.exists():
        parser.error('Output directory must be new')

    checksums = dict(line.split(maxsplit=1)[::-1] for line in
                     (args.baseline / 'SHA256SUMS').read_text(encoding='ascii').splitlines())
    feature_images = ('Z72APP.BIN', 'Z72SLV.BIN')
    names = (*feature_images, 'Z72NPCAL.BIN', *(f'SHUTTER{i}.WAV' for i in range(1, 6)), 'LICENSE')
    files = {}
    for name in names:
        if name in feature_images:
            files[name] = (args.modules_dir / name).read_bytes()
        else:
            data = (args.baseline / name).read_bytes()
            if sha256(data).hexdigest() != checksums.get(name):
                raise ValueError(f'Published baseline checksum mismatch for {name}')
            files[name] = data

    header = (ROOT / 'extensions/sdk/core/version.h').read_text(encoding='utf-8-sig')
    version = re.search(r'^#define\s+Z72_MODULE_VERSION\s+"([^"]+)"', header, re.MULTILINE)
    if not version:
        raise ValueError('Missing Z72_MODULE_VERSION in the source tree')
    files['VERSION'] = (version[1] + '\n').encode('ascii')
    files['NOTICE'] = (ROOT / 'NOTICE').read_text(encoding='utf-8').encode('utf-8')
    licenses = ROOT / 'extensions/plugins/android_mta/third_party'
    for name in ('LICENSE-BearSSL.txt', 'LICENSE-Menu-Font.txt'):
        files[name] = (licenses / name).read_text(encoding='utf-8').encode('utf-8')

    files['Z72MAIN.BIN'] = files.pop('Z72APP.BIN')
    stage_companion(files)
    loader, report = build_card_host()
    files['Z72APP.BIN'] = loader
    files['README.md'] = (ROOT / 'docs/card-installation.md').read_bytes()
    args.output_dir.mkdir()
    hashes = []
    for name, data in sorted(files.items()):
        (args.output_dir / name).write_bytes(data)
        if name.isascii():
            hashes.append(f'{sha256(data).hexdigest()}  {name}')
    (args.output_dir / 'SHA256SUMS').write_text('\n'.join(hashes)+'\n', encoding='ascii', newline='\n')
    print(f'{args.output_dir} | {files["VERSION"].decode().strip()} | card loader BSS {report["bss_bytes"]} bytes')


if __name__ == '__main__':
    main()
