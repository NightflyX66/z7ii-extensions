#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# End-to-end boot test of the module in the qemu-expeed `z7ii` machine (opt-in, slow).
#
# Boots the emulated Z 7II with the released 1.70-r5 host, rebuilt byte for byte from the
# owner's own stock members (r5_members.py), and a memory card image per scenario: the
# module, no card, a card without the module, damaged and wrong-version modules, the
# module on SD (not readable in the emulator yet). Each boot must reach live view, the host's loader must end with the
# expected status, and the key script must open Photo Shooting Menu > Pixel shift shooting
# when the module is loaded. With MERGE=1 a tagged synthetic 4-frame series goes on the
# card, the in-camera merge runs "DNG advanced: adaptive", and the DNG's pixels must equal
# the desktop tool's.
#
# Nothing is flashed or sent to a camera; the firmware never leaves WORK. The stock members
# come from the owner's own Z7_2_0170.bin (qemu-expeed: unpack_fw_update.py --model z7ii).
#
# usage: boot_test.sh WORK
# env (required): QEMU_EXPEED  qemu-expeed checkout, branch z7ii (read only; copied to WORK)
#                 QEMU         its qemu-system-arm with the z7ii machine
#                 STOCK_MASTER STOCK_SLAVE  eg1840_mas_01700 and eg1840_sla_01700
#                 SCENE_NEF    a Z 7II NEF for the sensor model (raw.pixls.us Z72_0027.NEF, CC0)
# env (optional): BOOTS (repeated module boots, default 20), CALL_AT (power-on, virtual s,
#                 default 4; see the README for why not 10), MERGE=1 with DESKTOP (the
#                 z7ii-pixelshift binary) and TEMPLATE (raw.pixls.us Z72_0031.NEF, CC0),
#                 JOBS (parallel boots, default 3), KEEP=1 (keep card images).
# Needs: python3 with rawpy (qemu-expeed's scripts/fe_raw.py), Homebrew llvm (module build),
#        dosfstools (mkfs.vfat), mtools, exiftool.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../../.." && pwd)"
WORK="${1:?usage: boot_test.sh WORK}"
for v in QEMU_EXPEED QEMU STOCK_MASTER STOCK_SLAVE SCENE_NEF; do
    [ -n "${!v:-}" ] && [ -e "${!v}" ] || { echo "boot_test: skipped, $v is not set or missing"; exit 77; }
done
BOOTS="${BOOTS:-20}"; CALL_AT="${CALL_AT:-4}"; JOBS="${JOBS:-3}"
for tool in python3 mkfs.vfat mcopy mdir exiftool; do
    command -v "$tool" >/dev/null || { echo "boot_test: $tool missing (brew install dosfstools mtools exiftool)"; exit 77; }
done
# qemu-expeed's scene script (scripts/fe_raw.py) imports rawpy: without
# them every boot fails before the loader runs, so report that instead of 25 loader failures.
python3 -c 'import rawpy' 2>/dev/null ||
    { echo "boot_test: skipped, python3 lacks rawpy (needed by qemu-expeed's scripts/fe_raw.py; use its virtualenv first on PATH)"; exit 77; }
LLVM="$(brew --prefix llvm 2>/dev/null || true)/bin"
[ -x "$LLVM/llvm-objcopy" ] && export PATH="$LLVM:$PATH"
export MTOOLS_SKIP_CHECK=1
mkdir -p "$WORK"
WORK="$(cd "$WORK" && pwd)"
CHECK="python3 $HERE/boot_check.py"
PART=$((8192 * 512))   # make_sd_image.py: FAT32 partition at sector 8192

# 1. host members and a private copy of qemu-expeed (its out/ and the firmware stay out of the repo)
[ -d "$WORK/r5" ] || python3 "$HERE/r5_members.py" --master "$STOCK_MASTER" --slave "$STOCK_SLAVE" --output "$WORK/r5"
if [ ! -d "$WORK/qe" ]; then
    mkdir -p "$WORK/qe"
    (cd "$QEMU_EXPEED" && tar -cf - --exclude ./out --exclude ./external --exclude ./.git .) | tar -xf - -C "$WORK/qe"
    mkdir -p "$WORK/qe/out"
    ln -s "$WORK/r5/master.bin" "$WORK/qe/out/eg1840_mas_01700"
    ln -s "$WORK/r5/slave.bin" "$WORK/qe/out/eg1840_sla_01700"
    if [ -f "$QEMU_EXPEED/out/default_settings_store_z7ii.bin" ]; then
        cp "$QEMU_EXPEED/out/default_settings_store_z7ii.bin" "$WORK/qe/out/"
    else
        (cd "$WORK/qe" && QEMU="$QEMU" MODEL=z7ii NEF="$SCENE_NEF" scripts/emu/default_settings.sh >/dev/null)
    fi
