# Advanced pixel shift for the Nikon Z 7II: design of `ps_core` and the desktop tool

Branch `advanced-pixel-shift`, written on upstream commit `3fa532f` (v0.33.0) and merged up to v0.42.0. Target: the
Nikon Z 7II with firmware C 1.70 only (Exif Model `NIKON Z 7_2`; FX image area, 14-bit NEF,
raw 8288 x 5520, image 8256 x 5504 at 16,8, RGGB). The camera code runs in the Z 7II module;
the desktop tool refuses NEFs from any other body.

References to the architecture snapshot, prior-art study, and desktop benchmark report
(`RESULTS.md`) point to the original [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38/files).

## Goals and constraints

- The camera merge code and the desktop tool use **one set of algorithm sources**:
  `extensions/plugins/pixel_merge/core/`. Everything there must build freestanding for the
  module toolchain: clang `--target=arm-none-eabi -mcpu=cortex-a9 -mthumb -mfloat-abi=soft
  -ffreestanding -fno-builtin -Os -fPIC`, linked with `--no-undefined` and **no libgcc or
  compiler-rt**. The rules this implies are listed at the top of `core/ps_core.h`:
  - integer and fixed-point only;
  - no runtime `/` or `%`;
  - no libc;
  - no malloc (memory comes from a caller arena);
  - no mutable statics.
- Facts from the analysis that shape the design (`ARCHITECTURE.md`):
  - The master modules build for Cortex-A9 with soft-float and no NEON. The SDK already
    executes `udiv` on the master, so the real cores are very probably Cortex-A7, but this is
    not verified.
  - The heap is not queried anywhere today. The legacy merge peaks at about 11 MB.
  - Two master cores can run tasks (affinity 1 and 2).
  - File I/O is synchronous.
- The reconstruction uses only measured sensor samples. Nothing generative, no sharpening,
  no gamma, no tone mapping.

## Data flow

```
NEF frames ──read_rows──► ps_align (pass 1) ──fields──► ps_merge (pass 2, bands) ──► sink (DNG/TIFF)
                           │ green-quad patches            │ reference band: guide, structure tensor, kernel class
                           │ block matching + ICA          │ per frame: warped guide → robustness → accumulate
                           │ robust affine fit + residual  │ reference last, with fallback
                           │ noise model estimate          │ normalise (fast reciprocal), scale to 16 bit
```

## Pass 1: alignment (`core/ps_align.c`)

1. **Signal.** Alignment uses the green-quad image G(qx, qy) = (g1 + g2)/2 − black for every
   2×2 Bayer quad of the active area, a 4128 × 2752 grid on the Z 7II.
   - Using only green avoids colour-dependent bias.
   - The centroid of the two greens is the same for any sensor shift (the diagonals swap, but
     both have their centre at (0.5, 0.5)), so the error is second order only.
   - Displacements in quad pixels are doubled to give raw pixels.
2. **Nodes.** A regular grid with `grid_step` raw px spacing over the active area. There is one
   patch of `patch` × `patch` quad px per node.
