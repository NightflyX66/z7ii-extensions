#!/usr/bin/env bash
# Host harness for the camera glue (extensions/plugins/pixel_merge/advanced.h).
# Builds output.c + advanced.h + SDK nef_file.c on the host with every firmware call
# (CALL/Z72_CARD_CALL/WORD) routed to host stubs, then:
#   1. compares adv_read_rows (forward, overlapping, edge and random requests) with the
#      desktop nef_io reader on one NEF;
#   2. runs merge_write_image(MERGE_DNG_FAST/ADAPTIVE) with every frame mapped to that NEF
#      and prints an FNV-1a hash of the DNG pixel data (the header is skipped);
#   3. with COMPARE=1, runs the desktop tool on the same input, hashes its pixel data and
#      compares the lens tags of the two DNG headers (LensMake, LensModel, LensInfo,
#      LensSpecification, OpcodeList3): "lens tags camera == desktop" or a list of differences.
#      Exit 1 if the camera merge fails or the two pixel hashes differ;
#   4. alignment status (ALIGN_CHECK=1, default): frame 0 = NEF, other frames = a synthetic
#      chart frame (another scene, written by `z7ii-pixelshift synth` from NEF if it is packed,
#      else from the desktop default template). With every other frame
#      from the chart nothing aligns: merge_write_image must return MERGE_ALIGN_ERROR (0x112),
#      used=1/N, nothing written. With only the last frame from the chart: status 0 and
#      used=(N-1)/N (the menu then shows "Saved, not all frames aligned"). With COMPARE=1 the
#      desktop tool must exit 3 on the first series and give the same pixel hash on the second.
#      Exit 1 if any of these does not hold.
#   5. robustness checks (ROBUST_CHECK=1, default), each must give its own status before
#      anything is written:
#      - memory pre-flight: HARNESS_POOL_FREE below the smallest arena -> MERGE_MEMORY_ERROR
#        (0x10e) with no file opened ("opens=0"); with a large pool, and (FRAMES=4) with a
#        pool that only fits 8-row bands, the merge must give the same pixel hash as step 2;
#      - mismatched series: the last frame is a copy of NEF with one Exif field changed
#        (exif_patch.py: ISO, exposure time, aperture, focal length, lens) -> MERGE_SERIES_ERROR
#        (0x113), written=0, for fast, adaptive and the legacy DNG;
#      - unreadable frame (missing file) -> MERGE_FILE_ERROR (0x10c), written=0;
#      - advanced output reports ca=4 (MERGE_CA_NOT_USED, plain "Saved" message).
# Usage: run.sh NEF WORKDIR   (WORKDIR is created; nothing is written to the card or repo)
# Env: FRAMES (default 4), HARNESS_POOL_FREE / HARNESS_POOL1_FREE (simulate pool 0 / 1 free bytes),
#      HARNESS_CANCEL_AT (cancel at this percent), HARNESS_HEADER_OUT (save the first written
#      chunk, the DNG header, to this path), ALIGN_CHECK (0 = skip step 4), ROBUST_CHECK
#      (0 = skip step 5), HARNESS_CC / HARNESS_CFLAGS (compiler and flags of the harness,
#      default cc -O2; for example HARNESS_CFLAGS="-O1 -g -fsanitize=address,undefined").
#      "$W/harness dng|tif|jpeg FRAMES NEF" runs the legacy DNG, TIFF or JPEG writer
#      (HARNESS_HEADER_OUT saves its header); "$W/harness ALG FRAMES NEF NEF_1 ..."
#      reads frames 1.. from NEF_1 ... (the last one repeats).
set -eu
NEF="$1"; W="$2"; FRAMES="${FRAMES:-4}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
E="$ROOT/extensions"; T="$ROOT/tools/z7ii_pixelshift"
mkdir -p "$W/pm" "$W/inc"
cp "$E"/plugins/pixel_merge/*.h "$E"/plugins/pixel_merge/output.c "$W/pm/"
ln -sfn "$E/plugins/pixel_merge/core" "$W/pm/core"
cp "$E"/sdk/storage/{card_read,exif_ifd}.h "$W/inc/"; cp "$E/sdk/core/nef_file.c" "$W/"
cp "$HERE/harness.c" "$HERE/harness.h" "$HERE/tailhash.c" "$W/"
python3 - "$W" <<'PY'
import sys
W=sys.argv[1]
def sub(p,a,b):
    s=open(p).read(); assert a in s, (p,a); open(p,'w').write(s.replace(a,b))
sub(W+'/pm/pixel_merge.h','#define WORD(a) (*(volatile z72_u32 *)(a))','#define WORD(a) harness_word(a)')
sub(W+'/pm/pixel_merge.h','#define BYTE(a) (*(volatile unsigned char *)(a))','#define BYTE(a) ((unsigned char)harness_word(a))')
sub(W+'/pm/pixel_merge.h','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(W+'/inc/card_read.h','#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define Z72_CARD_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
sub(W+'/nef_file.c','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))','#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))')
PY
C="$E/plugins/pixel_merge/core"
${HARNESS_CC:-cc} ${HARNESS_CFLAGS:--O2} -w -include "$W/harness.h" -I"$W/inc" -I"$E/sdk/core" -I"$E/sdk/abi" -I"$E/sdk" -I"$T/src" -I"$C" \
   "$W/harness.c" "$W/nef_file.c" "$C/ps_common.c" "$C/ps_align.c" "$C/ps_merge.c" "$C/ps_dng.c" "$C/ps_lens.c" \
   "$T/src/nef_io.c" "$T/src/safe_out.c" -lm -o "$W/harness"
cc -O2 "$W/tailhash.c" -o "$W/tailhash"
"$W/harness" read "$FRAMES" "$NEF"
bad=0
for alg in fast adaptive; do
  cam_line="$(HARNESS_HEADER_OUT="$W/camera_header.bin" "$W/harness" $alg "$FRAMES" "$NEF" 2>/dev/null | grep -E 'status|io:' | tr '\n' ' ')"
  echo "camera  $alg x$FRAMES: $cam_line"
  # HARNESS_CANCEL_AT and the pool settings ask for a merge that does not finish
  if [ -z "${HARNESS_CANCEL_AT:-}${HARNESS_POOL_FREE:-}${HARNESS_POOL1_FREE:-}" ]; then
    case "$cam_line" in *"status=0 "*) ;; *) echo "camera $alg: FAIL (merge failed)"; bad=1 ;; esac
  fi
  [ -n "${HARNESS_HEADER_OUT:-}" ] && cp "$W/camera_header.bin" "$HARNESS_HEADER_OUT"
  if [ "${COMPARE:-0}" = 1 ]; then
    scale=1; [ "$FRAMES" -ge 16 ] && scale=2
    px=$((8256*5504*6*scale*scale))
    rm -f "$W/p.dng"; mkfifo "$W/p.dng"
    "$W/tailhash" "$px" "$W/desktop_header.bin" < "$W/p.dng" > "$W/hash.txt" &
    hash=$!   # waits for ever on the pipe if the merge ends before opening it
    files=(); for _ in $(seq "$FRAMES"); do files+=("$NEF"); done
    "$T/build/z7ii-pixelshift" merge --files "${files[@]}" --algorithm $alg --scale $scale --output "$W/p.dng" --quiet ||
      { echo "desktop $alg: FAIL (merge failed)"; bad=1; kill $hash 2>/dev/null || true; }
    wait
    echo "desktop $alg x$FRAMES: $(cat "$W/hash.txt")"
    cam=$(echo "$cam_line" | sed -n 's/.*pixel_fnv=\([0-9a-f]*\).*/\1/p')
    if [ -n "$cam" ] && grep -q "$cam" "$W/hash.txt"; then echo "pixels camera == desktop"
    else echo "pixels $alg: FAIL (camera '$cam')"; bad=1; fi
    python3 "$HERE/lens_tags.py" "$W/camera_header.bin" "$W/desktop_header.bin"
    rm -f "$W/p.dng"
  fi
