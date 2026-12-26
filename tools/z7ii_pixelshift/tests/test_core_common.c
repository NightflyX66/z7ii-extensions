/* SPDX-License-Identifier: MIT */
/* Unit tests for core/ps_common.c, core/ps_dng.c and the ps_fixed.h helpers.
 * Desktop test (hosted C, libm allowed). Returns 0 on success. */

/* Force the shift-subtract divide path of ps_fixed.h in this translation unit, so the code
 * that runs on a Cortex-A9 camera build is what gets tested here. */
#define PS_SOFT_DIVIDE 1

/* A second copy of the DNG writer with the byte-swap (big-endian host) path forced on, under
 * other names, to check that path produces the same file on this little-endian host. */
#define PS_DNG_TEST_FORCE_SWAP 1
#define ps_dng_header_bytes swp_dng_header_bytes
#define ps_dng_begin swp_dng_begin
#define ps_dng_rows swp_dng_rows
#define ps_dng_end swp_dng_end
#include "ps_dng.c"
#undef ps_dng_header_bytes
#undef ps_dng_begin
#undef ps_dng_rows
#undef ps_dng_end
#undef PS_DNG_TEST_FORCE_SWAP
/* ps_dng.h is already included (guarded) under the swapped names: declare the real ones. */
uint32_t ps_dng_header_bytes(const ps_dng_meta *m);
int ps_dng_begin(ps_dng_writer *w, const ps_dng_meta *m, uint8_t *scratch);
int ps_dng_rows(ps_dng_writer *w, const uint16_t *rgb, uint32_t rows);
int ps_dng_end(ps_dng_writer *w);

#include "ps_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#if defined(Z7PS_HAVE_LIBRAW) && defined(__has_include)
#if __has_include(<libraw/libraw.h>)
#include <libraw/libraw.h>
#define TEST_WITH_LIBRAW 1
#endif
#endif

/* Weak stand-ins for the per-pass memory estimates owned by ps_align.c / ps_merge.c, so this
 * test links before those files exist. The real (strong) definitions win when linked. */
__attribute__((weak)) size_t ps_align_memory(const ps_params *p, unsigned frames, const ps_frame_info *info)
{ (void)p; (void)info; return (size_t)frames * 1000u; }
__attribute__((weak)) size_t ps_merge_memory(const ps_params *p, unsigned frames, const ps_frame_info *info)
{ (void)p; (void)info; return (size_t)frames * 2000u; }

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static uint64_t rnd64(void)
{
    uint64_t x = rng_state;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    rng_state = x;
    return x;
}
/* Random value with a random bit width, so small and large magnitudes are both covered. */
static uint64_t rnd_bits(unsigned maxbits)
{
    unsigned b = 1 + (unsigned)(rnd64() % maxbits);
    uint64_t v = rnd64();
    return b >= 64 ? v : (v & (((uint64_t)1 << b) - 1));
}

/* ------------------------------------------------------------------ arena */
static void test_arena(void)
{
    static uint8_t mem[8192 + 64];
    ps_arena a;
    uint8_t *base = mem + 3;                      /* deliberately misaligned */
    ps_arena_init(&a, base, 8000);
    CHECK(a.used == 0 && a.peak == 0 && a.allocations == 0, "init");
    void *p1 = ps_arena_alloc(&a, 100);
    CHECK(p1 && ((uintptr_t)p1 & 63u) == 0, "p1 aligned %p", p1);
    CHECK((uint8_t *)p1 >= base && (uint8_t *)p1 < base + 64, "p1 start");
    void *p2 = ps_arena_alloc(&a, 1);
    CHECK(p2 && ((uintptr_t)p2 & 63u) == 0 && (uint8_t *)p2 >= (uint8_t *)p1 + 100, "p2");
    size_t mark = ps_arena_mark(&a);
    void *p3 = ps_arena_alloc(&a, 5000);
    CHECK(p3 != 0, "p3");
    size_t peak = a.peak;
    CHECK(peak == a.used, "peak tracks used");
    CHECK(ps_arena_alloc(&a, 5000) == 0, "exhausted returns 0");
    CHECK(ps_arena_alloc(&a, (size_t)-1) == 0, "huge returns 0");
    CHECK(a.allocations == 3, "allocations %u", a.allocations);
    ps_arena_release(&a, mark);
    CHECK(a.used == mark && a.peak == peak, "release keeps peak");
    void *p4 = ps_arena_alloc(&a, 5000);
    CHECK(p4 == p3, "reuse after release");
    size_t used_before = a.used;
    ps_arena_release(&a, a.size + 10);             /* bogus mark ignored */
    CHECK(a.used == used_before, "bogus release ignored");
    /* Fill exactly to the end. */
    ps_arena_init(&a, mem, 256);                   /* mem is static: alignment unknown */
    size_t off = (size_t)(((uintptr_t)mem + 63u) & ~(uintptr_t)63u) - (uintptr_t)mem;
    void *q = ps_arena_alloc(&a, 256 - off);
    CHECK(q && a.used == 256, "exact fill used=%zu", a.used);
    CHECK(ps_arena_alloc(&a, 1) == 0, "full");
    ps_arena_init(&a, 0, 100);
    CHECK(ps_arena_alloc(&a, 1) == 0, "null base");
    printf("arena: ok\n");
}

