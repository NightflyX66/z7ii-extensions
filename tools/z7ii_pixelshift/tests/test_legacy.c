/* SPDX-License-Identifier: MIT */
/*
 * test_legacy: legacy_merge() on synthetic in-memory bursts at full Z 7II geometry.
 *
 *  1. 4 frames, exact nominal pattern, static noise-free scene: every output pixel must be
 *     exactly the scene's R, G, B samples at its site (all pixels are checked), and the
 *     measured offsets must equal nominal.
 *  2. 8 frames (repeated positions): same exactness.
 *  3. 16 frames (half-pixel steps, scale 2): same exactness at every output pixel.
 *  4. 4 frames with 0.1 px jitter on frames 1..3: measured vs truth displacement error and
 *     output error vs the scene at the output positions are reported (not exact).
 *
 * The scene is analytic and separable per term so frames are generated quickly; the same
 * helper functions (not inlined, no FP contraction) produce frame samples and the ground
 * truth, so the exact cases compare bit-identical values.
 *
 * Environment: Z7PS_TEST_LEGACY_QUICK=1 skips the 16-frame case (1.5 GB of frames).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "modes.h"

#pragma STDC FP_CONTRACT OFF

enum { RW = 8288, RH = 5520, LEFT = 16, TOP = 8, IW = 8256, IH = 5504, BLACK = 1008, WHITE = 16383 };

/* -------------------------------------------------------------------------------------
 * burst_source fallback: burst.c belongs to another module. When it is not present in the
 * source tree, provide a memory-only implementation with the same contract. */
#if !defined(Z7PS_TEST_FALLBACK) && defined(__has_include)
#if !__has_include("../src/burst.c")
#define Z7PS_TEST_FALLBACK 1
#endif
#endif
#if defined(Z7PS_TEST_FALLBACK) && Z7PS_TEST_FALLBACK
static int fallback_read_rows(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    burst *b = ctx;
    if (frame >= b->frames || !b->memory[frame]) return 1;
    const int w = (int)b->info[frame].raw_width, h = (int)b->info[frame].raw_height;
    for (unsigned r = 0; r < rows; ++r) {
        int y = y0 + (int)r;
        while (y < 0) y += 2;
        while (y >= h) y -= 2;
        memcpy(dst + (size_t)r * w, b->memory[frame] + (size_t)y * w, (size_t)w * 2);
    }
    return 0;
}
__attribute__((weak)) ps_source burst_source(burst *b)
{
    ps_source s = {b, fallback_read_rows};
    return s;
}
#endif

/* ----------------------------------------------------------------------- scene */
#define TWO_PI 6.283185307179586
/* S_c(x, y) = base + a1*f1(x) + a2*f2(y) + a3*f3(x)*g3(y); c = 0 R, 1 G, 2 B. */
static const double base_c[3] = {5000, 6000, 4500};
static const double amp_c[3][3] = {{1000, 600, 2500}, {1800, 1500, 700}, {500, 900, 2000}};

__attribute__((noinline)) static double sf1(int c, double x)
{
    return c == 0 ? sin(TWO_PI * x / 41.0) : c == 1 ? sin(TWO_PI * x / 97.0 + 0.3) : cos(TWO_PI * x / 53.0);
}
__attribute__((noinline)) static double sf2(int c, double y)
{
    return c == 0 ? cos(TWO_PI * y / 37.0) : c == 1 ? sin(TWO_PI * y / 83.0 + 1.1) : sin(TWO_PI * y / 29.0);
}
__attribute__((noinline)) static double sf3(int c, double x)
{
    return c == 0 ? sin(TWO_PI * x / 7.3) : c == 1 ? sin(TWO_PI * x / 151.0) : cos(TWO_PI * x / 13.1);
}
__attribute__((noinline)) static double sg3(int c, double y)
{
    return c == 0 ? cos(TWO_PI * y / 11.7) : c == 1 ? cos(TWO_PI * y / 173.0) : sin(TWO_PI * y / 5.9);
}
/* Raw DN for channel c from the term values at a position; hx, hy = half-pixel grid
 * coordinates for the optional exact-position "fingerprint" (0..7 DN), or hash = 0. */
__attribute__((noinline)) static uint16_t scene_dn(int c, double f1, double f2, double f3, double g3,
                                                    int hash, long hx, long hy)
{
    double v = base_c[c] + amp_c[c][0] * f1 + amp_c[c][1] * f2 + amp_c[c][2] * f3 * g3;
    long n = lround(v);
    if (hash) n += (long)((((unsigned long)hx * 73856093ul) ^ ((unsigned long)hy * 19349663ul) ^
                           ((unsigned long)c * 83492791ul)) & 7ul);
    if (n < 0) n = 0;
    if (n > WHITE) n = WHITE;
    return (uint16_t)n;
}

