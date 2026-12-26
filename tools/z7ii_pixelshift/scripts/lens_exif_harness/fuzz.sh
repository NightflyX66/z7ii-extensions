#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Randomised structure test of plugins/lens_exif/rewrite.c on synthetic TIFF files (fuzz.py),
# with the host harness built under AddressSanitizer and UBSan. Needs no NEF and no network.
# Usage: fuzz.sh WORKDIR [CASES (500, about 1 min)] [SEED (1)]   (writes only into WORKDIR; failing inputs are kept there)
set -euo pipefail
W="$1"; CASES="${2:-500}"; SEED="${3:-1}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
E="$ROOT/extensions"
mkdir -p "$W/inc"
cp "$E/sdk/core/nef_file.c" "$W/"
cp "$E/sdk/storage/card_read.h" "$W/inc/"
python3 - "$W" <<'PY'
import sys
W=sys.argv[1]
def sub(p,a,b):
    s=open(p).read(); assert a in s,(p,a); open(p,'w').write(s.replace(a,b))
sub(W+'/inc/card_read.h','#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(W+'/nef_file.c','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
PY
. "$HERE/../sanitizer_cc.sh"
"$CC" -O1 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -fno-sanitize-recover=undefined \
   -include "$HERE/harness.h" -I"$W/inc" -I"$E/sdk/core" -I"$E/sdk/abi" -I"$E/plugins/lens_exif" \
   "$HERE/harness.c" "$W/nef_file.c" "$E/plugins/lens_exif/rewrite.c" -o "$W/harness"
ASAN_OPTIONS=detect_leaks=0 python3 -B "$HERE/fuzz.py" "$W/harness" "$W" "$CASES" "$SEED"