/* ------------------------------------------------------------- parameters */
static void test_params(void)
{
    ps_params p;
    ps_params_default(&p, PS_ALG_FAST, 2);
    CHECK(p.algorithm == PS_ALG_FAST && p.scale == 2 && p.motion == PS_MOTION_OFF, "fast basics");
    CHECK(p.search == 2 && p.field_model == 0 && p.grid_step == 512 && p.patch == 32, "fast align");
    CHECK(p.ica_iterations == 4 && p.band_rows == 0 && p.reference_frame == 0, "fast misc");
    CHECK(p.k_detail_q12 == 0 && p.k_denoise_q12 == 12288 && p.k_stretch_q12 == 16384 &&
          p.k_shrink_q12 == 8192, "kernel");
    CHECK(p.d_th_q12 == 0 && p.d_tr_q12 == 60u * 4096u, "d_th/d_tr");
    CHECK(p.rob_t_q12 == 492 && p.rob_s1_q12 == 8192 && p.rob_s2_q12 == 49152 && p.rob_mt_q8 == 205,
          "robustness");
    CHECK(p.noise_alpha_q16 == 0 && p.noise_beta_q8 == 0, "noise");
    ps_params_default(&p, PS_ALG_ADAPTIVE, 1);
    CHECK(p.scale == 1 && p.search == 4 && p.field_model == 2 && p.motion == PS_MOTION_AUTO &&
          p.grid_step == 512, "adaptive");
    ps_params_default(&p, PS_ALG_HANDHELD, 2);
    CHECK(p.search == 16 && p.field_model == 2 && p.motion == PS_MOTION_ON && p.grid_step == 128,
          "handheld");
    ps_params_default(&p, PS_ALG_ADAPTIVE, 7);
    CHECK(p.scale == 1, "bad scale -> 1");
    printf("params: ok (k_detail %.4f, rob_t %.4f, Mt %.4f px)\n", p.k_detail_q12 / 4096.0,
           p.rob_t_q12 / 4096.0, p.rob_mt_q8 / 256.0);
}

