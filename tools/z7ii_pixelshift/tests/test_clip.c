/* SPDX-License-Identifier: MIT */
/*
 * Clipped highlights through the core merge (docs/advanced-pixel-shift/RESULTS.md, "Clip level").
 *
 * Synthetic chart bursts (synth.c, small geometry 384 x 264, ISO 100) with the scene scaled by
 * `exposure` before the sensor, so the bright parts clip at the raw white level 16383 (the
 * measured Z 7II clip level) exactly as on the camera. Per core mode:
 *   1. Fully clipped channels: where the unclipped scene (the exposure-1 truth times the
 *      exposure) is at least 1.1 x the clip level within 2 output px, every sample the merge
 *      can use is clipped; the output must be exactly 65535 there (the DNG WhiteLevel), so
 *      converters treat it as clipped.
 *   2. Neutral after white balance: where all three channels are fully clipped, R, G and B
 *      after the as-shot white balance and the clip to white are equal (no magenta cast).
 *   3. Quality: PSNR against the clipped truth (truth clamped to 65535). The distance of the
 *      robust modes to `fast` must not grow by more than 1 dB from exposure 1 to 2 stops over
 *      (before the clip-aware robustness test, `adaptive` lost 14 dB there on the eval chart:
 *      clipped edges read as motion).
 *   4. Without clipping (exposure 1) the output must not contain 65535 where the truth is
 *      below the clip (nothing is snapped to white by mistake).
 * Returns 0 on success.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "burst.h"
#include "metrics.h"
#include "ps_core.h"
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
} out_img;

static int sink_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    out_img *o = (out_img *)ctx;
    if (y0 + rows > o->h) return 1;
    memcpy(o->rgb + (size_t)y0 * o->w * 3u, rgb, (size_t)rows * o->w * 3u * 2u);
    return 0;
}

static void synth_small(synth_params *p, double exposure)
{
    synth_default(p);
    p->raw_width = 416;
    p->raw_height = 280;
    p->left = 16;
    p->top = 8;
    p->width = 384;
    p->height = 264;
    p->frames = 4;
    p->iso = 100;
    p->seed = 3;
    p->exposure = exposure;
}

/* Smallest truth value of channel c within 2 output px of (x, y): every raw sample the merge
 * window can reach there (3 x 3 window, 1 px pattern shift) sees at least this scene value. */
static unsigned nb_min(const synth_truth *t, uint32_t x, uint32_t y, int c)
{
    unsigned m = 65535;
    for (uint32_t yy = y - 2; yy <= y + 2; ++yy)
        for (uint32_t xx = x - 2; xx <= x + 2; ++xx) {
            unsigned v = t->rgb[((size_t)yy * t->width + xx) * 3u + (unsigned)c];
            if (v < m) m = v;
        }
    return m;
}

/* ps_job on a burst, output into o (allocated here). Returns the ps_status. */
static int run_core(burst *b, enum ps_algorithm alg, out_img *o)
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
    job.sink.ctx = o;
    job.sink.emit_rows = sink_rows;
    size_t need = ps_job_memory(&p, b->frames, b->info);
    void *mem = malloc(need);
    if (!mem || !o->rgb) return PS_ERR_MEMORY;
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    int rc = ps_job_prepare(&job);
    if (rc == PS_OK) rc = ps_align(&job);
    if (rc == PS_OK) rc = ps_merge(&job);
    free(mem);
    return rc;
}

