/* SPDX-License-Identifier: MIT */
/*
 * test_core_merge: pass 2 (ps_merge) on synthetic bursts with exact displacement fields.
 *
 * - Scene: analytic, band-limited-ish (zone plate, Siemens star, slanted square, colour disc,
 *   colour gratings, smooth blobs) on a smooth background, box-filtered over the 1 px pixel
 *   aperture (4x4 supersampling) on a 0.5 px grid, so every pixel-shift sample position and
 *   every output position (scale 1 and 2) falls exactly on the grid.
 * - Frames: Bayer RGGB sampling at the nominal pixel-shift displacements (core convention
 *   q_n = q + d_n), Poisson-Gaussian noise var = alpha*x + beta, black 1008, white 16383.
 * - Field: built by hand from the true displacements (does not need ps_align).
 * - Truth: the same box-filtered scene at the output positions, scaled to 65535 at white.
 * - Baseline: legacy-like nearest-site placement computed here.
 *
 * Requirements checked: adaptive PSNR >= naive at 16 frames scale 2 (static); robustness on
 * reduces the ghost error of a moving square clearly (< 50 % of the error with it off).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ps_core.h"
#include "ps_internal.h"

/* ----------------------------------------------- weak fallbacks (ps_align.c) */
/* Used only when ps_align.c is not linked. Node (0,0) at (left, top) of the test geometry. */
static int32_t g_left = 16, g_top = 16;

__attribute__((weak)) void ps_field_eval(const ps_field *f, int32_t x, int32_t y,
                                         int32_t *dx_q8, int32_t *dy_q8)
{
    if (!f->nodes_x || !f->nodes_y || !f->dx_q8) { *dx_q8 = 0; *dy_q8 = 0; return; }
    double fx = (double)(x - g_left) / f->step, fy = (double)(y - g_top) / f->step;
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > f->nodes_x - 1) fx = f->nodes_x - 1;
    if (fy > f->nodes_y - 1) fy = f->nodes_y - 1;
    int i = (int)fx, j = (int)fy;
    if (i > (int)f->nodes_x - 2) i = (int)f->nodes_x - 2;
    if (j > (int)f->nodes_y - 2) j = (int)f->nodes_y - 2;
    if (i < 0) i = 0;
    if (j < 0) j = 0;
    double tx = fx - i, ty = fy - j;
    int nx = (int)f->nodes_x;
    int i1 = f->nodes_x > 1 ? i + 1 : i, j1 = f->nodes_y > 1 ? j + 1 : j;
    double a, b;
    a = f->dx_q8[j * nx + i] * (1 - tx) + f->dx_q8[j * nx + i1] * tx;
    b = f->dx_q8[j1 * nx + i] * (1 - tx) + f->dx_q8[j1 * nx + i1] * tx;
    *dx_q8 = (int32_t)lround(a * (1 - ty) + b * ty);
    a = f->dy_q8[j * nx + i] * (1 - tx) + f->dy_q8[j * nx + i1] * tx;
    b = f->dy_q8[j1 * nx + i] * (1 - tx) + f->dy_q8[j1 * nx + i1] * tx;
    *dy_q8 = (int32_t)lround(a * (1 - ty) + b * ty);
}

__attribute__((weak)) void ps_field_bounds(const ps_field *f, int32_t *min_dx, int32_t *max_dx,
                                           int32_t *min_dy, int32_t *max_dy)
{
    *min_dx = *min_dy = INT32_MAX;
    *max_dx = *max_dy = INT32_MIN;
    uint32_t n = f->nodes_x * f->nodes_y;
    for (uint32_t i = 0; i < n; ++i) {
        if (f->dx_q8[i] < *min_dx) *min_dx = f->dx_q8[i];
        if (f->dx_q8[i] > *max_dx) *max_dx = f->dx_q8[i];
        if (f->dy_q8[i] < *min_dy) *min_dy = f->dy_q8[i];
        if (f->dy_q8[i] > *max_dy) *max_dy = f->dy_q8[i];
    }
    if (!n) *min_dx = *max_dx = *min_dy = *max_dy = 0;
}

__attribute__((weak)) size_t ps_align_memory(const ps_params *p, unsigned frames,
                                             const ps_frame_info *info)
{
    (void)p; (void)frames; (void)info;
    return 0;
}

/* ---------------------------------------------------------------- helpers */

static int g_invalid_frame = -1;     /* mark this frame's field invalid */
static int g_zero_conf = 0;          /* zero the confidence of every other node */
static void tune(ps_params *p);

/* Parameters for a run: ps_params_default, plus (tuned) k_detail = 0.15 raw px at scale 2.
 * At scale 2 the 16-frame half-step pattern samples every channel on a 0.5 px lattice, so the
 * default 0.30 px kernel (sized for the 1 px lattice of scale 1) blurs: see the report. */
static void params_for(ps_params *p, enum ps_algorithm alg, unsigned scale, int tuned)
{
    ps_params_default(p, alg, scale);
    p->k_detail_q12 = (tuned && scale == 2) ? 614u : 1229u;   /* explicit, not the auto rule */
    tune(p);
}

