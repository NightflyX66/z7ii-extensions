#!/usr/bin/env bash
# Build every core/*.c with the camera module flags and check the freestanding rules:
#   - no undefined symbol other than those defined by the core objects themselves;
#   - no floating point instructions or soft-float helpers;
#   - no __aeabi_*div* / memcpy / memset references.
# Prints the text size of each object. Exits nonzero on any failure.
set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CORE_DIR="${CORE_DIR:-$(cd "$SCRIPT_DIR/../../../extensions/plugins/pixel_merge/core" && pwd)}"

LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang" ]; then LLVM_BIN="$d"; break; fi
  done
fi
if [ -z "$LLVM_BIN" ] || [ ! -x "$LLVM_BIN/clang" ]; then
  echo "check_core: upstream clang not found (set LLVM_BIN)" >&2
  exit 2
fi
CC="$LLVM_BIN/clang"
NM="$LLVM_BIN/llvm-nm"
OBJDUMP="$LLVM_BIN/llvm-objdump"
SIZE="$LLVM_BIN/llvm-size"
LLD="${LLD:-}"
if [ -z "$LLD" ]; then
  for c in /opt/homebrew/opt/lld/bin/ld.lld "$LLVM_BIN/ld.lld"; do
    if [ -x "$c" ]; then LLD="$c"; break; fi
  done
fi

CFLAGS=(--target=arm-none-eabi -mcpu=cortex-a9 -mthumb -mfloat-abi=soft -Os -fPIC
        -ffreestanding -fno-builtin -std=c11 -Wall -Wextra -Werror -I"$CORE_DIR")

TMP="$(mktemp -d "${TMPDIR:-/tmp}/check_core.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

fail=0
objs=()
shopt -s nullglob
srcs=("$CORE_DIR"/*.c)
if [ ${#srcs[@]} -eq 0 ]; then
  echo "check_core: no sources in $CORE_DIR" >&2
  exit 2
fi

for src in "${srcs[@]}"; do
  name="$(basename "$src" .c)"
  obj="$TMP/$name.o"
  if ! "$CC" "${CFLAGS[@]}" -c "$src" -o "$obj"; then
    echo "FAIL compile: $name.c"
    fail=1
    continue
  fi
  objs+=("$obj")
done

if [ ${#objs[@]} -eq 0 ]; then
  echo "check_core: nothing compiled" >&2
  exit 1
fi

# Symbols defined by the core objects.
"$NM" --defined-only "${objs[@]}" 2>/dev/null | awk 'NF >= 3 { print $3 }' | sort -u > "$TMP/defined.txt"

echo "object                      text    data     bss  undefined-external"
for obj in "${objs[@]}"; do
  name="$(basename "$obj" .o)"
  read -r text data bss _ < <("$SIZE" "$obj" | awk 'NR == 2 { print $1, $2, $3, $4 }')
  "$NM" -u "$obj" | awk '{ print $NF }' | sort -u > "$TMP/$name.undef"
  ext="$(comm -23 "$TMP/$name.undef" "$TMP/defined.txt" | tr '\n' ' ')"
  printf "%-24s %7s %7s %7s  %s\n" "$name.o" "$text" "$data" "$bss" "${ext:--}"
  if [ -n "$ext" ]; then
    echo "FAIL undefined symbols in $name.o: $ext"
    fail=1
  fi
  dis="$("$OBJDUMP" -d -r "$obj")"
  fp="$(printf '%s\n' "$dis" | grep -E '\bv(mov|add|sub|mul|div|cvt|ldr|str|push|pop|cmp|abs|neg|sqrt|mla|mls)(\.|[[:space:]])|vadd\.f|vmul\.f|vcvt|__aeabi_[fd]|__aeabi_[a-z0-9]*2[fd]|__(add|sub|mul|div)[sd]f3' | head -5)"
  if [ -n "$fp" ]; then
    echo "FAIL floating point in $name.o:"
    printf '%s\n' "$fp"
    fail=1
  fi
  bad="$(printf '%s\n' "$dis" | grep -E '__aeabi_[a-z]*div|__aeabi_[a-z]*mod|__(u)?(div|mod)[sd]i3|__udivmod|\bmemcpy\b|\bmemset\b|\bmemmove\b|__aeabi_mem' | head -5)"
  if [ -n "$bad" ]; then
    echo "FAIL forbidden runtime call in $name.o:"
    printf '%s\n' "$bad"
    fail=1
  fi
done

# Combined relocatable link: what remains undefined must be empty.
if [ -n "$LLD" ]; then
  if "$LLD" -r -o "$TMP/core_all.o" "${objs[@]}"; then
    rest="$("$NM" -u "$TMP/core_all.o" | awk '{ print $NF }' | tr '\n' ' ')"
    if [ -n "$rest" ]; then
      echo "FAIL combined core has undefined symbols: $rest"
      fail=1
    fi
    tot="$("$SIZE" "$TMP/core_all.o" | awk 'NR == 2 { print $1 }')"
    echo "combined core text: $tot bytes"
  else
    echo "FAIL ld.lld -r"
    fail=1
  fi
else
  echo "note: ld.lld not found, skipped the combined link"
fi

# Mutable statics/globals (data or bss in any object) break the two-worker rule.
for obj in "${objs[@]}"; do
  mut="$("$NM" "$obj" | awk '$2 ~ /^[dDbBC]$/ { print $3 }' | tr '\n' ' ')"
  if [ -n "$mut" ]; then
    echo "FAIL mutable static data in $(basename "$obj"): $mut"
    fail=1
  fi
done

if [ "$fail" -ne 0 ]; then
  echo "check_core: FAILED"
  exit 1
fi
echo "check_core: OK (${#objs[@]} objects)"
exit 0
