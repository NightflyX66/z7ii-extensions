#!/bin/sh
# SPDX-License-Identifier: MIT
# Real-data regression of the merge alignment on public CC0 pixel-shift raws of other cameras
# (Sony ILCE-7RM3 ARW, Pentax K-3 Mark III and K-1 multi-shot PEF from raw.pixls.us).
#
# Each case is wrapped into Z 7II NEFs with `z7ii-pixelshift wrap` (LibRaw build; real ISO,
# black level and white balance in the metadata) and merged with every core mode. Per mode it
# records the frames aligned, the nodes accepted and the measured shift of every frame, and
# compares the aligned count with tests/data/realdata_cases.tsv. For aligned frames of the
# cases marked shift_check=1 the core's centre displacement must agree with the shift the
# wrapper measured independently (2x2 box SSD) within 0.35 px.
#
# The raw files are never stored in the repository. They are read from a cache directory and
# downloaded into it only when Z7PS_REALDATA_DOWNLOAD=1 (about 760 MB; sha256 checked).
#
# usage: scripts/realdata_regression.sh [path/to/z7ii-pixelshift]
# env:   Z7PS_REALDATA_DIR       cache of the raw files (default ~/z7ii-refs/realdata)
#        Z7PS_REALDATA_DOWNLOAD  1 = download missing files (network); otherwise skip them
#        Z7PS_REALDATA_WORK      wrapped NEFs, ~85 MB each, deleted after each case
#                                (default $Z7PS_REALDATA_DIR/work)
#        Z7PS_REALDATA_CASES     space-separated subset of case names (default: all)
#        Z7PS_TEMPLATE           Z 7II template NEF (default ~/z7ii-refs/samples-rpu/Z72_0031.NEF)
# exit:  0 all cases as expected, 1 mismatch or error, 77 skipped (no LibRaw build, no
#        template, or raw files missing without download permission)
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
BIN=${1:-$ROOT/build/z7ii-pixelshift}
SOURCES=$ROOT/data/realdata_sources.tsv
CASES=$ROOT/tests/data/realdata_cases.tsv
CACHE=${Z7PS_REALDATA_DIR:-$HOME/z7ii-refs/realdata}
WORK=${Z7PS_REALDATA_WORK:-$CACHE/work}
TEMPLATE=${Z7PS_TEMPLATE:-$HOME/z7ii-refs/samples-rpu/Z72_0031.NEF}
ALGS="fast adaptive handheld"
SKIP=77

[ -x "$BIN" ] || { echo "realdata: $BIN not found" >&2; exit 1; }
if "$BIN" wrap --output /nonexistent 2>&1 | grep -q "needs a build with LibRaw"; then
    echo "realdata: z7ii-pixelshift was built without LibRaw: skipped"; exit $SKIP
fi
[ -f "$TEMPLATE" ] || { echo "realdata: template $TEMPLATE not found: skipped"; exit $SKIP; }

sha256() {
    if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1" | cut -d' ' -f1
    else sha256sum "$1" | cut -d' ' -f1; fi
}

# fetch FILE: make sure $CACHE/FILE exists with the recorded sha256 (download if allowed)
fetch() {
    line=$(awk -F'\t' -v f="$1" '$1 == f' "$SOURCES")
    [ -n "$line" ] || { echo "realdata: $1 is not listed in $SOURCES" >&2; return 1; }
    id=$(echo "$line" | cut -f2); want=$(echo "$line" | cut -f3)
    dst=$CACHE/$1
    if [ ! -f "$dst" ]; then
        if [ "${Z7PS_REALDATA_DOWNLOAD:-0}" != 1 ]; then
            echo "realdata: $dst missing (set Z7PS_REALDATA_DOWNLOAD=1 to download it)"; return $SKIP
        fi
        mkdir -p "$CACHE"
        echo "realdata: downloading $1 (raw.pixls.us id $id, CC0)"
        curl -fsSL --retry 2 -o "$dst.part" "https://raw.pixls.us/getfile.php/$id/nice/$1" || {
            rm -f "$dst.part"; echo "realdata: download of $1 failed" >&2; return 1; }
        mv "$dst.part" "$dst"
    fi
    got=$(sha256 "$dst")
    if [ "$got" != "$want" ]; then
        echo "realdata: $dst sha256 $got, expected $want" >&2; return 1
    fi
}