/* Nominal displacement (core convention, raw px *2 i.e. half-pixel units). */
static void nominal_half(unsigned f, unsigned frames, int *dx2, int *dy2)
{
    static const int X[4] = {0, 1, 1, 0}, Y[4] = {0, 0, 1, 1};
    unsigned phase = frames >= 16 ? (f >> 2) & 3u : 0;
    *dx2 = -2 * X[f & 3] - X[phase];
    *dy2 = 2 * Y[f & 3] + Y[phase];
}

/* Render frame with displacement d (raw px): raw(p) = S_CFA(p)(p - d). */
static void render_frame(uint16_t *raw, double dx, double dy, int hash)
{
    double *t = malloc(sizeof(double) * (size_t)(2 * RW + 2 * RH) * 3);
    double *f1 = t, *f3 = t + 3 * RW, *f2 = t + 6 * RW, *g3 = t + 6 * RW + 3 * RH;
    for (int c = 0; c < 3; ++c) {
        for (int x = 0; x < RW; ++x) {
            f1[c * RW + x] = sf1(c, (double)x - dx);
            f3[c * RW + x] = sf3(c, (double)x - dx);
        }
        for (int y = 0; y < RH; ++y) {
            f2[c * RH + y] = sf2(c, (double)y - dy);
            g3[c * RH + y] = sg3(c, (double)y - dy);
        }
    }
    const long dx2 = lround(2 * dx), dy2 = lround(2 * dy);
    for (int y = 0; y < RH; ++y) {
        uint16_t *row = raw + (size_t)y * RW;
        for (int x = 0; x < RW; ++x) {
            int c = (y & 1) ? ((x & 1) ? 2 : 1) : ((x & 1) ? 1 : 0);
            row[x] = scene_dn(c, f1[c * RW + x], f2[c * RH + y], f3[c * RW + x], g3[c * RH + y],
                              hash, 2L * x - dx2, 2L * y - dy2);
        }
    }
    free(t);
}

/* -------------------------------------------------------------- checking sink */
typedef struct check_sink {
    unsigned scale, out_w, out_h;
    int hash;
    uint32_t next_row;
    int order_error;
    double *f1, *f2, *f3, *g3;        /* term tables at the output positions */
    uint16_t lut[3][WHITE + 1];       /* DN -> sink value (ps_sink contract) */
    uint64_t pixels, mismatches;
    unsigned max_abs;
    double sq_err;
    double sq_phase[16];   /* squared error by output row within a band (carry check) */
    uint64_t bytes;
} check_sink;

static int check_emit(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    check_sink *s = ctx;
    if (y0 != s->next_row) s->order_error = 1;
    s->next_row = y0 + rows;
    s->bytes += (uint64_t)rows * s->out_w * 6;
    for (uint32_t r = 0; r < rows; ++r) {
        uint32_t i = y0 + r;
        if (i >= s->out_h) { s->order_error = 1; continue; }
        const uint16_t *p = rgb + (size_t)r * s->out_w * 3;
        long hy = 2L * TOP + (long)(2 * i / s->scale);
        for (uint32_t j = 0; j < s->out_w; ++j, p += 3) {
            long hx = 2L * LEFT + (long)(2 * j / s->scale);
            for (int c = 0; c < 3; ++c) {
                uint16_t dn = scene_dn(c, s->f1[c * s->out_w + j], s->f2[c * s->out_h + i],
                                       s->f3[c * s->out_w + j], s->g3[c * s->out_h + i], s->hash, hx, hy);
                unsigned e = s->lut[c][dn];
                unsigned d = p[c] > e ? p[c] - e : e - p[c];
                if (d) s->mismatches++;
                if (d > s->max_abs) s->max_abs = d;
                s->sq_err += (double)d * d;
                s->sq_phase[i % (8 * s->scale)] += (double)d * d;
            }
            s->pixels++;
        }
    }
    return 0;
}

