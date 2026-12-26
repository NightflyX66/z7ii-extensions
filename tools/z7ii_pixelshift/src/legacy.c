/* SPDX-License-Identifier: MIT */
/*
 * legacy: desktop port of the in-camera pixel-shift merge of v0.42.0, the baseline of the
 * comparisons. The current module does not apply the measured shift any more.
 *
 * The algorithm itself is NOT reimplemented here: legacy_v042.h holds alignment.h and
 * pixels.h of that version verbatim, and this file only provides the driver that output.c provides on the
 * camera (merge_align / merge_probe_source / merge_read_aligned / band loop), reading
 * rows through the burst ps_source instead of the camera file API.
 *
 * Differences from output.c, all on the output side:
 *   - the band sums are converted to the ps_sink contract (linear camera RGB, black
 *     subtracted, white -> 65535, no white balance, no colour matrix, no gamma) instead
 *     of merge_render (TIFF/JPEG) or merge_dng_band (DNG);
 *   - lateral CA correction (lens_correction.h) is not applied;
 *   - progress/cancel/yield go through ps_hal.
 */
#include <stdlib.h>
#include <string.h>

#include "modes.h"

/* Geometry constants normally coming from extensions/sdk/core/nef_file.h (which pulls the
 * camera-only z72.h). Same values and the same NX_ROW_BYTES formula. */
enum {
    NX_RAW_WIDTH = 8288, NX_RAW_HEIGHT = 5520, NX_IMAGE_WIDTH = 8256, NX_IMAGE_HEIGHT = 5504,
    NX_IMAGE_LEFT = 16, NX_IMAGE_TOP = 8, NX_ROW_BYTES = (NX_RAW_WIDTH * 14 / 8 + 15) & ~15
};

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "legacy_v042.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

_Static_assert(MERGE_RAW_WIDTH == 8288 && MERGE_ROWS == 8 && MERGE_HALO == 2,
               "legacy geometry");

enum {
    LG_CARRY_PIXELS = MERGE_HALO * MERGE_RAW_WIDTH,
    LG_REFERENCE_POINTS = 2 * MERGE_PROBE_TILES * MERGE_PROBE_POINTS * MERGE_PROBE_BANDS
};

typedef struct lg_frame {
    struct merge_alignment plan;
    uint16_t *carry;                  /* MERGE_HALO rows, only when plan.fy != 0 */
} lg_frame;

typedef struct lg_ctx {
    burst *b;
    ps_source src;
    ps_hal hal;
    ps_profile *prof;
    size_t heap, heap_peak;
    uint32_t allocations;
} lg_ctx;

/* ------------------------------------------------------------ helpers */
static uint32_t lg_ticks(const lg_ctx *c)
{
    return (c->prof && c->hal.ticks_us) ? c->hal.ticks_us(c->hal.ctx) : 0;
}

static void lg_stage(lg_ctx *c, enum ps_stage s, uint32_t t0)
{
    if (c->prof && c->hal.ticks_us) c->prof->stage_us[s] += (uint32_t)(c->hal.ticks_us(c->hal.ctx) - t0);
}

static int lg_cancelled(const lg_ctx *c)
{
    return c->hal.cancelled && c->hal.cancelled(c->hal.ctx);
}

static void lg_progress(const lg_ctx *c, unsigned permille)
{
    if (c->hal.progress) c->hal.progress(c->hal.ctx, permille > 1000 ? 1000 : permille);
}

static void lg_yield(const lg_ctx *c)
{
    if (c->hal.yield) c->hal.yield(c->hal.ctx);
}

static void *lg_alloc(lg_ctx *c, size_t bytes)
{
    void *p = calloc(1, bytes);
    if (p) {
        c->heap += bytes;
        if (c->heap > c->heap_peak) c->heap_peak = c->heap;
        c->allocations++;
    }
    return p;
}

/* Profiled read of raw rows [y0, y0+rows) of `frame` (full raw width). */
static int lg_read(lg_ctx *c, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    uint32_t t0 = lg_ticks(c);
    int r = c->src.read_rows(c->src.ctx, frame, y0, rows, dst);
    lg_stage(c, PS_STAGE_READ, t0);
    if (c->prof) {
        c->prof->bytes_read_pixels += (uint64_t)rows * MERGE_RAW_WIDTH * 2u;
        c->prof->rows_read += rows;
        c->prof->read_calls++;
    }
    return r ? PS_ERR_READ : PS_OK;
}

