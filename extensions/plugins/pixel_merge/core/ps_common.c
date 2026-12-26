/* SPDX-License-Identifier: MIT */
/*
 * ps_common.c: arena, default parameters, job validation, profiling and the read wrapper.
 *
 * ---------------------------------------------------------------------------------------
 * UNIT OF d_th / d_tr (shared contract with ps_merge.c, do not change one without the other)
 * ---------------------------------------------------------------------------------------
 *   Signal   s(x) = 16 * sqrt(max(x, 0)), x = black-subtracted 14-bit DN of the green quad
 *            value G = (g1 + g2)/2 - black. So s is in 0..2048 ("s-units"); ps_merge uses a
 *            LUT for it.
 *   Gradient differences of s between adjacent green quads (one quad = 2 raw px), so gx, gy
 *            are in s-units per quad.
 *   Tensor   T = sum over the 3x3 quad neighbourhood (9 terms) of g * g^T. lambda1 >= lambda2
 *            are its eigenvalues, in s-units^2.
 *   Detail   D = clamp(1 - sqrt(lambda1) / d_tr + d_th, 0, 1), sqrt(lambda1) in s-units,
 *            d_tr in s-units, d_th dimensionless. Both parameters are stored in Q12:
 *              d_tr = d_tr_q12 / 4096,  d_th = d_th_q12 / 4096.
 *            Integer form: D_q12 = clamp(4096 + d_th_q12
 *                                        - ps_udiv64((uint64_t)sqrt_l1 << 24, d_tr_q12),
 *                                        0, 4096)
 *            (sqrt_l1 an integer number of s-units; with a fractional sqrt in Q4, shift by
 *            20 instead of 24).
 *
 *   Defaults: d_th_q12 = 0, d_tr_q12 = 60 * 4096 = 245760.
 *   Why: with var(x) = alpha*x + beta, sigma(sqrt(x)) ~= 0.5*sqrt(alpha) ~= 0.3 at mid grey
 *   for the Z 7II at base ISO, i.e. ~4.6 s-units per sample. Pure noise then gives
 *   sqrt(lambda1) ~= sqrt(9 * 2 * 4.6^2) ~= 20 s-units, so D ~= 0.67 or more (flat: large
 *   denoising kernel). A clearly visible edge at moderate exposure gives sqrt(lambda1) >= 60
 *   s-units, so D = 0 (detailed: small kernel, k_detail only, with the anisotropic shape).
 * ---------------------------------------------------------------------------------------
 */
#include "ps_internal.h"

/* ------------------------------------------------------------------ arena */

void ps_arena_init(ps_arena *a, void *base, size_t size)
{
    if (!a) return;
    a->base = (uint8_t *)base;
    a->size = base ? size : 0;
    a->used = 0;
    a->peak = 0;
    a->allocations = 0;
}

void *ps_arena_alloc(ps_arena *a, size_t bytes)
{
    if (!a || !a->base) return 0;
    uintptr_t base = (uintptr_t)a->base;
    if (a->used > a->size) return 0;
    uintptr_t cur = base + a->used;
    if (cur < base) return 0;                         /* address wrap */
    uintptr_t aligned = (cur + 63u) & ~(uintptr_t)63u;
    if (aligned < cur) return 0;
    size_t start = (size_t)(aligned - base);
    if (start > a->size) return 0;
    if (bytes > a->size - start) return 0;            /* exhausted (also catches overflow) */
    a->used = start + bytes;
    if (a->used > a->peak) a->peak = a->used;
    a->allocations++;
    return (void *)(a->base + start);
}

size_t ps_arena_mark(const ps_arena *a)
{
    return a ? a->used : 0;
}

void ps_arena_release(ps_arena *a, size_t mark)
{
    if (!a) return;
    if (mark <= a->used) a->used = mark;
}

/* ------------------------------------------------------------- parameters */

