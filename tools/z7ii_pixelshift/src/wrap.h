/* SPDX-License-Identifier: MIT */
/*
 * wrap: desktop-only test input from other cameras' pixel-shift raws (Sony ARW, Pentax PEF
 * multi-shot), decoded with LibRaw and written into Z 7II NEF containers so that the merge
 * can be run on real sensor data. The pixels are the source camera's own samples (cropped or
 * padded to the Z 7II frame, optionally mirrored or flipped as a whole); nothing is
 * synthesised. The real ISO, per-site black level and as-shot white balance go into the
 * container metadata; the source white level is mapped to 16383 by a recorded gain.
 *
 * The camera module never uses this path, and the merge itself stays Z 7II-only (nef_io.h).
 */
#ifndef Z7PS_WRAP_H
#define Z7PS_WRAP_H

#include <stddef.h>
#include <stdint.h>

/* One decoded source frame, origin on a red site (RGGB quads). */
typedef struct wrap_src {
    uint16_t *px;                 /* width x height samples                                */
    uint32_t width, height;       /* visible area, even                                    */
    uint16_t black[4];            /* R, G1, G2, B                                          */
    uint32_t white;               /* source white level: LibRaw maximum, or linear_max (F14) */
    double wb[4];                 /* as-shot multipliers R, G1, G2, B over green           */
    uint32_t iso;
    unsigned shot, shots;         /* shot index and raw image count of the file            */
    char make[64], model[64];
} wrap_src;

enum wrap_flip { WRAP_FLIP_NONE = 0, WRAP_FLIP_H = 1, WRAP_FLIP_V = 2, WRAP_FLIP_HV = 3 };
enum wrap_pad { WRAP_PAD_MIRROR = 0, WRAP_PAD_BLACK = 1 };

/* 1 when the tool was built with LibRaw (wrap needs it). */
int wrap_available(void);

/* Number of raw images in a file (1 for a single shot), 0 on error. */
unsigned wrap_shot_count(const char *path, char *err, size_t err_len);

/* Decode shot `shot` of `path`. Returns 0 on success. */
int wrap_load(const char *path, unsigned shot, wrap_src *s, char *err, size_t err_len);
void wrap_free(wrap_src *s);

/* Global translation of `b` against `a` (same camera), measured on the CFA-invariant 2x2 box
 * sum of the white-balanced, black-subtracted samples in the central region: integer search
 * over +-search px, then a parabolic sub-pixel fit. Convention of the core: d = position in b
 * of the scene point seen at q in a, minus q. Returns 0 on success; *score is the SSD ratio
 * of the best integer shift to the mean of its neighbours (lower is a sharper minimum). */
int wrap_measure(const wrap_src *a, const wrap_src *b, int search, double *dx, double *dy, double *score);

/* Pick a flip of the whole frame, a reference and an order so that the measured shifts
 * (d[i] of frame i against frame 0, source orientation) match the Z 7II 4-frame nominal
 * pattern (0,0) (-1,0) (-1,+1) (0,+1) px. order[k] = source index of output frame k.
 * Returns the RMS mismatch in px. n must be 4. */
double wrap_pick_order(const double *dx, const double *dy, unsigned n, int *flip, unsigned *order);

/* Write source frame s as a Z 7II raw canvas (8288 x 5520, active 8256 x 5504 at 16, 8):
 * flip, centre crop or pad (mirror the source per CFA plane, or fill with black) and map
 * levels as black + (v - black) x gain, gain = scale x (16383 - black) / (white - black)
 * (1.0 for a 14-bit source at scale 1; scale < 1 lowers the signal like a darker exposure
 * read at the same black level, without adding anything). gain_q16 receives the G1 gain in
 * Q16, black_out the per-site black of the canvas (R, G1, G2, B). */
int wrap_canvas(const wrap_src *s, int flip, int pad, double scale, uint16_t *canvas, uint16_t black_out[4],
                uint32_t *gain_q16);

#endif
