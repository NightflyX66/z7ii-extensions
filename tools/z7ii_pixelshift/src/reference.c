/* SPDX-License-Identifier: MIT */
/*
 * reference: scientific float implementation of Handheld Multi-Frame Super-Resolution
 * (Wronski et al., SIGGRAPH 2019) following the IPOL 2023 article and the v1.2.2 code of
 * Lafenetre, Facciolo and Eboli.
 *
 * Algorithm port from Handheld-Multi-Frame-Super-Resolution (MIT, (c) 2023 Jamy Lafenetre)
 * https://github.com/Jamy-L/Handheld-Multi-Frame-Super-Resolution, tag v1.2.2
 * (block_matching.py, ICA.py, kernels.py, robustness.py, merge.py, params.py, linalg.py).
 *
 * Pipeline (desktop only, hosted C11, float):
 *   1. READ       every frame's active area + an 8 px margin into u16 buffers (black and
 *                 white are applied on the fly: (v - black[site]) / (white - black[site])).
 *   2. NORMALIZE  noise model (green-pair estimate from the reference, kept within 1/4..4x
 *                 of the core's uncalibrated ISO prior, which is also the fallback), SNR, SNR-dependent parameters (params.py formulas), grey image
 *                 for alignment, guide images and their 3x3 local statistics.
 *   3. ESTIMATE   Gaussian pyramid (factors 1,2,4,4), tile block matching (L1,L2,L2,L2,
 *                 radii 1,4,4,4, tiles Ts,Ts,Ts,Ts/2) with the 3-candidate upsampling, then
 *                 ICA (inverse-compositional Lucas-Kanade, Hessian per tile from the
 *                 reference) on the finest level. One flow per non-overlapping Ts x Ts tile.
 *   4. ROBUST     Wronski robustness: Dodgson-upscaled and warped local means, analytic noise
 *                 curves, s from the 3x3 tile flow spread, R = clamp(s exp(-d2/s2) - t, 0, 1),
 *                 5x5 local min. Stored as u8 per raw pixel and frame.
 *   5. KERNEL     GAT, decimated grey, 2x2 "full gradients", structure tensor of the 4 corner
 *                 gradients, A/D, k1/k2 (A > 1.95 switch), Omega = k1^2 e1e1' + k2^2 e2e2'.
 *                 Computed per output band for the quad rows each frame needs (per frame,
 *                 on that frame, as v1.2.2 does).
 *   6. ACCUMULATE gather over a 3x3 Bayer window around round(p), w = exp(-1/2 d'Omega^-1 d)
 *                 with Omega bilinearly interpolated and inverted per output pixel; the
 *                 reference is merged last, with the v1.2.2 fallback (reset, 5x5 window,
 *                 covariance x8) where the accumulated robustness is low.
 *   7. NORMALIZE_OUT / WRITE: num/den -> ps_sink contract (black 0, white 65535, camera RGB),
 *                 emitted in bands of 128 output rows, in order.
 *
 * Output grid: output pixel (i, j) at reference raw position (left + j/s, top + i/s), like
 * ps_core and like IPOL (no half-pixel offset). The working region starts at even raw
 * coordinates, so the CFA site of region pixel (u, v) is the raw one: (even, even) = R.
 *
 * Grey image for alignment. v1.2.2 aligns on a full-resolution grey made by an ideal FFT
 * low-pass (Alg. 3); IPOL HEAD uses 2x2 quad decimation. Quad decimation aliases scene detail
 * above 0.25 cycles/raw px into the grey image and biased half-pixel shifts by 0.06-0.11 px on
 * the test scene, so the default here is a full-resolution [1 2 1]x[1 2 1]/16 grey of the
 * mosaic (exactly (R+2G+B)/4 at every CFA phase, zero response at Nyquist): flows, tiles and
 * the Ts table are then in raw px exactly as in v1.2.2. Z7PS_REF_GREY=decimate selects quad
 * decimation (tiles of Ts grey px = 2 Ts raw px, flows x2).
 *
 * Other deviations from v1.2.2:
 *   - pyramid blur uses clamp-to-edge 'same' filtering (v1.2.2 used 'valid' convolution,
 *     which shifts every coarse level by the filter radius);
 *   - coarse levels that cannot hold one tile are dropped (v1.2.2 raises an error);
 *   - upsampled tiles beyond the coarse grid take the nearest coarse tile (v1.2.2: zero);
 *   - ICA gradients are normalised central differences (I(x+1)-I(x-1))/2 (v1.2.2 used the
 *     unnormalised [-1,0,1] kernel, which halves every ICA step) and each step is clamped
 *     to +-1 grey px (as in HEAD);
 *   - noise curves are analytic (no Monte Carlo, clipping ignored):
 *       sigma_t = E[std of 9 samples] = 0.9139 * sqrt(var),  d_t = E|mean1 - mean2|
 *       = sqrt(2/pi) * sqrt(2 var / 9), with var = (alpha mu + beta) * (1/2 for green);
 *   - the accumulated-robustness threshold is 8 * (N-1) / 19 (v1.2.2: 8 for its 20-frame
 *     bursts) so that 4-, 8- and 16-frame series are not forced to single-frame fallback;
 *   - the reference stats are not set to infinity on the first row/column, and the
 *     out-of-range test for warped stats uses the quad grid extent [-0.5, n-0.5).
 *   - frames are kept as u16 (16 full Z 7II frames: 1.46 GB), robustness as u8.
 */
#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "modes.h"
#include "ps_internal.h"

#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#else
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>
#endif

/* ------------------------------------------------------------------ parallel for */
typedef void (*rf_par_fn)(void *ctx, size_t i);

#if defined(__APPLE__)
static void rf_par_for(size_t n, void *ctx, rf_par_fn fn)
{
    if (!n) return;
    if (n == 1) { fn(ctx, 0); return; }
    dispatch_apply_f(n, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ctx, fn);
}
#else
typedef struct rf_par_job {
    atomic_size_t next;
    size_t n;
    void *ctx;
    rf_par_fn fn;
} rf_par_job;

static void *rf_par_worker(void *arg)
{
    rf_par_job *j = arg;
    for (;;) {
        size_t i = atomic_fetch_add(&j->next, 1);
        if (i >= j->n) break;
        j->fn(j->ctx, i);
    }
    return 0;
}

static void rf_par_for(size_t n, void *ctx, rf_par_fn fn)
{
    if (!n) return;
#ifdef _SC_NPROCESSORS_ONLN
    long nt = sysconf(_SC_NPROCESSORS_ONLN);
#else
    long nt = 4;
#endif
    if (nt < 1) nt = 1;
    if (nt > 64) nt = 64;
    if ((size_t)nt > n) nt = (long)n;
    if (nt == 1) { for (size_t i = 0; i < n; ++i) fn(ctx, i); return; }
    rf_par_job j;
    atomic_init(&j.next, 0);
    j.n = n;
    j.ctx = ctx;
    j.fn = fn;
    pthread_t th[64];
    long started = 0;
    for (long t = 1; t < nt; ++t)
        if (pthread_create(&th[started], 0, rf_par_worker, &j) == 0) started++;
    rf_par_worker(&j);
    for (long t = 0; t < started; ++t) pthread_join(th[t], 0);
}
#endif

/* ---------------------------------------------------------------------- context */
enum { RF_MAX_LEVELS = 4, RF_MARGIN = 8, RF_BAND_ROWS = 128 };

typedef struct rf_level {
    int w, h;
    float *img;
} rf_level;

typedef struct rf_band_cov {
    int qy0, rows;        /* quad rows [qy0, qy0 + rows)                    */
    float *c;             /* rows * Wg * 3: c00, c01, c11 (raw px^2)        */
} rf_band_cov;

typedef struct rf {
    burst *b;
    ps_source src;
    ps_hal hal;
    ps_profile *prof;
    size_t heap, heap_peak;
    uint32_t allocations;

    unsigned N, ref, scale;
    int raw_w, raw_h;
    int x0, y0, W, H;     /* region in raw coords, x0/y0 even (CFA phase preserved) */
    int mx, my;           /* active origin inside the region                         */
    int aw, ah;           /* active size                                             */
    int OW, OH;
    int Wg, Hg;           /* quad grid (guide, kernels)                              */
    int Wa, Ha, gstep;    /* alignment grey grid; one grey px = gstep raw px          */
    uint16_t *raw[PS_MAX_FRAMES];
    float black[PS_MAX_FRAMES][4], inv[PS_MAX_FRAMES][4];

    /* noise model in normalised units: var = alpha * x + beta */
    double alpha, beta, snr;
    int noise_estimated;
    /* SNR-dependent parameters (params.py) */
    float k_detail, k_denoise, d_th, d_tr, k_stretch, k_shrink;
    float rob_t, rob_s1, rob_s2, rob_mt;
    int robustness;
    unsigned ica_iter;
    int Ts;               /* finest tile, grey px */
    int levels;
    int factors[RF_MAX_LEVELS], tiles[RF_MAX_LEVELS], radii[RF_MAX_LEVELS], l2[RF_MAX_LEVELS];

    /* flow grid at the finest level */
    int ntx, nty, tile_raw;
    float *fx[PS_MAX_FRAMES], *fy[PS_MAX_FRAMES];   /* raw px, ntx * nty */
    float *S[PS_MAX_FRAMES];                         /* s1/s2 per tile    */
    uint8_t *R[PS_MAX_FRAMES];                       /* robustness, W * H */
    float acc_threshold;

    /* reference-only data */
    rf_level ref_pyr[RF_MAX_LEVELS];
    float *ref_gx, *ref_gy;                          /* Wa * Ha            */
    float *hess;                                     /* ntx * nty * 3      */
    float *ref_mean, *ref_var;                       /* 3 * Wg * Hg each   */
} rf;

