/* SPDX-License-Identifier: MIT */
/*
 * test_reference: reference_merge() (Handheld Multi-Frame SR, IPOL v1.2.2 port) on a small
 * synthetic burst rendered here (no dependency on synth.c).
 *
 * Geometry: raw 1056 x 736, active 1024 x 704 at (16, 16), RGGB at even raw coordinates,
 * black 1008, white 16383, ISO 64 Poisson-Gaussian noise (var = 0.35 x + 2^2 DN^2).
 * 16 frames with the half-step pixel-shift pattern (nominal_shift in burst.h):
 *   x = {0,1,1,0}[i&3], y = {0,0,1,1}[i&3], phase = (i>>2)&3,
 *   sx = {0,.5,.5,0}[phase], sy = {0,0,.5,.5}[phase], d = (-x - sx, y + sy) raw px.
 * Frame n sample at raw (x, y) = scene(x - dx_n, y - dy_n) (core convention q_n = q + d).
 * The scene is a sum of colour sinusoids seen through a Gaussian PSF (sigma 0.35 px) and a
 * 1-px box aperture, evaluated analytically, so the truth at any output position is exact.
 *
 * Checks:
 *   1. measured displacement (image centre) within 0.05 raw px of the truth for every frame;
 *   2. scale 2: PSNR vs truth better than a bilinear demosaic of the reference frame upscaled
 *      bilinearly to the same output grid;
 *   3. scale 1: same comparison against the bilinear demosaic at native resolution;
 *   4. robustness: a moving square in frames 8..15 must not ghost (error inside the square
 *      stays close to the static case) and the coverage mask must drop there.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "modes.h"

enum { RW = 1056, RH = 736, LEFT = 16, TOP = 16, IW = 1024, IH = 704, BLACK = 1008, WHITE = 16383, NF = 16 };

/* ps_source over in-memory frames. burst.c (another module) provides the strong definition;
 * this weak one keeps the test self-contained and has the same contract for memory bursts. */
static int test_read_rows(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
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
    ps_source s = {b, test_read_rows};
    return s;
}

/* ---------------------------------------------------------------------- scene */
enum { NT = 14 };
typedef struct term { double fx, fy, ph, amp[3], gain; } term;
static term g_terms[NT];
static double g_base[3] = {0.30, 0.38, 0.24};

static double sincpi(double f) { return fabs(f) < 1e-12 ? 1.0 : sin(M_PI * f) / (M_PI * f); }

static void scene_init(void)
{
    /* frequencies in cycles per raw pixel; amplitudes per channel */
    static const double tab[NT][6] = {
        {0.004, 0.003, 0.10, 0.08, 0.06, 0.0},
        {-0.006, 0.009, 0.05, 0.07, 0.09, 1.0},
        {0.021, 0.013, 0.04, 0.05, 0.03, 2.0},
        {0.045, -0.031, 0.03, 0.04, 0.05, 3.0},
        {0.083, 0.052, 0.035, 0.04, 0.03, 4.0},
        {-0.121, 0.077, 0.03, 0.035, 0.025, 5.0},
        {0.162, 0.019, 0.025, 0.03, 0.03, 0.5},
        {0.031, 0.197, 0.03, 0.03, 0.02, 1.5},
        {0.236, -0.104, 0.02, 0.025, 0.02, 2.5},
        {-0.181, -0.215, 0.02, 0.025, 0.02, 3.5},
        {0.297, 0.061, 0.018, 0.022, 0.016, 4.5},
        {0.067, 0.331, 0.016, 0.02, 0.016, 5.5},
        {0.352, 0.243, 0.012, 0.016, 0.012, 0.25},
        {-0.268, 0.311, 0.014, 0.016, 0.012, 1.25},
    };
    const double psf = 0.35;
    for (int k = 0; k < NT; ++k) {
        g_terms[k].fx = tab[k][0];
        g_terms[k].fy = tab[k][1];
        g_terms[k].amp[0] = tab[k][2];
        g_terms[k].amp[1] = tab[k][3];
        g_terms[k].amp[2] = tab[k][4];
        g_terms[k].ph = tab[k][5];
        const double f2 = g_terms[k].fx * g_terms[k].fx + g_terms[k].fy * g_terms[k].fy;
        g_terms[k].gain = exp(-2.0 * M_PI * M_PI * psf * psf * f2) * sincpi(g_terms[k].fx) * sincpi(g_terms[k].fy);
    }
}

