/* SPDX-License-Identifier: MIT */
/*
 * test_core_align: pass 1 (ps_align) on synthetic Bayer bursts with known displacements.
 *
 * Scene: analytic texture (sinusoids, gaussian blobs, smoothed edges, flat zones), seen
 * through a box pixel aperture (2x2 sub-samples). Frame n pixel (u, v) = scene((u, v) - d)
 * (or the inverse affine map), so d is the core's displacement convention.
 * Noise: Poisson-Gaussian approximated as gaussian with var = alpha*x + beta.
 *
 * Standalone build (before/without ps_common.c):
 *   clang -std=c11 -O2 -DHAVE_PS_COMMON=0 -I core -I src tests/test_core_align.c core/ps_align.c -lm
 * In the CMake build HAVE_PS_COMMON is not defined; the local fallbacks are weak symbols.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps_core.h"
#include "ps_internal.h"

/* ------------------------------------------------- fallbacks for ps_common */
#if !defined(HAVE_PS_COMMON) || !HAVE_PS_COMMON
#define PS_WEAK __attribute__((weak))
PS_WEAK void ps_arena_init(ps_arena *a, void *base, size_t size)
{
    a->base = (uint8_t *)base; a->size = size; a->used = 0; a->peak = 0; a->allocations = 0;
}
PS_WEAK void *ps_arena_alloc(ps_arena *a, size_t bytes)
{
    uintptr_t cur = (uintptr_t)a->base + a->used;
    uintptr_t al = (cur + 63u) & ~(uintptr_t)63u;
    size_t start = (size_t)(al - (uintptr_t)a->base);
    if (start > a->size || bytes > a->size - start) return 0;
    a->used = start + bytes;
    if (a->used > a->peak) a->peak = a->used;
    a->allocations++;
    return a->base + start;
}
PS_WEAK size_t ps_arena_mark(const ps_arena *a) { return a->used; }
PS_WEAK void ps_arena_release(ps_arena *a, size_t mark) { if (mark <= a->used) a->used = mark; }
PS_WEAK uint32_t ps_prof_begin(const ps_job *job)
{
    return (job && job->profile && job->hal.ticks_us) ? job->hal.ticks_us(job->hal.ctx) : 0;
}
PS_WEAK void ps_prof_end(const ps_job *job, enum ps_stage stage, uint32_t t0)
{
    if (!job || !job->profile || !job->hal.ticks_us) return;
    job->profile->stage_us[stage] += (uint32_t)(job->hal.ticks_us(job->hal.ctx) - t0);
}
PS_WEAK int ps_read(ps_job *job, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    if (job->hal.cancelled && job->hal.cancelled(job->hal.ctx)) return PS_ERR_CANCELLED;
    uint32_t t0 = ps_prof_begin(job);
    int rc = job->source.read_rows(job->source.ctx, frame, y0, rows, dst);
    ps_prof_end(job, PS_STAGE_READ, t0);
    if (job->profile) {
        job->profile->rows_read += rows;
        job->profile->read_calls++;
    }
    return rc ? PS_ERR_READ : PS_OK;
}
PS_WEAK int ps_job_prepare(ps_job *job)
{
    if (!job || !job->params || !job->info || job->frames < 2) return PS_ERR_ARGS;
    job->out_width = job->info[0].width * job->params->scale;
    job->out_height = job->info[0].height * job->params->scale;
    return PS_OK;
}
#endif

/* ------------------------------------------------------------ geometry */
enum { RW = 1056, RH = 736, LEFT = 16, TOP = 8, AW = 1024, AH = 704, BLACK = 1008, WHITE = 16383 };

/* ---------------------------------------------------------------- rng */
static uint64_t rng_s = 88172645463325252ull;
static uint64_t rng_u64(void)
{
    rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17;
    return rng_s;
}
static double rng_uni(void) { return ((double)(rng_u64() >> 11) + 0.5) * (1.0 / 9007199254740992.0); }
static double rng_gauss(void)
{
    double u = rng_uni(), v = rng_uni();
    return sqrt(-2.0 * log(u)) * cos(6.283185307179586 * v);
}

/* --------------------------------------------------------------- scene */
typedef struct { double x, y, s, a; } blob_t;
typedef struct { double x0, y0, x1, y1, nx, ny, c, a, w; } edge_t;
typedef struct { double fx, fy, ph, a; } wave_t;