/* Q8 (1/256 px) -> legacy units (1/16 px), rounded half away from zero. */
static int lg_q8_to_sixteenths(int32_t v)
{
    return v < 0 ? -(int)((-(int64_t)v + 8) >> 4) : (int)(((int64_t)v + 8) >> 4);
}

/* ------------------------------------------------------- output.c port */
/* merge_first_row (output.c): first RAW row read for output band row 0. */
static int lg_first_row(const struct merge_alignment *plan)
{
    return MERGE_TOP + plan->y - (plan->fy < 0 ? MERGE_HALO : 0);
}

/* merge_probe_source (output.c): the first MERGE_PROBE_BANDS bands of one frame, read at
 * the same RAW rows for every frame. fit == 0 stores the reference points. */
static int lg_probe_source(lg_ctx *c, unsigned frame, uint16_t *raw,
                           struct merge_probe_point *reference, struct merge_probe_fit *fit)
{
    for (unsigned band = 0; band < MERGE_PROBE_BANDS; ++band) {
        if (lg_cancelled(c)) return PS_ERR_CANCELLED;
        int st = lg_read(c, frame, MERGE_TOP + (int)(band * MERGE_ROWS), MERGE_ROWS, raw);
        if (st) return st;
        uint32_t t0 = lg_ticks(c);
        merge_probe_band(raw, reference, fit);
        lg_stage(c, PS_STAGE_ESTIMATE, t0);
        reference += 2 * MERGE_PROBE_TILES * MERGE_PROBE_POINTS;
        if ((band & 7u) == 7) lg_yield(c);
    }
    return PS_OK;
}

/* merge_align (output.c). Frame 0 is the reference. */
static int lg_align(lg_ctx *c, lg_frame *fr, unsigned count, unsigned scale, uint16_t *raw,
                    struct merge_probe_point *reference)
{
    const ps_frame_info *first = &c->b->info[0];
    int st = lg_probe_source(c, 0, raw, reference, 0);
    for (unsigned frame = 0; frame < count && !st; ++frame) {
        struct merge_alignment *plan = &fr[frame].plan;
        *plan = merge_nominal(frame, scale);
        fr[frame].carry = 0;
        if (!frame) {
            lg_progress(c, 50 + 200 / count);
            continue;
        }
        struct merge_offset nominal = merge_nominal_offset(plan), initial = nominal, measured;
        const ps_frame_info *info = &c->b->info[frame];
        if (first->recorded_valid && info->recorded_valid) {
            /* as output.c: each absolute position in 1/16 px (from the tag's own units when
             * read from NEFs, also after a preload), then the difference to frame 0 */
            const int nef = c->b->meta[0].position_tag_offset && c->b->meta[frame].position_tag_offset;
            struct merge_offset recorded = {
                nef ? c->b->meta[frame].recorded_x16 - c->b->meta[0].recorded_x16
                    : lg_q8_to_sixteenths(info->recorded_dx_q8) - lg_q8_to_sixteenths(first->recorded_dx_q8),
                nef ? c->b->meta[frame].recorded_y16 - c->b->meta[0].recorded_y16
                    : lg_q8_to_sixteenths(info->recorded_dy_q8) - lg_q8_to_sixteenths(first->recorded_dy_q8)};
            if (merge_near(recorded, nominal, 2 * MERGE_SHIFT_LIMIT)) initial = recorded;
        }
        struct merge_probe_fit fit[MERGE_PROBE_TILES];
        memset(fit, 0, sizeof(fit));
        st = lg_probe_source(c, frame, raw, reference, fit);
        if (!st) {
            uint32_t t0 = lg_ticks(c);
            int ok = merge_select_fit(fit, nominal, initial, &measured);
            lg_stage(c, PS_STAGE_ESTIMATE, t0);
            if (ok) {
                int fx = measured.x - nominal.x, fy = measured.y - nominal.y;
                /* Preserve exact sensor samples when the correction is below the noise floor. */
                plan->fx = merge_abs(fx) > 1 ? fx : 0;
                plan->fy = merge_abs(fy) > 1 ? fy : 0;
            }
            lg_progress(c, 50 + 200 * (frame + 1) / count);
        }
    }
    return st;
}

