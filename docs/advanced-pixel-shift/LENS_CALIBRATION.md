# Lens calibration on the Nikon Z 7II (Lensfun models)

`z7ii-pixelshift lenscal` measures vignetting, lateral chromatic aberration (TCA) and
distortion of a lens from NEFs shot on a **Nikon Z 7II** (or raws of other full-frame bodies,
below), in the models of the Lensfun lens database. The result is a Lensfun `<lens>` entry that

1. can be contributed to Lensfun (data under CC BY-SA 3.0), so darktable, RawTherapee and
   every other Lensfun-based program get the lens, and
2. goes into `tools/z7ii_pixelshift/data/lensfun/`, from where `gen_lens_table.py` turns it
   into DNG opcodes for the pixel-shift DNGs (FixVignetteRadial, three-plane
   WarpRectilinear2; LENS_METADATA.md).

Written for the two Viltrox lenses of this project, the **AF 35mm F1.2 LAB Z** and the
**AF 14mm F4.0 Air Z**, but it works for any Z-mount prime on the Z 7II. The data now in the
table for these two lenses, and how it was obtained, is in "Viltrox data" below.

Inputs:

- **Nikon Z 7II NEFs** (Exif Model `NIKON Z 7_2`, raw 8288 x 5520, active area 8256 x 5504 at
  left 16 / top 8, RGGB, black 1008, white 16383), read by the tool's own NEF reader.
- **Other full-frame bodies, for calibration only**, when the tool is built with LibRaw:
  Nikon Z FX bodies (Z 5, Z 5II, Z 6, Z 6II, Z 6III, Z 7, Z 8, Z 9, Z f) and Sony ILCE-7*,
  ILCE-9*, ILCE-1*. The frame must be 3:2 (within 1.5 %), at least 3000 px wide, and not a
  crop mode (Exif FocalLengthIn35mmFormat within 5 % of the focal length). The origin is moved
  to a red site so the colour planes have the same layout as on the Z 7II; black is LibRaw's
  per-channel black, white its maximum. Lensfun's radii are relative to the frame (corner for
  `pa`, half the short side for `ptlens`/`poly3`), so a result from another full-frame 3:2 body
  applies to the Z 7II for the same optical design. Not modelled (as in Lensfun): the sensor
  cover glass and the pixel's response to steep ray angles, which differ between bodies and
  matter most for vignetting in the corners of wide lenses. Nikon "High Efficiency" NEFs (Z 8,
  Z 9, Z f) are not decoded by LibRaw 0.22 and are refused. The merge and DNG path stays
  Z 7II only.
- **Images for distortion only**: `--distortion-pgm` reads a binary PGM (8 or 16 bit) on the
  raw image grid, e.g. the luminance of the full-size camera JPEG embedded in a raw, taken
  with distortion control off.

## What is measured, and how

All fits work on linear raw data: black level subtracted, no demosaicing, no white balance.
The colour planes are the Z 7II Bayer sites (R, mean of the two greens, B) at their true
positions inside the 2 x 2 quad. The optical centre is the frame centre (as in Lensfun).

| Defect | Lensfun model (`lensfun.h`) | Normalisation (Lensfun `modifier.cpp`) | Method |
|---|---|---|---|
| Vignetting | `pa`: observed = ideal x (1 + k1 r² + k2 r⁴ + k3 r⁶) | r = 1 at the frame corner | Flat fields, one or more per aperture. Green plane in 16 x 16 blocks (32 x 32 px; about 44,000 blocks on the Z 7II), clipped blocks dropped. Model level_f x L_f(X, Y) x V(r) per frame f, with V shared by all frames of the aperture: the light field L_f absorbs uneven light (`--illumination linear`: 1 + gx X + gy Y; `quadratic`: also X Y and X² - Y²). Joint Gauss-Newton on log residuals with Huber weights; the printout gives the formal error of the corner falloff. `--vignetting-mode smooth` keeps only blocks whose log level is within `--smooth-tol` (default 0.005) of the mean of their 8 neighbours, which lets real photos of smooth surfaces (overcast sky, sand, snow) be used. |
| TCA | `linear`: r_R = kr r_G, r_B = kb r_G; `poly3`: r_R = r_G (br r_G² + cr r_G + vr) | poly3: r = 1 at half the short side (Hugin scale) | For every 48 x 48 px tile with edges (about 19,000 on a full checkerboard), the radial shift δ that best explains R(q) = α G(q - δ u) + β (Gauss-Newton, Keys cubic interpolation of G, u = radial direction). Then a weighted, robust (Huber) fit of the model over all tiles. Same for blue. |
| Distortion | `ptlens`: r_d = r_u (a r_u³ + b r_u² + c r_u + 1 - a - b - c) | r = 1 at half the short side (Hugin scale) | Points along lines that are straight in the scene. Each point is undistorted with the current a, b, c (Newton), every line gets a total least squares fit, and Levenberg-Marquardt minimises the perpendicular distances. One pass of 3.5 sigma outlier rejection. |

