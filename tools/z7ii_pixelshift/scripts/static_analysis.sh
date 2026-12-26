#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Opt-in static analysis of the advanced pixel shift sources (docs/advanced-pixel-shift/
# STATIC_ANALYSIS.md): clang-tidy (clang-analyzer-*, bugprone-*, cert-*) and cppcheck
# (--enable=all) over
#   - the camera units, with the module flags of extensions/tools/module.py and the include
#     paths of extensions/build_modules.py (arm-none-eabi, cortex-a9, freestanding):
#     pixel_merge/{job,gallery,menu,output}.c, pixel_merge/core/*.c, lens_exif/*.c and
#     sdk/core/nef_file.c;
#   - the desktop tool (src/*.c) through the CMake compile database.
# Every finding of the high-signal classes (clang-analyzer core/security/unix/optin.core
# except the insecure-API advice, cppcheck error and warning) must be listed in
# scripts/static_analysis_baseline.txt, one "file:check" per line, with the triage reason
# in STATIC_ANALYSIS.md. Style classes are counted, not gated.
# Usage: scripts/static_analysis.sh [WORKDIR]   (default: a mktemp dir, removed at exit)
# Env:   LLVM_BIN (clang-tidy), CPPCHECK (default: cppcheck in PATH).
# Exit:  0 = only baseline findings, 1 = new finding or an analysis that did not run,
#        77 = a tool is missing.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
T="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$T/../.." && pwd)"
E="$ROOT/extensions"

LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang-tidy" ]; then LLVM_BIN="$d"; break; fi
  done
fi
TIDY="${LLVM_BIN:+$LLVM_BIN/}clang-tidy"
CPPCHECK="${CPPCHECK:-cppcheck}"
command -v "$TIDY" >/dev/null || { echo "static_analysis: clang-tidy not found (set LLVM_BIN)" >&2; exit 77; }
command -v "$CPPCHECK" >/dev/null || { echo "static_analysis: cppcheck not found" >&2; exit 77; }

if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else
  W="$(mktemp -d "${TMPDIR:-/tmp}/z7ps-sa.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi
mkdir -p "$W/camera" "$W/desktop"

# 1. Camera compile database (generated headers as extensions/build_modules.py writes them).
printf '#define Z72_FEATURE_COUNT 40u\n' > "$W/camera/feature_registry.h"
: > "$W/camera/wireless_offsets.h"
python3 -I - "$E" "$W/camera" <<'PY'
import json, sys
E, G = sys.argv[1], sys.argv[2]
sdk = E + "/sdk"
inc = [sdk + "/" + d for d in "abi core menu movie settings playback display network storage".split()] + [G, sdk]
flags = ["clang", "--target=arm-none-eabi", "-mcpu=cortex-a9", "-mthumb", "-mfloat-abi=soft", "-Os", "-fPIC",
         "-ffreestanding", "-fno-builtin", "-std=c11", "-Wall", "-Wextra", "-DZ72_MENU_EXTRA_ROWS=40"]
flags += ["-I" + i for i in inc]
units = ["plugins/pixel_merge/" + u for u in ("job.c", "gallery.c", "menu.c", "output.c")]
units += ["plugins/pixel_merge/core/" + u for u in ("ps_common.c", "ps_align.c", "ps_merge.c", "ps_dng.c", "ps_lens.c")]
units += ["plugins/lens_exif/" + u for u in ("rewrite.c", "service.c", "menu.c")]
units += ["sdk/core/nef_file.c"]
db = [{"directory": G, "file": E + "/" + u, "arguments": flags + ["-c", E + "/" + u]} for u in units]
json.dump(db, open(G + "/compile_commands.json", "w"), indent=1)
PY

# 2. Desktop compile database.
cmake -S "$T" -B "$W/desktop/build" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$W/desktop/build" --target lens_fixture >/dev/null 2>&1 || true