/* ---------------------------------------------------------- fixed helpers */
static void test_fixed(void)
{
    /* exp2(-x), x in Q12 over [0, 16), result Q15. */
    double max_abs = 0, max_rel = 0;
    uint32_t worst = 0;
    for (uint32_t x = 0; x < (16u << 12); ++x) {
        double ref = exp2(-(double)x / 4096.0);
        double got = ps_exp2_neg_q12(x) / 32768.0;
        double e = fabs(got - ref);
        if (e > max_abs) { max_abs = e; worst = x; }
        if (x < (4u << 12)) {
            double r = e / ref;
            if (r > max_rel) max_rel = r;
        }
    }
    CHECK(ps_exp2_neg_q12(16u << 12) == 0 && ps_exp2_neg_q12(0xffffffffu) == 0, "exp2 tail");
    CHECK(max_abs < 2e-4, "exp2 max abs err %.3g", max_abs);
    printf("exp2_neg_q12: max abs err %.3g (at x=%.4f), max rel err (x<4) %.3g\n", max_abs,
           worst / 4096.0, max_rel);

    unsigned bad = 0;
    const unsigned N = 200000;
    for (unsigned i = 0; i < N; ++i) {
        uint32_t n = (uint32_t)rnd_bits(32), d = (uint32_t)rnd_bits(32);
        if (!d) d = 1;
        if (ps_udiv32(n, d) != n / d) bad++;
        uint64_t n6 = rnd_bits(64), d6 = rnd_bits(64);
        if (!d6) d6 = 3;
        if (ps_udiv64(n6, d6) != n6 / d6) bad++;
        int32_t sn = (int32_t)(uint32_t)rnd_bits(32), sd = (int32_t)(uint32_t)rnd_bits(32);
        if (!sd) sd = -7;
        if (!(sn == INT32_MIN && sd == -1) && ps_sdiv32(sn, sd) != sn / sd) bad++;
        int64_t ln = (int64_t)rnd_bits(64), ld = (int64_t)rnd_bits(64);
        if (!ld) ld = 5;
        if (ln != INT64_MIN && ld != INT64_MIN && ps_sdiv64(ln, ld) != ln / ld) bad++;
        uint64_t v = rnd_bits(64);
        uint64_t r = ps_isqrt64(v);
        unsigned __int128 r2 = (unsigned __int128)r * r, r12 = (unsigned __int128)(r + 1) * (r + 1);
        if (!(r2 <= v && r12 > v)) bad++;
        uint32_t v32 = (uint32_t)rnd_bits(32);
        uint64_t s32 = ps_isqrt32(v32);
        if (!(s32 * s32 <= v32 && (s32 + 1) * (s32 + 1) > v32)) bad++;
    }
    CHECK(ps_udiv32(5, 0) == 0xffffffffu && ps_udiv64(5, 0) == ~(uint64_t)0, "div by zero");
    CHECK(ps_udiv32(0xffffffffu, 1) == 0xffffffffu && ps_udiv64(~0ull, 1) == ~0ull, "div by one");
    CHECK(ps_isqrt64(~0ull) == 0xffffffffu && ps_isqrt64(0) == 0, "isqrt extremes");
    CHECK(ps_sdiv32(-7, 2) == -3 && ps_sdiv32(7, -2) == -3, "sdiv truncates toward zero");
    CHECK(bad == 0, "%u mismatches in division/isqrt", bad);
    printf("div/isqrt (soft path): %u random cases x 6 functions, %u mismatches\n", N, bad);
}

/* ------------------------------------------------------- job / read / prof */
typedef struct fake_src { unsigned calls; int fail_at; } fake_src;
static int fake_read(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    fake_src *s = (fake_src *)ctx;
    s->calls++;
    if (s->fail_at && (int)s->calls == s->fail_at) return -1;
    for (unsigned i = 0; i < rows * 64u; ++i) dst[i] = (uint16_t)(frame * 1000u + (unsigned)y0 + i);
    return 0;
}
typedef struct fake_hal { uint32_t t; int cancel; } fake_hal;
static uint32_t fake_ticks(void *ctx) { fake_hal *h = (fake_hal *)ctx; uint32_t v = h->t; h->t += 1000u; return v; }
static int fake_cancel(void *ctx) { return ((fake_hal *)ctx)->cancel; }

static void make_info(ps_frame_info *f)
{
    memset(f, 0, sizeof(*f));
    f->raw_width = 64; f->raw_height = 40;
    f->left = 2; f->top = 2; f->width = 60; f->height = 36;
    for (int c = 0; c < 4; ++c) f->black[c] = 1008;
    f->white = 16383;
    f->iso = 64; f->orientation = 1;
}

