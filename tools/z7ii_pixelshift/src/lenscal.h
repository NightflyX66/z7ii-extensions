/* SPDX-License-Identifier: MIT */
/* Lens calibration in Lensfun's models (desktop only, float OK), from Nikon Z 7II NEFs and,
 * for calibration only, raws of other full-frame bodies (lc_raw_load).
 *
 * Frame: the image area of the body, RGGB from the origin (Z 7II: 8256 x 5504, left 16 / top
 * 8 inside the 8288 x 5520 raw), linear values = raw - black (1008 per site on the Z 7II, from
 * the MakerNote). Lensfun's radii are relative to the frame size, so any full-frame 3:2 body
 * gives the same normalised coordinates.
 * Coordinates are active-area pixels, pixel centres at integers, origin top left, landscape
 * as stored; the optical centre is the frame centre ((w - 1) / 2, (h - 1) / 2), as in
 * Lensfun (modifier.cpp, lfModifier::lfModifier with the lens centre at 0, 0).
 *
 * Normalisations (Lensfun libs/lensfun/modifier.cpp, mod-coord.cpp, mod-subpix.cpp,
 * mod-color.cpp):
 *   pa vignetting      r = 1 at the frame corner: r = d / (hypot(w, h) / 2);
 *   ptlens, TCA poly3  r = 1 at half the short side of a 3:2 frame ("Hugin scale"):
 *                      r = d / (hypot(w, h) / sqrt(13)), = d / (h / 2) for 8256 x 5504.
 * Models (Lensfun include/lensfun/lensfun.h.in):
 *   pa:      observed = ideal x (1 + k1 r^2 + k2 r^4 + k3 r^6);
 *   ptlens:  r_d = r_u (a r_u^3 + b r_u^2 + c r_u + 1 - a - b - c), r_d = where the camera
 *            recorded the point, r_u = where a straight-line projection puts it;
 *   linear:  r_R = r_G kr, r_B = r_G kb;  poly3: r_R = r_G (br r_G^2 + cr r_G + vr), same for
 *            blue; r_G = green radius of a feature, r_R = radius of the same feature in red.
 */
#ifndef Z7PS_LENSCAL_H
#define Z7PS_LENSCAL_H

#include <stdint.h>
#include <stdio.h>
#include "ps_core.h"

enum { LC_R = 0, LC_G = 1, LC_B = 2 };

/* Colour planes of the active area at half resolution, linear (black subtracted), float.
 * R sample (i, j) sits at active pixel (2j, 2i), B at (2j + 1, 2i + 1); G is the mean of the
 * two greens of the quad and sits at (2j + 0.5, 2i + 0.5). */
typedef struct lc_frame {
    uint32_t w, h;          /* active area (8256 x 5504)                    */
    uint32_t pw, ph;        /* plane size (4128 x 2752)                     */
    float *p[3];            /* R, G, B                                      */
    float *gfull;           /* full-resolution green (w x h) or 0, see lc_frame_add_green */
    double white;           /* white - black: largest linear value          */
    uint32_t clipped;       /* raw samples at or above white                */
} lc_frame;

/* raw: raw_width x raw_height u16 (nef_load_full). Requires the RGGB phase at the active
 * origin. Returns 0 on success. */
int lc_frame_from_raw(const uint16_t *raw, const ps_frame_info *fi, lc_frame *f, char *err, size_t err_len);
void lc_frame_free(lc_frame *f);
/* Add a full-resolution green image (greens as recorded, the missing ones at R and B sites as
 * the mean of their 4 green neighbours), used by lc_refine_lines for subpixel feature
 * positions. Returns 0 on success. */
int lc_frame_add_green(lc_frame *f, const uint16_t *raw, const ps_frame_info *fi, char *err, size_t err_len);

/* ---------------------------------------------------------------- vignetting */
typedef struct lc_vignetting {
    double k[3];            /* Lensfun pa k1, k2, k3                        */
    double level;           /* fitted centre level (linear raw units)       */
    double gx, gy;          /* fitted linear illumination gradient, per corner radius */
    double rms_rel;         /* RMS of (block - model) / model               */
    double corner_ev;       /* -log2 V(1): falloff at the corner, in stops  */
    double corner_ev_sigma; /* formal 1-sigma of corner_ev (joint fit)      */
    uint32_t blocks, used;  /* blocks measured / kept by the robust fit     */
} lc_vignetting;