/* Optional parameter overrides for tuning experiments: PS_TUNE="k_denoise=4096,d_tr=..." (Q12). */
static void tune(ps_params *p)
{
    const char *e = getenv("PS_TUNE");
    while (e && *e) {
        char key[32];
        long v;
        int used = 0;
        if (sscanf(e, "%31[^=]=%ld%n", key, &v, &used) != 2) break;
        if (!strcmp(key, "k_detail")) p->k_detail_q12 = (uint32_t)v;
        else if (!strcmp(key, "k_denoise")) p->k_denoise_q12 = (uint32_t)v;
        else if (!strcmp(key, "d_th")) p->d_th_q12 = (uint32_t)v;
        else if (!strcmp(key, "d_tr")) p->d_tr_q12 = (uint32_t)v;
        else if (!strcmp(key, "stretch")) p->k_stretch_q12 = (uint32_t)v;
        else if (!strcmp(key, "shrink")) p->k_shrink_q12 = (uint32_t)v;
        else if (!strcmp(key, "t")) p->rob_t_q12 = (uint32_t)v;
        else if (!strcmp(key, "s2")) p->rob_s2_q12 = (uint32_t)v;
        else if (!strcmp(key, "motion")) p->motion = (uint8_t)v;
        else if (!strcmp(key, "zc")) g_zero_conf = (int)v;
        e += used;
        if (*e == ',') ++e;
    }
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static uint32_t ticks_us(void *ctx)
{
    (void)ctx;
    return (uint32_t)(uint64_t)(now_s() * 1e6);
}

static int g_cancel_after = -1;
static unsigned g_yields;             /* hal.yield calls in the last run_merge */
static unsigned g_cancel_at_yield;    /* > 0: hal.cancelled fires once that many yields ran */
static uint32_t g_rows_out;           /* rows the sink received in the last run_merge */
static void yield_cb(void *ctx) { (void)ctx; g_yields++; }
static int cancelled_cb(void *ctx)
{
    (void)ctx;
    if (g_cancel_at_yield && g_yields >= g_cancel_at_yield) return 1;
    if (g_cancel_after < 0) return 0;
    if (g_cancel_after == 0) return 1;
    g_cancel_after--;
    return 0;
}

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static double urand(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return ((rng_state >> 11) + 0.5) * (1.0 / 9007199254740992.0);
}
static double grand(void)
{
    double u1 = urand(), u2 = urand();
    return sqrt(-2.0 * log(u1)) * cos(6.283185307179586 * u2);
}

static double soft(double t, double s) { return 0.5 * (1.0 + erf(t / s)); }
static double rectw(double X, double Y, double x0, double y0, double x1, double y1)
{
    return soft(X - x0, 3) * soft(x1 - X, 3) * soft(Y - y0, 3) * soft(y1 - Y, 3);
}

/* Scene (already through the optics PSF), camera RGB in [0, 1]. x, y raw px. */
static void scene(double x, double y, double rgb[3])
{
    double X = x - 16, Y = y - 16;
    double r = 0.18 + 0.30 * X / 1024.0, g = 0.30 + 0.20 * Y / 704.0, b = 0.22 + 0.1 * X / 1024.0;
    double w;
    /* A: zone plate */
    w = rectw(X, Y, 0, 0, 512, 352);
    if (w > 1e-6) {
        double dx = X - 256, dy = Y - 176, rr = dx * dx + dy * dy, rad = sqrt(rr);
        double v = 0.30 * cos(M_PI * rr / 378.0) * soft(165 - rad, 4) * w;
        r += 0.9 * v; g += v; b += 0.8 * v;
    }
    /* B: Siemens star */
    w = rectw(X, Y, 512, 0, 1024, 352);
    if (w > 1e-6) {
        double dx = X - 768, dy = Y - 176, rad = sqrt(dx * dx + dy * dy);
        double v = 0.28 * cos(48.0 * atan2(dy, dx)) * soft(165 - rad, 4) * soft(rad - 14, 3) * w;
        r += v; g += 0.8 * v; b += 0.6 * v;
    }
    /* C: slanted dark square on light, red disc on green */
    w = rectw(X, Y, 0, 352, 512, 704);
    if (w > 1e-6) {
        double ca = cos(7 * M_PI / 180), sa = sin(7 * M_PI / 180);
        double a = (X - 256) * ca + (Y - 528) * sa, bb = -(X - 256) * sa + (Y - 528) * ca;
        double in = soft(110 - fabs(a), 0.6) * soft(110 - fabs(bb), 0.6);
        double lr = 0.78, lg = 0.80, lb = 0.75, dr = 0.06, dg = 0.07, db = 0.08;
        double tr = lr + (dr - lr) * in, tg = lg + (dg - lg) * in, tb = lb + (db - lb) * in;
        double dx = X - 450, dy = Y - 440, rad = sqrt(dx * dx + dy * dy);
        double din = soft(40 - rad, 0.6);
        tr += (0.75 - tr) * din; tg += (0.15 - tg) * din; tb += (0.10 - tb) * din;
        r += (tr - r) * w; g += (tg - g) * w; b += (tb - b) * w;
    }
    /* D: colour gratings and smooth blobs */
    w = rectw(X, Y, 540, 380, 760, 520);
    if (w > 1e-6) r += 0.25 * cos(2 * M_PI * 0.30 * Y) * w;
    w = rectw(X, Y, 790, 380, 1000, 520);
    if (w > 1e-6) {
        double t = X * cos(M_PI / 6) + Y * sin(M_PI / 6);
        b += 0.18 * cos(2 * M_PI * 0.42 * t) * w;
        g += 0.10 * cos(2 * M_PI * 0.42 * t) * w;
    }
    w = rectw(X, Y, 540, 540, 1000, 690);
    if (w > 1e-6) {
        double b1 = exp(-((X - 620) * (X - 620) + (Y - 610) * (Y - 610)) / (2 * 30.0 * 30.0));
        double b2 = exp(-((X - 780) * (X - 780) + (Y - 620) * (Y - 620)) / (2 * 40.0 * 40.0));
        double b3 = exp(-((X - 920) * (X - 920) + (Y - 600) * (Y - 600)) / (2 * 25.0 * 25.0));
        r += (0.35 * b1 - 0.1 * b2 + 0.2 * b3) * w;
        g += (0.10 * b1 + 0.3 * b2 - 0.1 * b3) * w;
        b += (-0.1 * b1 + 0.1 * b2 + 0.4 * b3) * w;
    }
    double v[3] = { r, g, b };
    for (int c = 0; c < 3; ++c) rgb[c] = v[c] < 0.02 ? 0.02 : (v[c] > 0.97 ? 0.97 : v[c]);
}

/* --------------------------------------------------------- synthetic burst */

enum { RW = 1056, RH = 736, LEFT = 16, TOP = 16, AW = 1024, AH = 704, PAD = 4 };
enum { G2W = 2 * (RW + 2 * PAD), G2H = 2 * (RH + 2 * PAD) };
static const uint16_t BLACK = 1008, WHITE = 16383;
static const double ALPHA = 0.4, BETA = 9.0;

static float *g2;      /* box-filtered scene on the 0.5 px grid, x from -PAD */

static void render_g2(void)
{
    g2 = malloc((size_t)G2W * G2H * 3 * sizeof(float));
    static const double o4[4] = { -0.375, -0.125, 0.125, 0.375 };
    for (int iy = 0; iy < G2H; ++iy) {
        double y = iy * 0.5 - PAD;
        for (int ix = 0; ix < G2W; ++ix) {
            double x = ix * 0.5 - PAD, acc[3] = { 0, 0, 0 }, v[3];
            for (int a = 0; a < 4; ++a)
                for (int bb = 0; bb < 4; ++bb) {
                    scene(x + o4[bb], y + o4[a], v);
                    acc[0] += v[0]; acc[1] += v[1]; acc[2] += v[2];
                }
            float *o = g2 + ((size_t)iy * G2W + ix) * 3;
            o[0] = (float)(acc[0] / 16); o[1] = (float)(acc[1] / 16); o[2] = (float)(acc[2] / 16);
        }
    }
}

static const float *g2_at(double x, double y)
{
    int ix = (int)lround((x + PAD) * 2), iy = (int)lround((y + PAD) * 2);
    if (ix < 0) ix = 0;
    if (iy < 0) iy = 0;
    if (ix >= G2W) ix = G2W - 1;
    if (iy >= G2H) iy = G2H - 1;
    return g2 + ((size_t)iy * G2W + ix) * 3;
}

static void nominal(unsigned index, unsigned frames, double *dx, double *dy)
{
    static const int xs[4] = { 0, 1, 1, 0 }, ys[4] = { 0, 0, 1, 1 };
    double sx = 0, sy = 0;
    if (frames >= 16) {
        unsigned ph = (index >> 2) & 3;
        sx = xs[ph] * 0.5;
        sy = ys[ph] * 0.5;
    }
    *dx = -xs[index & 3] - sx;
    *dy = ys[index & 3] + sy;
}

/* Moving object: a bright square present only in frame `motion_frame` (ref coords). */
typedef struct motion_obj { int frame; double x0, y0, x1, y1; } motion_obj;

static uint16_t *render_frame(unsigned n, unsigned frames, int noise, const motion_obj *mo)
{
    uint16_t *f = malloc((size_t)RW * RH * 2);
    double dx, dy;
    nominal(n, frames, &dx, &dy);
    for (int v = 0; v < RH; ++v)
        for (int u = 0; u < RW; ++u) {
            double qx = u - dx, qy = v - dy;
            int c = (v & 1) ? ((u & 1) ? 2 : 1) : ((u & 1) ? 1 : 0);
            double val = g2_at(qx, qy)[c];
            if (mo && mo->frame == (int)n && qx >= mo->x0 && qx < mo->x1 && qy >= mo->y0 && qy < mo->y1)
                val = 0.95;
            double x = val * (WHITE - BLACK);
            if (noise) x += grand() * sqrt(ALPHA * x + BETA);
            double raw = x + BLACK;
            if (raw < 0) raw = 0;
            if (raw > WHITE) raw = WHITE;
            f[(size_t)v * RW + u] = (uint16_t)lround(raw);
        }
    return f;
}

static uint16_t *render_truth(unsigned scale)
{
    uint32_t ow = AW * scale, oh = AH * scale;
    uint16_t *t = malloc((size_t)ow * oh * 6);
    for (uint32_t i = 0; i < oh; ++i)
        for (uint32_t j = 0; j < ow; ++j) {
            const float *v = g2_at(LEFT + (double)j / scale, TOP + (double)i / scale);
            for (int c = 0; c < 3; ++c) t[((size_t)i * ow + j) * 3 + c] = (uint16_t)lround(v[c] * 65535.0);
        }
    return t;
}

/* ------------------------------------------------------------- job plumbing */

typedef struct mem_src { uint16_t **frames; uint32_t w, h; } mem_src;

static int mem_read(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    mem_src *s = ctx;
    for (unsigned r = 0; r < rows; ++r) {
        int y = y0 + (int)r;
        while (y < 0) y += 2;
        while (y >= (int)s->h) y -= 2;
        memcpy(dst + (size_t)r * s->w, s->frames[frame] + (size_t)y * s->w, s->w * 2);
    }
    return 0;
}

typedef struct mem_sink {
    uint16_t *img; uint8_t *mask; uint32_t w, h, next, order_ok, next_mask;
} mem_sink;

static int sink_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    mem_sink *s = ctx;
    if (y0 != s->next || y0 + rows > s->h) s->order_ok = 0;
    else memcpy(s->img + (size_t)y0 * s->w * 3, rgb, (size_t)rows * s->w * 6);
    s->next = y0 + rows;
    return 0;
}

