#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Stack high-water mark of ps_core on an emulated Cortex-A9 (qemu-system-arm -M vexpress-a9,
# bare metal), compared with the static bound of scripts/stack_graph.py for the same objects.
# Builds core/*.c, burst_job.c and target.c with the module flags (as emu/run.sh) plus
# -fstack-usage and optimised IR, runs fast and adaptive at scale 1 and 2 with 4, 8, 16 and
# 32 frames on the small burst of emu/run.sh, and prints, per case and core entry
# (ps_job_prepare, ps_align, ps_merge), the bytes written below the caller's stack pointer
# (painted stack, emu/start.S). Fails if a case does not return PS_OK, if a measured value is
# above the static bound (the static analysis would then be unsound), or if a measured value
# plus the static camera-glue frames above the core (GLUE: merge_worker + merge_write_image +
# merge_write_advanced, the "deepest chain to ps_align" of scripts/check_stack.sh minus the
# ps_align frame) exceeds 8192 - MARGIN - FIRMWARE_RESERVE. The camera's own callbacks (card
# reads, DNG writes) are deeper than this harness's: scripts/check_stack.sh bounds them.
#
# Usage: emu/stack_hwm.sh [WORKDIR]   (WORKDIR default: a mktemp dir, removed at exit)
# Env:   LLVM_BIN, LLD, QEMU (as emu/run.sh), CASES (EMU_CASES initialiser), A7=1 to also
#        run the cortex-a7 image on -M virt -cpu cortex-a7, GLUE (bytes, default 504),
#        MARGIN (1024), FIRMWARE_RESERVE (2048).
set -eu
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
T="$(cd "$HERE/.." && pwd)"
CORE="$(cd "$T/../../extensions/plugins/pixel_merge/core" && pwd)"
LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang" ]; then LLVM_BIN="$d"; break; fi
  done
fi
CC="$LLVM_BIN/clang"
LLD="${LLD:-}"
if [ -z "$LLD" ]; then
  for c in /opt/homebrew/opt/lld/bin/ld.lld "$LLVM_BIN/ld.lld"; do
    if [ -x "$c" ]; then LLD="$c"; break; fi
  done
fi
QEMU="${QEMU:-qemu-system-arm}"
[ -x "$CC" ] || { echo "stack_hwm.sh: upstream clang not found (set LLVM_BIN)" >&2; exit 2; }
[ -n "$LLD" ] || { echo "stack_hwm.sh: ld.lld not found (set LLD)" >&2; exit 2; }
command -v "$QEMU" >/dev/null || { echo "stack_hwm.sh: $QEMU not found" >&2; exit 2; }
if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else W="$(mktemp -d "${TMPDIR:-/tmp}/z7stack.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi

GLUE="${GLUE:-504}"; MARGIN="${MARGIN:-1024}"; FIRMWARE_RESERVE="${FIRMWARE_RESERVE:-2048}"
ALL=''
for alg in fast adaptive; do
  A=$([ "$alg" = fast ] && echo PS_ALG_FAST || echo PS_ALG_ADAPTIVE)
  for s in 1 2; do for f in 4 8 16 32; do ALL="$ALL{\"${alg}_f${f}_s${s}\",$A,$f,$s},"; done; done
done
CASES="${CASES:-$ALL}"
MODFLAGS=(--target=arm-none-eabi -mthumb -mfloat-abi=soft -Os -fPIC -fvisibility=hidden
          -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables
          -fno-stack-protector -std=c11 -Wall -Wextra -Werror)