enum { NBLOB = 220, NEDGE = 40, NWAVE = 9 };
static blob_t blobs[NBLOB];
static edge_t edges[NEDGE];
static wave_t waves[NWAVE];

/* moving object (scene coordinates of the reference) */
static double obj_x = 760, obj_y = 470, obj_r = 70;

static void scene_init(void)
{
    rng_s = 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < NWAVE; ++i) {
        double period = 9.0 + 70.0 * rng_uni();
        double ang = 3.14159265 * rng_uni();
        waves[i].fx = cos(ang) * 6.283185307 / period;
        waves[i].fy = sin(ang) * 6.283185307 / period;
        waves[i].ph = 6.283185307 * rng_uni();
        waves[i].a = 90.0 + 160.0 * rng_uni();
    }
    for (int i = 0; i < NBLOB; ++i) {
        blobs[i].x = -40 + (RW + 80) * rng_uni();
        blobs[i].y = -40 + (RH + 80) * rng_uni();
        blobs[i].s = 1.5 + 14.0 * rng_uni() * rng_uni();
        blobs[i].a = (rng_uni() < 0.5 ? -1 : 1) * (200 + 900 * rng_uni());
    }
    for (int i = 0; i < NEDGE; ++i) {
        double cx = RW * rng_uni(), cy = RH * rng_uni();
        double w = 40 + 120 * rng_uni(), h = 40 + 120 * rng_uni();
        double ang = 3.14159265 * rng_uni();
        edges[i].x0 = cx - w / 2; edges[i].x1 = cx + w / 2;
        edges[i].y0 = cy - h / 2; edges[i].y1 = cy + h / 2;
        edges[i].nx = cos(ang); edges[i].ny = sin(ang);
        edges[i].c = edges[i].nx * cx + edges[i].ny * cy;
        edges[i].a = (rng_uni() < 0.5 ? -1 : 1) * (300 + 700 * rng_uni());
        edges[i].w = 0.6 + 0.8 * rng_uni();
    }
}

static double smoothbox(double v, double lo, double hi)
{
    /* soft window, 4 px ramps */
    double a = (v - lo) / 4.0, b = (hi - v) / 4.0;
    double m = a < b ? a : b;
    if (m <= 0) return 0;
    if (m >= 1) return 1;
    return m * m * (3 - 2 * m);
}

/* 1 = noise-model case: the left third of the active area is a flat 24 DN patch (the only
 * dark part of the scene), the rest the usual textured scene (dark-signal beta). */
static int scene_dark_patch;

/* Static scene value (DN above black, green) at scene position (x, y). */
static double scene_static(double x, double y)
{
    if (scene_dark_patch && x < LEFT + AW / 3) return 24.0;
    double v = 1900.0;
    /* texture envelope: a flat band (for the noise estimator) on the left */
    double env = 1.0;
    if (x < 200) env = 0.15 + 0.85 * smoothbox(x, 120, 1e9);
    double t = 0;
    for (int i = 0; i < NWAVE; ++i) t += waves[i].a * sin(waves[i].fx * x + waves[i].fy * y + waves[i].ph);
    for (int i = 0; i < NBLOB; ++i) {
        double dx = x - blobs[i].x, dy = y - blobs[i].y, s = blobs[i].s;
        double r2 = dx * dx + dy * dy;
        if (r2 > 25 * s * s) continue;
        t += blobs[i].a * exp(-0.5 * r2 / (s * s));
    }
    for (int i = 0; i < NEDGE; ++i) {
        const edge_t *e = &edges[i];
        if (x < e->x0 - 4 || x > e->x1 + 4 || y < e->y0 - 4 || y > e->y1 + 4) continue;
        double win = smoothbox(x, e->x0, e->x1) * smoothbox(y, e->y0, e->y1);
        t += e->a * win * tanh((e->nx * x + e->ny * y - e->c) / e->w);
    }
    return v + env * t;
}

static double obj_tex(double x, double y)
{
    return 2600.0 + 900.0 * sin(0.21 * x + 0.13 * y) * cos(0.17 * y - 0.05 * x) + 500.0 * sin(0.41 * x);
}