Sources for the conventions: Lensfun `libs/lensfun/modifier.cpp` (coordinate systems:
"for the vignetting model pa, r = 1 is the corner of the image", Hugin models r = 1 at half
the height), `mod-color.cpp` (pa applied as 1 + k1 r² + k2 r⁴ + k3 r⁶ on the uncorrected
image; `rescale_polynomial_coefficients` with hypot(36, 24) / crop / 2), `mod-subpix.cpp`
(TCA: `ModifyCoord_TCA_Linear` multiplies by kr / kb, poly3 `Rd = Ru (b Ru² + c Ru + v)`,
applied after the distortion), `mod-coord.cpp` (ptlens), `include/lensfun/lensfun.h.in`
(model formulas), `data/db/lensfun-database.dtd` (the XML written here validates against
it).

### Accuracy on synthetic Z 7II frames (`test_lenscal`, part of ctest)

The test renders full-size Z 7II raw frames (8288 x 5520, RGGB, black 1008, shot and read
noise) with known defects and runs the same code as the command:

| Case | Truth | Result |
|---|---|---|
| Vignetting, joint fit of 2 frames with different quadratic light fields and a textured band (14.5 % of blocks), `smooth` mode | same pa | corner 1.1684 EV (truth 1.1668), 75,024 of 88,752 blocks kept |
| Vignetting, in memory and through a real Z 7II NEF container (copy of the CC0 sample `Z72_0031.NEF` with the raw strip replaced, read back by `nef_io`) | pa -0.7180 0.2649 -0.1015 (1.167 EV at the corner) x a 3 % / -1.5 % gradient | max \|V/V_true - 1\| = 4.4e-5 over the frame, corner 1.1668 EV (truth 1.1668), gradient 0.0300 / -0.0150 |
| TCA, linear | kr 1.00030, kb 0.99960 (+1.49 / -1.98 px at the corner) | kr 1.0003001, kb 0.9996000; model error at most 0.0003 px |
| TCA, poly3 | vr 1.0002 cr 0.0002 br -0.0001 / vb 0.9997 cb -0.0001 bb 0.00005 | poly3 within 0.0013 px over the frame (the linear model is 0.27 px off on this truth) |
| Distortion, exact point lists | Lensfun 14 mm ptlens a 0.03431 b -0.11264 c 0.09647 (-46 px at the corner) | a, b, c to 1e-12, radius error 1.8e-12 px |
| Distortion, from the image: thin dark lines, guide points up to 2.5 px off | same | 30 lines, 7,250 points, straightness rms 0.046 px, radius error at most 0.005 px |
| Distortion, from the image: edges (crossing grid), guides up to 2.5 px off | same | 7,271 points, rms 0.115 px, radius error at most 0.070 px |

The Lensfun XML written by the command is read back by `gen_lens_table.py` in the same test.
What the test cannot show is how real shots behave (light falloff of the wall, focus,
texture); the command prints residuals and warnings for that (below).

## Camera settings (Z 7II)

Same for every shot:

- **Photo shooting menu > Vignette control: Off.**
- **Photo shooting menu > Auto distortion control: Off.**
- **Photo shooting menu > Diffraction compensation: Off.**
  These settings act on JPEGs and are recorded for raw converters; with them off nothing
  in the file or in a converter's "as shot" path corrects the lens behind the tool's back.
- Image quality **NEF (RAW)**, NEF (RAW) recording **Lossless compressed** (or
  Uncompressed), **14-bit**. Image area **FX (36 x 24)**. (Lossy compressed and 12-bit
  NEFs are rejected by the reader.)
- ISO 64 to 200. Active D-Lighting off (it changes the exposure), Long exposure NR off.
- Tripod, VR off, electronic front-curtain shutter or 2 s self-timer.
- Nothing else in the frame should move (people, leaves) for TCA and distortion shots.

