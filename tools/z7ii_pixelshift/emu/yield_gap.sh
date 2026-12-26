#!/usr/bin/env bash
# Longest interval between two hal.yield calls (and between two hal.cancelled calls) of the
# camera-flag build of ps_core on a camera-width burst, in emulated instructions.
# Builds burst_job.c with an 8256-px-wide active area (EMU_ACT_W/EMU_ACT_H, scene tiled,
# default field grid) as a cortex-a9 image and runs it under qemu-system-arm -M virt -cpu
# cortex-a7 with -icount shift=0 (1 ns per instruction, the Generic Timer counts
# instructions). The band work per row is that of a full frame, so the default height (640
# rows, about 4 minutes) gives the same merge intervals as 5504 rows; use HEIGHT=5504 for
# the alignment of a full frame (about 35 minutes for every case). No host comparison:
# emu/run.sh checks the hashes.
#
# Usage: emu/yield_gap.sh [WORKDIR]     (WORKDIR default: a mktemp dir, removed at exit)
# Env:   HEIGHT (active rows, default 640), CASES (EMU_CASES initialiser, default four
#        camera configurations), MEM_MB (guest RAM, default 1100), LLVM_BIN, LLD, QEMU.
set -eu
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CORE="$(cd "$HERE/../../../extensions/plugins/pixel_merge/core" && pwd)"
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
[ -x "$CC" ] || { echo "yield_gap.sh: upstream clang not found (set LLVM_BIN)" >&2; exit 2; }
[ -n "$LLD" ] || { echo "yield_gap.sh: ld.lld not found (set LLD)" >&2; exit 2; }
command -v "$QEMU" >/dev/null || { echo "yield_gap.sh: $QEMU not found" >&2; exit 2; }
if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else W="$(mktemp -d "${TMPDIR:-/tmp}/z7gap.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi

HEIGHT="${HEIGHT:-640}"; MEM_MB="${MEM_MB:-1100}"
DEFAULT_CASES='{"fast_f4_s1",PS_ALG_FAST,4,1},{"adaptive_f8_s1",PS_ALG_ADAPTIVE,8,1},{"fast_f16_s2",PS_ALG_FAST,16,2},{"adaptive_f16_s2",PS_ALG_ADAPTIVE,16,2},'
CASES="${CASES:-$DEFAULT_CASES}"
# Module flags as in emu/run.sh (cortex-a9, the main module target).
MODFLAGS=(--target=arm-none-eabi -mthumb -mfloat-abi=soft -Os -fPIC -fvisibility=hidden
          -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables
          -fno-stack-protector -std=c11 -Wall -Wextra -Werror -mcpu=cortex-a9)
o="$W/obj"; mkdir -p "$o"; objs=()
for src in "$CORE"/*.c; do
  "$CC" "${MODFLAGS[@]}" -I"$CORE" -c "$src" -o "$o/$(basename "$src" .c).o"
  objs+=("$o/$(basename "$src" .c).o")
done
hflags=(); for f in "${MODFLAGS[@]}"; do [ "$f" = -fPIC ] || hflags+=("$f"); done
for src in "$HERE/burst_job.c" "$HERE/target.c"; do
  "$CC" "${hflags[@]}" -DEMU_ACT_W=8256 -DEMU_ACT_H="$HEIGHT" -DEMU_TILE -DEMU_GRID_DEFAULT \
        "-DEMU_CASES=$CASES" -I"$CORE" -I"$HERE" -c "$src" -o "$o/$(basename "$src" .c).o"
  objs+=("$o/$(basename "$src" .c).o")
done
"$CC" --target=arm-none-eabi -mcpu=cortex-a9 -c "$HERE/start.S" -o "$o/start.o"
END=$(printf '0x%x' $((0x40000000 + MEM_MB * 1024 * 1024)))
"$LLD" -T "$HERE/emu.ld" --defsym=RAM_BASE=0x40000000 --defsym=RAM_END="$END" --no-undefined \
       -o "$W/gap.elf" "$o/start.o" "${objs[@]}"
rc=0
"$QEMU" -M virt,highmem=off -cpu cortex-a7 -nographic -monitor none -serial none \
        -semihosting-config enable=on,target=native -m "${MEM_MB}M" -icount shift=0,sleep=off \
        -kernel "$W/gap.elf" > "$W/gap.txt" 2>&1 || rc=$?
grep -q '^RESULT ok' "$W/gap.txt" || { echo "yield_gap.sh: run failed (qemu exit $rc)"; cat "$W/gap.txt"; exit 1; }
grep '^HASH [a-z0-9_]* status' "$W/gap.txt" | awk '{ print "  " $2, $3, $4 }'
grep '^STACK' "$W/gap.txt" | sed 's/^STACK /  stack /'   # high-water mark per core entry, bytes
grep '^TIME' "$W/gap.txt" | awk -v h="$HEIGHT" '{
    for (i = 3; i <= NF; ++i) { split($i, kv, "="); v[kv[1]] = kv[2] }
    f = 1e9 / v["freq"] / 1e6
    printf "  %-16s 8256 x %-5s align %9.1f M  merge %10.1f M  longest gap between yields %6.1f M (%d yields), between cancel checks %6.1f M insn\n",
           $2, h, v["align_ticks"] * f, v["merge_ticks"] * f, v["yield_gap_ticks"] * f, v["yields"],
           v["cancel_gap_ticks"] * f }'
