/* SPDX-License-Identifier: MIT */
/* Lens identification and DNG lens metadata for ps_core output (freestanding, integer only).
 *
 * The lens table itself is generated data (ps_lens_db.h, CC BY-SA 3.0 because it contains
 * Lensfun-derived coefficients), produced by tools/z7ii_pixelshift/scripts/gen_lens_table.py
 * from tools/z7ii_pixelshift/data/lenses.json and Lensfun-format XML files. Only ps_lens.c
 * includes it. This header and ps_lens.c are MIT.
 *
 * Matching: the Exif LensModel string first (ASCII case, spaces and '/' ignored), then the Nikon
 * LensData LensID when the caller has one. Either way the focal length and the f-number of
 * the shot must fit the lens (focal within 1 mm of the lens range, f-number not wider than
 * 0.95 x the maximum aperture), so a wrong string or a shared LensID cannot select a lens
 * that does not fit the shot.
 *
 * Lens corrections are written as DNG OpcodeList3 (big-endian, DNG 1.6.0.0 chapter 6), in
 * this order, each flagged optional (flags bit 0):
 *   1. FixVignetteRadial (opcode 3, DNG 1.3) when the lens has vignetting data for the shot's
 *      f-number: gain = 1 + k0 r^2 + k1 r^4 + k2 r^6 + k3 r^8 + k4 r^10, r = 1 at the
 *      farthest corner, the pixel is multiplied by the gain (DNG SDK dng_vignette_radial_function).
 *      The table holds one gain per 1/3-stop f-number, interpolated from the Lensfun "pa"
 *      calibration by gen_lens_table.py the way Lensfun interpolates it.
 *   2. WarpRectilinear2 (opcode 14, DNG 1.6) when the lens has distortion and/or lateral CA
 *      data: the Lensfun ptlens model exactly (its radial polynomial has odd powers), one
 *      plane, or three planes (R, G, B) when Lensfun TCA data exists (the TCA model composed
 *      with the distortion, exact up to r^14).
 * Vignetting comes first: Lensfun measures it on the uncorrected (distorted) frame.
 * Per-shot data first: when the NEF carries the lens's own coefficients (ps_lens_shot below,
 * read from NikonNEFInfo), FixVignetteRadial and/or WarpRectilinear2 are built from them, for
 * any lens, and the table fills only what the shot does not have.
 * Why optional: a reader older than DNG 1.6 cannot apply WarpRectilinear2. The DNG SDK skips
 * an optional opcode whose version is newer than the reader and throws a bad-format error
 * for a required one (dng_opcode::AboutToApply, dng_opcode_Unknown::Apply); a required 1.6
 * opcode would also force DNGBackwardVersion 1.6 (dng_opcode_list::MinVersion counts only
 * required opcodes), so every older reader would refuse the file. Readers that know an
 * opcode apply it whatever the flag says. There is no approximate even-polynomial
 * WarpRectilinear (opcode 1) fallback: it cannot follow ptlens (about 4 px off at the corner
 * for the 14 mm); readers without DNG 1.6 opcodes can use their Lensfun module instead.
 * Coefficients are for a 3:2 frame centred on the optical axis (the full Z 7II frame, 1x or
 * 2x); other geometries get no opcode.
 */
#ifndef PS_LENS_H
#define PS_LENS_H

#include <stdint.h>
#include "ps_dng.h"

enum {
    PS_LENS_NAME = 48,          /* bytes per name, NUL included */
    PS_LENS_MATCHES = 3,
    PS_LENS_SERIALS = 2,
    PS_LENS_WARP_TERMS = 15,    /* WarpRectilinear2 kr0..kr14 (r^0..r^14)        */
    PS_LENS_WARP_PLANES = 3,
    PS_LENS_VIG_TERMS = 5,      /* FixVignetteRadial k0..k4                       */
    PS_LENS_VIG_STOPS = 32,     /* f-numbers with a vignetting gain per lens      */
    /* header 16 + N + planes x (15 kr, kt0, kt1, min, max radius) + centre + reciprocal flag */
    PS_LENS_WARP2_BYTES_1 = 16 + 4 + 1 * 19 * 8 + 2 * 8 + 4,
    PS_LENS_WARP2_BYTES_3 = 16 + 4 + 3 * 19 * 8 + 2 * 8 + 4,
    PS_LENS_VIGNETTE_BYTES = 16 + 5 * 8 + 2 * 8,             /* header + k0..k4 + centre */
    PS_LENS_OPCODES_MAX = 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_3
};

