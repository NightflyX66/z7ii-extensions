#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build the card fault harnesses into WORKDIR (host only, nothing is sent to a camera):
#   WORKDIR/card_sim       pixel_merge output.c + advanced.h with the card model of card_sim.c
#   WORKDIR/lens_exif_sim  lens_exif rewrite.c on an in-memory card (lens_exif_sim.c)
# The camera sources are compiled unchanged; only their CALL macros are redirected to the
# host stubs, as in camera_glue_harness/run.sh.
# Usage: build.sh WORKDIR
set -eu
W="$1"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
E="$ROOT/extensions"
mkdir -p "$W/pm" "$W/inc"
cp "$E"/plugins/pixel_merge/*.h "$E"/plugins/pixel_merge/output.c "$W/pm/"
ln -sfn "$E/plugins/pixel_merge/core" "$W/pm/core"
cp "$E"/sdk/storage/{card_read,exif_ifd}.h "$W/inc/"
cp "$E/sdk/core/nef_file.c" "$W/"
cp "$ROOT/tools/z7ii_pixelshift/scripts/camera_glue_harness/harness.h" "$W/"
python3 - "$W" <<'PY'
import sys
W=sys.argv[1]
def sub(p,a,b):
    s=open(p).read(); assert a in s, (p,a); open(p,'w').write(s.replace(a,b))
sub(W+'/pm/pixel_merge.h','#define WORD(a) (*(volatile z72_u32 *)(a))','#define WORD(a) harness_word(a)')
sub(W+'/pm/pixel_merge.h','#define BYTE(a) (*(volatile unsigned char *)(a))','#define BYTE(a) ((unsigned char)harness_word(a))')
sub(W+'/pm/pixel_merge.h','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(W+'/inc/card_read.h','#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(W+'/nef_file.c','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
PY
C="$E/plugins/pixel_merge/core"
cp "$HERE/card_sim.c" "$W/"
${HARNESS_CC:-cc} ${HARNESS_CFLAGS:--O2} -pthread -w -include "$W/harness.h" -I"$W" -I"$W/inc" -I"$E/sdk/core" -I"$E/sdk/abi" -I"$E/sdk" -I"$C" \
   "$W/card_sim.c" "$W/nef_file.c" "$C/ps_common.c" "$C/ps_align.c" "$C/ps_merge.c" "$C/ps_dng.c" \
   "$C/ps_lens.c" -o "$W/card_sim"
if [ "${HARNESS_DUAL:-0}" = 1 ]; then
    bash "$HERE/dual/build.sh" "$W" "$E"
fi
if [ "${HARNESS_CARD_ONLY:-0}" = 1 ]; then exit 0; fi
. "$HERE/../sanitizer_cc.sh"
"$CC" -O1 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -fno-sanitize-recover=all \
   -include "$W/harness.h" -I"$W" -I"$W/inc" -I"$E/sdk/core" -I"$E/sdk/abi" -I"$E/plugins/lens_exif" \
   "$HERE/lens_exif_sim.c" "$W/nef_file.c" "$E/plugins/lens_exif/rewrite.c" -o "$W/lens_exif_sim"