static int sink_mask(void *ctx, uint32_t y0, uint32_t rows, const uint8_t *m)
{
    mem_sink *s = ctx;
    if (y0 != s->next_mask || y0 + rows > s->h) s->order_ok = 0;
    else if (s->mask) memcpy(s->mask + (size_t)y0 * s->w, m, (size_t)rows * s->w);
    s->next_mask = y0 + rows;
    return 0;
}

static void make_field(ps_field *f, uint32_t step, uint32_t aw, uint32_t ah, int32_t dx, int32_t dy)
{
    memset(f, 0, sizeof(*f));
    f->step = step;
    f->nodes_x = (aw + step - 1) / step + 1;
    f->nodes_y = (ah + step - 1) / step + 1;
    uint32_t n = f->nodes_x * f->nodes_y;
    f->dx_q8 = malloc(n * 4);
    f->dy_q8 = malloc(n * 4);
    f->confidence = malloc(n * 2);
    for (uint32_t i = 0; i < n; ++i) { f->dx_q8[i] = dx; f->dy_q8[i] = dy; f->confidence[i] = 4096; }
    f->affine_q16[4] = dx;
    f->affine_q16[5] = dy;
    f->valid = 1;
}

static void free_field(ps_field *f) { free(f->dx_q8); free(f->dy_q8); free(f->confidence); }