/* -------------------------------------------------------------- render */
typedef struct {
    double dx, dy;          /* translation (raw px) */
    double rot_deg;         /* rotation about the active-area centre */
    int moving;             /* moving object displaced by (mx, my) */
    double mx, my;
} motion_t;

static const double CX = LEFT + AW / 2, CY = TOP + AH / 2;

/* Truth: d(q) = T(q) - q, T(q) = c + R (q - c) + t */
static void truth_d(const motion_t *m, double qx, double qy, double *dx, double *dy)
{
    double a = m->rot_deg * 3.14159265358979 / 180.0, ca = cos(a), sa = sin(a);
    double X = qx - CX, Y = qy - CY;
    double tx = CX + ca * X - sa * Y + m->dx, ty = CY + sa * X + ca * Y + m->dy;
    *dx = tx - qx;
    *dy = ty - qy;
}

static double scene_frame(const motion_t *m, double u, double v)
{
    /* inverse map: q = c + R^-1 (u - c - t) */
    double a = m->rot_deg * 3.14159265358979 / 180.0, ca = cos(a), sa = sin(a);
    double X = u - CX - m->dx, Y = v - CY - m->dy;
    double qx = CX + ca * X + sa * Y, qy = CY - sa * X + ca * Y;
    double val = scene_static(qx, qy);
    double ox = obj_x + (m->moving ? m->mx : 0), oy = obj_y + (m->moving ? m->my : 0);
    double r = sqrt((qx - ox) * (qx - ox) + (qy - oy) * (qy - oy));
    if (r < obj_r + 1) {
        double al = r < obj_r - 1 ? 1.0 : (obj_r + 1 - r) / 2.0;
        val = al * obj_tex(qx - ox, qy - oy) + (1 - al) * val;
    }
    return val;
}

static void render(uint16_t *raw, const motion_t *m, double alpha, double beta, int with_obj)
{
    const double cg[4] = { 0.55, 1.0, 1.0, 0.75 };   /* R G1 G2 B relative levels */
    motion_t mm = *m;
    if (!with_obj) { mm.moving = 0; }
    for (int v = 0; v < RH; ++v)
        for (int u = 0; u < RW; ++u) {
            double s = 0;
            for (int k = 0; k < 4; ++k) {
                double su = u + ((k & 1) ? 0.25 : -0.25), sv = v + ((k & 2) ? 0.25 : -0.25);
                if (with_obj) s += scene_frame(&mm, su, sv);
                else {
                    /* no object at all */
                    double a = mm.rot_deg * 3.14159265358979 / 180.0, ca = cos(a), sa = sin(a);
                    double X = su - CX - mm.dx, Y = sv - CY - mm.dy;
                    s += scene_static(CX + ca * X + sa * Y, CY - sa * X + ca * Y);
                }
            }
            int site = (v & 1) * 2 + (u & 1);
            double x = 0.25 * s * cg[site];
            if (x < 0) x = 0;
            if (alpha > 0 || beta > 0) x += sqrt(alpha * x + beta) * rng_gauss();
            double o = x + BLACK;
            if (o < 0) o = 0;
            if (o > WHITE) o = WHITE;
            raw[(size_t)v * RW + u] = (uint16_t)lrint(o);
        }
}

/* -------------------------------------------------------------- source */
typedef struct { uint16_t *frames[PS_MAX_FRAMES]; } mem_src;

static int mem_read(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    mem_src *s = (mem_src *)ctx;
    for (unsigned r = 0; r < rows; ++r) {
        int y = y0 + (int)r;
        while (y < 0) y += 2;
        while (y >= RH) y -= 2;
        memcpy(dst + (size_t)r * RW, s->frames[frame] + (size_t)y * RW, RW * sizeof(uint16_t));
    }
    return 0;
}

static uint32_t fake_ticks(void *ctx) { (void)ctx; static uint32_t t; return t += 3; }
static unsigned cancel_calls, cancel_limit;
static int on_cancelled(void *ctx) { (void)ctx; return cancel_limit && ++cancel_calls > cancel_limit; }
static unsigned last_progress;
static void on_progress(void *ctx, unsigned pm) { (void)ctx; last_progress = pm; }