## Shooting checklist (en español)

**Ajustes:** Control de viñeta **Off**, Control automático de distorsión **Off**,
Compensación de difracción **Off**, NEF (RAW) **sin pérdida** (o sin comprimir), **14 bits**,
zona de imagen **FX**, ISO 64–200, trípode, VR apagado, obturador con primera cortinilla
electrónica o temporizador de 2 s. Todas las fotos con la Z 7II.

### 1. Viñeteo (una foto por diafragma)

- Superficie **uniforme y sin textura**: una pared blanca mate iluminada de forma pareja (sin
  sol directo, sin manchas de luz), o mejor un difusor: papel blanco o metacrilato opal
  pegado delante del objetivo y apuntado a un cielo nublado uniforme.
- **Desenfoca** a propósito (enfoque manual a la distancia mínima si apuntas a una pared
  lejana, o a infinito si la pared está muy cerca) para que no quede ninguna textura.
- Exposición: modo A con el diafragma fijo; ajusta la compensación para que el centro quede
  alto en el histograma **sin quemar nada** (la herramienta avisa si hay más de 0,1 % de
  píxeles saturados). +1 a +1,7 EV sobre la medición suele ir bien.
- No muevas la cámara ni la luz entre fotos; una foto por diafragma, en paradas completas:
  - **Viltrox AF 35mm F1.2 LAB Z:** f/1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16.
  - **Viltrox AF 14mm F4.0 Air Z:** f/4, 5.6, 8, 11, 16, 22.
  (Si el objetivo cierra menos de lo que dice la lista, para en su diafragma mínimo; la
  herramienta toma el diafragma del Exif.)
- Opcional: repetir la serie enfocada a la distancia mínima; da una segunda `distance` en
  el XML. Sin eso se escribe el mismo viñeteo para cerca (10 m) y lejos (1000 m), como en
  muchas entradas de Lensfun.

### 2. Aberración cromática lateral (TCA)

- Un motivo con **bordes negros/blancos nítidos en todo el encuadre, incluidas las
  esquinas**: un tablero de ajedrez impreso en papel mate que llene el cuadro, o una fachada
  con muchas aristas contra un cielo nublado. Para el 14 mm el motivo tiene que ser grande o
  estar cerca, porque tiene que llenar todo el cuadro.
- Enfoque preciso (con lupa en el visor), f/5.6 a f/8 (la TCA depende poco del diafragma;
  Lensfun guarda un solo valor por focal).
- 2 o 3 fotos, moviendo un poco la cámara entre ellas; la herramienta promedia.
- Sin sobreexponer los blancos.

### 3. Distorsión (líneas rectas)

- Algo con **muchas líneas rectas que crucen todo el encuadre, sobre todo cerca de los bordes
  y las esquinas**: una fachada moderna, un muro de ladrillo o azulejos, marcos de ventanas,
  una cuadrícula impresa grande. Las líneas solo tienen que ser rectas en la realidad; no
  hace falta que la cámara esté perfectamente frontal.
- Distancia de enfoque típica de uso: **35 mm**: unos 3 a 10 m; **14 mm**: unos 2 a 5 m.
  f/8, enfoque preciso.
- 1 o 2 fotos.
- Luego, en el ordenador (ver "Distortion: picking guide points" abajo): exportar el verde
  con `--export-green`, abrir el PGM en GIMP u otro editor y anotar 4 a 10 puntos sobre cada
  línea (más en el 14 mm, que curva más), de 15 a 30 líneas, horizontales y verticales,
  repartidas por todo el cuadro, sin limitarse al centro.

### 4. Antes de irte

- Revisa en la cámara que las fotos de viñeteo no tengan zonas quemadas y que las de TCA y
  distorsión estén bien enfocadas en las esquinas.
- Guarda los NEF de cada objetivo en carpetas separadas (`35/vignetting`, `35/tca`,
  `35/distortion`, igual para `14/`).

## Commands

Build the tool first (tools/z7ii_pixelshift/README.md). The model string is the name the
entry gets in Lensfun and in the DNG. For the 14 mm use Lensfun's existing name, so the new
data joins the existing entry: `Viltrox AF 14mm f/4.0 Z/FE`. For the 35 mm (not in Lensfun
yet) use the name the DNG already writes: `Viltrox AF 35mm f/1.2 LAB Z`.