3. **Reference pass.** Stream the reference frame once. For each node, store its patch with a
   1-pixel border, the gradients (central differences), the ICA Hessian and its inverse in fixed
   point. Reject the node when the smallest eigenvalue is too low (no texture).
   - The **noise model** var(x) = α·x + β is estimated in the same pass:
     - In 16×16-quad blocks, compute the mean and the variance of a gradient-cancelling
       green Laplacian (4·g1 minus its four diagonal G2 neighbours, variance / 20).
     - Per brightness bin, keep a low quantile (about the 20th percentile) of the block variances.
     - **Consensus fit (gap G2, RESULTS.md).** In bins where most blocks carry texture, even
       the low quantile is texture, and a least-squares line through all bins followed it
       (α 30 instead of 0.55 on the ISO 100 chart, β 3795 instead of 3.3 DN² on the image
       scene). Now: take the line through two bins that the most bins agree with (0.7 to 1.4
       times its prediction, slope and intercept ≥ 0), using cross-multiplication only (no
       division in the loop), then refit by least squares on those bins. Measured: α 0.54
       (truth 0.55) on the chart at ISO 100; 9.7 on the chart and 8.3 on the image at ISO 1600
       (truth 8.75). The intercept of that line came out 10 to 100 times too high (150 to
       2,300 DN² against 3 to 16).
     - **Dark-signal β.** The Z 7II NEF has no optical-black samples: on
       both CC0 NEFs the raw margin outside the active area (16 columns left and right, 8 rows
       top and bottom) is illuminated image, continuous with the active area and everywhere
       above the MakerNote black level (1008). So β is not taken from a margin. α stays the
       consensus value; β is the 20th percentile (with the same bias correction as the bins)
       of var_k − α·mean_k over the darkest 1/256 of the usable blocks, at least 32 (173 of
       44,376 blocks on a full frame), floor 0.25 DN². Texture only adds variance, so this is
       an upper bound of β up to the estimator's noise, and an error in α shifts it so that the
       model stays right at the darkest level the frame has. It replaces the line's intercept.
       The set is kept small because real shadows carry texture (darkest 1/32 on the CC0 NEFs:
       89 and 116 DN²; darkest 1/256: 20 and 17). It needs no extra arena (it reuses the
       block scratch) and 8 more bytes of stack. Where the darkest blocks are far above black
       (the synthetic chart at ISO 1600, about 450 DN), β is not resolvable and falls to the
       floor; there it is under 1 % of the variance at that level.
     - The merge uses the consensus model. The **alignment weights** (node texture
       confidence and residual allowance in pass 1) keep the old line through all bins:
       with the consensus model the alignment error rose by up to 0.013 px RMS, and the old
       weights were tuned with the old values.
     - **Cap of the alignment line.** On textured real scenes the line through all bins can
       run 10–400 times above the sensor noise (K-3 III frames at ISO 800: α 14.3 with
       β 278,000 DN² against about 2.2 and under 20 from a same-site frame pair), and then
       the texture test rejects nearly every node and no frame aligns. If fewer than a
       quarter of the nodes pass the texture test with the line, it is capped at
       4 × the physical profile below, per node: var(x) = min(α·x + β, 4·(α_p·x + β_p)).
       Otherwise the line is used as is, so the synthetic scenes, where it was tuned, keep
       their weights (RESULTS.md, "Alignment noise cap").
     - **Cap of the merge slope.** The consensus line also follows texture on such scenes
       (K-3 III at ISO 800: α 14.5–18.3 against 1.7–2.6 from same-site frame pairs), which
       loosens the robustness and motion tests. After the estimate its slope is capped at
       4 × the profile: α ≤ 4·α_p (`psa_noise_cap`; off when the model is given in params).
       β is not capped: a cap at 4·β_p cost up to 0.19 dB of static PSNR on the synthetic
       image scenes, because a tighter noise term rejects more static samples (RESULTS.md,
       "Merge noise cap"). The synthetic scenes and the CC0 Z 7II NEFs stay under the cap.
     - **Noise profile** (`ps_noise_profile`, also the ISO model of the desktop `reference`), the Z 7II at the reference ISO in 14-bit DN
       (black 1008, white 16383): α_p = max(ISO, 64) / 228 DN/DN (unity gain at ISO 228)
       and β_p = (read noise in DN)² per 1/3-stop setting, ISO 32–102400 (for example
       1.77 DN at ISO 100, 4.69 at 320, 2.41 at 400 after the dual-gain step, 8.22 at 1600).
       Between two settings the larger β is taken. It is the fallback model when fewer than
       two bins are usable and the base of the cap. Source: PhotonsToPhotos (William J.
       Claff), charts "Read Noise in DNs versus ISO Setting" and "Input-referred Read Noise
       versus ISO Setting", entry "Nikon Z 7II_14" (full well 55,801 e⁻, unity gain 6.19 EV
       above ISO 3.125), read 2026-12-13 from https://www.photonstophotos.net/Charts/RN_ADU.htm
       and https://www.photonstophotos.net/Charts/RN_e.htm. The two charts agree: read noise
       in e⁻ times ISO/228 gives the DN values. The site states "Copyright 2012-2026 William
       J. Claff, All Rights Reserved" and gives no licence for its data; the core uses 34
       rounded measured values with this citation and does not copy the charts or the data
       set. Replace the table if that use is not acceptable. These are measurements of one
       body, not a calibration of the camera at hand. The previous fallback (α = 0.5 and
       β = 9 DN² at ISO 100, β growing with ISO²) had no source and was about 60 times too
       high in β at ISO 1600 (PRIOR_ART.md F7). A smaller set of physical facts was
       tried in its place: per conversion-gain mode rn² = F² + (E·ISO/228)², anchored at
       ISO 64 and 320 (low gain) and 400 and 6400 (high gain). It misses the measured read
       noise by up to −24 % (variance −42 %) between ISO 500 and 5000, and the starved case
       of `tests/test_noise_cap.c` aligned 0.729 px worst instead of 0.445 px, so the table
       stays.
     - Physical clamps of the fitted values (α 0.01–255, β ≥ 0.25 DN²).
   - **Frame brightness (PRIOR_ART.md F2, RESULTS.md "Frame brightness").** Every frame
     pass streams its frame to the last row and sums, per block of 32 × 32 quads and colour
     (R, G1 + G2, B), every quad of every second quad row; the reference pass keeps the block
     means (u16, 6 bytes per block). A block is usable when the reference mean is ≥ 128 DN,
     the frame mean ≥ 64 DN and neither frame has a clipped sample in it. Per usable block
     the ratio reference / frame (Q14, `ps_udiv32`) goes into the block scratch, which is
     free during frame passes; the frame gain per colour is the median (`psa_select`), Q16
     in `ps_state.gain_q16`. Fewer than 32 usable blocks: the green gain, or 1. Limits
     0.5–2; within 0.2 % of 1 the gain is exactly 1, so a burst without drift keeps its
     output. Median of blocks rather than histogram quantiles: aliased detail and moving
     content shift a per-site histogram (up to 1.4 % without drift) but only give outlying
     block ratios.