/* ---------------------------------------------------------------- case */
typedef struct {
    const char *name;
    unsigned frames;
    motion_t mot[8];
    double alpha, beta;          /* noise (0 = none) */
    int give_noise;              /* pass alpha/beta in params instead of estimating */
    int field_model;
    int search;
    int with_obj;
    double limit;                /* RMS requirement, raw px */
    unsigned cancel_after;       /* > 0: hal.cancelled() fires after that many calls */
    unsigned expect_invalid;     /* bit mask of frames that must come out invalid */
} case_t;

static uint8_t *arena_mem;
static double last_beta;          /* beta estimate of the last run_case, DN^2 */
static const size_t ARENA = 64u << 20;

static int in_object(const motion_t *m, double x, double y)
{
    /* points near the object in the reference or in the frame are excluded from the score */
    double d0 = hypot(x - obj_x, y - obj_y);
    double d1 = hypot(x - obj_x - m->mx, y - obj_y - m->my);
    return d0 < obj_r + 140 || d1 < obj_r + 140;
}

static int run_case(const case_t *tc, double *worst_out)
{
    mem_src src;
    ps_frame_info info[PS_MAX_FRAMES];
    memset(&src, 0, sizeof(src));
    memset(info, 0, sizeof(info));
    for (unsigned f = 0; f < tc->frames; ++f) {
        src.frames[f] = (uint16_t *)malloc((size_t)RW * RH * 2);
        rng_s = 0x1234567ull + 7919ull * f + (uint64_t)(tc->alpha * 1000);
        render(src.frames[f], &tc->mot[f], tc->alpha, tc->beta, tc->with_obj);
        ps_frame_info *fi = &info[f];
        fi->raw_width = RW; fi->raw_height = RH;
        fi->left = LEFT; fi->top = TOP; fi->width = AW; fi->height = AH;
        for (int c = 0; c < 4; ++c) { fi->black[c] = BLACK; fi->wb_q10[c] = 1024; }
        fi->white = WHITE;
        fi->iso = tc->alpha > 2 ? 1600 : 100;
        fi->exposure_num = 1; fi->exposure_den = 100;
        fi->orientation = 1;
    }
    ps_params p;
    memset(&p, 0, sizeof(p));
    p.algorithm = tc->search > 4 ? PS_ALG_HANDHELD : PS_ALG_ADAPTIVE;
    p.scale = 1;
    p.motion = PS_MOTION_AUTO;
    p.grid_step = 128;
    p.patch = 32;
    p.search = (uint16_t)tc->search;
    p.ica_iterations = 4;
    p.field_model = (uint8_t)tc->field_model;
    p.k_detail_q12 = 1229; p.k_denoise_q12 = 3 << 12; p.d_tr_q12 = 60 << 12;
    p.k_stretch_q12 = 4 << 12; p.k_shrink_q12 = 2 << 12;
    p.rob_t_q12 = 492; p.rob_s1_q12 = 2 << 12; p.rob_s2_q12 = 12 << 12; p.rob_mt_q8 = 205;
    if (tc->give_noise) {
        p.noise_alpha_q16 = (uint32_t)lrint(tc->alpha * 65536);
        p.noise_beta_q8 = (uint32_t)lrint(tc->beta * 256);
    }

    static ps_job job;
    static ps_profile prof;
    memset(&job, 0, sizeof(job));
    memset(&prof, 0, sizeof(prof));
    ps_arena arena;
    ps_arena_init(&arena, arena_mem, ARENA);
    job.params = &p;
    job.frames = tc->frames;
    job.info = info;
    job.source.ctx = &src;
    job.source.read_rows = mem_read;
    job.hal.ticks_us = fake_ticks;
    job.hal.progress = on_progress;
    job.hal.cancelled = on_cancelled;
    cancel_calls = 0;
    cancel_limit = tc->cancel_after;
    job.arena = &arena;
    job.profile = &prof;
    int fail = 0;
    if (ps_job_prepare(&job) != PS_OK) { printf("  ps_job_prepare failed\n"); fail = 1; goto out; }
    size_t need = ps_align_memory(&p, tc->frames, info);
    int rc = ps_align(&job);
    if (tc->cancel_after) {
        printf("  %-14s cancel after %u polls: rc=%d (expect %d), arena used after=%zu\n", tc->name,
               tc->cancel_after, rc, PS_ERR_CANCELLED, arena.used);
        if (rc != PS_ERR_CANCELLED) fail = 1;
        *worst_out = 0;
        goto out;
    }
    /* frames_aligned: every frame not expected invalid, the reference included; with none
     * besides the reference ps_align must return PS_ERR_ALIGN (the glue then saves nothing). */
    unsigned want_aligned = tc->frames;
    for (unsigned f = 1; f < tc->frames; ++f) want_aligned -= (tc->expect_invalid >> f) & 1u;
    if (job.frames_aligned != want_aligned) {
        printf("  frames_aligned %u, expected %u\n", job.frames_aligned, want_aligned);
        fail = 1;
    }
    if (want_aligned == 1) {
        printf("  %-14s rc=%d (expect %d), frames_aligned=%u/%u\n", tc->name, rc, PS_ERR_ALIGN,
               job.frames_aligned, tc->frames);
        if (rc != PS_ERR_ALIGN) fail = 1;
        for (unsigned f = 1; f < tc->frames; ++f)
            if (job.field[f].valid) { printf("    frame %u should be invalid\n", f); fail = 1; }
        *worst_out = 0;
        goto out;
    }
    if (rc != PS_OK) { printf("  ps_align rc=%d\n", rc); fail = 1; goto out; }
    if (arena.peak > need) { printf("  arena peak %zu > ps_align_memory %zu\n", arena.peak, need); fail = 1; }
    ps_state *st = (ps_state *)job.state;
    last_beta = st->noise.beta_q8 / 256.0;
    printf("  %-14s noise alpha=%.3f beta=%.2f (truth %.2f %.2f) snr=%.1f  mem=%zu KB (bound %zu KB) progress=%u\n",
           tc->name, st->noise.alpha_q16 / 65536.0, st->noise.beta_q8 / 256.0, tc->alpha, tc->beta,
           st->snr_q8 / 256.0, arena.peak >> 10, need >> 10, last_progress);
    if (last_progress != 400) { printf("  progress did not reach 400\n"); fail = 1; }

    double worst = 0;
    for (unsigned f = 0; f < tc->frames; ++f) {
        ps_field *fl = &job.field[f];
        double se = 0, mx = 0;
        int cnt = 0;
        for (int j = 0; j < 7; ++j)
            for (int i = 0; i < 9; ++i) {
                int x = LEFT + 40 + i * (AW - 80) / 8, y = TOP + 40 + j * (AH - 80) / 6;
                if (tc->with_obj && in_object(&tc->mot[f], x, y)) continue;
                double tx, ty, rx, ry;
                truth_d(&tc->mot[f], x, y, &tx, &ty);
                truth_d(&tc->mot[0], x, y, &rx, &ry);
                tx -= rx; ty -= ry;                  /* relative to the reference */
                int32_t ex, ey;
                ps_field_eval(fl, x, y, &ex, &ey);
                double e2 = (ex / 256.0 - tx) * (ex / 256.0 - tx) + (ey / 256.0 - ty) * (ey / 256.0 - ty);
                se += e2;
                if (sqrt(e2) > mx) mx = sqrt(e2);
                ++cnt;
            }
        double rms = sqrt(se / cnt);
        int32_t a, b, c, d;
        ps_field_bounds(fl, &a, &b, &c, &d);
        double tdx, tdy;
        truth_d(&tc->mot[f], CX, CY, &tdx, &tdy);
        printf("    frame %u truth (%+.3f,%+.3f)  t=(%+.3f,%+.3f) A=(%d %d %d %d)  rms=%.4f max=%.4f px  "
               "nodes %u/%u valid=%u spread=%.2f res=%.3f\n",
               f, tdx, tdy, fl->affine_q16[4] / 256.0, fl->affine_q16[5] / 256.0, fl->affine_q16[0],
               fl->affine_q16[1], fl->affine_q16[2], fl->affine_q16[3], rms, mx,
               job.align_stats[f].nodes_accepted, job.align_stats[f].nodes_total, fl->valid,
               fl->spread_q8 / 256.0, fl->residual_q8 / 256.0);
        if (tc->expect_invalid & (1u << f)) {
            if (fl->valid) { printf("    frame %u should be invalid\n", f); fail = 1; }
            continue;
        }
        if (!fl->valid) fail = 1;
        if (f == 0 && (a || b || c || d)) { printf("    reference field not zero\n"); fail = 1; }
        if (rms > worst) worst = rms;
        if (rms >= tc->limit) fail = 1;
    }
    printf("    profile: estimate %llu normalize %llu align %llu read %llu (fake ticks), read calls %u\n",
           (unsigned long long)prof.stage_us[PS_STAGE_ESTIMATE], (unsigned long long)prof.stage_us[PS_STAGE_NORMALIZE],
           (unsigned long long)prof.stage_us[PS_STAGE_ALIGN], (unsigned long long)prof.stage_us[PS_STAGE_READ],
           prof.read_calls);
    *worst_out = worst;
out:
    for (unsigned f = 0; f < tc->frames; ++f) free(src.frames[f]);
    return fail;
}

