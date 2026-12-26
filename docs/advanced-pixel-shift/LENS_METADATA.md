# Viltrox lenses and RAW metadata on the Nikon Z 7II

Target body: **Nikon Z 7II** (Exif Model `NIKON Z 7_2`, firmware C 1.70), full-frame
35.9 x 23.9 mm sensor, NEF raw 8288 x 5520 with the image area 8256 x 5504 (exactly 3:2) at
left 16, top 8. Every table, opcode and plugin described here is for that body only.

Two parts of this branch deal with lens metadata:

- **`lens_exif`** (in-camera, opt-in): fills missing or blank Exif LensMake in newly saved
  NEFs and blank LensMake in JPEGs with room for the value. Both paths read the brand from
  LensModel. [Filling the lens brand on camera](#filling-the-lens-brand-on-camera-lens_exif)
- **Pixel-shift DNG lens metadata** (camera glue and desktop tool): the "DNG advanced" output
  carries normalised lens names, LensInfo, serial numbers and, when correction data exists,
  a DNG OpcodeList3. See [Lens metadata in the pixel-shift DNG](#lens-metadata-in-the-pixel-shift-dng).

Lens calibration (measuring vignetting, TCA and distortion on the Z 7II and turning them into
Lensfun data) is in [LENS_CALIBRATION.md](LENS_CALIBRATION.md).

## Contents

1. [Supported lenses](#supported-lenses)
2. [Filling the lens brand on camera (`lens_exif`)](#filling-the-lens-brand-on-camera-lens_exif)
3. [Lens metadata in the pixel-shift DNG](#lens-metadata-in-the-pixel-shift-dng)
4. [Colour (camera matrices, not lens)](#colour-camera-matrices-not-lens)
5. [Open items](#open-items)
6. [Reference: how a Z 7II NEF records lens data](#reference-how-a-z-7ii-nef-records-lens-data)
7. [Reference: correction data sources and licences](#reference-correction-data-sources-and-licences)
8. [Reference: reader support and opcode math](#reference-reader-support-and-opcode-math)
9. [Reference: relevant upstream code](#reference-relevant-upstream-code)

## Supported lenses

| | 35 mm | 14 mm |
|---|---|---|
| Product | **Viltrox AF 35mm F1.2 LAB Z** (Z version announced 2025-12-17; FE version April 2025). [viltrox.com](https://viltrox.com/products/af-35mm-f1-2-z), [PetaPixel 2025-12-17](https://petapixel.com/2025/12/17/the-excellent-viltrox-35mm-f-1-2-lab-is-now-available-for-nikon-z) | **Viltrox AF 14mm F4.0 Air Z**. [viltrox.com](https://viltrox.com/products/af-14mm-f4-0-z) |
| Mount | Nikon Z, full frame | Nikon Z, full frame (an FE version also exists) |
| Focal / aperture | 35 mm prime, f/1.2 to f/16 | 14 mm prime, f/4 to f/16, 7 blades, 112.6° angle of view |
| Optics | 15 elements / 10 groups (5 ED, 3 HR, 2 UA) per Viltrox | 12 elements / 9 groups (4 ED, 2 HR, 2 aspherical), close focus 0.13 m, about 170 g, 58 mm filter ([OpticalLimits FE review](https://opticallimits.com/sony/sony-fe-full-format/viltrox-af-14mm-f-4-fe-air-review)) |
| Body Exif LensModel | `Viltrox AF 35mm f/1.2 LAB Z`; older lens firmware `Viltrox AF 35mm f/1.2 Z` | `Viltrox AF 14mm f/4.0 Z` |
| Body Exif LensMake | empty | empty |
| LensSpecification | 35 35 1.2 1.2 | 14 14 4 4 |
| LensSerialNumber | 20013077 on every copy seen (a constant, not a serial) | 0 |
| Nikon LensData 0x30 LensID | 2820 (0x0B04), shared with the Viltrox AF 16mm F1.8 Z | unknown |
| Free correction data | none published; vignetting converted from the lens's own data in Z 8 NEFs (this project, CC BY-SA 3.0) | Lensfun ptlens distortion (measured on a Z6III); vignetting measured for this project on a Sony ILCE-7 raw (CC BY-SA 3.0) |

### Lens identification sources

No openly licensed NEF exists for either lens (raw.pixls.us, Wikimedia Commons, Flickr CC and
review sites were searched). The strings above come from:

- 35 mm: camera-original Nikon Z 8 JPEGs with MakerNotes intact from the
  [Photography Blog sample images](https://www.photographyblog.com/reviews/viltrox_af_35mm_f1_2_lab_review/sample_images)
  (lens firmware 261; Exif LensModel, LensInfo 35 35 1.2 1.2, LensData 0x0098 v0802 with
  LensID 2820), and Flickr EXIF pages of Z bodies (the older string, serial 20013077 on every
  body). These JPEGs were taken with AutoDistortionControl On and VignetteControl Normal, so
  they cannot be used to build a profile. In them the MakerNote LensData f-number does not
  match the ExifIFD FNumber (8 against 8.98, 9 against 5.66, 11 against 12.7), so only the
  ExifIFD FNumber is used.
- 14 mm: Flickr EXIF pages of Z bodies (LensModel, LensSerialNumber 0, LensInfo 14mm f/4).
  Adobe profiles built from its NEFs show radial 0/0/0 and a flat vignette, so the lens
  apparently sends no correction data. The FE version on Sony bodies does report vignetting,
  distortion and CA tables (ARW VignettingCorrParams etc.).
- exiv2 `src/nikonmn_int.cpp` (main) maps 2820 to "Viltrox AF 16mm F1.8" and 2822 to
  "Viltrox AF 20mm F2.8"; ExifTool 13.66 has no Viltrox entry in its Nikon Z lens table.

Both lenses' strings still have to be confirmed on a Z 7II NEF of each lens
(`exiftool -a -G1 -LensModel -LensID -LensSpecification FILE.NEF`). Matching ignores ASCII
case, spaces and `/`, so small spelling differences do not break it.

### Lens data measured on other Z bodies

The only free distortion data for the 14 mm (Lensfun `misc.xml`) was measured on a Nikon
Z6III. It applies unchanged to the Z 7II: same Z mount and flange distance, same full-frame
format (crop factor 1.0 in Lensfun for both bodies) and the same 3:2 aspect, so Lensfun's
normalised radius (half the short side for `ptlens`, half the diagonal for `pa`) falls on the
same physical point of the image circle. The conversion uses the Z 7II's own image area,
8256 x 5504 (16512 x 11008 at 2x). Sensor stack (cover glass) differences between bodies are
not modelled by Lensfun either.

## Filling the lens brand on camera (`lens_exif`)

Feature `z72_lens_exif`. **Off by default.**

### What it does

With **Fill photo lens brand** enabled, the worker fills standard Exif `LensMake`
(0xa433) when it is missing or blank. It matches an explicit brand at the start of
the camera's `LensModel`, ignoring ASCII case and requiring a token boundary.
Unknown names and files with a populated `LensMake` are handled during the read-only pass.
The original `LensModel`, `LensSpecification`, MakerNote and image data are carried through.

A Z 7 II sample with `LensModel=TAMRON 28-75mm F/2.8 Di III VXD G2 A063Z` and an empty
`LensMake` produces `LensMake=Tamron`. `NIKKOR` maps to `NIKON` in a file that lacks a brand.
The Viltrox model names and DNG correction profiles remain part of the separate DNG writer.

The worker resolves each newly closed JPEG or NEF by its full DCF file ID. Camera JPEGs
with a blank LensMake entry use space already reserved in Exif APP1. If the brand needs more
space, the worker stages it in the zero padding after LensModel, then adjusts both entries
together. The LensModel text, JPEG length and compressed image data are preserved.

### Files

| Path | Role |
|---|---|
| `extensions/plugins/lens_exif/lens_names.h` | Brand prefixes and the corresponding standard Exif LensMake values. |
| `extensions/plugins/lens_exif/rewrite.c` | `lens_exif_rewrite(path, stop)`: identify, build and commit the new Exif IFD; `stop` is polled before each write. |
| `extensions/plugins/lens_exif/jpeg.c` | Update LensMake in the existing Exif APP1 of a camera JPEG. |
| `extensions/plugins/lens_exif/service.c` | Feature object, image-closed notice, queue, worker task. |
| `extensions/plugins/lens_exif/menu.c` | Menu row and setting. |
| `extensions/sdk/core/nef_file.c` | New `nx_insert_typed()` for ASCII/RATIONAL entries; `nx_insert()` now calls it with type 7 (same bytes as before). |
| `extensions/build_modules.py` | One new `FEATURES` entry. |
| `tools/z7ii_pixelshift/scripts/lens_exif_harness/` | Desktop harness (below). |

### How it runs

1. **Trigger.** The feature registers `photo_events` for `Z72_PHOTO_IMAGE_NOTICE`
   (`sdk/core/photo_capture_hooks.c`). `before` accepts event 0x041f0002 with a pointer to the
   DCIM id, exactly the filter of `ftp_upload/service.c` (`ftp_image_before`), plus: the id is
   a JPEG or NEF (`id&15` is 0 or 1), the option is on, the worker is running, and no feature owns photo
   capture (`z72_photo_capture_owned`). `after` puts the id in a 64-entry ring, as
   `ftp_image_after` does. The callbacks do no file I/O.
2. **Worker.** One task started with `z72_native_task_start` (`sdk/core/native_task.h`, as
   `pixel_merge/job.c`) at boot when the option is saved on, or when it is turned on in the
   menu. It waits while the camera is powering off or another feature owns capture. It prefers
   `z72_photo_capture_idle()` but waits at most 2 s for it. `dcim_file_path()` resolves the
   file by its full DCF ID, with up to 15 attempts.
3. **NEF read pass (read-only handle, `card_open`).** Checks the TIFF header, IFD0 Model
   "NIKON Z 7_2" and the ExifIFD pointer, then reads LensMake. Only files with missing or blank
   LensMake need a LensModel lookup. It does not depend on the raw size or compression, so
   lossless, uncompressed and M/S raw files are all handled.
4. **Append (read/write handle, `nx_open`).** The file is reopened only if its size and
   ExifIFD pointer are unchanged since the read pass. It appends one block at end of file:
   alignment padding, a copy of the Exif IFD with the changed or inserted entries (kept
   sorted), then the new values. Every other Exif entry keeps pointing to its original bytes.
   This includes the MakerNote, whose offsets are relative to its own TIFF header. The file is
   then closed.
5. **Commit.** On reopen it checks the new size, that the old pointer is still in place, and
   that the appended IFD reads back. Only then does it rewrite the 4-byte ExifIFD pointer in
   IFD0 and read it back. If that fails it writes the old value back. This is the
   append-and-repoint method of `pixel_nef_tag()` (`pixel_shift/nef.c`). An interrupted append
   or a lost reopen leaves the old pointer, so the file reads exactly as before, with up to one
   unreferenced block at the end.
6. **Power-off.** Right before the append and right before the pointer write the rewrite polls
   `lx_stop` (`z72_photo_powering_off()` or another feature owning capture). If it is set,
   nothing more is written (`LENS_EXIF_STOPPED`) and the file keeps the old pointer. A file
   whose ExifIFD pointer would cross a 512-byte sector boundary is refused (`layout`); on
   Z 7II NEFs it lies at byte 306 of sector 0.

### Menu and setting

- Photo shooting menu row **"Fill photo lens brand"**, On/Off. It uses the same
  `setup_switch` page and save pattern as `tracking_reacquire/menu.c` and
  `focal_length/menu.c`. Row ID is 0x3730, which no other feature uses.
- Stored with `extension_settings` (`sdk/settings/extension_settings.h`) in
  `EXTENSIONS\LENSMAKE.CFG`, magic 0x314d584c. **Off by default.** Enabling this broader
  option requires a new selection in the menu.
- Turning it on fails, and the row stays Off, if the worker task cannot start.
- The menu label is available in English, Simplified Chinese and Traditional Chinese.

![照片拍摄菜单中的「补写照片镜头品牌」，设为 ON / Fill photo lens brand set to ON in the Photo Shooting Menu](../images/lens-exif/fill-photo-lens-brand.png)

### Build

- `build_modules.py --output …` with Homebrew LLVM/LLD builds with `-Werror` and
  `ld.lld --no-undefined`.
- The feature costs +4,372 bytes of module file and +14,680 bytes of BSS (704,316 → 708,688
  bytes, BSS 5,882,864 → 5,897,544, measured against the tree without it). The BSS figure
  includes one more row in the shared menu tables, which are sized by feature count. Both stay
  inside the limits (4 MiB file, 12 MiB image).
- Compiled alone with the module flags: `rewrite.o` is 2,036 bytes of text, `service.o` 896,
  `menu.o` 788. Their undefined symbols are SDK functions only. There are no `__aeabi_*`,
  `memset`/`memcpy`, `udiv`/`sdiv` or VFP instructions. The ring index uses `% 64`, which
  compiles to a mask.

### Desktop harness

The measurements and Viltrox model and lens specification rewrites below describe the
original PR. The current option only fills LensMake.

```
tools/z7ii_pixelshift/scripts/lens_exif_harness/run.sh WORKDIR NEF...
```

It builds `rewrite.c` and `sdk/core/nef_file.c` unchanged on the host (with ASan/UBSan),
routing their firmware calls to stdio stubs, the same way as `camera_glue_harness`. It works
on copies in WORKDIR.

- `simulate_lens.py` patches a copy's Exif so it looks like a Viltrox wrote it. It changes the
  LensModel text in its 65-byte field, LensMake empty or removed, and LensSpecification kept,
  zeroed or removed. Nothing else in the file changes.
- `rawhash.c` hashes LibRaw's unpacked sensor data and prints the lens names LibRaw parsed.

Result on the CC0 samples `~/z7ii-refs/samples-rpu/Z72_0027.NEF` and `Z72_0031.NEF`:
**124 checks, 0 failures.** Per file:

- The unpatched Nikkor file gives `other` and stays byte-identical (SHA-1).
- The same file with IFD0 Model changed to `NIKON Z 6_2` and a Viltrox LensModel gives
  `layout` and stays byte-identical: only Z 7II NEFs are changed.
- Five Viltrox cases:
  - 35 LAB with an empty make;
  - 35 old firmware with a zeroed spec;
  - 35 LAB written as `VILTROX AF 35mm F1.2 LAB Z` (case, spaces and `/` are ignored when
    matching);
  - 14 mm with make and spec removed, so two entries are inserted;
  - 14 mm with an odd file size, which exercises the padding.
- Each case gives `written`, and then:
  - exiftool reads the expected LensMake/LensModel/LensInfo;
  - `exiftool -validate` shows the same warnings as before the rewrite (all three already
    exist in the camera file);
  - the MakerNote tag count is unchanged;
  - LibRaw decodes identical sensor data and reports the new LensMake/Lens;
  - `nx_find_note` (used by pixel_shift and pixel_merge) finds the same MakerNote;
  - a second pass gives `current` and writes nothing.
- The file grows by 496 to 557 bytes per rewrite.
- Faults, each followed by a normal retry that succeeds:
  - a torn append (half the bytes, then an error) gives `append`;
  - a failed reopen after the append gives `reopen`;
  - a torn pointer write (2 of 4 bytes) gives `commit`, and the old pointer is written back.
  - In all three the original tags still read, the warnings are unchanged and the pixels are
    identical.
- exiv2 also reads the new tags.

`scripts/lens_exif_harness/fuzz.sh WORKDIR [CASES] [SEED]` runs the same unchanged code under
ASan/UBSan on synthetic TIFF files with random Exif directories (0 to 172 entries, lens tags
present, absent, of the wrong type or count, random next-IFD words and byte damage; tool
README "Lens Exif rewrite fuzz"). Before the directory-size check in `lx_prepare`, an Exif IFD
of 169 or 170 entries that needed one or two inserted tags was appended (about 2 KB) and then
never committed, because the commit pass re-reads at most `NX_SCAN_BYTES`; the file kept its
old tags plus an unreferenced tail. It is now refused as `layout` before any write.
3,000 cases (seed 1) after the change: 0 failures, every non-written file byte-identical.

The harness shows that the rewrite logic is correct on real Z 7II files. It cannot show how
the camera's file system, the notice timing or NX Studio behave.

### Risks and limits

- **NX Studio compatibility is unknown.** After the rewrite, IFD0 points to an Exif IFD at the
  end of the file, and the old Exif IFD stays in the file unreferenced. ExifTool, exiv2 and
  LibRaw accept this. Nikon software has not been tried. The 8/32-frame NX Studio workaround
  in `pixel_nef_tag` shows that NX Studio is sensitive to IFD details. Test one file in
  NX Studio before using the option for real work.
- **Card I/O per shot.** With the option on, every NEF gets a read-only open and about 4 KB of
  reads (header, IFD0, Model, Exif IFD, LensModel). A matching lens adds three more opens, an
  append of about 0.5 KB and a 4-byte write. This runs on a separate task during bursts, so it
  competes with the buffer flush. It waits up to 2 s for the capture-idle state, then runs
  anyway. Speed in long bursts has not been measured.
- **Files can be skipped:**
  - the queue holds 64 ids in RAM; extra notices are dropped and counted;
  - ids still queued at power-off are lost;
  - files taken while pixel shift, pre-capture, trap focus or a merge owns capture are not
    queued. Pixel shift already rewrites its own frames, and this avoids two writers on one
    file;
  - there is no catch-up pass over old files.
- **Power loss (battery pulled or failing) during a write.** Measured with
  `scripts/card_fault_harness` (`lens_exif_sim power`) on both CC0 samples with the 14 mm and
  35 mm cases, five cut models per write (the rewrite makes two):
  - nothing of the write, all of it, or all of it with the old directory size kept (the
    outcomes of a file system that writes whole sectors): the file reads with either the old
    or the new tags, every byte of the original except the 4-byte pointer is unchanged, and the
    next rewrite completes;
  - a lost sector during the append (every touched sector erased): the file keeps the old
    tags, but the append also rewrites the original last sector (the file size is not a
    multiple of 512: 256 bytes of `Z72_0031.NEF`, 4 bytes of `Z72_0027.NEF`), which holds the
    end of the raw strip. Those bytes are the bottom sensor row, in the masked border below the
    active area (rows 8–5511). LibRaw still opens the file; its unpacked-data hash changes;
  - a lost sector during the pointer write: sector 0 holds the TIFF header and IFD0, so
    LibRaw and ExifTool refuse the file. The raw strip and the rest of the file are intact and
    the first sector differs from another Z 7II NEF in only 13 bytes (SubIFD offsets, dates),
    so it can be rebuilt, but not by an ordinary user. A tear inside the 4 bytes (half of them
    written) leaves IFD0 readable and the pixels identical (LibRaw), but the Exif IFD and the
    MakerNote are lost to readers.
  The window is one sector write, and the power-off poll above closes it for a normal switch
  off. It cannot be closed for a sudden loss: any in-place change of a file has one critical
  sector, and the alternative (a same-length patch of the LensModel field at 34072) would put
  it in sector 66, which also holds the end of the Exif IFD and the MakerNote header. **Keep
  the option off by default and for irreplaceable shots;** the desktop route (ExifTool on a
  copy) has no such risk.
- **Malformed files.** 2,000 fuzzed variants per lens case in `run.sh` (20,000 once for the
  14 mm case) (IFD0 and Exif counts, types,
  offsets, tag ids, next pointers, truncation, bit flips) under ASan/UBSan: no access outside
  the file, no change below the old size except the pointer, and every `written` result reads
  back through the new pointer. A file edited and rewritten by ExifTool is still accepted and
  keeps identical pixels.
- Burst playback saves the size of each NEF when it is written. A NEF rewritten afterwards is
  larger, so deleting the whole burst from the thumbnail grid can answer "Cannot verify burst
  photos" and delete nothing. Delete the frames one by one, or keep the option off for bursts.
  Found by reading the code, not checked on a camera.
- The worker listens for the same image-closed notice that `ftp_upload` uses to read finished
  files. It checks each new NEF or JPEG from this Z 7 II before writing.
- MakerNote LensData still holds the lens's own ID (2820 for the 35 mm). Tools that prefer the
  MakerNote (ExifTool's Composite LensID for known IDs) may still show another name. That is
  intended: the MakerNote is never forged.

### Hardware test (on a Z 7II)

1. Enable **Fill photo lens brand** and capture NEF+JPEG with a lens whose Exif LensModel begins with a supported brand.
2. Compare LensMake, LensModel and LensInfo in both files with the option off and on. Existing LensMake values and LensModel text should carry through.
3. Open the files in NX Studio and verify that camera playback works.

## Lens metadata in the pixel-shift DNG

Implemented in the shared core DNG writer (`core/ps_dng.c`), the desktop tool and the camera
glue. Tested on the desktop, in the camera glue harness and in the emulator. **Not run on a
camera.**

### What the DNG carries

| Tag | Where | From | When |
|---|---|---|---|
| ImageDescription 270, Artist 315, Copyright 33432 | IFD0 | NEF IFD0, leading/trailing spaces removed | non-empty after trimming (the Z 7II pads unset Artist/Copyright with spaces) |
| CameraSerialNumber 50735 | IFD0 | NEF Exif BodySerialNumber 0xA431 (desktop falls back to MakerNote 0x1d) | present |
| BodySerialNumber 0xA431 | Exif | same | present |
| LensInfo 50736 | IFD0 | lens table, else NEF Exif LensSpecification | known |
| LensSpecification 0xA432 | Exif | same | known |
| LensMake 0xA433, LensModel 0xA434 | Exif | lens table (normalised), else the NEF strings | always; normalised for table lenses |
| LensSerialNumber 0xA435 | Exif | NEF | not empty, not all zeros, not a value the lens writes on every copy |
| OpcodeList3 51022 | IFD0 | the shot's own NEFInfo coefficients, else the lens table ([Per-shot lens data](#per-shot-lens-data-from-the-nef-nikonnefinfo)) | the NEF carries usable VignetteInfo or non-zero DistortionInfo (any lens), or the table has correction data (distortion, TCA, or vignetting at the shot's f-number); the frame is 3:2 |

Every tag is optional in `ps_dng_meta`, so a caller that does not set the new fields writes
the same header as before (`test_core_common` unchanged). Vignetting (FixVignetteRadial) and
lateral CA (three-plane WarpRectilinear2) are written when the table has Lensfun-format data
for them. Both lenses now have vignetting data, neither has CA data (sources and
uncertainties: [LENS_CALIBRATION.md](LENS_CALIBRATION.md), "Viltrox data"). OpcodeList3 for
the 14 mm is FixVignetteRadial + WarpRectilinear2 (268 bytes); for the 35 mm,
FixVignetteRadial alone (76 bytes), and nothing at an f-number outside f/1.2 to f/22.
When the NEF carries the lens's own coefficients, they take precedence per opcode
(FixVignetteRadial from VignetteInfo, a one-plane WarpRectilinear2 from non-zero
DistortionInfo), for every lens including Nikkors; the table fills only what the shot lacks.
The two Z 7II samples (NIKKOR Z 24-70mm f/2.8 S) now get FixVignetteRadial +
WarpRectilinear2 from their own data (268 bytes).
The advanced writer does not correct CA in the pixels, so a CA warp corrects nothing twice.
The legacy writer (`dng.h`) applies the Nikon CA profile to the pixels and gets no opcodes,
only the normalised LensMake/LensModel.

### The lens table

| LensModel written | Camera strings matched | LensSpecification | Constant serial dropped | LensID | Distortion | Vignetting |
|---|---|---|---|---|---|---|
| Viltrox AF 35mm f/1.2 LAB Z | `Viltrox AF 35mm f/1.2 LAB Z`, `Viltrox AF 35mm f/1.2 Z` (older lens firmware) | 35 35 1.2 1.2 | 20013077 | 2820, shared with the AF 16mm F1.8 | none (no data) | pa at 9 apertures, f/1.2 to f/8 (26 table stops to f/22) |
| Viltrox AF 14mm f/4.0 Z/FE | `Viltrox AF 14mm f/4.0 Z` | 14 14 4 4 | 0 (zero serials are always dropped) | unknown | Lensfun ptlens | pa at f/10, used at all 16 table stops f/4 to f/22 |

- LensMake is "Viltrox" for both. The 14 mm DNG uses the Lensfun model string so Lensfun-based
  readers can find the profile by exact name.
- Matching (`ps_lens_find`): the Exif LensModel string first (ASCII case, spaces and `/`
  ignored), the LensID only as a fallback. In both cases the shot must fit the lens: Exif
  FocalLength within 1 mm of the lens range, ExifIFD FNumber not wider than 0.95 x the maximum
  aperture. A shared LensID also needs a known focal length. The FNumber is always the ExifIFD
  one, because the MakerNote LensData f-number is wrong for the 35 mm LAB.
- **The LensID is not read.** MakerNote 0x0098 v0802 is encrypted with the body serial and
  shutter count. A decoder would need the two 256-byte substitution tables that ExifTool
  (GPL/Artistic), LibRaw (LGPL/CDDL) and dcraw carry; they are not copied into this MIT code.
  Both the desktop (`nef_meta.lens_id` stays 0) and the camera pass 0. The string match covers
  both lenses; the ID path is unit-tested for a later decoder.
- Unknown lenses (every Nikkor) keep the NEF's names, serial and LensSpecification.

### Files

| Path | Licence | Role |
|---|---|---|
| `extensions/plugins/pixel_merge/core/ps_lens.h`, `ps_lens.c` | MIT | `ps_lens_find`, `ps_lens_opcode_list3`, `ps_lens_serial_is_constant`, `ps_lens_apply`; per-shot NEFInfo data: `ps_lens_shot_parse`, `ps_lens_shot_vignette`, `ps_lens_shot_warp`, `ps_lens_opcode_list3_shot`, `ps_lens_apply_shot`. Freestanding, integer only, no division, no mutable statics (`check_core.sh`). |
| `extensions/plugins/pixel_merge/core/ps_lens_db.h` | **CC BY-SA 3.0** (generated, Lensfun-derived) | The table. Only `ps_lens.c` includes it. Names are fixed-size arrays, doubles are IEEE-754 bit patterns, so the table is `.rodata` without relocations and the core stays float-free. |
| `tools/z7ii_pixelshift/scripts/gen_lens_table.py` | MIT | The generator (pure Python 3, no numpy). `--check` compares instead of writing. |
| `tools/z7ii_pixelshift/data/lenses.json` | MIT (facts) | Names, strings, LensID, LensSpecification, constant serials, which Lensfun model holds the calibration, with a source per field. |
| `tools/z7ii_pixelshift/data/lensfun/viltrox_14mm_misc.xml` | **CC BY-SA 3.0** | Lensfun `misc.xml:2940-2951` verbatim, with a licence/attribution comment and a `<lensdatabase version="2">` wrapper. |
| `tools/z7ii_pixelshift/data/lensfun/viltrox_14mm_vignetting.xml`, `viltrox_35mm_f1.2_lab_z.xml` | **CC BY-SA 3.0** | Vignetting of both lenses, with source, method and limits in the XML comment. |
| `tools/z7ii_pixelshift/data/lensfun/upstream/viltrox_misc_additions.xml` | **CC BY-SA 3.0** | The same data in Lensfun `misc.xml` layout, for submission; not read by the generator. |
| `core/ps_dng.h`, `ps_dng.c` | MIT | New optional fields and tags (table above). `PS_DNG_OPCODE_LIST3_MAX` = 576 bytes inside `ps_dng_meta` (FixVignetteRadial 72 + three-plane WarpRectilinear2 496 + count 4 = 572 at most). |
| `tools/z7ii_pixelshift/src/nef_io.{h,c}` | MIT | Reads 0x10e, 0x13b, 0x8298, 0xA431, 0xA432, 0xA435 (and MakerNote 0x1d) and the raw SubIFD's 0xc7d5 (`nef_meta.lens_shot`, up to 2,048 bytes like the camera); `nef_fill_dng_meta` fills them and calls `ps_lens_apply_shot`. |
| `tools/z7ii_pixelshift/scripts/camera_glue_harness/lens_tags.py` | MIT | Compares the lens tags (names, LensInfo, LensSpecification, OpcodeList3) of the camera and desktop DNG headers in `run.sh` with `COMPARE=1`. |
| `extensions/plugins/pixel_merge/metadata.h`, `advanced.h`, `output.c` | MIT | Camera side, see [CAMERA_INTEGRATION.md](CAMERA_INTEGRATION.md) "Lens metadata". |
| `tools/z7ii_pixelshift/tests/test_lens.c` (+ additions in `test_nef_io.c`), ctest `lens_table_up_to_date` | MIT | Tests below. |
| `tools/z7ii_pixelshift/tests/data/lens_fixture.json`, `lensfun_fixture.xml` | MIT (made-up values) | Two fictitious lenses (ptlens + poly3 TCA + pa at 4 apertures; linear TCA + pa at one aperture), turned into `build/generated/ps_lens_fixture_db.h` at build time so `test_lens` covers the three-plane warp and FixVignetteRadial. Never shipped. |
| `tools/z7ii_pixelshift/src/lenscal.{h,c}`, `lenscal_raw.c`, `tests/test_lenscal.c`, `z7ii-pixelshift lenscal` | MIT | Calibration of new data on the Z 7II, or on raws of other full-frame bodies through LibRaw (desktop only) ([LENS_CALIBRATION.md](LENS_CALIBRATION.md)). |
| `NOTICE` (repository root) | - | CC BY-SA 3.0 notice for the Lensfun-derived data. Any binary built with the lens table must ship with it. `z7ii-pixelshift licenses` / `--version` print it. |

Any binary that contains `ps_lens_db.h` (the camera module, the desktop tool) carries
Lensfun-derived data and must keep the CC BY-SA 3.0 notice and the Lensfun attribution. The
header says so, `NOTICE` at the repository root spells it out (what was used, the licence URL,
the attribution, the changes) and is referenced from `tools/z7ii_pixelshift/README.md`; the
code around it stays MIT.

### Distortion: from Lensfun ptlens to DNG

Sources:

- DNG 1.6.0.0 specification (December 2021; 109-page PDF, SHA-256 `7f6e7867…`): opcode list
  format p. 89 (big-endian; count, then per opcode ID, DNG version, flags with bit 0 =
  optional, parameter byte count), the WarpRectilinear2 "skip rule" p. 89 and pp. 105-106,
  WarpRectilinear p. 90-91, WarpRectilinear2 p. 104-105 (N LONG; per plane the radial
  coefficients, kt0, kt1, min_valid_radius, max_valid_radius; cx, cy; reciprocalRadial LONG;
  odd and even radial powers). The equations in that PDF are images, so the WarpRectilinear2
  coefficient count (15, kr0..kr14 for r^0..r^14) and its use of r (not r^2) were confirmed
  against dnglab `rawler/src/dng/opcodes/warp_rectilinear2.rs` and `helpers.rs`
  (`WARP_RADIAL_TERMS = 15`; its test "f(r) = 1 + 0.1 r at r = 0.4 → 6.08"), read only, no
  LGPL code copied.
- Adobe DNG SDK (android-7.0.0_r33 `source/dng_lens_correction.cpp`): `EvaluateRatio` =
  kr0 + r²(kr1 + r²(kr2 + r² kr3)) (lines 428-437); centre = lerp of the image bounds and
  `fNormRadius` = `MaxDistancePointToRect`, the farthest corner (1059-1089);
  `GetSrcPixelPosition`: rr = min(r², 1), src = centre + d·ratio (1439-1501); `ParamBytes` =
  4 + 48·planes + 16 (1686-1693). `dng_opcode_list.cpp` 169-181 (big-endian spool),
  `dng_opcodes.cpp` 127-140 (an optional opcode newer than the reader is not applied; a
  required one throws).
- Lensfun master: `libs/lensfun/modifier.cpp` 20-35 and 61-86 (Hugin models: r = 1 at half
  the short side), `mod-coord.cpp` 37-63 (`rescale_polynomial_coefficients`: Hugin scale =
  hypot(36, 24) / crop / hypot(aspect, 1) / 2 mm), `database.cpp` 403-406 (no real-focal:
  RealFocal = focal·(1-a-b-c)).
- darktable master `src/common/dng_opcode.c`: the OpcodeList3 parser knows WarpRectilinear (1),
  FixVignetteRadial (3) and GainMap (9), logs and skips any other opcode.

The mapping. Lensfun ptlens (Hugin coordinates): r_d = r_u·(a r_u³ + b r_u² + c r_u + 1-a-b-c),
r = 1 at 12 mm on a full-frame sensor (half the short side of the 3:2 frame). DNG: the output
pixel at normalised radius ρ (1 = farthest corner) samples the source at ρ·f(ρ). With
s = corner / half short side = √13/2 = 1.802776 for any 3:2 frame:

- **WarpRectilinear2** (the only warp written, optional): kr0 = 1-a-b-c, kr1 = c·s,
  kr2 = b·s², kr3 = a·s³, kr4..kr14 = 0, kt = 0, valid radius 0..1, centre 0.5/0.5, not
  reciprocal. This is the Lensfun model itself, not a fit: 1.8e-12 px from Lensfun at the
  45 MP corner (3.6e-12 px at 2x).
- **No WarpRectilinear (opcode 1) fallback.** Its radial polynomial has only even powers, so
  it cannot follow ptlens's odd terms: the best (minimax) fit for the 14 mm is 4.11 px off at
  the 45 MP corner (8.22 px at 2x) and samples about 1.1 px beyond the top and bottom edge
  centres. Writing it would give DNG 1.3-1.5 readers a visibly wrong correction; without it
  they show the uncorrected image, and Lensfun-based programs (darktable, RawTherapee) correct
  exactly with their Lensfun module, which finds the same profile by the LensModel the DNG
  carries ("Viltrox AF 14mm f/4.0 Z/FE" is the Lensfun model name). darktable's
  embedded-metadata mode parses OpcodeList3 but knows only WarpRectilinear, FixVignetteRadial
  and GainMap and skips the rest, so it applies FixVignetteRadial when present and skips
  WarpRectilinear2; its Lensfun mode corrects distortion and TCA by lens name.
- **Optional flag (bit 0 = 1) on every opcode.** DNG 1.6 chapter 6: a reader that does not
  understand an opcode may skip it if it is optional and must report an error if it is not.
  The Adobe DNG SDK does exactly that for OpcodeList3: `dng_opcode::AboutToApply`
  (`dng_opcodes.cpp` 116-150) skips an opcode whose DNG version is newer than the reader when
  it is optional and calls `ThrowBadFormat` when it is not; an opcode ID the reader does not
  know at all is parsed as `dng_opcode_Unknown`, whose `Apply` (226-240) throws unless it is
  optional. And `dng_opcode_list::MinVersion(includeOptional)` (`dng_opcode_list.cpp` 88-104)
  counts only required opcodes, i.e. a required 1.6 opcode needs DNGBackwardVersion 1.6.0.0,
  which every pre-1.6 reader refuses outright. Optional costs nothing: a reader that knows the
  opcode applies it whatever the flag says (`dng_opcode_list::Apply` gates only on
  `AboutToApply`). So WarpRectilinear2 standing alone stays optional, and
  DNGVersion/DNGBackwardVersion stay 1.4.0.0/1.3.0.0. (SDK source: AOSP
  `platform/external/dng_sdk`, tag android-7.0.0_r33.)
- **Lateral CA (TCA)**, when the table has Lensfun `linear` or `poly3` TCA data: three planes
  R, G, B. Lensfun applies TCA after the distortion (`modifier.cpp`; `mod-subpix.cpp`:
  r_R = r_d·kr, poly3 r_R = r_d·(br r_d² + cr r_d + vr) in Hugin units), so with
  F(u) = a u³ + b u² + c u + 1-a-b-c the red plane is R(u) = F(u)·T_R(u·F(u)), a polynomial of
  degree 11, written exactly as kr_k = R_k·s^k (WarpRectilinear2 has 15 terms, up to r^14);
  G is F itself. Checked in `test_lens` on the fixture: 2.3e-12 px at 1x, 4.6e-12 px at 2x for
  every plane (corner R-G +1.073 px, B-G -0.445 px for the poly3 fixture at 1x).
- **Vignetting**, when the table has Lensfun `pa` data: FixVignetteRadial (opcode 3, DNG 1.3,
  optional), k0..k4 and centre 0.5/0.5 (56 parameter bytes, `ParamBytes`). The SDK multiplies
  the pixel by g(x) = 1 + k0 x + k1 x² + k2 x³ + k3 x⁴ + k4 x⁵, x = r², r = 1 at the farthest
  corner (`dng_vignette_radial_function::Evaluate`, maxRadius in
  `dng_opcode_FixVignetteRadial::Prepare`). Lensfun pa: observed = ideal·V,
  V = 1 + k1 r² + k2 r⁴ + k3 r⁶ with r = 1 at hypot(36, 24)/crop/2 mm (`mod-color.cpp`
  `rescale_polynomial_coefficients`; `modifier.cpp`: "for the vignetting model pa, r = 1 is
  the corner of the image"). For the Z 7II frame (crop 1, 3:2, centred) both radii are the
  same point: r_pa = t·ρ with t = calibration crop factor / 1 = 1, exact (the pixel-centre
  conventions agree too: Lensfun's NormScale uses hypot(W, H), the SDK's maxRadius is
  hypot(W/2, H/2)). The gain needs 1/V, which is not a polynomial, so k0..k4 minimise the
  largest relative error |g·V - 1| on x in [0, 1] (Lawson iteration on 301 Chebyshev-Lobatto
  points, checked on 20,001): 5.2e-4 at f/1.8 for the test fixture's made-up lens with
  2.47 EV corner falloff; smaller for milder falloff. Per 1/3-stop f-number from the lens's
  maximum aperture to f/22, the pa terms come from Lensfun's own interpolation (`lens.cpp`
  `InterpolateVignetting`: inverse distance weighting with power 3.5 over 4/aperture and
  0.1/distance, at distance 1000; no data when the nearest calibration is farther than 1).
  The core picks the table stop nearest in stops to the shot's ExifIFD FNumber, within
  1/6 stop (integer comparisons, no division); outside that, no vignetting opcode. Vignetting
  is written before the warp: Lensfun measures it on the uncorrected frame.
- **Scale and crop.** Every coefficient set is in normalised units, so the same bytes serve
  the 1x (8256 x 5504) and 2x (16512 x 11008) outputs. They apply to the stage-3 image, which
  is the full LinearRaw image; the output is the NEF default crop, centred on the
  8288 x 5520 sensor array (left 16, top 8), so the optical centre is the image centre.
  `DefaultCrop` does not change the warp. Any frame that is not exactly 3:2 gets no opcode.
- **Convention.** kr0 = 1-a-b-c keeps the Hugin scale (r = 1 unchanged). Lensfun itself also
  enlarges the corrected image by 1/(1-a-b-c) = 1.0185; a uniform scale bends no line, so it
  is not reproduced. With this convention every edge pixel of the corrected frame samples
  inside the source (tested; the top and bottom edge centres land exactly on the source edge).

### Per-shot lens data from the NEF (NikonNEFInfo)

Z bodies record, in every NEF, the vignetting and distortion coefficients the lens reports
for that shot (focal length, aperture, focus). The pixel-shift DNG uses them first; the
table is the fallback. Code: `ps_lens_shot_parse`, `ps_lens_shot_vignette`,
`ps_lens_shot_warp`, `ps_lens_opcode_list3_shot`, `ps_lens_apply_shot` (`core/ps_lens.{h,c}`).

**Where.** Tag 0xc7d5 (UNDEFINED) in the full-size raw SubIFD (SubIFD1) on the Z 7II samples
and on the Z 8 reference file, not IFD0. The value is `"Nikon\0"`, 4 bytes (01 01 00 00), then a
little-endian TIFF whose offsets count from byte 10. Entries (tag names from ExifTool): 5
DistortionInfo (84 bytes), 6 VignetteInfo (116 bytes), 7 lateral CA (read by the legacy
`lens_correction.h`), 8 and 9 unknown. Z 7II blocks are 448 bytes in all, Z 8 912 bytes.

**Layout** (signed rationals, numerator then denominator; the coefficients use 2^20):

| Offset | VignetteInfo | DistortionInfo |
|---|---|---|
| 0x00 | `"0100"` | `"0100"` |
| 0x04 | 1 byte, 1 (Z 7II, VignetteControl Normal) or 2 (Z 8, Off); not used | DistortionCorrection: 0 no lens, 1 On (optional), 2 Off, 3 On (required); 2 drops the warp |
| 0x08 | R = 88474/4096 = 21.600 mm, the radius r = 1 stands for | same |
| 0x10 | degree 8 | degree 4 |
| 0x14 ... | a row r^0..r^7 at 8-byte steps: r^0 at 0x14 = 0/2^20, v1 (r^2) at 0x24, v2 (r^4) at 0x34, v3 (r^6) at 0x44; the odd slots 0x1c, 0x2c, 0x3c, 0x4c hold 0/1 | d1 at 0x14, d2 at 0x1c, d3 at 0x24, 0/1 at 0x2c and 0x34 |
| 0x40 | | e (0.0606 on the samples), the scale m = 1 / (1 + e) |
| other | 0x54 1/1, 0x60 410/1024 (Z 7II) or 0/1024 (Z 8), last 4 bytes vary: not used | last 4 bytes vary: not used |

Values seen (all from `exiftool -VignetteInfo -DistortionInfo` and a byte dump):

| File | Lens, setting | v1, v2, v3 | d1, d2, d3 | e |
|---|---|---|---|---|
| Z72_0027.NEF (Z 7II) | NIKKOR Z 24-70mm f/2.8 S, 70 mm f/11, 16.4 m | 0.10146, -0.05952, 0.41710 | 0.02206, -0.02521, 0.04776 | 0.06057 |
| Z72_0031.NEF (Z 7II) | same, infinity | 0.10098, -0.05828, 0.41673 | 0.02218, -0.02517, 0.04790 | 0.06104 |
| dpr35lab_8359867509.nef (Z 8) | Viltrox AF 35mm f/1.2 LAB Z, f/1.2 | 3.64146, -2.41908, 2.91432 | 0, 0, 0 | 0 |

**Models.** With r = h / R (h the distance from the image centre on the sensor):

- vignetting: the pixel is multiplied by G(r) = 1 + v1 r^2 + v2 r^4 + v3 r^6;
- distortion: the corrected image at radius r takes the recorded pixel at radius
  m r (1 + d1 r + d2 r^2 + d3 r^3), the ptlens form (odd and even powers), and m keeps the
  corrected frame filled.

Nikon does not document either. The evidence:

1. Vignetting, Viltrox 35 mm on a Z 8: lab corner falloff agrees with G(1) within
   0.15 to 0.2 EV, half-height normalisation would give 6.5 EV at f/1.2
   ([LENS_CALIBRATION.md](LENS_CALIBRATION.md), "35 mm: vignetting from the lens data in Z 8 NEFs").
2. Vignetting, NIKKOR Z 24-70mm f/2.8 S on the Z 7II samples (70 mm, f/11) against the
   Lensfun `mil-nikon.xml` entry of that lens (pa, Z 7 calibration, the 70 mm f/8 and f/22
   entries interpolated at f/11 the way Lensfun does): corner 0.55 EV against 0.44 EV, and
   over the 3:2 frame the difference is 0.037 EV rms, 0.095 EV at most. The same
   coefficients read with r = 1 at half the frame height would give 3.9 EV at the corner; read
   as odd powers r^3, r^5, r^7 (the slot row also allows that), 0.060 EV rms. So: even powers,
   r = 1 at R.
3. Distortion, the camera's own rendering: the embedded full-size JPEG of both samples
   (8256 x 5504, distortion control on) was matched against the raw (green, half resolution,
   normalised cross-correlation of 96 x 96 half-resolution patches, 52 matches per file from the centre to
   0.86 of the corner radius). The WarpRectilinear2 below, exactly as written to the DNG,
   puts the raw position of every match within 3.1 px rms, 5.4 px at most (2-D, after a
   common shift of under 1 px), against 56 to 62 px rms with the d terms dropped. With m and
   the radius left free, the best radius is 4,810 to 4,850 px against the 4,967 px of 21.6 mm
   (1.6 instead of 1.9 px rms radially) and m comes out 0.9432 / 0.9428 against
   1 / (1 + e) = 0.9429 / 0.9425. The other readings are worse: the raw radius as the
   argument (the inverse direction) 26 to 29 px rms, even powers r^2, r^4, r^6 4.6 to
   5.2 px.
4. Distortion against Lensfun (ptlens, 70 mm, same file and lens): after a free scale the two
   mappings differ by 10 px at most (5.9 px rms) on the 45 MP frame, where the distortion
   itself moves the corner by 99 px; the even-power reading 31 px, the inverse 181 px.
   This is the "coefficients fed in reverse order come close to ptlens" observation of the
   pixls.us threads, with the order and normalisation now fixed.

Limits: one Nikkor zoom at one focal length on the Z 7II, and the Viltrox 35 mm vignetting on
a Z 8. The radius fits within about 3 %; the coefficients may be meant for a slightly
different radius than 21.6 mm, which would change the corner gain or position by well under
the residuals above.

**Conversion to DNG** (exact). FixVignetteRadial and WarpRectilinear2 put r = 1 at the
farthest corner of the stage-3 image, here the corner of the 3:2 frame, whose radius is
C = 35.9 sqrt(13) / 6 = 21.5726 mm (Nikon's 35.9 mm sensor width over the 8256 px image
area; 1x and 2x outputs cover the same area). With s = C / R (0.998749 for R = 21.6 mm):

- FixVignetteRadial: k0 = v1 s^2, k1 = v2 s^4, k2 = v3 s^6, k3 = k4 = 0, centre (0.5, 0.5);
- WarpRectilinear2, one plane: kr0 = m, kr1 = m d1 s, kr2 = m d2 s^2, kr3 = m d3 s^3, the
  rest 0, kt 0, valid radius 0 to 1, centre (0.5, 0.5).

s^2 = 359^2 * 13 / (3600 R^2) is rational. The core computes the doubles with integer
arithmetic only (a 64-bit mantissa and an exponent; 32 x 32-bit products, shift-subtract
division, Newton square root for s; rounded to nearest even at the end) and gets the correctly
rounded value of the exact expression: checked against rational arithmetic with 80-digit
square roots for both samples and the Z 8 file (`test_nef_io`, `test_lens`) and bit for bit on
the emulated Cortex-A7/A9 (`emu/run.sh`, `HASH lens`). Leaving s out (taking r = 1 at the DNG
corner) would change the Z72_0027 corner gain by 0.2 %.

**Use.** A block counts only when its version, degree and unused slots are as above, R is 10
to 40 mm, |v| <= 64, |d| <= 1, 0 <= e < 1/2, the coefficients are not all zero, the gain
stays within 1/2 to 64 on the frame and the distortion mapping rises monotonically to below
1.25 at the corner (65 points each). Then, per opcode, the shot's data replaces the table's:
the Viltrox 35 mm on a Z 8 would get its FixVignetteRadial from VignetteInfo at any aperture
(the table holds the same data, converted through Lensfun pa), and with its zero
DistortionInfo no warp; a lens with table distortion and only VignetteInfo in the NEF gets
the shot's vignetting and the table's warp. DistortionInfo with 0 in byte 4 ("no lens") is
ignored. Byte 4 = 2 (DistortionCorrection Off) writes no WarpRectilinear2 at all, neither
the shot's nor the table's, following ExifTool's note that ACR uses this field to decide
whether to apply the built-in profile; 1 and 3 (On, optional or required) use the
coefficients, any other value makes the block ignored. When an entry repeats, the last one
decides (a failing repeat drops the block). VignetteControl does not matter: the vignetting
coefficients describe the lens either way. The desktop tool reads the reference frame of the
series, the camera the first frame (same lens settings in one series). `tests/test_lens.c`
covers byte 4 = 1, 2, 3 and 4 and checks every opcode list (table, fixtures, the CC0 shots
and 20,000 random NEFInfo blocks) for finite, in-range terms.

### Adding calibration data

`z7ii-pixelshift lenscal` measures vignetting, TCA and distortion on the Z 7II and writes the
Lensfun entry; the shooting guide, the commands and the steps to put the file into
`data/lensfun/` and `data/lenses.json` are in [LENS_CALIBRATION.md](LENS_CALIBRATION.md). The
generator merges the calibration entries of one Lensfun model across all XML files (the
Lensfun 14 mm distortion plus new TCA and vignetting), handles ptlens distortion, linear/poly3
TCA and pa vignetting for primes, and stops with an error on other models, zooms, or two
different entries of the same kind. The ctest `lens_table_up_to_date` reads every
`data/lensfun/*.xml`.

Calibration photos are the photographer's own. Publishing the derived coefficients to Lensfun
under CC BY-SA 3.0 (its upload service or a GitHub issue) also makes them legal to ship here.

### Verification

| Check | Result |
|---|---|
| `test_lens` | table, 30 `ps_lens_find` cases (names, old firmware string, other spellings: case, spaces, `F1.2` for `f/1.2`, `Z FE` for `Z/FE`; shorter and longer names refused; focal and aperture limits, shared ID 2820 with and without focal, Nikkor), serial policy, opcodes parsed back field by field (big-endian, IDs 3/14 only, versions 1.3/1.6, flags 1, param sizes 56 and 24 + 152 per plane, 14 mm list 268 bytes, 35 mm list 76 bytes, fixture list 572 bytes); for both Viltrox lenses the FixVignetteRadial gain times the Lensfun pa falloff within 0.5 % (35 mm) and 1.4 % (14 mm) at the calibrated stops, the same bytes at 1x/2x/96x64, no opcode for non-3:2, small cap or no data, `ps_lens_apply`, 96 x 64 DNGs for the 14 mm, the 35 mm and the fixture: all pass |
| Warp vs Lensfun, rebuilt in the test from the exact a/b/c (and TCA terms) and the pixel geometry with the SDK warp formula | 14 mm WarpRectilinear2 max 1.8e-12 px (1x), 3.6e-12 px (2x) over 200,001 radii, one-to-one, corrected frame inside the source; fixture three-plane warps (poly3 and linear TCA) at most 2.3e-12 px (1x) / 4.6e-12 px (2x), corner R-G +1.073 px, B-G -0.445 px at 1x for the poly3 fixture |
| FixVignetteRadial vs Lensfun pa (fixture, the four calibrated stops f/1.8, 2.8, 5.6, 16, SDK gain formula, 20,001 radii) | max \|g·V - 1\| 5.16e-4 (the table's own bound), f/1.8 corner gain 5.528 = 2.467 EV; stop choice: f/2 → 20/10, 5600/1000 → f/5.6, f/6 → f/6.3, f/23 → f/22, f/1.4 and f/25 → none |
| `exiftool -validate` | the 96 x 64 test DNGs (14 mm: `OpcodeList3: WarpRectilinear2`; fixture: `FixVignetteRadial, WarpRectilinear2`): OK; a full-size header from the camera glue (adaptive x1, Viltrox case) padded to full size as a sparse file: OK. exiftool reads LensMake, LensModel, LensInfo, DNGLensInfo, SerialNumber, CameraSerialNumber, Artist, Copyright, ImageDescription |
| LibRaw 0.22.3 | opens and unpacks the test DNG (lens "Viltrox" / "Viltrox AF 14mm f/4.0 Z/FE"); rawpy opens the full-size camera header |
| darktable, RawTherapee | not checked (not installed) |
| `test_nef_io` | Z72_0031 (Nikkor): body serial 6000842, lens serial 20019155, LensSpecification 24 70 2.8 2.8, Artist/Copyright all spaces → empty; NEFInfo of both samples parsed (R 88474/4096, the v, d and e rationals of the table above) and their FixVignetteRadial and WarpRectilinear2 doubles bit-identical to the exact conversion; OpcodeList3 268 bytes from the shot; the same metadata with a Viltrox 14 mm LensModel and no NEFInfo gets the normalised names, serial 0 dropped, the table's OpcodeList3 of 268 bytes |
| `test_lens`, per-shot part | a synthetic NikonNEFInfo in the Z 7II layout (Z72_0027 values): exact doubles, gain and source radius equal to Nikon's polynomials at the same sensor point within 1e-14 over 1,001 radii, 16 rejected variants (version, degree, filled unused slot, radius, zero denominator, gain below 1/2, no lens, negative or too large e, folding or too strong distortion, bad IFD offset), zero blocks, truncation, big-endian; precedence (shot over table per opcode, table when the shot has nothing, unknown lens, 3:2 only, 1x = 2x) |
| Camera glue (`camera_glue_harness`, temporary copies of Z72_0031 with Viltrox Exif written by exiftool: 14 mm at f/8, 35 mm at f/1.2) | advanced DNG header: LensMake Viltrox, LensModel normalised, LensInfo/DNGLensInfo, constant serial dropped, all-space Artist dropped, padded Copyright trimmed; OpcodeList3 byte-identical to the desktop tool's (14 mm: FixVignetteRadial + WarpRectilinear2, 268 bytes; 35 mm: FixVignetteRadial, 76 bytes); legacy DNG: LensMake/LensModel normalised, Nikkor file unchanged |
| Camera glue, per-shot data (`camera_glue_harness/run.sh`, `COMPARE=1`, both samples) | LensMake, LensModel, LensInfo, LensSpecification and OpcodeList3 byte-identical to the desktop tool's (`lens_tags.py`); FixVignetteRadial 0.10121 -0.05922 0.41399 (0027) / 0.10073 -0.05799 0.41363 (0031), WarpRectilinear2 0.94289 0.02077 -0.02371 0.04486 / 0.94247 0.02088 -0.02366 0.04498; header 2,180 / 2,184 bytes (fast / adaptive) |
| `exiftool -validate` on a full desktop DNG of Z72_0031 (fast x1) | OK, `OpcodeList3: FixVignetteRadial, WarpRectilinear2` |
| Pixels | camera and desktop pixel hashes unchanged and identical (lossless fast `7c1092be1178b1cb`, adaptive `5dcf83c0cbd1e5ab`; packed fast `819e782fb91664b1`, adaptive `81e2a6a3301cc419`); emulator bit-identical on cortex-a7, cortex-a9 code on cortex-a7, and vexpress-a9 |
| ctest | all pass (see the tool README) |

## Colour (camera matrices, not lens)

A lens profile does not carry colour; colour accuracy comes from the camera matrices.

- In place and unchanged: one ColorMatrix1 (XYZ→camera, D65) =
  13705 -6004 -1400 / -5464 13568 2062 / -940 1706 7618 (/10000), CalibrationIlluminant1 = 21,
  no ColorMatrix2. `test_nef_io` checks it against LibRaw `cam_xyz` (0 differences).
- Source: LibRaw 0.22.3 `adobe_coeff` (colordata.cpp), Nikon entry with the model prefix
  `"Z 7"`, which LibRaw applies to both the Z 7 and the Z 7II (`Z 7_2`); there is no separate
  Z 7II line. It has one matrix per camera (this D65 one). No licence-compatible source with a
  second (illuminant A) matrix for the Z 7II is known: dcraw/RawSpeed carry the same single
  matrix. Adobe's own Z 7II camera profiles are Adobe-licensed data and are not used. No
  illuminant A matrix is made up.
- To get a legitimate dual-illuminant pair: convert one of your own Z 7II NEFs with the free
  Adobe DNG Converter and read ColorMatrix1/2, CalibrationIlluminant1/2 and ForwardMatrix1/2
  from it (`exiftool -ColorMatrix1 -ColorMatrix2 -ForwardMatrix1 -ForwardMatrix2
  -CalibrationIlluminant1 -CalibrationIlluminant2 file.dng`). The converter's EULA does not
  restrict using its output, but check the licence of the numbers before committing them.
  `ps_dng_meta` already supports `color_matrix2` + `illuminant2`.

## Open items

- The 14 mm LensID, and both lenses' real NEF strings on a Z 7II (the strings come from Z 8
  JPEGs and Flickr pages).
- The 35 mm fills NEFInfo 0xc7d5 sub-tag 06 (VignetteInfo) and writes zeros in 05 on a Z 8;
  whether the 14 mm Z does, and what sub-tag 07 holds for either, is not known. Whether the
  Z 7II (firmware C 1.70) fills the blocks for the Viltrox lenses as the Z 8 does is not
  known either; without them the table is used.
- Per-shot data: the models are confirmed on one Nikkor zoom at one focal length (and the
  Viltrox 35 mm vignetting on a Z 8). More Z 7II NEFs (other Nikkors, wide ends, close focus)
  would tighten the radius (best fit 3 % below 21.6 mm for the distortion) and test the
  even-power reading of VignetteInfo with a flat field. NEFInfo entry 7 (lateral CA) is not
  turned into a three-plane warp.
- Distortion and CA for the 35 mm, CA for the 14 mm, and a Z 7II flat-field series for both
  to replace the converted and Sony-based vignetting: to be measured with `lenscal`
  ([LENS_CALIBRATION.md](LENS_CALIBRATION.md)).
- Whether ACR/Lightroom apply WarpRectilinear2 and FixVignetteRadial from these files as
  expected (not tried).
- Optionally: upstream the two LensIDs to exiv2 (GPL), dnglab (LGPL) and ExifTool, so other
  tools name the lenses.

## Reference: how a Z 7II NEF records lens data

Citations: **ET** is ExifTool 13.66 (`Image/ExifTool/{Nikon,Exif}.pm`), cross-checked with the
upstream master Nikon.pm (`$VERSION='4.60'`); **exiv2** is
`https://raw.githubusercontent.com/Exiv2/exiv2/main/src/nikonmn_int.cpp`; **LibRaw** is
`src/metadata/nikon.cpp` and `exif_gps.cpp` on LibRaw master. Line numbers as of 2026-12-11.

| Item | Where it lives | Notes / source |
|---|---|---|
| `LensType` (bits MF/D/G/VR/E/AF-P) | MakerNote 0x0083 int8u | Nikon.pm:2215. The Viltrox 16mm Z writes `(0)`. |
| `Lens` (min/max focal, max aperture) | MakerNote 0x0084 rational64u[4] | Nikon.pm:2252. The Viltrox 16mm writes "16mm F1.8". |
| `LensFStops` | MakerNote 0x008b | Nikon.pm:2348. |
| `LensData` | MakerNote 0x0098 | Version 0800/0801/0802 is used for Z6/Z7/Z9 → `LensData0800` (Nikon.pm:2880-2890). **Encrypted from byte 4** (DecryptStart 4), little-endian. |
| Decryption key | MakerNote 0x001d `SerialNumber` + 0x00a7 `ShutterCount` | Nikon.pm:1993, 2975. Both are marked Protected. Changing 0x001d or 0x00a7 requires re-encrypting LensData (and ShotInfo). |
| LensData0800, "old" F-mount block (0x03..0x14) | LensIDNumber 0x0d, LensFStops 0x0e, Min/MaxFocal, MaxAperture, MCUVersion | Nikon.pm:5717-5830. Only valid when `OldLensData` is non-zero (F lens on FTZ). |
| LensData0800, "new" Z block | 0x2f probe; **0x30 `LensID` int16u**; 0x34 LensFirmwareVersion; 0x36 MaxAperture; 0x38 FNumber; 0x3c FocalLength; 0x4c/0x4e FocusDistance; 0x56, 0x58, 0x5a focus position; 0x5f LensMountType (0=Z, 1=F) | Nikon.pm:5810-5990. The comment at 0x30 says "0 => FTZ or non-Nikon Z-mount lens", but third-party AF Z lenses **do** report a non-zero ID (below). |
| Composite `LensID` | Built from the 8 old-style bytes | Nikon.pm:13436-13451. For Z lenses ExifTool uses LensData 0x30 instead. |
| Exif `LensMake`/`LensModel`/`LensSerialNumber`/`LensSpecification` (0xA433/0xA434/0xA435/0xA432) | ExifIFD | Exif.pm:3048-3062. |
| Z distortion and vignette coefficients | IFD tag 0xc7d5 `NikonNEFInfo` | Exif.pm:4328 says SubIFD1; Nikon.pm:12366 says IFD0. In the Z 7II samples and the Z 8 file it is in the raw SubIFD (SubIFD1). Layout and models as used here: [Per-shot lens data](#per-shot-lens-data-from-the-nef-nikonnefinfo). Sub-tag 0x05 `DistortionInfo` holds `DistortionCorrection` (0 none, 1 On-optional, 2 Off, 3 On-required; "used by ACR"), with RadialDistortionCoefficient1-3 at rational64s 0x14/0x1c/0x24, cubic model. Sub-tag 0x06 `VignetteInfo` holds VignetteCoefficient1-3 at 0x24/0x34/0x44, even polynomial. ET marks 0x07 (undef[104]) as "possibly diffraction". |
| In-camera settings | MakerNote 0x002a `VignetteControl` (Off/Low/Normal/High); 0x002b `DistortInfo` → `AutoDistortionControl` at offset 4 | Nikon.pm:2087-2102 and 4046-4060. |

- **NEFInfo entry 7.** Upstream `extensions/plugins/pixel_merge/lens_correction.h:9-46` reads
  entry 7, version "0100", as six signed rationals with denominator 2^20 for red and blue
  radial scale (lateral CA), which disagrees with ExifTool's guess. It is plausible (104 bytes
  ≥ the 88 read) and confirmed empirically on Nikkor lenses only.
- **LibRaw** (nikon.cpp): tag 0x0098 sets the LensData length by version (0800/0801 = 58
  bytes, 0802 = 108 bytes, lines 788-829); the data is decrypted using 0x001d and 0x00a7
  (836-871). If the first 17 bytes are all the same it treats the lens as Z
  (`LIBRAW_MOUNT_Nikon_Z`, `ilm.LensID = sget2(LensData+0x2c)`, the same field as ET 0x30);
  otherwise as F-mount with Adapter "FTZ". The lens name comes from Exif 0xA433/0xA434
  (exif_gps.cpp:168-171). LibRaw does not parse NEFInfo 0xc7d5 in nikon.cpp.
- **What Viltrox Z lenses report** (exiv2 output for Z6-series NEFs,
  [pixls.us thread 50818](https://discuss.pixls.us/t/viltrox-lensfun-problem/50818)): the
  AF 16/1.8 Z writes LensModel "Viltrox AF 16/1.8 Z", **LensMake empty**, LensSpecification
  and Nikon `Lens` "16mm F1.8", LensID **2820**, LensIDNumber 0, LensType (0). The AF 20/2.8 Z
  writes LensID **2822**.
- **Known third-party Z LensIDs:** exiv2 nikonmn_int.cpp:1609-1613 lists 2305 Laowa FFII 10mm,
  2820 Viltrox AF 16mm F1.8, 2822 Viltrox AF 20mm F2.8, 53251 (0xD003) Sigma 56mm F1.4, 57346
  (0xE002) Tamron 35-150. dnglab `rawler/data/lenses/z_mount/viltrox.toml` lists 2825
  "AF 25/1.7 Z" and 2826 "AF 35/1.7 Z". ExifTool lists only the Laowa. The high byte looks like
  a vendor code (0x09 Laowa, 0x0B Viltrox, 0xD0 Sigma, 0xE0 Tamron); this is an inference.
- **Fields Nikon leaves empty for Viltrox lenses, and their standard targets:** LensMake
  (Exif 0xA433); LensSerialNumber (0xA435, in DNG in ExifIFD); LensSpecification 0xA432 is
  filled, and its DNG equivalent is IFD0 50736 `LensInfo`; the body serial (MakerNote 0x001d)
  maps to Exif `BodySerialNumber` 0xA431 and DNG `CameraSerialNumber` 50735; Artist/Copyright
  (0x013B/0x8298) are written only if set in the Setup menu, padded with spaces. The Z 7II has
  no GPS; location comes only from SnapBridge or a GP-1 unit. The original MakerNote could be
  kept in a DNG through `DNGPrivateData` 0xC634 (not done).
- For Nikkor lenses, ACR uses the embedded coefficients ("LensProfileName: Camera Settings",
  "LensProfileIsEmbedded True" in an Imaging Resource Z 7II sample).
- ExifTool can write Exif lens tags and LensType/Lens/LensData (handling re-encryption), and
  can only copy or delete whole OpcodeList tags, not edit their contents
  ([forum msg 57213](https://exiftool.org/forum/index.php?msg=57213),
  [msg 82773](https://exiftool.org/forum/index.php?msg=82773)).

## Reference: correction data sources and licences

### Lensfun (`data/db/misc.xml`, master)

The database is licensed **CC BY-SA 3.0** ([README](https://github.com/lensfun/lensfun/blob/master/README.md),
LICENSE section; `data/COPYING.CC_BY-SA_3.0`). The library is LGPL-3. Reusing the numbers
requires crediting Lensfun and sharing derived data under the same licence.

- **14 mm: present.** `misc.xml` lines 2940-2951:
  ```xml
  <model>Viltrox AF 14mm f/4.0 Z/FE</model> <model lang="en">Viltrox AF 14mm f/4.0</model>
  <mount>Nikon Z</mount><mount>Sony E</mount><cropfactor>1.0</cropfactor>
  <!-- Taken with Nikon Z6M3 -->
  <distortion model="ptlens" focal="14" a="0.03431" b="-0.11264" c="0.09647"/>
  ```
  Distortion only (ptlens), no TCA, no vignetting. It comes from calibration upload
  [lensfun#2859](https://github.com/lensfun/lensfun/issues/2859), closed 2026-09-04, made with
  Hugin on a Z6III ("kind of OK-ish" per the uploader).
- **35 mm F1.2 LAB: absent** (a ready entry for submission is in
  `tools/z7ii_pixelshift/data/lensfun/upstream/viltrox_misc_additions.xml`). The only 35/1.2 in the database is the Sigma 35mm F1.2 DG DN
  (`mil-sigma.xml:437`). The other Viltrox Z entries are at misc.xml:1435 (85/1.8 Z), 1885
  (50/1.8 Z), 2116 (35/1.8 Z), 2212 (20/2.8 Z) and 2409 (24/1.8 Z). The AF 35mm F1.8 Z entry
  was "Taken with Nikon Z 7II" and has ptlens distortion, poly3 TCA and pa vignetting at
  7 apertures: it shows the target format but is not usable for the F1.2.
- Lensfun maintainers refuse LCP→XML conversions and ask for proper calibration images
  ([#2554](https://github.com/lensfun/lensfun/issues/2554),
  [#2837](https://github.com/lensfun/lensfun/issues/2837)).
- Naming pitfall: the camera writes LensModel as "Viltrox AF 16/1.8 Z", but Lensfun names use
  "AF 16mm f/1.8"; darktable's matching fails on this (pixls thread 50818). That is why the
  advanced DNG writer can use a Lensfun-matching LensModel where a profile exists.

### Commercial profiles

- **Adobe, 14 mm:** PetaPixel (2026-02-20) lists "Viltrox AF 14mm f/4 FE" among newly supported
  lenses; a Fred Miranda post (April 2026) says a Lightroom profile works for the Z version.
  Z support is unverified; Adobe's supported-lens list could not be fetched.
- **Adobe, 35 mm F1.2 LAB:** no profile found; users have asked since July 2025
  ([Adobe community thread](https://community.adobe.com/t5/camera-raw-discussions/p-lens-profile-requests-and-information/m-p/15463088/highlight/true)).
  OpticalLimits mentions only a vignetting profile in the pre-production Z lens.
- **Adobe licence:** LCP files ship under Adobe's own EULA; their coefficients are not reused.
  Adobe Lens Profile Creator could build an independent profile.
- **Capture One:** no evidence of support for either lens.
- **DxO:** modules for other Viltrox Z lenses (13, 20, 24, 35/1.8, 50); the 14 mm F4 is only a
  user request ([DxO forum](https://forum.dxo.com/t/dxo-lens-correction-module-for-viltrox-af-14mm-f4-0-air/53182)).
  DxO data is proprietary.
- **Viltrox:** no downloadable profile for either lens.

### Prior art and licences

| Piece | Use | Licence |
|---|---|---|
| Lensfun DB | 14 mm ptlens distortion; target format for new calibration (own vignetting data contributed under the same licence) | CC BY-SA 3.0: credit, and share derived data alike |
| Lensfun formulas and normalisation (`modifier.cpp`, `mod-coord.cpp`) | Reimplemented, not copied | LGPL-3 |
| dnglab/rawler `dng/opcodes/{warp_rectilinear,warp_rectilinear2,fix_vignette_radial}.rs` | Reference only | LGPL-2.1 |
| exiv2 / ExifTool | Reading and verifying, as separate processes | GPL-2+ / Artistic-GPL |
| Adobe DNG SDK + `dng_validate` | Authoritative math and validator | Adobe SDK licence (not OSI): reference only |
| darktable (`exif.cc` `_check_dng_opcodes`, `dng_opcode.c`) | Test reader for the DNG opcodes | GPL-3: not copied into the MIT repo |
| Adobe LCP / DxO / Capture One | Not reused | Proprietary |
| Magic Lantern `lens.lua` "Manual Lens Information" | Only in-camera precedent (Canon) | GPL |

No published in-camera Nikon Z lens-metadata injector or ready Lensfun→DNG-opcode converter
is known. Reverse-engineering threads on Nikon Z correction data:
[pixls.us 36733](https://discuss.pixls.us/t/reverse-engineering-nikon-z-series-lens-correction/36733)
and [41635](https://discuss.pixls.us/t/reverse-engineering-nikon-z-series-lens-correction-part-2/41635)
(Nikon distortion coefficients fed in reverse order into the WarpRectilinear model come close
to Lensfun PTLens; vignetting did not match). Nikon's normalisation is undocumented. For the
35 mm VignetteInfo it was settled with lab numbers and a JPEG ratio check (r = 1 at the frame
corner, gain = 1 + k1 r² + k2 r⁴ + k3 r⁶; LENS_CALIBRATION.md, "Viltrox data"), then
cross-checked on Nikkor data together with DistortionInfo; both are written to the DNG from the
shot's own block ("Per-shot lens data from the NEF" above).

### Review measurements (sanity checks, not calibration)

**35 mm F1.2 LAB**

- [OpticalLimits Z review](https://opticallimits.com/nikon/nikon-z/viltrox-af-35mm-f-1-2-lab-z-review):
  about 0.7 % pincushion distortion in RAW; vignetting over 2.2 EV at f/1.2, about 1 EV less
  at f/2, acceptable from f/4; lateral CA "extremely low".
- [LensTip](https://www.lenstip.com/718.6-Lens_review-Viltrox_AF_35_mm_f_1.2_LAB_Distortion_and_field_of_view.html)
  (FE version on a Sony A7R IIIa): full-frame distortion −1.05 %, moustache-shaped; field of
  view 64.52° (34.3 mm); [vignetting](https://www.lenstip.com/718.8-Lens_review-Viltrox_AF_35_mm_f_1.2_LAB_Vignetting.html)
  f/1.2 −2.92 EV, f/1.4 −2.46, f/2 −1.52, f/2.8 −1.28, f/4 −1.01, unchanged further down.
- The two reviews disagree on the sign of the distortion. Because it is moustache-shaped, a
  poly3 model is not enough; it needs ptlens.

**14 mm F4 Air**

- [OpticalLimits FE](https://opticallimits.com/sony/sony-fe-full-format/viltrox-af-14mm-f-4-fe-air-review):
  mild barrel distortion; vignetting about 3 EV at f/4 RAW, still 1.3-1.5 EV with
  auto-correction; lateral CA ≤ 0.7 px.
- [Phillip Reeve FE](https://phillipreeve.net/blog/review-viltrox-af-14mm-4-0-fe/): wavy
  distortion; vignetting 3.0 EV at f/4 and 2.7 EV from f/5.6 to f/16; no lateral CA seen.

## Reference: reader support and opcode math

- **darktable** `src/common/exif.cc` (master): `_check_dng_opcodes` (lines 1677-1720) reads
  `OpcodeList2` and `OpcodeList3` from `SubImage1` or `Image`; `_check_lens_correction_data`
  (1722-1944) covers Sony, Fuji, Olympus and Panasonic only, **not Nikon**;
  `src/common/dng_opcode.c` handles WarpRectilinear (1), FixVignetteRadial (3) and GainMap (9).
- **RawTherapee** [PR #7100](https://github.com/RawTherapee/RawTherapee/pull/7100), merged
  2024-07-19, "Lens correction based on metadata (Sony, Fuji, Olympus, Panasonic, DNG)":
  again no Nikon.
- So Nikon's maker-note distortion and vignetting data is not decoded by these open-source
  tools, and the practical route for corrections is standard DNG opcodes in the pixel-shift
  DNG (built from those same 0xc7d5 05/06 blocks when the NEF has them). NEF has no opcode
  mechanism, and writing Nikon's 0xc7d5 05/06 could mislead ACR, so corrections go only into
  the DNG.
- DNG opcode IDs and tags: WarpRectilinear (1), WarpRectilinear2 (14, DNG 1.6),
  FixVignetteRadial (3); OpcodeList1/2/3 = 0xC740/0xC741/0xC74E (Exif.pm:378-391, 4103-4105).
  The pixel-shift DNG is LinearRaw, so all opcodes go into OpcodeList3.
- Lensfun model formulas ([manual](https://lensfun.github.io/manual/latest/group__Lens.html)):
  ptlens `rd = ru(a·ru³ + b·ru² + c·ru + 1−a−b−c)`; poly3 `rd = ru(1−k1+k1·ru²)`; TCA poly3
  `rd = ru(b·ru² + c·ru + v)`; pa `Cd = Cs/(1+k1r²+k2r⁴+k3r⁶)`. For ptlens, poly3 and poly5,
  r = 1 is half the short side; for pa, r = 1 is the corner. poly3 and poly5 map exactly onto
  the even-power WarpRectilinear (`kr0 = 1−k1`, `kr1 = k1·s²` for poly3); ptlens does not,
  which is why only WarpRectilinear2 is written (see above).

## Reference: relevant upstream code

State at upstream `3fa532f`, which this branch builds on.

- **Live lens properties.** The only live lens reads in `extensions/` use the property getter
  `0x10634177(id)`: `0x2014` (lens/communication type; 1 and 3 mean "lens reports focal
  length") and `0x2001` (current focal length in mm, `0xffffffff` invalid), in
  `extensions/plugins/focal_length/display.c:29-36`. No property ID for the lens ID, aperture
  or lens name is known, so lens identity is read from the saved NEF instead.
- **Reading a saved NEF.** `extensions/plugins/pixel_merge/metadata.h` reads Make/Model from
  IFD0 and exposure, FNumber, FocalLength, LensMake/LensModel and more from the Exif IFD;
  `tools/z7ii_pixelshift/src/nef_io.c` does the same on the desktop.
- **Rewriting a saved NEF.** The image-closed notice (`extensions/sdk/core/photo_capture_hooks.c`;
  used by `ftp_upload/service.c`) gives the DCIM id of a finished file.
  `extensions/sdk/core/nef_file.c` has `pixel_nef_path`, `nx_open`, `nx_read`, `nx_write`,
  `nx_directory`, `nx_find_note` (validates a Z 7II NEF: model `"NIKON Z 7_2"`, 8288x5520
  14-bit raw, MakerNote located), `nx_insert` (type 7 only upstream) and `nx_relocate`.
  `pixel_nef_tag()` in `extensions/plugins/pixel_shift/nef.c` with `nx_expand_note()` is the
  crash-safe append-and-repoint template; `nx_compat_directories` shows how to append a copied
  IFD0 and Exif IFD. No firmware address for the native NEF writer is known, so every approach
  post-processes the closed file.
- **DNG writers.** The legacy in-camera DNG (`merge_dng_header`, `pixel_merge/dng.h`) writes a
  fixed D65 ColorMatrix1 and applies the NEFInfo entry-7 lateral CA to the pixels
  (`lens_correction.h`); `pixel_merge/nefx.h` removes or relocates that entry when CA was
  already applied, the precedent for not correcting twice. Upstream, neither writer wrote
  LensInfo, LensSpecification, serial numbers, Artist/Copyright or opcodes.