```sh
T=tools/z7ii_pixelshift/build/z7ii-pixelshift

# 35 mm: everything
$T lenscal --maker Viltrox --model "Viltrox AF 35mm f/1.2 LAB Z" --focal 35 \
    --vignetting 35/vignetting/*.NEF \
    --tca 35/tca/*.NEF \
    --distortion-points 35/lines.txt --distortion-nef 35/distortion/DSC_0001.NEF --feature edge \
    --xml viltrox_35mm_f1.2_lab_z7ii.xml

# 14 mm: vignetting and TCA (Lensfun already has its distortion)
$T lenscal --maker Viltrox --model "Viltrox AF 14mm f/4.0 Z/FE" --focal 14 \
    --vignetting 14/vignetting/*.NEF --tca 14/tca/*.NEF \
    --xml viltrox_14mm_f4_z7ii.xml
```

What the output says and what to watch:

- Per NEF: body, lens string, focal length, f-number, clipped samples.
- Per raw: body, decoder (Z 7II reader or LibRaw), frame size, lens string, focal length,
  f-number, clipped samples; a note when the body is not a Z 7II.
- Vignetting per aperture: k1 k2 k3, falloff at the corner in EV with its formal error, and
  per frame the fitted light field, the rms around the fit and the blocks used. Above 2 % rms
  the tool warns (texture, dust, uneven light); in `flat` mode above 5 % it refuses the
  frame. A light field above a few percent means the light was uneven; the fit removes it to
  the order chosen, but a radially symmetric part (a sky brighter straight up) cannot be told
  from vignetting and ends up in k1..k3. Run `linear` and `quadratic` and compare: if the
  corner value moves by more than about 0.1 EV, the scene is not good enough.
- TCA per frame: kr, kb, the shift at the corner in px, tiles used, rms of the tile shifts.
  Frames of the same lens should agree to about 1e-5 in kr and kb.
- Distortion: a, b, c, lines and points used, points rejected, the straightness rms before
  and after (it should drop from several px to about 0.1-0.3 px on real shots), and the
  distortion at the corner in px and % (negative = barrel).
- `--mount` (default `Nikon Z`, repeatable) and `--comment` (default "Taken with" and the
  body) set the matching XML lines.
- `--tca-model poly3` writes the three-term model; keep `linear` (default) unless poly3
  clearly lowers the rms in the printout of several frames.

### Distortion: picking guide points

```sh
$T lenscal --distortion-nef 35/distortion/DSC_0001.NEF --export-green 35/lines.pgm
```

writes the uncorrected full-resolution green channel (8256 x 5504, 8-bit, square-root tone
curve). Open it in an image editor that shows the pointer position in pixels (GIMP: the
bottom-left corner of the window) and write the points into a text file:

```
# 35 mm, DSC_0001.NEF: x y in pixels of the PGM
# line 1: roof edge, top of the frame
212 318
1650 287
4100 270
6600 284
8050 310

# line 2: left window frame
...
```

One point per line of text, a blank line between straight lines, `#` for comments. The
points only need to lie within a few pixels of the edge or thin line (`--search`, 8 px by
default): with `--distortion-nef` the tool finds the feature every 16 px along the guide
(`--feature edge` for the boundary between a dark and a bright area, `--feature line` for a
thin dark or bright line such as a grout line), then fits. `--write-points found.txt` saves
what it found, to check against the image. Without `--distortion-nef`, the points themselves
are used, so they must then be precise (zoom in to 400 % or more).

Hints: use 4 to 10 guide points per line (more where it bends, near the corners of the
14 mm); avoid lines that pass through the centre (they carry no information); cover the
corners. Lines must be continuous edges: if an edge is interrupted (a drainpipe in front of
a wall), split it into two lines.

## Putting the result into the DNG table

The command prints the change for `data/lenses.json`. For the 35 mm:

1. Copy the XML to `tools/z7ii_pixelshift/data/lensfun/viltrox_35mm_f1.2_lab_z7ii.xml`.
2. In `data/lenses.json`, entry "Viltrox AF 35mm f/1.2 LAB Z": set `"lensfun_model":
   "Viltrox AF 35mm f/1.2 LAB Z"` and `sources.calibration` to the line the tool printed.
