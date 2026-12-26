#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build and run the libFuzzer targets of fuzz/build.sh (host only, opt in, slow).
#
# Seeds come from local Z 7II NEFs through fuzz/make_seeds.py (metadata heads, NikonNEFInfo
# blocks, lens-name variants); the NEFs and the seeds are never stored in the repository.
# Without NEFs the NEF targets start from an empty corpus (much less effective).
#
# usage: fuzz/run.sh OUTDIR [TARGET...]      (default: every target)
# env:   FUZZ_SECONDS  run time per target (default 60; 1800-3600 for a real campaign)
#        FUZZ_JOBS     parallel processes per target (default 1)
#        FUZZ_NEFS     NEF files for the seeds (default ~/z7ii-refs/samples-rpu/*.NEF)
#        FZ_DIFF=1     fuzz_camera_nef also compares the camera rows with the desktop reader
# exit:  0 no crash, 1 a target crashed (reproducer in OUTDIR/artifacts/TARGET/), 77 no libFuzzer
set -uo pipefail
OUT="$1"; shift
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SECONDS_PER="${FUZZ_SECONDS:-60}"; JOBS="${FUZZ_JOBS:-1}"
TARGETS=("$@"); [ ${#TARGETS[@]} -gt 0 ] || TARGETS=(camera_nef lens_shot nef_io lens_exif dng)
mkdir -p "$OUT"
if ! "$HERE/build.sh" "$OUT" > "$OUT/build.log" 2>&1; then
  if grep -q "LLVM_BIN" "$OUT/build.log"; then echo "fuzz: no upstream clang with libFuzzer: skipped"; exit 77; fi
  cat "$OUT/build.log"; exit 1
fi
if [ -z "${FUZZ_NEFS:-}" ]; then
  shopt -s nullglob; NEFS=("$HOME"/z7ii-refs/samples-rpu/*.NEF); shopt -u nullglob
else
  read -r -a NEFS <<< "$FUZZ_NEFS"
fi
mkdir -p "$OUT/seeds/nef" "$OUT/seeds/nefinfo" "$OUT/seeds/lens_exif" "$OUT/seeds/dng"
[ ${#NEFS[@]} -gt 0 ] && python3 -I "$HERE/make_seeds.py" "$OUT/seeds" "${NEFS[@]}" > "$OUT/seeds.log"

seed_dir() {
  case "$1" in camera_nef|nef_io) echo nef ;; lens_shot) echo nefinfo ;; lens_exif) echo lens_exif ;; *) echo dng ;; esac
}
bad=0
for t in "${TARGETS[@]}"; do
  corpus="$OUT/corpus/$t"; art="$OUT/artifacts/$t"
  mkdir -p "$corpus" "$art"
  args=(-max_total_time="$SECONDS_PER" -max_len=300000 -rss_limit_mb=4096 -timeout=60
        -artifact_prefix="$art/" -print_final_stats=1)
  [ "$JOBS" -gt 1 ] && args+=(-fork="$JOBS" -ignore_crashes=1)
  echo "fuzz: $t for ${SECONDS_PER}s x $JOBS"
  "$OUT/fuzz_$t" "${args[@]}" "$corpus" "$OUT/seeds/$(seed_dir "$t")" > "$OUT/$t.log" 2>&1
  rc=$?
  n=$(find "$art" -type f | wc -l | tr -d ' ')
  echo "fuzz: $t exit $rc, $n artifact(s), $(grep -E '^(stat::number_of_executed_units|#[0-9]+ +DONE)' "$OUT/$t.log" | tail -1)"
  [ "$rc" = 0 ] && [ "$n" = 0 ] || bad=1
done
exit $bad