typedef struct ps_lens_vignette {
    uint16_t fnumber_n, fnumber_d;          /* the f-number this gain is for (e.g. 56/10)  */
    uint64_t k[PS_LENS_VIG_TERMS];          /* FixVignetteRadial k0..k4, IEEE-754 bits     */
} ps_lens_vignette;

typedef struct ps_lens_entry {
    char make[16];                          /* Exif LensMake written to the DNG            */
    char model[PS_LENS_NAME];               /* Exif LensModel written to the DNG           */
    char match[PS_LENS_MATCHES][PS_LENS_NAME]; /* LensModel strings the lens writes        */
    uint16_t lens_id;                       /* Nikon LensData LensID, 0 = unknown          */
    uint8_t lens_id_shared;                 /* the ID is also used by another lens         */
    uint8_t warp_planes;                    /* WarpRectilinear2 planes: 0 none, 1, or 3 (R, G, B) */
    uint32_t spec[8];                       /* LensSpecification: 4 rationals (n, d)       */
    uint32_t constant_serial[PS_LENS_SERIALS]; /* LensSerialNumber values shared by every copy */
    uint32_t warp_aspect[2];                /* frame w:h the coefficients are for          */
    uint64_t warp_kr[PS_LENS_WARP_PLANES][PS_LENS_WARP_TERMS]; /* kr0..kr14 per plane, IEEE bits */
    int32_t ptlens_e8[3];                   /* source ptlens a, b, c times 1e8 (exact)     */
    int32_t tca_e8[6];                      /* source TCA vr, vb, cr, cb, br, bb times 1e8 (linear: kr, kb, 0...) */
    uint32_t hugin_scale_e8;                /* corner radius / Lensfun r = 1, times 1e8    */
    uint32_t vig_error_e9;                  /* max |gain x Lensfun pa - 1| over the stops, x1e9 */
    uint32_t vig_count;                     /* entries used in vig[]                       */
    ps_lens_vignette vig[PS_LENS_VIG_STOPS];/* ascending f-number                          */
} ps_lens_entry;

/* Lens corrections the body records in every NEF: raw SubIFD tag 0xc7d5 NikonNEFInfo, a
 * "Nikon\0" block holding a small little-endian TIFF whose entries 5 (DistortionInfo) and 6
 * (VignetteInfo) carry the coefficients the lens reports for the shot (version "0100"; tag
 * names from ExifTool, layout below verified on Z 7II and Z 8 files). Signed rationals:
 *   both blocks: 0x08 radius R that r = 1 stands for (mm, 88474/4096 = 21.6 on Z bodies),
 *                0x10 polynomial degree (vignette 8, distortion 4);
 *   VignetteInfo:   gain G(r) = 1 + v1 r^2 + v2 r^4 + v3 r^6, v1..v3 at 0x24, 0x34, 0x44; the
 *                   other slots of the r^0..r^7 row (0x14, 0x1c, 0x2c, 0x3c, 0x4c) must be 0;
 *   DistortionInfo: the corrected pixel at radius r samples the recorded image at
 *                   radius m r (1 + d1 r + d2 r^2 + d3 r^3), d1..d3 at 0x14, 0x1c, 0x24, the
 *                   r^4 slot 0x2c must be 0; m = 1 / (1 + e), e at 0x40 (the scale that keeps
 *                   the corrected frame filled). Byte 4 is the body's distortion
 *                   correction state (ExifTool "DistortionCorrection", the field Adobe Camera
 *                   Raw reads to decide whether to apply the built-in profile): 0 no lens
 *                   (block ignored), 1 "On (Optional)", 3 "On (Required)" (block used),
 *                   2 "Off" (distortion_off: no WarpRectilinear2 at all, neither from the
 *                   shot nor from the table, as ACR does), other values: block ignored.
 * Evidence for the models and normalisations (lab falloff, Lensfun, the camera's own JPEG
 * geometry): LENS_METADATA.md, "Per-shot lens data". FixVignetteRadial and WarpRectilinear2
 * normalise r to the frame corner instead, so the coefficients are rescaled by
 * s = corner / R, the corner of the 35.9 mm wide 3:2 frame: s^2 = 359^2 13 / (3600 R^2). */
typedef struct ps_lens_shot {
    /* The two DistortionInfo flags come first: their stores can be merged into one 16-bit
     * store, which must be aligned (a guest without MMU faults on unaligned accesses). */
    uint8_t has_distortion;                 /* DistortionInfo present, non-zero, usable    */
    uint8_t distortion_off;                 /* DistortionInfo byte 4 = 2: correction Off   */
    uint8_t has_vignette;                   /* VignetteInfo present and usable             */
    int32_t vig_n[3];   uint32_t vig_d[3];  /* v1..v3                                      */
    uint32_t vig_radius_n, vig_radius_d;    /* R of VignetteInfo, mm                       */
    int32_t dist_n[3];  uint32_t dist_d[3]; /* d1..d3                                      */
    uint32_t dist_radius_n, dist_radius_d;  /* R of DistortionInfo, mm                     */
    uint32_t dist_scale_n, dist_scale_d;    /* e                                           */
} ps_lens_shot;