/* merge_read_aligned (output.c), including the carry of the MERGE_HALO rows shared by
 * consecutive bands when the frame needs a vertical interpolation neighbour. */
static int lg_read_aligned(lg_ctx *c, unsigned frame, lg_frame *f, uint16_t *raw, unsigned y)
{
    const struct merge_alignment *plan = &f->plan;
    int row = lg_first_row(plan) + (int)y;
    if (!plan->fy) return lg_read(c, frame, row, MERGE_ROWS, raw);
    int st;
    if (!y) {
        st = lg_read(c, frame, row, MERGE_ROWS + MERGE_HALO, raw);
    } else {
        memcpy(raw, f->carry, LG_CARRY_PIXELS * sizeof(uint16_t));
        st = lg_read(c, frame, row + MERGE_HALO, MERGE_ROWS, raw + LG_CARRY_PIXELS);
    }
    if (!st) memcpy(f->carry, raw + MERGE_ROWS * MERGE_RAW_WIDTH, LG_CARRY_PIXELS * sizeof(uint16_t));
    return st;
}

/* --------------------------------------------------------------- driver */
static int lg_geometry_ok(const ps_frame_info *i)
{
    return i->raw_width == MERGE_RAW_WIDTH && i->raw_height == MERGE_RAW_HEIGHT &&
           i->left == MERGE_LEFT && i->top == MERGE_TOP && i->width == MERGE_WIDTH &&
           i->height == MERGE_HEIGHT;
}

