/* SPDX-License-Identifier: MIT */
/* Desktop-only merge modes that are not part of ps_core. */
#ifndef Z7PS_MODES_H
#define Z7PS_MODES_H

#include "burst.h"

/* legacy: the in-camera algorithm of v0.42.0. Uses alignment.h and pixels.h of that version
 * verbatim from legacy_v042.h (merge_nominal,
 * merge_probe_band, merge_select_fit, merge_accumulate) with a desktop driver that
 * mirrors output.c (merge_align / merge_read_aligned / band loop). Output follows the
 * ps_sink contract (black subtracted, white -> 65535, camera RGB, no WB) so it is
 * directly comparable. Lateral CA correction is NOT applied (same as the other modes).
 * Requires frames in {4,8,16,32}, Z 7II geometry, scale = 1 for 4/8 and 2 for 16/32
 * (the legacy rule). Fills profile if given. */
int legacy_merge(burst *b, ps_sink sink, ps_hal hal, ps_profile *profile,
                 int32_t *measured_dx_q8, int32_t *measured_dy_q8);

/* reference: scientific float implementation of Handheld Multi-Frame Super-Resolution
 * (Wronski et al. 2019) following the IPOL 2023 v1.2.2 implementation (Lafenetre,
 * Facciolo, Eboli): quad-grey pyramid block matching + ICA refinement per tile, structure
 * tensor anisotropic kernels, robustness with noise model, gather accumulation over a 3x3
 * Bayer window, reference fallback. Whole frames in memory, multithreaded (GCD).
 * scale 1 or 2. Fills measured displacement at the image centre per frame. */
typedef struct reference_params {
    unsigned scale;
    int robustness;               /* 1 = on */
    unsigned tile;                /* alignment tile (grey px), 0 = from SNR */
    unsigned ica_iterations;      /* default 3 */
} reference_params;

int reference_merge(burst *b, const reference_params *rp, ps_sink sink, ps_hal hal,
                    ps_profile *profile, int32_t *measured_dx_q8, int32_t *measured_dy_q8);

#endif
