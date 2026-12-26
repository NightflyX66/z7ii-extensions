#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Pixel shift series check: compiles extensions/plugins/pixel_shift/capture.c for the host with
# the firmware calls and registers redirected to harness.c, and runs whole series against a
# simulated sensor, shutter and live view (lost positions, refused commands, failed releases,
# cancellation, power off, on-screen messages). No firmware, no camera.
#
# Usage: scripts/series_harness/run.sh [WORKDIR]   (default: mktemp dir, removed at exit)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
E="${SERIES_EXTENSIONS:-$(cd "$HERE/../../../../extensions" && pwd)}"
if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else W="$(mktemp -d "${TMPDIR:-/tmp}/z7series.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi
mkdir -p "$W/ps" "$W/inc"
cp "$E"/plugins/pixel_shift/*.[ch] "$W/ps/"
cp "$E/sdk/core/photo_capture_state.h" "$E/sdk/display/display_state.h" "$W/inc/"
python3 - "$W" <<'PY'
import re, sys
W = sys.argv[1]
def sub(path, *pairs):
    s = open(path).read()
    for a, b in pairs:
        assert a in s, (path, a)
        s = s.replace(a, b)
    open(path, 'w').write(s)
CALL = '((r (*)(__VA_ARGS__))(a))'
sub(W + '/ps/pixel_shift.h',
    ('#define PIXEL_CALL(a,r,...) ' + CALL, '#define PIXEL_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))'),
    ('#define PIXEL_WORD(a) (*(volatile z72_u32 *)(a))', '#define PIXEL_WORD(a) (*(volatile z72_u32 *)harness_memory(a))'),
    ('#define PIXEL_BYTE(a) (*(volatile unsigned char *)(a))', '#define PIXEL_BYTE(a) (*(volatile unsigned char *)harness_memory(a))'),
    ('#define PIXEL_HALF(a) (*(volatile unsigned short *)(a))', '#define PIXEL_HALF(a) (*(volatile unsigned short *)harness_memory(a))'))
# The request structure holds host pointers here; the native queue is harness.c pixel_vr_submit.
sub(W + '/ps/pixel_shift_vr.h',
    ('_Static_assert(sizeof(struct vr_request)==0x28, "BodyVr request size");', ''),
    ('_Static_assert(__builtin_offsetof(struct vr_request,output)==0x24, "BodyVr read destination");', ''),
    ('#include "ibis_grid_vr_queue.h"', 'static int pixel_vr_submit(const struct vr_request *message);\nstatic int pixel_vr_queue_ready(void) { return 1; }'))
for name in ('photo_capture_state.h', 'display_state.h'):
    s = open(f'{W}/inc/{name}').read()
    s = re.sub(r'\*\(const volatile (unsigned char|z72_u32) \*\)(0x[0-9a-f]+)u', r'*(const volatile \1 *)harness_memory(\2u)', s)
    s = re.sub(r'\(\*\(volatile (z72_u32|unsigned char) \*\)\(a\)\)', r'(*(volatile \1 *)harness_memory(a))', s)
    s = re.sub(r'(\(\(z72_u32 \(\*\)\([^)]*\)\))(0x[0-9a-f]+u)\)', r'\1harness_call(\2))', s)
    open(f'{W}/inc/{name}', 'w').write(s)
# The label table of menu.c, without the menu pages around it.
s = open(W + '/ps/menu.c').read()
start, end = s.index('#define STEP_LABELS'), s.index('static const unsigned short font_labels[]')
open(W + '/labels.h', 'w').write('typedef z72_u32 u32;\nstatic const unsigned short *const help_text[3][1];\n' + s[start:end])
PY
echo '#define Z72_FEATURE_COUNT 1u' > "$W/inc/feature_registry.h"
cp "$HERE/harness.c" "$W/"
INC=(-I"$E/sdk"); for d in "$E"/sdk/*/; do INC+=(-I"$d"); done
${HARNESS_CC:-cc} -std=gnu11 -O1 -g -w ${HARNESS_CFLAGS:--fsanitize=undefined,address -fno-sanitize=alignment,shift -fno-sanitize-recover=all} \
  -DZ72_MENU_EXTRA_ROWS=1 -I"$W/inc" -I"$W/ps" "${INC[@]}" \
  "$W/harness.c" -o "$W/series_harness"
"$W/series_harness"