typedef struct run_cfg {
    ps_source source;
    uint32_t raw_w, raw_h, left, top, aw, ah;
    unsigned frames;
    const ps_params *p;
    int noise_model;              /* fill ps_state */
} run_cfg;

static int run_merge(const run_cfg *cfg, uint16_t *out, uint8_t *mask, ps_profile *prof, double *secs)
{
    static ps_frame_info info[PS_MAX_FRAMES];
    static ps_job job;
    memset(&job, 0, sizeof(job));
    for (unsigned n = 0; n < cfg->frames; ++n) {
        ps_frame_info *fi = &info[n];
        memset(fi, 0, sizeof(*fi));
        fi->raw_width = cfg->raw_w; fi->raw_height = cfg->raw_h;
        fi->left = cfg->left; fi->top = cfg->top; fi->width = cfg->aw; fi->height = cfg->ah;
        for (int c = 0; c < 4; ++c) { fi->black[c] = BLACK; fi->wb_q10[c] = 1024; }
        fi->white = WHITE;
        fi->iso = 64;
        fi->orientation = 1;
    }
    job.params = cfg->p;
    job.frames = cfg->frames;
    job.info = info;
    job.source = cfg->source;
    for (unsigned n = 0; n < cfg->frames; ++n) {
        double dx, dy;
        nominal(n, cfg->frames, &dx, &dy);
        make_field(&job.field[n], cfg->p->grid_step ? cfg->p->grid_step : 512, cfg->aw, cfg->ah,
                   (int32_t)lround(dx * 256), (int32_t)lround(dy * 256));
        if ((int)n == g_invalid_frame) job.field[n].valid = 0;
        if (g_zero_conf)
            for (uint32_t k = 0; k < job.field[n].nodes_x * job.field[n].nodes_y; k += 2)
                job.field[n].confidence[k] = 0;
        job.init_dx_q8[n] = (int32_t)lround(dx * 256);
        job.init_dy_q8[n] = (int32_t)lround(dy * 256);
    }
    ps_state st;
    memset(&st, 0, sizeof(st));
    st.noise.alpha_q16 = (uint32_t)lround(ALPHA * 65536);
    st.noise.beta_q8 = (uint32_t)lround(BETA * 256);
    job.state = cfg->noise_model ? &st : 0;
    mem_sink sk = { out, mask, cfg->aw * cfg->p->scale, cfg->ah * cfg->p->scale, 0, 1, 0 };
    job.sink.ctx = &sk;
    job.sink.emit_rows = sink_rows;
    job.sink.emit_mask = mask ? sink_mask : 0;
    job.hal.ticks_us = ticks_us;
    job.hal.cancelled = cancelled_cb;
    job.hal.yield = yield_cb;
    g_yields = 0;
    job.profile = prof;
    if (prof) memset(prof, 0, sizeof(*prof));
    size_t need = ps_merge_memory(cfg->p, cfg->frames, info) + 4096;
    void *mem = malloc(need);
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    double t0 = now_s();
    int rc = ps_merge(&job);
    double t1 = now_s();
    if (secs) *secs = t1 - t0;
    g_rows_out = sk.next;
    if (!rc && (!sk.order_ok || sk.next != sk.h || (mask && sk.next_mask != sk.h))) rc = 99;
    if (!rc && arena.peak > need) rc = 98;
    free(mem);
    for (unsigned n = 0; n < cfg->frames; ++n) free_field(&job.field[n]);
    return rc;
}

