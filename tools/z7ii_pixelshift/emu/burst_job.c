/* SPDX-License-Identifier: MIT */
/*
 * Portable test job for the emulator harness (see burst_job.h). Integer code only, no libc,
 * so it builds freestanding for the bare-metal ARM image and unchanged for the host.
 *
 * Burst: raw 288 x 208, active area left 16, top 8, 256 x 192, RGGB, black 1008, white 16383.
 * Scene: piecewise constant on a 0.5 raw px grid (gradient, value noise, disc, slanted edge,
 * stripes), so every frame is an exact box-filtered sample at half-pixel displacements.
 * Frames: 4 (1 px pattern, plus a 0.5 px error on frames 2 and 3 that the alignment has to
 * find) or 16 (1 px x half-pixel pattern), Gaussian-like noise sigma^2 = x/2 + 16 from a
 * fixed-seed xorshift generator.
 * Output: FNV-1a 64 of the RGB rows (u16 little endian), of the mask rows and of the fields.
 * Scheduling: the longest interval between two hal.yield calls and between two
 * hal.cancelled calls (from ps_job_prepare to the end of ps_merge), in ticks.
 * Stack: on the bare-metal target the high-water mark of each core entry is printed as a
 * STACK line (not compared with the host). 8 and 32 frames repeat the 4- and 16-frame
 * patterns.
 * Build-time options for emu/yield_gap.sh (the default build is the burst above):
 * EMU_ACT_W / EMU_ACT_H (active area), EMU_TILE (scene repeats every 512 raw px, so its
 * features stay inside a large frame), EMU_GRID_DEFAULT (ps_params_default grid step, not
 * 128) and EMU_CASES (case list initialiser).
 * Lens: a NikonNEFInfo block with the Z72_0027.NEF coefficients goes through
 * ps_lens_shot_parse and ps_lens_opcode_list3_shot; the double bit patterns made with integer
 * arithmetic and the OpcodeList3 hash must match the host.
 */
#include "burst_job.h"

#include "ps_core.h"
#include "ps_fixed.h"
#include "ps_internal.h"   /* ps_field_eval */
#include "ps_lens.h"

#ifdef EMU_SMP
#include "ps_assist.h"
extern int emu_start_helper(void);
static _Alignas(64) ps_assist assist;
static unsigned claimed;

void emu_helper_loop(void)
{
    for (;;) {
        if (ps_assist_try(&assist)) __atomic_fetch_add(&claimed, 1u, __ATOMIC_RELAXED);
        else __asm__ volatile("yield");
    }
}
#endif

#ifndef EMU_ACT_W
#define EMU_ACT_W 256
#endif
#ifndef EMU_ACT_H
#define EMU_ACT_H 192
#endif
enum { ACT_L = 16, ACT_T = 8, ACT_W = EMU_ACT_W, ACT_H = EMU_ACT_H, RAW_W = ACT_W + 32,
       RAW_H = ACT_H + 16, BLACK = 1008 };

typedef struct emu_ctx {
    const emu_plat *plat;
    uint16_t *frames[PS_MAX_FRAMES];
    uint64_t rgb_hash, mask_hash;
    uint32_t rgb_rows, mask_rows, next_row;
    int order_ok;
} emu_ctx;

/* ------------------------------------------------------------------ output */

static void out(const emu_ctx *c, const char *s) { c->plat->puts(s); }

static void put_u64(const emu_ctx *c, uint64_t v)
{
    static const uint64_t p10[20] = {
        10000000000000000000ull, 1000000000000000000ull, 100000000000000000ull,
        10000000000000000ull, 1000000000000000ull, 100000000000000ull, 10000000000000ull,
        1000000000000ull, 100000000000ull, 10000000000ull, 1000000000ull, 100000000ull,
        10000000ull, 1000000ull, 100000ull, 10000ull, 1000ull, 100ull, 10ull, 1ull};
    char buf[24];
    unsigned n = 0;
    for (unsigned i = 0; i < 20; ++i) {
        unsigned d = 0;
        while (v >= p10[i]) { v -= p10[i]; ++d; }      /* no division: no libgcc on ARM */
        if (d || n || i == 19) buf[n++] = (char)('0' + d);
    }
    buf[n] = 0;
    out(c, buf);
}