4. **Coarse search.** Handheld mode only. Build 1/4-resolution green thumbnails of the
   reference and of each frame, then run block matching per coarse tile around the node. The
   median gives a robust global initial offset.
5. **Fine search, per frame and node.**
   - Start from the predicted position, node + `init` (nominal or recorded offset, given by the
     caller).
   - Run an integer SAD search within ±`search` quad px.
   - Refine with `ica_iterations` inverse-compositional Lucas–Kanade steps: bilinear warp,
     residual, Δ = H⁻¹·Σ g·r. Each step is clamped to ±1 quad px, and the loop stops when
     |Δ| < 1/256 quad px.
   - Node confidence comes from the texture (λmin) and from the final residual normalised by
     the noise model.
   - The SAD search and the ICA residual multiply the frame's green by a **running green
     gain**: the median of the frame's block ratios streamed so far (the blocks lie above the
     nodes being searched), once 32 blocks are known and only when it is more than 0.5 %
     from 1. Normalising brightness per ICA patch (gain and offset, DIS-style) was tried and
     rejected: it also absorbs moving content.
   - Frames are streamed through a ring of green-quad rows that is just tall enough for the
     node patches plus the search window.
6. **Fit.**
   - Fit the accepted nodes by IRLS (Tukey weights) to a translation (`field_model` 0) or an
     affine model (1). Outliers such as moving objects get weight 0.
   - Each weighted least-squares step (`ps_affine_fit`) centres node positions and
     displacements on their weighted means, so the translation decouples and a 2 × 2 system
     is solved (Cramer, Jacobi equilibration to 30 bits). Slopes are Q24 inside `ps_align`
     (Q16 in `ps_field.affine_q16`), the translation is moved back to the frame centre and
     rounded to Q8. A fit is refused, leaving the weighted mean translation, when
     1 − ρ² of the weighted node positions is below 1/4096 or a slope exceeds 1/16.
   - `field_model` 2 adds the per-node residuals:
     - median-filtered over 3×3 nodes;
     - clamped to ±2 px;
     - rejected nodes are filled from the model.
   - The final per-node displacements are stored in `ps_field`, together with confidence,
     spread (local flow irregularity) and residual RMS.
   - A frame is marked invalid, and left out of the merge, when too few nodes are accepted.
     The reference frame always has a zero field.
7. **Precision target.** Better than 0.05 raw px RMS on synthetic shifts at base ISO.
   `tools/z7ii_pixelshift/tests/test_core_align.c` measures this.

## Pass 2: merge (`core/ps_merge.c`)

The merge streams **output bands** of `band_rows` rows. For each band:

