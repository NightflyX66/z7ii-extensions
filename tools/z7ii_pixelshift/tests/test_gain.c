/* SPDX-License-Identifier: MIT */
/*
 * Frame brightness equalisation through the core (finding F2 of
 * docs/advanced-pixel-shift/PRIOR_ART.md; RESULTS.md, "Frame brightness").
 *
 * Synthetic chart bursts (synth.c, small geometry 1024 x 704, 4 frames, ISO 100) where frames
 * 1..3 collect a different amount of light than frame 0 (gain_jitter 3 % common to the three
 * channels plus 1 % per channel), as with mains or LED flicker or an exposure error. Per core
 * mode (fast, adaptive):
 *   1. Estimate: the per-frame, per-channel gains that ps_align leaves in ps_state are within
 *      0.3 % of the inverse of the gains the generator applied.
 *   2. Quality: PSNR with the drift is at most 0.3 dB below the same burst without it, and the
 *      robustness coverage (emit_mask mean) at most 3 of 255 lower. Without equalisation
 *      `adaptive` lost 2.2 dB and 70 of 255 of coverage on this burst (RESULTS.md).
 *   3. No drift: every gain is exactly 1 (gain_mask 0), so the output is that of the core
 *      without equalisation.
 * Returns 0 on success.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "burst.h"
#include "metrics.h"
#include "ps_core.h"
#include "ps_internal.h"
#include "synth.h"

static int failures = 0;
#define CHECK(cond, ...)                                                                   \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            ++failures;                                                                    \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                    \
            printf(__VA_ARGS__);                                                           \
            printf("\n");                                                                  \
        }                                                                                  \
    } while (0)

typedef struct out_img {
    uint32_t w, h;
    uint16_t *rgb;
    uint8_t *mask;
} out_img;

static int sink_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    out_img *o = (out_img *)ctx;
    if (y0 + rows > o->h) return 1;
    memcpy(o->rgb + (size_t)y0 * o->w * 3u, rgb, (size_t)rows * o->w * 3u * 2u);
    return 0;
}

static int sink_mask(void *ctx, uint32_t y0, uint32_t rows, const uint8_t *mask)
{
    out_img *o = (out_img *)ctx;
    if (y0 + rows > o->h) return 1;
    memcpy(o->mask + (size_t)y0 * o->w, mask, (size_t)rows * o->w);
    return 0;
}

static void synth_small(synth_params *p, double gain_jitter, double colour)
{
    synth_default(p);
    p->raw_width = 1056;
    p->raw_height = 736;
    p->left = 16;
    p->top = 16;
    p->width = 1024;
    p->height = 704;
    p->frames = 4;
    p->iso = 100;
    p->seed = 2;
    p->gain_jitter = gain_jitter;
    p->gain_jitter_colour = colour;
}

/* ps_job on a burst, output into o (allocated here); gains copied out of ps_state. */
static int run_core(burst *b, enum ps_algorithm alg, out_img *o, uint32_t gain[PS_MAX_FRAMES][4],
                    uint32_t *gain_mask)
{
    ps_params p;
    ps_params_default(&p, alg, 1);
    p.grid_step = 128;   /* small burst: same node density as the eval tool */
    static ps_job job;
    memset(&job, 0, sizeof job);
    job.params = &p;
    job.frames = b->frames;
    job.info = b->info;
    burst_initial_guess(b, job.init_dx_q8, job.init_dy_q8);
    job.source = burst_source(b);
    o->w = b->info[0].width;
    o->h = b->info[0].height;
    o->rgb = (uint16_t *)calloc((size_t)o->w * o->h * 3u, 2u);
    o->mask = (uint8_t *)calloc((size_t)o->w * o->h, 1u);
    job.sink.ctx = o;
    job.sink.emit_rows = sink_rows;
    job.sink.emit_mask = sink_mask;
    size_t need = ps_job_memory(&p, b->frames, b->info);
    void *mem = malloc(need);
    if (!mem || !o->rgb || !o->mask) return PS_ERR_MEMORY;
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    int rc = ps_job_prepare(&job);
    if (rc == PS_OK) rc = ps_align(&job);
    if (rc == PS_OK) {
        const ps_state *st = ps_job_state(&job);
        memcpy(gain, st->gain_q16, sizeof st->gain_q16);
        *gain_mask = st->gain_mask;
        rc = ps_merge(&job);
    }
    free(mem);
    return rc;
}