static void put_hex64(const emu_ctx *c, uint64_t v)
{
    char buf[17];
    for (int i = 15; i >= 0; --i) {
        unsigned d = (unsigned)(v & 15u);
        buf[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v >>= 4;
    }
    buf[16] = 0;
    out(c, buf);
}

static void put_s32(const emu_ctx *c, int32_t v)
{
    if (v < 0) { out(c, "-"); put_u64(c, (uint64_t)(-(int64_t)v)); }
    else put_u64(c, (uint64_t)v);
}

static uint64_t fnv_bytes(uint64_t h, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

static uint64_t fnv_u16(uint64_t h, const uint16_t *v, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        h ^= (uint8_t)(v[i] & 0xffu); h *= 1099511628211ull;
        h ^= (uint8_t)(v[i] >> 8);    h *= 1099511628211ull;
    }
    return h;
}

static uint64_t fnv_u32(uint64_t h, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) { h ^= (uint8_t)(v >> (8 * i)); h *= 1099511628211ull; }
    return h;
}

/* ------------------------------------------------------------------ scene */

static uint32_t hash2(int32_t a, int32_t b)
{
    uint32_t h = (uint32_t)a * 0x9e3779b1u ^ (uint32_t)b * 0x85ebca77u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}

/* Value noise on a 16-cell lattice, -1024..1023. u, v may be negative. */
static int32_t vnoise(int32_t u, int32_t v)
{
    int32_t iu = u >> 4, iv = v >> 4;            /* floor (arithmetic shift) */
    int32_t fu = u & 15, fv = v & 15;
    int32_t a = (int32_t)(hash2(iu, iv) & 2047u) - 1024, b = (int32_t)(hash2(iu + 1, iv) & 2047u) - 1024;
    int32_t c = (int32_t)(hash2(iu, iv + 1) & 2047u) - 1024, d = (int32_t)(hash2(iu + 1, iv + 1) & 2047u) - 1024;
    int32_t top = a * (16 - fu) + b * fu, bot = c * (16 - fu) + d * fu;
    return (top * (16 - fv) + bot * fv) / 256;   /* constant divisor: no runtime divide */
}

/* Scene value of channel ch (0 R, 1 G, 2 B) on half-pixel cell (u, v), black subtracted DN. */
static int32_t scene(int32_t u, int32_t v, unsigned ch)
{
    static const int32_t gain[3] = {5, 8, 4};
#ifdef EMU_TILE
    u &= 1023;
    v &= 1023;
#endif
    int32_t val = 1800 + 3 * u + 2 * v + (int32_t)ch * 300;
    val += vnoise(u, v) * gain[ch] / 4;
    int32_t du = u - 300, dv = v - 200;
    if (du * du + dv * dv < 90 * 90) val += ch == 0 ? 4000 : (ch == 1 ? -900 : -400);
    if (u * 60 + v * 7 > 60 * 380 && v > 220) val += 3000;               /* slanted edge */
    if (u > 40 && u < 200 && v > 240 && v < 360)
        val += (((u * 5 + v) >> 3) & 1) ? 1400 : -1400;                    /* fine stripes */
    if (u > 360 && u < 480 && v > 40 && v < 140)
        val += ((u >> 2) & 1) * 2200;                                       /* 2 px bars    */
    if (val < 0) val = 0;
    if (val > 14000) val = 14000;
    return val;
}

static uint32_t xs32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}

/* d_q8: displacement of the frame (q_n = q + d_n), multiple of 128 (half pixel). */
static void make_frame(uint16_t *dst, int32_t dx_q8, int32_t dy_q8, uint32_t seed)
{
    int32_t hx = dx_q8 / 128, hy = dy_q8 / 128;  /* half-pixel units, exact */
    uint32_t rng = seed * 2654435761u + 12345u;
    for (int32_t y = 0; y < RAW_H; ++y)
        for (int32_t x = 0; x < RAW_W; ++x) {
            unsigned ch = (unsigned)((x & 1) + (y & 1));       /* 0 R, 1 G, 2 B */
            int32_t pu = 2 * x - hx, pv = 2 * y - hy;          /* centre (half px) of p - d */
            int32_t s = scene(pu - 1, pv - 1, ch) + scene(pu, pv - 1, ch) +
                        scene(pu - 1, pv, ch) + scene(pu, pv, ch);
            s = (s + 2) / 4;
            uint32_t sigma = ps_isqrt32((uint32_t)s / 2u + 16u);
            int32_t g = 0;
            for (unsigned k = 0; k < 6; ++k) g += (int32_t)(xs32(&rng) >> 20);   /* 0..4095 */
            g -= 6 * 2048;                                    /* var 6 * 4096^2/12 = 4096^2/2 */
            int32_t n = (int32_t)sigma * g / 2896;            /* ~ N(0, sigma^2)        */
            int32_t v = s + BLACK + n;
            if (v < 0) v = 0;
            if (v > 16383) v = 16383;
            dst[(size_t)y * RAW_W + (size_t)x] = (uint16_t)v;
        }
}