3. From `tools/z7ii_pixelshift`:
   `python3 scripts/gen_lens_table.py --lenses data/lenses.json --lensfun data/lensfun/*.xml
   --output ../../extensions/plugins/pixel_merge/core/ps_lens_db.h`
4. Add the file to NOTICE (CC BY-SA data list), with the source of every number, rebuild, run ctest (the
   `lens_table_up_to_date` test picks up every XML in `data/lensfun/`), `check_core.sh` and
   the module build.

For the 14 mm only step 1 (another file name), 3 and 4: its `lensfun_model` already names
the Lensfun entry. The generator merges entries of the same model from all XML files
(Lensfun distortion + your TCA and vignetting). Two different entries of the same kind
(say, a second distortion) stop it with an error; remove one.

The DNG then carries FixVignetteRadial for the shot's f-number (one gain per 1/3 stop,
interpolated like Lensfun does) and a three-plane WarpRectilinear2 (distortion + TCA).
The table is the fallback: when the NEF of the shot carries the lens's own VignetteInfo or
non-zero DistortionInfo, that opcode is built from the NEF instead
([LENS_METADATA.md](LENS_METADATA.md), "Per-shot lens data from the NEF"). A table
vignetting entry still matters for lenses or bodies that leave VignetteInfo out, and a table
distortion entry for lenses that report zeros, as the 35 mm does.

## Submitting to Lensfun