static double mask_mean(const out_img *o, uint32_t border)
{
    double s = 0;
    for (uint32_t y = border; y < o->h - border; ++y)
        for (uint32_t x = border; x < o->w - border; ++x) s += o->mask[(size_t)y * o->w + x];
    return s / ((double)(o->w - 2 * border) * (o->h - 2 * border));
}

int main(void)
{
    char err[256];
    const double wb[3] = {2.0, 1.0, 1.5};   /* synth as-shot white balance (R, G, B gains) */
    static const enum ps_algorithm algs[2] = {PS_ALG_FAST, PS_ALG_ADAPTIVE};
    static const char *names[2] = {"fast", "adaptive"};
    static const int site_ch[4] = {0, 1, 1, 2};

    synth_params p0, pj;
    synth_small(&p0, 0.0, 0.0);
    synth_small(&pj, 0.03, 0.01);
    burst b0, bj;
    synth_truth t0, tj;
    if (synth_generate(&p0, 1, &b0, &t0, err, sizeof err) || synth_generate(&pj, 1, &bj, &tj, err, sizeof err)) {
        printf("FAIL synth_generate: %s\n", err);
        return 1;
    }
    const uint32_t W = t0.width, H = t0.height, border = 16;

    for (int a = 0; a < 2; ++a) {
        static uint32_t g0[PS_MAX_FRAMES][4], gj[PS_MAX_FRAMES][4];
        uint32_t m0 = 0, mj = 0;
        out_img o0 = {0, 0, 0, 0}, oj = {0, 0, 0, 0};
        int rc0 = run_core(&b0, algs[a], &o0, g0, &m0);
        int rcj = run_core(&bj, algs[a], &oj, gj, &mj);
        CHECK(rc0 == PS_OK && rcj == PS_OK, "%s: merge status %d / %d", names[a], rc0, rcj);
        if (rc0 == PS_OK && rcj == PS_OK) {
            /* 1. estimate */
            double worst = 0;
            for (unsigned n = 1; n < bj.frames; ++n) {
                double tg[3], off;
                synth_frame_photometry(&pj, n, tg, &off);
                for (int s = 0; s < 4; ++s) {
                    double e = fabs(gj[n][s] / 65536.0 * tg[site_ch[s]] - 1.0);
                    if (e > worst) worst = e;
                }
                printf("%-8s frame %u: gain R %.4f G %.4f B %.4f, applied 1/%.4f 1/%.4f 1/%.4f\n", names[a], n,
                       gj[n][0] / 65536.0, gj[n][1] / 65536.0, gj[n][3] / 65536.0, tg[0], tg[1], tg[2]);
            }
            CHECK(worst < 0.003, "%s: gain error %.3f %% (limit 0.3 %%)", names[a], 100.0 * worst);
            CHECK(mj == 0xeu, "%s: gain mask 0x%x, expected frames 1-3", names[a], mj);
            /* 3. no drift: unit gains */
            CHECK(m0 == 0u, "%s: gain mask 0x%x without drift", names[a], m0);
            for (unsigned n = 0; n < b0.frames; ++n)
                for (int s = 0; s < 4; ++s)
                    CHECK(g0[n][s] == 65536u, "%s: frame %u site %d gain %u without drift", names[a], n, s, g0[n][s]);
            /* 2. quality */
            quality_report q0, qj;
            quality_compare(o0.rgb, t0.rgb, 0, W, H, border, wb, &q0);
            quality_compare(oj.rgb, tj.rgb, 0, W, H, border, wb, &qj);
            double c0 = mask_mean(&o0, border), cj = mask_mean(&oj, border);
            printf("%-8s PSNR %.2f dB without drift, %.2f dB with 3 %% drift; coverage %.1f / %.1f of 255; "
                   "worst gain error %.3f %%\n",
                   names[a], q0.psnr_db, qj.psnr_db, c0, cj, 100.0 * worst);
            CHECK(qj.psnr_db > q0.psnr_db - 0.3, "%s: PSNR %.2f with drift against %.2f", names[a], qj.psnr_db,
                  q0.psnr_db);
            CHECK(cj > c0 - 3.0, "%s: coverage %.1f with drift against %.1f", names[a], cj, c0);
        }
        free(o0.rgb);
        free(o0.mask);
        free(oj.rgb);
        free(oj.mask);
    }

    synth_truth_free(&t0);
    synth_truth_free(&tj);
    burst_free(&b0);
    burst_free(&bj);
    if (failures) printf("%d failure(s)\n", failures);
    else printf("test_gain: all checks passed\n");
    return failures ? 1 : 0;
}
