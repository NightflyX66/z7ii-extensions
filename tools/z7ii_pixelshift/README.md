# z7ii-pixelshift

Desktop tool for the Nikon Z 7II pixel-shift and multi-frame super-resolution merge. It runs
the same merge sources as the camera module (`extensions/plugins/pixel_merge/core/`), plus
two desktop-only modes used for comparison:

- `legacy`: the in-camera merge of v0.42.0, which applies the shift it measures; the current
  module uses the planned positions;
- `reference`: a float implementation of the published method.

With it you can merge real NEF bursts into DNG, make synthetic bursts with known ground
truth, measure quality, and profile every stage.

The design is in `docs/advanced-pixel-shift/DESIGN.md`. The desktop benchmark report
(`RESULTS.md`) and its raw data are in the original [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38/files).

## Supported camera: Nikon Z 7II only

Every input NEF must come from a **Nikon Z 7II** (Exif Model `NIKON Z 7_2`); the reader
refuses any other body with an error that names the camera. The one exception is lens
calibration (`lenscal`), which also reads raws of other full-frame bodies through LibRaw
(below); nothing else in the tool accepts them. Settings it reads:

| Z 7II setting | Supported | NEF as read |
|---|---|---|
| Image area | FX (36x24) only | raw 8288 x 5520, image 8256 x 5504 (exactly 3:2) at left 16, top 8 (MakerNote 0x45) |
| NEF (RAW) bit depth | 14-bit only | white 16383; black from MakerNote 0x3d (1008 per channel on the Z 7II) |
| NEF (RAW) compression | Lossless compressed, Uncompressed | MakerNote 0x93 = 3 (lossless, 0x96 version 0x3046) or 10 (packed 14-bit) |
| CFA | RGGB | IFD 0x828e = 0 1 1 2 |