build_image() {  # cpu ram_base ram_end out
  local cpu="$1" base="$2" end="$3" out="$4" o="$W/obj-$1"
  mkdir -p "$o"
  local objs=() stems=()
  for src in "$CORE"/*.c; do
    local st="$o/$(basename "$src" .c)"
    "$CC" "${MODFLAGS[@]}" -mcpu="$cpu" -I"$CORE" -fstack-usage -c "$src" -o "$st.o"
    "$CC" "${MODFLAGS[@]}" -mcpu="$cpu" -I"$CORE" -S -emit-llvm "$src" -o "$st.ll"
    objs+=("$st.o"); stems+=("$st")
  done
  local hflags=()
  for f in "${MODFLAGS[@]}"; do [ "$f" = -fPIC ] || hflags+=("$f"); done
  for src in "$HERE/burst_job.c" "$HERE/target.c"; do
    local st="$o/$(basename "$src" .c)"
    "$CC" "${hflags[@]}" -mcpu="$cpu" "-DEMU_CASES=$CASES" -I"$CORE" -I"$HERE" -fstack-usage -c "$src" -o "$st.o"
    "$CC" "${hflags[@]}" -mcpu="$cpu" "-DEMU_CASES=$CASES" -I"$CORE" -I"$HERE" -S -emit-llvm "$src" -o "$st.ll"
    objs+=("$st.o"); stems+=("$st")
  done
  "$CC" --target=arm-none-eabi -mcpu="$cpu" -c "$HERE/start.S" -o "$o/start.o"
  "$LLD" -T "$HERE/emu.ld" --defsym=RAM_BASE="$base" --defsym=RAM_END="$end" --no-undefined \
         -o "$out" "$o/start.o" "${objs[@]}"
  printf '%s\n' "${stems[@]}" > "$o/stems.txt"
}

static_bounds() {  # cpu -> "prepare align merge" static worst bytes (harness callbacks)
  local o="$W/obj-$1" stems=()
  while IFS= read -r l; do stems+=("$l"); done < "$o/stems.txt"
  python3 "$T/scripts/stack_graph.py" --objdump "$LLVM_BIN/llvm-objdump" --nm "$LLVM_BIN/llvm-nm" \
      --native-reserve 0 --margin 0 --stack 65536 \
      --entry ps_job_prepare --entry ps_align --entry ps_merge \
      --type-override 'i32(ptr)=no_cancel,ticks_us' --type-override 'void(ptr)=note_yield' \
      --type-override 'void(ptr,i32)=no_progress' --type-override 'i32(ptr,i32,i32,ptr)=emit_rows,emit_mask' \
      --type-override 'i32(ptr,i32,i32,i32,ptr)=read_rows' --type-override 'i64()=gt_ticks' \
      "${stems[@]}" > "$o/static.txt" || { cat "$o/static.txt"; return 1; }
  awk '/^entry /{ e=$2; sub(/:$/, "", e) } /deepest module chain:/{ v[e]=$4 } END { print v["ps_job_prepare"], v["ps_align"], v["ps_merge"] }' "$o/static.txt"
}

fail=0
runs=("a9-image-on-vexpress-a9 cortex-a9 0x60000000 0x70000000 vexpress-a9 cortex-a9")
[ "${A7:-0}" = 1 ] && runs+=("a7-image-on-virt-a7 cortex-a7 0x40000000 0x50000000 virt cortex-a7")
limit=$((8192 - MARGIN - FIRMWARE_RESERVE))
for r in "${runs[@]}"; do
  set -- $r
  label="$1" cpu="$2"
  build_image "$cpu" "$3" "$4" "$W/$label.elf"
  read -r sp sa sm < <(static_bounds "$cpu") || { echo "$label: static analysis failed"; fail=1; continue; }
  rc=0
  t0=$(date +%s)
  "$QEMU" -M "$5" -cpu "$6" -nographic -monitor none -serial none -semihosting-config enable=on,target=native \
          -m 256M -kernel "$W/$label.elf" > "$W/$label.txt" 2>&1 || rc=$?
  t1=$(date +%s)
  echo "$label: qemu exit $rc, host wall $((t1 - t0)) s; static bound (harness callbacks): prepare $sp, align $sa, merge $sm B"
  if ! grep -q '^RESULT ok' "$W/$label.txt"; then echo "$label: run failed"; grep -E '^(HASH [a-z0-9_]* status|EXCEPTION)' "$W/$label.txt"; fail=1; continue; fi
  printf '  %-22s %8s %8s %8s   %s\n' case prepare align merge "status"
  while read -r _ name p a m; do
    p=${p#prepare=}; a=${a#align=}; m=${m#merge=}
    st=$(grep "^HASH $name status=" "$W/$label.txt" | sed -E 's/.*status=([0-9]+).*/\1/')
    note=""
    for v in "$p:$sp" "$a:$sa" "$m:$sm"; do
      [ "${v%%:*}" -le "${v##*:}" ] || { note="$note measured ${v%%:*} > static ${v##*:};"; fail=1; }
      [ $(( ${v%%:*} + GLUE )) -le "$limit" ] || { note="$note ${v%%:*} + glue $GLUE > $limit;"; fail=1; }
    done
    [ "$st" = 0 ] || { note="$note status $st;"; fail=1; }
    printf '  %-22s %8s %8s %8s   %s\n' "$name" "$p" "$a" "$m" "${note:-ok}"
  done < <(grep '^STACK' "$W/$label.txt")
done
[ "$fail" = 0 ] && echo "stack_hwm: OK" || echo "stack_hwm: FAILED"
exit "$fail"