1. **Reference band.** Read the reference raw rows that cover the band plus a halo. Per
   reference quad, compute:
   - the guide colour (R, (G1 + G2)/2, B), black subtracted;
   - the **structure tensor**. Gradients come from √x (LUT) of the green quad, using
     2×2-quad forward differences summed over 3×3 quads. The closed-form 2×2 eigen
     decomposition gives λ1 ≥ λ2 and e1.
     - Anisotropy: A = 1 + √((λ1 − λ2)/(λ1 + λ2)).
     - Detail: D = clamp(1 − √λ1/D_tr + D_th, 0, 1).
     - **D_tr has a noise floor (gap G2):** D_tr ≥ 12 · 8·√α s-units. Pure noise
       gives the tensor an edge strength of about 8·√α per gradient (s = 16·√x), about 100
       at ISO 1600, so with the fixed D_tr of 60, D was 0 everywhere at high ISO: every pixel
       was treated as an edge, the denoise kernel never switched on, and `adaptive` scored
       the same as `fast`.
   - the **kernel class**: orientation of e1 in 16 bins over [0, π), anisotropic if A > 1.95,
     and D quantised to 8 levels.
   - Kernel axes, following the corrected formulation in IPOL 2023:
     - k1 = k_detail·((1 − D)·f1 + D·k_denoise) across the edge, with f1 = 1/k_shrink when
       anisotropic, else 1;
     - k2 = k_detail·((1 − D)·f2 + D·k_denoise) along the edge, with f2 = k_stretch when
       anisotropic, else 1;
     - Ω = R·diag(k1², k2²)·Rᵀ.
     - **Flat-area size (gap G2):** with the automatic k_detail, k_denoise is
       rescaled so that k_detail·k_denoise stays 0.30 px · k_denoise (0.9 px) also where
       k_detail is 0.15 px (scale 2, 16+ frames). Halving the flat-area kernel with the detail
       kernel cost 5.6 dB on the ISO 1600 image scene at scale 2.
2. **Weight LUT.** Built once per job. For each class and each offset δ in [−2, 2]² raw px,
   quantised to 1/16 px, store w = exp(−½·δᵀΩ⁻¹δ) in Q15, computed with `ps_exp2_neg_q12`.
   - At accumulation time a weight is then **one table lookup**: no exp, no matrix work per
     sample. This replaces the per-sample 2×2 inverse and exp of the reference algorithm.
