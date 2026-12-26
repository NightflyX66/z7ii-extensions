#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Card and power fault tests of the camera code on the host (nothing is sent to a camera).
#   1. pixel_merge (faults.py on card_sim): read/write errors, short transfers, card removal
#      and power loss at each class of card operation (merge_prepare and alignment reads, name
#      probe, create, DNG header with the opcode list, first/middle/last strip, close, rename),
#      card full at every byte class, cancel at many stop polls, stale .TMP files; checks that
#      the source NEFs are never opened for writing or changed, that a failed merge leaves no
#      final file and no .TMP (except after removal or power loss), that the next merge works,
#      and that no run hangs.
#   2. lens_exif (lens_exif_sim, ASan/UBSan): power lost during each write of the in-place
#      rewrite under five cut models, power-off signalled before each write, and a fuzz pass
#      over malformed IFD0/Exif data.
# Usage: run.sh WORKDIR [PACKED_NEF [LOSSLESS_NEF]]
#   PACKED_NEF defaults to $Z7PS_TEMPLATE, else ~/z7ii-refs/samples-rpu/Z72_0031.NEF; LOSSLESS_NEF
#   defaults to Z72_0027.NEF next to it when present. Exit 77 (skipped) without a Z 7II NEF.
# Env: FULL=1 every scenario (216 merges, about 25 min with 5 jobs) instead of the quick set
#      (66 merges, about 9 min with 4 jobs on an M1); JOBS (default 4); FUZZ iterations (default 2000).
# Disk: each merge writes a 272 MB DNG in WORKDIR, JOBS at a time, deleted after each case;
# the lens tests copy the NEF twice (85 MB each, deleted at the end).
set -euo pipefail
W="$1"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PACKED="${2:-${Z7PS_TEMPLATE:-$HOME/z7ii-refs/samples-rpu/Z72_0031.NEF}}"
LOSSLESS="${3:-$(dirname "$PACKED")/Z72_0027.NEF}"
if [ ! -f "$PACKED" ]; then echo "card faults: no Z 7II NEF at $PACKED, skipped"; exit 77; fi
[ -f "$LOSSLESS" ] || LOSSLESS=""
mkdir -p "$W"
W="$(cd "$W" && pwd)"
"$HERE/build.sh" "$W/build"
bad=0
quick=--quick; [ "${FULL:-0}" = 1 ] && quick=
python3 -I "$HERE/faults.py" "$W/build/card_sim" "$W/merge" "$PACKED" $LOSSLESS $quick \
  --jobs "${JOBS:-4}" || bad=1
rm -rf "$W/merge"

SIM="$HERE/../lens_exif_harness/simulate_lens.py"
for lens in "Viltrox AF 14mm f/4.0 Z|--make-absent --spec-absent" "Viltrox AF 35mm f/1.2 Z|--make-empty --spec-zero"; do
  model="${lens%%|*}"; flags="${lens#*|}"
  F="$W/lens.NEF"
  rm -f "$F"; cp "$PACKED" "$F"; chmod u+w "$F"
  python3 "$SIM" "$F" "$model" $flags
  echo "== lens_exif power loss, $model"
  "$W/build/lens_exif_sim" power "$F" | { grep -v '^ok   write' || true; } || bad=1
  (cd "$W" && "$W/build/lens_exif_sim" fuzz "$F" "${FUZZ:-2000}" 1) || bad=1
  rm -f "$F"
done
echo "card faults: $([ $bad = 0 ] && echo OK || echo FAIL)"
exit $bad
