# Advanced pixel shift and lens metadata (Nikon Z 7II)

The six in-camera merge formats were verified on a Z 7II running C 1.70.
With host 1.70-r5 and matching master and slave modules, the standard formats
share registration checks, RAW decoding and accumulation. The second processor
also handles output processing. Advanced DNG distributes frame alignment and
complete output bands between the processors. [Single and dual E6 camera timings](../pixel-shift.md#单-e6-与双-e6-实机合成对照--single-and-dual-e6-camera-timings)

Target NEFs use Exif model `NIKON Z 7_2`, raw geometry 8288 × 5520 and an active area
of 8256 × 5504 at left 16 and top 8. The decoder uses 14-bit RGGB data.

What this adds to z7ii-extensions:

- **"DNG advanced: fast" and "DNG advanced: adaptive"** rows in the pixel-shift merge
  **Output format** page. They run `ps_core`, a freestanding integer merge (sub-pixel
  alignment with an affine plus local field, structure-tensor kernels, motion robustness)
  and write a LinearRaw DNG. The four legacy formats stay the default. They place every frame at its
  planned position and can say when a frame was taken somewhere else (not reliably in dim,
  plain or noisy scenes).
- **Lens metadata in that DNG**: serial numbers, Artist/Copyright, LensInfo, and for the
  Viltrox AF 35mm F1.2 LAB Z and AF 14mm F4.0 Air Z normalised lens names plus Lensfun-based
  DNG opcodes (currently a WarpRectilinear2 distortion correction for the 14 mm).
- **`lens_exif`** is the Photo Shooting Menu setting **Fill photo lens brand**. It is off by
  default and fills blank Exif LensMake from recognized LensModel prefixes in newly
  captured NEF and JPEG files.
- **`tools/z7ii_pixelshift`**: a desktop tool that runs the same merge sources on Z 7II NEFs,
  with synthetic bursts, quality metrics, benchmarks, lens calibration and a Cortex-A
  emulator run of the core.

| Document | Content |
|---|---|
| [DESIGN.md](DESIGN.md) | `ps_core` algorithms, data flow and parameters |
| [CAMERA_INTEGRATION.md](CAMERA_INTEGRATION.md) | Camera glue: menu rows, reader, memory, checks |
| [LENS_METADATA.md](LENS_METADATA.md) | Viltrox lens identification, `lens_exif`, DNG lens tags and opcodes |
| [LENS_CALIBRATION.md](LENS_CALIBRATION.md) | Measuring lens vignetting, TCA and distortion on the Z 7II |
| [../../tools/z7ii_pixelshift/README.md](../../tools/z7ii_pixelshift/README.md) | Desktop tool: build, commands, tests |

The architecture snapshot, prior-art study, emulator notes, static-analysis report, first-boot
checklist, and desktop benchmark report and raw results are in the original [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38/files).

Licences: the code is MIT. The lens table (`extensions/plugins/pixel_merge/core/ps_lens_db.h`)
contains data derived from the Lensfun database under CC BY-SA 3.0; see
[NOTICE](../../NOTICE).
