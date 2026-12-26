#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build Z72APP.BIN as extensions/build_modules.py does and check it against the host loader.

Checks, without any camera or firmware:
  - the header, size limits, CRC and relocation rules of host/host.c (valid_header and
    read_module), replicated here; the same validator must reject a set of corrupted
    copies (self-test), so a lax validator cannot pass silently;
  - after relocation at a test base, every word of every z72_feature in the registry is
    zero or a relocated pointer into the module (no stray absolute values);
  - the layout is compared, structure only, with releases/latest/Z72MAIN.BIN.

Usage: check_image.py [--image FILE] [--workdir DIR] [--reference FILE]
  Without --image the module is built from the working tree with the upstream LLVM
  toolchain (LLVM_BIN, default Homebrew llvm; ld.lld from LLD or Homebrew lld). Apple
  clang is refused: it cannot build the upstream module (see README "Module image check").
Exit status: 0 ok, 1 a check failed, 2 tools missing.
"""
import argparse
import binascii
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[4]
HEADER = 64
MAX_FILE = 4 << 20          # host/dual_host.h Z72_HOST_MAX_FILE
MAX_MEMORY = 12 << 20       # host/dual_host.h Z72_HOST_MAX_MEMORY
MAGIC_MASTER = 0x4d32375a   # "Z72M"
ABI = 1                     # extensions/sdk/abi/z72.h Z72_ABI
TARGET = 0x01700072         # extensions/sdk/abi/z72.h Z72_TARGET
TEST_BASE = 0x40100000      # any 64-byte aligned base; the loader uses its allocation


def find_toolchain():
    llvm = os.environ.get("LLVM_BIN")
    if not llvm:
        for d in ("/opt/homebrew/opt/llvm/bin", "/usr/local/opt/llvm/bin", "/usr/lib/llvm/bin"):
            if Path(d, "clang").exists():
                llvm = d
                break
    lld = os.environ.get("LLD")
    if not lld:
        for c in ("/opt/homebrew/opt/lld/bin/ld.lld", f"{llvm}/ld.lld" if llvm else ""):
            if c and Path(c).exists():
                lld = c
                break
    lld = lld or shutil.which("ld.lld")
    if not llvm or not Path(llvm, "clang").exists() or not lld:
        return None, None, "upstream clang or ld.lld not found (set LLVM_BIN / LLD)"
    version = subprocess.run([f"{llvm}/clang", "--version"], capture_output=True, text=True).stdout
    if "Apple" in version:
        return None, None, f"{llvm}/clang is Apple clang; the module needs upstream LLVM clang"
    return llvm, lld, version.splitlines()[0]


def build_image(llvm, lld):
    """extensions/build_modules.build() with clang and ld.lld taken from the given paths."""
    env_path = os.environ.get("PATH", "")
    shim = Path(os.environ.get("TMPDIR", "/tmp"), f"z7ps-module-tools-{os.getpid()}")
    shim.mkdir(parents=True, exist_ok=True)
    try:
        for name, target in (("clang", f"{llvm}/clang"), ("ld.lld", lld)):
            link = shim / name
            if link.exists() or link.is_symlink():
                link.unlink()
            link.symlink_to(target)
        os.environ["PATH"] = f"{shim}{os.pathsep}{env_path}"
        sys.path.insert(0, str(ROOT / "extensions"))
        import build_modules  # noqa: E402  (upstream build manifest, unchanged)
        image, report = build_modules.build()
        return image, report, list(build_modules.FEATURES)
    finally:
        os.environ["PATH"] = env_path
        shutil.rmtree(shim, ignore_errors=True)


def feature_words(llvm):
    """sizeof(struct z72_feature) / 4, from the SDK header compiled with the module target."""
    sdk = ROOT / "extensions/sdk"
    tmp = Path(os.environ.get("TMPDIR", "/tmp"), f"z7ps-feature-size-{os.getpid()}")
    tmp.mkdir(parents=True, exist_ok=True)
    try:
        (tmp / "feature_registry.h").write_text("#define Z72_FEATURE_COUNT 1u\n")
        (tmp / "probe.c").write_text('#include "features.h"\n'
                                     "char z7ps_probe[sizeof(struct z72_feature)];\n")
        inc = [f"-I{d}" for d in sorted(p for p in sdk.iterdir() if p.is_dir())] + [f"-I{tmp}", f"-I{sdk}"]
        subprocess.run([f"{llvm}/clang", "--target=arm-none-eabi", "-mcpu=cortex-a9", "-mthumb",
                        "-ffreestanding", "-fno-common", *inc, "-c", str(tmp / "probe.c"),
                        "-o", str(tmp / "probe.o")], check=True)
        out = subprocess.run([f"{llvm}/llvm-nm", "-S", str(tmp / "probe.o")], capture_output=True,
                             text=True, check=True).stdout
        size = next(int(l.split()[1], 16) for l in out.splitlines() if l.endswith(" z7ps_probe"))
        return size // 4
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def validate(data):
    """host/host.c load() + valid_header() + read_module(). Returns (error, header, image)."""
    size = len(data)
    if not (HEADER + 2 <= size <= MAX_FILE):
        return "BAD_SIZE", None, None
    h = struct.unpack_from("<16I", data, 0)
    image, bss, entry, relocs = h[4], h[5], h[6], h[7]
    if (h[0] != MAGIC_MASTER or h[1] != ABI or h[2] != TARGET or h[3] != size or not image or
            image % 64 or image > size - HEADER or bss > MAX_MEMORY - image or entry % 2 or
            entry >= image or relocs > (size - HEADER - image) // 4 or
            size != HEADER + image + 4 * relocs or any(h[9:16])):
        return "BAD_HEADER", h, None
    header = bytearray(data[:HEADER])
    struct.pack_into("<I", header, 32, 0)
    crc = binascii.crc32(bytes(header) + data[HEADER:])
    memory = image + bss
    out = bytearray(data[HEADER:HEADER + image]) + bytearray(bss)
    previous = None
    for i in range(relocs):
        off, = struct.unpack_from("<I", data, HEADER + image + 4 * i)
        if off % 4 or off > image - 4 or (previous is not None and off <= previous):
            return "BAD_RELOC", h, None
        word, = struct.unpack_from("<I", out, off)
        if word >= memory:
            return "BAD_RELOC", h, None
        struct.pack_into("<I", out, off, (word + TEST_BASE) & 0xffffffff)
        previous = off
    if crc != h[8]:
        return "BAD_CRC", h, None
    return None, h, out


def corrupted(data):
    """Copies the loader must refuse, with the reason it must give."""
    def patch(word_index, value, reseal=True):
        b = bytearray(data)
        struct.pack_into("<I", b, 4 * word_index, value)
        if reseal:
            b[32:36] = bytes(4)
            struct.pack_into("<I", b, 32, binascii.crc32(bytes(b)))
        return bytes(b)
    h = struct.unpack_from("<16I", data, 0)
    image = h[4]
    out = [
        ("bad magic", patch(0, 0x5332375a), "BAD_HEADER"),
        ("wrong ABI", patch(1, 2), "BAD_HEADER"),
        ("wrong target", patch(2, 0x01600072), "BAD_HEADER"),
        ("unaligned image size", patch(4, image - 4), "BAD_HEADER"),
        ("odd entry", patch(6, h[6] | 1), "BAD_HEADER"),
        ("BSS above 12 MiB", patch(5, MAX_MEMORY - image + 4), "BAD_HEADER"),
        ("reserved word set", patch(12, 1), "BAD_HEADER"),
        ("bit flip in code", bytes(data[:HEADER + 100]) + bytes([data[HEADER + 100] ^ 1]) +
         bytes(data[HEADER + 101:]), "BAD_CRC"),
        ("truncated", data[:-4], "BAD_HEADER"),
        ("over 4 MiB", data + bytes(MAX_FILE), "BAD_SIZE"),
    ]
    if h[7] >= 2:
        b = bytearray(data)
        first = HEADER + image
        a, c = struct.unpack_from("<II", b, first)
        struct.pack_into("<II", b, first, c, a)
        b[32:36] = bytes(4)
        struct.pack_into("<I", b, 32, binascii.crc32(bytes(b)))
        out.append(("relocations out of order", bytes(b), "BAD_RELOC"))
    return out


def registry_check(header, relocated, symbols, report_relocs, feature_count, words):
    """Every word of every registered z72_feature: zero or a relocated in-module pointer."""
    problems = []
    image, memory = header[4], header[4] + header[5]
    reloc_set = set(report_relocs)
    registry = symbols.get("z72_feature_registry")
    if registry is None:
        return ["z72_feature_registry symbol missing"]
    sizes = []
    for i in range(feature_count):
        at = registry + 4 * i
        if at not in reloc_set:
            problems.append(f"registry[{i}] is not a relocated pointer")
            continue
        sizes.append(struct.unpack_from("<I", relocated, at)[0] - TEST_BASE)
    # struct z72_feature (sdk/core/features.h) holds only pointers.
    for i, start in enumerate(sizes):
        if not 0 <= start < image or start % 4:
            problems.append(f"feature {i} at {start:#x} outside the image")
            continue
        for w in range(words):
            at = start + 4 * w
            value, = struct.unpack_from("<I", relocated, at)
            if value == 0:
                continue
            if at not in reloc_set:
                problems.append(f"feature {i} word {w} = {value:#x} is not a module pointer")
            elif not TEST_BASE <= value < TEST_BASE + memory:
                problems.append(f"feature {i} word {w} points outside the module")
    return problems


def describe(label, data):
    h = struct.unpack_from("<16I", data, 0)
    return (f"{label:<26} magic {data[:4].decode('ascii', 'replace')} abi {h[1]} target {h[2]:#010x} "
            f"file {h[3]:>8} image {h[4]:>8} bss {h[5]:>8} image+bss {h[4] + h[5]:>8} "
            f"entry {h[6]:#08x} relocs {h[7]:>6} crc {h[8]:#010x}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--image", type=Path, help="check this file instead of building")
    ap.add_argument("--workdir", type=Path, help="write the built Z72APP.BIN here")
    ap.add_argument("--reference", type=Path, default=ROOT / "releases/latest/Z72MAIN.BIN")
    args = ap.parse_args()

    failures = 0
    symbols, relocs, features = {}, [], []
    if args.image:
        data = args.image.read_bytes()
    else:
        llvm, lld, info = find_toolchain()
        if not llvm:
            print(f"check_image: {info}", file=sys.stderr)
            return 2
        print(f"toolchain: {info}; ld.lld {lld}")
        data, report, features = build_image(llvm, lld)
        symbols, relocs = report["symbols"], report["relocations"]
        if args.workdir:
            args.workdir.mkdir(parents=True, exist_ok=True)
            (args.workdir / "Z72APP.BIN").write_bytes(data)
            (args.workdir / "symbols.txt").write_text(
                "".join(f"{v:#010x} {k}\n" for k, v in sorted(symbols.items(), key=lambda x: x[1])))
        print(f"features: {len(features)} ({', '.join(features[-3:])} last)")

    error, header, relocated = validate(data)
    print(describe("built" if not args.image else str(args.image.name), data))
    if error:
        print(f"FAIL loader rules: {error}")
        return 1
    print(f"ok   loader rules (header, CRC, {header[7]} relocations), file {len(data)} <= {MAX_FILE}, "
          f"image+BSS {header[4] + header[5]} <= {MAX_MEMORY}")
    print(f"     margins: file {MAX_FILE - len(data)} bytes, memory {MAX_MEMORY - header[4] - header[5]} bytes")

    for name, bad, want in corrupted(data):
        got = validate(bad)[0]
        if got != want:
            print(f"FAIL validator self-test '{name}': got {got}, want {want}")
            failures += 1
    if not failures:
        print(f"ok   validator self-test ({len(corrupted(data))} corrupted copies refused)")

    if symbols:
        entry = symbols.get("z72_main")
        if entry is None or entry & ~1 != header[6]:
            print(f"FAIL entry {header[6]:#x} is not z72_main")
            failures += 1
        else:
            print(f"ok   entry is z72_main (Thumb, {header[6]:#x})")
        words = feature_words(llvm)
        problems = registry_check(header, relocated, symbols, relocs, len(features), words)
        for p in problems[:20]:
            print(f"FAIL registry: {p}")
        failures += len(problems)
        # Self-test: an absolute (firmware-style) value in a feature word must be reported.
        first = struct.unpack_from("<I", relocated, symbols["z72_feature_registry"])[0] - TEST_BASE
        free = next((first + 4 * w for w in range(words)
                     if not struct.unpack_from("<I", relocated, first + 4 * w)[0]), None)
        if free is not None:
            planted = bytearray(relocated)
            struct.pack_into("<I", planted, free, 0x10360fac)
            if not registry_check(header, planted, symbols, relocs, len(features), words):
                print("FAIL registry self-test: a planted absolute pointer was not reported")
                failures += 1
        if not problems:
            print(f"ok   feature registry: {len(features)} features, {words} words each, every non-zero word is a module pointer")

    if args.reference.exists():
        ref = args.reference.read_bytes()
        rerr, rh, _ = validate(ref)
        print(describe("releases/latest", ref))
        if rerr:
            print(f"FAIL reference image does not pass the loader rules: {rerr}")
            failures += 1
        else:
            same = [n for n, i in (("magic", 0), ("abi", 1), ("target", 2)) if rh[i] == header[i]]
            print(f"ok   reference passes the same rules; identical fields: {', '.join(same)}; "
                  f"reserved words zero in both; image {header[4] - rh[4]:+} bytes, "
                  f"BSS {header[5] - rh[5]:+}, relocations {header[7] - rh[7]:+}")
            if len(same) != 3:
                failures += 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
