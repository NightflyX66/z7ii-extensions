#!/bin/bash
# SPDX-License-Identifier: MIT
# Output handling of the command line tool: files already on disk survive a failed, refused or
# temporary output, and a report that cannot be written gives a non-zero exit status.
#
# usage: tests/cli_outputs.sh path/to/z7ii-pixelshift [small|merge|synth]   (default: all three)
# env:   Z7PS_TEMPLATE (packed Z 7II NEF); without it only "small" does anything
set -u
BIN=${1:?usage: cli_outputs.sh BIN [small|merge|synth]}
PART=${2:-all}
NEF=${Z7PS_TEMPLATE:-$HOME/z7ii-refs/samples-rpu/Z72_0031.NEF}
W=$(mktemp -d "${TMPDIR:-/tmp}/z7ps_out.XXXXXX") || exit 1
trap 'rm -rf "$W"' EXIT
bad=0
check() {  # name, got, want
    if [ "$2" = "$3" ]; then echo "  ok   $1"; else echo "  FAIL $1: got '$2', want '$3'"; bad=1; fi
}
status() { "$BIN" "$@" > "$W/log" 2>&1; echo $?; }
# Every file is cut at 1 MB (EFBIG): a write error in the middle of the output.
limited() { ( trap '' XFSZ; ulimit -f "${LIMIT:-2048}"; "$BIN" "$@" > "$W/log" 2>&1; echo $? ); }
small=(--small --frames 4 --algorithms fast --quiet)
old="earlier file"
part() { [ "$PART" = all ] || [ "$PART" = "$1" ]; }
raw=1
if "$BIN" wrap --output "$W" 2>&1 | grep -q "needs a build with LibRaw"; then raw=0; fi

if part small; then

# bench: a DNG kept by an earlier run is not the temporary one
mkdir "$W/bench"
printf '%s' "$old" > "$W/bench/bench_fast.dng"
check "bench without --keep" "$(status bench "${small[@]}" --output-dir "$W/bench")" 0
check "bench leaves the earlier DNG" "$(cat "$W/bench/bench_fast.dng")" "$old"
check "bench deletes its own DNG" "$(ls "$W/bench")" "bench_fast.dng"
check "bench --keep, failed write" "$(limited bench "${small[@]}" --output-dir "$W/bench" --keep)" 1
check "failed bench --keep leaves the earlier DNG" "$(cat "$W/bench/bench_fast.dng")" "$old"
check "failed bench --keep leaves no temporary" "$(ls "$W/bench")" "bench_fast.dng"
check "bench --keep" "$(status bench "${small[@]}" --output-dir "$W/bench" --keep)" 0
check "bench --keep replaces the DNG" "$(head -c 2 "$W/bench/bench_fast.dng")" "II"

# reports
for opt in json csv; do
    check "eval --$opt to a missing directory" "$(status eval "${small[@]}" --$opt "$W/none/r")" 1
    check "bench --$opt to a missing directory" "$(status bench "${small[@]}" --$opt "$W/none/r")" 1
    check "eval --$opt" "$(status eval "${small[@]}" --$opt "$W/r.$opt")" 0
    check "eval --$opt wrote the report" "$([ -s "$W/r.$opt" ] && echo yes)" yes
done
printf '%s' "$old" > "$W/r.json"
check "eval --json, failed write" "$(LIMIT=0 limited eval "${small[@]}" --json "$W/r.json")" 1
check "failed eval --json leaves the earlier report" "$(cat "$W/r.json")" "$old"
check "two spellings of a new file" "$(status eval "${small[@]}" --json "$W/new" --csv "$W/./new")" 2
check "one file for two reports" "$(status eval "${small[@]}" --json "$W/x" --csv "$W/x")" 2
mkdir "$W/target"
ln -s target/real "$W/link"
check "output through a link to a new file" "$(status eval "${small[@]}" --csv "$W/link")" 0
check "the link is followed" "$([ -L "$W/link" ] && [ -s "$W/target/real" ] && echo yes)" yes
"$BIN" eval "${small[@]}" --csv /dev/stdout > "$W/redirected" 2>/dev/null
check "/dev/stdout sent to a file" "$(grep -c '^fast,ok' "$W/redirected")" 1
long=$(printf 'n%.0s' $(seq 250))
check "a 250 character name" "$(status eval "${small[@]}" --csv "$W/$long")" 0
mkdir "$W/ro"; printf '%s' "$old" > "$W/ro/r"; chmod 555 "$W/ro"
check "existing file in a read-only directory" "$(status eval "${small[@]}" --csv "$W/ro/r")" 0
chmod 755 "$W/ro"
check "eval --outdir, failed write" "$(limited eval "${small[@]}" --outdir "$W/images")" 1
fi

if [ ! -f "$NEF" ]; then
    echo "  skip merge and synth checks: $NEF not found"
fi

