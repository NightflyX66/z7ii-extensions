/* SPDX-License-Identifier: MIT */
/* Synthetic burst generator with exact ground truth (desktop only, float OK). */
#ifndef Z7PS_SYNTH_H
#define Z7PS_SYNTH_H

#include <stdint.h>
#include "burst.h"

enum synth_scene { SYNTH_CHART = 0, SYNTH_IMAGE = 1 };
enum synth_pattern { SYNTH_PIXELSHIFT = 0, SYNTH_HANDHELD = 1 };

typedef struct synth_params {
    int scene;                    /* enum synth_scene                                       */
    const char *image_path;       /* SYNTH_IMAGE: a NEF (decoded with LibRaw) used as scene  */
    unsigned frames;              /* 4, 8, 16, 32                                           */
    int pattern;                  /* enum synth_pattern                                     */
    double jitter_px;             /* pixel shift: gaussian IBIS error per axis (e.g. 0.03)  */
    double handheld_px;           /* handheld: random translation range (e.g. 3.0)          */
    double rotation_deg;          /* small per-frame random rotation (handheld), 0 = none   */
    double psf_sigma_px;          /* optical blur in raw px (e.g. 0.35)                     */
    unsigned iso;                 /* noise level; 64 = base                                 */
    int motion;                   /* 0 none, 1 = moving objects (car, person, water, leaves) */
    unsigned raw_width, raw_height, left, top, width, height; /* 0 = Z 7II full frame     */
    uint32_t seed;
    double truth_bl_sigma_out;    /* > 0: also render truth->rgb_bl, B further blurred by a
                                   * Gaussian of this sigma in OUTPUT px (eval: 0.30)        */
    double exposure;              /* scene radiance factor before the sensor; 0 or 1 = none.
                                   * Above 1 the bright parts exceed the raw clip level
                                   * (white 16383) and clip there, as on the camera; the
                                   * truth clips at 65535 in the same places              */
    double gain_jitter;           /* per-frame brightness drift (flicker, exposure error): frame
                                   * n > 0 collects gain_n times the light of frame 0, gain_n
                                   * uniform in [1 - J, 1 + J] (e.g. 0.03); 0 = none       */
    double gain_jitter_colour;    /* extra per-frame, per-channel factor, uniform in
                                   * [1 - Jc, 1 + Jc] (colour shift of the light); 0 = none  */
    double offset_jitter_dn;      /* per-frame offset added after the noise, uniform in
                                   * [-O, +O] DN, frames n > 0 (black drift); 0 = none       */
} synth_params;

void synth_default(synth_params *p);

/* Brightness of frame n relative to frame 0 (the default reference): gain per channel
 * R, G, B and offset in DN, as drawn by synth_generate from gain_jitter, gain_jitter_colour,
 * offset_jitter_dn and seed. Frame 0 is always gain 1, offset 0. */
void synth_frame_photometry(const synth_params *p, unsigned n, double gain[3], double *offset_dn);

/* Ground-truth image on the output grid at `scale`: linear camera RGB, ps_sink contract
 * (black 0, white 65535), interleaved u16, out_w x out_h (= width*scale x height*scale). */
typedef struct synth_truth {
    uint32_t width, height, scale;
    uint16_t *rgb;
    uint8_t *motion_mask;         /* 255 where any frame differs from the reference scene    */
    uint16_t *rgb_bl;             /* band-limited truth (truth_bl_sigma_out > 0), else 0     */
} synth_truth;

/* Build an in-memory burst (memory frames, metadata filled with Z 7II-like values, truth
 * displacements set) and, if truth != 0, its ground truth at `scale`. Returns 0 on success. */
int synth_generate(const synth_params *p, unsigned scale, burst *out, synth_truth *truth,
                   char *err, size_t err_len);
void synth_truth_free(synth_truth *t);

#endif