done

check() {   # check NAME EXPECTED_GLOB LINE
  case "$3" in $2) echo "$1: OK ($3)" ;; *) echo "$1: FAIL ($3)"; bad=1 ;; esac
}
if [ "${ROBUST_CHECK:-1}" = 1 ]; then
  run() { "$W/harness" "$@" 2>/dev/null | grep -E 'status|io:' | tr '\n' ' ' || true; }
  # A pool smaller than any arena: refused before the first card access.
  for alg in fast adaptive; do
    check "robust $alg x$FRAMES, pool 4 MiB" "status=0x10e *opens=0 reads=0 *" \
      "$(HARNESS_POOL_FREE=0x400000 run $alg "$FRAMES" "$NEF")"
  done
  base=$("$W/harness" adaptive "$FRAMES" "$NEF" 2>/dev/null | sed -n 's/.*pixel_fnv=\([0-9a-f]*\).*/\1/p')
  check "robust adaptive x$FRAMES, pool 1 GiB, hash $base" "status=0 ca=4 used=$FRAMES/$FRAMES *pixel_fnv=$base *" \
    "$(HARNESS_POOL_FREE=0x40000000 run adaptive "$FRAMES" "$NEF")"
  if [ "$FRAMES" = 4 ]; then
    # 10 MiB: below the smallest adaptive x4 arena (8-row bands) plus glue and the 2 MiB
    # reserve, refused before any read. 12 MiB: passes the pre-flight and merges with
    # 8-row bands, same pixels.
    check "robust adaptive x4, pool 10 MiB" "status=0x10e *opens=0 reads=0 *" \
      "$(HARNESS_POOL_FREE=0xa00000 run adaptive 4 "$NEF")"
    check "robust adaptive x4, pool 12 MiB" "status=0 ca=4 used=4/4 *pixel_fnv=$base band_rows=8 *" \
      "$(HARNESS_POOL_FREE=0xc00000 run adaptive 4 "$NEF")"
    # Pools as measured in the emulated camera (EMULATION_Z7II.md, "Memory pools"): pool 0
    # has 15,993,336 free bytes with a 320-byte probe module, so about 9,373,000 once the
    # full module (6,619,848 bytes of image and BSS) is loaded: below the smallest arena.
    # Pool 1 (22,233,024 bytes) takes it with 16-row bands, same pixels.
    check "robust adaptive x4, pool 0 9.37 MB only" "status=0x10e *opens=0 reads=0 *" \
      "$(HARNESS_POOL_FREE=9373000 run adaptive 4 "$NEF")"
    check "robust adaptive x4, pool 0 9.37 MB + pool 1 22.2 MB" "status=0 ca=4 used=4/4 *pixel_fnv=$base band_rows=16 *pool1=1 *" \
      "$(HARNESS_POOL_FREE=9373000 HARNESS_POOL1_FREE=22233024 run adaptive 4 "$NEF")"
  fi
  same=(); for _ in $(seq $((FRAMES - 2))); do same+=("$NEF"); done
  for field in iso exposure aperture focal lens; do
    python3 "$HERE/exif_patch.py" "$NEF" "$W/patched.NEF" $field
    for alg in fast adaptive dng; do
      check "robust $alg x$FRAMES, last frame $field differs" "status=0x113 *written=0 *" \
        "$(run $alg "$FRAMES" "$NEF" "${same[@]}" "$W/patched.NEF")"
    done
  done
  rm -f "$W/patched.NEF"
  check "robust adaptive x$FRAMES, missing frame file" "status=0x10c *written=0 *" \
    "$(run adaptive "$FRAMES" "$NEF" "${same[@]}" "$W/missing.NEF")"