if part merge && [ -f "$NEF" ]; then
    in=()
    for i in 0 1 2 3; do
        ln -s "$NEF" "$W/F$i.NEF"
        in+=("$W/F$i.NEF")
    done
    # the file at risk is a private copy, never the sample
    rm "$W/F3.NEF"
    cp -c "$NEF" "$W/F3.NEF" 2>/dev/null || cp "$NEF" "$W/F3.NEF"
    chmod u+w "$W/F3.NEF"
    ln "$W/F3.NEF" "$W/hardlink.dng"
    before=$(cksum < "$W/F3.NEF")
    args=(--algorithm fast --quiet --files "${in[@]}")
    for opt in output mask tiff preview align-report bench-json bench-csv; do
        extra=(--null-output)
        [ $opt = output ] && extra=()
        check "merge --$opt onto an input" \
            "$(status merge "--$opt" "$W/F3.NEF" ${extra[@]+"${extra[@]}"} "${args[@]}")" 2
    done
    check "merge onto a hard link of an input" "$(status merge --output "$W/hardlink.dng" "${args[@]}")" 2
    check "synth onto its template" \
        "$(cp -c "$NEF" "$W/SYN_00.NEF" 2>/dev/null || cp "$NEF" "$W/SYN_00.NEF"
           status synth --output "$W" --frames 4 --template "$W/SYN_00.NEF" --quiet)" 2
    check "the input is unchanged" "$(cksum < "$W/F3.NEF")" "$before"
    check "lenscal onto its input" \
        "$(status lenscal --model X --focal 35 --vignetting "$W/F3.NEF" --xml "$W/F3.NEF")" 2
    if [ $raw = 0 ]; then
        echo "  skip wrap: built without LibRaw"
    else
        ln "$W/F3.NEF" "$W/again_00.NEF"
        check "wrap onto its input" "$(status wrap --output "$W" --name again --flip none --order 0,1 \
            "$W/again_00.NEF@0" "$W/F0.NEF@0")" 2
        check "wrap leaves the input" "$(cksum < "$W/F3.NEF")" "$before"
    fi
    printf '%s' "$old" > "$W/out.dng"
    check "merge, failed write" "$(limited merge --output "$W/out.dng" "${args[@]}")" 1
    check "failed merge leaves the earlier DNG" "$(cat "$W/out.dng")" "$old"
    check "failed merge leaves no temporary" "$(ls "$W" | grep -c '\.tmp$')" 0
    for opt in mask tiff preview; do
        check "merge, --$opt not written" \
            "$(status merge --null-output --$opt "$W/none/p" "${args[@]}")" 1
        printf '%s' "$old" > "$W/image"
        check "merge, --$opt fails half way" "$(limited merge --null-output --$opt "$W/image" "${args[@]}")" 1
        check "failed --$opt leaves the earlier file" "$(cat "$W/image")" "$old"
    done
    rm -f "$W/pipe"; mkfifo "$W/pipe"
    head -c 2 "$W/pipe" > "$W/magic" &
    reader=$!
    status merge --output "$W/pipe" "${args[@]}" > /dev/null
    kill $reader 2>/dev/null   # still waiting if the merge never opened the pipe
    wait $reader 2>/dev/null
    check "merge into a pipe" "$(cat "$W/magic")" "II"
    check "the pipe is still there" "$([ -p "$W/pipe" ] && echo yes)" yes
fi

if part synth && [ -f "$NEF" ]; then
    # synthetic NEFs: their own metadata, earlier files kept, nothing left by an interruption
    mkdir "$W/chart" "$W/image_scene" "$W/kept" "$W/nefs" "$W/stopped"
    printf '%s' "$old" > "$W/kept/SYN_00.NEF"
    printf '%s' "$old" > "$W/nefs/SYN_00.NEF"
    "$BIN" synth --output "$W/chart" --frames 4 --iso 400 --quiet > "$W/log1" 2>&1 &
    one=$!
    [ $raw = 0 ] || "$BIN" synth --output "$W/image_scene" --frames 4 --iso 200 --scene image \
        --image "$NEF" --quiet > "$W/log2" 2>&1 &
    two=$!
    wait $one $two
    if command -v exiftool > /dev/null; then
        tags() { exiftool -s3 -ExifIFD:ISO -Nikon:WB_RBLevels "$1" | tr '\n' ' '; }
        check "synth chart: ISO and white balance" "$(tags "$W/chart/SYN_03.NEF")" "400 2 1.5 1 1 "
        [ $raw = 0 ] || check "synth image: ISO and white balance" "$(tags "$W/image_scene/SYN_03.NEF")" \
            "200 $(exiftool -s3 -Nikon:WB_RBLevels "$NEF") "
    else
        echo "  skip metadata checks: exiftool not found"
    fi
    rm -rf "$W/chart" "$W/image_scene"
    check "synth, failed write" "$(limited synth --output "$W/kept" --frames 4 --quiet)" 1
    check "failed synth leaves the earlier NEF" "$(cat "$W/kept/SYN_00.NEF")" "$old"
    check "bench --nef-dir" \
        "$(status bench --full --frames 4 --algorithms fast --quiet --nef-dir "$W/nefs")" 0
    check "bench --nef-dir leaves the earlier NEF" "$(cat "$W/nefs/SYN_00.NEF")" "$old"
    check "bench --nef-dir deletes its own NEFs" "$(ls "$W/nefs")" "SYN_00.NEF"
    "$BIN" bench --full --frames 4 --algorithms fast --quiet --nef-dir "$W/stopped" > "$W/log" 2>&1 &
    victim=$!
    for _ in $(seq 600); do
        ls "$W/stopped" | grep -q '_01\.NEF$' && break
        kill -0 $victim 2>/dev/null || break
        sleep 0.1
    done
    kill -TERM $victim 2>/dev/null
    wait $victim 2>/dev/null
    check "interrupted bench --nef-dir exit status" "$?" 143
    check "interrupted bench --nef-dir leaves nothing" "$(ls "$W/stopped")" ""
fi
[ $bad = 0 ] && echo "cli_outputs: OK" || echo "cli_outputs: FAILED"
exit $bad