/* Legacy-like nearest-site placement: every sample goes to the nearest output pixel. */
static void naive_merge(uint16_t **frames, unsigned nf, unsigned scale, uint16_t *out)
{
    uint32_t ow = AW * scale, oh = AH * scale;
    double *sum = calloc((size_t)ow * oh * 3, sizeof(double));
    uint16_t *cnt = calloc((size_t)ow * oh * 3, 2);
    for (unsigned n = 0; n < nf; ++n) {
        double dx, dy;
        nominal(n, nf, &dx, &dy);
        for (int v = 0; v < RH; ++v)
            for (int u = 0; u < RW; ++u) {
                double qx = u - dx, qy = v - dy;
                long j = lround((qx - LEFT) * scale), i = lround((qy - TOP) * scale);
                if (j < 0 || i < 0 || j >= (long)ow || i >= (long)oh) continue;
                int c = (v & 1) ? ((u & 1) ? 2 : 1) : ((u & 1) ? 1 : 0);
                size_t k = ((size_t)i * ow + (size_t)j) * 3 + c;
                sum[k] += frames[n][(size_t)v * RW + u] - (double)BLACK;
                cnt[k]++;
            }
    }
    double sc = 65535.0 / (WHITE - BLACK);
    for (size_t k = 0; k < (size_t)ow * oh * 3; ++k) {
        double v = cnt[k] ? sum[k] / cnt[k] * sc : 0;
        out[k] = (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : lround(v)));
    }
    free(sum);
    free(cnt);
}

static double psnr(const uint16_t *a, const uint16_t *b, uint32_t w, uint32_t h, uint32_t border)
{
    double se = 0;
    size_t n = 0;
    for (uint32_t i = border; i < h - border; ++i)
        for (uint32_t j = border; j < w - border; ++j)
            for (int c = 0; c < 3; ++c) {
                double d = (double)a[((size_t)i * w + j) * 3 + c] - b[((size_t)i * w + j) * 3 + c];
                se += d * d;
                n++;
            }
    double mse = se / n;
    return mse > 0 ? 10 * log10(65535.0 * 65535.0 / mse) : 200;
}

/* Mean |a - b| / 65535 over a ref-coordinate rectangle. */
static double region_mae(const uint16_t *a, const uint16_t *b, unsigned scale,
                         double x0, double y0, double x1, double y1)
{
    uint32_t ow = AW * scale;
    double s = 0;
    size_t n = 0;
    for (long i = lround((y0 - TOP) * scale); i < lround((y1 - TOP) * scale); ++i)
        for (long j = lround((x0 - LEFT) * scale); j < lround((x1 - LEFT) * scale); ++j)
            for (int c = 0; c < 3; ++c) {
                size_t k = ((size_t)i * ow + (size_t)j) * 3 + c;
                s += fabs((double)a[k] - b[k]);
                n++;
            }
    return s / n / 65535.0;
}

static void print_profile(const ps_profile *p)
{
    static const char *names[PS_STAGE_COUNT] = { "read", "normalize", "estimate", "align", "kernel",
                                                 "robust", "accumulate", "normalize_out", "write" };
    printf("    stages ms:");
    for (int s = 0; s < PS_STAGE_COUNT; ++s)
        if (p->stage_us[s]) printf(" %s=%.1f", names[s], p->stage_us[s] / 1000.0);
    printf("  | arena peak %.1f MB, reads %u, writes %u\n", p->arena_peak / 1048576.0,
           p->read_calls, p->write_calls);
}

