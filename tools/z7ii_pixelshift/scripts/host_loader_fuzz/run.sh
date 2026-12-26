#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Fuzz the module loader's file checks (host/host.c) on the host with AddressSanitizer and
# UndefinedBehaviorSanitizer. usage: run.sh [ITERATIONS] [SEED] (default 200000, fixed seed).
# LIBFUZZER=1 builds a libFuzzer target instead (needs Homebrew llvm's clang) and runs it for
# FUZZ_SECONDS (default 60). Writes only to a temporary directory.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
python3 -I "$HERE/extract.py" "$ROOT/host/host.c" "$W/loader_extract.h"
FLAGS=(-O1 -g -Wall -Wextra -Werror -Wno-unused-function -I"$W" -I"$ROOT/host" -I"$ROOT/extensions/sdk/abi")
if [ "${LIBFUZZER:-0}" = 1 ]; then
    CLANG="$(brew --prefix llvm)/bin/clang"
    "$CLANG" "${FLAGS[@]}" -DLIBFUZZER -fsanitize=fuzzer,address,undefined -fuse-ld=lld "$HERE/fuzz.c" -o "$W/fuzz"
    "$W/fuzz" -max_total_time="${FUZZ_SECONDS:-60}" -max_len=8192
else
    . "$HERE/../sanitizer_cc.sh"
    SAN=(-fsanitize=address,undefined -fno-sanitize-recover=undefined)
    "$CC" "${FLAGS[@]}" "${SAN[@]}" "$HERE/fuzz.c" -o "$W/fuzz" 2>/dev/null || {
        echo "host_loader_fuzz: sanitizers unavailable, building without them" >&2
        "$CC" "${FLAGS[@]}" "$HERE/fuzz.c" -o "$W/fuzz"
    }
    "$W/fuzz" "${1:-200000}" "${2:-0x5a37324d}"
fi
