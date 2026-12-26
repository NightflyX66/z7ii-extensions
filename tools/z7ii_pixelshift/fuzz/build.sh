#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build the libFuzzer targets (host only; nothing here runs on or is loaded onto a camera).
#
#   fuzz_camera_nef  camera glue NEF reader + metadata (output.c, metadata.h, advanced.h,
#                    nefx.h, sdk/core/nef_file.c) through firmware-call stubs
#   fuzz_lens_shot   core ps_lens_shot_parse (NikonNEFInfo 0xc7d5) + OpcodeList3 checks
#   fuzz_nef_io      desktop nef_io.c reader
#   fuzz_lens_exif   plugins/lens_exif/rewrite.c on an in-memory file
#   fuzz_dng         core ps_dng.c writer with extreme parameters
#
# Camera sources are compiled unchanged except that their firmware CALL/WORD macros resolve
# through harness_call()/harness_word(), as scripts/camera_glue_harness/run.sh does.
# Needs an upstream clang with libFuzzer (Homebrew llvm on macOS; Apple clang has no
# libFuzzer runtime). Sanitizers: address + undefined (halting), set FUZZ_SANITIZE to change.
#
# usage: fuzz/build.sh OUTDIR
# env:   LLVM_BIN (default: Homebrew llvm), FUZZ_SANITIZE (default address,undefined)
set -euo pipefail
OUT="$1"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
T="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$T/../.." && pwd)"
E="$ROOT/extensions"; C="$E/plugins/pixel_merge/core"
LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang" ]; then LLVM_BIN="$d"; break; fi
  done
fi
CC="${LLVM_BIN:?set LLVM_BIN to an upstream LLVM with libFuzzer}/clang"
SAN="${FUZZ_SANITIZE:-address,undefined}"
# Apple's linker rejects objects of a newer upstream clang ("invalid r_symbolnum"): use lld.
LD=()
for l in "$LLVM_BIN/ld64.lld" /opt/homebrew/opt/lld/bin/ld64.lld /usr/local/opt/lld/bin/ld64.lld; do
  if [ -x "$l" ]; then LD=(-fuse-ld=lld "-B$(dirname "$l")"); break; fi
done
CFLAGS=(-g -O1 -std=c11 -fno-omit-frame-pointer "-fsanitize=fuzzer,$SAN" -fno-sanitize-recover=all
        -fno-sanitize=function
        -Wall -Wextra -Wno-unused-function -Wno-unused-parameter ${LD[@]+"${LD[@]}"})
mkdir -p "$OUT/prep/pm" "$OUT/prep/inc"
P="$OUT/prep"

# Camera sources with the firmware calls routed to the target's stubs.
cp "$E"/plugins/pixel_merge/*.h "$E/plugins/pixel_merge/output.c" "$P/pm/"
ln -sfn "$C" "$P/pm/core"
cp "$E"/sdk/storage/{card_read,exif_ifd}.h "$P/inc/"; cp "$E/sdk/core/nef_file.c" "$P/"
cp "$T/scripts/camera_glue_harness/harness.h" "$P/"
python3 -I - "$P" <<'PY'
import sys
P = sys.argv[1]
def sub(p, a, b):
    s = open(p).read(); assert a in s, (p, a); open(p, 'w').write(s.replace(a, b))
sub(P + '/pm/pixel_merge.h', '#define WORD(a) (*(volatile z72_u32 *)(a))', '#define WORD(a) harness_word(a)')
sub(P + '/pm/pixel_merge.h', '#define BYTE(a) (*(volatile unsigned char *)(a))', '#define BYTE(a) ((unsigned char)harness_word(a))')
sub(P + '/pm/pixel_merge.h', '#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))', '#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(P + '/inc/card_read.h', '#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))', '#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(P + '/nef_file.c', '#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))', '#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
PY
CORE=("$C/ps_common.c" "$C/ps_align.c" "$C/ps_merge.c" "$C/ps_dng.c" "$C/ps_lens.c")
INC=(-I"$HERE" -I"$C" -I"$T/src")
NEFIO=(-include "$HERE/fz_fopen.h" "$T/src/nef_io.c" "$T/src/safe_out.c" "$HERE/fz_fopen.c")
CAM_INC=(-include "$P/harness.h" -I"$P" -I"$P/inc" -I"$E/sdk/core" -I"$E/sdk/abi" -I"$E/sdk")

"$CC" "${CFLAGS[@]}" "${INC[@]}" "$HERE/fuzz_lens_shot.c" "${CORE[@]}" -lm -o "$OUT/fuzz_lens_shot"
"$CC" "${CFLAGS[@]}" "${INC[@]}" "$HERE/fuzz_dng.c" "${CORE[@]}" -lm -o "$OUT/fuzz_dng"
"$CC" "${CFLAGS[@]}" "${INC[@]}" "$HERE/fuzz_nef_io.c" "${NEFIO[@]}" "${CORE[@]}" -lm -o "$OUT/fuzz_nef_io"
# The camera glue is built like the harness (its own warnings are those of the camera build).
"$CC" "${CFLAGS[@]}" -w "${CAM_INC[@]}" "${INC[@]}" "$HERE/fuzz_camera_nef.c" "$P/nef_file.c" \
  "${NEFIO[@]}" "${CORE[@]}" -lm -o "$OUT/fuzz_camera_nef"
"$CC" "${CFLAGS[@]}" -include "$P/harness.h" -I"$P/inc" -I"$E/sdk/core" -I"$E/sdk/abi" \
  -I"$E/plugins/lens_exif" "$HERE/fuzz_lens_exif.c" "$P/nef_file.c" "$E/plugins/lens_exif/rewrite.c" \
  -o "$OUT/fuzz_lens_exif"
echo "fuzz targets built in $OUT"
