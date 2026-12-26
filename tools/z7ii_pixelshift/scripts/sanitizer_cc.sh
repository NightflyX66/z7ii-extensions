# SPDX-License-Identifier: MIT
# Sourced by the host test harnesses. On some macOS versions Apple's ASan
# runtime hangs before main, even for an empty program. Prefer the same LLVM
# installation as check_core.sh, while respecting an explicit compiler.
if [ -z "${CC:-}" ]; then
    CC=cc
    if [ "$(uname -s)" = Darwin ]; then
        for dir in "${LLVM_BIN:-}" /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin; do
            if [ -n "$dir" ] && [ -x "$dir/clang" ]; then CC="$dir/clang"; break; fi
        done
    fi
fi