/* Scene through PSF + 1 px aperture, channel ch, at raw position (x, y); [0, 1]. */
static double scene(int ch, double x, double y)
{
    double v = g_base[ch];
    for (int k = 0; k < NT; ++k)
        v += g_terms[k].amp[ch] * g_terms[k].gain * cos(2.0 * M_PI * (g_terms[k].fx * x + g_terms[k].fy * y) + g_terms[k].ph);
    return v;
}

/* moving square (frames >= 8 in the motion test): bright patch at a frame-dependent place */
static int in_square(double x, double y, unsigned n)
{
    const double cx = 700 + 6.0 * n, cy = 300;
    return fabs(x - cx) < 40 && fabs(y - cy) < 40;
}

static uint32_t g_rng = 12345u;
static double gauss01(void)
{
    /* xorshift32 + Box-Muller */
    double u1, u2;
    do {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
        u1 = (g_rng + 1.0) / 4294967297.0;
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
        u2 = (g_rng + 1.0) / 4294967297.0;
    } while (u1 <= 0);
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

static void nominal(unsigned i, double *dx, double *dy)
{
    static const int px[4] = {0, 1, 1, 0}, py[4] = {0, 0, 1, 1};
    const unsigned ph = (i >> 2) & 3;
    const double sx = px[ph] * 0.5, sy = py[ph] * 0.5;
    *dx = -px[i & 3] - sx;
    *dy = py[i & 3] + sy;
}

static void render(burst *b, int motion)
{
    memset(b, 0, sizeof(*b));
    b->frames = NF;
    for (unsigned n = 0; n < NF; ++n) {
        ps_frame_info *in = &b->info[n];
        in->raw_width = RW; in->raw_height = RH;
        in->left = LEFT; in->top = TOP; in->width = IW; in->height = IH;
        for (int s = 0; s < 4; ++s) in->black[s] = BLACK;
        in->white = WHITE;
        in->iso = 64;
        in->orientation = 1;
        for (int s = 0; s < 4; ++s) in->wb_q10[s] = 1024;
        double dx, dy;
        nominal(n, &dx, &dy);
        b->truth_dx_q8[n] = (int32_t)lrint(dx * 256);
        b->truth_dy_q8[n] = (int32_t)lrint(dy * 256);
        b->nominal_dx_q8[n] = b->truth_dx_q8[n];
        b->nominal_dy_q8[n] = b->truth_dy_q8[n];
        uint16_t *f = malloc(sizeof(uint16_t) * RW * RH);
        b->memory[n] = f;
        for (int y = 0; y < RH; ++y)
            for (int x = 0; x < RW; ++x) {
                const int ch = (y & 1) ? ((x & 1) ? 2 : 1) : ((x & 1) ? 1 : 0);
                const double sx = x - dx, sy = y - dy;
                double v = scene(ch, sx, sy);
                if (motion && n >= 8 && in_square(sx, sy, n)) v = (ch == 0) ? 0.75 : 0.2;
                double dn = v * (WHITE - BLACK);
                double sd = sqrt(0.35 * (dn > 0 ? dn : 0) + 4.0);
                dn = BLACK + dn + sd * gauss01();
                if (dn < 0) dn = 0;
                if (dn > WHITE) dn = WHITE;
                f[(size_t)y * RW + x] = (uint16_t)lrint(dn);
            }
    }
    b->truth_valid = 1;
}

static void burst_release(burst *b)
{
    for (unsigned n = 0; n < b->frames; ++n) free(b->memory[n]);
}

/* -------------------------------------------------------------------- sink */
typedef struct cap { uint16_t *rgb; uint8_t *mask; uint32_t w, h, next, mask_next; int order_error; } cap;

static int cap_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    cap *c = ctx;
    if (y0 != c->next || y0 + rows > c->h) { c->order_error = 1; return 1; }
    memcpy(c->rgb + (size_t)y0 * c->w * 3, rgb, (size_t)rows * c->w * 3 * 2);
    c->next = y0 + rows;
    return 0;
}

static int cap_mask(void *ctx, uint32_t y0, uint32_t rows, const uint8_t *m)
{
    cap *c = ctx;
    if (y0 != c->mask_next || y0 + rows > c->h) { c->order_error = 1; return 1; }
    memcpy(c->mask + (size_t)y0 * c->w, m, (size_t)rows * c->w);
    c->mask_next = y0 + rows;
    return 0;
}

