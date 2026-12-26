#!/usr/bin/env bash
# Runs the camera-flag build of ps_core on an emulated Cortex-A7 / Cortex-A9 (qemu-system-arm,
# bare metal, no Nikon firmware) and checks that its output is bit-identical to the desktop
# build of the same core on the same synthetic burst. See README.md "Emulated Cortex-A run".
#
# Usage: emu/run.sh [WORKDIR]     (WORKDIR default: a mktemp dir, removed at exit)
# Env:   LLVM_BIN (upstream clang + llvm tools), LLD (ld.lld), QEMU (qemu-system-arm),
#        VEXPRESS=0 to skip the vexpress-a9 / cortex-a9 machine run.
#        SMP=1 also exercise a second CPU on virt (multi-threaded TCG).
#        PACKED_ONLY=1 compare staged and fused RAW14 rows on the virtual timer.
# Writes only into WORKDIR (a few MB). Exit status 0 = every image matched the host.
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
[ -x "$CC" ] || { echo "run.sh: upstream clang not found (set LLVM_BIN)" >&2; exit 2; }
[ -n "$LLD" ] || { echo "run.sh: ld.lld not found (set LLD)" >&2; exit 2; }
command -v "$QEMU" >/dev/null || { echo "run.sh: $QEMU not found" >&2; exit 2; }

if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else W="$(mktemp -d "${TMPDIR:-/tmp}/z7emu.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi

MODFLAGS=(--target=arm-none-eabi -mthumb -mfloat-abi=soft -Os -fPIC -fvisibility=hidden
          -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables
          -fno-stack-protector -std=c11 -Wall -Wextra -Werror)
QARGS=(-nographic -monitor none -serial none -semihosting-config enable=on,target=native -m 256M)
if [ "${PACKED_ONLY:-0}" = 1 ]; then
  SDK="$T/../../extensions/sdk"
  for cpu in cortex-a9 cortex-a7; do
    out="$W/packed-$cpu"
    mkdir -p "$out"
    for src in packed_rows target; do
      "$CC" "${MODFLAGS[@]}" -mcpu="$cpu" -Wno-unused-function -ffunction-sections -fdata-sections \
         -I"$CORE/.." -I"$SDK/core" -I"$SDK/abi" -I"$SDK" -I"$SDK/storage" \
         -c "$HERE/$src.c" -o "$out/$src.o"
    done
    "$CC" --target=arm-none-eabi -mcpu="$cpu" -c "$HERE/start.S" -o "$out/start.o"
    "$LLD" -T "$HERE/emu.ld" --defsym=RAM_BASE=0x40000000 --defsym=RAM_END=0x50000000 \
        --no-undefined --gc-sections -o "$out/row.elf" "$out"/{start,target,packed_rows}.o
    # Both code generators run on virt/A7 for its generic timer.
    "$QEMU" -M virt -cpu cortex-a7 "${QARGS[@]}" -icount shift=0,sleep=off \
        -kernel "$out/row.elf" > "$out/result.txt" 2>&1 || { cat "$out/result.txt"; exit 1; }
    sed "s/^/$cpu /" "$out/result.txt"
    grep -q '^RESULT ok' "$out/result.txt" || exit 1
  done
  exit 0
fi

# 1. Host: the desktop build of ps_core (CMake target, -O3, host CPU) + the same job file.
if [ ! -f "$T/build/build.ninja" ] && [ ! -f "$T/build/Makefile" ]; then
  cmake -S "$T" -B "$T/build" -G Ninja >/dev/null
fi
cmake --build "$T/build" --target ps_core >/dev/null
cc -O2 -std=c11 -Wall -Wextra -I"$CORE" -I"$HERE" "$HERE/host_main.c" "$HERE/burst_job.c" \
   "$T/build/libps_core.a" -o "$W/host"
"$W/host" > "$W/host.txt"

