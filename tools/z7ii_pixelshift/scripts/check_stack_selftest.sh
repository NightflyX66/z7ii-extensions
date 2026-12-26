#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Self-test of scripts/stack_graph.py on small fixtures built with the module flags: a call
# chain through a firmware address, an indirect call and a tail call is measured; recursion,
# a dynamic (VLA) frame, an indirect call without an override, an over-budget chain and a
# realigned frame are each detected. Run by scripts/check_stack.sh before the module check.
#
# Usage: scripts/check_stack_selftest.sh [WORKDIR]   Env: LLVM_BIN (as check_core.sh)
set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LLVM_BIN="${LLVM_BIN:-}"
if [ -z "$LLVM_BIN" ]; then
  for d in /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin /usr/lib/llvm/bin; do
    if [ -x "$d/clang" ]; then LLVM_BIN="$d"; break; fi
  done
fi
[ -x "${LLVM_BIN:-}/clang" ] || { echo "check_stack_selftest: upstream clang not found (set LLVM_BIN)" >&2; exit 2; }
if [ $# -ge 1 ]; then W="$1"; mkdir -p "$W"; else
  W="$(mktemp -d "${TMPDIR:-/tmp}/stack_selftest.XXXXXX")"; trap 'rm -rf "$W"' EXIT; fi
FLAGS=(--target=arm-none-eabi -mcpu=cortex-a9 -mthumb -mfloat-abi=soft -Os -fPIC -fvisibility=hidden
       -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables
       -fno-stack-protector -Wall -Wextra -Werror)
G=(python3 "$SCRIPT_DIR/stack_graph.py" --objdump "$LLVM_BIN/llvm-objdump" --nm "$LLVM_BIN/llvm-nm")

build() {  # name -> W/name.{o,su,ll} from W/name.c
  "$LLVM_BIN/clang" "${FLAGS[@]}" -fstack-usage -c "$W/$1.c" -o "$W/$1.o" &&
  "$LLVM_BIN/clang" "${FLAGS[@]}" -S -emit-llvm "$W/$1.c" -o "$W/$1.ll"
}

cat > "$W/chain.c" <<'EOF'
typedef int (*cb_t)(volatile char *);
__attribute__((noinline)) static int leaf(volatile char *p) { volatile char b[200]; b[0] = p[0]; return b[0]; }
__attribute__((noinline)) static int mid(cb_t cb) { volatile char b[300]; b[1] = 1; return cb(b) + b[1]; }
__attribute__((noinline)) static int tail(int x) { volatile char b[40]; b[2] = (char)x; return b[2]; }
void entry_ok(void *arg)
{
    volatile char b[100];
    b[0] = (char)(int)arg;
    ((void (*)(int))0x10000001u)(mid(leaf));
    tail(b[0]);
}
EOF
cat > "$W/recursion.c" <<'EOF'
int g(int);
__attribute__((noinline)) int f(int x) { volatile char b[16]; b[0] = (char)x; return x ? g(x - 1) + b[0] : 0; }
__attribute__((noinline)) int g(int x) { volatile char b[16]; b[0] = (char)x; return f(x) + b[0]; }
void entry_rec(void *arg) { f((int)arg); }
EOF
cat > "$W/vla.c" <<'EOF'
__attribute__((noinline)) static int use(unsigned n) { volatile char b[n]; b[0] = 1; return b[0]; }
void entry_vla(void *arg) { use((unsigned)arg); }
EOF
cat > "$W/indirect.c" <<'EOF'
int (*volatile hook)(int);
__attribute__((noinline)) int target_a(int x) { volatile char b[64]; b[0] = (char)x; return b[0]; }
void entry_ind(void *arg) { hook = target_a; hook((int)arg); }
EOF
cat > "$W/big.c" <<'EOF'
__attribute__((noinline)) void sink(volatile char *p) { p[1] = p[0]; }
void entry_big(void *arg) { volatile char b[7000]; b[0] = (char)(int)arg; sink(b); ((void (*)(void))0x10000001u)(); }
EOF
cat > "$W/realign.c" <<'EOF'
__attribute__((noinline)) static void fill(volatile unsigned char *p) { p[0] = 1; }
void entry_realign(void *arg) { _Alignas(64) volatile unsigned char b[64]; b[1] = (unsigned char)(int)arg; fill(b); }
EOF
cat > "$W/alias.c" <<'EOF'
__attribute__((noinline)) void touch(volatile unsigned char *p) { p[2] = 1; }
void body(void *arg) { volatile unsigned char b[200]; b[0] = (unsigned char)(int)arg; touch(b); }
void entry_alias(void *arg) __attribute__((alias("body")));
EOF
for n in chain recursion vla indirect big realign alias; do build $n || { echo "check_stack_selftest: compile $n failed"; exit 2; }; done

fail=0
expect() {  # label expected_rc grep_pattern -- stack_graph args
  local label="$1" want="$2" pat="$3"; shift 4
  local out rc=0
  out="$("${G[@]}" "$@" 2>&1)" || rc=$?
  if [ "$rc" = "$want" ] && printf '%s\n' "$out" | grep -qE "$pat"; then echo "  $label: OK"
  else echo "  $label: FAIL (exit $rc, expected $want and /$pat/)"; printf '%s\n' "$out" | sed 's/^/    /'; fail=1; fi
}
# Expected chain: entry_ok -> mid -> leaf (indirect, typed override); the firmware call is
# made from entry_ok's frame, so the chain at the firmware call is entry_ok's frame alone.
sz() { awk -F'\t' -v f="$2" '{ n = $1; sub(/.*:/, "", n) } n == f { print $2 }' "$W/$1.su"; }
chain=$(( $(sz chain entry_ok) + $(sz chain mid) + $(sz chain leaf) ))
alias_size=$(( $(sz alias body) + $(sz alias touch) ))
expect "function alias = $alias_size B" 0 "deepest module chain: $alias_size B" -- \
  --entry entry_alias "$W/alias"
expect "chain through an indirect call = $chain B" 0 "deepest module chain: $chain B" -- \
  --entry entry_ok --type-override 'i32(ptr)=leaf' "$W/chain"
expect "firmware call charged" 0 "deepest chain at a firmware call: $(sz chain entry_ok) B \+ 2048 B" -- \
  --entry entry_ok --type-override 'i32(ptr)=leaf' "$W/chain"
expect "indirect call without an override" 1 "indirect call without an override: i32\(i32\)" -- \
  --entry entry_ind "$W/indirect"
expect "indirect call with a caller override" 0 "caller override\) target_a" -- \
  --entry entry_ind --override entry_ind=target_a "$W/indirect"
expect "recursion" 1 "recursion: " -- --entry entry_rec "$W/recursion"
expect "dynamic frame (VLA)" 1 "dynamic.* stack in use" -- --entry entry_vla "$W/vla"
expect "over budget" 1 "OVER" -- --entry entry_big "$W/big"
expect "realigned frame" 0 "stack realignment counted .*entry_realign \+56" -- --entry entry_realign "$W/realign"
[ "$fail" = 0 ] && echo "check_stack_selftest: OK" || echo "check_stack_selftest: FAILED"
exit "$fail"