3. **Per non-reference frame.**
   - Read the frame rows the band needs, using the field bounds plus the window halo.
   - **Brightness gain.** If pass 1 gave the frame a gain other than 1 (`ps_state.gain_mask`),
     scale its rows per CFA colour: v' = black + ((v − black)·g_Q16 + 2^15) >> 16. Samples
     at the clip level stay there and scaled values above it become the clip level, so the
     clip scan, robustness, veto and accumulation below see an equalised frame. Offset (black) drift is not modelled.
   - **Robustness** (adaptive and handheld): sample the frame's per-quad guide at the warped
     position (bilinear).
     - Per channel, d = local 3×3 mean of the reference minus that of the warped frame.
     - σ² = local 3×3 variance of the reference plus 2·noise(µ)/n.
     - dist = Σ_c max(d_c² − σ²_noise,c, 0)/σ²_c.
     - R = clamp(s·2^(−dist) − t, 0, 1), with s = s1 where the field node is rejected or
       irregular (spread > Mt), and s2 otherwise.
     - **Same-site motion veto (gap G1).** The quad-mean test above cannot see a
       5–9 px travelling ripple or texture that changes within its own local variance, so in
       moving areas most samples of the other frames were trusted (coverage 218/255 inside
       the chart's motion mask). Two frames whose global displacements differ by an integer
       vector with an even sum (within 1/4 px) sample the same green sites of the scene:
       the reference and pattern step 2, steps 1 and 3, and in 8/32-frame series the frames
       that repeat a position. Their green difference has no aliasing, only noise plus
       jitter times gradient.
       - Pairing (per job): each frame is paired with the reference if it is same-site with
         it, else with the next unpaired same-site frame. Frames tested against the
         reference are merged first; the frames of a pair are read and merged together
         (a second frame buffer).
       - Test (per band, per pair): for each green p of the reference quads, frame a is read
         at its green site s_a nearest to p + d_a and frame b at s_a + (d_b − d_a).
         z² = d² / (2·noise(x) + 0.16·maxstep²), capped at 63, with x and maxstep (largest
         difference between the reference green and its four diagonal greens) taken from
         the reference at p, so a residual misalignment of up to about 0.2 px on an edge is
         not taken for motion. Displacements are evaluated once per 8 quads.
       - Decision: a quad whose 3×3 neighbourhood (18 greens, at least 9 tested) has a mean
         z² above 5 is vetoed for both frames of the pair: R = 0. Where two different frames
         tested against the reference both found motion, R = 0 for every frame (persistent
         motion); a single hit vetoes only its own frame, so a transient object in one frame
         does not throw away the others (the `test_core_merge` ghost test: zone-plate ghost
         MAE 0.0130 → 0.0117 at 4 frames, 0.0034 → 0.0030 at 16 frames).
       - Tried and rejected on the eval matrix: vetoing every frame on any hit (failed the
         transient ghost test: MAE 0.058 against 0.003); an extra one-quad dilation (−0.3 to
         −0.7 dB in the static part next to moving objects, no gain inside); a fixed 0.5 px
         fallback kernel (+0.4 dB in moving areas at ISO 100, −0.6 dB at ISO 1600).
       - `motion_pairs = 0` drops the pairs between two non-reference frames and their
         frame buffer (about 2–2.5 MB of arena on the Z 7II); only frames that are same-site
         with the reference are then tested. The camera glue uses it when the arena with
         pairs does not fit pool 0.
       - It only applies to series that contain same-site frames (the pixel-shift pattern).
         Random handheld offsets almost never produce a pair, and those bursts get the
         robustness above unchanged.
     - **Local motion search (opt-in: `ps_params.local_motion`, default 0).** The field is global, so a moving
       object can only be rejected; the float `reference` follows it with its per-tile flow,
       and that, not its robustness statistic, is where its lead in moving regions came from
       (with one global flow it lost it: RESULTS.md, "Local motion compensation"). After the
       test above, per 16×16 raw px tile of the band (8×8 quads):
       - searched if its mean R is below 250/255 and, for a frame with a same-site partner,
         if the pair test found motion in it;
       - integer SSD block search on the quad guide (R2, G2, B2, bilinear between quads) on
         top of the field: ±24 raw px in 2 px steps on every other quad, then 1, ½, ¼ px on
         all quads; vertically limited to the rows the frame buffer already holds;
       - kept if the offset is not zero, halves the SSD of the field, and a neighbouring tile
         found the same offset within ¼ px (single tiles were matches on periodic texture);
       - if a tile moved, the frame is warped and tested again with the tile offsets; in a
         moved tile the same-site veto is skipped and σ² = max(0.4·var_ref, 1.5·noise)
         (no warped variance, no detail term). Accumulation then uses the moved positions.
       Tile offsets are int16 raw px Q8 per tile (arena +11 to +18 KB at full size); no extra
       frame rows. It models rigid translation only: +0.04 to +1.9 dB in the chart's motion
       region, nothing on the image scene. Its thresholds were tuned on seed 1; on held-out
       seeds and a held-out scene (RESULTS.md, "Held-out validation") the chart gain holds at
       8 frames but not at 16, and with the pixel-shift pattern at ISO 100 it costs 0.1–0.3 dB
       (worst 0.43 dB) in the motion part of both image scenes, where it moves tiles on
       non-rigid or low-contrast content and raises ghosting by 3–9 %. It also makes the
       merge 1.5–2× slower on moving content. So it is **off by default**: `local_motion = 0` skips the search and does not reserve the tile
       arrays, and the output is bit-identical to the core before the search was added (59
       runs of `results/motion_local_matrix.csv` reproduced, emulator hashes and arena
       figures back to their pre-search values; RESULTS.md, "Local motion search made
       opt-in"). The desktop tool turns it on with `--local-motion`; the camera glue leaves it
       off. A stricter acceptance test is the open item before it could become a default.
     - Finally a 3×3 min filter over quads. R is stored as u8 per reference quad.
   - **Accumulation** (gather), for each output pixel:
     - q = (left + j/s, top + i/s);
     - q_n = q + d_n(q). The field is evaluated at 16-pixel block corners and interpolated
       incrementally;
     - for each raw sample (u, v) in the 2×2 (fast) or 3×3 (adaptive, handheld) window
       around q_n: c = CFA(u, v), w = LUT[class(q)][δ], and add w·R·(v − black + 1024) and
       w·R to `num[c]` and `den[c]`. Both are u32; the +1024 offset keeps the values
       non-negative and is removed when normalising.
4. **Reference frame, last.** Its weights are floored at 1, so every channel has a nonzero
   denominator.
   - Where the accumulated robustness of the other frames is low (fewer than about N/4 frames
     trusted), the reference uses the **fallback class**: isotropic, k_detail·k_denoise. Its
     own samples then fill the area smoothly instead of leaving noise or ghosts.
5. **Normalise.** out_c = num_c/den_c − 1024, via a 1/den reciprocal table with clz
   normalisation (no runtime divide). Then scale by 65535/(white − black_c) and clamp.
   - Clipped highlights (white = 16383, measured; RESULTS.md, "Clip level"): clipped
     samples stay in at the clip level. Where a channel's window held a clipped sample and
     the merged value is within 1 DN of clip, the output is exactly 65535, the DNG
     WhiteLevel. The robustness distance and the motion veto leave clipped channels out.
   - The coverage mask (Σ R/(N − 1)) goes to `emit_mask` when present.

### Algorithms (`ps_params_default`)

| mode | field | search | kernel | window | robustness | fallback |
|---|---|---|---|---|---|---|
| fast | translation | ±2 quad px | one isotropic class (k_detail) | 2×2 | off | floor only |
| adaptive | affine + local residual, step 512 | ±4 | anisotropic classes | 3×3 | auto (on), same-site veto; local motion search only with `local_motion = 1` | yes |
| handheld | affine + local, step 128, coarse search | ±16 | anisotropic | 3×3 | on, s1 when the flow is irregular, same-site veto; local motion search only with `local_motion = 1` | yes |
| legacy (desktop) | upstream global LK, top 512 rows | ±0.5 px | nearest-site placement | 1 | none | none |
| reference (desktop) | IPOL v1.2.2 style, float | pyramid | exact exp, per-sample Ω⁻¹ | 3×3 | Wronski | yes |

k_detail defaults to auto (0): 0.30 raw px, or 0.15 px at scale 2 with 16 or more frames, where the half-step pattern samples every channel on a 0.5 px lattice. With auto, the flat-area kernel stays 0.9 px in both cases (see "Flat-area size" above).

`motion_pairs` defaults to 1; it only matters for the robust modes.
`local_motion` (in the byte of padding after `motion_pairs`, so
`sizeof(ps_params)` and every other offset are unchanged) defaults to 0; it also only
matters for the robust modes.

Memory cost of the gap fixes (full Z 7II geometry, `ps_job_memory`, adaptive): 4 frames at
band 64 27.94 → 31.50 MB (28.66 MB with `motion_pairs = 0`), band 8 8.85 → 10.97 MB
(9.01 MB); 16 frames at scale 2, band 64 35.64 → 38.38 MB (36.04 MB).

## Desktop tool (`tools/z7ii_pixelshift`)

- `z7ii-pixelshift merge --input DIR --output OUT.dng --algorithm legacy|reference|adaptive|fast|handheld --scale 1|2 --motion-compensation auto|on|off [--local-motion] --benchmark [--bench-json F] [--mask M.pgm] [--tiff T.tif]` (`--local-motion` sets `ps_params.local_motion = 1`; `eval` and `bench` take it too)
- `merge` refuses a series whose frames differ from the first in ISO, exposure time,
  f-number, focal length or lens model (the same fields the camera glue checks).
- `z7ii-pixelshift synth --output DIR --frames N [--scene chart|image --image NEF] [--pattern pixelshift|handheld] [--iso N] [--motion] [--jitter PX] [--small]`: writes a burst of NEFs from the Z 7II template (or an in-memory evaluation).
- `z7ii-pixelshift eval ...`: generates a synthetic burst in memory, runs all algorithms, and reports alignment error and PSNR/SSIM/false colour/ghosting against the ground truth, as CSV/JSON.
- `z7ii-pixelshift bench ...`: per-stage timing, peak memory, allocation count, bytes read and written, MP/s, as CSV/JSON.

### Test data

There are no real pixel-shift NEF series available. The tool synthesises them:
- The NEF container comes from a real CC0 Z 7II 14-bit uncompressed sample (raw.pixls.us `Z72_0031.NEF`).
- The scene is an analytic chart or that real image.
- Known sub-pixel shifts, an optical PSF and a box pixel aperture are applied.
- Then RGGB sampling, Poisson–Gaussian noise for the ISO, and optional moving objects.
- The raw margin outside the active area is rendered as scene (the chart's neutral 0.18
  surround) with the same noise, not as optical black. That matches the real Z 7II NEFs,
  whose margin is illuminated image (RESULTS.md, "Noise constant β"), so the generator has no
  black margin.
- The ground truth is the same scene seen through PSF plus a 1-px aperture at the output sample positions.
- Tuning and validation: the merge thresholds of G1, G2, the β fit and the local search were tuned on seed 1 of the
  chart and of the `Z72_0031.NEF` scene. They are checked on seeds 2–6 and on the other CC0
  NEF (`Z72_0027.NEF`) as a scene never used for tuning, with each feature switched off in
  turn (RESULTS.md, "Held-out validation"). A threshold change should be tuned on some seeds
  and accepted on others. Over seeds, the standard deviation of PSNR is a few hundredths of a
  dB on the image scenes, up to 0.8 dB on the chart (pixel shift) and 2.6 dB with the handheld
  pattern.
