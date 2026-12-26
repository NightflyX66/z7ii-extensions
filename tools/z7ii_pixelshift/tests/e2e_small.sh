#!/bin/sh
# SPDX-License-Identifier: MIT
# End-to-end check from real NEF files: synthesise a 4-frame full-size Z 7II burst from the
# CC0 template (4 x ~85 MB), merge it with legacy and adaptive into DNGs (~272 MB each, one
# at a time), validate each DNG with exiftool, then delete everything.
#
# usage: tests/e2e_small.sh [path/to/z7ii-pixelshift]
# env:   Z7PS_E2E_DIR (default ~/z7ii-refs/work/integrate)
set -eu

BIN=${1:-$(dirname "$0")/../build/z7ii-pixelshift}
WORK=${Z7PS_E2E_DIR:-$HOME/z7ii-refs/work/integrate}
BURST="$WORK/burst4"
fail=0

cleanup() {
    rm -f "$BURST"/SYN_*.NEF "$BURST"/truth.json "$WORK"/e2e_*.dng "$WORK"/e2e_*.log
    rmdir "$BURST" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

command -v exiftool >/dev/null 2>&1 || { echo "e2e: exiftool not found" >&2; exit 2; }
mkdir -p "$WORK"
cleanup

echo "e2e: synthesising 4 full-size frames into $BURST"
"$BIN" synth --output "$BURST" --frames 4 --iso 400 --seed 7 --quiet
# the NEFs must carry the burst's own ISO and white balance (R 2.0, B 1.5), not the template's
tags=$(exiftool -s3 -ExifIFD:ISO -Nikon:WB_RBLevels -Nikon:BlackLevel "$BURST/SYN_03.NEF" | tr '\n' ' ')
if [ "$tags" != "400 2 1.5 1 1 1008 1008 1008 1008 " ]; then
    echo "e2e: synthetic NEF metadata is wrong: '$tags'" >&2
    fail=1
fi

for alg in legacy adaptive; do
    dng="$WORK/e2e_$alg.dng"
    echo "e2e: merge $alg"
    "$BIN" merge --input "$BURST" --algorithm "$alg" --output "$dng" --benchmark > "$WORK/e2e_$alg.log" 2>&1 || {
        echo "e2e: merge $alg failed" >&2; cat "$WORK/e2e_$alg.log" >&2; fail=1; continue; }
    grep -E "frame +[0-9]+:|total " "$WORK/e2e_$alg.log" || true
    out=$(exiftool -validate -warning -error -a -s -s -s -ImageWidth -ImageHeight "$dng")
    echo "$out" | sed 's/^/  exiftool: /'
    validate=$(echo "$out" | sed -n 1p)
    width=$(echo "$out" | sed -n 2p)
    height=$(echo "$out" | sed -n 3p)
    if [ "$validate" != "OK" ] || [ "$width" != "8256" ] || [ "$height" != "5504" ]; then
        echo "e2e: $alg DNG check failed (validate '$validate', ${width}x${height})" >&2
        fail=1
    fi
    iso=$(exiftool -s3 -ExifIFD:ISO "$dng")
    if [ "$iso" != 400 ]; then
        echo "e2e: $alg DNG has ISO '$iso', expected 400" >&2
        fail=1
    fi
    if exiftool -warning -error -a "$dng" | grep -qi "error"; then
        echo "e2e: exiftool reported an error for $alg" >&2
        fail=1
    fi
    rm -f "$dng"
done

[ $fail -eq 0 ] && echo "e2e: OK" || echo "e2e: FAILED" >&2
exit $fail