static int test_eval_helpers(void)
{
    /* ps_field_eval on a hand-built field: bilinear interpolation and edge clamping */
    static uint8_t mem[1 << 16];
    ps_arena a;
    ps_field f;
    ps_arena_init(&a, mem, sizeof(mem));
    if (ps_field_alloc(&f, &a, 3, 2, 100, 10, 20, 110, 70)) return 1;
    for (int k = 0; k < 6; ++k) { f.dx_q8[k] = k * 256; f.dy_q8[k] = -k * 128; }
    int32_t dx, dy;
    ps_field_eval(&f, 10, 20, &dx, &dy);
    if (dx != 0 || dy != 0) return 2;
    ps_field_eval(&f, 60, 20, &dx, &dy);           /* halfway between node 0 and 1 */
    if (dx != 128 || dy != -64) return 3;
    ps_field_eval(&f, 60, 70, &dx, &dy);           /* centre of the first cell */
    if (dx != (0 + 256 + 768 + 1024) / 4 || dy != -(0 + 128 + 384 + 512) / 4) return 4;
    ps_field_eval(&f, 1000, 1000, &dx, &dy);       /* clamped to the last node */
    if (dx != 5 * 256 || dy != -5 * 128) return 5;
    ps_field_eval(&f, -50, -50, &dx, &dy);
    if (dx != 0 || dy != 0) return 6;
    int32_t a0, a1, b0, b1;
    ps_field_bounds(&f, &a0, &a1, &b0, &b1);
    if (a0 != 0 || a1 != 1280 || b0 != -640 || b1 != 0) return 7;
    return 0;
}

