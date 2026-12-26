# ps_core in the camera module (`extensions/plugins/pixel_merge`)

Target: the Nikon Z 7II with firmware C 1.70, the only body and firmware the module is built
for. The merge reads only NEFs with the Z 7II layout (raw 8288 x 5520, 14-bit, checked by
`nx_find_note` in `extensions/sdk/core/nef_file.c`).

The v0.44.0 combined module was verified on a Z 7 II with all six output formats.
The timings are linked from the [advanced pixel shift overview](README.md). References to
the host harness below describe checks with firmware calls replaced by stubs.

References to the early emulator and prior-art notes and the desktop benchmark report
(`RESULTS.md`) point to the original [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38/files).

## v0.45.0 on the Z 7II

[PR #57](https://github.com/JKWTCN/z7ii-extensions/pull/57) lets each EXPEED 6 use a second
core for merge work. The secondary processor cleans the entire strip it touched before the
buffer is reused. Cleaning only the encoded length could leave dirty lines that later
overwrote JPEG or NEFX data. The alignment data for adaptive DNG also has a cache fix.

[PR #66](https://github.com/JKWTCN/z7ii-extensions/pull/66) adds help for each format, a
percentage and a Cancel button. The series picker uses the stock Latin face at 24 pixels
for filenames in every language. The underscore in `DSC_8943 (4)` was verified on camera.

A four-frame JPEG completed in 30.706 s on the 15 MiB companion build, with 5,504 output
rows and zero fallback bands. This is one on-camera run. To inspect a run, use **Setup Menu → Export log**
before standby or another merge. The worker keeps the latest result and
timings in memory. Only the manual command writes `Z72DGnnn.LOG`, including the
`[pixel_merge]` section, on the module card.

## Menu and output

Two rows were added to the merge **Output format** page, after the four legacy formats:

| Row | Format id (`pixel_merge.h`) | ps_core algorithm |
|---|---|---|
| TIF, NEFX, JPEG, DNG | `MERGE_TIFF` … `MERGE_DNG` | legacy merge, with the changes below |
| `DNG advanced: fast` | `MERGE_DNG_FAST` | `PS_ALG_FAST` |
| `DNG advanced: adaptive` | `MERGE_DNG_ADAPTIVE` | `PS_ALG_ADAPTIVE` |

- Legacy stays the default: the page still opens on row 0 (TIF), and the four legacy rows run
  the code of upstream, except for the points below.
- The scale follows the legacy rule: ×2 for 16 and 32 frames, ×1 for 4 and 8.
- Output: `X:\Synthesis\PSnnnnnn.DNG`, written through `PSnnnnnn.TMP` and renamed, like the
  other formats. It is LinearRaw 16-bit RGB, black 0, white 65535, written by `core/ps_dng.c`.
- On success the result screen says "Saved to memory card". ps_core does not use the lateral
  CA profile, so `*ca_status = MERGE_CA_NOT_USED` (appended to the CA status enum) and the
  menu treats it like `MERGE_CA_APPLIED`. Before this, `MERGE_CA_NO_PROFILE` made every
  advanced merge say "Saved without lens CA", which read like a missing correction.
- Frames that do not align are left out of the merge (`ps_job.frames_aligned`, returned by
  `merge_write_image` in `*used`). The result screen then shows:
  - no frame besides the reference aligned: "Frames not aligned, not saved"
    (`MERGE_ALIGN_ERROR`), second line `1/N`; nothing is written;
  - some but not all aligned: "Saved, not all frames aligned", second line `used/N`
    (instead of `100%`).
- The standard formats (TIF, NEFX, JPEG, DNG) merge every frame at its planned position. The
  shift that upstream measured with `merge_select_fit` is not applied any more (PRIOR_ART.md,
  F23); the desktop `legacy` mode keeps it as the baseline. Before the merge,
  `pixel_merge/placement.h` compares each frame with the first one at its nominal position and
  at the eight positions one raw pixel around it, in the first 64 bands.
  A frame that matches clearly better elsewhere in at least five of the eight columns counts
  as displaced, and the result screen shows "Saved, some frames misplaced" with `placed/N`.
  With little texture or much noise it stays silent.
- Robustness checks, each with its own result label (all formats unless noted):
  - **memory pre-flight** (advanced formats): before any card access, the smallest arena
    must fit pool 0 or pool 1 (see "Memory"), else `MERGE_MEMORY_ERROR`, "Not enough memory". The
    legacy formats also map their `MERGE_MEMORY_ERROR` to this label;
  - **mismatched series**: `merge_prepare` reads ISO, exposure time, aperture, focal length
    and lens model from the Exif IFD of every frame and refuses the set with
    `MERGE_SERIES_ERROR` (0x113), "Shooting settings differ", unless all match frame 0
    byte for byte (or are absent in all). Before, only frame 0 was read and its values were
    used for every frame (DNG tags, and ISO/exposure in each frame's `ps_frame_info` for
    the core's noise model);
  - **card read**: `MERGE_FILE_ERROR` (a NEF that cannot be found, opened or read) shows
    "Memory card read error" instead of the generic "Merge failed";
  - **leaving the progress screen cancels the merge** (`merge_stop_requested`, `job.c`: any
    other menu page, playback or shooting). A "Cancel" button under the percentage
    does the same with OK or a tap.
  - No battery pre-flight. The snapshot that `battery_percent` reads (`0x103f9a2b`) could be
    reused without new addresses, but there is no measured basis for a threshold (merge
    energy on the camera is unknown), the zh labels would need 电/電, which the stock face
    lacks (`battery_percent/glyphs.h` supplies them), and a power-off already cancels the
    merge and deletes the `.TMP` (`z72_photo_powering_off` in `merge_stop_requested`).
- `PS_ALG_HANDHELD` is not offered. Its alignment alone needs about 12.7 MB (see the memory
  table).

### Why format rows and not a saved setting
- `pixel_merge` has no settings file. Its only option mechanism is the format choice page:
  - rows are declared by the `formats[]`/`actions[]` arrays in `merge_menu_prepare`
    (`menu.c`);
  - the row count comes from `MERGE_FORMAT_END` (`MERGE_MENU_FORMAT_ROWS`).
- A persistent option would need `extension_settings` (`sdk/settings/extension_settings.h`,
  used by `pixel_shift/settings.c` for `PIXELDEV.CFG`) plus a new submenu page. That is more
  UI surface on unverified menu structures, for no gain over picking the row at merge time.
- With six rows, the page uses layout `0x1187c550`. This is the layout upstream uses for its
  six-row "Start delay" page (`pixel_shift/menu.c`, `pages[DELAY]`); the four-row layout was
  `0x1187c530`.
- The format labels are ASCII in all three languages (en, zh-Hans, zh-Hant). The two alignment
  status labels are translated like the other result labels (照片未对齐，未保存 / 已保存，有照片未对齐;
  相片未對位，未儲存 / 已儲存，有相片未對位) and use only characters that the upstream labels of
  this menu already use in the same language, so no new glyphs are needed from the native font
  or `menu_font`.
- The robustness labels reuse upstream wording or characters of rows drawn with the stock face
  (no `menu_font` fallback row), checked by script:

  | English | zh-Hans | zh-Hant | Source of the characters |
  |---|---|---|---|
  | Not enough memory | 内存不足 | 記憶體不足 | `ftp_upload/menu.c` ("4 MiB 内存不足") |
  | Memory card read error | 存储卡读取错误 | 記憶卡讀取錯誤 | `ftp_upload/menu.c`, same text |
  | Shooting settings differ | 照片拍摄设定不同 | 相片拍攝設定不同 | this menu, `custom_disp` (拍摄信息), `ftp_upload` (网络设定, 同名) |
  | Cancel | 取消 | 取消 | this menu (正在取消) |

## Files

| Path | Change |
|---|---|
| `extensions/plugins/pixel_merge/advanced.h` | **New.** HAL glue: `ps_source`, `ps_sink`, `ps_hal`, arena, `merge_write_advanced`. The arena ladder runs twice, first with `motion_pairs = 1`, then with 0 (see Memory). `local_motion` stays at its default 0. Lens metadata: `adv_dng_meta` fills the lens fields of `ps_dng_meta` and calls `ps_lens_apply`; `adv_lens_names` normalises the names for the legacy DNG. |
| `extensions/plugins/pixel_merge/output.c` | Includes `advanced.h`; dispatches the two new formats right after `merge_output_paths`; `merge_color.black4[4]` keeps the four RGGB MakerNote black levels (the legacy code averaged G1/G2); two extensions added, with a static assert. The legacy `MERGE_DNG` branch calls `adv_lens_names(&metadata)` before `merge_dng_header`. |
| `extensions/plugins/pixel_merge/metadata.h` | The tag reader is shared (`merge_read_tags`, same rules; non-ASCII tags may have count × size = the table size, so LensSpecification's 4 rationals fit). Six extra tags (0x10e, 0x13b, 0x8298, 0xA431, 0xA432, 0xA435) are read with the first frame into the module-static `merge_extra[6]` (390 bytes of BSS, not on the stack), spaces trimmed. The legacy TIFF/JPEG/DNG writers never see them. Series check: `merge_read_series` reads the five series fields of frames 1.. into the module-static `merge_series_scratch` (1,112 bytes of BSS), `merge_same_series` compares them with frame 0. |
| `extensions/plugins/pixel_merge/pixel_merge.h` | `MERGE_DNG_FAST`, `MERGE_DNG_ADAPTIVE` added before `MERGE_FORMAT_END`. `MERGE_ALIGN_ERROR` (0x112) and `MERGE_SERIES_ERROR` (0x113) appended to the status codes, `MERGE_CA_NOT_USED` to the CA status. `merge_write_image` has a `*used` output; `merge_status` has `used` and `frames`. |
| `extensions/plugins/pixel_merge/job.c` | The worker stores `used` and the set size for the result screen; both reset in `merge_output`. `merge_stop_requested` documents that leaving the progress screen cancels. |
| `extensions/plugins/pixel_merge/menu.c` | Format labels: two labels × 3 languages, two actions, `formats[]`/`actions[]` with a static assert, six-row layout. Alignment status: two labels × 3 languages appended after them, chosen from `result` / `used` / `frames`; `used/N` on the second line. Robustness: three labels × 3 languages appended (memory, card read, series). The percentage and set names are resource text (`z72_menu_dynamic_text`), because these pages do not draw the native text slots. The progress page has a "Cancel" button. Each format has a `?` help page. |
| `extensions/build_modules.py` | `pixel_merge/core/ps_{common,align,merge,dng,lens}.c` added to `z72_pixel_merge`. |
| `tools/z7ii_pixelshift/scripts/camera_glue_harness/` | **New.** Host harness (`run.sh`, `harness.c`, `harness.h`, `tailhash.c`) used for the checks below. Not part of ctest. `HARNESS_HEADER_OUT=path` saves the DNG header; `harness dng N NEF` runs the legacy DNG writer; `harness ALG N NEF NEF_1 ...` reads frames 1.. from other NEFs. `run.sh` ends with the robustness checks (`ROBUST_CHECK=0` skips them; `exif_patch.py` writes the changed-Exif copies) and the alignment status check (`ALIGN_CHECK=0` skips it). |
| `extensions/plugins/pixel_merge/core/` | The shared core (DESIGN.md). `ps_params` has `motion_pairs` (default 1) and `local_motion` (default 0) in former padding; `sizeof(ps_params)` stays 64 and no other offset moves. The glue sets neither. `ps_lens.{h,c}` (MIT) and the generated table `ps_lens_db.h` (**CC BY-SA 3.0**, Lensfun-derived); `ps_dng.{h,c}` has optional lens and serial fields ([LENS_METADATA.md](LENS_METADATA.md)). |

## The glue (`advanced.h`)

`advanced.h` is included by `output.c` after `nefx.h`/`dng.h`/`jpeg.h`, the way the
legacy writers are. It can therefore reuse the static reader and writer without copying
them: `merge_sources`, `merge_read_lossless`, `merge_codes`, `merge_huffman`, `merge_write`,
`merge_close_sources`, `merge_ratio`, `merge_nominal`.

### ps_source: `adv_read_rows`
- **Packed 14-bit NEF.** Random access by row:
  - `nx_read(file, strip + row*MERGE_ROW_BYTES, …)` then `nx_unpack_packed`
    (`sdk/core/nef_file.c`);
  - 10 rows per read, so the reads fit the legacy `MERGE_INPUT_BYTES` buffer.
- **Lossless NEF.** The format can only be decoded forward, from the strip start.
  - The legacy decoder state (`struct merge_lossless`: file offset, bit buffer and
    predictors) is a complete restart point when used with a fresh reader in random-access
    mode (`sequential = 0`). This is exactly what `merge_read_band` does for closed files.
  - The glue stores that state every 16 rows (`ADV_CHECKPOINT_ROWS`): 345 checkpoints ×
    36 B = 12.4 KB per frame, about 400 KB for 32 lossless frames.
  - A request that starts before the decoder position (the core's bands overlap by their
    halos) restarts from the nearest checkpoint at or before it. It never restarts from the
    strip start.
- **Edges.** Rows outside `[0, 5520)` replicate the edge row of the same CFA parity, as
  `ps_core.h` requires and as the desktop reader does.
- **File handles.**
  - With 4 frames or fewer, the handles stay open for the whole job, like the legacy
    `MERGE_KEEP_OPEN`. If an open fails, it falls back to the next mode.
  - Otherwise each `read_rows` call opens and closes the file (`card_open`/`nx_close`), like
    the legacy per-band reader.
- **Yield.** `merge_sleep(1)` every 128 decoded rows, which is about the legacy probe's
  rhythm (every 8 bands of 8 rows).
- **Errors.** A read failure records the legacy status (`MERGE_FILE_ERROR` or
  `MERGE_DECODE_ERROR`), which is then reported instead of the generic `PS_ERR_READ`.

### ps_sink: `adv_emit_rows`
- Rows go to `ps_dng_rows` (`core/ps_dng.c`), whose `write` callback is `merge_write`: 128 KiB
  chunks, cache clean `0x1034f9ed`, write `0x105bea79`.
- File create, close, rename and delete use the same calls as `merge_write_image`:
  `0x105beb2b`, `0x105be9dd`, `0x105beb5b` and `0x105beb81`.
- DNG metadata (`adv_dng_meta`):
  - Make, Model, dates, time zone, lens, exposure, f-number, ISO, program and bias come from
    the frame-0 `merge_metadata` read by `merge_prepare`;
  - ColorMatrix1 is the legacy `dng.h` D65 matrix;
  - AsShotNeutral is `wb[G]/wb[c]`, as in the legacy `dng.h`;
  - BaselineNoise is 1/√(frames per output sample), taken from a table (no float);
  - the remaining fields use the same defaults as the desktop tool's `nef_fill_dng_meta`.

### ps_hal
| Field | Implementation |
|---|---|
| `ticks_us` | `merge_tick() * 1000` (tick `0x1062e59d`, ms). Only used for profiling, and the glue passes no profile. |
| `cancelled` | the worker's `stop_requested` = `merge_stop_requested` (cancel flag, power-off, menu left). The core checks it with every yield and before every frame read, so a cancel is seen within one yield interval (below). |
| `progress` | core permille → menu percent with `merge_ratio`: alignment 0–400 → 5–24 % ("Aligning frames"), merge 400–1000 → 25–97 % ("Merging and writing"). 98/100 % at close/rename, as legacy. |
| `yield` | `merge_sleep(1)` (`0x103dc539`). The core calls it once per node row in the alignment and, in both passes, whenever about 16.8 M instructions of estimated kernel work have built up (`MG_POLL_WORK`, `PSA_POLL_WORK`), so a merge no longer runs a whole band (up to 4.7 G instructions) without yielding. Longest measured interval: 28.7 M instructions (RESULTS.md, "Yield and cancel interval"). |

### Frame info and initial guess
- Geometry comes from `nef_file.h`: 8288 × 5520, active area at 16/8, 8256 × 5504.
- `white` = 16383 (`ADV_WHITE` = `PS_Z7II_WHITE`, the measured clip level of both 14-bit
  modes; RESULTS.md, "Clip level"). `black[4]` are frame 0's MakerNote values. `merge_prepare` already
  requires every frame to have the same R / mean G / B black levels, and now the same ISO,
  exposure time, aperture, focal length and lens model, so frame 0's ISO and exposure are
  valid for every `ps_frame_info`.
- `wb_q10` holds the multipliers relative to green: `merge_ratio(wb*1024, wb_G)`.
- `recorded_dx/dy_q8` = MakerNote 0x54 position in sixteenths (`merge_position_axis`) × 16.
- `init_dx/dy_q8`:
  - by default, the legacy nominal plan (`merge_nominal_offset` × 16, identical to the
    desktop `nominal_shift`);
  - replaced by the recorded 0x54 difference when both frames have it and it is within
    1 raw px of nominal, as in `merge_align` and the desktop `burst_initial_guess`.
- `PS_ERR_ALIGN` (no frame besides the reference aligned) fails the merge with
  `MERGE_ALIGN_ERROR` and its own label. A DNG of the reference frame alone holds nothing the
  original NEF does not, and under a merge name it would pass for a pixel-shift result, so it
  is not saved; the failure comes from pass 1, before the output file exists, so nothing is
  left on the card. The desktop `merge` does the same (exit status 3).
- With some frames aligned the merge is saved: it is a real merge of the captured frames,
  only with less resolution and noise gain than the full set, and dropping it would lose
  usable data. The result screen says so ("Saved, not all frames aligned", `used/N`).

### Order of operations (`merge_write_advanced`)
0. `merge_write_image` runs the memory pre-flight (`adv_preflight`) before `merge_prepare`:
   if the smallest arena cannot fit, `MERGE_MEMORY_ERROR` with no file opened.
1. `merge_prepare` (legacy) has already run: layout, colour, metadata, per-frame position and
   the series check. `merge_output_paths` (legacy) has already run too.
2. Glue buffer from `nx_alloc`: input (`MERGE_INPUT_BYTES`), lossless checkpoints, DNG header
   scratch (`ps_dng_header_bytes`, about 1.7–2.4 KB).
3. Arena: see "Memory" below. If none fits: `MERGE_MEMORY_ERROR`, nothing written.
4. `ps_job_prepare`, then `ps_align`. This runs **before** the output file is created, so a
   cancel or a failure in pass 1 leaves nothing on the card.
5. Create `.TMP`, `ps_dng_begin`, `ps_merge` (rows stream to the card), `ps_dng_end`.
6. Close the sources, free the arena and glue, close the file, then either rename it or, on
   any error or cancel, delete `.TMP`.

Error mapping:

| ps_core result | merge status |
|---|---|
| `PS_ERR_MEMORY` | `MERGE_MEMORY_ERROR` |
| `PS_ERR_CANCELLED` | `MERGE_CANCELLED` |
| `PS_ERR_READ` | the reader's own status, or `MERGE_FILE_ERROR` |
| `PS_ERR_WRITE` | `MERGE_OUTPUT_ERROR` |
| `PS_ERR_ALIGN` | `MERGE_ALIGN_ERROR` (no file created) |
| anything else | `MERGE_LAYOUT_ERROR` |

### Card faults and power loss
- The frames are opened read-only (`card_open`, mode 0). The only read/write open is
  `nx_open` of the module's own `.TMP` (NEFX preview); create, rename and delete only name
  `X:\Synthesis\PSnnnnnn.*`. No case of the fault tests made a write-capable access to
  `\DCIM\` or changed a source NEF.
- A failed or cancelled merge deletes its `.TMP`. After a card removal or a power loss the
  delete cannot run, so a `.TMP` stays (up to the full output size: 272 MB at ×1, 1.09 GB at
  ×2; not shown in playback). `merge_output_paths` now deletes such a file when it finds a
  `.TMP` without its final name, and reuses the name. Only this worker writes these names
  and only one merge runs at a time. Before, stale files stayed for good, and once the 100
  names of a source number were taken, the merge of that series failed at once with "Merge
  failed". A power loss between close and rename leaves a complete DNG as `.TMP`; it is
  deleted the same way (the NEFs are unchanged, so the series can be merged again).
- A full card is found only when a write fails, after the alignment; it shows "Merge failed"
  and leaves no file. No known firmware call reports the free space beforehand.
- A transient read error inside `merge_prepare` shows "Merge failed" instead of "Memory card
  read error" (the layout reader cannot tell a failed read from an unknown layout); a
  removed card shows "Memory card read error". A failed name probe of an existing
  `PSnnnnnn` output makes the merge reuse that name; the rename then fails ("Merge failed")
  and the earlier output is kept.

## Lens metadata

Details, sources and the opcode math are in [LENS_METADATA.md](LENS_METADATA.md), section
"Lens metadata in the pixel-shift DNG". What the camera side does:

- **Where the values come from.** The camera's existing metadata path: `merge_read_layout`
  (`output.c`) calls `merge_read_metadata` (`metadata.h`) for the first frame while the NEF is
  open. It already copied Exif LensMake/LensModel, FocalLength and FNumber
  (`merge_metadata_tags`); it also reads ImageDescription, Artist, Copyright (IFD0) and
  BodySerialNumber, LensSpecification, LensSerialNumber (Exif) into `merge_extra`. No new
  firmware call, address or property ID is used: only `nx_entry`/`nx_read`/`nx_directory`.
  The Nikon MakerNote LensData (LensID) is not read: it is encrypted.
- **Per-shot lens data.** `merge_read_layout` also takes the 0xc7d5 NikonNEFInfo entry of the
  raw SubIFD with `nx_entry` while `nx_scan` still holds that directory (first frame only,
  the same entry the legacy `merge_ca_read` uses), then, after `merge_ca_read`, reads the
  value with `nx_read` into `nx_scan` (64-byte aligned, 2,048 bytes; 448 bytes on the Z 7II)
  and hands it to the core's `ps_lens_shot_parse` (`metadata.h` `merge_read_lens_shot`,
  module-static `merge_lens_shot`, 64 bytes of BSS). Nothing else is read and no firmware call
  is added. `merge_read_note` reloads `nx_scan` itself, as it did after `merge_ca_read`.
  The parser reads bytes one at a time, so it does not depend on unaligned word loads.
- **Advanced DNG** (`adv_dng_meta`): the fields go into the static `adv_meta`, then
  `ps_lens_apply_shot(ps_lens_find(LensModel, 0, FocalLength, FNumber), &merge_lens_shot,
  meta)` normalises the names, sets LensSpecification, drops a constant lens serial (Viltrox
  35 mm: 20013077; zeros for every lens) and writes OpcodeList3. When the first frame's
  NEFInfo has usable VignetteInfo and/or non-zero DistortionInfo, FixVignetteRadial and/or a
  one-plane WarpRectilinear2 come from it, for any lens (the Nikkor samples: both, 268
  bytes); otherwise from the table: for the 14 mm, FixVignetteRadial (picked by the shot's
  FNumber) and an optional WarpRectilinear2, 268 bytes; for the 35 mm, FixVignetteRadial
  alone, 76 bytes. A three-plane WarpRectilinear2 for lateral CA is written
  once the table has that data (`PS_DNG_OPCODE_LIST3_MAX` = 576 bytes inside `ps_dng_meta`,
  about 1 KB on ARM). The header is sized by `ps_dng_header_bytes` (2,156 / 2,160 bytes
  fast / adaptive for the Viltrox 14 mm test case at f/8, 1,964 / 1,968 for the 35 mm at
  f/1.2). The DNG pixel data is unchanged (opcodes are metadata only).
- **Legacy DNG** (`dng.h`): only LensMake/LensModel are replaced, through the same `metadata`
  fields it already writes, so its fixed 2,048-byte header layout and static asserts are
  unchanged (the names are shorter than the 64-byte field maximum it budgets for). It gets no
  opcode: it applies the Nikon lateral CA to the pixels. TIFF, JPEG and NEFX outputs are
  unchanged.
- **Cost.** `ps_lens.o` 10,684 bytes of text including the table and the per-shot
  conversion (6,338 before it); `ps_dng.o` 2,945; no data/BSS in the core; `merge_extra`
  390 bytes, `merge_lens_shot` 64 bytes and `adv_meta` about 1 KB of module BSS.

Checked in `camera_glue_harness` with a copy of `Z72_0031.NEF` whose Exif was changed by
exiftool to a Viltrox AF 14mm f/4.0 Z at 14 mm, f/8, serial 0, padded Copyright (a temporary
copy): the advanced header (fast and adaptive x1) carries LensMake "Viltrox", LensModel
"Viltrox AF 14mm f/4.0 Z/FE", LensInfo and LensSpecification 14 14 4 4, BodySerialNumber and
CameraSerialNumber 6000842, the trimmed Copyright, no Artist (all spaces), no LensSerialNumber,
and an OpcodeList3 byte-identical to the desktop tool's for the same file. `exiftool
-validate` is OK on that header padded (sparse) to the full file size; LibRaw opens it. The
legacy DNG header has the normalised names; the unmodified Nikkor file keeps NIKON /
NIKKOR Z 24-70mm f/2.8 S. Pixel hashes are unchanged (below).

The unmodified samples check the per-shot path: with `COMPARE=1` the harness saves both DNG
headers and `lens_tags.py` compares LensMake, LensModel, LensInfo, LensSpecification and
OpcodeList3. For `Z72_0027.NEF` and `Z72_0031.NEF`, fast and adaptive, all five are
byte-identical to the desktop tool's; OpcodeList3 is FixVignetteRadial + WarpRectilinear2 from
each file's own NEFInfo (268 bytes), header 2,180 / 2,184 bytes.

## Memory

### What ps_core asks for
`ps_job_memory` for the Z 7II geometry (computed on the host with the current core). The
values are MB (10^6 bytes) and barely depend on the frame count (4 to 32 frames add less than
0.1 MB):

Values of the first core version, before the gap fixes, in brackets.

| algorithm | scale | band 64 (auto) | 32 | 16 | 8 |
|---|---|---|---|---|---|
| fast | ×1 | 23.0 | 13.8 | 9.2 | 6.9 |
| fast | ×2 | 33.3 | 19.2 | 12.1 | 8.6 |
| adaptive | ×1 | 33.1 (29.3) | 20.8 (17.9) | 14.6 (12.1) | 11.6 (9.3) |
| adaptive, `motion_pairs = 0` | ×1 | 30.1 | 18.3 | 12.5 | 9.5 |
| adaptive | ×2 | 40.3 (37.4) | 24.6 (22.1) | 16.8 (14.5) | 12.9 (10.7) |
| adaptive, `motion_pairs = 0` | ×2 | 37.8 | 22.4 | 14.7 | 10.9 |
| handheld (not offered) | ×1 | 47.3 (41.9) | 35.0 (30.5) | 28.9 (24.8) | 25.8 (21.9) |

Exact bytes for adaptive ×1: 33,101,952 at band 64, 11,575,232 at band 8 and 9,519,744 at
band 8 without pairs (checked in the glue harness). The dark-signal β fit does not change the
table: it reuses the block scratch that `ps_align` already reserves. The frame brightness
equalisation (RESULTS.md, "Frame brightness") adds 68,608 bytes to every entry: the
reference block means (6 bytes per 64 × 64 raw px block) and one block row of sums in the
`ps_align` scratch, plus the gains in `ps_state` (before it: adaptive ×1 33,033,344,
11,506,624 and 9,451,136 bytes).

The local motion search (off in the camera) would add per band the tile offsets (2 × int16
per 16×16 px tile) and one scratch byte per tile, no frame rows: +10.6 to +18.3 KB (for
example adaptive ×1 33,032,320 → 33,050,624 bytes at band 64). With `local_motion = 0` the
merge neither runs the search nor reserves those arrays.

Stack: every native task the module starts (`merge_worker`, `menu_watcher`, `lx_worker`) has
the 8192-byte stack that `z72_native_task_start` sets (`sdk/core/native_task.h`).
`tools/z7ii_pixelshift/scripts/check_stack.sh` bounds each task statically (module flags,
`-fstack-usage`, call graph with every indirect call resolved; see Checks run).

The same-site motion test (`ps_merge.c`, RESULTS.md gap G1) adds a second frame buffer
(about 2–2.5 MB at these band heights; more for handheld, whose frame buffer is taller) plus
about 0.3 MB of per-band maps. With `motion_pairs = 0` only the maps remain: frames that are
same-site with the reference are still tested, the pairs between two other frames are not
(on the chart that keeps the motion gain at 8 and 32 frames but loses most of it at 16).

Most of it is the u32 num/den accumulator, `band_rows × out_w × 24` bytes. This is a core
matter, not a glue one: it belongs to `core/`, and this file does not change it.
The glue adds:
- about 146 KB of input buffer;
- 12.4 KB per lossless frame of checkpoints;
- the DNG header.

### What the camera has
- **Not measured on hardware.** No upstream document gives the free heap in playback/menu
  state. `DESIGN.md` notes that the heap is not queried by the merge and that the legacy
  merge peaks at about 11 MB.
- **Emulated camera** (qemu-expeed `z7ii`, firmware C 1.70, r5 host; `EMULATION_Z7II.md`,
  "Module boot test"): a 320-byte probe module run by the host's loader read, in live view
  after boot, pool 0 = 15,993,336 bytes free (largest block 15,916,440) and pool 1 =
  22,233,024 bytes free (largest block the same). The module itself lives in pool 0 (the
  full build had 6,619,848 bytes of image and BSS on v0.33.0), which left about 9.37 MB there
  (10,969,356 bytes and about 5.0 MB after the merge with v0.41.0,
  11,216,460 bytes and about 4.8 MB with v0.42.0): less
  than the smallest adaptive ×4 arena (9,519,744 bytes) plus the 2 MiB reserve, so with the
  pool 0 ladder alone the emulated camera shows "Not enough memory" for both advanced
  formats. How close the emulated heap is to a real body's is not known.
- Upstream code does query the pools. `movie_raw/record.c` (`reserve_prefetch_buffer`,
  output slots), `movie_raw/movie_raw_nef_stream.h` and
  `movie_slow_shutter/movie_slow_shutter_frames.h` all read `WORD(0xb1f7cbac + 20*pool)` and
  call `0x10104788(id, info)`:
  - `info[1]` nonzero = unusable;
  - `info[2]` = free bytes;
  - `info[3]` = largest block;
  - they keep 0x80000 (512 KiB) to 0x200000 (2 MiB) of headroom.
- `movie_raw_nef_stream.h` sizes two slots of at least 6 MiB each from pool 0, so pool 0 can
  exceed 12 MB in movie mode. Nothing shows the same in the merge menu.

### What the glue does
- For band heights 64 (core auto), 32, 16 and 8, in that order, first with `motion_pairs = 1`
  and then, if none fits, again with `motion_pairs = 0`:
  1. compute `ps_job_memory`;
  2. check pool 0, then pool 1, with the query above: the largest block must hold the request,
     and the free bytes must exceed it by 2 MiB (`ADV_POOL_RESERVE`, the movie_slow_shutter
     value);
  3. if both hold, allocate there with `0x1034fe31(bytes, pool)`, the allocator behind
     `nx_alloc` (pool 0) that `movie_slow_shutter_frames.h` and `movie_raw/record.c` also use
     for pool 1.
- The first band height that both passes the check and allocates is used.
- If the query itself is unavailable (`id <= 0` or a nonzero return), the pool 0
  allocation alone decides; pool 1 is then not tried.
- Pool 0 is always tried first, so wherever the arena fitted pool 0 before, the band height
  and the output are unchanged. The glue buffers (input, checkpoints, DNG header) stay in
  pool 0.
- If no band height fits, the merge fails cleanly with `MERGE_MEMORY_ERROR` before anything
  is written.
- Pre-flight (`adv_preflight`, before any NEF is opened): `ps_job_memory` depends only on the
  frame geometry, which is fixed, so the smallest arena of the ladder (without motion pairs)
  is known up front. It passes when pool 0 holds the arena in its largest block and, in
  its free bytes, the arena plus the glue input buffer and lossless checkpoints for an
  all-lossless series (the DNG header, a few KiB, is left to the later checks) plus
  `ADV_POOL_RESERVE`; or when pool 0 holds the glue that way and pool 1 the arena. That is
  the same condition the ladder applies after the glue allocation, so the pre-flight only
  refuses sets the ladder would refuse later, after reading every NEF header (harness:
  adaptive ×4 refused at 10 MiB both ways, merged at 12 MiB with 8-row bands; with the
  emulator's pools, about 9.37 MB in pool 0 and 22,233,024 bytes in pool 1, merged in pool 1
  with 16-row bands, same pixels; pool 0 alone refused).
- Smallest arenas, at band 8: 6.8 MB (fast ×1) and 10.8 MB (adaptive ×2 without motion
  pairs; 10.7 MB in the first core version). The legacy merge already runs with about
  11 MB.

### Cost of smaller bands
- Each band re-reads a halo of about 20 raw rows per frame, plus the displacement spread.
- On the host, for 4 frames, lossless, fast ×1, total card bytes read relative to one pass
  over all frames:
  - band 64: 2.87×;
  - band 16: 3.65×.
  - The two passes are counted: alignment reads each frame once.
- The legacy merge reads each frame about once (plus the top 512 rows twice).

## Checks run

Run on macOS with Homebrew LLVM/LLD for the module and Apple clang for the host harness.
Values are for the current tree; the history of a value is given only where it explains a
change.

| Check | Command | Result |
|---|---|---|
| Module build | `python3 extensions/build_modules.py --output OUT.bin` with Homebrew `llvm` and `lld` on `PATH` (Apple clang cannot build the upstream module, see the tool README "Module image check") | OK, 0 warnings. With clang 23.1.7: 729,484-byte file (limit 4 MiB), image + BSS 6,622,284 (limit 12 MiB), BSS 5,902,028. For scale: upstream 654,548 bytes; the core and glue first added about 43 KB, the gap fixes, β fit and local search about 6.5 KB, the lens metadata and its opcodes about 7 KB, the per-shot NEFInfo lens data 4,416 bytes plus 64 bytes of BSS, and the separate `z72_lens_exif` feature 4,372 bytes plus 14,680 bytes of BSS. |
| Module image, loader rules and start-up labels | `tools/z7ii_pixelshift/scripts/module_image/run.sh` | header, CRC, 2,291 sorted in-image relocations, entry `z72_main`, every `z72_feature` word a module pointer; 11 corrupted copies refused; same structure as `releases/latest/Z72APP.BIN`. Loaded as the host does on emulated Cortex-A7 and Cortex-A9: label tables of all 41 features in 36 languages built without a NULL entry, identical on both cores. |
| `ld.lld --no-undefined` | run by `tools/module.py` inside the build above | passes (the build fails otherwise) |
| Undefined externals of the pixel_merge + core objects | same flags, `-fstack-usage`, then `llvm-nm -u` minus the symbols they define | only SDK symbols (`nx_*`, `pixel_nef_path`, `z72_*`) and `__aeabi_memcpy4`/`__aeabi_memclr8`, both defined in `sdk/core/runtime.c` and already used by the upstream `output.c`. No `__aeabi_*div*`, no soft-float helper, no `memcpy`/`memset`. |
| VFP/NEON and `udiv`/`sdiv` instructions | `llvm-objdump -d` on the same objects | 0 in every object |
| Core rules | `tools/z7ii_pixelshift/scripts/check_core.sh` | `check_core: OK (5 objects)`, core text 65,029 bytes (`ps_lens.o` 10,722 with its table and the per-shot conversion, `ps_dng.o` 2,957). The merge and alignment part grew from 39,935 bytes (first version) to 46,443 (gap fixes, β fit, local search code), 49,592 (clip level) and 51,646 (frame brightness gain); the affine fit precision change brought it to 51,344, and the small fixes (LensInfo 0/0, DistortionCorrection Off, `ps_noise_profile` exported) to 51,342 (`ps_align.o` −2 bytes; outside it `ps_lens.o` +30 and `ps_dng.o` +12). |
| Desktop tests | `ctest` in `tools/z7ii_pixelshift/build` | all pass, 0 warnings on a clean rebuild (see the tool README) |
| Reader equivalence | `camera_glue_harness/run.sh` on `Z72_0027.NEF` (lossless) and `Z72_0031.NEF` (packed), 4 frames | 232 `adv_read_rows` calls (forward chunks, overlapping bands with halos, rows outside the strip, random jumps, frames interleaved) compared byte for byte with the desktop `nef_read_rows`: **0 mismatches** for both |
| End-to-end vs desktop tool | harness `merge_write_image(MERGE_DNG_FAST/ADAPTIVE)` vs `z7ii-pixelshift merge --files N×4 --algorithm …`, FNV-1a 64 of the DNG pixel data (`COMPARE=1`) | identical: lossless fast ×1 `7c1092be1178b1cb`, lossless adaptive ×1 `5dcf83c0cbd1e5ab`, packed fast ×1 `819e782fb91664b1`, packed adaptive ×1 `81e2a6a3301cc419`. `fast` hashes have not changed since the first version (which also matched lossless fast ×2 with 16 frames, per-call open path, `27e6ebf1932533a4`); the `adaptive` hashes changed with the gap fixes and with the β fit (the β of the real frames changed), never with the local search (identical frames: no tile is searched), the lens metadata or the per-shot lens data. Camera and desktop headers differ only in the Software string; the lens tags, OpcodeList3 included, are compared by `lens_tags.py` and identical for both samples. With the Viltrox 14 mm copy of `Z72_0031.NEF` (f/8): same pixel hashes, header 2,156 / 2,160 bytes, OpcodeList3 = FixVignetteRadial (flags 1, 56 parameter bytes) + WarpRectilinear2 (flags 1, 176 parameter bytes), 268 bytes, byte-identical to the desktop tool's. With a Viltrox 35 mm copy (f/1.2): same pixel hashes, header 1,964 / 1,968 bytes, OpcodeList3 = FixVignetteRadial only, 76 bytes, byte-identical to the desktop tool's. DNGBackwardVersion 1.3.0.0. |
| Band ladder | harness with pool 0 reporting a given free size (`HARNESS_POOL_FREE`, MiB; arenas in 10^6 bytes) | fast: 16 / 12 / 9 MB → band 32 / 16 / 8, 5 MB → `MERGE_MEMORY_ERROR` (0x10e), nothing written. Adaptive ×1 (packed, 4 frames): 16 MiB → band 16 with pairs (14.6 MB arena), 14 and 13 MiB → band 8 with pairs (11,505,600 bytes), 12 MiB → band 8 without pairs (9,450,112), 11 and 10 MiB → `MERGE_MEMORY_ERROR`; pixel hash the same in every successful case (identical frames, so the motion test never fires). In the first core version adaptive band 8 needed 9.3 MB, which would still have fitted at 11 MiB. |
| Alignment status | `camera_glue_harness/run.sh` step 4 (`COMPARE=1`, 4 frames, both NEFs): frame 0 = the NEF, other frames = `SYN_00.NEF` of `z7ii-pixelshift synth --scene chart` (another scene) | None aligned: `status=0x112` (`MERGE_ALIGN_ERROR`), `used=1/4`, nothing written, no file created; desktop `merge` exit 3. Last frame from the chart: `status=0`, `used=3/4`, pixel hash camera == desktop: packed fast `788219f7c827ccf4`, packed adaptive `fa091a2668245535`, lossless fast `2e3058a518690cbf`, lossless adaptive `1a620a72fe97d096` (the lossless run mixes lossless and packed frames). Full-set hashes unchanged. |
| Robustness | `camera_glue_harness/run.sh` step 5 (`ROBUST_CHECK=1`, default), 4 frames, both NEFs, with `COMPARE=1` | 21 cases OK per NEF. Pool 4 MiB (fast, adaptive) and 10 MiB (adaptive): `status=0x10e`, `opens=0 reads=0`. Pool 12 MiB: `status=0`, band 8, pixel hash unchanged; pool 1 GiB: hash unchanged. Last frame a copy with ISO, exposure time, aperture, focal length or lens model changed (`exif_patch.py`): `status=0x113`, written 0, for fast, adaptive and legacy DNG. Missing frame file: `status=0x10c`. Every successful advanced run reports `ca=4` (`MERGE_CA_NOT_USED`). Full-set and alignment-status hashes unchanged. The `movie_open_gate` compile errors and the `__aeabi_memcpy` link error once seen here came from Apple clang 17 (they occur at upstream `3fa532f` too); with upstream LLVM clang the whole module builds and links (Module build row). |
| Cancel | harness cancel at 10 % (alignment) and 50 % (merge) | `MERGE_CANCELLED` (0x110). At 10 %: no file created. At 50 %: `.TMP` deleted. |
| Card and power faults | `tools/z7ii_pixelshift/scripts/card_fault_harness/run.sh` with `FULL=1` (`faults.py` on `card_sim`), both NEFs | 216 scenarios, 0 failures, no hang: fast/adaptive ×4 packed, fast ×4 lossless, fast ×8 packed, legacy DNG/TIF/JPEG ×4. Error, short transfer, card removal and power loss at frame reads (prepare, alignment, merge pass, last band), `Synthesis` lookup, name probe, create, DNG header with opcode list, first/middle/last strip, close and rename; card full with 0 B, inside and at the end of the header, header + 1, mid-strips, 1 byte short (all `MERGE_OUTPUT_ERROR`, no file left) and exact fit (saved, identical); cancel at 22 stop polls of fast ×4 from the first to the last of 8,051 and at 4 polls in each other configuration (`MERGE_CANCELLED`, nothing left; one poll after the last: saved). Every saved output is byte-identical to the fault-free one, no `\DCIM\` path was opened for writing and both source NEFs kept their SHA-256. After a removal or power loss the `.TMP` stays and the next merge deletes it and saves under the same name; before the stale-name fix it stayed and the next merge used the next name, and with all 100 names taken the merge failed (`0x10f`). With an earlier `PS000002.DNG` whose name probe fails, the merge ends with `0x10f` and the earlier file is unchanged. |
| Stack | `tools/z7ii_pixelshift/scripts/check_stack.sh` (all module units, module flags, `-fstack-usage` + call graph from disassembly and IR; recursion, dynamic frames and stack realignment checked; firmware calls charged 2,048 B each, 1,024 B margin) and `emu/stack_hwm.sh` (painted stack on emulated Cortex-A9/A7) | Task stack 8,192 B (`native_task.h`). `merge_worker`: 2,160 B of module stack at the deepest card read (`merge_worker` 24 → `merge_write_image` 368 → `merge_write_advanced` 112 → `ps_align` 544 → `psa_frame_pass` 608 → `psa_advance` 136 → `ps_read` 32 → `adv_read_rows` 48 → `adv_decode` 112 → `merge_read_lossless` 96 → `nx_read` 32 → `nx_read_current` 48), worst 4,208 of 7,168 B allowed; `menu_watcher` 8 B; `lx_worker` 320 B. No recursion, no dynamic frame. Before the stack fixes (RESULTS.md, "Task stack budget") the same card read was 4,400 B deep: `merge_write_image` held 2,616 B (metadata and TIFF header locals, 64-byte stack realignment) and `psa_noise_estimate` 1,184 B. Emulator, `ps_core` only: `ps_align` 1,340 B measured / 1,376 B static, `ps_merge` 1,544 / 1,544 B, the same for fast and adaptive, ×1 and ×2, 4 to 32 frames. The firmware's own stack use under the module calls is not known. |

The end-to-end inputs are the same NEF repeated 4 or 16 times, because no real pixel-shift
series is available. These runs check that the camera glue reads, sizes, streams and
finishes exactly like the desktop tool. They say nothing about image quality.

## Limits of the original advanced DNG checks

- The original hardware checks left several items open
  - the alignment status, memory, card read and series labels, and the
    `used/N` second line;
  - task stack headroom inside the firmware calls (the module part is bounded by
    `check_stack.sh`; each firmware call is assumed to need at most 2,048 B);
  - the pool 0 and pool 1 queries in menu/playback state and the heap actually free there
    (measured only in the emulator, see "What the camera has");
  - the behaviour of `nx_alloc` near exhaustion.
- **Run time on the camera.** The core has not been timed on the Cortex-A9/A7 master cores.
  - Host figures (Apple silicon, one thread): 4–11 s for 4 frames ×1, and 33–77 s for 16
    frames ×2 with per-call opens. Most of the 16-frame time is file reopening and lossless
    re-decoding.
  - The camera is much slower. The legacy 4-frame TIF already takes about 74 s there
    (project figure).
  - ps_core's per-sample work (2×2 or 3×3 window, robustness and tensor in adaptive) is
    several times the legacy work, so expect minutes to tens of minutes. Stay on the progress
    screen to let the merge finish. `menu_watcher` refreshes the standby timer.
- I/O amplification on the card: 2.1× (packed) to 2.9× (lossless) at band 64, versus about
  1× for legacy. A row cache in the glue, or larger bands, would reduce it, but either costs
  memory.
- Output file size: same as the legacy DNG, 272 MB at ×1 and 1.09 GB at ×2. It is under the
  4 GiB FAT limit, but card space is not checked beforehand (legacy does not check it either).
- `PS_ALG_HANDHELD` is not wired. It does not fit the memory budget above.
