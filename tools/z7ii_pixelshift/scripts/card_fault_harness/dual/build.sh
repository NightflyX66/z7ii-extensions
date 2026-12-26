#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Called from ../build.sh after staging the card and NEF stubs.
set -euo pipefail
W=$1
E=$2
HERE="$(cd "$(dirname "$0")" && pwd)"
P="$E/plugins/pixel_merge"
D="$W/dual"
mkdir -p "$D/core"
cp "$W/pm/"*.h "$P/post_slave.c" "$D/"
cp "$P/core/"*.h "$P/core/ps_merge.c" "$D/core/"
cp "$HERE/ps_merge_peer.h" "$D/core/"
cp "$HERE"/{slave_peer,post_task,post_window}.h "$D/"
CC="${HARNESS_CC:-cc}"
read -ra args <<< "${HARNESS_CFLAGS:--O2}"
flags=("${args[@]}" -std=gnu11 -pthread -w -include "$W/harness.h"
       -I"$D" -I"$D/core" -I"$W/inc" -I"$E/sdk/core" -I"$E/sdk/abi" -I"$E/sdk")
objects=()
for unit in ps_common ps_align ps_merge ps_dng ps_lens; do
  "$CC" "${flags[@]}" -c "$P/core/$unit.c" -o "$D/$unit.o"
  objects+=("$D/$unit.o")
done
# The streaming peer uses a separate build of the merge core.
slave=(-DZ72_PIXEL_MERGE_PEER -DZ72_SUBJECT_AF_SLAVE)
"$CC" "${flags[@]}" "${slave[@]}" -c "$D/post_slave.c" -o "$D/post.o"
"$CC" "${flags[@]}" "${slave[@]}" -Dps_merge=host_slave_merge -Dps_merge_memory=host_slave_memory \
  -c "$D/core/ps_merge.c" -o "$D/slave.o"
"$CC" "${flags[@]}" -DZ72_PIXEL_MERGE_PEER -DHARNESS_DUAL "$W/card_sim.c" "$W/nef_file.c" \
  "$HERE/host.c" "$D/post.o" "$D/slave.o" "${objects[@]}" -o "$W/dual_sim"