fi
# The scene cache that run_emulator.sh makes on first use (out/scene_<NEF>.bin): made once here,
# so that the parallel boots below do not race on its temporary file.
SCENE_BIN="$WORK/qe/out/scene_$(basename "$SCENE_NEF" .NEF).bin"
if [ ! -f "$SCENE_BIN" ]; then
    (cd "$WORK/qe" && python3 scripts/fe_raw.py --scene "$SCENE_NEF" "$SCENE_BIN.tmp" >/dev/null) &&
        mv "$SCENE_BIN.tmp" "$SCENE_BIN"
fi
HOLD=0
grep -q -- '--hold-shot' "$WORK/qe/scripts/emu/drive_poweron.py" && HOLD=1

# 2. modules and card images
if [ ! -f "$WORK/mod/Z72APP.BIN" ]; then
    rm -rf "$WORK/mod"
    python3 "$ROOT/extensions/build_modules.py" --output "$WORK/mod/Z72APP.BIN" --slave-output "$WORK/mod/Z72SLV.BIN" >/dev/null
    $CHECK variants "$WORK/mod/Z72APP.BIN" "$WORK/variants" >/dev/null
    printf '#include "z72.h"\nz72_u32 z72_main(const struct z72_api *api) { (void)api; return 1; }\n' > "$WORK/fail_main.c"
    (cd "$ROOT/extensions" && python3 -c "
import sys; from pathlib import Path; from tools import module
image, _ = module.build(Path(sys.argv[1]), sdk_dir=Path('sdk'), include_dirs=(Path('sdk/abi'),))
open(sys.argv[2], 'wb').write(image)" "$WORK/fail_main.c" "$WORK/variants/module_fails.BIN")
fi
mkdir -p "$WORK/cards"
card() {   # card NAME SIZE_MB [SRC:DEST ...]
    local img="$WORK/cards/$1.img" size="$2"; shift 2
    [ -f "$img" ] && return
    python3 "$WORK/qe/scripts/emu/make_sd_image.py" --size-mb "$size" "$img.tmp" >/dev/null
    for pair in "$@"; do mcopy -i "$img.tmp@@$PART" -s "${pair%%:*}" "::/${pair#*:}"; done
    mv "$img.tmp" "$img"
}
card empty 256
card mod 256 "$WORK/mod/Z72APP.BIN:Z72APP.BIN"
card mod_slv 256 "$WORK/mod/Z72APP.BIN:Z72APP.BIN" "$WORK/mod/Z72SLV.BIN:Z72SLV.BIN"
for v in "$WORK"/variants/*.BIN; do card "v_$(basename "$v" .BIN)" 256 "$v:Z72APP.BIN"; done

# 3. scenarios: name | expected loader status | XQD card | SD card | power-on time
SCEN="$WORK/scenarios.txt"
{
    for i in $(seq 1 "$BOOTS"); do
        # power-on spread over [2, 9.5] s: the host's polling window ends about 10 s after it starts
        t=$(python3 -c "import sys; n=int(sys.argv[2]); print(f'{2+7.5*(int(sys.argv[1])-1)/max(n-1,1):.2f}')" "$i" "$BOOTS")
        echo "boot_$i|LOADED|mod||$t"
    done
    echo "default_power_on_10s|NO_CARD|mod||10"
    echo "no_card|NO_CARD|||$CALL_AT"
    echo "card_without_module|NO_FILE|empty||$CALL_AT"
    echo "module_and_slave_module|LOADED|mod_slv||$CALL_AT"
    for v in truncated_half:BAD_HEADER truncated_header:BAD_SIZE truncated_tail4:BAD_HEADER zero_length:BAD_SIZE \
             garbage:BAD_HEADER bitflip_image:BAD_CRC bitflip_reloc:BAD_CRC wrong_abi:BAD_HEADER \
             wrong_target:BAD_HEADER bss_too_large:BAD_HEADER oversize:BAD_SIZE bad_reloc_crc_ok:BAD_RELOC \
             bad_entry:BAD_HEADER module_fails:MODULE_FAILED; do
        echo "${v%%:*}|${v#*:}|v_${v%%:*}||$CALL_AT"
    done
    # qemu-expeed's SD slot (Z6II_SD) is not readable by the 1.70 firmware yet ("Cannot access
    # this memory card"), so the host finds no card there: NO_CARD, and the live view shows
    # the card warning (not compared).
    echo "sd_only_module|NO_CARD||mod|$CALL_AT"
} > "$SCEN"

# The keys open Photo Shooting Menu > Pixel shift shooting, times relative to the power-on.
PS_KEYS="m@10,left@11,down@12,right@13"
for i in 0 1 2 3 4 5 6 7 8; do PS_KEYS="$PS_KEYS,up@$(python3 -c "print(13.5+$i*0.5)")"; done
PS_KEYS="$PS_KEYS,right@18.5"

boot() {   # boot NAME XQD SD T EXTRA_KEYS SETTLE [drive_poweron args...]
    local name="$1" xqd="$2" sd="$3" t="$4" extra="$5" settle="$6"; shift 6
    local out="$WORK/runs/$name"
    rm -rf "$out"; mkdir -p "$out"
    local keys
    keys=$(python3 -c "import sys; t=float(sys.argv[2]); print(','.join(f'{k}@{float(s)+t:g}' for k, s in (x.split('@') for x in sys.argv[1].split(',') if x)))" "$PS_KEYS${extra:+,$extra}" "$t")
    local hold=()
    [ "$HOLD" = 1 ] && hold=(--hold-shot "$(python3 -c "print($t+9.5)"):$out/lv.png")
    (
        cd "$WORK/qe"
        export QEMU MODEL=z7ii NEF="$SCENE_NEF" HANDOVER="$settle" Z6II_KEYS="$keys"
        if [ -n "$xqd" ]; then cp -c "$WORK/cards/$xqd.img" "$out/card.img" 2>/dev/null || cp "$WORK/cards/$xqd.img" "$out/card.img"; export CARD=1
        else export CARD=0; fi
        if [ -n "$sd" ]; then cp "$WORK/cards/$sd.img" "$out/sd.img"; export Z6II_SD="$out/sd.img"; fi
        scripts/emu/run_emulator.sh none "$out" --call-at "$t" --end-shot "$out/end.png" \
            --end-dump "0xb18aedb8:8:$out/anchor.bin" --end-dump "0xb2c00000:0x200000:$out/heap.bin" \
            ${hold[@]+"${hold[@]}"} "$@" 2> "$out/stderr.txt"
    ) > "$out/driver.txt" 2>&1 || echo "driver exit $?" >> "$out/driver.txt"
    $CHECK loader "$out/anchor.bin" "$out/heap.bin" 0xb2c00000 > "$out/loader.txt" 2>&1 || true
    rm -f "$out/flash.img" "$out/flash_sla.img" "$out/heap.bin"
    [ "${KEEP:-0}" = 1 ] || rm -f "$out/card.img" "$out/sd.img"
}

# 4. run the boots (each about 2 to 7 min of wall time) and check them
mkdir -p "$WORK/runs"
while IFS='|' read -r name _ xqd sd t; do
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 2; done
    boot "$name" "$xqd" "$sd" "$t" "" 16 &
done < "$SCEN"
wait

fail=0
REF_MENU=""; REF_PLAIN=""; REF_LV=""
while IFS='|' read -r name want _ _ _; do
    got=$(sed -n 's/^status=\([A-Z_]*\).*/\1/p' "$WORK/runs/$name/loader.txt")
    [ "$want" = LOADED ] && [ -z "$REF_MENU" ] && [ "$got" = LOADED ] && REF_MENU="$WORK/runs/$name/end.png"
    [ "$name" = card_without_module ] && REF_PLAIN="$WORK/runs/$name/end.png" && REF_LV="$WORK/runs/$name/lv.png"
done < "$SCEN"
while IFS='|' read -r name want _ sd _; do
    r="$WORK/runs/$name"
    got=$(sed -n 's/^status=\([A-Z_]*\).*/\1/p' "$r/loader.txt")
    ok=1; note="loader $got"
    [ "$got" = "$want" ] || { ok=0; note="$note, want $want"; }
    ref="$REF_PLAIN"; [ "$want" = LOADED ] && ref="$REF_MENU"
    if [ -f "$r/end.png" ] && [ -n "$ref" ]; then
        $CHECK pngdiff "$ref" "$r/end.png" | grep -q ' same$' && note="$note, menu ok" || { ok=0; note="$note, menu differs"; }
    else ok=0; note="$note, no panel"; fi
    if [ "$HOLD" = 1 ] && [ -f "$REF_LV" ] && [ -z "$sd" ]; then
        $CHECK pngdiff "$REF_LV" "$r/lv.png" 2>/dev/null | grep -q ' same$' && note="$note, live view ok" ||
            { ok=0; note="$note, live view differs"; }
    fi
    printf '%-26s %s %s\n' "$name" "$([ $ok = 1 ] && echo PASS || echo FAIL)" "$note"
    [ $ok = 1 ] || fail=1
done < "$SCEN" | tee "$WORK/summary.txt"
# the verdict column only: a loader status such as MODULE_FAILED is not a failure
awk '$2 == "FAIL" { f = 1 } END { exit !f }' "$WORK/summary.txt" && fail=1

# 5. optional: in-camera merge of a tagged synthetic 4-frame series against the desktop tool
if [ "${MERGE:-0}" = 1 ]; then
    : "${DESKTOP:?MERGE=1 needs DESKTOP}" "${TEMPLATE:?MERGE=1 needs TEMPLATE}"
    S="$WORK/series"
    if [ ! -f "$S/DCIM/100NZ7_2/DSC_0004.NEF" ]; then
        rm -rf "$S"; mkdir -p "$S/DCIM/100NZ7_2"
        "$DESKTOP" synth --output "$S/synth" --frames 4 --scene chart --template "$TEMPLATE" --seed 7 >/dev/null
        for i in 0 1 2 3; do mv "$S/synth/SYN_0$i.NEF" "$S/DCIM/100NZ7_2/DSC_000$((i + 1)).NEF"; done
        rm -rf "$S/synth"
        "$HERE/build_series_tag.sh" "$WORK/bin"
        "$WORK/bin/series_tag" 0x00123457 4 "$S"/DCIM/100NZ7_2/DSC_000{1,2,3,4}.NEF
    fi
    "$DESKTOP" merge --files "$S"/DCIM/100NZ7_2/DSC_000{1,2,3,4}.NEF --algorithm adaptive \
        --output "$WORK/desktop.dng" --quiet
    card series 1024 "$S/DCIM:DCIM" "$WORK/mod/Z72APP.BIN:Z72APP.BIN"
    before=$(cd "$S/DCIM/100NZ7_2" && shasum -a 256 DSC_000?.NEF)
    # In-camera merge, the series (OK), five rows down to "DNG advanced: adaptive", OK.
    MERGE_KEYS="up@19.5,right@20.5,ret@24,down@26,down@26.5,down@27,down@27.5,down@28,ret@30"
    KEEP=1 boot merge series "" "$CALL_AT" "$MERGE_KEYS" "${MERGE_SETTLE:-900}"
    rm -rf "$WORK/merge_out"; mkdir -p "$WORK/merge_out"
    mcopy -i "$WORK/runs/merge/card.img@@$PART" -s ::/Synthesis "$WORK/merge_out/" 2>/dev/null || true
    mcopy -i "$WORK/runs/merge/card.img@@$PART" -s ::/DCIM "$WORK/merge_out/" 2>/dev/null || true
    after=$(cd "$WORK/merge_out/DCIM/100NZ7_2" 2>/dev/null && shasum -a 256 DSC_000?.NEF)
    if [ "$before" = "$after" ]; then echo "merge PASS: series NEFs unchanged"
    else echo "merge FAIL: series NEFs changed or missing"; fail=1; fi
    if ls "$WORK"/merge_out/Synthesis/*.TMP >/dev/null 2>&1; then
        echo "merge FAIL: temporary file left in Synthesis"; fail=1; fi
    dng=$(ls "$WORK"/merge_out/Synthesis/PS*.DNG 2>/dev/null | head -1)
    if [ -z "$dng" ]; then
        echo "merge FAIL: no DNG on the card (panel: $WORK/runs/merge/end.png)"; fail=1
    else
        a=$($CHECK dngpix "$dng" | sed 's/.*sha256=//'); b=$($CHECK dngpix "$WORK/desktop.dng" | sed 's/.*sha256=//')
        if [ "$a" = "$b" ]; then echo "merge PASS: camera DNG pixels == desktop ($a)"
        else echo "merge FAIL: camera $a, desktop $b"; fail=1; fi
    fi
    [ "${KEEP:-0}" = 1 ] || rm -rf "$WORK/runs/merge/card.img" "$WORK/merge_out"
fi
exit $fail
