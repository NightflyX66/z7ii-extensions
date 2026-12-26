"""Build a relocatable native Thumb C module using LLVM, without vendor bytes."""
import argparse
import binascii
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TARGET = 0x01700072
HEADER = 64
MAX_FILE = 4 << 20
MAX_MEMORY = 12 << 20


def seal(data):
    data = bytearray(data)
    data[32:36] = bytes(4)
    struct.pack_into('<I', data, 32, binascii.crc32(data))
    return bytes(data)


def from_elf(data, *, slave=False):
    if data[:7] != b'\x7fELF\x01\x01\x01' or struct.unpack_from('<H', data, 18)[0] != 40:
        raise ValueError('Expected little-endian ELF32 ARM')
    entry, _, shoff = struct.unpack_from('<III', data, 24)
    shsize, count = struct.unpack_from('<HH', data, 46)
    if shsize != 40:
        raise ValueError('Unexpected section format')
    sections = [struct.unpack_from('<10I', data, shoff + i * 40) for i in range(count)]
    symbols = {}
    for section in sections:
        if section[1] != 2:
            continue
        strings = sections[section[6]]
        names = data[strings[4]:strings[4] + strings[5]]
        for off in range(section[4], section[4] + section[5], 16):
            name, value, _, _, _, index = struct.unpack_from('<IIIBBH', data, off)
            label = names[name:].split(b'\0', 1)[0].decode()
            if index == 0 and label:
                raise ValueError('Undefined module symbol: ' + label)
            symbols[label] = value
    image_size, memory_size = symbols['__image_end'], symbols['__memory_end']
    if not 0 < image_size <= memory_size or not entry & 1 or entry & ~1 >= image_size:
        raise ValueError('Invalid module image or Thumb entry')
    if memory_size > MAX_MEMORY:
        raise ValueError(f'Module image and BSS exceed the {MAX_MEMORY >> 20} MiB memory limit')
    image = bytearray(image_size)
    for _, kind, flags, addr, off, size, *_ in sections:
        if flags & 2 and kind != 8 and size:
            if addr + size > image_size:
                raise ValueError('Allocated section outside image')
            image[addr:addr + size] = data[off:off + size]
    relocations = []
    # Relative code/data references are already resolved by the linker.
    relative = {0, 3, 10, 25, 26, 28, 29, 30, 42, 45, 46, 49, 50, 51}
    for section in sections:
        if section[1] != 9 or not sections[section[7]][2] & 2:
            continue
        for off in range(section[4], section[4] + section[5], 8):
            address, info = struct.unpack_from('<II', data, off)
            kind = info & 255
            if kind == 2:  # R_ARM_ABS32: link-time image offset becomes runtime pointer.
                if address % 4 or address + 4 > image_size:
                    raise ValueError('Unaligned or out-of-bounds pointer relocation')
                value, = struct.unpack_from('<I', image, address)
                if value >= memory_size:
                    raise ValueError('Absolute pointer outside module')
                relocations.append(address)
            elif kind not in relative:
                raise ValueError(f'Unsupported ARM relocation {kind} at {address:#x}')
    relocations.sort()
    if len(set(relocations)) != len(relocations):
        raise ValueError('Duplicate relocation')
    file_size = HEADER + image_size + 4 * len(relocations)
    if file_size > MAX_FILE:
        raise ValueError(f'Module exceeds the {MAX_FILE >> 20} MiB file limit')
    magic = b'Z72S' if slave else b'Z72M'
    header = struct.pack('<4s15I', magic, 1, TARGET, file_size, image_size,
                         memory_size - image_size, entry & ~1, len(relocations), 0, *([0] * 7))
    packed = seal(header + image + b''.join(struct.pack('<I', off) for off in relocations))
    return packed, dict(image_bytes=image_size, bss_bytes=memory_size - image_size,
                        entry_offset=entry & ~1, relocations=relocations,
                        symbols={k: v for k, v in symbols.items() if k and not k.startswith('$')})


def build(source, *additional_sources, slave=False, sdk_dir=ROOT / "sdk", include_dirs=(), defines=(),
          target_cpu=None, check_sources=None, keep=(), source_flags=()):
    if slave:
        include_dirs = (*include_dirs, ROOT / 'sdk/abi')
    with tempfile.TemporaryDirectory(prefix='z72-native-module-') as folder:
        elf = Path(folder) / 'module.elf'
        cpu = target_cpu or ('cortex-a7' if slave else 'cortex-a9')
        relocation = ('-fno-pic', '-ffunction-sections', '-fdata-sections') if keep else ('-fPIC',)
        compiler = ['clang', '--target=arm-none-eabi', '-mcpu=' + cpu, '-mthumb',
                    '-mfloat-abi=soft', '-Os', *relocation, '-fvisibility=hidden',
                    '-ffreestanding', '-fno-builtin', '-fno-unwind-tables',
                    '-fno-asynchronous-unwind-tables', '-fno-stack-protector',
                    '-Wall', '-Wextra', '-Werror', *[f'-I{path}' for path in include_dirs],
                    *[f'-D{name}' for name in defines], '-I', sdk_dir]
        sources = (source, *additional_sources)
        if check_sources:
            check_sources(compiler, sources)
        flags_by_source = dict(source_flags)
        objects = []
        for index, unit in enumerate(sources):
            obj = Path(folder) / f'module-{index}.o'
            subprocess.run([*compiler, *flags_by_source.get(unit, ()), '-c', unit, '-o', obj], check=True)
            objects.append(obj)
        roots = ('--gc-sections', *(f'--undefined={symbol}' for symbol in keep)) if keep else ()
        subprocess.run(['ld.lld.exe' if os.name == 'nt' else 'ld.lld', '-T', sdk_dir / 'module.ld',
                        '--emit-relocs', '--no-undefined', *roots, *objects, '-o', elf], check=True)
        return from_elf(elf.read_bytes(), slave=slave)


def main(sdk_dir=ROOT / 'sdk'):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--slave', action='store_true', help='Build a Z72S module for the slave loader')
    args = parser.parse_args()
    module, report = build(args.source, slave=args.slave, sdk_dir=sdk_dir)
    with args.output.open('xb') as handle:
        handle.write(module)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