failed=0
CHECKS='-*,clang-analyzer-*,bugprone-*,cert-*,-bugprone-easily-swappable-parameters,-cert-err33-c,-bugprone-reserved-identifier,-cert-dcl37-c,-cert-dcl51-cpp'
tidy() {  # db out files...
  local db="$1" out="$2"; shift 2
  : > "$out"
  for f in "$@"; do
    "$TIDY" -p "$db" --checks="$CHECKS" --quiet "$f" >> "$out" 2> "$W/tidy.err" ||
      { echo "static_analysis: clang-tidy failed on $f" >&2; cat "$W/tidy.err" >&2; failed=1; }
  done
  # a unit that does not compile is not analysed
  if grep -E '^[^ ].*: (fatal )?error: ' "$out" >&2; then failed=1; fi
}
cam_files=$(python3 -I -c "import json,sys;print('\n'.join(d['file'] for d in json.load(open(sys.argv[1]))))" \
            "$W/camera/compile_commands.json")
# shellcheck disable=SC2086
tidy "$W/camera" "$W/tidy_camera.txt" $cam_files
tidy "$W/desktop/build" "$W/tidy_desktop.txt" "$T"/src/*.c

"$CPPCHECK" --project="$W/camera/compile_commands.json" --enable=all --inconclusive --check-level=exhaustive \
  --suppress=missingIncludeSystem --suppress=unusedFunction -j4 \
  --template='{file}:{line}:{severity}:{id}:{message}' 2> "$W/cpp_camera.txt" >/dev/null ||
  { echo "static_analysis: cppcheck failed on the camera units" >&2; failed=1; }
"$CPPCHECK" --project="$W/desktop/build/compile_commands.json" --enable=all --inconclusive \
  --suppress=missingIncludeSystem --suppress=unusedFunction -j4 --file-filter="$T/src/*" \
  --template='{file}:{line}:{severity}:{id}:{message}' 2> "$W/cpp_desktop.txt" >/dev/null ||
  { echo "static_analysis: cppcheck failed on the desktop tool" >&2; failed=1; }

[ $failed = 0 ] || { echo "static_analysis: incomplete, no verdict" >&2; exit 1; }

# 3. Gate: high-signal findings as "repo-relative-file:check".
python3 -I - "$ROOT" "$HERE/static_analysis_baseline.txt" "$W" <<'PY'
import os, re, sys, collections
root, baseline, W = sys.argv[1], sys.argv[2], sys.argv[3]
allowed = set()
for line in open(baseline):
    line = line.split("#", 1)[0].strip()
    if line: allowed.add(line)
def rel(p):
    p = os.path.realpath(p)
    r = os.path.realpath(root)
    return os.path.relpath(p, r) if p.startswith(r) else p
found, style = collections.Counter(), collections.Counter()
for name in ("tidy_camera.txt", "tidy_desktop.txt"):
    for m in re.finditer(r"^(/[^:\n]+):(\d+):\d+: warning: .*\[([^\]]+)\]$", open(os.path.join(W, name)).read(), re.M):
        f, check = rel(m.group(1)), m.group(3).split(",")[0]
        gated = check.startswith(("clang-analyzer-core", "clang-analyzer-security", "clang-analyzer-unix",
                                  "clang-analyzer-optin.core", "clang-analyzer-optin.taint"))
        gated = gated and "DeprecatedOrUnsafeBufferHandling" not in check
        (found if gated else style)[f + ":" + check] += 1
for name in ("cpp_camera.txt", "cpp_desktop.txt"):
    for line in open(os.path.join(W, name)):
        parts = line.split(":", 4)
        if len(parts) < 5: continue
        f, sev, ident = rel(parts[0]), parts[2], parts[3]
        (found if sev in ("error", "warning") else style)[f + ":cppcheck-" + ident] += 1
new = sorted(k for k in found if k not in allowed)
print("high-signal findings (file:check count):")
for k in sorted(found): print("  %s %d%s" % (k, found[k], "" if k in allowed else "   NEW"))
print("style findings: %d in %d file:check pairs (not gated)" % (sum(style.values()), len(style)))
gone = sorted(allowed - set(found))
if gone: print("baseline entries no longer reported (can be removed):", *gone, sep="\n  ")
sys.exit(1 if new else 0)
PY