int main(void)
{
    char err[256];
    const double exposure = 4.0;            /* 2 stops over */
    const double wb[3] = {2.0, 1.0, 1.5};   /* synth as-shot white balance (R, G, B gains) */
    static const enum ps_algorithm algs[3] = {PS_ALG_FAST, PS_ALG_ADAPTIVE, PS_ALG_HANDHELD};
    static const char *names[3] = {"fast", "adaptive", "handheld"};

    synth_params p1, p4;
    synth_small(&p1, 1.0);
    synth_small(&p4, exposure);
    burst b1, b4;
    synth_truth t1, t4;
    if (synth_generate(&p1, 1, &b1, &t1, err, sizeof err) || synth_generate(&p4, 1, &b4, &t4, err, sizeof err)) {
        printf("FAIL synth_generate: %s\n", err);
        return 1;
    }
    const uint32_t W = t4.width, H = t4.height, border = 8;
    const size_t np = (size_t)W * H;

    /* raw samples at the clip level in the over-exposed burst */
    {
        size_t clipped = 0, n = (size_t)b4.info[0].raw_width * b4.info[0].raw_height;
        for (size_t i = 0; i < n; ++i) clipped += b4.memory[0][i] >= 16383u;
        printf("exposure %.1f: %.1f %% of the reference raw samples at the clip level 16383\n", exposure,
               100.0 * (double)clipped / (double)n);
        CHECK(clipped > n / 20, "too few clipped samples (%zu of %zu)", clipped, n);
    }

    double psnr[3] = {0, 0, 0}, psnr1[3] = {0, 0, 0};
    for (int a = 0; a < 3; ++a) {
        out_img o4 = {0, 0, 0}, o1 = {0, 0, 0};
        int rc = run_core(&b4, algs[a], &o4);
        CHECK(rc == PS_OK, "%s: merge status %d", names[a], rc);
        if (rc == PS_OK) {
            /* 1. fully clipped channels are exactly 65535 */
            size_t full = 0, full_ok = 0, neutral = 0, neutral_ok = 0, worst = 65535;
            for (uint32_t y = border; y < H - border; ++y)
                for (uint32_t x = border; x < W - border; ++x) {
                    size_t i = ((size_t)y * W + x) * 3u;
                    int all = 1;
                    for (int c = 0; c < 3; ++c) {
                        if (nb_min(&t1, x, y, c) * exposure >= 1.1 * 65535.0) {
                            ++full;
                            full_ok += o4.rgb[i + c] == 65535u;
                            if (o4.rgb[i + c] < worst) worst = o4.rgb[i + c];
                        } else {
                            all = 0;
                        }
                    }
                    /* 2. neutral after WB where every channel is fully clipped */
                    if (all) {
                        ++neutral;
                        double v[3];
                        for (int c = 0; c < 3; ++c) {
                            v[c] = o4.rgb[i + c] * wb[c];
                            if (v[c] > 65535.0) v[c] = 65535.0;
                        }
                        neutral_ok += v[0] == v[1] && v[1] == v[2];
                    }
                }
            quality_report q;
            quality_compare(o4.rgb, t4.rgb, 0, W, H, border, wb, &q);
            psnr[a] = q.psnr_db;
            printf("%-8s exposure %.0f: fully clipped channels %zu, exactly 65535: %zu (lowest %zu); "
                   "neutral after WB %zu of %zu; PSNR %.2f dB, luma %.2f dB\n",
                   names[a], exposure, full, full_ok, worst, neutral_ok, neutral, q.psnr_db, q.psnr_luma_db);
            CHECK(full > np / 50, "%s: too few fully clipped channels (%zu)", names[a], full);
            CHECK(full_ok == full, "%s: %zu fully clipped channels below 65535 (lowest %zu)", names[a],
                  full - full_ok, worst);
            CHECK(neutral > 1000 && neutral_ok == neutral, "%s: %zu of %zu clipped neutral pixels coloured",
                  names[a], neutral - neutral_ok, neutral);
        }
        /* 4. no snapping to white without clipping */
        rc = run_core(&b1, algs[a], &o1);
        CHECK(rc == PS_OK, "%s: merge status %d (exposure 1)", names[a], rc);
        if (rc == PS_OK) {
            size_t white = 0;
            for (size_t i = 0; i < np * 3u; ++i) white += o1.rgb[i] == 65535u && t1.rgb[i] < 60000u;
            CHECK(white == 0, "%s: %zu samples at 65535 without clipping", names[a], white);
            quality_report q;
            quality_compare(o1.rgb, t1.rgb, 0, W, H, border, wb, &q);
            psnr1[a] = q.psnr_db;
            printf("%-8s exposure 1: PSNR %.2f dB\n", names[a], q.psnr_db);
        }
        free(o4.rgb);
        free(o1.rgb);
    }
    /* 3. the robust modes keep their distance to fast on clipped content */
    for (int a = 1; a < 3; ++a)
        CHECK(psnr[a] - psnr[0] > psnr1[a] - psnr1[0] - 1.0,
              "%s - fast: %.2f dB over-exposed, %.2f dB at exposure 1", names[a], psnr[a] - psnr[0],
              psnr1[a] - psnr1[0]);

    synth_truth_free(&t1);
    synth_truth_free(&t4);
    burst_free(&b1);
    burst_free(&b4);
    if (failures) printf("%d failure(s)\n", failures);
    else printf("test_clip: all checks passed\n");
    return failures ? 1 : 0;
}