int legacy_merge(burst *b, ps_sink sink, ps_hal hal, ps_profile *profile,
                 int32_t *measured_dx_q8, int32_t *measured_dy_q8)
{
    if (!b || !sink.emit_rows) return PS_ERR_ARGS;
    const unsigned count = b->frames;
    if (count != 4 && count != 8 && count != 16 && count != 32) return PS_ERR_ARGS;
    for (unsigned i = 0; i < count; ++i)
        if (!lg_geometry_ok(&b->info[i])) return PS_ERR_ARGS;

    lg_ctx c;
    memset(&c, 0, sizeof(c));
    c.b = b;
    c.src = burst_source(b);
    c.hal = hal;
    c.prof = profile;
    if (!c.src.read_rows) return PS_ERR_ARGS;
    if (profile) memset(profile, 0, sizeof(*profile));

    /* output.c: scale and repetition rule. */
    const unsigned scale = count >= 16 ? 2u : 1u, repeated = (count == 8 || count == 32);
    const unsigned out_width = MERGE_WIDTH * scale;
    const unsigned band_rows = MERGE_ROWS * scale;
    const size_t band_pixels = (size_t)out_width * band_rows;

    /* Legacy colour: black R, mean of the two greens, B (MakerNote RGGB order). */
    const ps_frame_info *i0 = &b->info[0];
    const unsigned black[3] = {i0->black[0], ((unsigned)i0->black[1] + i0->black[2]) / 2u,
                               i0->black[3]};
    const unsigned white = i0->white ? i0->white : 16383u;
    for (unsigned ch = 0; ch < 3; ++ch)
        if (black[ch] >= white) return PS_ERR_ARGS;

    lg_frame fr[PS_MAX_FRAMES];
    memset(fr, 0, sizeof(fr));
    int st = PS_ERR_MEMORY;
    uint16_t *band = lg_alloc(&c, band_pixels * 3 * sizeof(uint16_t));
    uint16_t *raw = lg_alloc(&c, (size_t)(MERGE_ROWS + MERGE_HALO) * MERGE_RAW_WIDTH * sizeof(uint16_t));
    struct merge_probe_point *reference = lg_alloc(&c, LG_REFERENCE_POINTS * sizeof(*reference));
    uint16_t *lut = lg_alloc(&c, 3u * 65536u * sizeof(uint16_t));
    uint16_t *carry = 0;
    if (!band || !raw || !reference || !lut) goto done;

    /* Conversion LUT: legacy average (14-bit DN) -> ps_sink value, per channel. */
    for (unsigned ch = 0; ch < 3; ++ch) {
        const uint64_t range = white - black[ch];
        for (unsigned v = 0; v < 65536u; ++v) {
            uint64_t d = v > black[ch] ? v - black[ch] : 0;
            uint64_t o = (d * 65535u + range / 2) / range;
            lut[ch * 65536u + v] = (uint16_t)(o > 65535u ? 65535u : o);
        }
    }

    lg_progress(&c, 0);
    st = lg_align(&c, fr, count, scale, raw, reference);
    if (st) goto done;

    unsigned carries = 0;
    for (unsigned f = 0; f < count; ++f) carries += fr[f].plan.fy != 0;
    if (carries) {
        carry = lg_alloc(&c, (size_t)carries * LG_CARRY_PIXELS * sizeof(uint16_t));
        if (!carry) { st = PS_ERR_MEMORY; goto done; }
        uint16_t *next = carry;
        for (unsigned f = 0; f < count; ++f)
            if (fr[f].plan.fy) { fr[f].carry = next; next += LG_CARRY_PIXELS; }
    }

    for (unsigned y = 0; y < MERGE_HEIGHT && !st; y += MERGE_ROWS) {
        if (lg_cancelled(&c)) { st = PS_ERR_CANCELLED; break; }
        uint32_t t0 = lg_ticks(&c);
        memset(band, 0, band_pixels * 3 * sizeof(uint16_t));
        lg_stage(&c, PS_STAGE_ACCUMULATE, t0);
        for (unsigned f = 0; f < count; ++f) {
            st = lg_read_aligned(&c, f, &fr[f], raw, y);
            if (st) break;
            const unsigned short *samples = raw;
            if (fr[f].plan.fy < 0) samples += MERGE_HALO * MERGE_RAW_WIDTH;
            t0 = lg_ticks(&c);
            merge_accumulate(band, samples, &fr[f].plan, scale);
            lg_stage(&c, PS_STAGE_ACCUMULATE, t0);
        }
        if (st) break;

        /* Legacy average (merge_render): R,B = sum >> repeated, G = sum >> (1+repeated)
         * (green is sampled twice per site), then black, clamp >= 0, scale to 65535. */
        t0 = lg_ticks(&c);
        {
            const uint16_t *lr = lut, *lg = lut + 65536u, *lb = lut + 2u * 65536u;
            uint16_t *p = band;
            for (size_t i = 0; i < band_pixels; ++i, p += 3) {
                p[0] = lr[p[0] >> repeated];
                p[1] = lg[p[1] >> (1u + repeated)];
                p[2] = lb[p[2] >> repeated];
            }
        }
        lg_stage(&c, PS_STAGE_NORMALIZE_OUT, t0);

        t0 = lg_ticks(&c);
        int w = sink.emit_rows(sink.ctx, y * scale, band_rows, band);
        lg_stage(&c, PS_STAGE_WRITE, t0);
        if (profile) {
            profile->bytes_written += band_pixels * 3 * sizeof(uint16_t);
            profile->write_calls++;
        }
        if (w) { st = PS_ERR_WRITE; break; }
        lg_progress(&c, 250 + 750u * (y + MERGE_ROWS) / MERGE_HEIGHT);
        lg_yield(&c);
    }

    if (!st) {
        /* Measured displacement per frame, core convention: merge_nominal_offset() is the
         * displacement d in 1/16 px (e.g. frame 1, +1 px X command -> -16 -> d = -1 px),
         * plus the applied residual fx/fy. 1/16 px -> Q8 is x16. */
        for (unsigned f = 0; f < count; ++f) {
            struct merge_offset n = merge_nominal_offset(&fr[f].plan);
            if (measured_dx_q8) measured_dx_q8[f] = (int32_t)(n.x + fr[f].plan.fx) * 16;
            if (measured_dy_q8) measured_dy_q8[f] = (int32_t)(n.y + fr[f].plan.fy) * 16;
        }
    }

done:
    if (profile) {
        profile->arena_peak = c.heap_peak;
        profile->arena_allocations = c.allocations;
    }
    free(carry);
    free(lut);
    free(reference);
    free(raw);
    free(band);
    return st;
}