int main(void)
{
    int fails = 0;
    int e = test_eval_helpers();
    printf("field eval helpers: %s (%d)\n", e ? "FAIL" : "ok", e);
    fails += e != 0;

    arena_mem = (uint8_t *)malloc(ARENA);
    scene_init();

    const motion_t ps4[5] = {
        { 0.00, 0.00, 0, 0, 0, 0 }, { 0.48, 0.03, 0, 0, 0, 0 }, { 0.51, 0.47, 0, 0, 0, 0 },
        { 0.02, 0.49, 0, 0, 0, 0 }, { -1.27, 0.76, 0, 0, 0, 0 },
    };
    case_t cases[12];
    int nc = 0;
    memset(cases, 0, sizeof(cases));
    cases[nc] = (case_t){ "noise-free", 5, { { 0 } }, 0, 0, 0, 2, 4, 0, 0.05, 0, 0 };
    memcpy(cases[nc].mot, ps4, sizeof(ps4)); ++nc;
    cases[nc] = (case_t){ "ISO100", 5, { { 0 } }, 0.5, 9, 0, 2, 4, 0, 0.05, 0, 0 };
    memcpy(cases[nc].mot, ps4, sizeof(ps4)); ++nc;
    cases[nc] = (case_t){ "ISO100-model0", 5, { { 0 } }, 0.5, 9, 0, 0, 2, 0, 0.05, 0, 0 };
    memcpy(cases[nc].mot, ps4, sizeof(ps4)); ++nc;
    cases[nc] = (case_t){ "ISO1600", 5, { { 0 } }, 8.0, 100, 0, 2, 4, 0, 0.15, 0, 0 };
    memcpy(cases[nc].mot, ps4, sizeof(ps4)); ++nc;
    cases[nc] = (case_t){ "affine", 3, { { 0 } }, 0.5, 9, 1, 1, 4, 0, 0.05, 0, 0 };
    cases[nc].mot[1] = (motion_t){ 0.30, -0.20, 0.01, 0, 0, 0 };
    cases[nc].mot[2] = (motion_t){ -0.62, 0.41, -0.01, 0, 0, 0 };
    ++nc;
    cases[nc] = (case_t){ "moving-object", 3, { { 0 } }, 0.5, 9, 0, 2, 4, 1, 0.06, 0, 0 };
    cases[nc].mot[1] = (motion_t){ 0.48, 0.03, 0, 1, 7.0, -5.0 };
    cases[nc].mot[2] = (motion_t){ -0.27, 0.52, 0, 1, -9.0, 4.0 };
    ++nc;
    cases[nc] = (case_t){ "handheld", 3, { { 0 } }, 0.5, 9, 0, 2, 16, 0, 0.05, 0, 0 };
    cases[nc].mot[1] = (motion_t){ -9.37, 6.81, 0.02, 0, 0, 0 };
    cases[nc].mot[2] = (motion_t){ 21.30, -13.62, -0.02, 0, 0, 0 };
    ++nc;

    cases[nc] = (case_t){ "cancel", 3, { { 0 } }, 0.5, 9, 0, 2, 4, 0, 1.0, 25, 0 };
    ++nc;
    /* frame 2 sees an unrelated part of the scene (far outside the search range) */
    cases[nc] = (case_t){ "unrelated", 3, { { 0 } }, 0.5, 9, 0, 2, 4, 0, 0.05, 0, 4u };
    cases[nc].mot[1] = (motion_t){ 0.25, -0.75, 0, 0, 0, 0 };
    cases[nc].mot[2] = (motion_t){ 211.0, -157.0, 0, 0, 0, 0 };
    ++nc;
    /* no frame besides the reference aligns: PS_ERR_ALIGN, frames_aligned 1 */
    cases[nc] = (case_t){ "none-aligned", 3, { { 0 } }, 0.5, 9, 0, 2, 4, 0, 0.05, 0, 6u };
    cases[nc].mot[1] = (motion_t){ -187.0, 143.0, 0, 0, 0, 0 };
    cases[nc].mot[2] = (motion_t){ 211.0, -157.0, 0, 0, 0, 0 };
    ++nc;

    for (int i = 0; i < nc; ++i) {
        double worst = 0;
        int f = run_case(&cases[i], &worst);
        printf("%s: %s, worst frame RMS %.4f raw px (limit %.3f)\n", cases[i].name, f ? "FAIL" : "ok", worst,
               cases[i].limit);
        fails += f;
    }

    /* Noise model with a dark flat patch: the dark-signal fit must recover beta, which the
     * line through the bright, textured bins overestimates (255 DN^2 at ISO 100 above). */
    {
        static const struct { const char *name; double alpha, beta, lo, hi; } nzc[2] = {
            { "dark-beta ISO100", 0.5, 9.0, 3.0, 20.0 },
            { "dark-beta ISO1600", 8.0, 100.0, 40.0, 220.0 },
        };
        scene_dark_patch = 1;
        for (int i = 0; i < 2; ++i) {
            case_t c;
            memset(&c, 0, sizeof(c));
            c.name = nzc[i].name; c.frames = 2; c.alpha = nzc[i].alpha; c.beta = nzc[i].beta;
            c.field_model = 2; c.search = 4; c.limit = 1.0;
            c.mot[1] = (motion_t){ 0.48, 0.03, 0, 0, 0, 0 };
            double worst = 0;
            int f = run_case(&c, &worst);
            double b = last_beta;
            if (b < nzc[i].lo || b > nzc[i].hi) f = 1;
            printf("%s: %s, beta %.2f (truth %.1f, accepted %.0f..%.0f)\n", c.name, f ? "FAIL" : "ok", b,
                   nzc[i].beta, nzc[i].lo, nzc[i].hi);
            fails += f;
        }
        scene_dark_patch = 0;
    }
    free(arena_mem);
    printf("%s\n", fails ? "test_core_align: FAILED" : "test_core_align: OK");
    return fails ? 1 : 0;
}