mkdir -p "$WORK"
RESULTS=$WORK/results.tsv
printf 'case\talgorithm\tframe\tused\tnodes_accepted\tnodes_total\tcentre_dx_px\tcentre_dy_px\tfit_dx_px\tfit_dy_px\twrap_dx_px\twrap_dy_px\tiso\n' > "$RESULTS"
fail=0; ran=0; skipped=0
TAB=$(printf '\t')

while IFS="$TAB" read -r name files opts e_fast e_adaptive e_handheld shift_check status; do
    case "$name" in ''|'#'*) continue ;; esac
    if [ -n "${Z7PS_REALDATA_CASES:-}" ]; then
        case " $Z7PS_REALDATA_CASES " in *" $name "*) ;; *) continue ;; esac
    fi
    missing=0; inputs=""
    for f in $files; do
        rc=0; fetch "$f" || rc=$?
        if [ $rc -eq $SKIP ]; then missing=1; elif [ $rc -ne 0 ]; then fail=1; missing=1; fi
        inputs="$inputs $CACHE/$f"
    done
    if [ $missing -eq 1 ]; then skipped=$((skipped + 1)); echo "realdata: $name skipped"; continue; fi
    dir=$WORK/$name
    rm -rf "$dir"
    [ "$opts" = "-" ] && opts=""
    # shellcheck disable=SC2086
    if ! "$BIN" wrap --quiet --template "$TEMPLATE" --output "$dir" --name "$name" $opts $inputs; then
        echo "realdata: $name: wrap failed" >&2; fail=1; continue
    fi
    ran=$((ran + 1))
    pattern=$(awk -F'\t' 'NR == 2 {print $21}' "$dir/wrap.tsv")
    echo "== $name ($status): $(awk -F'\t' 'NR == 2 {printf "%s %s, ISO %s, black %s, gain %s, flip %s, pad %s", $5, $6, $7, $8, $13, $16, $17}' "$dir/wrap.tsv"), pattern rms $pattern px"
    for alg in $ALGS; do
        rep=$dir/align_$alg.tsv
        # exit 3: no frame aligned (no output, the align report is still written)
        mrc=0
        "$BIN" merge --input "$dir" --algorithm "$alg" --null-output --quiet --align-report "$rep" \
            > "$dir/merge_$alg.log" 2>&1 || mrc=$?
        if [ $mrc -ne 0 ] && [ $mrc -ne 3 ]; then
            echo "realdata: $name $alg: merge failed" >&2; cat "$dir/merge_$alg.log" >&2; fail=1; continue
        fi
        eval "want=\$e_$alg"
        # report + checks: join the core report with the wrapper's shifts by frame
        out=$(awk -F'\t' -v name="$name" -v alg="$alg" -v want="$want" -v chk="$shift_check" -v res="$RESULTS" '
            FNR == 1 { file++; next }
            file == 1 { wx[$1] = $18; wy[$1] = $19; next }
            {
                f = $2; used = $3
                printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", name, alg, f, used, $5, $6, $10, $11,
                       $8, $9, wx[f], wy[f], $14 >> res
                if (f == 0) next
                n++; aligned += used
                line = line sprintf(" f%d:%s %s/%s", f, used ? "ok" : "--", $5, $6)
                if (used) {
                    line = line sprintf(" (%+.2f,%+.2f)", $10, $11)
                    ex = $10 - wx[f]; ey = $11 - wy[f]; e = sqrt(ex * ex + ey * ey)
                    if (chk == 1 && e > 0.35) bad = bad sprintf(" f%d off the wrapper shift by %.2f px", f, e)
                }
            }
            END {
                verdict = (aligned == want && bad == "") ? "OK" : "MISMATCH"
                printf "%s %d/%d aligned (expected %s);%s%s", verdict, aligned, n, want, line, bad
            }' "$dir/wrap.tsv" "$rep")
        printf '   %-9s %s\n' "$alg" "$out"
        case "$out" in OK*) ;; *) fail=1 ;; esac
    done
    rm -f "$dir"/*.NEF
done < "$CASES"

echo "realdata: $ran case(s) run, $skipped skipped; per-frame results in $RESULTS"
if [ $fail -ne 0 ]; then echo "realdata: FAILED" >&2; exit 1; fi
if [ $ran -eq 0 ]; then exit $SKIP; fi
echo "realdata: OK"