static void test_job(void)
{
    static ps_job job;
    ps_params p;
    ps_frame_info info[4];
    for (int i = 0; i < 4; ++i) make_info(&info[i]);
    ps_params_default(&p, PS_ALG_ADAPTIVE, 2);
    memset(&job, 0, sizeof(job));
    job.params = &p; job.info = info; job.frames = 4;
    CHECK(ps_job_prepare(&job) == PS_OK && job.out_width == 120 && job.out_height == 72,
          "prepare ok %ux%u", job.out_width, job.out_height);
    job.frames = 1; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "frames 1");
    job.frames = 33; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "frames 33");
    job.frames = 4;
    p.scale = 3; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "scale 3"); p.scale = 2;
    p.reference_frame = 4; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "ref 4");
    p.reference_frame = 3; CHECK(ps_job_prepare(&job) == PS_OK, "ref 3"); p.reference_frame = 0;
    p.band_rows = 6; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "band 6 at x2");
    p.band_rows = 8; CHECK(ps_job_prepare(&job) == PS_OK, "band 8 at x2"); p.band_rows = 0;
    info[2].width = 58; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "geometry mismatch"); info[2].width = 60;
    info[1].black[3] = 1000; CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "black mismatch"); info[1].black[3] = 1008;
    for (int i = 0; i < 4; ++i) info[i].left = 3;
    CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "odd left (CFA)");
    for (int i = 0; i < 4; ++i) { info[i].left = 6; }
    CHECK(ps_job_prepare(&job) == PS_ERR_ARGS, "active area past raw width");
    for (int i = 0; i < 4; ++i) info[i].left = 2;
    CHECK(ps_job_prepare(&job) == PS_OK, "restored");

    /* ps_job_memory covers both passes plus the state. */
    size_t m = ps_job_memory(&p, 4, info);
    size_t parts = ps_align_memory(&p, 4, info) + ps_merge_memory(&p, 4, info) + sizeof(ps_state);
    CHECK(m >= parts, "job memory %zu >= %zu", m, parts);
    CHECK(ps_job_memory(&p, 1, info) == 0, "job memory bad frames");

    /* ps_read: counting, profiling with tick wrap, failure and cancel. */
    ps_profile prof;
    memset(&prof, 0, sizeof(prof));
    fake_src src = { 0, 0 };
    fake_hal hal = { 0xfffffe00u, 0 };
    static uint8_t amem[4096];
    ps_arena ar;
    ps_arena_init(&ar, amem, sizeof(amem));
    (void)ps_arena_alloc(&ar, 1000);
    job.source.ctx = &src; job.source.read_rows = fake_read;
    job.hal.ctx = &hal; job.hal.ticks_us = fake_ticks; job.hal.cancelled = fake_cancel;
    job.profile = &prof; job.arena = &ar;
    uint16_t rows[64 * 8];
    CHECK(ps_read(&job, 1, -2, 8, rows) == PS_OK, "read ok");
    CHECK(rows[0] == 998, "read data");
    CHECK(ps_read(&job, 0, 6, 4, rows) == PS_OK, "read 2");
    CHECK(prof.read_calls == 2 && prof.rows_read == 12 && prof.bytes_read_pixels == 12u * 64u * 2u,
          "counters calls=%u rows=%llu bytes=%llu", prof.read_calls,
          (unsigned long long)prof.rows_read, (unsigned long long)prof.bytes_read_pixels);
    CHECK(prof.stage_us[PS_STAGE_READ] == 2000, "read time across wrap %llu",
          (unsigned long long)prof.stage_us[PS_STAGE_READ]);
    CHECK(prof.arena_peak == ar.peak && prof.arena_allocations == 1, "arena stats in profile");
    CHECK(ps_read(&job, 4, 0, 1, rows) == PS_ERR_ARGS, "bad frame");
    src.fail_at = (int)src.calls + 1;
    CHECK(ps_read(&job, 0, 0, 1, rows) == PS_ERR_READ, "read failure");
    CHECK(prof.read_calls == 2, "failed read not counted");
    hal.cancel = 1;
    CHECK(ps_read(&job, 0, 0, 1, rows) == PS_ERR_CANCELLED, "cancelled");
    hal.cancel = 0;
    uint32_t t0 = ps_prof_begin(&job);
    ps_prof_end(&job, PS_STAGE_WRITE, t0);
    CHECK(prof.stage_us[PS_STAGE_WRITE] == 1000, "prof stage");
    job.profile = 0;
    CHECK(ps_prof_begin(&job) == 0, "prof off");
    ps_prof_end(&job, PS_STAGE_WRITE, 0);
    CHECK(ps_read(&job, 0, 0, 1, rows) == PS_OK, "read without profile");
    printf("job/read/profile: ok (job memory for 60x36 x4: %zu bytes)\n", m);
}