fi

[ "${ALIGN_CHECK:-1}" = 1 ] || exit $bad
BIN="$T/build/z7ii-pixelshift"
rm -rf "$W/chart"
# synth needs a packed template: NEF itself, else the desktop default (Z7PS_TEMPLATE)
# and the NEF's ISO, since a series with different ISOs is refused before the alignment
iso=$(exiftool -s3 -ExifIFD:ISO "$NEF")
"$BIN" synth --output "$W/chart" --frames 4 --scene chart --iso "$iso" --template "$NEF" > "$W/synth.log" 2>&1 ||
  "$BIN" synth --output "$W/chart" --frames 4 --scene chart --iso "$iso" >> "$W/synth.log" 2>&1
OTHER="$W/chart/SYN_00.NEF"
# Standard formats: every frame is merged, and used/N leaves out the ones that were not taken at
# their position (placement.h, menu.c "Saved, some frames misplaced").
S="$W/chart/SYN_0"
check "standard dng x4, frames in place" "status=0 *used=4/4 *" \
  "$("$W/harness" dng 4 "${S}0.NEF" "${S}1.NEF" "${S}2.NEF" "${S}3.NEF" 2>/dev/null | grep status || true)"
check "standard dng x4, two frames exchanged" "status=0 *used=2/4 *" \
  "$("$W/harness" dng 4 "${S}0.NEF" "${S}3.NEF" "${S}2.NEF" "${S}1.NEF" 2>/dev/null | grep status || true)"