static check_sink *make_sink(unsigned scale, int hash)
{
    check_sink *s = calloc(1, sizeof(*s));
    s->scale = scale;
    s->out_w = IW * scale;
    s->out_h = IH * scale;
    s->hash = hash;
    s->f1 = malloc(sizeof(double) * 3 * s->out_w);
    s->f3 = malloc(sizeof(double) * 3 * s->out_w);
    s->f2 = malloc(sizeof(double) * 3 * s->out_h);
    s->g3 = malloc(sizeof(double) * 3 * s->out_h);
    for (int c = 0; c < 3; ++c) {
        for (unsigned j = 0; j < s->out_w; ++j) {
            double x = LEFT + (double)j / scale;
            s->f1[c * s->out_w + j] = sf1(c, x);
            s->f3[c * s->out_w + j] = sf3(c, x);
        }
        for (unsigned i = 0; i < s->out_h; ++i) {
            double y = TOP + (double)i / scale;
            s->f2[c * s->out_h + i] = sf2(c, y);
            s->g3[c * s->out_h + i] = sg3(c, y);
        }
        for (unsigned v = 0; v <= WHITE; ++v) {
            uint64_t d = v > BLACK ? v - BLACK : 0, range = WHITE - BLACK;
            uint64_t o = (d * 65535u + range / 2) / range;
            s->lut[c][v] = (uint16_t)(o > 65535 ? 65535 : o);
        }
    }
    return s;
}

static void free_sink(check_sink *s)
{
    free(s->f1); free(s->f2); free(s->f3); free(s->g3); free(s);
}