/* ------------------------------------------------------------------- DNG */
typedef struct mem_out { uint8_t *buf; size_t cap, len; FILE *f; unsigned calls; size_t first_len; } mem_out;
static int mem_write(void *ctx, const void *data, uint32_t bytes)
{
    mem_out *o = (mem_out *)ctx;
    if (o->len + bytes > o->cap) return -1;
    memcpy(o->buf + o->len, data, bytes);
    o->len += bytes;
    if (!o->calls) o->first_len = bytes;
    o->calls++;
    if (o->f && fwrite(data, 1, bytes, o->f) != bytes) return -1;
    return 0;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

static void fill_meta(ps_dng_meta *m, uint32_t w, uint32_t h, int full)
{
    memset(m, 0, sizeof(*m));
    m->width = w; m->height = h; m->orientation = 1;
    m->make = "NIKON CORPORATION"; m->model = "NIKON Z 7_2"; m->unique_model = "Nikon Z 7II";
    m->software = "z7ii-pixelshift test";
    m->datetime = "2026:12:10 12:34:56";
    static const int32_t cm[9] = { 13705, -6004, -1400, -5464, 13568, 2062, -940, 1706, 7618 };
    for (int i = 0; i < 9; ++i) { m->color_matrix1[i].n = cm[i]; m->color_matrix1[i].d = 10000; }
    m->illuminant1 = 21;
    m->as_shot_neutral[0].n = 1000; m->as_shot_neutral[0].d = 2100;
    m->as_shot_neutral[1].n = 1; m->as_shot_neutral[1].d = 1;
    m->as_shot_neutral[2].n = 1000; m->as_shot_neutral[2].d = 1600;
    m->baseline_exposure.n = 0; m->baseline_exposure.d = 1;
    m->baseline_noise.n = 1; m->baseline_noise.d = 2;
    m->baseline_sharpness.n = 1; m->baseline_sharpness.d = 1;
    m->exposure_time.n = 1; m->exposure_time.d = 125;
    m->fnumber.n = 56; m->fnumber.d = 10;
    m->focal_length.n = 50; m->focal_length.d = 1;
    m->iso = 64; m->exposure_program = 1;
    m->exposure_bias.n = -1; m->exposure_bias.d = 3;
    if (full) {
        m->subsec = "42"; m->offset_time = "-05:00";
        m->lens_make = "NIKON"; m->lens_model = "NIKKOR Z 50mm f/1.8 S";
        m->profile_name = "Nikon Z 7II pixel shift";
        static const int32_t cm2[9] = { 14000, -6500, -1000, -5000, 13000, 2200, -900, 1900, 8200 };
        for (int i = 0; i < 9; ++i) { m->color_matrix2[i].n = cm2[i]; m->color_matrix2[i].d = 10000; }
        m->has_matrix2 = 1; m->illuminant2 = 17;
        double np[6] = { 2.1e-5, 3.0e-8, 1.9e-5, 2.5e-8, 2.3e-5, 3.2e-8 };
        for (int i = 0; i < 6; ++i) memcpy(&m->noise_profile_bits[i], &np[i], 8);
        m->has_noise_profile = 1;
        m->crop_left = 2; m->crop_top = 2; m->crop_width = w - 4; m->crop_height = h - 4;
    }
}

static int run_cmd(const char *cmd, char *out, size_t cap)
{
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    size_t n = fread(out, 1, cap - 1, p);
    out[n] = 0;
    return pclose(p);
}

static void test_dng_one(const char *path, uint32_t W, uint32_t H, uint32_t strip_rows, int full)
{
    ps_dng_meta m;
    fill_meta(&m, W, H, full);
    m.strip_rows = strip_rows;
    uint32_t hb = ps_dng_header_bytes(&m);
    CHECK(hb > 8 && (hb & 3u) == 0, "header bytes %u", hb);
    CHECK(swp_dng_header_bytes(&m) == hb, "both copies agree");

    uint16_t *rgb = malloc((size_t)W * H * 3 * 2);
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x) {
            uint16_t *p = rgb + ((size_t)y * W + x) * 3;
            p[0] = (uint16_t)(x * 1000u + y);
            p[1] = (uint16_t)(y * 1300u + x * 7u);
            p[2] = (uint16_t)(65535u - x * 900u - y * 11u);
        }

    size_t cap = hb + (size_t)W * H * 6 + 16;
    uint8_t *scratch = malloc(hb);
    mem_out o = { malloc(cap), cap, 0, fopen(path, "wb"), 0, 0 };
    mem_out o2 = { malloc(cap), cap, 0, 0, 0, 0 };
    CHECK(o.f != 0, "open %s", path);
    ps_dng_writer w = { mem_write, &o, 0, 0, 0, 0 };
    ps_dng_writer w2 = { mem_write, &o2, 0, 0, 0, 0 };
    CHECK(ps_dng_begin(&w, &m, scratch) == PS_OK, "begin");
    CHECK(o.first_len == hb && o.len == hb && w.bytes_written == hb, "header_bytes == written (%zu vs %u)",
          o.len, hb);
    CHECK(swp_dng_begin(&w2, &m, scratch) == PS_OK, "begin swap copy");
    CHECK(ps_dng_end(&w) != PS_OK, "end before all rows fails");
    /* Rows in uneven bands, as ps_merge would emit them. */
    uint32_t y = 0, band = 1;
    while (y < H) {
        uint32_t r = band < H - y ? band : H - y;
        CHECK(ps_dng_rows(&w, rgb + (size_t)y * W * 3, r) == PS_OK, "rows");
        CHECK(swp_dng_rows(&w2, rgb + (size_t)y * W * 3, r) == PS_OK, "rows swap");
        y += r; band = band * 2 + 1;
    }
    CHECK(ps_dng_rows(&w, rgb, 1) != PS_OK, "extra row rejected");
    CHECK(ps_dng_end(&w) == PS_OK && swp_dng_end(&w2) == PS_OK, "end");
    CHECK(w.bytes_written == o.len && o.len == hb + (size_t)W * H * 6, "total size");
    CHECK(o2.len == o.len && memcmp(o.buf, o2.buf, o.len) == 0, "swap path writes identical file");
    fclose(o.f);

    /* Parse the strips back from the file in memory and compare the pixels. */
    const uint8_t *b = o.buf;
    CHECK(b[0] == 'I' && b[1] == 'I' && rd16(b + 2) == 42 && rd32(b + 4) == 8, "tiff header");
    uint32_t n = rd16(b + 8), soff = 0, scount = 0, nstrips = 0, rps = 0, prev = 0;
    int sorted = 1;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = b + 10 + 12 * i;
        uint32_t tag = rd16(e), cnt = rd32(e + 4);
        if (i && tag <= prev) sorted = 0;
        prev = tag;
        if (tag == 273) { nstrips = cnt; soff = cnt == 1 ? (uint32_t)(e + 8 - b) : rd32(e + 8); }
        if (tag == 279) { scount = cnt == 1 ? (uint32_t)(e + 8 - b) : rd32(e + 8); }
        if (tag == 278) rps = rd32(e + 8);
    }
    CHECK(sorted, "IFD0 sorted");
    uint32_t exp_rps = strip_rows ? (strip_rows > H ? H : strip_rows) : 64;
    if (exp_rps > H) exp_rps = H;
    CHECK(rps == exp_rps && nstrips == (H + rps - 1) / rps, "strips %u x %u rows", nstrips, rps);
    unsigned pix_bad = 0;
    uint32_t row = 0;
    for (uint32_t s = 0; s < nstrips; ++s) {
        uint32_t off = rd32(b + soff + 4 * s), cnt = rd32(b + scount + 4 * s);
        CHECK(off == hb + s * rps * W * 6, "strip %u offset", s);
        for (uint32_t k = 0; k < cnt / 2; ++k) {
            uint16_t v = (uint16_t)rd16(b + off + 2 * k);
            if (v != rgb[(size_t)row * W * 3 + k]) pix_bad++;
        }
        row += cnt / (W * 6);
    }
    CHECK(row == H && pix_bad == 0, "pixels read back: rows %u, %u mismatches", row, pix_bad);

    /* Re-read the file from disk (what exiftool sees). */
    FILE *f = fopen(path, "rb");
    size_t flen = 0;
    if (f) { uint8_t *fb = malloc(cap); flen = fread(fb, 1, cap, f); fclose(f);
             CHECK(flen == o.len && memcmp(fb, o.buf, flen) == 0, "file == stream"); free(fb); }

    char cmd[1024], out[8192];
    snprintf(cmd, sizeof cmd, "exiftool -validate -warning -error -a '%s' 2>&1", path);
    int rc = run_cmd(cmd, out, sizeof out);
    if (rc == -1 || strstr(out, "not found")) {
        printf("dng: exiftool not available, skipped validation\n");
    } else {
        printf("dng %ux%u strips=%u full=%d: exiftool -validate:\n%s", W, H, nstrips, full, out);
        CHECK(strstr(out, "Validate") && strstr(out, ": OK"), "exiftool validate not OK");
        CHECK(!strstr(out, "Error"), "exiftool reports an error");
        snprintf(cmd, sizeof cmd, "exiftool -s -s -s -n -ImageWidth -ImageHeight -PhotometricInterpretation "
                 "-SamplesPerPixel -BitsPerSample -DNGVersion -DNGBackwardVersion -ISO -ExposureTime "
                 "-WhiteLevel -AsShotNeutral -ColorMatrix1 '%s'", path);
        run_cmd(cmd, out, sizeof out);
        printf("%s", out);
        char expect[64];
        snprintf(expect, sizeof expect, "%u\n%u\n34892\n3\n16 16 16\n1 4 0 0\n1 3 0 0\n64\n0.008\n", W, H);
        CHECK(strncmp(out, expect, strlen(expect)) == 0, "exiftool fields");
        if (full) {
            snprintf(cmd, sizeof cmd, "exiftool -s -s -s -NoiseProfile -LensModel -OffsetTime "
                     "-SubSecTimeOriginal -DefaultCropSize -CalibrationIlluminant2 '%s'", path);
            run_cmd(cmd, out, sizeof out);
            printf("%s", out);
            CHECK(strstr(out, "2.1e-05 3e-08 1.9e-05 2.5e-08 2.3e-05 3.2e-08") != 0, "noise profile");
            CHECK(strstr(out, "NIKKOR Z 50mm f/1.8 S") && strstr(out, "-05:00"), "exif strings");
        }
    }