/* Fit pa on plane `plane` (LC_G normally) of a flat-field frame: block means (block x block
 * plane pixels), model level (1 + gx X + gy Y) V(r) with X, Y the offsets from the centre
 * over the corner radius, Gauss-Newton with Huber weights on relative residuals. Same as
 * lc_vig_add_frame(LC_VIG_FLAT) + lc_fit_vignetting_blocks(illum 1) on one frame. */
int lc_fit_vignetting(const lc_frame *f, int plane, uint32_t block, lc_vignetting *out,
                      char *err, size_t err_len);

/* Block means of one or more frames of the same lens and aperture, for a joint fit. */
typedef struct lc_vig_blocks {
    size_t n, cap;
    double *X, *Y, *S, *I;  /* offsets over the corner radius, r^2, block mean      */
    uint32_t *frame;        /* frame index of each block                            */
    uint32_t frames;        /* frames added                                         */
    uint32_t measured;      /* blocks measured (before masking)                     */
} lc_vig_blocks;

/* LC_VIG_FLAT: every unclipped block (flat fields). LC_VIG_SMOOTH: real photos (overcast
 * sky, uniform ground): only blocks whose log level differs from the mean of their 8
 * neighbours by less than smooth_tol (texture, edges and clouds with structure are dropped). */
enum { LC_VIG_FLAT = 0, LC_VIG_SMOOTH = 1 };
int lc_vig_add_frame(lc_vig_blocks *b, const lc_frame *f, int plane, uint32_t block, int mode,
                     double smooth_tol, char *err, size_t err_len);
void lc_vig_blocks_free(lc_vig_blocks *b);

/* Joint fit over all frames in b: shared pa k1..k3, per frame a level and an illumination
 * field. illum 1: 1 + gx X + gy Y; illum 2: + qxy X Y + qd (X^2 - Y^2) (the two second-order
 * terms that are not radially symmetric; a radially symmetric light field cannot be told
 * apart from vignetting in a single scene). out->level/gx/gy are those of frame 0;
 * out->corner_ev_sigma is the formal 1-sigma error of the corner falloff (spatially
 * correlated scene residuals make the true error larger). */
int lc_fit_vignetting_blocks(const lc_vig_blocks *b, int illum, lc_vignetting *out,
                             char *err, size_t err_len);

/* ---------------------------------------------------------------- TCA */
typedef struct lc_tca {
    double kr, kb;                  /* linear model                           */
    double vr, cr, br, vb, cb, bb;  /* poly3 model                            */
    uint32_t tiles_r, tiles_b;      /* tiles kept                             */
    double rms_px_r, rms_px_b;      /* weighted RMS of tile shifts vs linear model, px */
    double corner_px_r, corner_px_b;/* (k - 1) x corner radius: red/blue shift at the corner */
} lc_tca;

/* Lateral CA from high-contrast edges: per tile, the radial shift of R (and B) against G
 * that best explains R = gain G(shifted) + offset (Gauss-Newton, Keys cubic interpolation
 * of G), then weighted robust fits of the linear and poly3 models over all tiles. */
int lc_fit_tca(const lc_frame *f, uint32_t tile, lc_tca *out, char *err, size_t err_len);

/* ---------------------------------------------------------------- distortion */
typedef struct lc_line {
    uint32_t n, cap;
    double *x, *y;
} lc_line;

typedef struct lc_lines {
    uint32_t count, cap;
    lc_line *line;
} lc_lines;

/* Text file: one point per line "x y" (active-area pixels), blank line between straight
 * lines, '#' comments. Returns 0 on success. */
int lc_read_points(const char *path, lc_lines *out, char *err, size_t err_len);
void lc_lines_free(lc_lines *l);
int lc_lines_add(lc_lines *l, uint32_t line, double x, double y);

enum { LC_FEATURE_EDGE = 0, LC_FEATURE_LINE = 1 };

/* Turn rough guide polylines (points clicked on the uncorrected image) into subpixel feature
 * points on the full-resolution green (lc_frame_add_green, else the G plane): every step_px along each guide, the strongest edge (largest
 * gradient) or the centre of a thin dark/bright line within +-search_px across it. */