static uint32_t ticks(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* Deterministic jitter in [-amp, amp] raw px per frame/axis. */
static double jitter_value(unsigned f, int axis, double amp)
{
    static const double pattern[8] = {0.0, 1.0, -0.7, 0.4, -1.0, 0.8, 0.55, -0.35};
    return f ? amp * pattern[(2 * f + (unsigned)axis) & 7] : 0.0;
}

/* Run one case. Returns number of failed checks. */
static int run_case(const char *name, unsigned frames, double jitter, int expect_exact)
{
    const unsigned scale = frames >= 16 ? 2 : 1;
    burst *b = calloc(1, sizeof(*b));
    b->frames = frames;
    b->from_files = 0;
    b->truth_valid = 1;
    double t0 = now_s();
    for (unsigned f = 0; f < frames; ++f) {
        ps_frame_info *in = &b->info[f];
        in->raw_width = RW; in->raw_height = RH;
        in->left = LEFT; in->top = TOP; in->width = IW; in->height = IH;
        for (int k = 0; k < 4; ++k) { in->black[k] = BLACK; in->wb_q10[k] = 1024; }
        in->white = WHITE;
        in->iso = 64;
        in->exposure_num = 1; in->exposure_den = 100;
        in->orientation = 1;
        int dx2, dy2;
        nominal_half(f, frames, &dx2, &dy2);
        double dx = dx2 * 0.5 + jitter_value(f, 0, jitter), dy = dy2 * 0.5 + jitter_value(f, 1, jitter);
        b->nominal_dx_q8[f] = dx2 * 128;
        b->nominal_dy_q8[f] = dy2 * 128;
        b->truth_dx_q8[f] = (int32_t)lround(dx * 256);
        b->truth_dy_q8[f] = (int32_t)lround(dy * 256);
        in->recorded_dx_q8 = b->truth_dx_q8[f];   /* IBIS log: true position */
        in->recorded_dy_q8 = b->truth_dy_q8[f];
        in->recorded_valid = 1;
        b->memory[f] = malloc((size_t)RW * RH * sizeof(uint16_t));
        if (!b->memory[f]) { fprintf(stderr, "out of memory\n"); return 1; }
        render_frame(b->memory[f], dx, dy, jitter == 0.0);
    }
    double t1 = now_s();

    check_sink *s = make_sink(scale, jitter == 0.0);
    ps_sink sink = {s, check_emit, 0};
    ps_hal hal = {0, ticks, 0, 0, 0};
    ps_profile prof;
    int32_t mdx[PS_MAX_FRAMES], mdy[PS_MAX_FRAMES];
    double t2 = now_s();
    int st = legacy_merge(b, sink, hal, &prof, mdx, mdy);
    double t3 = now_s();

    int fails = 0;
    printf("[%s] frames=%u scale=%u jitter=%.2f px: status=%d render=%.1fs merge=%.2fs\n", name,
           frames, scale, jitter, st, t1 - t0, t3 - t2);
    if (st) fails++;
    if (s->order_error || s->next_row != s->out_h) {
        printf("  rows emitted out of order or incomplete (next=%u, want %u)\n", s->next_row, s->out_h);
        fails++;
    }
    double max_err = 0, sum_sq = 0;
    for (unsigned f = 0; f < frames; ++f) {
        double ex = (mdx[f] - b->truth_dx_q8[f]) / 256.0, ey = (mdy[f] - b->truth_dy_q8[f]) / 256.0;
        if (fabs(ex) > max_err) max_err = fabs(ex);
        if (fabs(ey) > max_err) max_err = fabs(ey);
        sum_sq += ex * ex + ey * ey;
        if (jitter != 0.0 || f < 4 || frames >= 16)
            printf("  frame %2u: truth (%+.4f, %+.4f) measured (%+.4f, %+.4f) px  err (%+.4f, %+.4f)\n", f,
                   b->truth_dx_q8[f] / 256.0, b->truth_dy_q8[f] / 256.0, mdx[f] / 256.0, mdy[f] / 256.0, ex, ey);
        if (expect_exact && (mdx[f] != b->nominal_dx_q8[f] || mdy[f] != b->nominal_dy_q8[f])) fails++;
    }
    printf("  displacement error vs truth: RMS %.4f px, max %.4f px (per axis, %u frames)\n",
           sqrt(sum_sq / (2.0 * frames)), max_err, frames);
    double rms = s->pixels ? sqrt(s->sq_err / (3.0 * (double)s->pixels)) : 0;
    printf("  output vs scene at output sites: %llu px, %llu channel mismatches, max |err| %u, "
           "RMS %.2f (16-bit units)\n", (unsigned long long)s->pixels,
           (unsigned long long)s->mismatches, s->max_abs, rms);
    printf("  profile: read %.2fs (%llu MB, %u calls), estimate %.3fs, accumulate %.2fs, "
           "normalize_out %.2fs, write %.2fs (%llu MB, %u calls), heap peak %.1f MB, %u allocs\n",
           prof.stage_us[PS_STAGE_READ] / 1e6, (unsigned long long)(prof.bytes_read_pixels >> 20),
           prof.read_calls, prof.stage_us[PS_STAGE_ESTIMATE] / 1e6,
           prof.stage_us[PS_STAGE_ACCUMULATE] / 1e6, prof.stage_us[PS_STAGE_NORMALIZE_OUT] / 1e6,
           prof.stage_us[PS_STAGE_WRITE] / 1e6, (unsigned long long)(prof.bytes_written >> 20),
           prof.write_calls, prof.arena_peak / 1048576.0, prof.arena_allocations);
    if (!expect_exact) {
        /* A wrong carry/halo shows up as extra error on the rows next to band edges. */
        double lo = 1e300, hi = 0;
        printf("  RMS by row within band:");
        for (unsigned k = 0; k < 8 * scale; ++k) {
            double r = sqrt(s->sq_phase[k] / (3.0 * s->out_w * (s->out_h / (8 * scale))));
            printf(" %.1f", r);
            if (r < lo) lo = r;
            if (r > hi) hi = r;
        }
        printf("\n");
        if (hi > 1.5 * lo + 1) { printf("  band-edge error anomaly\n"); fails++; }
    }
    if (prof.bytes_written != s->bytes) { printf("  bytes_written mismatch\n"); fails++; }
    if (expect_exact && (s->mismatches || s->pixels != (uint64_t)s->out_w * s->out_h)) fails++;
    if (!expect_exact && max_err > 0.15) {
        printf("  jitter: displacement error above 0.15 px\n");
        fails++;
    }
    printf("  -> %s\n", fails ? "FAIL" : "ok");

    free_sink(s);
    for (unsigned f = 0; f < frames; ++f) free(b->memory[f]);
    free(b);
    return fails;
}

static int test_args(void)
{
    burst *b = calloc(1, sizeof(*b));
    b->frames = 3;
    ps_sink sink = {0, check_emit, 0};
    ps_hal hal = {0};
    int bad = legacy_merge(b, sink, hal, 0, 0, 0) != PS_ERR_ARGS;
    b->frames = 4;   /* geometry not set */
    bad += legacy_merge(b, sink, hal, 0, 0, 0) != PS_ERR_ARGS;
    free(b);
    printf("[args] invalid frame count / geometry rejected: %s\n", bad ? "FAIL" : "ok");
    return bad;
}

int main(void)
{
    int fails = test_args();
    fails += run_case("exact-4", 4, 0.0, 1);
    fails += run_case("exact-8", 8, 0.0, 1);
    const char *quick = getenv("Z7PS_TEST_LEGACY_QUICK");
    if (!quick || !*quick || *quick == '0') fails += run_case("exact-16", 16, 0.0, 1);
    fails += run_case("jitter-4", 4, 0.1, 0);
    fails += run_case("jitter-4-wide", 4, 0.3, 0);
    printf("test_legacy: %s (%d failed checks)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