#ifdef TEST_WITH_LIBRAW
    libraw_data_t *lr = libraw_init(0);
    int e1 = libraw_open_file(lr, path);
    int e2 = e1 ? -1 : libraw_unpack(lr);
    CHECK(e1 == 0 && e2 == 0, "libraw open %d unpack %d", e1, e2);
    if (!e1 && !e2) {
        unsigned lb = 0;
        const uint16_t (*c3)[3] = (const uint16_t (*)[3])lr->rawdata.color3_image;
        const uint16_t (*c4)[4] = (const uint16_t (*)[4])lr->rawdata.color4_image;
        uint32_t rw = lr->sizes.raw_width, rh = lr->sizes.raw_height;
        CHECK(rw == W && rh == H, "libraw size %ux%u", rw, rh);
        for (uint32_t i = 0; i < W * H && rw == W && rh == H; ++i)
            for (int c = 0; c < 3; ++c) {
                uint16_t v = c3 ? c3[i][c] : (c4 ? c4[i][c] : 0);
                if (v != rgb[(size_t)i * 3 + c]) lb++;
            }
        CHECK((c3 || c4) && lb == 0, "libraw pixels: %u mismatches (c3=%p c4=%p)", lb, (void *)c3, (void *)c4);
        printf("dng: LibRaw %s read %ux%u, %u pixel mismatches\n", libraw_version(), rw, rh, lb);
    }
    libraw_close(lr);