int lc_refine_lines(const lc_frame *f, const lc_lines *guides, int feature, double search_px,
                    double step_px, lc_lines *out, char *err, size_t err_len);

typedef struct lc_distortion {
    double a, b, c;                 /* Lensfun ptlens                         */
    double rms_px, max_px;          /* straightness residuals after the fit   */
    double rms0_px;                 /* the same with a = b = c = 0            */
    uint32_t lines, points, rejected;
    double corner_px;               /* r_d - r_u at the corner, px            */
} lc_distortion;

/* Fit ptlens a, b, c so that the undistorted points of every line lie on a straight line
 * (Levenberg-Marquardt on the perpendicular distances to each line's total least squares
 * fit, one pass of 3.5 sigma outlier rejection). w, h: frame size (8256 x 5504). */
int lc_fit_distortion(const lc_lines *lines, uint32_t w, uint32_t h, lc_distortion *out,
                      char *err, size_t err_len);

/* ptlens helpers in pixels for a w x h frame: distorted radius of an undistorted one and
 * the inverse (Newton). */
double lc_ptlens_distort_px(double a, double b, double c, double r_u_px, uint32_t w, uint32_t h);
double lc_ptlens_undistort_px(double a, double b, double c, double r_d_px, uint32_t w, uint32_t h);

/* ---------------------------------------------------------------- input (lenscal_raw.c) */
/* A raw frame for calibration: the Z 7II through nef_io, other full-frame bodies (Nikon Z FX
 * NEFs, Sony ILCE-7/9/1 ARWs) through LibRaw when built with it. The frame origin is moved to
 * a red site (RGGB quad); width x height is the body's 3:2 image area. Calibration only: the
 * merge and DNG path reads Z 7II NEFs only. */
typedef struct lc_raw {
    uint16_t *raw;              /* raw_width x raw_height                          */
    ps_frame_info info;         /* geometry, black per quad site, white            */
    char make[64], model[64], lens_model[128];
    double fnumber, focal, focal35;
    int z7ii;                   /* 1: Z 7II NEF through nef_io                     */
    const char *decoder;        /* "nef_io" or "LibRaw"                            */
} lc_raw;

/* 1 for the full-frame bodies accepted for calibration (Exif Make/Model as in the file or
 * as LibRaw normalises them). */
int lc_body_full_frame(const char *make, const char *model);
int lc_raw_load(const char *path, lc_raw *r, char *err, size_t err_len);
void lc_raw_free(lc_raw *r);

/* Binary PGM (P5, 8 or 16 bit) as the image for lc_refine_lines, for bodies whose raw data
 * cannot be decoded (e.g. the luminance of a camera JPEG with distortion control off, same
 * pixel grid as the raw image area). Only gfull and the G plane are set. */
int lc_frame_from_pgm(const char *path, lc_frame *f, char *err, size_t err_len);

/* ---------------------------------------------------------------- output */
typedef struct lc_xml {
    const char *maker, *model, *mount, *comment;
    double focal;
    int has_distortion;
    lc_distortion distortion;
    int has_tca, tca_poly3;
    lc_tca tca;
    uint32_t vignetting_count;
    const double *aperture;          /* per vignetting entry                  */
    const lc_vignetting *vignetting;
    const double *distance;          /* focus distances written for each vignetting entry */
    uint32_t distance_count;
} lc_xml;

/* A Lensfun database file holding one <lens> (cropfactor 1, Nikon Z mount). */
int lc_write_xml(FILE *out, const lc_xml *x);
/* The lenses.json entry fields that point gen_lens_table.py at that file. */
void lc_write_json_hint(FILE *out, const lc_xml *x, const char *xml_name);

/* The normal-equation solver of the fits above (exposed for tests): a x = b, a symmetric
 * n x n, a and b overwritten. Returns 0 on success, -1 when singular under the
 * relative pivot test; *min_rel_pivot (may be 0) gets the smallest |pivot| / sqrt(a_ii a_jj). */
int lc_solve_normal(int n, double *a, double *b, double *x, double *min_rel_pivot);

#endif
