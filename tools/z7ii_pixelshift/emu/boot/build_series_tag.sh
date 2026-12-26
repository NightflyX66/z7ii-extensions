#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build series_tag (host) from the SDK reader with its firmware calls routed to host stubs.
# usage: build_series_tag.sh OUTDIR
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
OUT="$1"; mkdir -p "$OUT"
sed 's/#define CALL(a,r,...) ((r (\*)(__VA_ARGS__))(a))/#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))/' \
    "$ROOT/extensions/sdk/core/nef_file.c" > "$OUT/nef_file_host.c"
grep -q harness_call "$OUT/nef_file_host.c"
printf 'void *harness_call(unsigned long address);\n' > "$OUT/host_call.h"
${CC:-cc} -O1 -Wall -Wextra -Werror -include "$OUT/host_call.h" -I"$ROOT/extensions/sdk/core" -I"$ROOT/extensions/sdk/abi" \
    -I"$ROOT/extensions/plugins/pixel_shift" -o "$OUT/series_tag" "$HERE/series_tag.c" "$OUT/nef_file_host.c"