#else
    printf("dng: LibRaw check not compiled in\n");
#endif
    free(rgb); free(scratch); free(o.buf); free(o2.buf);
}


/* Find a tag in the IFD at `ifd` of a little-endian TIFF in memory; returns the entry or 0. */
static const uint8_t *dng_find(const uint8_t *b, uint32_t ifd, uint32_t tag)
{
    uint32_t n = rd16(b + ifd);
    for (uint32_t i = 0; i < n; ++i)
        if (rd16(b + ifd + 2 + 12 * i) == tag) return b + ifd + 2 + 12 * i;
    return 0;
}

/* F10 (PRIOR_ART.md): a zero LensInfo / LensSpecification value is written as 0/0 (Exif and
 * DNG "unknown"), every other value unchanged, in IFD0 50736 and Exif 0xA432 alike. */
static void test_dng_lens_spec(void)
{
    ps_dng_meta m;
    fill_meta(&m, 32, 16, 0);
    m.lens_spec[0] = (ps_urational){240, 10};
    m.lens_spec[1] = (ps_urational){700, 10};
    m.lens_spec[2] = (ps_urational){0, 1};      /* unknown aperture at the short end */
    m.lens_spec[3] = (ps_urational){0, 0};      /* already 0/0 */
    m.has_lens_spec = 1;
    uint32_t hb = ps_dng_header_bytes(&m);
    uint8_t *buf = malloc(hb), *scratch = malloc(hb);
    mem_out o = { buf, hb, 0, 0, 0, 0 };
    ps_dng_writer w = { mem_write, &o, 0, 0, 0, 0 };
    CHECK(hb && ps_dng_begin(&w, &m, scratch) == PS_OK && o.len == hb, "lens spec header");
    static const uint32_t want[8] = { 240, 10, 700, 10, 0, 0, 0, 0 };
    const uint8_t *e0 = dng_find(buf, 8, 50736), *ex = dng_find(buf, 8, 34665);
    const uint8_t *e1 = ex ? dng_find(buf, rd32(ex + 8), 42034) : 0;
    CHECK(e0 && e1, "LensInfo and LensSpecification present");
    for (int k = 0; k < 2 && e0 && e1; ++k) {
        const uint8_t *e = k ? e1 : e0;
        CHECK(rd16(e + 2) == 5 && rd32(e + 4) == 4, "tag %u: 4 RATIONAL", rd16(e));
        const uint8_t *v = buf + rd32(e + 8);
        for (int i = 0; i < 8; ++i)
            CHECK(rd32(v + 4 * i) == want[i], "tag %u value %d: %u, expected %u", rd16(e), i,
                  rd32(v + 4 * i), want[i]);
    }
    free(buf); free(scratch);
}

