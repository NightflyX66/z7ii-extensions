#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Static stack budget of the native tasks the camera module starts with z72_native_task_start
# (extensions/sdk/core/native_task.h: 8192-byte stack):
#   pixel_merge/job.c       merge_worker (merge, gallery scan), menu_watcher, merge_helper
#   lens_exif/service.c     lx_worker
# Companion tasks use their own image and budgets (mg_peer_worker 12288,
# post_helper_task 8192). Check those from the A7 build separately.
# Builds every translation unit of extensions/build_modules.py with the module flags of
# extensions/tools/module.py plus -fstack-usage, and once more as optimised LLVM IR, then
# runs stack_graph.py: worst call chain per task entry (direct calls, libcalls, tail calls,
# indirect calls resolved by the overrides below), recursion check, and the budget
#   max(module chain, module chain at a firmware call + FIRMWARE_RESERVE) <= task stack - MARGIN.
# Firmware calls (constant addresses) have unknown stack use and are charged
# FIRMWARE_RESERVE bytes each. Exits nonzero when the budget is exceeded, on recursion, on a
# dynamic stack frame, or on an indirect call that the overrides do not cover.
#
# Exit 0 = within budget, 1 = over budget or analysis error, 2 = upstream clang not found.
# Usage: scripts/check_stack.sh [WORKDIR]   (default: a mktemp dir, removed at exit)
# Env:   LLVM_BIN (upstream clang + llvm tools, as check_core.sh), MARGIN (default 1024),
#        FIRMWARE_RESERVE (default 2048), CPU (default cortex-a9), REPORT (largest frames, 10).
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../../.." && pwd)"
EXT="$REPO/extensions"

LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang" ]; then LLVM_BIN="$d"; break; fi
  done
fi
if [ -z "$LLVM_BIN" ] || [ ! -x "$LLVM_BIN/clang" ]; then
  echo "check_stack: upstream clang not found (set LLVM_BIN)" >&2
  exit 2
fi
PY="${PYTHON:-python3}"
MARGIN="${MARGIN:-1024}"
FIRMWARE_RESERVE="${FIRMWARE_RESERVE:-2048}"
CPU="${CPU:-cortex-a9}"
REPORT="${REPORT:-10}"

if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else
  W="$(mktemp -d "${TMPDIR:-/tmp}/check_stack.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi
mkdir -p "$W/gen" "$W/obj" "$W/selftest"

# 0. The analyser must still detect what it is meant to detect.
LLVM_BIN="$LLVM_BIN" "$SCRIPT_DIR/check_stack_selftest.sh" "$W/selftest" ||
  { echo "check_stack: FAILED (self-test)"; exit 1; }

# 1. Generated headers, defines and the source list, taken from build_modules.build() itself
#    (build_wireless compiles the auxiliary network image with the clang on PATH).
PATH="$LLVM_BIN:$PATH" "$PY" - "$EXT" "$W/gen" > "$W/units.txt" <<'EOF' || { echo "check_stack: generating the build list failed" >&2; exit 1; }
import shutil, sys
from pathlib import Path
ext, out = Path(sys.argv[1]), Path(sys.argv[2])
sys.path.insert(0, str(ext))
import build_modules as bm

def record(*sources, include_dirs, defines, **_):
    """Stands in for module.build(): keep the generated files, print what would be compiled."""
    gen = Path(include_dirs[-1])
    shutil.copytree(gen, out, dirs_exist_ok=True)
    for name in defines:
        print("DEFINE", name)
    for path in include_dirs[:-1]:
        print("INCLUDE", path)
    for path in map(Path, sources):
        print("SRC", out / path.name if path.parent == gen else path)

def record_peer(*sources, include_dirs, defines, **_):
    # The peer task only links the pixel_merge sources and the freestanding runtime.
    with (out.parent / "peer.txt").open("w") as dst:
        for name in defines:
            print("DEFINE", name, file=dst)
        for path in include_dirs:
            print("INCLUDE", path, file=dst)
        for path in map(Path, sources):
            if "pixel_merge" in path.parts or path == ext / "sdk/core/runtime.c":
                print("SRC", path, file=dst)

bm.module.build = record
bm.build()
bm.module.build = record_peer
bm.build_slave()
EOF