/* --------------------------------------------------------------- memory, timing */
typedef struct rf_hdr { size_t size; size_t pad; } rf_hdr;

static void *rf_alloc(rf *c, size_t bytes)
{
    rf_hdr *h = malloc(sizeof(rf_hdr) + bytes);
    if (!h) return 0;
    h->size = bytes;
    c->heap += bytes;
    if (c->heap > c->heap_peak) c->heap_peak = c->heap;
    c->allocations++;
    return h + 1;
}

static void *rf_calloc(rf *c, size_t bytes)
{
    void *p = rf_alloc(c, bytes);
    if (p) memset(p, 0, bytes);
    return p;
}

static void rf_free(rf *c, void *p)
{
    if (!p) return;
    rf_hdr *h = (rf_hdr *)p - 1;
    c->heap -= h->size;
    free(h);
}

static uint32_t rf_ticks(const rf *c)
{
    if (c->hal.ticks_us) return c->hal.ticks_us(c->hal.ctx);
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static void rf_stage(rf *c, enum ps_stage s, uint32_t t0)
{
    if (c->prof) c->prof->stage_us[s] += (uint32_t)(rf_ticks(c) - t0);
}

static int rf_cancelled(const rf *c)
{
    return c->hal.cancelled && c->hal.cancelled(c->hal.ctx);
}

static void rf_progress(const rf *c, unsigned permille)
{
    if (c->hal.progress) c->hal.progress(c->hal.ctx, permille > 1000 ? 1000 : permille);
    if (c->hal.yield) c->hal.yield(c->hal.ctx);
}

/* ---------------------------------------------------------------- small helpers */
static inline int rf_clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float rf_clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline int rf_round(float v) { return (int)floorf(v + 0.5f); }

/* Normalised sample of frame n at region coords (u, v). Region origin is even, so the CFA
 * site in raw coordinates is ((v & 1) << 1) | (u & 1): 0 = R, 1 = G1, 2 = G2, 3 = B. */
static inline float rf_val(const rf *c, unsigned n, int u, int v)
{
    const int s = ((v & 1) << 1) | (u & 1);
    return ((float)c->raw[n][(size_t)v * c->W + u] - c->black[n][s]) * c->inv[n][s];
}

static inline int rf_channel(int u, int v)
{
    static const int ch[4] = {0, 1, 1, 2};
    return ch[((v & 1) << 1) | (u & 1)];
}

/* Dodgson quadratic kernel (utils_image.dogson_quadratic_kernel). */
static inline float rf_dodgson(float x)
{
    float a = fabsf(x);
    if (a <= 0.5f) return -2.0f * a * a + 1.0f;
    if (a <= 1.5f) return a * a - 2.5f * a + 1.5f;
    return 0.0f;
}

/* ------------------------------------------------------------------------- READ */
typedef struct rf_read_job {
    rf *c;
    int err;
    uint64_t rows_read[PS_MAX_FRAMES];
    uint32_t calls[PS_MAX_FRAMES];
} rf_read_job;

static void rf_read_frame(void *ctx, size_t n)
{
    rf_read_job *j = ctx;
    rf *c = j->c;
    enum { CHUNK = 64 };
    uint16_t *tmp = malloc((size_t)c->raw_w * CHUNK * sizeof(uint16_t));
    if (!tmp) { j->err = PS_ERR_MEMORY; return; }
    for (int y = 0; y < c->H; y += CHUNK) {
        int rows = c->H - y < CHUNK ? c->H - y : CHUNK;
        if (c->src.read_rows(c->src.ctx, (unsigned)n, c->y0 + y, (unsigned)rows, tmp)) {
            j->err = PS_ERR_READ;
            break;
        }
        j->rows_read[n] += (uint64_t)rows;
        j->calls[n]++;
        for (int r = 0; r < rows; ++r)
            memcpy(c->raw[n] + (size_t)(y + r) * c->W, tmp + (size_t)r * c->raw_w + c->x0,
                   (size_t)c->W * sizeof(uint16_t));
    }
    free(tmp);
}

/* ------------------------------------------------------------------ noise model */
typedef struct rf_block { float mean, var; } rf_block;

static int rf_cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* ISO prior: the core's Z 7II noise profile (ps_noise_profile, ps_align.c; DESIGN.md "Noise
 * profile", published read-noise measurements), alpha = max(ISO, 64) / 228 DN per DN and beta =
 * (read noise in DN)^2, in units of the normalised range. It replaced an uncited table with
 * beta growing as ISO^2, about 60 times too high at ISO 1600 (PRIOR_ART.md F7). Deliberately
 * not the synthetic generator's gain: the reference must estimate it too. */
static void rf_iso_model(unsigned iso, double range, double *alpha, double *beta)
{
    uint32_t aq, bq;
    ps_noise_profile(iso, &aq, &bq);
    *alpha = (double)aq / 65536.0 / range;
    *beta = (double)bq / 256.0 / (range * range);
}

/* Green-pair differences of the reference, per 8x8-quad block; per brightness bin a low
 * quantile (20 %) of the block variances, corrected for its chi-square bias, then a weighted
 * least-squares fit var = alpha * mu + beta. */
static void rf_estimate_noise(rf *c)
{
    const unsigned n0 = c->ref;
    double range = 1.0 / c->inv[n0][1];
    double a_iso, b_iso;
    rf_iso_model(c->b->info[n0].iso, range, &a_iso, &b_iso);

    enum { BQ = 8, NB = 64 };
    const int bx = c->Wg / BQ, by = c->Hg / BQ;
    c->alpha = a_iso;
    c->beta = b_iso;
    c->noise_estimated = 0;
    if (bx < 1 || by < 1) return;
    rf_block *blk = malloc(sizeof(rf_block) * (size_t)bx * (size_t)by);
    if (!blk) return;
    size_t nblk = 0;
    for (int j = 0; j < by; ++j)
        for (int i = 0; i < bx; ++i) {
            double sm = 0, sd = 0, sd2 = 0;
            int clipped = 0;
            for (int q = 0; q < BQ; ++q)
                for (int p = 0; p < BQ; ++p) {
                    int u = 2 * (i * BQ + p), v = 2 * (j * BQ + q);
                    float g1 = rf_val(c, n0, u + 1, v), g2 = rf_val(c, n0, u, v + 1);
                    if (g1 > 0.95f || g2 > 0.95f) clipped = 1;
                    double d = (g1 - g2) * 0.70710678;
                    sm += 0.5 * (g1 + g2);
                    sd += d;
                    sd2 += d * d;
                }
            if (clipped) continue;
            const double nn = BQ * BQ;
            double var = (sd2 - sd * sd / nn) / (nn - 1);
            blk[nblk].mean = (float)(sm / nn);
            blk[nblk].var = (float)var;
            nblk++;
        }
    /* bins */
    float *vals = malloc(sizeof(float) * (nblk ? nblk : 1));
    double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
    int bins = 0;
    for (int k = 0; k < NB && vals; ++k) {
        float lo = (float)k / NB, hi = (float)(k + 1) / NB;
        size_t cnt = 0;
        double msum = 0;
        for (size_t t = 0; t < nblk; ++t)
            if (blk[t].mean >= lo && blk[t].mean < hi) { vals[cnt++] = blk[t].var; msum += blk[t].mean; }
        if (cnt < 8) continue;
        qsort(vals, cnt, sizeof(float), rf_cmp_float);
        double v = vals[(size_t)(0.2 * (double)(cnt - 1))] / 0.85;   /* chi2_63 20 % quantile */
        double m = msum / (double)cnt, w = (double)cnt;
        sw += w; sx += w * m; sy += w * v; sxx += w * m * m; sxy += w * m * v;
        bins++;
    }
    free(vals);
    free(blk);
    /* The green-pair estimate is the model, as in the core. On finely textured scenes
     * g1 - g2 also contains scene detail (the two greens are one pixel apart), which can
     * inflate it by orders of magnitude and push every kernel to the denoising end, so it
     * is kept within [1/4, 4] x the ISO prior. */
    if (bins >= 3) {
        double det = sw * sxx - sx * sx;
        if (det > 0) {
            double a = (sw * sxy - sx * sy) / det;
            double bb = (sy - a * sx) / sw;
            if (a > 0) {
                c->alpha = a < 0.25 * a_iso ? 0.25 * a_iso : (a > 4 * a_iso ? 4 * a_iso : a);
                c->beta = bb < 0.25 * b_iso ? 0.25 * b_iso : (bb > 4 * b_iso ? 4 * b_iso : bb);
                c->noise_estimated = 1;
            }
        }
    }
}

/* Analytic noise curves (replacing the Monte Carlo tables of v1.2.2). */
static inline void rf_noise_curves(const rf *c, float mu, int ch, float *sigma_t, float *d_t)
{
    float m = rf_clampf(mu, 0.0f, 1.0f);
    float var = (float)(c->alpha * m + c->beta);
    if (ch == 1) var *= 0.5f;          /* green guide = mean of two samples */
    float sd = sqrtf(var);
    *sigma_t = 0.9139f * sd;            /* E[std] of 9 samples, ddof 0 */
    *d_t = 0.7978846f * sqrtf(2.0f / 9.0f) * sd;
}

/* ------------------------------------------------------------- grey, pyramid */
typedef struct rf_grey_job { rf *c; unsigned n; float *dst; } rf_grey_job;

static void rf_grey_row(void *ctx, size_t gy)
{
    rf_grey_job *j = ctx;
    rf *c = j->c;
    float *d = j->dst + gy * (size_t)c->Wa;
    if (c->gstep == 2) {
        /* 2x2 quad decimation (IPOL HEAD default): grey px (gx, gy) centred at raw
         * (2 gx + 0.5, 2 gy + 0.5) */
        const int v = 2 * (int)gy;
        for (int gx = 0; gx < c->Wa; ++gx) {
            const int u = 2 * gx;
            d[gx] = 0.25f * (rf_val(c, j->n, u, v) + rf_val(c, j->n, u + 1, v) +
                             rf_val(c, j->n, u, v + 1) + rf_val(c, j->n, u + 1, v + 1));
        }
        return;
    }
    /* full-resolution grey: [1 2 1] x [1 2 1] / 16 on the mosaic. At every CFA phase this is
     * exactly (R + 2G + B) / 4 and its response is zero at the Nyquist frequency, so it plays
     * the role of the ideal FFT low-pass of v1.2.2 (Alg. 3) at a fraction of the cost.
     * Edges mirror by 2 so that the CFA phase is kept. */
    const int y = (int)gy, H = c->H, W = c->W;
    const int ym = y > 0 ? y - 1 : y + 1, yp = y < H - 1 ? y + 1 : y - 1;
    for (int x = 0; x < W; ++x) {
        const int xm = x > 0 ? x - 1 : x + 1, xp = x < W - 1 ? x + 1 : x - 1;
        const float r0 = rf_val(c, j->n, xm, ym) + 2.0f * rf_val(c, j->n, x, ym) + rf_val(c, j->n, xp, ym);
        const float r1 = rf_val(c, j->n, xm, y) + 2.0f * rf_val(c, j->n, x, y) + rf_val(c, j->n, xp, y);
        const float r2 = rf_val(c, j->n, xm, yp) + 2.0f * rf_val(c, j->n, x, yp) + rf_val(c, j->n, xp, yp);
        d[x] = (r0 + 2.0f * r1 + r2) * (1.0f / 16.0f);
    }
}

static float *rf_grey(rf *c, unsigned n)
{
    float *g = rf_alloc(c, sizeof(float) * (size_t)c->Wa * c->Ha);
    if (!g) return 0;
    rf_grey_job j = {c, n, g};
    rf_par_for((size_t)c->Ha, &j, rf_grey_row);
    return g;
}

typedef struct rf_ds_job {
    const float *src;
    float *tmp, *dst;
    int w, h, w2, h2, f, r;
    float k[64];
} rf_ds_job;

static void rf_ds_hrow(void *ctx, size_t y)
{
    rf_ds_job *j = ctx;
    const float *s = j->src + y * (size_t)j->w;
    float *t = j->tmp + y * (size_t)j->w2;
    for (int x2 = 0; x2 < j->w2; ++x2) {
        float acc = 0;
        for (int k = -j->r; k <= j->r; ++k)
            acc += j->k[k + j->r] * s[rf_clampi(x2 * j->f + k, 0, j->w - 1)];
        t[x2] = acc;
    }
}

static void rf_ds_vrow(void *ctx, size_t y2)
{
    rf_ds_job *j = ctx;
    float *d = j->dst + y2 * (size_t)j->w2;
    for (int x2 = 0; x2 < j->w2; ++x2) d[x2] = 0;
    for (int k = -j->r; k <= j->r; ++k) {
        const float wk = j->k[k + j->r];
        const float *t = j->tmp + (size_t)rf_clampi((int)y2 * j->f + k, 0, j->h - 1) * j->w2;
        for (int x2 = 0; x2 < j->w2; ++x2) d[x2] += wk * t[x2];
    }
}

/* cuda_downsample: Gaussian sigma = f/2, radius int(4 * f/2 + 0.5), then point subsample. */
static int rf_downsample(rf *c, const rf_level *src, int f, rf_level *dst)
{
    dst->w = src->w / f;
    dst->h = src->h / f;
    dst->img = 0;
    if (dst->w < 1 || dst->h < 1) return PS_ERR_ARGS;
    rf_ds_job j;
    j.src = src->img;
    j.w = src->w; j.h = src->h; j.w2 = dst->w; j.h2 = dst->h; j.f = f;
    const double sigma = 0.5 * f;
    j.r = (int)(4.0 * sigma + 0.5);
    if (j.r > 31) j.r = 31;
    double sum = 0;
    for (int k = -j.r; k <= j.r; ++k) sum += exp(-0.5 * k * k / (sigma * sigma));
    for (int k = -j.r; k <= j.r; ++k) j.k[k + j.r] = (float)(exp(-0.5 * k * k / (sigma * sigma)) / sum);
    j.tmp = rf_alloc(c, sizeof(float) * (size_t)src->h * dst->w);
    dst->img = rf_alloc(c, sizeof(float) * (size_t)dst->h * dst->w);
    if (!j.tmp || !dst->img) { rf_free(c, j.tmp); rf_free(c, dst->img); dst->img = 0; return PS_ERR_MEMORY; }
    j.dst = dst->img;
    rf_par_for((size_t)src->h, &j, rf_ds_hrow);
    rf_par_for((size_t)dst->h, &j, rf_ds_vrow);
    rf_free(c, j.tmp);
    return PS_OK;
}

/* pyr[0] = grey (owned by caller), pyr[1..levels-1] allocated here. */
static int rf_pyramid(rf *c, float *grey, rf_level *pyr)
{
    pyr[0].w = c->Wa; pyr[0].h = c->Ha; pyr[0].img = grey;
    for (int l = 1; l < c->levels; ++l) {
        int rc = rf_downsample(c, &pyr[l - 1], c->factors[l], &pyr[l]);
        if (rc) return rc;
    }
    return PS_OK;
}

static void rf_pyramid_free(rf *c, rf_level *pyr)
{
    for (int l = 1; l < c->levels; ++l) { rf_free(c, pyr[l].img); pyr[l].img = 0; }
}

/* --------------------------------------------------------------- block matching */
typedef struct rf_bm_job {
    rf *c;
    const rf_level *ref, *alt;
    int T, ntx, nty, radius, l2;
    float *flow;          /* ntx * nty * 2, grey px of this level */
    /* upsampling */
    const float *prev;
    int pntx, pnty, rep, up;
} rf_bm_job;

/* Distance between the reference tile at (px, py) and the alternate image displaced by
 * (sx, sy); INFINITY when any displaced pixel leaves the alternate image (v1.2.2 rule). */
static float rf_tile_dist(const rf_level *ref, const rf_level *alt, int px, int py, int T,
                          int sx, int sy, int l2)
{
    float acc = 0;
    for (int i = 0; i < T; ++i) {
        const int y = py + i;
        if (y >= ref->h) break;
        const int ny = y + sy;
        if (ny < 0 || ny >= alt->h) return INFINITY;
        const float *r = ref->img + (size_t)y * ref->w;
        const float *a = alt->img + (size_t)ny * alt->w;
        for (int jx = 0; jx < T; ++jx) {
            const int x = px + jx;
            if (x >= ref->w) break;
            const int nx = x + sx;
            if (nx < 0 || nx >= alt->w) return INFINITY;
            const float d = r[x] - a[nx];
            acc += l2 ? d * d : fabsf(d);
        }
    }
    return acc;
}

static void rf_bm_row(void *ctx, size_t ty)
{
    rf_bm_job *j = ctx;
    for (int tx = 0; tx < j->ntx; ++tx) {
        const int px = tx * j->T, py = (int)ty * j->T;
        float fx = 0, fy = 0;
        if (j->prev) {
            /* cuda_upsample_alignments: 3 candidates scored with L1 */
            int ptx = rf_clampi(tx / j->rep, 0, j->pntx - 1);
            int pty = rf_clampi((int)ty / j->rep, 0, j->pnty - 1);
            int xs = (2 * (tx % j->rep) + 1 > j->rep) ? 1 : -1;
            int ys = (2 * ((int)ty % j->rep) + 1 > j->rep) ? 1 : -1;
            const int cand[3][2] = {
                {ptx, pty},
                {ptx, rf_clampi(pty + ys, 0, j->pnty - 1)},
                {rf_clampi(ptx + xs, 0, j->pntx - 1), pty},
            };
            float best = INFINITY;
            for (int k = 0; k < 3; ++k) {
                const float *pf = j->prev + 2 * ((size_t)cand[k][1] * j->pntx + cand[k][0]);
                const float cx = pf[0] * (float)j->up, cy = pf[1] * (float)j->up;
                const float d = rf_tile_dist(j->ref, j->alt, px, py, j->T, (int)cx, (int)cy, 0);
                /* the first candidate is kept when every candidate leaves the image */
                if (k == 0 || d < best) { best = d; fx = cx; fy = cy; }
            }
        }
        /* local search */
        float best = INFINITY;
        int bsx = 0, bsy = 0;
        for (int sy = -j->radius; sy <= j->radius; ++sy)
            for (int sx = -j->radius; sx <= j->radius; ++sx) {
                float d = rf_tile_dist(j->ref, j->alt, px, py, j->T, (int)fx + sx, (int)fy + sy, j->l2);
                if (d < best) { best = d; bsx = sx; bsy = sy; }
            }
        float *o = j->flow + 2 * ((size_t)ty * j->ntx + tx);
        o[0] = fx + (float)bsx;
        o[1] = fy + (float)bsy;
    }
}

static int rf_tiles_x(const rf *c, const rf_level *lv, int l)
{
    return l == 0 ? (lv->w + c->tiles[0] - 1) / c->tiles[0] : lv->w / c->tiles[l];
}
static int rf_tiles_y(const rf *c, const rf_level *lv, int l)
{
    return l == 0 ? (lv->h + c->tiles[0] - 1) / c->tiles[0] : lv->h / c->tiles[l];
}

/* Coarse-to-fine block matching; returns the finest-level integer flow (grey px). */
static float *rf_block_matching(rf *c, const rf_level *alt)
{
    float *prev = 0;
    int pntx = 0, pnty = 0;
    for (int l = c->levels - 1; l >= 0; --l) {
        const rf_level *rl = &c->ref_pyr[l], *al = &alt[l];
        rf_bm_job j;
        memset(&j, 0, sizeof(j));
        j.c = c;
        j.ref = rl; j.alt = al;
        j.T = c->tiles[l];
        j.ntx = rf_tiles_x(c, rl, l);
        j.nty = rf_tiles_y(c, rl, l);
        j.radius = c->radii[l];
        j.l2 = c->l2[l];
        j.flow = rf_alloc(c, sizeof(float) * 2 * (size_t)j.ntx * j.nty);
        if (!j.flow) { rf_free(c, prev); return 0; }
        if (prev) {
            j.prev = prev;
            j.pntx = pntx; j.pnty = pnty;
            j.up = c->factors[l + 1];
            j.rep = j.up / (c->tiles[l] / c->tiles[l + 1]);
            if (j.rep < 1) j.rep = 1;
        }
        rf_par_for((size_t)j.nty, &j, rf_bm_row);
        rf_free(c, prev);
        prev = j.flow;
        pntx = j.ntx; pnty = j.nty;
    }
    return prev;
}

/* ------------------------------------------------------------------------- ICA */
typedef struct rf_grad_job { rf *c; const float *g; } rf_grad_job;

static void rf_grad_row(void *ctx, size_t y)
{
    rf_grad_job *j = ctx;
    rf *c = j->c;
    const int W = c->Wa, H = c->Ha;
    const float *g = j->g;
    const int ym = rf_clampi((int)y - 1, 0, H - 1), yp = rf_clampi((int)y + 1, 0, H - 1);
    const float sy = (yp - ym) ? 1.0f / (float)(yp - ym) : 0.0f;
    for (int x = 0; x < W; ++x) {
        const int xm = rf_clampi(x - 1, 0, W - 1), xp = rf_clampi(x + 1, 0, W - 1);
        const float sx = (xp - xm) ? 1.0f / (float)(xp - xm) : 0.0f;
        c->ref_gx[y * (size_t)W + x] = (g[y * (size_t)W + xp] - g[y * (size_t)W + xm]) * sx;
        c->ref_gy[y * (size_t)W + x] = (g[(size_t)yp * W + x] - g[(size_t)ym * W + x]) * sy;
    }
}

static void rf_hess_tile(void *ctx, size_t t)
{
    rf *c = ctx;
    const int tx = (int)(t % (size_t)c->ntx), ty = (int)(t / (size_t)c->ntx);
    double a = 0, b = 0, d = 0;
    for (int i = 0; i < c->Ts; ++i) {
        const int y = ty * c->Ts + i;
        if (y >= c->Ha) break;
        for (int k = 0; k < c->Ts; ++k) {
            const int x = tx * c->Ts + k;
            if (x >= c->Wa) break;
            const float gx = c->ref_gx[(size_t)y * c->Wa + x], gy = c->ref_gy[(size_t)y * c->Wa + x];
            a += gx * gx; b += gx * gy; d += gy * gy;
        }
    }
    c->hess[3 * t] = (float)a;
    c->hess[3 * t + 1] = (float)b;
    c->hess[3 * t + 2] = (float)d;
}

typedef struct rf_ica_job { rf *c; const float *img; float *flow; } rf_ica_job;

static void rf_ica_tile(void *ctx, size_t t)
{
    rf_ica_job *j = ctx;
    rf *c = j->c;
    const int tx = (int)(t % (size_t)c->ntx), ty = (int)(t / (size_t)c->ntx);
    const float *h = c->hess + 3 * t;
    const double det = (double)h[0] * h[2] - (double)h[1] * h[1];
    if (fabs(det) < 1e-10) return;
    const float *ref = c->ref_pyr[0].img;
    float vx = j->flow[2 * t], vy = j->flow[2 * t + 1];
    for (unsigned it = 0; it < c->ica_iter; ++it) {
        double bx = 0, by = 0;
        for (int i = 0; i < c->Ts; ++i) {
            const int y = ty * c->Ts + i;
            if (y >= c->Ha) break;
            for (int k = 0; k < c->Ts; ++k) {
                const int x = tx * c->Ts + k;
                if (x >= c->Wa) break;
                const float nx = (float)x + vx, ny = (float)y + vy;
                if (!(nx >= 0 && ny >= 0 && nx < (float)(c->Wa - 1) && ny < (float)(c->Ha - 1))) continue;
                const int fx = (int)nx, fy = (int)ny;
                const float ax = nx - (float)fx, ay = ny - (float)fy;
                const float *p0 = j->img + (size_t)fy * c->Wa + fx, *p1 = p0 + c->Wa;
                const float val = (p0[0] * (1 - ax) + p0[1] * ax) * (1 - ay) + (p1[0] * (1 - ax) + p1[1] * ax) * ay;
                const float gt = val - ref[(size_t)y * c->Wa + x];
                const size_t gi = (size_t)y * c->Wa + x;
                bx -= c->ref_gx[gi] * gt;
                by -= c->ref_gy[gi] * gt;
            }
        }
        double dx = (h[2] * bx - h[1] * by) / det;
        double dy = (h[0] * by - h[1] * bx) / det;
        if (!(dx == dx) || !(dy == dy)) break;
        if (dx > 1) dx = 1; else if (dx < -1) dx = -1;
        if (dy > 1) dy = 1; else if (dy < -1) dy = -1;
        vx += (float)dx;
        vy += (float)dy;
        if (fabs(dx) < 1e-4 && fabs(dy) < 1e-4) break;
    }
    j->flow[2 * t] = vx;
    j->flow[2 * t + 1] = vy;
}

/* --------------------------------------------------------- guide and local stats */
typedef struct rf_stats_job { rf *c; unsigned n; float *guide, *mean, *var; } rf_stats_job;

static void rf_guide_row(void *ctx, size_t gy)
{
    rf_stats_job *j = ctx;
    rf *c = j->c;
    const size_t plane = (size_t)c->Wg * c->Hg;
    const int v = 2 * (int)gy;
    for (int gx = 0; gx < c->Wg; ++gx) {
        const int u = 2 * gx;
        const size_t i = gy * (size_t)c->Wg + gx;
        j->guide[i] = rf_val(c, j->n, u, v);
        j->guide[plane + i] = 0.5f * (rf_val(c, j->n, u + 1, v) + rf_val(c, j->n, u, v + 1));
        j->guide[2 * plane + i] = rf_val(c, j->n, u + 1, v + 1);
    }
}

static void rf_stats_row(void *ctx, size_t gy)
{
    rf_stats_job *j = ctx;
    rf *c = j->c;
    const size_t plane = (size_t)c->Wg * c->Hg;
    for (int ch = 0; ch < 3; ++ch) {
        const float *g = j->guide + ch * plane;
        for (int gx = 0; gx < c->Wg; ++gx) {
            float s = 0, s2 = 0;
            for (int i = -1; i <= 1; ++i) {
                const float *row = g + (size_t)rf_clampi((int)gy + i, 0, c->Hg - 1) * c->Wg;
                for (int k = -1; k <= 1; ++k) {
                    const float v = row[rf_clampi(gx + k, 0, c->Wg - 1)];
                    s += v; s2 += v * v;
                }
            }
            const float m = s / 9.0f;
            const size_t o = ch * plane + gy * (size_t)c->Wg + gx;
            j->mean[o] = m;
            if (j->var) j->var[o] = s2 / 9.0f - m * m;
        }
    }
}

/* Local 3x3 means (and variances if var != 0) of the guide image of frame n. */
static int rf_local_stats(rf *c, unsigned n, float *mean, float *var)
{
    const size_t plane = (size_t)c->Wg * c->Hg;
    float *guide = rf_alloc(c, sizeof(float) * 3 * plane);
    if (!guide) return PS_ERR_MEMORY;
    rf_stats_job j = {c, n, guide, mean, var};
    rf_par_for((size_t)c->Hg, &j, rf_guide_row);
    rf_par_for((size_t)c->Hg, &j, rf_stats_row);
    rf_free(c, guide);
    return PS_OK;
}

/* Dodgson 3x3 interpolation of a quad-grid map (3 planes) at LR position (ly, lx). */
static inline void rf_dodgson3(const rf *c, const float *map, float ly, float lx, float out[3])
{
    const size_t plane = (size_t)c->Wg * c->Hg;
    const int cy = rf_round(ly), cx = rf_round(lx);
    float acc[3] = {0, 0, 0}, wacc = 0;
    for (int i = -1; i <= 1; ++i) {
        const int y = rf_clampi(cy + i, 0, c->Hg - 1);
        const float wy = rf_dodgson((float)y - ly);
        for (int k = -1; k <= 1; ++k) {
            const int x = rf_clampi(cx + k, 0, c->Wg - 1);
            const float w = wy * rf_dodgson((float)x - lx) + 1e-6f;
            const size_t o = (size_t)y * c->Wg + x;
            acc[0] += map[o] * w;
            acc[1] += map[plane + o] * w;
            acc[2] += map[2 * plane + o] * w;
            wacc += w;
        }
    }
    out[0] = acc[0] / wacc;
    out[1] = acc[1] / wacc;
    out[2] = acc[2] / wacc;
}

/* ------------------------------------------------------------------ robustness */
static inline int rf_tile_of(const rf *c, float raw, int nt)
{
    return rf_clampi((int)floorf(raw / (float)c->tile_raw), 0, nt - 1);
}

static void rf_compute_s(rf *c, unsigned n)
{
    for (int ty = 0; ty < c->nty; ++ty)
        for (int tx = 0; tx < c->ntx; ++tx) {
            float mnx = INFINITY, mny = INFINITY, mxx = -INFINITY, mxy = -INFINITY;
            for (int i = -1; i <= 1; ++i)
                for (int k = -1; k <= 1; ++k) {
                    const int y = ty + i, x = tx + k;
                    if (x < 0 || y < 0 || x >= c->ntx || y >= c->nty) continue;
                    const float fx = c->fx[n][(size_t)y * c->ntx + x], fy = c->fy[n][(size_t)y * c->ntx + x];
                    if (fx < mnx) mnx = fx;
                    if (fx > mxx) mxx = fx;
                    if (fy < mny) mny = fy;
                    if (fy > mxy) mxy = fy;
                }
            const float dx = mxx - mnx, dy = mxy - mny;
            c->S[n][(size_t)ty * c->ntx + tx] = (dx * dx + dy * dy > c->rob_mt * c->rob_mt) ? c->rob_s1 : c->rob_s2;
        }
}

typedef struct rf_rob_job {
    rf *c;
    unsigned n;
    const float *comp_mean;
    float *Rf, *tmp;
} rf_rob_job;

static void rf_rob_row(void *ctx, size_t yy)
{
    rf_rob_job *j = ctx;
    rf *c = j->c;
    const int y = (int)yy;
    const int ty = rf_tile_of(c, (float)y, c->nty);
    float *out = j->Rf + (size_t)y * c->W;
    const float ly = ((float)y + 0.5f) * 0.5f - 0.5f;
    for (int x = 0; x < c->W; ++x) {
        const int tx = rf_tile_of(c, (float)x, c->ntx);
        const size_t t = (size_t)ty * c->ntx + tx;
        const float fx = c->fx[j->n][t], fy = c->fy[j->n][t];
        const float wly = ((float)y + fy + 0.5f) * 0.5f - 0.5f;
        const float wlx = ((float)x + fx + 0.5f) * 0.5f - 0.5f;
        if (!(wly >= -0.5f && wlx >= -0.5f && wly < (float)c->Hg - 0.5f && wlx < (float)c->Wg - 0.5f)) {
            out[x] = 0.0f;
            continue;
        }
        const float lx = ((float)x + 0.5f) * 0.5f - 0.5f;
        float mr[3], vr[3], mc[3];
        rf_dodgson3(c, c->ref_mean, ly, lx, mr);
        rf_dodgson3(c, c->ref_var, ly, lx, vr);
        rf_dodgson3(c, j->comp_mean, wly, wlx, mc);
        float d2 = 0, s2 = 0;
        for (int ch = 0; ch < 3; ++ch) {
            float st, dt;
            rf_noise_curves(c, mr[ch], ch, &st, &dt);
            s2 += fmaxf(vr[ch], st * st);
            const float dp = fabsf(mr[ch] - mc[ch]);
            const float dp2 = dp * dp;
            const float den = dp2 + dt * dt;
            const float shrink = den > 0 ? dp2 / den : 0.0f;
            d2 += dp2 * shrink * shrink;
        }
        const float S = c->S[j->n][t];
        const float r = s2 > 0 ? S * expf(-d2 / s2) - c->rob_t : 0.0f;
        out[x] = rf_clampf(r, 0.0f, 1.0f);
    }
}

/* 5x5 local min, separable (horizontal into tmp, vertical into the u8 map). */
static void rf_min_h(void *ctx, size_t y)
{
    rf_rob_job *j = ctx;
    rf *c = j->c;
    const float *s = j->Rf + y * (size_t)c->W;
    float *d = j->tmp + y * (size_t)c->W;
    for (int x = 0; x < c->W; ++x) {
        float m = INFINITY;
        for (int k = -2; k <= 2; ++k) m = fminf(m, s[rf_clampi(x + k, 0, c->W - 1)]);
        d[x] = m;
    }
}

static void rf_min_v(void *ctx, size_t y)
{
    rf_rob_job *j = ctx;
    rf *c = j->c;
    uint8_t *d = c->R[j->n] + y * (size_t)c->W;
    for (int x = 0; x < c->W; ++x) {
        float m = INFINITY;
        for (int k = -2; k <= 2; ++k)
            m = fminf(m, j->tmp[(size_t)rf_clampi((int)y + k, 0, c->H - 1) * c->W + x]);
        d[x] = (uint8_t)rf_round(m * 255.0f);
    }
}

static int rf_robustness(rf *c, unsigned n)
{
    const size_t plane = (size_t)c->Wg * c->Hg, px = (size_t)c->W * c->H;
    rf_rob_job j;
    j.c = c;
    j.n = n;
    float *cm = rf_alloc(c, sizeof(float) * 3 * plane);
    j.Rf = rf_alloc(c, sizeof(float) * px);
    j.tmp = rf_alloc(c, sizeof(float) * px);
    c->S[n] = rf_alloc(c, sizeof(float) * (size_t)c->ntx * c->nty);
    c->R[n] = rf_alloc(c, px);
    if (!cm || !j.Rf || !j.tmp || !c->S[n] || !c->R[n]) {
        rf_free(c, cm); rf_free(c, j.Rf); rf_free(c, j.tmp);
        return PS_ERR_MEMORY;
    }
    uint32_t t0 = rf_ticks(c);
    int rc = rf_local_stats(c, n, cm, 0);
    rf_stage(c, PS_STAGE_NORMALIZE, t0);
    if (rc) { rf_free(c, cm); rf_free(c, j.Rf); rf_free(c, j.tmp); return rc; }
    t0 = rf_ticks(c);
    j.comp_mean = cm;
    rf_compute_s(c, n);
    rf_par_for((size_t)c->H, &j, rf_rob_row);
    rf_par_for((size_t)c->H, &j, rf_min_h);
    rf_par_for((size_t)c->H, &j, rf_min_v);
    rf_stage(c, PS_STAGE_ROBUST, t0);
    rf_free(c, cm);
    rf_free(c, j.Rf);
    rf_free(c, j.tmp);
    return PS_OK;
}

/* ---------------------------------------------------------------------- kernels */
typedef struct rf_kern_job {
    rf *c;
    unsigned n;
    int g0, grows;        /* GAT grey rows [g0, g0 + grows) */
    float *gat;
    rf_band_cov *bc;
    float inv_alpha2, alpha, k38;
} rf_kern_job;

static void rf_gat_row(void *ctx, size_t r)
{
    rf_kern_job *j = ctx;
    rf *c = j->c;
    const int gy = j->g0 + (int)r, v = 2 * gy;
    float *d = j->gat + r * (size_t)c->Wg;
    for (int gx = 0; gx < c->Wg; ++gx) {
        const int u = 2 * gx;
        float s = 0;
        for (int q = 0; q < 4; ++q) {
            const float val = rf_val(c, j->n, u + (q & 1), v + (q >> 1));
            const float vst = j->alpha * val + j->k38;
            s += j->inv_alpha2 * sqrtf(vst > 0 ? vst : 0.0f);
        }
        d[gx] = 0.25f * s;
    }
}

/* compute_k + covariance (kernels.py cuda_estimate_kernel). */
static void rf_kern_row(void *ctx, size_t r)
{
    rf_kern_job *j = ctx;
    rf *c = j->c;
    const int gy = j->bc->qy0 + (int)r;
    float *o = j->bc->c + r * (size_t)c->Wg * 3;
    for (int gx = 0; gx < c->Wg; ++gx) {
        float a = 0, b = 0, d = 0;
        for (int i = 0; i < 2; ++i) {
            const int cy = gy - 1 + i;
            if (cy < 0 || cy >= c->Hg - 1) continue;
            const float *g0 = j->gat + (size_t)(cy - j->g0) * c->Wg, *g1 = g0 + c->Wg;
            for (int k = 0; k < 2; ++k) {
                const int cx = gx - 1 + k;
                if (cx < 0 || cx >= c->Wg - 1) continue;
                const float gxv = 0.25f * (g0[cx + 1] - g0[cx] + g1[cx + 1] - g1[cx]);
                const float gyv = 0.25f * (g1[cx] - g0[cx] + g1[cx + 1] - g0[cx + 1]);
                a += gxv * gxv; b += gxv * gyv; d += gyv * gyv;
            }
        }
        /* closed-form eigen decomposition of [[a b][b d]] */
        const float tr = a + d, hd = 0.5f * (a - d);
        const float disc = sqrtf(hd * hd + b * b);
        const float l1 = 0.5f * tr + disc, l2 = 0.5f * tr - disc;
        float e1x, e1y;
        if (b != 0.0f) {
            e1x = l1 - d; e1y = b;
            const float nn = sqrtf(e1x * e1x + e1y * e1y);
            e1x /= nn; e1y /= nn;
        } else if (a >= d) { e1x = 1; e1y = 0; }
        else { e1x = 0; e1y = 1; }
        const float e2x = -e1y, e2y = e1x;
        float A = 1.0f;
        if (l1 + l2 > 0.0f) A = 1.0f + sqrtf(fmaxf(l1 - l2, 0.0f) / (l1 + l2));
        const float D = rf_clampf(1.0f - sqrtf(fmaxf(l1, 0.0f)) / c->d_tr + c->d_th, 0.0f, 1.0f);
        float f1 = 1.0f, f2 = 1.0f;
        if (A > 1.95f) { f1 = 1.0f / c->k_shrink; f2 = c->k_stretch; }
        const float k1 = c->k_detail * ((1 - D) * f1 + D * c->k_denoise);
        const float k2 = c->k_detail * ((1 - D) * f2 + D * c->k_denoise);
        const float k1s = k1 * k1, k2s = k2 * k2;
        o[3 * gx] = k1s * e1x * e1x + k2s * e2x * e2x;
        o[3 * gx + 1] = k1s * e1x * e1y + k2s * e2x * e2y;
        o[3 * gx + 2] = k1s * e1y * e1y + k2s * e2y * e2y;
    }
}

/* Covariances of frame n for quad rows [qy0, qy1] into bc (allocated here). */
static int rf_band_kernels(rf *c, unsigned n, int qy0, int qy1, rf_band_cov *bc)
{
    qy0 = rf_clampi(qy0, 0, c->Hg - 1);
    qy1 = rf_clampi(qy1, qy0, c->Hg - 1);
    bc->qy0 = qy0;
    bc->rows = qy1 - qy0 + 1;
    bc->c = rf_alloc(c, sizeof(float) * 3 * (size_t)c->Wg * bc->rows);
    rf_kern_job j;
    j.c = c;
    j.n = n;
    j.g0 = qy0 > 0 ? qy0 - 1 : 0;
    const int g1 = qy1 + 1 < c->Hg ? qy1 + 1 : c->Hg - 1;
    j.grows = g1 - j.g0 + 1;
    j.gat = rf_alloc(c, sizeof(float) * (size_t)c->Wg * j.grows);
    j.bc = bc;
    j.alpha = (float)c->alpha;
    j.inv_alpha2 = (float)(2.0 / c->alpha);
    j.k38 = (float)(3.0 / 8.0 * c->alpha * c->alpha + c->beta);
    if (!bc->c || !j.gat) { rf_free(c, bc->c); bc->c = 0; rf_free(c, j.gat); return PS_ERR_MEMORY; }
    rf_par_for((size_t)j.grows, &j, rf_gat_row);
    rf_par_for((size_t)bc->rows, &j, rf_kern_row);
    rf_free(c, j.gat);
    return PS_OK;
}

/* Bilinear covariance at grey position (gpy, gpx) from a band buffer, then 2x2 inverse
 * (linalg.interpolate_cov + invert_2x2). */
static inline void rf_cov_inv(const rf *c, const rf_band_cov *bc, float px, float py, float mult,
                              float *i00, float *i01, float *i11)
{
    const float gpx = (px - 0.5f) * 0.5f, gpy = (py - 0.5f) * 0.5f;
    int fx = (int)floorf(gpx), fy = (int)floorf(gpy);
    float ax = gpx - (float)fx, ay = gpy - (float)fy;
    if (fx < 0) { fx = 0; ax = 0; }
    if (fy < 0) { fy = 0; ay = 0; }
    if (fx > c->Wg - 1) { fx = c->Wg - 1; ax = 0; }
    if (fy > c->Hg - 1) { fy = c->Hg - 1; ay = 0; }
    const int cx = fx + 1 < c->Wg ? fx + 1 : c->Wg - 1;
    const int cy = fy + 1 < c->Hg ? fy + 1 : c->Hg - 1;
    const int r0 = rf_clampi(fy - bc->qy0, 0, bc->rows - 1), r1 = rf_clampi(cy - bc->qy0, 0, bc->rows - 1);
    const float *p00 = bc->c + 3 * ((size_t)r0 * c->Wg + fx), *p01 = bc->c + 3 * ((size_t)r0 * c->Wg + cx);
    const float *p10 = bc->c + 3 * ((size_t)r1 * c->Wg + fx), *p11 = bc->c + 3 * ((size_t)r1 * c->Wg + cx);
    const float w00 = (1 - ax) * (1 - ay), w01 = ax * (1 - ay), w10 = (1 - ax) * ay, w11 = ax * ay;
    const float a = (w00 * p00[0] + w01 * p01[0] + w10 * p10[0] + w11 * p11[0]) * mult;
    const float b = (w00 * p00[1] + w01 * p01[1] + w10 * p10[1] + w11 * p11[1]) * mult;
    const float d = (w00 * p00[2] + w01 * p01[2] + w10 * p10[2] + w11 * p11[2]) * mult;
    const float det = a * d - b * b;
    if (fabsf(det) > 1e-10f) {
        const float id = 1.0f / det;
        *i00 = d * id; *i01 = -b * id; *i11 = a * id;
    } else {
        *i00 = 1; *i01 = 0; *i11 = 1;
    }
}

/* ------------------------------------------------------------------- accumulate */
typedef struct rf_acc_job {
    rf *c;
    int i0;               /* first output row of the band                        */
    rf_band_cov *bc;      /* per frame                                           */
    float *nd;            /* band rows * OW * 7: num[3], den[3], accumulated R    */
    uint16_t *out;        /* band rows * OW * 3                                  */
    uint8_t *mask;        /* band rows * OW, may be 0                            */
} rf_acc_job;

static void rf_acc_row(void *ctx, size_t r)
{
    rf_acc_job *j = ctx;
    rf *c = j->c;
    const int i = j->i0 + (int)r, OW = c->OW;
    float *num = j->nd + r * 7 * (size_t)OW;
    float *den = num + 3 * (size_t)OW, *accr = num + 6 * (size_t)OW;
    memset(num, 0, sizeof(float) * 7 * (size_t)OW);
    const float inv_s = 1.0f / (float)c->scale;
    const float qy = (float)c->my + (float)i * inv_s;
    const int ty = rf_tile_of(c, qy, c->nty);
    const int ry = rf_clampi(rf_round(qy), 0, c->H - 1);

    /* non-reference frames (merge.accumulate) */
    for (unsigned n = 0; n < c->N; ++n) {
        if (n == c->ref) continue;
        const rf_band_cov *bc = &j->bc[n];
        const float *fxs = c->fx[n] + (size_t)ty * c->ntx, *fys = c->fy[n] + (size_t)ty * c->ntx;
        const uint8_t *Rrow = c->R[n] ? c->R[n] + (size_t)ry * c->W : 0;
        for (int jx = 0; jx < OW; ++jx) {
            const float qx = (float)c->mx + (float)jx * inv_s;
            const int tx = rf_tile_of(c, qx, c->ntx);
            float rr = 1.0f;
            if (Rrow) {
                rr = (float)Rrow[rf_clampi(rf_round(qx), 0, c->W - 1)] * (1.0f / 255.0f);
                accr[jx] += rr;
                if (rr <= 0.0f) continue;
            }
            const float px = qx + fxs[tx], py = qy + fys[tx];
            if (!(px >= 0 && py >= 0 && px < (float)c->W && py < (float)c->H)) continue;
            float i00, i01, i11;
            rf_cov_inv(c, bc, px, py, 1.0f, &i00, &i01, &i11);
            const int cx = rf_round(px), cy = rf_round(py);
            float *nm = num + 3 * (size_t)jx, *dn = den + 3 * (size_t)jx;
            for (int a = -1; a <= 1; ++a) {
                const int v = cy + a;
                if (v < 0 || v >= c->H) continue;
                const float dy = (float)v - py;
                for (int b2 = -1; b2 <= 1; ++b2) {
                    const int u = cx + b2;
                    if (u < 0 || u >= c->W) continue;
                    const float dx = (float)u - px;
                    float q = i00 * dx * dx + 2.0f * i01 * dx * dy + i11 * dy * dy;
                    if (q < 0) q = 0;
                    const float w = expf(-0.5f * q) * rr;
                    const int ch = rf_channel(u, v);
                    nm[ch] += rf_val(c, n, u, v) * w;
                    dn[ch] += w;
                }
            }
        }
    }

    /* reference last (merge.accumulate_ref with the accumulated-robustness fallback) */
    const rf_band_cov *bc = &j->bc[c->ref];
    for (int jx = 0; jx < OW; ++jx) {
        const float qx = (float)c->mx + (float)jx * inv_s;
        int rad = 1;
        float mult = 1.0f;
        float *nm = num + 3 * (size_t)jx, *dn = den + 3 * (size_t)jx;
        if (c->robustness && accr[jx] <= c->acc_threshold) {
            rad = 2;
            mult = 8.0f;
            nm[0] = nm[1] = nm[2] = 0;
            dn[0] = dn[1] = dn[2] = 0;
        }
        float i00, i01, i11;
        rf_cov_inv(c, bc, qx, qy, mult, &i00, &i01, &i11);
        const int cx = rf_round(qx), cy = rf_round(qy);
        for (int a = -rad; a <= rad; ++a) {
            const int v = cy + a;
            if (v < 0 || v >= c->H) continue;
            const float dy = (float)v - qy;
            for (int b2 = -rad; b2 <= rad; ++b2) {
                const int u = cx + b2;
                if (u < 0 || u >= c->W) continue;
                const float dx = (float)u - qx;
                float q = i00 * dx * dx + 2.0f * i01 * dx * dy + i11 * dy * dy;
                if (q < 0) q = 0;
                const float w = expf(-0.5f * q);
                const int ch = rf_channel(u, v);
                nm[ch] += rf_val(c, c->ref, u, v) * w;
                dn[ch] += w;
            }
        }
    }
}

/* num/den -> ps_sink contract (utils.divide), coverage mask. */
static void rf_norm_row(void *ctx, size_t r)
{
    rf_acc_job *j = ctx;
    rf *c = j->c;
    const int i = j->i0 + (int)r, OW = c->OW;
    const float *num = j->nd + r * 7 * (size_t)OW;
    const float *den = num + 3 * (size_t)OW, *accr = num + 6 * (size_t)OW;
    const float inv_s = 1.0f / (float)c->scale;
    const float qy = (float)c->my + (float)i * inv_s;
    uint16_t *o = j->out + r * (size_t)OW * 3;
    for (int jx = 0; jx < OW; ++jx) {
        const float qx = (float)c->mx + (float)jx * inv_s;
        const int cx = rf_round(qx), cy = rf_round(qy);
        for (int ch = 0; ch < 3; ++ch) {
            float val;
            const float dn = den[3 * (size_t)jx + ch];
            if (dn > 1e-20f) val = num[3 * (size_t)jx + ch] / dn;
            else {
                /* a vanishing denominator (possible only with extremely thin anisotropic
                 * kernels) falls back to a sigma = 1 px isotropic reference estimate */
                float sn = 0, sd = 0;
                for (int a = -2; a <= 2; ++a)
                    for (int b2 = -2; b2 <= 2; ++b2) {
                        const int v = cy + a, u = cx + b2;
                        if (u < 0 || v < 0 || u >= c->W || v >= c->H || rf_channel(u, v) != ch) continue;
                        const float dx = (float)u - qx, dy = (float)v - qy;
                        const float w = expf(-0.5f * (dx * dx + dy * dy));
                        sn += rf_val(c, c->ref, u, v) * w;
                        sd += w;
                    }
                val = sd > 0 ? sn / sd : 0.0f;
            }
            float s16 = val * 65535.0f;
            if (!(s16 > 0)) s16 = 0;
            if (s16 > 65535.0f) s16 = 65535.0f;
            o[3 * jx + ch] = (uint16_t)(s16 + 0.5f);
        }
        if (j->mask) {
            float m = c->N > 1 ? accr[jx] / (float)(c->N - 1) : 0.0f;
            if (!c->robustness) m = 1.0f;
            j->mask[r * (size_t)OW + jx] = (uint8_t)rf_round(rf_clampf(m, 0, 1) * 255.0f);
        }
    }
}

/* --------------------------------------------------------------------- driver */
/* Grey method for alignment. Default: full-resolution binomial grey (see rf_grey_row).
 * Z7PS_REF_GREY=decimate selects the IPOL HEAD 2x2 quad decimation (half resolution);
 * reference_params (modes.h, shared contract) has no field for it. */
static int rf_grey_decimate(void)
{
    const char *e = getenv("Z7PS_REF_GREY");
    return e && strcmp(e, "decimate") == 0;
}

static void rf_params_from_snr(rf *c, const reference_params *rp)
{
    double snr = c->snr;
    if (snr < 6) snr = 6;
    if (snr > 30) snr = 30;
    const double x = (30.0 - snr) / 24.0;
    int Ts = snr <= 14 ? 64 : (snr <= 22 ? 32 : 16);
    if (Ts > 32) Ts = 32;                  /* v1.2.2 forces 64 down to 32 */
    if (rp && rp->tile) Ts = (int)rp->tile;
    if (Ts < 4) Ts = 4;
    c->Ts = Ts;
    c->k_detail = (float)(0.25 + 0.08 * x);
    c->k_denoise = (float)(3.0 + 2.0 * x);
    c->d_th = (float)(0.71 + 0.10 * x);
    c->d_tr = (float)(1.0 + 0.24 * x);
    c->k_stretch = 4.0f;
    c->k_shrink = 2.0f;
    c->rob_t = 0.12f;
    c->rob_s1 = 2.0f;
    c->rob_s2 = 12.0f;
    c->rob_mt = 0.8f;
    /* pyramid, fine to coarse */
    const int f[RF_MAX_LEVELS] = {1, 2, 4, 4};
    const int t[RF_MAX_LEVELS] = {Ts, Ts, Ts, Ts / 2 > 1 ? Ts / 2 : 1};
    const int r[RF_MAX_LEVELS] = {1, 4, 4, 4};
    const int l2[RF_MAX_LEVELS] = {0, 1, 1, 1};
    int levels = RF_MAX_LEVELS, w = c->Wa, h = c->Ha;
    for (int l = 0; l < RF_MAX_LEVELS; ++l) {
        if (l) { w /= f[l]; h /= f[l]; }
        if (w / t[l] < 1 || h / t[l] < 1) { levels = l; break; }
    }
    if (levels < 1) levels = 1;
    c->levels = levels;
    for (int l = 0; l < RF_MAX_LEVELS; ++l) {
        c->factors[l] = f[l]; c->tiles[l] = t[l]; c->radii[l] = r[l]; c->l2[l] = l2[l];
    }
    c->ica_iter = rp && rp->ica_iterations ? rp->ica_iterations : 3;
}

static void rf_cleanup(rf *c)
{
    for (unsigned n = 0; n < PS_MAX_FRAMES; ++n) {
        rf_free(c, c->raw[n]); c->raw[n] = 0;
        rf_free(c, c->fx[n]); c->fx[n] = 0;
        rf_free(c, c->fy[n]); c->fy[n] = 0;
        rf_free(c, c->S[n]); c->S[n] = 0;
        rf_free(c, c->R[n]); c->R[n] = 0;
    }
    rf_pyramid_free(c, c->ref_pyr);
    rf_free(c, c->ref_pyr[0].img); c->ref_pyr[0].img = 0;
    rf_free(c, c->ref_gx); c->ref_gx = 0;
    rf_free(c, c->ref_gy); c->ref_gy = 0;
    rf_free(c, c->hess); c->hess = 0;
    rf_free(c, c->ref_mean); c->ref_mean = 0;
    rf_free(c, c->ref_var); c->ref_var = 0;
}

/* Bilinear interpolation of a tile flow map at raw region position (x, y), tile centres
 * at tile_raw * (t + 0.5). */
static float rf_flow_at(const rf *c, const float *f, float x, float y)
{
    float gx = x / (float)c->tile_raw - 0.5f, gy = y / (float)c->tile_raw - 0.5f;
    gx = rf_clampf(gx, 0, (float)(c->ntx - 1));
    gy = rf_clampf(gy, 0, (float)(c->nty - 1));
    const int x0 = (int)gx, y0 = (int)gy;
    const int x1 = x0 + 1 < c->ntx ? x0 + 1 : x0, y1 = y0 + 1 < c->nty ? y0 + 1 : y0;
    const float ax = gx - (float)x0, ay = gy - (float)y0;
    return (f[(size_t)y0 * c->ntx + x0] * (1 - ax) + f[(size_t)y0 * c->ntx + x1] * ax) * (1 - ay) +
           (f[(size_t)y1 * c->ntx + x0] * (1 - ax) + f[(size_t)y1 * c->ntx + x1] * ax) * ay;
}

int reference_merge(burst *b, const reference_params *rp, ps_sink sink, ps_hal hal,
                    ps_profile *profile, int32_t *measured_dx_q8, int32_t *measured_dy_q8)
{
    if (!b || !sink.emit_rows || b->frames < 2 || b->frames > PS_MAX_FRAMES) return PS_ERR_ARGS;
    const unsigned scale = rp && rp->scale ? rp->scale : 1;
    if (scale != 1 && scale != 2) return PS_ERR_ARGS;

    rf *c = calloc(1, sizeof(rf));
    if (!c) return PS_ERR_MEMORY;
    if (profile) memset(profile, 0, sizeof(*profile));
    c->b = b;
    c->src = burst_source(b);
    c->hal = hal;
    c->prof = profile;
    c->N = b->frames;
    c->ref = 0;
    c->scale = scale;
    c->robustness = rp ? rp->robustness != 0 : 1;

    const ps_frame_info *in = &b->info[0];
    c->raw_w = (int)in->raw_width;
    c->raw_h = (int)in->raw_height;
    c->aw = (int)in->width;
    c->ah = (int)in->height;
    int rc = PS_OK;
    if (!c->src.read_rows || c->aw < 64 || c->ah < 64 || in->left + in->width > in->raw_width ||
        in->top + in->height > in->raw_height) {
        rc = PS_ERR_ARGS;
        goto done;
    }
    for (unsigned n = 1; n < c->N; ++n) {
        const ps_frame_info *f = &b->info[n];
        if (f->raw_width != in->raw_width || f->raw_height != in->raw_height || f->left != in->left ||
            f->top != in->top || f->width != in->width || f->height != in->height) {
            rc = PS_ERR_ARGS;
            goto done;
        }
    }
    /* region = active + margin, origin even so the CFA phase is the raw one */
    {
        int x0 = (int)in->left - RF_MARGIN, y0 = (int)in->top - RF_MARGIN;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        x0 &= ~1; y0 &= ~1;
        int x1 = (int)(in->left + in->width) + RF_MARGIN, y1 = (int)(in->top + in->height) + RF_MARGIN;
        if (x1 > c->raw_w) x1 = c->raw_w;
        if (y1 > c->raw_h) y1 = c->raw_h;
        if ((x1 - x0) & 1) x1--;
        if ((y1 - y0) & 1) y1--;
        c->x0 = x0; c->y0 = y0; c->W = x1 - x0; c->H = y1 - y0;
        c->mx = (int)in->left - x0; c->my = (int)in->top - y0;
        c->Wg = c->W / 2; c->Hg = c->H / 2;
        c->gstep = rf_grey_decimate() ? 2 : 1;
        c->Wa = c->W / c->gstep; c->Ha = c->H / c->gstep;
        c->OW = c->aw * (int)scale;
        c->OH = c->ah * (int)scale;
    }
    for (unsigned n = 0; n < c->N; ++n) {
        const ps_frame_info *f = &b->info[n];
        for (int s = 0; s < 4; ++s) {
            double range = (double)f->white - (double)f->black[s];
            if (range < 1) range = 1;
            c->black[n][s] = (float)f->black[s];
            c->inv[n][s] = (float)(1.0 / range);
        }
    }

    /* ---- READ */
    {
        uint32_t t0 = rf_ticks(c);
        for (unsigned n = 0; n < c->N; ++n) {
            c->raw[n] = rf_alloc(c, sizeof(uint16_t) * (size_t)c->W * c->H);
            if (!c->raw[n]) { rc = PS_ERR_MEMORY; goto done; }
        }
        rf_read_job rj;
        memset(&rj, 0, sizeof(rj));
        rj.c = c;
        rf_par_for(c->N, &rj, rf_read_frame);
        rf_stage(c, PS_STAGE_READ, t0);
        if (profile)
            for (unsigned n = 0; n < c->N; ++n) {
                profile->rows_read += rj.rows_read[n];
                profile->bytes_read_pixels += rj.rows_read[n] * (uint64_t)c->raw_w * 2u;
                profile->read_calls += rj.calls[n];
            }
        if (rj.err) { rc = rj.err; goto done; }
    }
    rf_progress(c, 50);
    if (rf_cancelled(c)) { rc = PS_ERR_CANCELLED; goto done; }

    /* ---- NORMALIZE: noise model, SNR, parameters, reference grey/guide */
    {
        uint32_t t0 = rf_ticks(c);
        rf_estimate_noise(c);
        double sum = 0;
        for (int v = 0; v < c->H; ++v) {
            double rs = 0;
            for (int u = 0; u < c->W; ++u) rs += rf_val(c, c->ref, u, v);
            sum += rs;
        }
        const double mu = sum / ((double)c->W * c->H);
        const double sd = 0.9139 * sqrt(c->alpha * (mu > 0 ? mu : 0) + c->beta);
        c->snr = sd > 0 ? mu / sd : 30.0;
        rf_params_from_snr(c, rp);
        c->acc_threshold = 8.0f * (float)(c->N - 1) / 19.0f;
        c->tile_raw = c->gstep * c->Ts;
        c->ntx = (c->Wa + c->Ts - 1) / c->Ts;
        c->nty = (c->Ha + c->Ts - 1) / c->Ts;

        c->ref_pyr[0].img = rf_grey(c, c->ref);
        const size_t plane = (size_t)c->Wg * c->Hg;
        if (c->robustness) {
            c->ref_mean = rf_alloc(c, sizeof(float) * 3 * plane);
            c->ref_var = rf_alloc(c, sizeof(float) * 3 * plane);
            if (!c->ref_mean || !c->ref_var) { rc = PS_ERR_MEMORY; goto done; }
            rc = rf_local_stats(c, c->ref, c->ref_mean, c->ref_var);
            if (rc) goto done;
        }
        rf_stage(c, PS_STAGE_NORMALIZE, t0);
        if (!c->ref_pyr[0].img) { rc = PS_ERR_MEMORY; goto done; }
    }

    /* ---- ESTIMATE (reference side): pyramid, gradients, Hessians */
    {
        uint32_t t0 = rf_ticks(c);
        rc = rf_pyramid(c, c->ref_pyr[0].img, c->ref_pyr);
        if (rc) goto done;
        const size_t plane = (size_t)c->Wa * c->Ha;
        c->ref_gx = rf_alloc(c, sizeof(float) * plane);
        c->ref_gy = rf_alloc(c, sizeof(float) * plane);
        c->hess = rf_alloc(c, sizeof(float) * 3 * (size_t)c->ntx * c->nty);
        if (!c->ref_gx || !c->ref_gy || !c->hess) { rc = PS_ERR_MEMORY; goto done; }
        rf_grad_job gj = {c, c->ref_pyr[0].img};
        rf_par_for((size_t)c->Ha, &gj, rf_grad_row);
        rf_par_for((size_t)c->ntx * c->nty, c, rf_hess_tile);
        rf_stage(c, PS_STAGE_ESTIMATE, t0);
    }

    /* ---- per non-reference frame: alignment and robustness */
    for (unsigned n = 0; n < c->N; ++n) {
        const size_t nt = (size_t)c->ntx * c->nty;
        c->fx[n] = rf_calloc(c, sizeof(float) * nt);
        c->fy[n] = rf_calloc(c, sizeof(float) * nt);
        if (!c->fx[n] || !c->fy[n]) { rc = PS_ERR_MEMORY; goto done; }
        if (n == c->ref) continue;

        uint32_t t0 = rf_ticks(c);
        float *grey = rf_grey(c, n);
        rf_stage(c, PS_STAGE_NORMALIZE, t0);
        if (!grey) { rc = PS_ERR_MEMORY; goto done; }
        t0 = rf_ticks(c);
        rf_level pyr[RF_MAX_LEVELS];
        memset(pyr, 0, sizeof(pyr));
        rc = rf_pyramid(c, grey, pyr);
        float *flow = rc ? 0 : rf_block_matching(c, pyr);
        rf_pyramid_free(c, pyr);
        if (!flow) { rf_free(c, grey); if (!rc) rc = PS_ERR_MEMORY; goto done; }
        rf_ica_job ij = {c, grey, flow};
        rf_par_for(nt, &ij, rf_ica_tile);
        for (size_t t = 0; t < nt; ++t) {
            c->fx[n][t] = (float)c->gstep * flow[2 * t];
            c->fy[n][t] = (float)c->gstep * flow[2 * t + 1];
        }
        rf_free(c, flow);
        rf_free(c, grey);
        rf_stage(c, PS_STAGE_ESTIMATE, t0);

        if (c->robustness) {
            rc = rf_robustness(c, n);
            if (rc) goto done;
        }
        rf_progress(c, 50 + 450 * (n + 1) / c->N);
        if (rf_cancelled(c)) { rc = PS_ERR_CANCELLED; goto done; }
    }

    /* measured displacement at the centre of the active area (core convention, Q8) */
    for (unsigned n = 0; n < c->N; ++n) {
        const float cx = (float)c->mx + 0.5f * (float)c->aw, cy = (float)c->my + 0.5f * (float)c->ah;
        const float dx = n == c->ref ? 0.0f : rf_flow_at(c, c->fx[n], cx, cy);
        const float dy = n == c->ref ? 0.0f : rf_flow_at(c, c->fy[n], cx, cy);
        if (measured_dx_q8) measured_dx_q8[n] = (int32_t)lrintf(dx * 256.0f);
        if (measured_dy_q8) measured_dy_q8[n] = (int32_t)lrintf(dy * 256.0f);
    }

    /* free reference-only alignment data before the merge */
    rf_pyramid_free(c, c->ref_pyr);
    rf_free(c, c->ref_pyr[0].img); c->ref_pyr[0].img = 0;
    rf_free(c, c->ref_gx); c->ref_gx = 0;
    rf_free(c, c->ref_gy); c->ref_gy = 0;
    rf_free(c, c->hess); c->hess = 0;
    rf_free(c, c->ref_mean); c->ref_mean = 0;
    rf_free(c, c->ref_var); c->ref_var = 0;

    /* ---- band loop: KERNEL, ACCUMULATE (+ NORMALIZE_OUT inside), WRITE */
    {
        const int band = RF_BAND_ROWS;
        uint16_t *out = rf_alloc(c, sizeof(uint16_t) * 3 * (size_t)c->OW * band);
        uint8_t *mask = sink.emit_mask ? rf_alloc(c, (size_t)c->OW * band) : 0;
        float *nd = rf_alloc(c, sizeof(float) * 7 * (size_t)c->OW * band);
        rf_band_cov bc[PS_MAX_FRAMES];
        memset(bc, 0, sizeof(bc));
        if (!out || !nd || (sink.emit_mask && !mask)) {
            rf_free(c, out); rf_free(c, mask); rf_free(c, nd);
            rc = PS_ERR_MEMORY;
            goto done;
        }
        const float inv_s = 1.0f / (float)scale;
        for (int i0 = 0; i0 < c->OH && !rc; i0 += band) {
            const int rows = c->OH - i0 < band ? c->OH - i0 : band;
            const float qy0 = (float)c->my + (float)i0 * inv_s;
            const float qy1 = (float)c->my + (float)(i0 + rows - 1) * inv_s;
            const int ty0 = rf_tile_of(c, qy0, c->nty), ty1 = rf_tile_of(c, qy1, c->nty);
            uint32_t t0 = rf_ticks(c);
            for (unsigned n = 0; n < c->N && !rc; ++n) {
                float mn = 0, mxv = 0;
                if (n != c->ref) {
                    mn = INFINITY; mxv = -INFINITY;
                    for (int ty = ty0; ty <= ty1; ++ty)
                        for (int tx = 0; tx < c->ntx; ++tx) {
                            const float f = c->fy[n][(size_t)ty * c->ntx + tx];
                            if (f < mn) mn = f;
                            if (f > mxv) mxv = f;
                        }
                }
                float py0 = rf_clampf(qy0 + mn - 2.0f, 0, (float)(c->H - 1));
                float py1 = rf_clampf(qy1 + mxv + 2.0f, 0, (float)(c->H - 1));
                const int g0 = (int)floorf((py0 - 0.5f) * 0.5f);
                const int g1 = (int)floorf((py1 - 0.5f) * 0.5f) + 1;
                rc = rf_band_kernels(c, n, g0, g1, &bc[n]);
            }
            rf_stage(c, PS_STAGE_KERNEL, t0);
            if (rc) { for (unsigned n = 0; n < c->N; ++n) { rf_free(c, bc[n].c); bc[n].c = 0; } break; }

            t0 = rf_ticks(c);
            memset(nd, 0, sizeof(float) * 7 * (size_t)c->OW * rows);
            rf_acc_job aj = {c, i0, bc, nd, out, mask};
            rf_par_for((size_t)rows, &aj, rf_acc_row);
            rf_stage(c, PS_STAGE_ACCUMULATE, t0);
            for (unsigned n = 0; n < c->N; ++n) { rf_free(c, bc[n].c); bc[n].c = 0; }
            t0 = rf_ticks(c);
            rf_par_for((size_t)rows, &aj, rf_norm_row);
            rf_stage(c, PS_STAGE_NORMALIZE_OUT, t0);

            t0 = rf_ticks(c);
            if (sink.emit_rows(sink.ctx, (uint32_t)i0, (uint32_t)rows, out)) rc = PS_ERR_WRITE;
            if (!rc && mask && sink.emit_mask(sink.ctx, (uint32_t)i0, (uint32_t)rows, mask)) rc = PS_ERR_WRITE;
            rf_stage(c, PS_STAGE_WRITE, t0);
            if (profile) {
                profile->bytes_written += (uint64_t)rows * c->OW * 3 * sizeof(uint16_t);
                profile->write_calls++;
            }
            rf_progress(c, 500 + (unsigned)(500.0 * (i0 + rows) / c->OH));
            if (!rc && rf_cancelled(c)) rc = PS_ERR_CANCELLED;
        }
        rf_free(c, out);
        rf_free(c, mask);
        rf_free(c, nd);
    }

done:
    rf_cleanup(c);
    if (profile) {
        profile->arena_peak = c->heap_peak;
        profile->arena_allocations = c->allocations;
    }
    free(c);
    return rc;
}