static void test_dng(void)
{
    const char *dir = getenv("Z7PS_WORK"), *home = getenv("HOME");
    char path[512], path2[512], def[400];
    snprintf(def, sizeof def, "%s/z7ii-refs/work/core_common", home ? home : ".");
    if (!dir) dir = def;
    mkdir(dir, 0755);
    struct stat st;
    if (stat(dir, &st) != 0) dir = "/tmp";
    snprintf(path, sizeof path, "%s/t.dng", dir);
    snprintf(path2, sizeof path2, "%s/t_full.dng", dir);
    test_dng_one(path, 64, 48, 20, 0);        /* 3 strips, last one partial */
    test_dng_one(path2, 66, 50, 0, 1);         /* default 64 rows -> 1 strip (inline arrays) */
    remove(path);                              /* leave no DNG files behind */
    remove(path2);

    ps_dng_meta m;
    fill_meta(&m, 40000, 40000, 0);
    CHECK(ps_dng_header_bytes(&m) == 0, "> 4 GiB rejected");
    fill_meta(&m, 11008, 16512, 0);            /* 16512 x 11008 x 6 = 1.09 GB: fits */
    m.width = 16512; m.height = 11008;
    uint32_t hb = ps_dng_header_bytes(&m);
    CHECK(hb > 172 * 8, "full-size header %u bytes", hb);
    printf("dng: full-size 16512x11008 header = %u bytes (172 strips)\n", hb);
    fill_meta(&m, 10, 10, 1);
    m.crop_left = 8; m.crop_width = 4;
    CHECK(ps_dng_header_bytes(&m) == 0, "bad crop rejected");
    m.width = 0;
    CHECK(ps_dng_header_bytes(&m) == 0, "zero width rejected");
}

int main(void)
{
    test_arena();
    test_params();
    test_fixed();
    test_job();
    test_dng();
    test_dng_lens_spec();
    if (g_fail) { printf("test_core_common: %d FAILURES\n", g_fail); return 1; }
    printf("test_core_common: all passed\n");
    return 0;
}