Lensfun keeps third-party lenses such as Viltrox in `data/db/misc.xml` of
<https://github.com/lensfun/lensfun>; the existing 14 mm entry came in through a GitHub issue
with uploaded calibration data (issue #2859, noted in `data/lensfun/viltrox_14mm_misc.xml`).

1. Check the XML: `xmllint --noout --dtdvalid lensfun-database.dtd your.xml` with
   `data/db/lensfun-database.dtd` from a Lensfun checkout. (The files written by `lenscal`
   validate.)
2. Test it locally: copy the file to Lensfun's user database directory
   (`~/.local/share/lensfun/` on Linux) and use darktable's or RawTherapee's lens module, and check a few real
   photos: straight lines straight, no colour fringes at the corners, even sky.
3. Open an issue (or a pull request that adds the `<lens>` block, or merges the new
   `<tca>` / `<vignetting>` lines into the existing 14 mm entry, in `data/db/misc.xml`) at
   <https://github.com/lensfun/lensfun>. Say that it was measured on a Nikon Z 7II with the
   corrections off, which apertures and distances, and attach two or three sample NEFs
   (one per kind). The comment `<!-- Taken with Nikon Z 7II -->` is already in the file.
4. Data accepted into Lensfun is under CC BY-SA 3.0, the licence of the database; the files
   in `data/lensfun/` of this repository are under the same licence and listed in NOTICE.

Lensfun also runs a calibration service that computes the entry from uploaded RAW files
(linked from <https://lensfun.github.io/>); the shooting rules above match what it asks for,
so the same NEFs can be uploaded there as a cross-check.

### Ready contribution for the two Viltrox lenses

`tools/z7ii_pixelshift/data/lensfun/upstream/viltrox_misc_additions.xml` holds both entries in
the layout of Lensfun's `misc.xml`: the existing 14 mm entry with one `<vignetting>` line
added, and a new 35 mm LAB Z entry (vignetting only). It validates against
`lensfun-database.dtd` from Lensfun master (`xmllint --noout --dtdvalid`). It is not read by
the generator (the same numbers are in `data/lensfun/`). Nothing has been submitted.

Suggested issue text (lensfun/lensfun, "New lens / additional data: Viltrox AF 35mm f/1.2
LAB Z and AF 14mm f/4.0 vignetting"):

> Vignetting data for two Viltrox full-frame lenses, in the misc.xml format (attached,
> validated against lensfun-database.dtd).
>
> 1. Viltrox AF 35mm f/1.2 LAB Z (new entry, Nikon Z): pa at f/1.2, 1.4, 1.8, 2, 2.5, 2.8,
>    4, 5.6 and 8. Converted from the lens's own vignetting coefficients as recorded by a
>    Nikon Z 8 in NEF MakerNote VignetteInfo (identical in all frames of one aperture,
>    focus 6.7 m to infinity). Corner falloff 2.36 EV at f/1.2, 1.18 EV at f/2, 0.62 EV
>    from f/5.6, close to independent review measurements (2.2 EV at f/1.2, 1.2 EV at f/2).
>    Max error of the pa fit 0.08 EV at f/1.2, under 1 % from f/1.8.
> 2. Viltrox AF 14mm f/4.0 Z/FE (existing entry): one pa line at f/10, measured on a Sony
>    ILCE-7 raw of a uniform overcast scene, with the camera's recorded shading
>    compensation (which Sony applies to the raw) removed. Corner 2.9 EV, ±0.3 EV.
>
> No distortion or TCA: the available raws did not give consistent results. No sample raws
> can be attached (the source images are not ours to redistribute); the method and checks
> are described in the comments of the file.

Lensfun prefers calibrations from the contributor's own raws. If the maintainers ask for
images, shoot the series in "Shooting checklist" and submit those instead; the 35 mm entry
in particular rests on manufacturer data read from the files, not on an independent
measurement.

## Viltrox data

No calibration series shot on the Z 7II exists yet for either lens, and no published profile
with a usable licence was found: Lensfun has only the 14 mm distortion (issue #2859, measured
on a Z6III with Hugin); Adobe LCP files are under Adobe's EULA and Lensfun does not accept
conversions of them (issue #2554); DxO, Capture One and Viltrox publish nothing reusable; no
community Lensfun XML for either lens was found (pixls.us, darktable and RawTherapee forums).
What is in the table comes from two other sources: the lens's own correction data recorded
in raw files, and measurements made with `lenscal` on public sample raws. The sample images
were used for measurement only; they are not in this repository and are not redistributed.

| Lens | Parameter | In the table | Source |
|---|---|---|---|
| 35 mm F1.2 LAB Z | vignetting | yes, f/1.2 to f/8 | lens data recorded by a Nikon Z 8 (NEF VignetteInfo) |
| 35 mm F1.2 LAB Z | distortion, TCA | no | no consistent measurement |
| 14 mm F4.0 Air | distortion | yes (unchanged) | Lensfun misc.xml (Z6III) |
| 14 mm F4.0 Air | vignetting | yes, one entry (f/10) | `lenscal` on a Sony ILCE-7 raw + the camera's recorded shading compensation |
| 14 mm F4.0 Air | TCA | no | measured frames disagree |

### 35 mm: vignetting from the lens data in Z 8 NEFs

Nikon Z bodies store, in every NEF, the vignetting coefficients the lens reports (MakerNote
NikonNEFInfo 0xc7d5 > VignetteInfo 0x0006, version 0100, three coefficients per shot; tag
names from the ExifTool Nikon tag documentation). They were read from the headers of the 68
NEFs of the DPReview sample gallery of this lens (Nikon Z 8, firmware 3.10, LensModel
`Viltrox AF 35mm f/1.2 LAB Z`); the full raws are Nikon "High Efficiency" files that LibRaw
cannot decode, so only the header and the embedded JPEGs were usable. The coefficients are
the same in every frame of one aperture, at focus distances from 6.7 m to infinity, and the
lens reports nine apertures (f/1.2 to f/8; f/9 and beyond repeat f/8). The distortion
coefficients in the same files (DistortionInfo) are all zero.

Since then the block layout has been read in full: the value at offset 0x08 of the block is
the radius r = 1 stands for, 88474/4096 = 21.6 mm (Nikon's full-frame image height, the
corner within 0.13 %), and the even-power reading was cross-checked on a NIKKOR Z 24-70mm
f/2.8 S against Lensfun (LENS_METADATA.md, "Per-shot lens data from the NEF"). The pixel-shift
DNG now builds FixVignetteRadial directly from the shot's VignetteInfo when the NEF has it;
the table entry below is the fallback.

Reading: correction gain G(r) = 1 + k1 r² + k2 r⁴ + k3 r⁶ with r = 1 at the frame corner, and
falloff V = 1 / G. Nikon does not document the normalisation. The first check below decides
it; the second is weak supporting evidence only:

1. Corner falloff log2 G(1) against lab measurements of raw files:

   | f/ | lens data (EV) | OpticalLimits, 45 MP Nikon Z (EV) | LensTip, Sony A7R IIIa (EV) |
   |---|---|---|---|
   | 1.2 | 2.36 | 2.22 | 2.92 |
   | 1.4 | 1.78 | | 2.46 |
   | 1.8 | 1.34 | | |
   | 2 | 1.18 | 1.22 | 1.52 |
   | 2.5 | 1.03 | | |
   | 2.8 | 0.90 | 1.02 | 1.28 |
   | 4 | 0.63 | 0.86 | 1.01 |
   | 5.6 | 0.62 | 0.83 | |
   | 8 | 0.62 | | |

   Within 0.15 EV of OpticalLimits (same mount) to f/2.8, 0.2 EV lower from f/4. LensTip
   tested the FE version on a Sony body and measures more throughout (sensor and method
   differ). Read with r = 1 at half the frame height instead, the f/1.2 corner would be
   about 6.5 EV, which no review reports.
2. Radial shape: a tripod pair of the same scene at f/1.2 and f/8 (embedded camera JPEGs,
   aligned to within 1 px). The brightness ratio of the two, against the ratio the lens data
   predicts, should follow a constant power (the JPEG tone curve). It does not with either
   normalisation: the effective power drifts by about a factor of 2 over r = 0.5 to 0.95 with
   the corner normalisation and by about 2.7 with the half-height one, and the result depends
   on the reference region. The corner reading drifts less, but the JPEG tone curve, the
   depth of field at f/1.2 and the scene make this check inconclusive on its own.

Conversion to Lensfun `pa`: 1 / G is not a polynomial in r², so k1..k3 are the minimax fit of
V_pa / V on r² in [0, 1]. Maximum error 5.5 % (0.08 EV) at f/1.2, 1.8 % at f/1.4, under 1 %
from f/1.8. The DNG table then refits the gain (FixVignetteRadial) from the `pa` terms: corner
gain 2.44 EV at f/1.2 (the 0.08 EV fit error included), 1.19 EV at f/2, 0.62 EV at f/8; gain
fit error at most 0.48 %.

Uncertainty: the values are the manufacturer's correction, not an independent measurement.
Whether the camera's vignette control applies the full gain or a part of it is not known; the
lab comparison suggests the full falloff at wide apertures and up to 0.2 EV less than measured
from f/4. Distances closer than 6.7 m are not covered (Lensfun uses the same values).

### 35 mm: distortion and TCA (not included)

- The lens reports zero distortion coefficients, and the two lab reviews disagree on the sign
  (LensTip −1.05 % moustache on the FE version, OpticalLimits about +0.7 % pincushion on a
  pre-production Z copy).
- With no decodable raw, distortion was tried on the full-size embedded JPEGs of a tripod
  pair (f/1.2 and f/8), along the straight lines of a bridge (`--distortion-pgm`); the
  embedded JPEGs of the other frames have the camera's distortion control on. The fits gave corner displacements from −39 px to +48 px at
  straightness rms 1.0 to 2.3 px, depending on the frame and the lines: not consistent, so no
  distortion entry.
- Nikon JPEGs always have lateral CA corrected in the camera, so no TCA can be measured from
  them.

### 14 mm: vignetting from a Sony ILCE-7 raw

The only raws of this lens found with uncropped, uniform areas are the FE version's samples
of the Radojuva.com review (Sony ILCE-7, 24 MP). The FE and Z versions share the optical
formula. The best frame for vignetting is DSC09616: f/10, focus at infinity, overcast light,
the whole frame filled by beach sand.

1. `lenscal --vignetting-mode smooth --smooth-tol 0.02 --illumination linear`: 5,470 of 23,500
   blocks kept, rms 6.3 % (sand texture), light field 3 % / −28 % (the light falls off towards
   the water), corner −1.10 EV with formal error ±0.03 EV. Over the mask tolerances and light
   field orders tried, −1.08 to −1.22 EV. `flat` mode gave −1.12 EV but rms 10 % and was
   refused.
2. That frame was shot with shading compensation on (SubIFD VignettingCorrection "Auto").
   Sony bodies apply it to the raw data, so the measurement is only what the camera left. The
   table it used is in the file (VignettingCorrParams, 16 knots, the same in the SR2 and
   MakerNote copies). Its reading is the one darktable uses for Sony embedded corrections
   (`src/iop/lens.cc`, embedded metadata, after Freddie Witherden's work in darktable pull
   request 7092): knot i at (i + 0.5) / 15 of the half diagonal, V = 2^(0.5 − 2^(v / 8192 − 1)).
   Squared, as the checks below require, the camera removed this much falloff:

   | r | 0.5 | 0.7 | 0.82 | 0.9 | 1.0 |
   |---|---|---|---|---|---|
   | measured after camera correction (EV) | −0.35 | −0.50 | −0.59 | −0.71 | −1.10 |
   | removed by the camera, squared reading (EV) | −0.39 | −0.81 | −1.23 | −1.50 | −1.70 |
   | total = entry in the table (EV) | −0.74 | −1.32 | −1.81 | −2.20 | −2.81 |
   | total with the unsquared reading (EV) | −0.55 | −0.91 | −1.20 | −1.46 | −1.96 |

   The total is fitted as `pa` k1 −2.24290, k2 2.54581, k3 −1.16993 (corner −2.91 EV, largest
   error 6.8 % against the piecewise-linear knot table); the DNG gain fit adds at most 1.3 %.
3. Checks: Phillip Reeve measured 2.7 EV at f/5.6 to f/16 and 3.0 EV at f/4 (FE); OpticalLimits
   about 3 EV at f/4 in raw and 1.3 to 1.5 EV left with the camera correction on, which matches
   the −1.1 EV measured here after correction. The unsquared reading (−1.96 EV) does not fit
   these numbers.

Uncertainty: corner ±0.3 EV (one natural scene, a 24 MP sensor of another make, an inferred
reading of the Sony table). The entry is used at every aperture; at f/4 the corners are
about 0.3 EV darker (overcast sky rows of f/4 frames: −0.8 to −1.0 EV at r = 0.82 after the
camera correction, against −0.6 at f/10). Joint fits of the f/4 sky frames were not stable
(rms 10 to 40 %), so no f/4 entry was written.

### 14 mm: distortion cross-check

The Lensfun entry (Z6III) gives −1.48 % at the corner relative to r = 0.25, against −1.45 %
barrel measured by OpticalLimits: kept unchanged. The Sony DistortionCorrParams of the same
files, read as darktable reads them (r_d / r_u = 1 + D / 16384), give only about −0.53 %, a
difference of about 47 px at the Z 7II corner; the Sony table appears to be a partial
correction and is not used. Straight lines in the Radojuva frames (brick walls, horizon) were
not clean enough to fit a new `ptlens` (straightness rms about 14 px).

### 14 mm: TCA (not included)

`lenscal --tca` on three ILCE-7 frames (24 MP, focus at infinity):

| Frame | f/ | kr | kb | corner R / B on the Z 7II frame, poly3 fit (px) |
|---|---|---|---|---|
| DSC00109 | 4 | 1.0000525 | 1.0001083 | −0.98 / +1.91 |
| DSC00372 | 8 | 1.0002412 | 0.9998933 | +0.07 / +0.37 |
| DSC09585 | 4 | 0.9998949 | 1.0003695 | −2.07 / +3.51 |

The corner shifts are those of the poly3 fit of each frame (the linear kr / kb above give
+0.19 / +0.39, +0.87 / −0.39 and −0.38 / +1.34 px on the ILCE-7 frame), so even the two
models of one frame disagree. The frames disagree by more than their own scatter (they should agree to about 1e-5), and
Sony bodies always correct lateral CA in the raw data (ChromaticAberrationCorrParams: red
table −232 to −45, about −0.2 to −0.4 px), so what is measured is a residual. OpticalLimits
reports at most 0.7 px. Not included until a Z 7II series is available.

### Replacing this data

A Z 7II series shot by the "Shooting checklist" above, run through the commands in
"Commands", replaces all of it: the new XML goes to `data/lensfun/` in place of
`viltrox_35mm_f1.2_lab_z.xml` and `viltrox_14mm_vignetting.xml` (the generator stops on two
vignetting entries of the same aperture and distance).

## Limits

- Primes only (one focal length per entry), crop factor 1, the full FX frame.
- Vignetting uses the green channel; Lensfun has one vignetting set for all channels.
- TCA does not depend on the aperture in Lensfun; shoot it at f/5.6 to f/8.
- Distortion needs the guide points; the automatic part only refines them. A fully automatic
  line detector was judged too fragile for facades with clutter.
- Focus distance is not read from the NEF (MakerNote not decoded); the distances in the XML
  come from `--distance`.
- Nothing here runs on the camera, and nothing reads or writes camera firmware.
- Raws of other bodies: no cover-glass or pixel-angle model (as in Lensfun); Sony and other
  bodies that correct vignetting or CA in the raw data need that correction removed by hand
  (see the 14 mm above).