rm -f "$W/chart"/SYN_0[123].NEF
partial=(); for _ in $(seq $((FRAMES - 2))); do partial+=("$NEF"); done; partial+=("$OTHER")
for alg in fast adaptive; do
  line=$("$W/harness" $alg "$FRAMES" "$NEF" "$OTHER" 2>/dev/null | grep status || true)
  case "$line" in
    "status=0x112 "*" used=1/$FRAMES "*"written=0 "*) verdict=OK ;;
    *) verdict=FAIL; bad=1 ;;
  esac
  echo "align check $alg x$FRAMES, none aligned: $verdict ($line)"
  line=$("$W/harness" $alg "$FRAMES" "$NEF" "${partial[@]}" 2>/dev/null | grep status || true)
  case "$line" in
    "status=0 "*" used=$((FRAMES - 1))/$FRAMES "*) verdict=OK ;;
    *) verdict=FAIL; bad=1 ;;
  esac
  echo "align check $alg x$FRAMES, last frame not aligned: $verdict ($line)"
  if [ "${COMPARE:-0}" = 1 ]; then
    files=("$NEF"); for _ in $(seq $((FRAMES - 1))); do files+=("$OTHER"); done
    rc=0; "$BIN" merge --files "${files[@]}" --algorithm $alg --null-output --quiet 2>/dev/null || rc=$?
    [ $rc = 3 ] && verdict=OK || { verdict=FAIL; bad=1; }
    echo "align check desktop $alg, none aligned: exit $rc ($verdict)"
    scale=1; [ "$FRAMES" -ge 16 ] && scale=2
    px=$((8256*5504*6*scale*scale))
    rm -f "$W/p.dng"; mkfifo "$W/p.dng"
    "$W/tailhash" "$px" "$W/desktop_header.bin" < "$W/p.dng" > "$W/hash.txt" &
    hash=$!
    "$BIN" merge --files "$NEF" "${partial[@]}" --algorithm $alg --scale $scale --output "$W/p.dng" --quiet 2>/dev/null ||
      kill $hash 2>/dev/null || true
    wait
    cam=$(echo "$line" | sed -n 's/.*pixel_fnv=\([0-9a-f]*\).*/\1/p')
    grep -q "$cam" "$W/hash.txt" && verdict=OK || { verdict=FAIL; bad=1; }
    echo "align check desktop $alg, last frame not aligned: $(cat "$W/hash.txt") vs camera $cam ($verdict)"
    rm -f "$W/p.dng"
  fi
done
rm -rf "$W/chart"
exit $bad
