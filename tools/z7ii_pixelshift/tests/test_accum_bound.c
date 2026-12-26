/* SPDX-License-Identifier: MIT */
/*
 * Merge accumulator range at the largest series (docs/advanced-pixel-shift/STATIC_ANALYSIS.md).
 *
 * ps_merge sums, per output pixel and channel, num = weight x (sample - black + MG_OFFSET)
 * over every frame in a 32-bit word; ps_merge.c checks the bound at build time for
 * PS_MAX_FRAMES frames of samples up to PS_Z7II_WHITE. This test runs that case:
 *   1. 32 frames at scale 2 (the camera's 32-shot series), synthetic chart (384 x 264,
 *      ISO 100) exposed so that its brightest parts sit just below the clip level 16383, for
 *      fast and adaptive. Where the truth lies in [0.80, 0.97] of white, the output must stay
 *      within 4 % of it (a wrapped accumulator would drop such pixels to a small fraction).
 *   2. ps_job_prepare accepts white = PS_Z7II_WHITE and refuses PS_Z7II_WHITE + 1 (the
 *      accumulators are sized for 14-bit data only).
 * Returns 0 on success.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "burst.h"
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
    p->frames = PS_MAX_FRAMES;
    p->iso = 100;
    p->seed = 5;
    p->exposure = exposure;
}

static int run_core(burst *b, enum ps_algorithm alg, unsigned scale, out_img *o)
{
    ps_params p;
    ps_params_default(&p, alg, scale);
    p.grid_step = 128;
    static ps_job job;
    memset(&job, 0, sizeof job);
    job.params = &p;
    job.frames = b->frames;
    job.info = b->info;
    burst_initial_guess(b, job.init_dx_q8, job.init_dy_q8);
    job.source = burst_source(b);
    o->w = b->info[0].width * scale;
    o->h = b->info[0].height * scale;
    o->rgb = (uint16_t *)calloc((size_t)o->w * o->h * 3u, 2u);
    job.sink.ctx = o;
    job.sink.emit_rows = sink_rows;
    size_t need = ps_job_memory(&p, b->frames, b->info);
    void *mem = malloc(need);
    if (!mem || !o->rgb) { free(mem); return PS_ERR_MEMORY; }
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    int rc = ps_job_prepare(&job);
    if (rc == PS_OK) rc = ps_align(&job);
    if (rc == PS_OK) rc = ps_merge(&job);
    free(mem);
    return rc;
}

static int prepare_white(const burst *b, uint16_t white)
{
    ps_params p;
    ps_params_default(&p, PS_ALG_FAST, 1);
    static ps_frame_info info[PS_MAX_FRAMES];
    memcpy(info, b->info, sizeof(ps_frame_info) * b->frames);
    for (unsigned n = 0; n < b->frames; ++n) info[n].white = white;
    static ps_job job;
    memset(&job, 0, sizeof job);
    job.params = &p;
    job.frames = b->frames;
    job.info = info;
    return ps_job_prepare(&job);
}

int main(void)
{
    char err[256];
    const unsigned scale = 2;
    synth_params p;
    burst b;
    synth_truth t;

    /* exposure that puts the brightest truth channel at 0.985 of white */
    synth_small(&p, 1.0);
    p.frames = 4;
    if (synth_generate(&p, scale, &b, &t, err, sizeof err)) { printf("FAIL synth: %s\n", err); return 1; }
    unsigned top = 0;
    for (size_t i = 0; i < (size_t)t.width * t.height * 3u; ++i)
        if (t.rgb[i] > top) top = t.rgb[i];
    synth_truth_free(&t);
    burst_free(&b);
    const double exposure = top ? 0.985 * 65535.0 / top : 1.0;

    synth_small(&p, exposure);
    if (synth_generate(&p, scale, &b, &t, err, sizeof err)) { printf("FAIL synth: %s\n", err); return 1; }
    printf("%u frames, scale %u, exposure %.3f (truth peak before scaling %u)\n", b.frames, scale, exposure,
           top);

    static const enum ps_algorithm algs[2] = {PS_ALG_FAST, PS_ALG_ADAPTIVE};
    static const char *names[2] = {"fast", "adaptive"};
    const uint32_t border = 16;
    for (int a = 0; a < 2; ++a) {
        out_img o = {0, 0, 0};
        int rc = run_core(&b, algs[a], scale, &o);
        CHECK(rc == PS_OK, "%s: merge status %d", names[a], rc);
        if (rc == PS_OK) {
            size_t n = 0, bad = 0;
            double worst = 0;
            for (uint32_t y = border; y < o.h - border; ++y)
                for (uint32_t x = border; x < o.w - border; ++x)
                    for (int c = 0; c < 3; ++c) {
                        size_t i = ((size_t)y * o.w + x) * 3u + (unsigned)c;
                        double tv = t.rgb[i];
                        if (tv < 0.80 * 65535.0 || tv > 0.97 * 65535.0) continue;
                        ++n;
                        double e = (o.rgb[i] - tv) / tv;
                        if (e < 0) e = -e;
                        if (e > worst) worst = e;
                        bad += e > 0.04;
                    }
            printf("%-8s bright samples %zu, worst relative error %.4f, beyond 4 %%: %zu\n", names[a], n, worst,
                   bad);
            CHECK(n > 1000, "%s: too few bright samples (%zu)", names[a], n);
            CHECK(bad == 0, "%s: %zu bright samples off by more than 4 %% (worst %.4f)", names[a], bad, worst);
        }
        free(o.rgb);
    }

    CHECK(prepare_white(&b, PS_Z7II_WHITE) == PS_OK, "white %u refused", (unsigned)PS_Z7II_WHITE);
    CHECK(prepare_white(&b, PS_Z7II_WHITE + 1) == PS_ERR_ARGS, "white %u accepted", (unsigned)PS_Z7II_WHITE + 1);

    synth_truth_free(&t);
    burst_free(&b);
    if (failures) printf("%d failure(s)\n", failures);
    else printf("test_accum_bound: all checks passed\n");
    return failures ? 1 : 0;
}