/* ------------------------------------------------------------ core glue */

static int read_rows(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    emu_ctx *c = ctx;
    for (unsigned r = 0; r < rows; ++r) {
        int y = y0 + (int)r;
        if (y < 0) y = y & 1;                                     /* same CFA parity */
        if (y >= RAW_H) y = RAW_H - 2 + (y & 1);
        const uint16_t *s = c->frames[frame] + (size_t)y * RAW_W;
        uint16_t *d = dst + (size_t)r * RAW_W;
        for (unsigned x = 0; x < RAW_W; ++x) d[x] = s[x];
    }
    return 0;
}

static uint32_t g_ticks_per_s;
static uint64_t (*g_ticks)(void);

static uint32_t ticks_us(void *ctx)
{
    (void)ctx;
    if (!g_ticks || !g_ticks_per_s) return 0;
    uint64_t t = g_ticks();
    uint64_t sec = ps_udiv64(t, g_ticks_per_s), rem = t - sec * g_ticks_per_s;
    return (uint32_t)(sec * 1000000u + ps_udiv64(rem * 1000000u, g_ticks_per_s));
}

/* Scheduling probes: longest interval (ticks) between two yields and between two cancel
 * checks; the job never cancels. */
static uint64_t g_yield_last, g_yield_gap, g_poll_last, g_poll_gap;
static uint32_t g_yields;

static void gap_note(uint64_t *last, uint64_t *gap)
{
    if (!g_ticks) return;
    uint64_t t = g_ticks();
    if (t - *last > *gap) *gap = t - *last;
    *last = t;
}

static int no_cancel(void *ctx)
{
    (void)ctx;
    gap_note(&g_poll_last, &g_poll_gap);
    return 0;
}

static void note_yield(void *ctx)
{
    (void)ctx;
    gap_note(&g_yield_last, &g_yield_gap);
    ++g_yields;
}
static void no_progress(void *ctx, unsigned pm) { (void)ctx; (void)pm; }

static uint32_t g_out_width;

/* emit_rows gets whole rows of out_width * 3 samples, rows in order. */
static int emit_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    emu_ctx *c = ctx;
    if (y0 != c->next_row) c->order_ok = 0;
    c->next_row = y0 + rows;
    c->rgb_rows += rows;
    c->rgb_hash = fnv_u16(c->rgb_hash, rgb, (size_t)rows * g_out_width * 3u);
    return 0;
}

static int emit_mask(void *ctx, uint32_t y0, uint32_t rows, const uint8_t *mask)
{
    emu_ctx *c = ctx;
    (void)y0;
    c->mask_rows += rows;
    c->mask_hash = fnv_bytes(c->mask_hash, mask, (size_t)rows * g_out_width);
    return 0;
}

/* --------------------------------------------------------------- cases */

typedef struct emu_case {
    const char *name;
    enum ps_algorithm alg;
    unsigned frames, scale;
} emu_case;

static const emu_case CASES[] = {
#ifdef EMU_CASES
    EMU_CASES
#else
    {"fast_f4_s1", PS_ALG_FAST, 4, 1},
    {"adaptive_f4_s1", PS_ALG_ADAPTIVE, 4, 1},
    {"fast_f16_s2", PS_ALG_FAST, 16, 2},
    {"adaptive_f16_s2", PS_ALG_ADAPTIVE, 16, 2},
#endif
};

static const char *STAGE_NAMES[PS_STAGE_COUNT] = {
    "read", "normalize", "estimate", "align", "kernel", "robust", "accumulate", "normalize_out", "write"};

static void nominal(unsigned frames, unsigned n, int32_t *dx, int32_t *dy, int32_t *tx, int32_t *ty)
{
    static const int32_t full[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};   /* sensor command, px */
    static const int32_t half[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};   /* half px          */
    unsigned a = n & 3u, h = (n >> 2) & 3u;
    int32_t cx = full[a][0] * 256, cy = full[a][1] * 256;
    if (frames >= 16) { cx += half[h][0] * 128; cy += half[h][1] * 128; }   /* 8, 32: repeats */
    *dx = -cx; *dy = -cy;                                    /* +1 px command -> d = -1 px */
    *tx = *dx; *ty = *dy;
    if (frames == 4 && n == 2) *tx += 128;                   /* truth 0.5 px off nominal */
    if (frames == 4 && n == 3) *ty -= 128;
}