void ps_params_default(ps_params *p, enum ps_algorithm algorithm, unsigned scale)
{
    if (!p) return;
    ps_zero(p, sizeof(*p));

    p->algorithm = (uint8_t)algorithm;
    p->scale = (uint8_t)(scale == 2u ? 2u : 1u);
    p->reference_frame = 0;
    p->band_rows = 0;                                 /* auto */

    p->grid_step = 512;
    p->patch = 32;
    p->ica_iterations = 4;
    p->motion_pairs = 1;                              /* same-site pair test (ps_merge.c) */

    p->k_detail_q12 = 0;                              /* auto: 0.30 px, 0.15 px at x2 with 16+ frames */
    p->k_denoise_q12 = 3u << 12;                      /* 3.0         */
    p->d_th_q12 = 0;                                  /* see the unit block at the top */
    p->d_tr_q12 = 60u << 12;                          /* 60 s-units  */
    p->k_stretch_q12 = 4u << 12;                      /* 4.0         */
    p->k_shrink_q12 = 2u << 12;                       /* 2.0         */

    p->rob_t_q12 = 492;                               /* 0.12        */
    p->rob_s1_q12 = 2u << 12;                         /* 2           */
    p->rob_s2_q12 = 12u << 12;                        /* 12          */
    p->rob_mt_q8 = 205;                               /* 0.8 raw px  */

    p->noise_alpha_q16 = 0;                           /* estimate    */
    p->noise_beta_q8 = 0;

    switch (algorithm) {
    case PS_ALG_FAST:
        p->search = 2;
        p->field_model = 0;
        p->motion = PS_MOTION_OFF;
        break;
    case PS_ALG_HANDHELD:
        p->grid_step = 128;
        p->search = 16;
        p->field_model = 2;
        p->motion = PS_MOTION_ON;
        break;
    case PS_ALG_ADAPTIVE:
    default:
        p->search = 4;
        p->field_model = 2;
        p->motion = PS_MOTION_AUTO;
        break;
    }
}

/* ------------------------------------------------------------------- job */

static size_t ps_sat_add(size_t a, size_t b)
{
    size_t s = a + b;
    return s < a ? ~(size_t)0 : s;
}

size_t ps_job_memory(const ps_params *p, unsigned frames, const ps_frame_info *info)
{
    if (!p || !info || frames < 2u || frames > PS_MAX_FRAMES) return 0;
    size_t total = ps_align_memory(p, frames, info);
    total = ps_sat_add(total, ps_merge_memory(p, frames, info));
    /* ps_state plus its alignment padding. */
    total = ps_sat_add(total, ((sizeof(ps_state) + 63u) & ~(size_t)63u) + 64u);
    /* Slack: alignment padding of up to 63 bytes per allocation (generous count) and a
     * margin for small bookkeeping blocks. */
    total = ps_sat_add(total, (size_t)128u * 1024u);
    return total;
}

static int ps_same_geometry(const ps_frame_info *a, const ps_frame_info *b)
{
    if (a->raw_width != b->raw_width || a->raw_height != b->raw_height) return 0;
    if (a->left != b->left || a->top != b->top) return 0;
    if (a->width != b->width || a->height != b->height) return 0;
    if (a->white != b->white) return 0;
    for (unsigned c = 0; c < 4u; ++c)
        if (a->black[c] != b->black[c]) return 0;
    return 1;
}