/* ------------------------------------------------- procedural source (large) */

typedef struct proc_src { uint32_t w, h; unsigned frames; } proc_src;

static int proc_read(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    proc_src *s = ctx;
    for (unsigned r = 0; r < rows; ++r) {
        int y = y0 + (int)r;
        if (y < 0) y = (y & 1);
        if (y >= (int)s->h) y = (int)s->h - 2 + (y & 1);
        uint16_t *d = dst + (size_t)r * s->w;
        for (uint32_t x = 0; x < s->w; ++x) {
            uint32_t h = (x * 0x9E3779B1u) ^ ((uint32_t)y * 0x85EBCA77u) ^ (frame * 0xC2B2AE3Du);
            h ^= h >> 15;
            uint32_t v = 3000u + ((x * 37u + (uint32_t)y * 11u) & 4095u) * 2u + (h & 63u);
            d[x] = (uint16_t)v;
        }
    }
    return 0;
}

static int throughput(const char *label, enum ps_algorithm alg, unsigned frames, unsigned scale)
{
    ps_params p;
    params_for(&p, alg, scale, 1);
    proc_src ps = { 8288, 544, frames };
    run_cfg cfg = { { &ps, proc_read }, 8288, 544, 16, 16, 8256, 512, frames, &p, 1 };
    uint32_t ow = 8256 * scale, oh = 512 * scale;
    uint16_t *out = malloc((size_t)ow * oh * 6);
    ps_profile prof;
    double secs = 0;
    g_left = 16; g_top = 16;
    int rc = run_merge(&cfg, out, 0, &prof, &secs);
    double mp = (double)ow * oh / 1e6;
    printf("  %-28s %ux%u x%u frames: %.2f s, %.2f output MP/s, %.2f output MP*frames/s\n", label,
           ow, oh, frames, secs, mp / secs, mp * frames / secs);
    print_profile(&prof);
    free(out);
    return rc;
}

/* ----------------------------------------------------------------- main */