build_units() {
  local cpu="$1" list="$2" obj="$3"
  local kind value src rel stem p fail
  local pids=()
  mkdir -p "$W/$obj"
  local FLAGS=(--target=arm-none-eabi -mcpu="$cpu" -mthumb -mfloat-abi=soft -Os -fPIC -fvisibility=hidden
         -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables
         -fno-stack-protector -Wall -Wextra -Werror)
  while read -r kind value; do
    case "$kind" in
      DEFINE) FLAGS+=("-D$value") ;;
      INCLUDE) FLAGS+=("-I$value") ;;
    esac
  done < "$list"
  [ "$obj" = obj ] && FLAGS+=("-I$W/gen")
  FLAGS+=(-I "$EXT/sdk" -I "$EXT/sdk/abi")

  # 2. Objects + stack usage, and optimised IR, for every unit (stem = path below extensions/).
  stems=()
  fail=0
  pids=()
  while read -r kind src; do
    [ "$kind" = SRC ] || continue
    rel="${src#"$EXT"/}"
    [ "$rel" = "$src" ] && rel="generated/$(basename "$src")"
    stem="$W/$obj/$(printf '%s' "${rel%.c}" | tr '/' '~')"
    stems+=("$stem")
    ( "$LLVM_BIN/clang" "${FLAGS[@]}" -fstack-usage -c "$src" -o "$stem.o" &&
      "$LLVM_BIN/clang" "${FLAGS[@]}" -S -emit-llvm "$src" -o "$stem.ll" ) || { echo "FAIL compile: $rel"; exit 1; } &
    pids+=($!)
    if [ ${#pids[@]} -ge 8 ]; then
      for p in "${pids[@]}"; do wait "$p" || fail=1; done
      pids=()
    fi
  done < "$list"
  for p in ${pids[@]+"${pids[@]}"}; do wait "$p" || fail=1; done
  if [ "$fail" -ne 0 ]; then echo "check_stack: FAILED (compile)"; exit 1; fi
  echo "check_stack: ${#stems[@]} units built for $cpu"
}

build_units "$CPU" "$W/units.txt" obj

# 3. Indirect call targets. Every indirect call reachable from a task entry must be covered
#    here; a new one makes the check fail until it is reviewed and listed.
#    pixel_merge worker: the stop/progress callbacks of merge_write_image and
#    merge_gallery_scan (job.c), both assignments claimed by merge_helper, and
#    the ps_core callbacks installed by advanced.h.
MERGE_TYPES=(
  --type-override 'i32()=merge_stop_requested'
  --type-override 'void(i32)=progress@plugins~pixel_merge~job'
  --type-override 'i32(ptr)=adv_cancelled,adv_ticks_us'
  --type-override 'void(ptr)=adv_yield'
  --type-override 'void(ptr,i32)=adv_progress'
  --type-override 'void(ptr,i32,i32)=merge_cached_rows,mg_slice'
  --type-override 'i32(ptr,i32,i32,ptr)=adv_emit_rows'
  --type-override 'i32(ptr,i32,i32,i32,ptr)=adv_read_rows'
  --type-override 'i32(ptr,ptr,i32)=adv_write'
  --type-override 'i32(ptr,i32,ptr,i32)=merge_card_read_bytes'
  --type-override 'i32(i32,i32,ptr,i32)=merge_post_read_bytes'
  --type-override 'i32(ptr,i32)=merge_post_accept'
  # adv_pump_peer passes adv_write_rows, which writes directly. Using the
  # sink's adv_emit_rows here instead would imply a recursive peer pump.
  --override 'merge_stream_service=adv_write_rows,adv_peer_packed,adv_peer_bytes,adv_read_rows'
)
#    z72_photo_capture_owned (sdk/core/features.c) calls every feature's owns_photo_capture
#    hook: take the list from the sources so that a new hook is included automatically.
owners="$(grep -rhoE '\.owns_photo_capture *= *[A-Za-z_][A-Za-z0-9_]*' "$EXT/plugins" |
          sed -E 's/.*= *//' | sort -u | tr '\n' ',')"
COMMON=(--override "z72_photo_capture_owned=${owners%,}")

G=("$PY" "$SCRIPT_DIR/stack_graph.py" --objdump "$LLVM_BIN/llvm-objdump" --nm "$LLVM_BIN/llvm-nm"
   --margin "$MARGIN" --native-reserve "$FIRMWARE_RESERVE" --report "$REPORT")
rc=0
echo
echo "== pixel_merge tasks (job.c) =="
"${G[@]}" --stack 8192 --entry merge_worker --entry menu_watcher --entry merge_helper "${MERGE_TYPES[@]}" "${COMMON[@]}" \
  --trace ps_align --trace ps_merge "${stems[@]}" || rc=1
echo
echo "== lens_exif task (service.c) =="
#    lens_exif worker: the power-off/capture poll that lens_exif_rewrite calls before each write.
LX_TYPES=(--type-override 'i32()=lx_stop@plugins~lens_exif~service')
"${G[@]}" --stack 8192 --entry lx_worker "${LX_TYPES[@]}" "${COMMON[@]}" "${stems[@]}" || rc=1

echo
echo "== pixel_merge companion tasks =="
build_units cortex-a7 "$W/peer.txt" peer
# Only mg_stream_work installs a ps_hal here. Its progress callback is
# null. Refuse to ignore this signature if that assignment changes.
grep -Fq 'job.hal=(ps_hal){buffer,0,mg_stream_cancelled,0,mg_stream_yield}' \
  "$EXT/plugins/pixel_merge/core/ps_merge_stream.h" || { echo "Review companion HAL overrides"; exit 1; }
PEER_TYPES=(
  --type-override 'i32(ptr)=mg_stream_cancelled'
  --type-override 'void(ptr)=mg_stream_yield'
  --type-override 'void(ptr,i32)='
  --type-override 'i32(ptr,i32,i32,ptr)=mg_stream_write'
  --type-override 'i32(ptr,i32,i32,i32,ptr)=mg_stream_read'
  --type-override 'void(ptr,i32,i32)=mg_slice'
  --type-override 'void(i32,i32)=post_clear_row,post_quad_row,post_frame_row,post_keep_row,post_finish_row,post_jpeg_samples,post_jpeg_half,post_advanced_rows'
)
"${G[@]}" --stack 12288 --entry mg_peer_worker "${PEER_TYPES[@]}" "${stems[@]}" || rc=1
"${G[@]}" --stack 8192 --entry post_helper_task "${PEER_TYPES[@]}" "${stems[@]}" || rc=1
echo
[ "$rc" -eq 0 ] && echo "check_stack: OK" || echo "check_stack: FAILED"
exit "$rc"