# 2. Guest images. Core: the module flags of extensions/tools/module.py build() (cortex-a9 for
#    the main module, cortex-a7 is what module.py uses for slave modules). Harness files: the
#    same flags without -fPIC.
build_image() {  # cpu ram_base ram_end out [smp]
  local cpu="$1" base="$2" end="$3" out="$4" o="$W/obj-$1${5:-}"
  mkdir -p "$o"
  local objs=()
  for src in "$CORE"/*.c; do
    "$CC" "${MODFLAGS[@]}" -mcpu="$cpu" -I"$CORE" -c "$src" -o "$o/$(basename "$src" .c).o"
    objs+=("$o/$(basename "$src" .c).o")
  done
  local hflags=()
  for f in "${MODFLAGS[@]}"; do [ "$f" = -fPIC ] || hflags+=("$f"); done
  local aflags=(--target=arm-none-eabi -mcpu="$cpu")
  if [ "${5:-}" = smp ]; then hflags+=(-DEMU_SMP); aflags+=(-DEMU_SMP); fi
  for src in "$HERE/burst_job.c" "$HERE/target.c"; do
    "$CC" "${hflags[@]}" -mcpu="$cpu" -I"$CORE" -I"$HERE" -c "$src" -o "$o/$(basename "$src" .c).o"
    objs+=("$o/$(basename "$src" .c).o")
  done
  "$CC" "${aflags[@]}" -c "$HERE/start.S" -o "$o/start.o"
  "$LLD" -T "$HERE/emu.ld" --defsym=RAM_BASE="$base" --defsym=RAM_END="$end" --no-undefined \
         -o "$out" "$o/start.o" "${objs[@]}"
}
build_image cortex-a9 0x40000000 0x50000000 "$W/a9-virt.elf"
build_image cortex-a7 0x40000000 0x50000000 "$W/a7-virt.elf"

# -icount shift=0: the virtual clock advances 1 ns per guest instruction, so the generic
# timer (CNTPCT at CNTFRQ) counts executed instructions, not host time.
run() {  # label machine cpu elf
  local t0 t1 rc=0
  t0=$(date +%s)
  "$QEMU" -M "$2" -cpu "$3" "${QARGS[@]}" -icount shift=0,sleep=off -kernel "$4" > "$W/$1.txt" 2>&1 || rc=$?   # semihosting console = stderr
  t1=$(date +%s)
  echo "$1: qemu exit $rc, host wall $((t1 - t0)) s"
}
run a7-image-on-virt-a7 virt cortex-a7 "$W/a7-virt.elf"
run a9-image-on-virt-a7 virt cortex-a7 "$W/a9-virt.elf"
if [ "${VEXPRESS:-1}" = 1 ]; then
  build_image cortex-a9 0x60000000 0x70000000 "$W/a9-vexpress.elf"
  run a9-image-on-vexpress-a9 vexpress-a9 cortex-a9 "$W/a9-vexpress.elf"
fi

# 3. Compare.
grep '^HASH' "$W/host.txt" > "$W/host.hash"
echo "host (desktop libps_core.a):"
sed 's/^/  /' "$W/host.hash"
fail=0
for f in "$W"/a*-on-*.txt; do
  label="$(basename "$f" .txt)"
  if grep -q '^EXCEPTION' "$f"; then echo "$label: $(grep '^EXCEPTION' "$f")"; fail=1; continue; fi
  if diff -q <(grep '^HASH' "$f") "$W/host.hash" >/dev/null && grep -q '^RESULT ok' "$f"; then
    echo "$label: bit-identical to host ($(grep -c "^HASH" "$f") HASH lines)"
  else
    echo "$label: MISMATCH"; diff <(grep '^HASH' "$f") "$W/host.hash" || true; fail=1
  fi
  # Instructions = ticks * 1e9 / CNTFRQ under -icount shift=0 (1 ns per instruction).
  grep '^TIME' "$f" | awk -v l="$label" '{
      for (i = 3; i <= NF; ++i) { split($i, kv, "="); v[kv[1]] = kv[2] }
      printf "  %-26s %-16s align %8.1f M insn  merge %8.1f M insn  (stage kinsn:", l, $2,
             v["align_ticks"] * 1e9 / v["freq"] / 1e6, v["merge_ticks"] * 1e9 / v["freq"] / 1e6
      n = split("read normalize estimate align kernel robust accumulate normalize_out write", s, " ")
      for (i = 1; i <= n; ++i) printf " %s %d", s[i], v[s[i] "_us"]
      printf ")\n"
      printf "  %-26s %-16s longest gap between yields %.1f M insn (%d yields), between cancel checks %.1f M insn\n",
             "", "", v["yield_gap_ticks"] * 1e9 / v["freq"] / 1e6, v["yields"],
             v["cancel_gap_ticks"] * 1e9 / v["freq"] / 1e6 }'
done
if [ "${SMP:-0}" = 1 ]; then
  # Same module objects. CPU 1 claims the camera's row assignments. Do
  # not time multi-threaded TCG with -icount. Only the arena peak may
  # differ: the private row scratch must fit the unchanged arena_need.
  build_image cortex-a9 0x40000000 0x50000000 "$W/smp.elf" smp
  python3 - "$QEMU" -M virt -cpu cortex-a7 -smp 2 -accel tcg,thread=multi \
      "${QARGS[@]}" -kernel "$W/smp.elf" > "$W/smp.txt" 2>&1 <<'PY' || fail=1
import subprocess, sys
sys.exit(subprocess.run(sys.argv[1:], timeout=90).returncode)
PY
  grep '^HELPER' "$W/smp.txt" || fail=1
  if ! grep -q '^RESULT ok' "$W/smp.txt" ||
     ! diff -u <(sed -E 's/ arena_peak=[0-9]+//' "$W/host.hash") \
               <(grep '^HASH' "$W/smp.txt" | sed -E 's/ arena_peak=[0-9]+//'); then
    tail -n 5 "$W/smp.txt"
    fail=1
  fi
fi
[ "$fail" = 0 ] && echo "emu: OK" || echo "emu: FAILED"
exit "$fail"