int main(void)
{
    int fails = 0;
    double t0 = now_s();
    render_g2();
    printf("scene rendered in %.1f s\n", now_s() - t0);

    uint16_t *frames[PS_MAX_FRAMES];
    mem_src ms = { frames, RW, RH };

    for (int pass = 0; pass < 2; ++pass) {
        unsigned nf = pass ? 16 : 4, scale = pass ? 2 : 1;
        rng_state = 12345 + pass;
        for (unsigned n = 0; n < nf; ++n) frames[n] = render_frame(n, nf, 1, 0);
        uint32_t ow = AW * scale, oh = AH * scale, border = 16 * scale;
        uint16_t *truth = render_truth(scale);
        uint16_t *img = malloc((size_t)ow * oh * 6);
        uint8_t *mask = malloc((size_t)ow * oh);
        naive_merge(frames, nf, scale, img);
        double pn = psnr(img, truth, ow, oh, border);
        printf("\n%u frames, scale %u (static, noise alpha %.2f beta %.1f)\n", nf, scale, ALPHA, BETA);
        printf("  naive nearest-site      PSNR %.2f dB\n", pn);
        double pa = 0;
        static const struct { const char *name; enum ps_algorithm alg; } algs[3] = {
            { "fast", PS_ALG_FAST }, { "adaptive", PS_ALG_ADAPTIVE }, { "handheld", PS_ALG_HANDHELD } };
        for (int v = 0; v < 6; ++v) {
            int a = v % 3, tuned = v < 3;
            if (!tuned && scale == 1) break;
            ps_params p;
            params_for(&p, algs[a].alg, scale, tuned);
            run_cfg cfg = { { &ms, mem_read }, RW, RH, LEFT, TOP, AW, AH, nf, &p, 1 };
            ps_profile prof;
            double secs;
            memset(mask, 0, (size_t)ow * oh);
            int rc = run_merge(&cfg, img, mask, &prof, &secs);
            char label[64];
            snprintf(label, sizeof label, "%s%s", algs[a].name,
                     scale == 2 ? (tuned ? " (k_detail 0.15)" : " (default 0.30)") : "");
            if (rc) { printf("  %s: ps_merge failed rc=%d\n", label, rc); fails++; continue; }
            double pv = psnr(img, truth, ow, oh, border);
            double mmean = 0;
            for (size_t k = 0; k < (size_t)ow * oh; ++k) mmean += mask[k];
            mmean /= (double)ow * oh;
            printf("  %-22s  PSNR %.2f dB  (%.2f s, mask mean %.1f)\n", label, pv, secs, mmean);
            print_profile(&prof);
            if (tuned && algs[a].alg == PS_ALG_ADAPTIVE) pa = pv;
            if (getenv("PS_MAP") && tuned && algs[a].alg == PS_ALG_ADAPTIVE) {
                /* per 64x64 tile: mask mean digit (0..9) and PSNR */
                uint32_t ts = 64 * scale;
                for (uint32_t ty = 0; ty + ts <= oh; ty += ts) {
                    printf("    ");
                    for (uint32_t tx = 0; tx + ts <= ow; tx += ts) {
                        double mm = 0, se = 0;
                        for (uint32_t i = ty; i < ty + ts; ++i)
                            for (uint32_t j = tx; j < tx + ts; ++j) {
                                mm += mask[(size_t)i * ow + j];
                                for (int c = 0; c < 3; ++c) {
                                    double d = (double)img[((size_t)i * ow + j) * 3 + c] - truth[((size_t)i * ow + j) * 3 + c];
                                    se += d * d;
                                }
                            }
                        mm /= (double)ts * ts;
                        double ps = 10 * log10(65535.0 * 65535.0 / (se / (3.0 * ts * ts)));
                        printf("%d:%2.0f ", (int)(mm * 9.99 / 255), ps);
                    }
                    printf("\n");
                }
            }
        }
        if (pass == 1 && pa < pn) {
            printf("  FAIL: adaptive (%.2f) < naive (%.2f) at 16 frames scale 2\n", pa, pn);
            fails++;
        }
        /* motion: bright square in one frame, region in reference coordinates */
        {
            motion_obj mo = { 2, 800, 560, 860, 620 };   /* flat-ish blob area */
            motion_obj mo2 = { 2, 300, 120, 350, 170 };  /* over the zone plate */
            for (int which = 0; which < 2; ++which) {
                const motion_obj *m = which ? &mo2 : &mo;
                rng_state = 777 + pass;
                free(frames[2]);
                frames[2] = render_frame(2, nf, 1, m);
                double ghost[2];
                for (int on = 0; on < 2; ++on) {
                    ps_params p;
                    params_for(&p, PS_ALG_ADAPTIVE, scale, 1);
                    p.motion = on ? PS_MOTION_ON : PS_MOTION_OFF;
                    run_cfg cfg = { { &ms, mem_read }, RW, RH, LEFT, TOP, AW, AH, nf, &p, 1 };
                    int rc = run_merge(&cfg, img, 0, 0, 0);
                    if (rc) { printf("  motion run failed rc=%d\n", rc); fails++; ghost[on] = 1; continue; }
                    ghost[on] = region_mae(img, truth, scale, m->x0, m->y0, m->x1, m->y1);
                    if (on) printf("  motion (%s): static PSNR outside %.2f dB\n",
                                   which ? "zone plate" : "flat", psnr(img, truth, ow, oh, border));
                }
                naive_merge(frames, nf, scale, img);
                double gn = region_mae(img, truth, scale, m->x0, m->y0, m->x1, m->y1);
                printf("  motion ghost MAE (%s, frame 2 of %u): robustness off %.5f, on %.5f, naive %.5f"
                       " (x65535: %.0f / %.0f / %.0f)\n", which ? "zone plate" : "flat", nf,
                       ghost[0], ghost[1], gn, ghost[0] * 65535, ghost[1] * 65535, gn * 65535);
                if (!(ghost[1] < 0.5 * ghost[0])) {
                    printf("  FAIL: robustness does not reduce the ghost clearly\n");
                    fails++;
                }
            }
            free(frames[2]);
            frames[2] = render_frame(2, nf, 1, 0);
        }
        /* noise-free sanity at the exact pattern */
        if (pass == 0) {
            for (unsigned n = 0; n < nf; ++n) { free(frames[n]); frames[n] = render_frame(n, nf, 0, 0); }
            ps_params p;
            params_for(&p, PS_ALG_ADAPTIVE, scale, 1);
            run_cfg cfg = { { &ms, mem_read }, RW, RH, LEFT, TOP, AW, AH, nf, &p, 1 };
            int rc = run_merge(&cfg, img, 0, 0, 0);
            printf("  noise-free: adaptive rc=%d", rc);
            if (!rc) {
                uint16_t *nv = malloc((size_t)ow * oh * 6);
                naive_merge(frames, nf, scale, nv);
                printf(" PSNR %.2f dB, naive %.2f dB\n", psnr(img, truth, ow, oh, border),
                       psnr(nv, truth, ow, oh, border));
                free(nv);
            } else {
                printf("\n");
                fails++;
            }
        }
        /* edge cases: one frame invalid; rejected field nodes (s1 path) */
        if (pass == 0) {
            ps_params p;
            params_for(&p, PS_ALG_ADAPTIVE, scale, 1);
            run_cfg cfg = { { &ms, mem_read }, RW, RH, LEFT, TOP, AW, AH, nf, &p, 1 };
            g_invalid_frame = 3;
            int rc = run_merge(&cfg, img, mask, 0, 0);
            g_invalid_frame = -1;
            double mm = 0;
            for (size_t k = 0; k < (size_t)ow * oh; ++k) mm += mask[k];
            printf("  (noise-free frames) frame 3 invalid: rc=%d PSNR %.2f dB, mask mean %.1f\n", rc,
                   rc ? 0.0 : psnr(img, truth, ow, oh, border), mm / ((double)ow * oh));
            if (rc) fails++;
            g_zero_conf = 1;
            rc = run_merge(&cfg, img, 0, 0, 0);
            g_zero_conf = 0;
            printf("  (noise-free frames) half the nodes rejected (s1): rc=%d PSNR %.2f dB\n", rc,
                   rc ? 0.0 : psnr(img, truth, ow, oh, border));
            if (rc) fails++;
        }
        /* cancellation after a few polls */
        if (pass == 0) {
            ps_params p;
            params_for(&p, PS_ALG_ADAPTIVE, scale, 1);
            p.band_rows = 32;
            run_cfg cfg = { { &ms, mem_read }, RW, RH, LEFT, TOP, AW, AH, nf, &p, 1 };
            g_cancel_after = 20;
            int rc = run_merge(&cfg, img, 0, 0, 0);
            g_cancel_after = -1;
            printf("  cancel after 20 polls: rc=%d (expect %d)\n", rc, PS_ERR_CANCELLED);
            if (rc != PS_ERR_CANCELLED) fails++;
            /* bounded yield interval: the merge yields inside a band (per MG_POLL_WORK of
             * kernel work), not only between bands, and a cancel seen at such a yield stops
             * the merge there: nothing of the band is emitted and no further yield runs. */
            params_for(&p, PS_ALG_ADAPTIVE, scale, 1);
            p.band_rows = AH * scale;                /* one band */
            rc = run_merge(&cfg, img, 0, 0, 0);
            unsigned full = g_yields;
            printf("  one band: rc=%d, %u yields (expect > 2)\n", rc, full);
            if (rc || full <= 2u) fails++;
            g_cancel_at_yield = 2;
            rc = run_merge(&cfg, img, 0, 0, 0);
            g_cancel_at_yield = 0;
            printf("  cancel at yield 2 of %u: rc=%d (expect %d), yields %u (expect 2), rows out %u (expect 0)\n",
                   full, rc, PS_ERR_CANCELLED, g_yields, g_rows_out);
            if (rc != PS_ERR_CANCELLED || g_yields != 2u || g_rows_out) fails++;
        }
        for (unsigned n = 0; n < nf; ++n) free(frames[n]);
        free(truth);
        free(img);
        free(mask);
    }

    /* flat field: every output pixel must equal the input level (no weight-dependent bias),
     * and the coverage mask must reach 255 when every frame is trusted */
    {
        uint16_t *frames[PS_MAX_FRAMES];
        mem_src ms = { frames, RW, RH };
        for (unsigned n = 0; n < 16; ++n) {
            frames[n] = malloc((size_t)RW * RH * 2);
            for (size_t k = 0; k < (size_t)RW * RH; ++k) frames[n][k] = 8000;
        }
        const unsigned expect = (unsigned)lround((8000.0 - BLACK) * 65535.0 / (WHITE - BLACK));
        static const unsigned cases[4][2] = { { 2, 1 }, { 4, 1 }, { 4, 2 }, { 16, 2 } };
        for (int c = 0; c < 8; ++c) {
            unsigned nf = cases[c >> 1][0], scale = cases[c >> 1][1];
            ps_params p;
            ps_params_default(&p, (c & 1) ? PS_ALG_ADAPTIVE : PS_ALG_FAST, scale);
            run_cfg cfg = { { &ms, mem_read }, RW, RH, LEFT, TOP, AW, AH, nf, &p, 1 };
            uint32_t ow = AW * scale, oh = AH * scale, b = 16 * scale;
            uint16_t *img = malloc((size_t)ow * oh * 6);
            uint8_t *mask = malloc((size_t)ow * oh);
            int rc = run_merge(&cfg, img, mask, 0, 0);
            unsigned dmax = 0, mmin = 255;
            for (uint32_t i = b; !rc && i < oh - b; ++i)
                for (uint32_t j = b; j < ow - b; ++j) {
                    for (int ch = 0; ch < 3; ++ch) {
                        int d = abs((int)img[((size_t)i * ow + j) * 3 + ch] - (int)expect);
                        if ((unsigned)d > dmax) dmax = (unsigned)d;
                    }
                    if (mask[(size_t)i * ow + j] < mmin) mmin = mask[(size_t)i * ow + j];
                }
            printf("  flat %s %uf x%u: rc=%d max |out - %u| = %u, mask min %u\n",
                   (c & 1) ? "adaptive" : "fast", nf, scale, rc, expect, dmax, mmin);
            if (rc || dmax > 2 || mmin != 255) { printf("  FAIL: flat field biased\n"); fails++; }
            free(img);
            free(mask);
        }
        for (unsigned n = 0; n < 16; ++n) free(frames[n]);
    }

    printf("\nthroughput (procedural source, full width, M1 desktop):\n");
    fails += throughput("fast 4f x1", PS_ALG_FAST, 4, 1) != 0;
    fails += throughput("adaptive 4f x1", PS_ALG_ADAPTIVE, 4, 1) != 0;
    fails += throughput("handheld 4f x1", PS_ALG_HANDHELD, 4, 1) != 0;
    fails += throughput("adaptive 16f x2", PS_ALG_ADAPTIVE, 16, 2) != 0;

    free(g2);
    printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "OK", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