int ps_job_prepare(ps_job *job)
{
    if (!job || !job->params || !job->info) return PS_ERR_ARGS;
    const ps_params *p = job->params;
    if (job->frames < 2u || job->frames > PS_MAX_FRAMES) return PS_ERR_ARGS;
    if (p->scale != 1u && p->scale != 2u) return PS_ERR_ARGS;
    if (p->algorithm > PS_ALG_HANDHELD) return PS_ERR_ARGS;
    if (p->motion > PS_MOTION_AUTO) return PS_ERR_ARGS;
    if (p->field_model > 2u) return PS_ERR_ARGS;
    if (p->reference_frame >= job->frames) return PS_ERR_ARGS;
    if (p->band_rows) {
        unsigned unit = 2u * p->scale;
        if (p->band_rows & (unit - 1u)) return PS_ERR_ARGS;   /* unit is 2 or 4 */
    }
    if (!p->grid_step || !p->patch) return PS_ERR_ARGS;

    const ps_frame_info *f0 = &job->info[0];
    /* Geometry of the active area. */
    if (!f0->raw_width || !f0->raw_height) return PS_ERR_ARGS;
    if (f0->width < 4u || f0->height < 4u) return PS_ERR_ARGS;
    if (f0->left > f0->raw_width || f0->width > f0->raw_width - f0->left) return PS_ERR_ARGS;
    if (f0->top > f0->raw_height || f0->height > f0->raw_height - f0->top) return PS_ERR_ARGS;
    /* CFA: RGGB at even raw (x, y). The active area must start on an R site and hold whole
     * quads so every quad is R G1 / G2 B. */
    if ((f0->left | f0->top | f0->width | f0->height) & 1u) return PS_ERR_ARGS;
    /* Levels. */
    /* 14-bit data only: the merge accumulators are sized for samples up to PS_Z7II_WHITE with
     * PS_MAX_FRAMES frames (ps_merge.c, static assertion next to MG_OFFSET). */
    if (!f0->white || f0->white > PS_Z7II_WHITE) return PS_ERR_ARGS;
    for (unsigned c = 0; c < 4u; ++c)
        if (f0->black[c] >= f0->white) return PS_ERR_ARGS;
    /* Output size must fit (scale * width * 3 samples * 2 bytes per row in 32 bits). */
    if ((uint64_t)f0->width * p->scale * 6u > 0xffffffffull) return PS_ERR_ARGS;

    for (unsigned n = 1; n < job->frames; ++n)
        if (!ps_same_geometry(f0, &job->info[n])) return PS_ERR_ARGS;

    job->out_width = f0->width * p->scale;
    job->out_height = f0->height * p->scale;
    return PS_OK;
}

/* -------------------------------------------------------------- profiling */

uint32_t ps_prof_begin(const ps_job *job)
{
    if (!job || !job->profile || !job->hal.ticks_us) return 0;
    return job->hal.ticks_us(job->hal.ctx);
}

void ps_prof_end(const ps_job *job, enum ps_stage stage, uint32_t t0)
{
    if (!job || !job->profile) return;
    ps_profile *prof = job->profile;
    if (job->hal.ticks_us && (unsigned)stage < (unsigned)PS_STAGE_COUNT) {
        uint32_t now = job->hal.ticks_us(job->hal.ctx);
        prof->stage_us[stage] += (uint32_t)(now - t0);   /* unsigned: handles one wrap */
    }
    if (job->arena) {
        if (job->arena->peak > prof->arena_peak) prof->arena_peak = job->arena->peak;
        prof->arena_allocations = job->arena->allocations;
    }
}

/* ------------------------------------------------------------------- read */

int ps_read(ps_job *job, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    if (!job || !dst || !job->info || !job->source.read_rows) return PS_ERR_ARGS;
    if (frame >= job->frames) return PS_ERR_ARGS;
    if (job->hal.cancelled && job->hal.cancelled(job->hal.ctx)) return PS_ERR_CANCELLED;
    if (!rows) return PS_OK;

    uint32_t t0 = ps_prof_begin(job);
    int rc = job->source.read_rows(job->source.ctx, frame, y0, rows, dst);
    ps_prof_end(job, PS_STAGE_READ, t0);
    if (rc) return PS_ERR_READ;

    if (job->profile) {
        job->profile->bytes_read_pixels += (uint64_t)rows * job->info[frame].raw_width * 2u;
        job->profile->rows_read += rows;
        job->profile->read_calls++;
    }
    return PS_OK;
}