DX, 1:1, 5:4 and 16:9 image areas, 12-bit files and the lossy "Compressed" setting are
refused. The Z 7II has no High Efficiency RAW modes. The DNG output names the body
(Make `NIKON CORPORATION`, Model `NIKON Z 7_2`, UniqueCameraModel `Nikon Z 7II`) and uses
the Z 7II D65 ColorMatrix1 of LibRaw's `adobe_coeff` table (`13705 -6004 -1400 -5464 13568
2062 -940 1706 7618` / 10000; LibRaw's Nikon `"Z 7"` entry, which it applies to the Z 7II);
`test_nef_io` checks it against LibRaw's `cam_xyz` for the sample files. The camera-side
code needs no model check of its own: it only runs in the Z 7II C 1.70 module, and its NEF
reader (`extensions/sdk/core/nef_file.c`) accepts only the 8288 x 5520 14-bit layout.

## Build

Requirements: CMake 3.20 or later, a C11 compiler (Apple clang or upstream clang), and
optionally LibRaw (`pkg-config libraw`). LibRaw is used only to decode a real NEF as a
synthetic scene and for the cross-checks in the tests.

```sh
cmake -S tools/z7ii_pixelshift -B tools/z7ii_pixelshift/build -G Ninja
ninja -C tools/z7ii_pixelshift/build
ctest --test-dir tools/z7ii_pixelshift/build --output-on-failure
```

On Windows x64, use a MinGW-w64 GCC toolchain with winpthreads, CMake and Ninja.
From the repository root, with MinGW-w64 on PATH:

```powershell
cmake -S tools/z7ii_pixelshift -B tools/z7ii_pixelshift/build -G Ninja -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE
cmake --build tools/z7ii_pixelshift/build --target z7ii-pixelshift
.\tools\z7ii_pixelshift\build\z7ii-pixelshift.exe --help
```

The Windows release ZIP includes the executable, `NOTICE`, and the license files.
It uses the built-in Z 7 II NEF reader. LibRaw-dependent commands such as `wrap`
require a separate build with LibRaw.

The build uses `-Wall -Wextra` and should produce no warnings. The core sources are also
built with `-ffreestanding -fno-builtin -Wconversion`.

The core is checked against the camera rules by `scripts/check_core.sh`. The rules are:
cortex-a9 soft-float build, no float, no runtime divide, no libc calls, no mutable statics,
and no undefined symbols. Run the script after every change in `core/`.

### Camera task stack (`scripts/check_stack.sh`)

The module starts three native tasks with `z72_native_task_start`
(`extensions/sdk/core/native_task.h`), each with an 8192-byte stack: `merge_worker` and
`menu_watcher` (`pixel_merge/job.c`) and `lx_worker` (`lens_exif/service.c`).
`scripts/check_stack.sh` checks their worst case statically:

```sh
tools/z7ii_pixelshift/scripts/check_stack.sh [WORKDIR]   # upstream clang/LLVM as check_core.sh, about 30 s
cmake -S tools/z7ii_pixelshift -B tools/z7ii_pixelshift/build -DZ7PS_STACK=ON   # or as a ctest
```

- Every unit of `extensions/build_modules.py` is built with the module flags of
  `extensions/tools/module.py` plus `-fstack-usage`, and again as optimised LLVM IR.
  `scripts/stack_graph.py` (standard library Python) takes the frame sizes from the `.su`
  files and the call graph from the disassembly (direct calls, tail calls, `__aeabi_*`
  helpers) and the IR (calls through constant firmware addresses, the type of every
  indirect call). Frames that realign the stack for over-aligned locals get the skipped
  bytes added (`-fstack-usage` does not count them).
- Indirect calls must be resolved by the overrides in `check_stack.sh` (the stop/progress
  callbacks of `job.c`, the `ps_core` callbacks of `advanced.h`, and every feature's
  `owns_photo_capture` hook, taken from the sources). A new indirect call on a task path
  fails the check until it is listed.
- Fails on recursion, on a dynamic frame (VLA/alloca), on an unresolved call, and when
  `max(module chain, module chain at a firmware call + FIRMWARE_RESERVE) > 8192 - MARGIN`.
  Firmware calls (file I/O, sleep, ticks) have unknown stack use; each is charged
  `FIRMWARE_RESERVE` (default 2048) bytes, and `MARGIN` (default 1024) is kept for the task
  trampoline, context saves and exceptions. Both are assumptions, not measurements.
- It prints the deepest chain per task, the module stack at every firmware call, the
  indirect-call resolution and the largest frames. `scripts/check_stack_selftest.sh` (run
  first) proves on small fixtures that recursion, a VLA, an unlisted indirect call, an
  over-budget chain and a realigned frame are caught.

Current values (cortex-a9): `merge_worker` 2,160 B of module stack at the deepest card read
(`ps_align` → `psa_frame_pass` → … → `adv_read_rows` → `nx_read_current`), worst 4,208 of
7,168 B allowed; `menu_watcher` 8 B; `lx_worker` 328 B (the power-off poll `lx_stop` is the one
indirect call on its path). The runtime counterpart for the core
is `emu/stack_hwm.sh` below.

The end-to-end test from real NEF files is opt-in, because it writes about 350 MB for a
short time:

```sh
cmake -S tools/z7ii_pixelshift -B tools/z7ii_pixelshift/build -DZ7PS_E2E=ON
ctest --test-dir tools/z7ii_pixelshift/build -R e2e --output-on-failure
# or directly:
tools/z7ii_pixelshift/tests/e2e_small.sh tools/z7ii_pixelshift/build/z7ii-pixelshift
```

### Emulated Cortex-A run (`emu/`)

`emu/run.sh` runs the camera-flag build of the core on an emulated ARM core, bare metal,
with no Nikon firmware, and checks that the output is bit-identical to the desktop build.

```sh
brew install qemu            # about 730 MB installed
tools/z7ii_pixelshift/emu/run.sh [WORKDIR]   # needs upstream clang + ld.lld, like check_core.sh
```

What it does:

- `emu/burst_job.c` builds a small synthetic burst with integer code only (raw 288 x 208,
  active area 256 x 192, half-pixel scene, fixed-seed noise): 4 frames on the 1 px pattern, two of them 0.5 px off the nominal
  position so that alignment has work to do, and 16 frames on the 1 px x half-pixel pattern.
  It runs `ps_job_prepare`, `ps_align` and `ps_merge` for `fast` and `adaptive` (4 frames at
  scale 1, 16 frames at scale 2). It prints FNV-1a hashes of the RGB rows, the mask rows and
  every displacement field, plus the measured and true displacement at the centre.
- Host: the same file linked with `build/libps_core.a`, the desktop build (`-O3`, host CPU).
- Guest: `core/*.c` built with the module flags of `extensions/tools/module.py`
  (`--target=arm-none-eabi -mthumb -mfloat-abi=soft -Os -fPIC -ffreestanding ...`), once with
  `-mcpu=cortex-a9` (main module) and once with `-mcpu=cortex-a7`, plus `emu/start.S`,
  `emu/target.c` and `emu/emu.ld`, linked with `ld.lld` into a flat ELF.
- The images run under `qemu-system-arm -M virt -cpu cortex-a7` (both images) and
  `-M vexpress-a9 -cpu cortex-a9` (the cortex-a9 image; skip with `VEXPRESS=0`). Output and
  exit use Arm semihosting (`SVC 0xAB` in Thumb state). The run uses `-icount shift=0`, so the
  virtual clock moves 1 ns per guest instruction and the Generic Timer (`CNTPCT`/`CNTFRQ`)
  counts executed instructions. The script prints them as instruction counts per case and
  per core stage (`stage kinsn`: the core's `stage_us` profile, where 1 virtual µs is 1000
  instructions). Cortex-A9 has no Generic Timer, so the vexpress run only checks the hashes.

Example with the current core (QEMU 11.1.4; all `HASH` lines bit-identical to the host on
all three runs). The job keeps `ps_params_default`, so the local motion search is off. The
last column is the first version of the core, before the gap fixes G1/G2 of RESULTS.md:

| case | image | align (M insn) | merge (M insn) | merge, first core version |
| --- | --- | ---: | ---: | ---: |
| fast, 4 frames, scale 1, 256 x 192 | cortex-a7 | 16.9 | 46.5 | 45.1 |
| adaptive, 4 frames, scale 1 | cortex-a7 | 37.0 | 122.7 | 119.6 |
| fast, 16 frames, scale 2, 512 x 384 out | cortex-a7 | 77.9 | 514.6 | 506.2 |
| adaptive, 16 frames, scale 2 | cortex-a7 | 177.4 | 881.9 | 797.2 |
| fast, 4 frames, scale 1 | cortex-a9 on virt a7 | 18.2 | 47.3 | 46.3 |
| adaptive, 4 frames, scale 1 | cortex-a9 on virt a7 | 39.8 | 124.7 | 120.8 |
| fast, 16 frames, scale 2 | cortex-a9 on virt a7 | 83.9 | 515.1 | 514.0 |
| adaptive, 16 frames, scale 2 | cortex-a9 on virt a7 | 191.0 | 925.2 | 800.2 |

- `fast` RGB output is unchanged by every core change since the first version; its counts move by
  up to 1.3 % because the band loop it shares is compiled differently.
- The bounded yield interval (RESULTS.md, "Yield and cancel interval") changed no hash; it
  moved the counts by -1.0 % to +1.5 % (before it: align 16.1 / 35.6 / 74.6 / 171.6 M and
  merge 45.2 / 120.0 / 502.5 / 864.2 M on cortex-a7, 17.4 / 37.9 / 80.2 / 182.4 M and
  46.8 / 122.6 / 518.9 / 911.2 M for cortex-a9 on virt a7).
- The clip handling (RESULTS.md, "Clip level") changed no hash: this burst has no clipped
  sample, so only the per-band clip scans and flag tests run. Merge before it: 45.3 / 119.8 /
  510.1 / 864.4 M on cortex-a7 and 46.5 / 122.1 / 517.8 / 904.9 M for cortex-a9 on virt a7
  (+0.9 % to +2.6 %, and -0.5 % to +2.2 %).
- The frame brightness equalisation (RESULTS.md, "Frame brightness") changed no hash: this
  burst has no brightness drift, and with 12 brightness blocks per frame it is below the 32
  the estimate needs, so every gain stays 1 and the merge runs unchanged. The align counts
  grew by the block sums and by streaming each frame to its last row (before: 15.9 / 35.5 /
  73.9 / 170.9 M on cortex-a7, 16.9 / 37.5 / 78.0 / 180.2 M for cortex-a9 on virt a7, +4.3 %
  to +7.7 %). A one-off run with frames 1.. scaled by 0.97–1.03 in `burst_job.c` and the block
  minimum lowered to 4 (not kept) was bit-identical to the host on all three runs with the
  gains applied in both passes; there align took 18.4 / 41.4 / 88.0 / 205.9 M and merge
  49.7 / 126.2 / 537.5 / 906.7 M on cortex-a7 (merge +2.8 % to +6.9 %: the scaling of the
  frame rows).
- The affine fit precision change (RESULTS.md, "Affine fit precision": demeaned fit, slopes
  Q24) changed the `adaptive` RGB and field hashes and no `fast` hash; masks are unchanged
  and the measured centre displacements move by at most 1/256 px. Before it: `adaptive` RGB
  `f9e5924aeea1f91c` / `9b438cabfd945aae`, fields `f4363ca7c5fe963e` / `ee3b3637d9031642`;
  align 37.1 / 178.2 M on cortex-a7 and 39.6 / 189.9 M for cortex-a9 on virt a7 for the
  `adaptive` cases (`fast` 16.9 / 77.8 and 18.2 / 83.8 M); merge counts unchanged.
- Under each case, `run.sh` prints the longest interval between two `hal.yield` calls and
  between two `hal.cancelled` calls. On this small burst they say little (a band is small);
  `emu/yield_gap.sh` measures them on an 8256-px-wide burst (camera-width bands, default 640
  rows, `HEIGHT=5504` for a full frame) with the four camera configurations.
- `adaptive` costs about 9 % more at 16 frames than the first version: the same-site motion
  test of G1. The dark-signal β fit changed the merge counts by at most 0.4 M and the align
  counts by at most 0.1 M.
- `adaptive` arena of this job: `arena_need` / `arena_peak` 2,354,112 / 2,051,520 bytes
  (4 frames) and 2,573,376 / 2,268,416 (16 frames); before the noise-fit points moved to the
  arena, `arena_need` was 2,352,960 and 2,572,224.
- With the local motion search compiled in and enabled, every hash is the same (this burst is
  static, so no tile moves and the search only costs the test of the rejected tiles); the
  `adaptive` merge took 120.6 M (4 frames) and 867.3 M (16 frames) on cortex-a7, and the arena
  need grew by 832 and 704 bytes. The moved-tile path is therefore checked only host-side, by
  `ctest` and the eval matrix.

Host `HASH` lines of the current code (gap fixes, β fit, the cited noise profile and the
demeaned Q24 affine fit in, local search off by default). `fast` RGB is unchanged by all of them; the `adaptive` RGB hashes
changed with the gap fixes and the β fit (before the gap fixes: `2e14643c6cec61db` at 4
frames, `8b97c1ca34586dc6` at 16 frames; after the gap fixes, before the β fit:
`ef170662bde93d51`, `0c784c1e53556208`), the masks and fields did not. The noise profile
(RESULTS.md, "Alignment noise cap") changed the `adaptive` RGB hashes and all four field
hashes: this small burst has only one usable noise bin, so its model takes α from the ISO
fallback, now α = 100/228 instead of 0.5 at ISO 100. Before it: `adaptive` RGB
`a02db22ceae86801` / `d89f48b94c048935`, fields `c03f84306418ea56`, `02f378ffa84b1d69`,
`5ea8a278e102e9fd`, `bd4cc48135c392e0`. The displacement error over a 9 × 9 grid against the
burst's truth is unchanged (0.0295, 0.0326, 0.0295 px) except `fast` 16 frames (0.0234 →
0.0236 px); the measured centre displacements are identical. The cap itself does not act
here (all 9 nodes pass the texture test). The local search did not change any hash on
this burst; with it on, the `adaptive` arena figures were 2352320 / 2051648 and 2571456 /
2268416:

```
HASH fast_f4_s1 ... arena_need=878784 arena_peak=640640 rgb=e0082a6670456fe9 mask=91b53d0c22a8c383 field=61f65f78d667544e
HASH adaptive_f4_s1 ... arena_need=2354112 arena_peak=2051520 rgb=e63ed7fb8f9c270e mask=91b53d0c22a8c383 field=19980237f7a65e47
HASH fast_f16_s2 ... arena_need=1197760 arena_peak=957248 rgb=fe5ed02facef8720 mask=011842d2afcc0383 field=897b47b934224854
HASH adaptive_f16_s2 ... arena_need=2573376 arena_peak=2268416 rgb=70f8ccce779c4cd1 mask=a937d67bb3d07bd3 field=58611df84092dbed
```

The extra `adaptive` merge instructions at 16 frames are the same-site motion test (stage
`robust` 94 M → 171 M instructions on cortex-a7).

The `adaptive` noise-fit points moved from the stack into the `ps_align` arena scratch
(RESULTS.md, "Task stack budget"): every hash is unchanged and `arena_need` grew by 1,152
bytes in every case (`arena_peak` unchanged): 878,784, 2,354,112, 1,197,760 and 2,573,376.

On the bare-metal target every case also prints a `STACK` line (not compared with the host):
the bytes of stack written below the caller of `ps_job_prepare`, `ps_align` and `ps_merge`,
measured by painting 64 KiB under the stack pointer (`emu/start.S`); `emu/yield_gap.sh`
lists them for the camera-width burst. `emu/stack_hwm.sh`
runs `fast` and `adaptive` at scale 1 and 2 with 4, 8, 16 and 32 frames on the cortex-a9
image under `-M vexpress-a9` (`A7=1` adds the cortex-a7 image on `-M virt`, about 4 minutes
for both) and compares each value with the static bound of `scripts/stack_graph.py` on the
same objects; it fails if a measured value is above the bound or a case does not return
`PS_OK`. Current values, the same in all 16 cases: `ps_job_prepare` 32 B, `ps_align`
1,340 B (cortex-a9) / 1,376 B (cortex-a7), `ps_merge` 1,544 B; static bound 32 / 1,376 /
1,544 B. With the noise-fit points still on the stack `ps_align` measured 1,808 B (bound
1,840 B).

These are **instruction counts, not camera timing**. QEMU (TCG) does not model caches,
memory latency, pipeline stalls, the camera's DRAM, card I/O or other firmware tasks, and the
MMU and caches are off in this harness. The cortex-a7 image uses the hardware `udiv`/`sdiv`
that `ps_fixed.h` allows for cores with `__ARM_FEATURE_IDIV`; the cortex-a9 image (the main
module target) uses the shift-subtract divide. The "cortex-a9 on virt a7" rows run cortex-a9 code
on the emulated cortex-a7 to get a count, since the vexpress-a9 run has no timer.

### Module image check (`scripts/module_image/`)

`scripts/module_image/run.sh [WORKDIR]` builds the whole camera module `Z72APP.BIN` with the
upstream manifest (`extensions/build_modules.py`, every feature) and checks it without a
camera or firmware:

- `check_image.py`: the header, CRC-32 and relocation rules of the host loader
  (`host/host.c` `valid_header`, `read_module`, `load`), the 4 MiB file and 12 MiB image + BSS
  limits, the entry (`z72_main`, Thumb) and every word of every registered `z72_feature`
  (zero or a relocated pointer into the module). Eleven corrupted copies (magic, ABI, target,
  alignment, entry, BSS, reserved words, CRC, truncation, size, relocation order) and a planted
  absolute pointer must be refused, so a lax check cannot pass. The layout is compared,
  structure only, with `releases/latest/Z72MAIN.BIN`. `check_image.py --image FILE` checks an
  existing file.
- `boot_labels.c`: loads the image on emulated cores (`qemu-system-arm`, `virt` Cortex-A7 and
  `vexpress-a9` Cortex-A9) exactly as the host loader does, then runs the module's own
  start-up label code (`z72_feature_label_count`, `z72_feature_setup_label`) for every
  feature, all 36 menu languages and every label, as `z72_feature_labels_install` does when
  the module starts. A missing translation (a NULL entry in a label table) would crash the
  camera at module start; here it fails the run. The two cores must print the same tables.
  The only label allowed to be NULL is the host version line of `firmware_info`, which its
  `prepare_hooks` reads from the running host.

```sh
brew install llvm lld qemu
tools/z7ii_pixelshift/scripts/module_image/run.sh        # about 45 s; exit 77 = tools missing
```

The module must be built with upstream LLVM clang, as the top-level README says. Use LLVM 20
(tested with 20.1.8): with it the v0.41.0 sources give the released `Z72APP.BIN` and
`Z72SLV.BIN` byte for byte. LLVM 21 and 23 stop at `movie_open_gate.c:100`
(`-Wunterminated-string-initialization` under `-Wextra -Werror`). Set `LLVM_BIN` and `LLD` when
LLVM 20 is not the default. Without LLVM 20 at hand, the **Build Z7II card modules** workflow
of the repository builds both files on GitHub; its companion module for v0.42.0 is the released
one byte for byte. `build_modules.py` calls plain `clang` and `ld.lld`, so with
Apple clang first on `PATH` the upstream sources do not build: `movie_open_gate` stops with
`-Winteger-overflow`/`-Wsign-compare` errors, and with that file skipped the link fails on
`__aeabi_memcpy`, emitted by Apple clang 17 for `sdk/core/subject_af_peer.c` and
`pixel_shift/capture.c` and not provided by `sdk/core/runtime.c`. Both happen at upstream
`3fa532f` as well; `check_image.py` refuses Apple clang with a clear message instead.

Figures after the merge with v0.42.0 (GitHub workflow): file 1,034,760 bytes, image 1,022,016,
BSS 10,194,444, image + BSS 11,216,460 (margins 3,159,544 and 1,366,452 bytes), 3,170
relocations, entry `0xc0`, 56 features; 445 labels. `releases/latest` (v0.42.0): 959,184 bytes,
BSS 10,166,132.

Figures after the merge with v0.41.0 (clang 20.1.8): file 1,009,164 bytes, image 996,864, BSS
9,972,492, image + BSS 10,969,356 (margins 3,185,140 and 1,613,556 bytes), 3,059 relocations,
entry `0xc0`, 54 features; 430 labels, 252,341 UTF-16 units, label hash `a368e160` on both
cores. `releases/latest` (v0.41.0): 933,652 bytes, BSS 9,944,244, same magic, ABI and target.
Other figures in these documents that name 41 features or 729,484 bytes are from the module on
v0.33.0.

### Lens Exif rewrite fuzz (`scripts/lens_exif_harness/fuzz.sh`)

`scripts/lens_exif_harness/fuzz.sh WORKDIR [CASES] [SEED]` runs the in-camera lens-name
rewrite (`extensions/plugins/lens_exif/rewrite.c`, unchanged, firmware file calls routed to
stdio) under AddressSanitizer and UBSan on synthetic TIFF files with random Exif directories
(0 to 172 entries, lens tags present, absent, of the wrong type or count, other spellings of
the Viltrox names, random next-IFD words, odd file sizes, random byte damage). A result other
than "written" must leave the file byte-identical; "written" must change only the IFD0
ExifIFD pointer among the old bytes, append a sorted directory that keeps every other entry
and the next-IFD word, read back the table names, and a second pass must return "current".
It needs no NEF and no network (500 cases, about 1 min). The NEF-based checks are
`scripts/lens_exif_harness/run.sh WORKDIR NEF...` (docs/advanced-pixel-shift/LENS_METADATA.md).

Both are in ctest with `-DZ7PS_MODULE_CHECKS=ON` (`ctest -R 'module_image|lens_exif_fuzz'`).

### Emulated camera boot (`emu/boot/`, opt-in)

`emu/boot/boot_test.sh WORK` boots the qemu-expeed `z7ii` machine (firmware C 1.70, branch
`z7ii`, `docs/z7ii.md`) with the released 1.70-r5 host and a memory card image per scenario,
and checks the host's loader status, live view and the module's menus. It never touches a
camera; the firmware stays in `WORK`.

- **Host.** `r5_members.py` rebuilds the r5 master and slave byte for byte from the owner's
  stock `eg1840_mas_01700` / `eg1840_sla_01700` (from `Z7_2_0170.bin`, qemu-expeed
  `unpack_fw_update.py --model z7ii`) with the code and patch list embedded in
  `tools/build-master/src/patch.rs` (read from git `HEAD` when the working tree lacks it) and
  checks the stock, patched and r5 hashes. `tools/build.py --master` does not give the r5 bytes:
  the host code it compiles depends on the clang version (3236 bytes in r5, 3288 with clang 23,
  3468 with Apple clang 17).
- **Scenarios.** `BOOTS` (default 20) boots with the module on the CFexpress card, power-on
  spread over 2 to 9.5 s of virtual time; the default power-on (10 s); no card; a card without
  `Z72APP.BIN`; module plus slave module; 13 damaged or wrong-version files made by
  `boot_check.py variants` (truncated, zero length, garbage, bit flips in image and relocation
  table, wrong ABI and target, oversize, BSS too large, a bad relocation with a valid CRC, an
  entry outside the image); a module whose `z72_main` fails; the module on SD only.
- **Checks.** Loader status read from memory at the end (`boot_check.py loader`); the panel
  after the key script (Photo Shooting Menu > Pixel shift shooting with the module, the plain
  menu without) and the live view, compared with `boot_check.py pngdiff`.
- **Merge** (`MERGE=1`). A synthetic 4-frame chart series (`z7ii-pixelshift synth` with a
  CC0 template) gets the in-camera series tags (`series_tag`, built from the camera's own
  `nx_expand_note` by `build_series_tag.sh`), goes on the card, and the key script runs In-camera
  merge > DNG advanced: adaptive. The DNG's pixels (`boot_check.py dngpix`) must equal the
  desktop merge's, and the series NEFs must be unchanged.

Power-on time: the host gives up after 100 polls of 100 ms counted from its own start, and
the emulated camera's application becomes ready about 9.9 s after the host starts whatever the
power-on time. With qemu-expeed's default power-on at 10 s the card is not ready within the
window and the loader ends with "no card", so the test powers on at 4 s (`CALL_AT`).

```sh
brew install dosfstools mtools exiftool llvm
# python3 on PATH must have rawpy (qemu-expeed's scripts/fe_raw.py), e.g. a virtualenv
export QEMU_EXPEED=/path/to/qemu-expeed QEMU=/path/to/qemu-system-arm \
       STOCK_MASTER=/path/to/eg1840_mas_01700 STOCK_SLAVE=/path/to/eg1840_sla_01700 \
       SCENE_NEF=/path/to/Z72_0027.NEF
tools/z7ii_pixelshift/emu/boot/boot_test.sh /tmp/z7ps_boot            # about 2 to 7 min per boot
cmake -S tools/z7ii_pixelshift -B tools/z7ii_pixelshift/build -DZ7PS_EMU_BOOT=ON
ctest --test-dir tools/z7ii_pixelshift/build -R emu_boot --output-on-failure   # 77 = skipped
```

With qemu-expeed's `drive_poweron.py` able to take screenshots while the run goes on
(`--hold-shot`, a local patch not in qemu-expeed yet) the live view is checked too; without it
only the final panel is.

### Module loader fuzzing (`scripts/host_loader_fuzz/`)

`run.sh [ITERATIONS] [SEED]` copies the loader's file checks out of `host/host.c`
(`extract.py`, which fails if the source no longer matches), runs them on the host under ASan
and UBSan against mutated module files (truncation, bit flips, header fields, relocation
entries, CRC fixed up or not), and checks every verdict and every relocated word against an
independent model of the format. A short run is the `host_loader_fuzz` ctest;
`LIBFUZZER=1 FUZZ_SECONDS=600 run.sh` uses libFuzzer (Homebrew llvm).

## Modes

| mode | where | alignment | reconstruction | motion |
|---|---|---|---|---|
| `fast` | core | global translation, ±2 quad px | one isotropic kernel | none |
| `adaptive` (default) | core | affine plus local residual field | anisotropic kernel classes | robustness (auto) |
| `handheld` | core | adaptive plus a wide coarse search (±16 quad px) and a dense field | as adaptive | robustness (on) |
| `legacy` | desktop | upstream global LK on the top 512 rows, 1/16 px | nearest-site placement | none |
| `reference` | desktop, float | IPOL v1.2.2-style pyramid with ICA per tile | exact exp, per-sample Ω⁻¹ | Wronski robustness |

Scale and frame rules:

- Core modes take `--scale 1|2`. The default is 2 for 16 or more frames and 1 otherwise.
- `legacy` uses its own rule: scale 1 for 4 or 8 frames, scale 2 for 16 or 32. It accepts
  only the full Z 7II geometry and 4, 8, 16 or 32 frames.
- At scale 2 with 16 or more frames, the tool sets the core kernel `k_detail` to 0.15 raw
  px instead of the 0.30 default. Those series sample a 0.5 px lattice, and the default
  blurs it.

Output follows the `ps_sink` contract: linear camera RGB, black subtracted, sensor white
mapped to 65535, not white balanced. The DNG is LinearRaw, 16 bit, uncompressed, and written
with large sequential buffered writes. Its metadata comes from the reference NEF: colour
matrix, as-shot neutral, Exif and lens. `BaselineNoise` is set to 1/sqrt(frames / scale²).

Lens metadata (details in `docs/advanced-pixel-shift/LENS_METADATA.md`, section
"Lens metadata in the pixel-shift DNG"):

- Also copied from the NEF when present: Artist, Copyright, ImageDescription (padding spaces
  removed, all-space values dropped), BodySerialNumber + CameraSerialNumber, LensSerialNumber,
  LensSpecification + LensInfo.
- Lenses in the table `core/ps_lens_db.h` (currently the Viltrox AF 35mm f/1.2 LAB Z and AF 14mm
  f/4.0 Z) get LensMake "Viltrox", a normalised LensModel and their LensSpecification; a
  lens serial that every copy writes (20013077, 0) is dropped. Matching is by the Exif
  LensModel, checked against the Exif FocalLength and ExifIFD FNumber. The Nikon LensData
  LensID is not decoded (encrypted MakerNote block).
- Lens corrections go into OpcodeList3, each opcode flagged optional: FixVignetteRadial
  (DNG 1.3) when the lens has vignetting data for the shot's f-number, then WarpRectilinear2
  (DNG 1.6), the exact Lensfun ptlens model, with three planes (R, G, B) when the lens also
  has lateral CA data. Currently only the 14 mm has data (Lensfun distortion), so its DNGs carry
  one one-plane WarpRectilinear2 (1.8e-12 px from Lensfun at the 45 MP corner). No
  approximate WarpRectilinear (DNG 1.3) fallback is written. Readers without DNG 1.6 opcode
  support skip the warp; darktable and other Lensfun-based programs can use their Lensfun
  module instead, which finds the same profile by the lens name in the DNG.
- The shot's own lens data comes first: Z bodies record the lens's vignetting and distortion
  coefficients in every NEF (raw SubIFD tag 0xc7d5 NikonNEFInfo, VignetteInfo and
  DistortionInfo). When present they give FixVignetteRadial and a one-plane
  WarpRectilinear2 for any lens, Nikkors included (the two CC0 samples get both); the table
  fills only what the NEF does not have. Layout, models, evidence and the exact conversion:
  `LENS_METADATA.md`, "Per-shot lens data from the NEF".
- The table is generated: `scripts/gen_lens_table.py --lenses data/lenses.json --lensfun
  data/lensfun/*.xml --output ../../extensions/plugins/pixel_merge/core/ps_lens_db.h`.
  `data/lensfun/` and the generated header are CC BY-SA 3.0 (Lensfun), not MIT. The ctest
  `lens_table_up_to_date` fails if the header does not match its inputs.

This product includes DNG technology under license by Adobe.

(Notice required by the Adobe DNG Specification patent licence for the DNG writer
`core/ps_dng.c`; no Adobe DNG SDK code is used.)

Licences: the code is MIT. The lens table compiled into this tool (and into the camera
module) contains Lensfun-derived data under CC BY-SA 3.0 (attribution: the Lensfun project
and its contributors). The notice is in [`NOTICE`](../../NOTICE) at the repository root and
must ship with any binary; `z7ii-pixelshift licenses` (or `--version`) prints it.

## Lens calibration (`lenscal`)

`z7ii-pixelshift lenscal` measures a lens in Lensfun's models, from Z 7II NEFs (or, for
calibration only, raws of other full-frame Nikon Z and Sony bodies) shot with in-camera
corrections off: vignetting (`pa`, one flat field per aperture), lateral CA
(`linear` or `poly3`, from high-contrast edges) and distortion (`ptlens`, from straight
lines, with guide points you click). It writes a Lensfun `<lens>` entry (Nikon Z mount, crop
factor 1) that can go to `data/lensfun/` for the DNG opcodes and be contributed to Lensfun.
Shooting guide, commands and the submission steps: `docs/advanced-pixel-shift/LENS_CALIBRATION.md`.

## CLI

```
z7ii-pixelshift merge --input DIR | --files A.NEF B.NEF ...  --output OUT.dng
      [--algorithm legacy|reference|adaptive|fast|handheld] [--scale 1|2]
      [--motion-compensation auto|on|off] [--local-motion] [--reference N]
      [--benchmark] [--bench-json F] [--bench-csv F]
      [--mask F.pgm] [--tiff F.tif] [--preview F.ppm] [--null-output] [--quiet]
```

- `--input DIR`: every `*.NEF` in DIR, sorted by name (grid order). It needs 4, 8, 16 or
  32 files.
- `--files`: an explicit list of 2 to 32 files.
- Initial guess: the MakerNote 0x54 recorded position, when it is within 1 px of nominal.
  Otherwise the nominal pattern is used.
- `--reference N`: only for the core modes. `legacy` and `reference` always use frame 0.
- `--local-motion`: turns on the per-tile local motion search of the robust core modes
  (`adaptive`, `handheld`; `ps_params.local_motion = 1`). Off by default: on held-out
  synthetic data it helped only the chart at 8 frames, did not hold at 16 frames,
  cost 0.1–0.43 dB in the motion part of every held-out image-scene run with the pixel-shift
  pattern, and makes the merge 1.5–2× slower on moving content (RESULTS.md, "Held-out validation"
  and "Local motion search made opt-in"). `eval` and `bench` take the same flag. The camera
  module never sets it.
- `--mask`: the coverage/robustness map, 255 = all frames trusted. Core modes and
  `reference` produce it; `legacy` does not.
- `--preview`: a box-downscaled PPM, at most 2048 px wide, white balanced with gamma.
- `--tiff`: the full 16-bit image. It is kept in memory: 1.1 GB at scale 2.
- `--null-output`: runs everything, including DNG generation, but writes no file. Use it
  for timing.
- Ctrl-C cancels cleanly; a second Ctrl-C exits immediately.
- Every output file is written under a temporary name (`z7ps-*.tmp`) and renamed when complete:
  a failed or cancelled run leaves an earlier file of that name as it was. Pipes, `/dev/stdout`
  and existing files in a directory that takes no new files are written directly. An output that is one of the input NEFs
  (also through a link), or the same file as another output, is refused (exit status 2). A
  mask, TIFF, preview or report that cannot be written gives exit status 1; the DNG is kept.
- Frames aligned (core modes, `ps_job.frames_aligned`, reference included): printed as
  `N/M frames aligned`, and as `frames_aligned` in `--bench-json` (and the last
  `--bench-csv` column). Fewer than all frames: a warning, the output merges the aligned
  frames. None besides the reference: `merge failed: no frame aligned to the reference`, no
  output file, exit status 3 (the per-frame lines and `--align-report` are still written). The
  camera fails the same way (`MERGE_ALIGN_ERROR`). `eval` and `bench` keep merging the
  reference alone, with a warning, and report `frames_used` / `frames_aligned`.

```
z7ii-pixelshift synth --output DIR --frames N [--scene chart|image] [--image NEF]
      [--template NEF] [--pattern pixelshift|handheld] [--iso N] [--motion]
      [--jitter PX] [--seed S] [--exposure F]
      [--gain-jitter F] [--gain-jitter-colour F] [--offset-jitter DN]
```

- Writes a full-size synthetic burst as real NEF files (`SYN_00.NEF` …), plus `truth.json`
  with the true, nominal and recorded displacement of each frame.
- The NEFs carry the burst's own ISO (`--iso`, default 64), black level and white balance (the
  chart's, or that of `--image`). The other metadata is the template's.
- Each NEF is about 85 MB. The command refuses to run when free disk is below
  frames × 90 MB + 500 MB.
- Rendering takes about 1 minute for a static full-size scene, plus about 30 s per extra
  frame when there is motion.
- `--exposure F` (also for `eval`) multiplies the scene radiance by F before the sensor, so
  with F > 1 the bright parts clip at 16383, the measured Z 7II clip level, as an
  over-exposed shot would (F = 4: 2 stops over). The truth is the scene times F, clipped at
  65535.
- `--gain-jitter F`, `--gain-jitter-colour F` and `--offset-jitter DN` (also for `eval`)
  model brightness drift between frames (mains or LED flicker, exposure errors, black
  drift): frame n > 0 collects a gain uniform in 1 ± F times the light of frame 0, times a
  per-channel gain in 1 ± F (colour), before the photon noise, and gets an offset uniform in
  ± DN after it. Frame 0 and the truth are unchanged; `truth.json` lists each frame's gains
  and offset. The core equalises the gains (RESULTS.md, "Frame brightness").

```
z7ii-pixelshift eval [--frames N] [--scene chart|image] [--image NEF] [--iso N] [--motion]
      [--pattern pixelshift|handheld] [--jitter PX] [--seed S] [--exposure F] [--scale 1|2]
      [--gain-jitter F] [--gain-jitter-colour F] [--offset-jitter DN]
      [--algorithms list] [--small | --full] [--motion-compensation auto|on|off] [--local-motion]
      [--grid-step N] [--json F] [--csv F] [--outdir DIR] [--require ALG:DB] [--verbose]
```

- Builds a synthetic burst and its ground truth in memory, then runs each algorithm.
- Prints a table with these columns:
  - PSNR on all channels and on luma, SSIM on luma, false colour;
  - PSNR-BL: PSNR on all channels against a second truth, band-limited by a 0.30 output px
    Gaussian before sampling. At scale 1 the point-sampled chart truth
    keeps energy above the raw Nyquist limit, aliased, so a 16 or 32 frame series, whose
    half-pixel samples band-limit the output, scores low against it (RESULTS.md, gap G3);
  - PSNR outside and inside the motion mask, and ghosting;
  - MTF50 on the slanted black/white edge. The edge line is fitted on rows averaged over
    5 rows, using only the part of the derivative above 4 robust sigmas of its noise; a
    per-row fit let noise at ISO 1600 flatten the fitted slope (MTF50 read about 0.05 instead
    of 0.19 at scale 2);
  - alignment error against the truth;
  - time and MP/s;
  - `cover`: mean of the coverage mask inside the border (255 = every frame trusted
    everywhere; `mask_mean` in the CSV and JSON). With `--verbose` the per-frame lines also
    give the brightness gains the core applied next to the inverse of the generated ones.
- Alignment error at the image centre comes from each mode's own measurement. For the core
  modes it is also computed over a 9×9 grid of the displacement field.
- `--small` is the default: 1024×704 active area in a 1056×736 raw frame. It skips `legacy`,
  which needs the full geometry.
- `--full` uses the full Z 7II geometry. Rendering is slow and needs a lot of RAM: about
  91 MB per frame plus the ground truth.
- On small bursts the core field grid step is 128 raw px instead of 512, so the node count
  is close to what a full frame has. `--grid-step` overrides this.
- `--require ALG:DB` makes the command exit with status 3 when that mode's PSNR is below DB.
  With `--motion` it checks the static part. The smoke tests use it.

```
z7ii-pixelshift lenscal --model NAME --focal MM [--maker NAME] [--mount NAME] [--comment TEXT]
      [--xml OUT.xml] [--vignetting RAW ...] [--vignetting-mode flat|smooth] [--smooth-tol T]
      [--illumination linear|quadratic] [--tca RAW ...] [--tca-model linear|poly3]
      [--distortion-points P.txt [--distortion-nef RAW | --distortion-pgm IMG.pgm]
       [--feature edge|line] [--search PX] [--step PX] [--write-points F.txt] [--frame WxH]]
      [--distance M,M]
z7ii-pixelshift lenscal --distortion-nef RAW --export-green LINES.pgm
z7ii-pixelshift licenses        # third-party data notice (also --version)
```

- Input: Nikon Z 7II NEFs through the tool's own reader (lossless or uncompressed 14-bit).
  When the tool is built with LibRaw, also full-frame raws of other bodies, for calibration
  only: Nikon Z FX bodies (Z 5, Z 5II, Z 6, Z 6II, Z 6III, Z 7, Z 8, Z 9, Z f) and Sony
  ILCE-7*, ILCE-9*, ILCE-1*. A file is refused if the frame is not 3:2 or Exif
  FocalLengthIn35mmFormat shows a crop mode. Lensfun's radii are relative to the frame, so the
  result applies to the Z 7II as long as the lens is the same optical design. Nikon "High
  Efficiency" NEFs (Z 8, Z 9, Z f) cannot be decoded by LibRaw 0.22.
- `--vignetting`: frames grouped by aperture (Exif FNumber); several frames of one aperture
  are fitted jointly (shared k1..k3, own level and light field each). Lensfun `pa` k1..k3 on
  the green channel with an illumination field as a nuisance term (`--illumination linear`:
  gradient; `quadratic`: also X Y and X² - Y², the default for `smooth`). `flat` (default)
  uses every unclipped block and refuses a frame with more than 5 % rms around the fit;
  `smooth` is for real photos (overcast sky, uniform ground): it keeps only blocks whose log
  level differs from the mean of their 8 neighbours by less than `--smooth-tol` (0.005).
  A radially symmetric light field (a sky brighter at the zenith, seen straight up) cannot
  be told apart from vignetting in one scene; the printed formal error does not include that.
- `--tca`: one or more frames with high-contrast edges over the whole frame; red and blue
  radial scale against green per 48 x 48 px tile, then the Lensfun `linear` (default) or
  `poly3` model.
- `--distortion-points`: straight lines as point lists (`x y` per line, blank line between
  lines, active-area pixels of the uncorrected image). With `--distortion-nef` the points are
  only guides: the tool finds the edge (`--feature edge`) or thin line (`--feature line`)
  every `--step` px (16) within `--search` px (8) of the guide on the full-resolution green.
  `--distortion-pgm` does the same on a binary PGM (8 or 16 bit) whose pixel grid is the raw
  image area, e.g. the luminance of a camera JPEG with distortion control off when the raw
  cannot be decoded. Without an image, `--frame` gives the frame size of the points
  (default 8256x5504).
- `--export-green`: writes the uncorrected full-resolution green of `--distortion-nef` as an
  8-bit PGM (8256 x 5504, about 45 MB), in the same pixel coordinates as the points file, to
  read guide points off in an image editor.
- `--distance`: focus distances written for every vignetting entry (default `10,1000`, the
  same values at near and far focus, as many Lensfun entries do).
- Output: a Lensfun database file with one `<lens>` (stdout without `--xml`), plus the
  `data/lenses.json` change that makes `gen_lens_table.py` use it.

```
z7ii-pixelshift bench [--input DIR | --files ...] [--frames N] [--algorithms list]
      [--small | --full] [--nef-dir DIR] [--stream] [--output-dir DIR] [--keep]
      [--json F] [--csv F] [--motion] [--local-motion]
```

Per-stage report:

| # | stage | measured as |
|---|---|---|
| 1 | NEF read | `fread` of whole files (preload) |
| 2 | RAW decompression | `nef_load_full`, plus the merge's memcpy reads. With `--stream`, or with `merge --benchmark`, read and decode are one measurement. |
| 3 | sample normalisation | core `NORMALIZE` |
| 4 | displacement estimation | core `ESTIMATE` |
| 5 | alignment | core `ALIGN` (field fit) |
| 6 | reconstruction | `KERNEL` + `ROBUST` + `ACCUMULATE` |
| 7 | demosaicing | n/a: joint with reconstruction (kernel regression on the CFA) |
| 8 | colour processing | `NORMALIZE_OUT` (normalise, scale to 16 bit) |
| 9 | DNG generation | header plus row conversion, excluding `fwrite` |
| 10 | storage write | `fwrite`/`fclose` time |

The report also gives:

- total time and MP/s (output MP / total);
- peak RSS (`getrusage`);
- reserved arena (`ps_job_memory`) and arena peak (heap peak for legacy and reference);
- allocations: the arena or heap count reported by the mode, plus the driver's own `malloc`
  calls;
- bytes read and written;
- storage wait (read plus write time);
- for the core modes, the noise model the core estimated on the reference frame (α, β; text
  report only).

Input options:

- Without `--input`, bench uses an in-memory synthetic burst.
- With `--nef-dir`, which needs `--full`, the synthetic burst is first written as NEFs and
  then read back. The NEFs are deleted unless `--keep` is given.
- Without `--output-dir`, the DNG is generated but not stored.
- Without `--keep`, the temporary NEFs and DNGs have names of their own: `SYN_*.NEF` and
  `bench_*.dng` files already in those directories are not touched. With it they are replaced.

Diagnostics: set `Z7PS_DUMP_FIELD=1` to print every core displacement field (node values and
confidences) to stderr.

## Sample NEFs and work directories

Some tests and the default synthesis template use the two CC0 Z 7II samples from
[raw.pixls.us](https://raw.pixls.us/) (Nikon Z 7II): `Z72_0031.NEF` (14-bit packed) and
`Z72_0027.NEF` (14-bit lossless). They are not part of the repository. Download them into
one directory and point the environment variables below at it; the defaults are
`~/z7ii-refs/samples-rpu` and `~/z7ii-refs/work`.

| variable | used by | default |
|---|---|---|
| `Z7PS_SAMPLES` | `test_nef_io`, `test_lenscal`, `test_synth_metrics` | `~/z7ii-refs/samples-rpu` |
| `Z7PS_TEMPLATE` | `synth`, `eval`, `bench` (template NEF for synthetic bursts) | `~/z7ii-refs/samples-rpu/Z72_0031.NEF` |
| `Z7PS_WORK` | temporary files of `test_nef_io`, `test_lens`, `test_lenscal`, `test_core_common` (deleted after use) | `~/z7ii-refs/work`, else `$TMPDIR` or `/tmp` |
| `Z7PS_E2E_DIR` | `tests/e2e_small.sh` | `~/z7ii-refs/work/integrate` |
| `Z7PS_REALDATA_DIR`, `Z7PS_REALDATA_WORK`, `Z7PS_REALDATA_DOWNLOAD`, `Z7PS_REALDATA_CASES` | `scripts/realdata_regression.sh` (see below) | `~/z7ii-refs/realdata`, `…/work`, off, all |
| `LLVM_BIN`, `LLD`, `QEMU`, `VEXPRESS` | `scripts/check_core.sh`, `emu/run.sh`, `scripts/module_image/run.sh` | Homebrew `llvm`/`lld` paths, `qemu-system-arm`, on |

Tests that need a sample print a "skipped" line and pass when it is missing, so `ctest`
passes on a clean checkout without the samples.

## Real-data regression (`wrap`, other cameras' pixel-shift raws)

No public Z 7II pixel-shift series exists, so the alignment is also checked on public CC0
pixel-shift raws of other bodies, wrapped into Z 7II NEF containers. Desktop only; needs the
LibRaw build. The merge itself stays Z 7II-only: `wrap` writes ordinary Z 7II NEFs.

```sh
z7ii-pixelshift wrap --output DIR [--template NEF] [--name P] [--flip auto|none|h|v|hv]
    [--order auto|0,1,2,3] [--pad mirror|black] [--search PX] [--iso N] [--level-scale S]
    RAW[@SHOT] ...
z7ii-pixelshift merge --input DIR --algorithm adaptive --null-output --align-report F.tsv
```

- Input: any Bayer raw LibRaw decodes. A multi-shot file (Pentax pixel-shift PEF) expands to
  all its shots; `FILE@N` selects one (LibRaw `shot_select`, the same as `unprocessed_raw -s`).
- Pixels: the source samples, unchanged except a whole-frame flip, a centre crop or padding
  to 8256 x 5504 (`mirror`: the source mirrored per CFA plane, default; `black`: black
  level), and a level gain `(16383 - black) / (white - black)`, which is 1 for 14-bit
  sources. White is LibRaw's `maximum`, lowered to `linear_max` of the channel when that
  lies above black (A7R III 15360, K-1 16317, K-3 III 16375); Nikon sources keep
  `maximum`, because LibRaw derives their `linear_max` as maximum / 1.07 while the measured
  Z 7II clip is 16383. `--level-scale S` multiplies that gain (a darker exposure at the same black).
  Nothing is synthesised.
- Metadata written into the template copy: Exif ISO and RecommendedExposureIndex (the real
  ISO, or `--iso`), MakerNote 0x3d per-site black, MakerNote 0x0c as-shot WB, MakerNote 0x54
  position = the Z 7II nominal slot, and IFD0 Artist `wrap FILE sSHOT gGAIN`. `DIR/wrap.tsv`
  lists per frame the source, shot, ISO, black, source white, gain, WB, flip, pad and the
  shift the wrapper measured itself (2x2 box SSD over the central 2048 x 2048, ±`--search`
  px, parabolic sub-pixel).
- Order: with 4 frames the flip and order that best match the Z 7II pattern (0,0) (-1,0)
  (-1,+1) (0,+1) are picked from those shifts (`pattern rms` in the log); `--flip`/`--order`
  force them.
- `--align-report` (all modes; node figures for the core modes): per frame used or not,
  nodes accepted/total, fit RMS, global fit translation, centre displacement, ISO, the
  core's merge noise α/β, the alignment line α/β and `align_capped` (1 when the node weights
  used the line capped at 4 × the Z 7II noise profile, DESIGN.md), then `fit_alpha`/`fit_beta`
  (the merge model before its slope cap) and `noise_capped` (1 when α was lowered to
  4 × the profile), then `gain_r`/`gain_g`/`gain_b` (the brightness gain the core applied
  to the frame, 1 = none). The merge log also prints
  the nodes and fit of excluded frames.

`scripts/realdata_regression.sh [BIN]` runs the cases of `tests/data/realdata_cases.tsv` on
the files of `data/realdata_sources.tsv` (raw.pixls.us, CC0, sha256 checked) and fails when
the aligned count of a mode changes, or when an aligned frame of a `shift_check` case is
more than 0.35 px from the wrapper's own shift. A `merge` exit status 3 (no frame aligned,
a 0/3 case) is an expected outcome there, not an error. Raw files are read from
`Z7PS_REALDATA_DIR` (default `~/z7ii-refs/realdata`) and downloaded (about 760 MB) only
with `Z7PS_REALDATA_DOWNLOAD=1`; they are never part of the repository. Wrapped NEFs go to
`Z7PS_REALDATA_WORK` and are deleted after each case; per-frame results are in
`results.tsv` there. Exit 77 = skipped (no LibRaw, no template or files missing). As a
ctest: `cmake -DZ7PS_REALDATA=ON`, then `ctest -R realdata` (about 70 s on an M1 with the
files cached). Results: RESULTS.md, "Real-data alignment regression".

LibRaw (LGPL-2.1 or CDDL-1.0, the user's choice) is an optional, dynamically linked
dependency of the desktop tool only (Homebrew `libraw` on macOS, `pkg-config libraw`). No
LibRaw code is copied into this MIT repository and no binary with it is distributed; either
licence allows that use. Anyone who distributes a binary linked with it must follow the
LGPL-2.1 (relinkable, licence text and source offer) or the CDDL terms. The camera module
never uses LibRaw.

## Sanitizers and fuzzing

Memory-safety checks, all host-side and opt in. Nothing here is built for or loaded onto a
camera.

- **Sanitizer builds:** `-DZ7PS_SANITIZE=address,undefined` (or
  `integer,implicit-conversion,undefined`) adds `-fsanitize=` to every target; then run the
  usual `ctest`. Apple clang works. The integer sanitizers also report the intended modular
  arithmetic (hashes and random generators in `synth.c` and the tests, the 128-bit helpers of
  `core/ps_lens.c`, the tick difference in `core/ps_common.c`, the angle index in
  `core/ps_merge.c`); those reports are expected.
- **Camera glue harness under sanitizers:**
  `HARNESS_CFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize=function" COMPARE=1
  scripts/camera_glue_harness/run.sh NEF WORKDIR` (with a sanitizer build of the tool in
  `build/` for the desktop comparison). `-fno-sanitize=function` is needed because the
  host stubs stand in for firmware functions through casts.
- **libFuzzer targets** (`fuzz/`, upstream clang with libFuzzer: `brew install llvm lld`):

  | target | code under test |
  |---|---|
  | `fuzz_camera_nef` | camera glue NEF reader and metadata (`output.c`, `metadata.h`, `lens_correction.h`, `advanced.h`, `nefx.h`, `sdk/core/nef_file.c`) through firmware-call stubs; `FZ_DIFF=1` compares the decoded rows with `nef_io.c` |
  | `fuzz_lens_shot` | `ps_lens_shot_parse` (NikonNEFInfo 0xc7d5) and every OpcodeList3 built from it, checked against the DNG SDK conditions |
  | `fuzz_nef_io` | desktop `nef_io.c` reader (metadata, DNG metadata, rows) |
  | `fuzz_lens_exif` | `plugins/lens_exif/rewrite.c` on an in-memory file with injected open/write failures; original bytes, idempotence |
  | `fuzz_dng` | `core/ps_dng.c` with extreme sizes, strip rows, rationals, strings, NoiseProfile and OpcodeList3 sizes; TIFF structure and row accounting |

  ```sh
  FUZZ_SECONDS=1800 fuzz/run.sh /tmp/z7ps-fuzz            # every target, 30 min each
  FUZZ_SECONDS=600 FUZZ_JOBS=4 fuzz/run.sh /tmp/z7ps-fuzz camera_nef
  ```

  Seeds are made from local Z 7II NEFs (`FUZZ_NEFS`, default `~/z7ii-refs/samples-rpu`)
  by `fuzz/make_seeds.py`: the metadata head of each file (the image blobs are dropped and
  offsets past the input wrap around into it, `fuzz/fz_vfile.h`), its NikonNEFInfo block,
  and lens-name variants for `lens_exif`. Seeds, corpora and crash files stay in the output
  directory; none is part of the repository. A crash leaves `OUTDIR/artifacts/TARGET/crash-*`;
  rerun it with `OUTDIR/fuzz_TARGET FILE`. As a ctest: `cmake -DZ7PS_FUZZ=ON` (30 s per
  target, `Z7PS_FUZZ_SECONDS`), then `ctest -R fuzz_smoke`; exit 77 = skipped (no libFuzzer).
- **Regression cases** of what these found are plain unit tests: `tests/test_fuzz_regress.c`
  and `test_wb_range` in `tests/test_nef_io.c`. Results: RESULTS.md, "Sanitizers and fuzzing".

## Pixel shift series test (camera code, host only)

`scripts/series_harness/run.sh [WORKDIR]` builds `extensions/plugins/pixel_shift/capture.c` for
the host with its registers and firmware calls redirected (`harness.c`) and runs whole series
of 4 to 32 shots against a simulated sensor, shutter, card and live view: positions lost, refused
or never answered, a stuck sensor, failed releases, tags and restores, the user ending the
series, power off, and the messages in the three menu languages. The timing is simulated and the
sensor is a simple model, so it checks the decisions of the code, not the camera. It runs in
`ctest` as `pixel_shift_series`.

## Card and power fault tests (camera code, host only)

`scripts/card_fault_harness/run.sh WORKDIR [PACKED_NEF [LOSSLESS_NEF]]` builds the camera
code unchanged on the host, with its firmware calls routed to a simulated memory card
(`card_sim.c`, a host directory) or an in-memory file (`lens_exif_sim.c`), and checks:

- `pixel_merge` (`faults.py`): a read or write error, a short transfer, card removal and power
  loss at each class of card operation (frame reads in `merge_prepare`, the alignment pass and
  the merge pass, the `Synthesis` lookup, the name probe, create, the DNG header with its
  opcode list, the first, a middle and the last strip, close, rename), the card full at every
  byte class (none, inside the header, at its end, inside the strips, one byte short, exact),
  a cancel at about 20 stop polls spread over the whole merge, and stale `.TMP` files. Every
  case must leave the source NEFs unopened for writing and unchanged, return a status with a
  result label of `menu.c`, leave no final file after a failure and no `.TMP` except after a
  card removal or power loss, finish within the watchdog, and allow the next merge on the same
  card. Packed and lossless frames, 4 and 8 frames, fast and adaptive DNG, and the legacy DNG,
  TIF and JPEG writers are covered.
- `lens_exif` (ASan/UBSan): power lost during each of its two writes under five cut models
  (nothing written, half, everything, everything but the old size, the touched 512-byte
  sectors erased), power-off signalled before each write, and a fuzz pass over the IFD0 and
  Exif structures (counts, types, offsets, tag ids, next pointers, truncation, bit flips).
  Lines marked `RISK` are outcomes that only a sector-granular loss can cause; they are
  reported, not failed (LENS_METADATA.md, "Power loss").

The NEFs default to `Z7PS_TEMPLATE` (else `~/z7ii-refs/samples-rpu/Z72_0031.NEF`) and
`Z72_0027.NEF` next to it; the inputs are only read. The quick set (66 merges, about 9 min on
an M1 with `JOBS=4`) is the default; `FULL=1` runs 216 merges (about 25 min with `JOBS=5`). Each merge writes a
272 MB output in WORKDIR, deleted after the case, so keep about 2 GB free. Exit 77 = skipped
(no NEF). As a ctest: `cmake -DZ7PS_CARD_FAULTS=ON`, then `ctest -R card_faults`. Results:
CAMERA_INTEGRATION.md, "Card and power faults".

### Both processors on the host

With `HARNESS_DUAL=1`, `build.sh` also builds `dual_sim`: the code of both processors, with the
helper task of each one as a thread and separate memory for the slave. `dual/compare.py` merges
the same NEFs with `card_sim` and `dual_sim` and compares the complete output files:

```sh
cd tools/z7ii_pixelshift/scripts/card_fault_harness
HARNESS_CARD_ONLY=1 HARNESS_DUAL=1 ./build.sh BUILD
python3 dual/compare.py BUILD NEF... [--faults] [--formats dng tif nefx jpeg fast adaptive]
```

Give 4, 8, 16 or 32 NEFs in burst order. `--reference` takes the `card_sim` of an earlier
checkout, and `--faults` adds a cancel, a missing helper, little memory, and a slave that
fails or answers late. For NEFX and JPEG the model also writes back dirty lines of the slave's
cache late. It does not model the master's cache, the speed of the camera or its scheduler.

## Test data

There are no real pixel-shift NEF series for the Z 7II, so test data is synthesised
(`src/synth.c`):

- **Container:** the NEF comes from a real CC0 Z 7II 14-bit uncompressed sample,
  raw.pixls.us `Z72_0031.NEF`. Only the raw strip and the MakerNote 0x54 recorded position
  are replaced. Every frame is written with an explicit recorded position, because the
  template's own position would otherwise be inherited.
- **Scene:** an analytic chart or the real image (decoded with LibRaw). The chart has a
  Siemens star, slanted black/white and colour edges, a zone plate, colour patches, bar
  groups, a gradient, and a motion zone with leaves, water, a car, a person and a cloud
  shadow.
- **Optics and sensor:** known sub-pixel displacements (nominal pattern plus Gaussian IBIS
  jitter, or random handheld offsets), a Gaussian PSF, a 1 px box aperture, RGGB sampling,
  and Poisson–Gaussian noise for the ISO.
- **Ground truth:** the same scene through the PSF and aperture, sampled at the output
  positions, with no noise, plus a motion mask.
- **Highlights:** samples clip at 16383, the measured Z 7II clip level; `--exposure F`
  over-exposes the scene to test clipped highlights (`tests/test_clip.c`).
- **Brightness drift:** `--gain-jitter` and the related options (`tests/test_gain.c`).
- **Affine fit:** `tests/test_affine_fit.c` checks the integer weighted fit of pass 1 against
  a long-double oracle on whole-frame, clustered, sparse and banded node sets
  (`test_affine_fit N` runs N cases per kind; ctest uses 3,000).
- **Noise caps:** `tests/test_noise_cap.c` checks the cited Z 7II profile values and both
  caps without network or raw files: a consistent ISO 100 chart (no cap), ISO 3200 noise
  declared as ISO 100 (merge α capped at 4 × the profile), and a blurred, dark burst that
  starves the texture test (alignment line capped, all frames aligned within 0.6 px).
- **Periodic texture:** `tests/test_ica_oscillation.c` places crossed gratings of 4.2–5.6 px
  period in the centre of a chart burst; every mode must align every frame within 0.15 px.
- **Series check:** `merge` refuses a series whose frames differ from the first in ISO,
  exposure time, f-number, focal length or lens model, as the camera glue does
  (`tests/test_nef_io.c`, which also checks that a packed strip must have the exact size).

## Static analysis (opt-in)

Not part of the build or of `ctest`; needs Homebrew `llvm` and `cppcheck`. Triage, results
and the integer range derivation are in
the original static-analysis report in [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38/files).

```
brew install llvm cppcheck
scripts/static_analysis.sh [WORKDIR]        # about 11 min; exit 1 = finding not in
                                            # scripts/static_analysis_baseline.txt
```

The fuzz targets are described in "Sanitizers and fuzzing" above.

## Limitations

- **Noise model:** an approximation, not a measured Z 7II calibration.
- **Chart content:** the chart has content above Nyquist (zone plate, bars finer than 2 px).
  On that content:
  - tile-based alignment is ambiguous;
  - `adaptive` robustness can reject correct samples, which shows up as small patches of
    reference-only demosaic;
  - `reference` aligns tiles wrongly. That is why it scores well below `fast` on the chart,
    while it is the best mode on the real-image scene.
- **Alignment error for `legacy` and `reference`:** measured only at the image centre. That
  is noisy when the centre is low-texture or periodic. On the full-size chart, `reference`
  reports a centre flow about 25 px off: the centre lies in flat chart background, where its
  tile flow is unconstrained.
- **`adaptive` on the chart:** at ISO 100 it scores below `fast` on the static chart (50.31
  against 50.77 dB at 16 frames, scale 2, small size; 0.3–3.0 dB below in every
  configuration), mostly because of robustness and anisotropic kernels on aliased cells. It
  scores above `fast` on the real-image scene (62.46 against 55.58 dB at the same setting)
  and on the chart at ISO 1600 (RESULTS.md).
- **`legacy`:** needs the full Z 7II geometry and 4, 8, 16 or 32 frames. It has no motion
  handling and no mask.
- **Lossless NEFs:** read with the identity-curve decoder only (MakerNote 0x96 version
  0x3046, which is what the Z 7II writes for 14-bit lossless). Big-endian, multi-strip and
  lossy NEFs, and NEFs from any body other than the Z 7II, are not supported.
- **Allocation count:** covers this driver's `malloc` calls plus what each mode reports. It
  does not include allocations inside libc or LibRaw.
- **Bench timing:** stages 1 and 2 are separated only in preload mode. In streaming mode
  (`merge --benchmark`, `bench --stream`) the NEF read time is included in decompression,
  and the page cache usually hides the storage time.
- **Peak RSS:** process-wide, so when bench runs several modes in one process the value is
  the running maximum.