static int run_case(emu_ctx *c, const emu_case *k, uint8_t *mem, size_t mem_size)
{
    const emu_plat *p = c->plat;
    uint8_t *cur = mem, *end = mem + mem_size;
    size_t frame_bytes = (size_t)RAW_W * RAW_H * 2u;
    static ps_frame_info info[PS_MAX_FRAMES];
    static ps_job job;
    ps_params prm;
    ps_profile prof;
    int32_t tdx[PS_MAX_FRAMES], tdy[PS_MAX_FRAMES];

    ps_zero(&job, sizeof job);
    ps_zero(&prof, sizeof prof);
    ps_params_default(&prm, k->alg, k->scale);
#ifndef EMU_GRID_DEFAULT
    prm.grid_step = 128;                         /* same as the desktop small bursts */
#endif

    for (unsigned n = 0; n < k->frames; ++n) {
        ps_frame_info *f = &info[n];
        ps_zero(f, sizeof *f);
        f->raw_width = RAW_W; f->raw_height = RAW_H;
        f->left = ACT_L; f->top = ACT_T; f->width = ACT_W; f->height = ACT_H;
        for (unsigned q = 0; q < 4; ++q) f->black[q] = BLACK;
        f->white = 16383;
        f->wb_q10[0] = 2048; f->wb_q10[1] = 1024; f->wb_q10[2] = 1024; f->wb_q10[3] = 1600;
        f->iso = 100; f->exposure_num = 1; f->exposure_den = 100; f->orientation = 1;
        nominal(k->frames, n, &job.init_dx_q8[n], &job.init_dy_q8[n], &tdx[n], &tdy[n]);
        if ((size_t)(end - cur) < frame_bytes) return PS_ERR_MEMORY;
        c->frames[n] = (uint16_t *)cur;
        cur += (frame_bytes + 63u) & ~(size_t)63u;
        make_frame(c->frames[n], tdx[n], tdy[n], n + 1u);
    }

    job.params = &prm;
    job.reuse_rows = 1;                     /* same arena policy as advanced.h */
    job.frames = k->frames;
    job.info = info;
    job.source.ctx = c; job.source.read_rows = read_rows;
    job.sink.ctx = c; job.sink.emit_rows = emit_rows; job.sink.emit_mask = emit_mask;
    job.hal.ctx = c; job.hal.ticks_us = ticks_us; job.hal.cancelled = no_cancel;
    job.hal.progress = no_progress; job.hal.yield = note_yield;
    job.profile = &prof;
#ifdef EMU_SMP
    job.assist = &assist;
    unsigned before = __atomic_load_n(&claimed, __ATOMIC_RELAXED);
#endif

    size_t need = ps_job_memory(&prm, k->frames, info);
    if (!need || (size_t)(end - cur) < need) return PS_ERR_MEMORY;
    ps_arena arena;
    ps_arena_init(&arena, cur, need);
    job.arena = &arena;

    c->rgb_hash = c->mask_hash = 1469598103934665603ull;
    c->rgb_rows = c->mask_rows = c->next_row = 0;
    c->order_ok = 1;

    uint64_t t0 = p->ticks ? p->ticks() : 0;
    g_yield_last = g_poll_last = t0;
    g_yield_gap = g_poll_gap = 0;
    g_yields = 0;
    uint32_t st_top = p->stack_paint ? p->stack_paint() : 0, st_prep = 0, st_align = 0, st_merge = 0;
    int rc = ps_job_prepare(&job);
    if (p->stack_used) st_prep = p->stack_used(st_top);
    g_out_width = job.out_width;
    if (p->stack_paint) st_top = p->stack_paint();
    if (rc == PS_OK) rc = ps_align(&job);
    if (p->stack_used) st_align = p->stack_used(st_top);
    uint64_t t1 = p->ticks ? p->ticks() : 0;
    if (p->stack_paint) st_top = p->stack_paint();
    if (rc == PS_OK) rc = ps_merge(&job);
    if (p->stack_used) st_merge = p->stack_used(st_top);
    uint64_t t2 = p->ticks ? p->ticks() : 0;
#ifdef EMU_SMP
    unsigned count = __atomic_load_n(&claimed, __ATOMIC_RELAXED) - before;
    out(c, "HELPER "); out(c, k->name); out(c, " slices="); put_u64(c, count); out(c, "\n");
    if (!count || ps_assist_state(&assist) != PS_IDLE || arena.peak > need) return PS_ERR_ARGS;
#endif
    if (t2 - g_yield_last > g_yield_gap) g_yield_gap = t2 - g_yield_last;
    if (t2 - g_poll_last > g_poll_gap) g_poll_gap = t2 - g_poll_last;

    uint64_t fh = 1469598103934665603ull;
    unsigned valid = 0;
    for (unsigned n = 0; n < k->frames; ++n) {
        const ps_field *f = &job.field[n];
        valid += f->valid ? 1u : 0u;
        fh = fnv_u32(fh, f->valid);
        fh = fnv_u32(fh, f->nodes_x);
        fh = fnv_u32(fh, f->nodes_y);
        for (unsigned i = 0; i < 6; ++i) fh = fnv_u32(fh, (uint32_t)f->affine_q16[i]);
        uint32_t nn = f->dx_q8 ? f->nodes_x * f->nodes_y : 0;
        for (uint32_t i = 0; i < nn; ++i) {
            fh = fnv_u32(fh, (uint32_t)f->dx_q8[i]);
            fh = fnv_u32(fh, (uint32_t)f->dy_q8[i]);
            fh = fnv_u32(fh, f->confidence[i]);
        }
    }

    out(c, "HASH "); out(c, k->name);
    out(c, " status="); put_u64(c, (uint64_t)rc);
    out(c, " out="); put_u64(c, job.out_width); out(c, "x"); put_u64(c, job.out_height);
    out(c, " rows="); put_u64(c, c->rgb_rows);
    out(c, " order="); put_u64(c, (uint64_t)c->order_ok);
    out(c, " valid="); put_u64(c, valid);
    out(c, " arena_need="); put_u64(c, need);
    out(c, " arena_peak="); put_u64(c, arena.peak);
    out(c, " rgb="); put_hex64(c, c->rgb_hash);
    out(c, " mask="); put_hex64(c, c->mask_hash);
    out(c, " field="); put_hex64(c, fh);
    out(c, "\n");
    /* Measured vs true displacement at the active-area centre, Q8 (1/256 raw px). */
    for (unsigned n = 1; n < k->frames && n < 4u; ++n) {
        int32_t mx = 0, my = 0;
        if (job.field[n].valid && job.field[n].dx_q8)
            ps_field_eval(&job.field[n], ACT_L + ACT_W / 2, ACT_T + ACT_H / 2, &mx, &my);
        out(c, "HASH "); out(c, k->name); out(c, " frame="); put_u64(c, n);
        out(c, " measured_q8="); put_s32(c, mx); out(c, ","); put_s32(c, my);
        out(c, " truth_q8="); put_s32(c, tdx[n]); out(c, ","); put_s32(c, tdy[n]);
        out(c, "\n");
    }
    if (p->stack_used) {
        /* Bytes of stack below the caller of each core entry, callbacks of this harness
         * included (emu/stack_hwm.sh compares them with the static bound). */
        out(c, "STACK "); out(c, k->name);
        out(c, " prepare="); put_u64(c, st_prep);
        out(c, " align="); put_u64(c, st_align);
        out(c, " merge="); put_u64(c, st_merge);
        out(c, "\n");
    }
    if (p->ticks_per_s) {
        out(c, "TIME "); out(c, k->name);
        out(c, " freq="); put_u64(c, p->ticks_per_s);
        out(c, " align_ticks="); put_u64(c, t1 - t0);
        out(c, " merge_ticks="); put_u64(c, t2 - t1);
        out(c, " yield_gap_ticks="); put_u64(c, g_yield_gap);
        out(c, " yields="); put_u64(c, g_yields);
        out(c, " cancel_gap_ticks="); put_u64(c, g_poll_gap);
        for (unsigned s = 0; s < PS_STAGE_COUNT; ++s) {
            out(c, " "); out(c, STAGE_NAMES[s]); out(c, "_us="); put_u64(c, prof.stage_us[s]);
        }
        out(c, "\n");
    }
    return rc;
}