/* Parse a NikonNEFInfo value (`bytes` bytes as stored in the NEF). Fills `shot` (zeroed
 * first) and returns has_vignette | has_distortion << 1. A block is used only when its
 * version, degree and empty slots are as above, the radius is 10..40 mm, the coefficients
 * are not all zero, the vignetting gain stays within 1/2..64 on the frame and the distortion
 * mapping r -> m r (1 + ...) rises monotonically to below 1.25 at the corner. */
uint32_t ps_lens_shot_parse(const uint8_t *nefinfo, uint32_t bytes, ps_lens_shot *shot);

/* The DNG coefficients of a parsed shot, as IEEE-754 bit patterns computed with integer
 * arithmetic (correctly rounded to within one unit in the last place):
 * FixVignetteRadial k0..k4 (k3 = k4 = 0) and WarpRectilinear2 kr0..kr14 of one plane
 * (kr0 = m, kr_i = m d_i s^i for i = 1..3, the rest 0). Return 0 when the block is absent. */
int ps_lens_shot_vignette(const ps_lens_shot *shot, uint64_t k[PS_LENS_VIG_TERMS]);
int ps_lens_shot_warp(const ps_lens_shot *shot, uint64_t kr[PS_LENS_WARP_TERMS]);

/* Number of entries and entry i (0 when out of range). */
uint32_t ps_lens_count(void);
const ps_lens_entry *ps_lens_at(uint32_t index);

/* Find the lens. lens_model may be 0, lens_id 0 = unknown. focal/fnumber with d == 0 or
 * n == 0 are not checked. Returns 0 when nothing fits. */
const ps_lens_entry *ps_lens_find(const char *lens_model, uint32_t lens_id, ps_urational focal,
                                  ps_urational fnumber);

/* The vignetting gain for a shot at `fnumber`: the table stop nearest in stops, if it lies
 * within 1/6 stop. 0 when the lens has no vignetting data or the f-number is unknown or
 * outside the calibrated range. */
const ps_lens_vignette *ps_lens_vignette_for(const ps_lens_entry *lens, ps_urational fnumber);

/* Serialise OpcodeList3 for an image of width x height (the stage 3 image, before any
 * DefaultCrop) shot at `fnumber`. Returns the byte count, 0 when the lens has no
 * correction data for the shot, the geometry does not match, or cap is too small. */
uint32_t ps_lens_opcode_list3(const ps_lens_entry *lens, uint32_t width, uint32_t height,
                              ps_urational fnumber, uint8_t *out, uint32_t cap);

/* The same with the shot's own lens data first: FixVignetteRadial from `shot` when it has
 * VignetteInfo, else from the table; WarpRectilinear2 from `shot` when it has non-zero
 * DistortionInfo (one plane), else from the table; no WarpRectilinear2 at all when the shot's
 * distortion correction was Off (shot->distortion_off). Shot data needs a 3:2 frame and no
 * table entry (lens may be 0); shot may be 0. */
uint32_t ps_lens_opcode_list3_shot(const ps_lens_entry *lens, const ps_lens_shot *shot,
                                   uint32_t width, uint32_t height, ps_urational fnumber,
                                   uint8_t *out, uint32_t cap);

/* 1 when an Exif LensSerialNumber string carries no information: empty, only zeros or
 * spaces, or a value the lens is known to write on every copy. */
int ps_lens_serial_is_constant(const ps_lens_entry *lens, const char *serial);

/* Apply the lens to DNG metadata that the caller has filled from the NEF:
 *   - lens == 0: only drops a lens serial that is empty or only zeros;
 *   - otherwise: LensMake/LensModel/LensSpecification from the table, the lens serial
 *     dropped when constant, and OpcodeList3 written for m->width x m->height at
 *     m->fnumber. */
void ps_lens_apply(const ps_lens_entry *lens, ps_dng_meta *m);

/* ps_lens_apply, with OpcodeList3 from ps_lens_opcode_list3_shot: written also for a lens
 * that is not in the table when the shot carries its own lens data. */
void ps_lens_apply_shot(const ps_lens_entry *lens, const ps_lens_shot *shot, ps_dng_meta *m);

#endif
