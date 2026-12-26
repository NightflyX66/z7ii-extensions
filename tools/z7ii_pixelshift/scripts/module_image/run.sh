#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Module image check: builds Z72APP.BIN with the upstream build manifest, checks it against the
# host loader rules and the 4 MiB / 12 MiB limits (check_image.py), then loads it on emulated
# Cortex-A7 (virt) and Cortex-A9 (vexpress-a9) cores exactly as host/host.c does and runs the
# module's boot-time menu label code for every feature and language (boot_labels.c).
# No firmware, no camera. See README.md "Module image check".
#
# Usage: scripts/module_image/run.sh [WORKDIR]   (default: mktemp dir, removed at exit)
# Env:   LLVM_BIN, LLD, QEMU (qemu-system-arm), VEXPRESS=0 to skip the Cortex-A9 machine.
# Exit status: 0 ok, 1 failure, 77 skipped (tools missing).
set -eu
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
EMU="$(cd "$HERE/../../emu" && pwd)"
PY="${PYTHON:-python3}"
QEMU="${QEMU:-qemu-system-arm}"
command -v "$QEMU" >/dev/null || { echo "module_image: $QEMU not found" >&2; exit 77; }
if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else W="$(mktemp -d "${TMPDIR:-/tmp}/z7module.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi

rc=0
"$PY" -B "$HERE/check_image.py" --workdir "$W" || rc=$?
[ "$rc" = 2 ] && exit 77
[ "$rc" = 0 ] || exit 1

LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang" ]; then LLVM_BIN="$d"; break; fi
  done
fi
LLD="${LLD:-}"
if [ -z "$LLD" ]; then
  for c in /opt/homebrew/opt/lld/bin/ld.lld "$LLVM_BIN/ld.lld"; do
    if [ -x "$c" ]; then LLD="$c"; break; fi
  done
fi
CC="$LLVM_BIN/clang"

sym() { awk -v n="$1" '$2==n {print $1}' "$W/symbols.txt"; }
count=$("$PY" -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import build_modules; print(len(build_modules.FEATURES))' \
        "$HERE/../../../../extensions")
{
  echo "#define Z7PS_FEATURES ${count}u"
  echo "#define Z7PS_LABEL_COUNT_FN ($(sym z72_feature_label_count)u & ~1u)"
  echo "#define Z7PS_SETUP_LABEL_FN ($(sym z72_feature_setup_label)u & ~1u)"
  # Label text set by prepare_hooks from the host (firmware_info/menu.c: HOST = label 2).
  idx=$("$PY" -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import build_modules as b; print(list(b.FEATURES).index("z72_firmware_info"))' \
        "$HERE/../../../../extensions")
  echo "#define Z7PS_RUNTIME {${idx}u, 2u},"
} > "$W/offsets.h"
printf '    .section .rodata.module, "a"\n    .balign 64\n    .global z7ps_module\nz7ps_module:\n    .incbin "%s"\n    .global z7ps_module_end\nz7ps_module_end:\n' \
       "$W/Z72APP.BIN" > "$W/module_blob.S"

# MMU off in the emulator: memory is Device type, so the harness must not use unaligned stores.
FLAGS=(--target=arm-none-eabi -mthumb -mfloat-abi=soft -O1 -ffreestanding -fno-builtin -std=c11 -mno-unaligned-access
       -Wall -Wextra -Werror -fno-unwind-tables -fno-asynchronous-unwind-tables)
image() {  # cpu ram_base ram_end out
  local o="$W/obj-$1"
  mkdir -p "$o"
  "$CC" "${FLAGS[@]}" -mcpu="$1" -I"$W" -c "$HERE/boot_labels.c" -o "$o/boot_labels.o"
  "$CC" --target=arm-none-eabi -mcpu="$1" -c "$EMU/start.S" -o "$o/start.o"
  "$CC" --target=arm-none-eabi -mcpu="$1" -c "$W/module_blob.S" -o "$o/blob.o"
  "$LLD" -T "$EMU/emu.ld" --defsym=RAM_BASE="$2" --defsym=RAM_END="$3" --no-undefined \
         -o "$4" "$o/start.o" "$o/boot_labels.o" "$o/blob.o"
}
# The vexpress-a9 board has an audio device. Keep host audio warnings out
# of the serial output compared with virt on headless builders.
QARGS=(-nographic -audio none -monitor none -serial none -semihosting-config enable=on,target=native -m 256M)
run() {  # label machine cpu elf
  local r=0
  "$QEMU" -M "$2" -cpu "$3" "${QARGS[@]}" -kernel "$4" > "$W/$1.txt" 2>&1 || r=$?
  echo "$1: qemu exit $r"; sed 's/^/  /' "$W/$1.txt"
  grep -q '^BOOT_LABELS OK$' "$W/$1.txt" && [ "$r" = 0 ]
}
image cortex-a7 0x40000000 0x50000000 "$W/a7-virt.elf"
fails=0
run a7-virt virt cortex-a7 "$W/a7-virt.elf" || fails=$((fails+1))
if [ "${VEXPRESS:-1}" != 0 ]; then
  image cortex-a9 0x60000000 0x70000000 "$W/a9-vexpress.elf"
  run a9-vexpress vexpress-a9 cortex-a9 "$W/a9-vexpress.elf" || fails=$((fails+1))
  if ! diff <(grep -v '^TARGET' "$W/a7-virt.txt") <(grep -v '^TARGET' "$W/a9-vexpress.txt") >/dev/null; then
    echo "FAIL label tables differ between the two cores"; fails=$((fails+1))
  fi
fi
[ "$fails" = 0 ] && echo "module_image: OK" || echo "module_image: $fails failure(s)"
[ "$fails" = 0 ]