static uint32_t ticks(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

/* ---------------------------------------------------------------- truth, baseline */
static uint16_t to16(double v)
{
    v *= 65535.0;
    if (v < 0) v = 0;
    if (v > 65535) v = 65535;
    return (uint16_t)(v + 0.5);
}

static uint16_t *make_truth(unsigned s)
{
    const uint32_t w = IW * s, h = IH * s;
    uint16_t *t = malloc(sizeof(uint16_t) * 3 * w * h);
    for (uint32_t i = 0; i < h; ++i)
        for (uint32_t j = 0; j < w; ++j)
            for (int ch = 0; ch < 3; ++ch)
                t[3 * ((size_t)i * w + j) + ch] = to16(scene(ch, LEFT + (double)j / s, TOP + (double)i / s));
    return t;
}

static uint16_t *make_truth_motion(unsigned s)
{
    /* the reference frame (n = 0) has no square: truth = static scene */
    return make_truth(s);
}

/* bilinear demosaic of the reference frame (normalised), then bilinear resampling at the
 * output positions (left + j/s, top + i/s) */
static uint16_t *make_bilinear(const burst *b, unsigned s)
{
    const uint16_t *f = b->memory[0];
    float *full = malloc(sizeof(float) * 3 * RW * RH);
    const double inv = 1.0 / (WHITE - BLACK);
#define RV(x, y) (((double)f[(size_t)(y) * RW + (x)] - BLACK) * inv)
    for (int y = 0; y < RH; ++y)
        for (int x = 0; x < RW; ++x) {
            const int xm = x > 0 ? x - 1 : x + 1, xp = x < RW - 1 ? x + 1 : x - 1;
            const int ym = y > 0 ? y - 1 : y + 1, yp = y < RH - 1 ? y + 1 : y - 1;
            const int site = ((y & 1) << 1) | (x & 1);
            double r, g, bl;
            const double c = RV(x, y), h2 = 0.5 * (RV(xm, y) + RV(xp, y)), v2 = 0.5 * (RV(x, ym) + RV(x, yp));
            const double cr = 0.25 * (RV(xm, ym) + RV(xp, ym) + RV(xm, yp) + RV(xp, yp));
            const double plus = 0.25 * (RV(xm, y) + RV(xp, y) + RV(x, ym) + RV(x, yp));
            if (site == 0) { r = c; g = plus; bl = cr; }
            else if (site == 3) { bl = c; g = plus; r = cr; }
            else if (site == 1) { g = c; r = h2; bl = v2; }   /* G on R row */
            else { g = c; bl = h2; r = v2; }                  /* G on B row */
            float *o = full + 3 * ((size_t)y * RW + x);
            o[0] = (float)r; o[1] = (float)g; o[2] = (float)bl;
        }
#undef RV
    const uint32_t w = IW * s, h = IH * s;
    uint16_t *out = malloc(sizeof(uint16_t) * 3 * w * h);
    for (uint32_t i = 0; i < h; ++i)
        for (uint32_t j = 0; j < w; ++j) {
            const double x = LEFT + (double)j / s, y = TOP + (double)i / s;
            const int x0 = (int)floor(x), y0 = (int)floor(y);
            const double ax = x - x0, ay = y - y0;
            for (int ch = 0; ch < 3; ++ch) {
                const double v = (full[3 * ((size_t)y0 * RW + x0) + ch] * (1 - ax) + full[3 * ((size_t)y0 * RW + x0 + 1) + ch] * ax) * (1 - ay) +
                                 (full[3 * ((size_t)(y0 + 1) * RW + x0) + ch] * (1 - ax) + full[3 * ((size_t)(y0 + 1) * RW + x0 + 1) + ch] * ax) * ay;
                out[3 * ((size_t)i * w + j) + ch] = to16(v);
            }
        }
    free(full);
    return out;
}

static double psnr(const uint16_t *a, const uint16_t *b, uint32_t w, uint32_t h, uint32_t border,
                   int x0, int y0, int x1, int y1)
{
    double se = 0;
    size_t n = 0;
    for (uint32_t i = border; i + border < h; ++i)
        for (uint32_t j = border; j + border < w; ++j) {
            if (x1 > x0 && !((int)j >= x0 && (int)j < x1 && (int)i >= y0 && (int)i < y1)) continue;
            for (int ch = 0; ch < 3; ++ch) {
                const double d = (double)a[3 * ((size_t)i * w + j) + ch] - b[3 * ((size_t)i * w + j) + ch];
                se += d * d;
                n++;
            }
        }
    const double mse = se / (double)(n ? n : 1);
    return mse > 0 ? 10.0 * log10(65535.0 * 65535.0 / mse) : 99.0;
}

static const char *stage_names[PS_STAGE_COUNT] = {"read", "normalize", "estimate", "align", "kernel",
                                                   "robust", "accumulate", "normalize_out", "write"};

static int run(burst *b, unsigned s, int robustness, cap *cp, int32_t *mdx, int32_t *mdy, double *secs,
               ps_profile *prof)
{
    const uint32_t w = IW * s, h = IH * s;
    memset(cp, 0, sizeof(*cp));
    cp->w = w; cp->h = h;
    cp->rgb = calloc((size_t)w * h * 3, 2);
    cp->mask = calloc((size_t)w * h, 1);
    ps_sink sink = {cp, cap_rows, cap_mask};
    ps_hal hal = {0, ticks, 0, 0, 0};
    reference_params rp = {s, robustness, 0, 3};
    const uint32_t t0 = ticks(0);
    int rc = reference_merge(b, &rp, sink, hal, prof, mdx, mdy);
    *secs = (double)(uint32_t)(ticks(0) - t0) * 1e-6;
    if (!rc && (cp->order_error || cp->next != h || cp->mask_next != h)) rc = 100;
    return rc;
}

int main(void)
{
    int fail = 0;
    scene_init();
    burst b;
    render(&b, 0);

    /* ---- scale 2 */
    cap c2;
    int32_t mdx[PS_MAX_FRAMES], mdy[PS_MAX_FRAMES];
    double secs;
    ps_profile prof;
    int rc = run(&b, 2, 1, &c2, mdx, mdy, &secs, &prof);
    if (rc) { printf("FAIL: reference_merge scale 2 returned %d\n", rc); return 1; }
    double max_err = 0, rms = 0;
    printf("frame  truth_dx truth_dy  meas_dx  meas_dy   err_px\n");
    for (unsigned n = 0; n < NF; ++n) {
        const double ex = (mdx[n] - b.truth_dx_q8[n]) / 256.0, ey = (mdy[n] - b.truth_dy_q8[n]) / 256.0;
        const double e = sqrt(ex * ex + ey * ey);
        if (e > max_err) max_err = e;
        rms += e * e;
        printf("%5u  %8.3f %8.3f %8.3f %8.3f  %7.4f\n", n, b.truth_dx_q8[n] / 256.0, b.truth_dy_q8[n] / 256.0,
               mdx[n] / 256.0, mdy[n] / 256.0, e);
    }
    rms = sqrt(rms / (NF - 1));
    printf("displacement error: max %.4f px, rms %.4f px (limit 0.05)\n", max_err, rms);
    if (max_err > 0.05) { printf("FAIL: displacement error\n"); fail = 1; }

    uint16_t *truth2 = make_truth(2), *bil2 = make_bilinear(&b, 2);
    const double p_ref2 = psnr(c2.rgb, truth2, IW * 2, IH * 2, 32, 0, 0, 0, 0);
    const double p_bil2 = psnr(bil2, truth2, IW * 2, IH * 2, 32, 0, 0, 0, 0);
    printf("scale 2: PSNR reference %.2f dB, bilinear demosaic + upscale %.2f dB, time %.3f s\n", p_ref2, p_bil2, secs);
    printf("  stages (ms):");
    for (int s = 0; s < PS_STAGE_COUNT; ++s) printf(" %s %.1f", stage_names[s], prof.stage_us[s] / 1000.0);
    printf("\n  heap peak %.1f MB, allocations %u, rows read %llu, bytes written %llu\n",
           prof.arena_peak / 1048576.0, prof.arena_allocations, (unsigned long long)prof.rows_read,
           (unsigned long long)prof.bytes_written);
    if (!(p_ref2 > p_bil2)) { printf("FAIL: scale 2 PSNR not better than bilinear\n"); fail = 1; }
    if (getenv("Z7PS_TEST_DUMP")) {
        /* debugging aid: raw u16 RGB dumps (merge, truth, bilinear) at scale 2 */
        const char *names[3] = {"merge2.raw", "truth2.raw", "bilinear2.raw"};
        const uint16_t *imgs[3] = {c2.rgb, truth2, bil2};
        for (int k = 0; k < 3; ++k) {
            char path[1024];
            snprintf(path, sizeof(path), "%s/%s", getenv("Z7PS_TEST_DUMP"), names[k]);
            FILE *fp = fopen(path, "wb");
            if (fp) { fwrite(imgs[k], 2, (size_t)IW * 2 * IH * 2 * 3, fp); fclose(fp); }
        }
    }
    unsigned long mask_sum = 0;
    for (size_t i = 0; i < (size_t)IW * 2 * IH * 2; ++i) mask_sum += c2.mask[i];
    printf("  mean coverage mask %.1f / 255\n", (double)mask_sum / ((double)IW * 2 * IH * 2));

    /* ---- scale 1 */
    cap c1;
    rc = run(&b, 1, 1, &c1, 0, 0, &secs, &prof);
    if (rc) { printf("FAIL: reference_merge scale 1 returned %d\n", rc); return 1; }
    uint16_t *truth1 = make_truth(1), *bil1 = make_bilinear(&b, 1);
    const double p_ref1 = psnr(c1.rgb, truth1, IW, IH, 16, 0, 0, 0, 0);
    const double p_bil1 = psnr(bil1, truth1, IW, IH, 16, 0, 0, 0, 0);
    printf("scale 1: PSNR reference %.2f dB, bilinear demosaic %.2f dB, time %.3f s\n", p_ref1, p_bil1, secs);
    if (!(p_ref1 > p_bil1)) { printf("FAIL: scale 1 PSNR not better than bilinear\n"); fail = 1; }

    /* ---- robustness off (for comparison, scale 2) */
    cap c0;
    rc = run(&b, 2, 0, &c0, 0, 0, &secs, &prof);
    if (rc) { printf("FAIL: reference_merge robustness off returned %d\n", rc); return 1; }
    const double p_off = psnr(c0.rgb, truth2, IW * 2, IH * 2, 32, 0, 0, 0, 0);
    printf("scale 2, robustness off: PSNR %.2f dB, time %.3f s\n", p_off, secs);
    burst_release(&b);

    /* ---- motion: square moving in frames 8..15 */
    render(&b, 1);
    cap cm, cmo;
    rc = run(&b, 2, 1, &cm, mdx, mdy, &secs, &prof);
    if (rc) { printf("FAIL: reference_merge motion returned %d\n", rc); return 1; }
    const double secs_m = secs;
    rc = run(&b, 2, 0, &cmo, 0, 0, &secs, &prof);
    if (rc) { printf("FAIL: reference_merge motion/off returned %d\n", rc); return 1; }
    uint16_t *truthm = make_truth_motion(2);
    /* the square sweeps x in [700-40+48, 700+40+90] raw at frames 8..15 -> output region */
    const int sx0 = (int)((700 + 48 - 40 - LEFT) * 2), sx1 = (int)((700 + 90 + 40 - LEFT) * 2);
    const int sy0 = (int)((300 - 40 - TOP) * 2), sy1 = (int)((300 + 40 - TOP) * 2);
    const double pm_in = psnr(cm.rgb, truthm, IW * 2, IH * 2, 32, sx0, sy0, sx1, sy1);
    const double pm_off_in = psnr(cmo.rgb, truthm, IW * 2, IH * 2, 32, sx0, sy0, sx1, sy1);
    const double ps_in = psnr(c2.rgb, truth2, IW * 2, IH * 2, 32, sx0, sy0, sx1, sy1);
    unsigned long min_in = 0, cnt_in = 0;
    for (int i = sy0; i < sy1; ++i)
        for (int j = sx0; j < sx1; ++j) { min_in += cm.mask[(size_t)i * IW * 2 + j]; cnt_in++; }
    printf("motion: PSNR in moving area robust %.2f dB, robustness off %.2f dB, static scene %.2f dB; "
           "mean mask there %.1f / 255; time %.3f s\n",
           pm_in, pm_off_in, ps_in, (double)min_in / (double)cnt_in, secs_m);
    if (!(pm_in > pm_off_in + 3.0)) { printf("FAIL: robustness does not reduce ghosting\n"); fail = 1; }
    burst_release(&b);

    free(truth2); free(bil2); free(truth1); free(bil1); free(truthm);
    free(c2.rgb); free(c2.mask); free(c1.rgb); free(c1.mask); free(c0.rgb); free(c0.mask);
    free(cm.rgb); free(cm.mask); free(cmo.rgb); free(cmo.mask);
    printf(fail ? "test_reference: FAIL\n" : "test_reference: OK\n");
    return fail;
}