/* ------------------------------------------------------------------ lens */

/* Byte stores the compiler cannot merge: the block has fields at 2 mod 4, and the guest runs
 * with the MMU off, where unaligned word accesses fault. */
static void le16_put(uint8_t *p, uint32_t v)
{
    volatile uint8_t *q = p;
    q[0] = (uint8_t)v;
    q[1] = (uint8_t)(v >> 8);
}
static void le32_put(uint8_t *p, uint32_t v) { le16_put(p, v); le16_put(p + 2, v >> 16); }
static void rat_put(uint8_t *p, int32_t n, uint32_t d) { le32_put(p, (uint32_t)n); le32_put(p + 4, d); }

/* NikonNEFInfo as the Z 7II writes it (layout: core/ps_lens.h), Z72_0027.NEF values. */
static int run_lens(emu_ctx *c)
{
    enum { DIST = 48, VIG = DIST + 84, BYTES = VIG + 116 };
    static const uint8_t head[14] = {'N', 'i', 'k', 'o', 'n', 0, 1, 1, 0, 0, 'I', 'I', 42, 0};
    static const int32_t v[3] = {106391, -62410, 437359}, d[3] = {23127, -26435, 50080};
    uint8_t b[BYTES];
    ps_zero(b, sizeof b);
    for (unsigned i = 0; i < 14; ++i) b[i] = head[i];
    le32_put(b + 14, 8);
    le16_put(b + 18, 2);
    le16_put(b + 20, 5); le16_put(b + 22, 7); le32_put(b + 24, 84); le32_put(b + 28, DIST - 10);
    le16_put(b + 32, 6); le16_put(b + 34, 7); le32_put(b + 36, 116); le32_put(b + 40, VIG - 10);
    for (unsigned blk = 0; blk < 2; ++blk) {
        uint8_t *q = b + (blk ? VIG : DIST);
        q[0] = '0'; q[1] = '1'; q[2] = '0'; q[3] = '0'; q[4] = 1; q[5] = 1;
        rat_put(q + 8, 88474, 4096);
        le32_put(q + 16, blk ? 8u : 4u);
    }
    for (unsigned i = 0; i < 3; ++i) {
        rat_put(b + DIST + 0x14 + 8 * i, d[i], 1u << 20);
        rat_put(b + VIG + 0x24 + 16 * i, v[i], 1u << 20);
        rat_put(b + VIG + 0x2c + 16 * i, 0, 1);
    }
    rat_put(b + DIST + 0x2c, 0, 1);
    rat_put(b + DIST + 0x40, 63511, 1u << 20);
    rat_put(b + VIG + 0x14, 0, 1u << 20);
    rat_put(b + VIG + 0x1c, 0, 1);

    ps_lens_shot shot;
    uint32_t flags = ps_lens_shot_parse(b, BYTES, &shot);
    uint64_t k[PS_LENS_VIG_TERMS], kr[PS_LENS_WARP_TERMS];
    ps_zero(k, sizeof k);
    ps_zero(kr, sizeof kr);
    ps_lens_shot_vignette(&shot, k);
    ps_lens_shot_warp(&shot, kr);
    uint8_t ops[PS_DNG_OPCODE_LIST3_MAX];
    ps_urational none = {0, 0};
    uint32_t n = ps_lens_opcode_list3_shot(0, &shot, 16512, 11008, none, ops, sizeof ops);
    out(c, "HASH lens flags="); put_u64(c, flags);
    out(c, " k=");
    for (unsigned i = 0; i < 3; ++i) { put_hex64(c, k[i]); out(c, i < 2 ? "," : ""); }
    out(c, " kr=");
    for (unsigned i = 0; i < 4; ++i) { put_hex64(c, kr[i]); out(c, i < 3 ? "," : ""); }
    out(c, " opcodes="); put_u64(c, n);
    out(c, " opcode_hash="); put_hex64(c, fnv_bytes(1469598103934665603ull, ops, n));
    out(c, "\n");
    return flags == 3u && n == 4u + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1 ? PS_OK : -1;
}

int emu_run_all(const emu_plat *p, uint8_t *mem, size_t mem_size)
{
    emu_ctx c;
    ps_zero(&c, sizeof c);
    c.plat = p;
    g_ticks = p->ticks;
    g_ticks_per_s = p->ticks_per_s;
#ifdef EMU_SMP
    if (emu_start_helper()) { out(&c, "CPU_ON failed\n"); return 1; }
#endif
    int fail = 0;
    for (unsigned i = 0; i < sizeof CASES / sizeof CASES[0]; ++i)
        if (run_case(&c, &CASES[i], mem, mem_size) != PS_OK) fail = 1;
    if (run_lens(&c) != PS_OK) fail = 1;
    out(&c, fail ? "RESULT fail\n" : "RESULT ok\n");
    return fail;
}
