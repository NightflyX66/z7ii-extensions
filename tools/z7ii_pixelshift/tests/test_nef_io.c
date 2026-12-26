/* SPDX-License-Identifier: MIT */
/* Tests for nef_io.c and burst.c.
 *
 * Uses the real CC0 Z 7II samples (raw.pixls.us Z72_0031.NEF packed 14-bit, Z72_0027.NEF
 * 14-bit lossless) when they exist; directory from $Z7PS_SAMPLES, default
 * ~/z7ii-refs/samples-rpu. Temporary files go to $Z7PS_WORK (default
 * ~/z7ii-refs/work/nef_io, else $TMPDIR) and are deleted.
 * With Z7PS_HAVE_LIBRAW, every decoded sample is compared with LibRaw's raw_image. */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif

#include "nef_io.h"
#include "burst.h"
#include "ps_lens.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#if defined(Z7PS_HAVE_LIBRAW) && defined(__has_include)
#if __has_include(<libraw.h>)
#include <libraw.h>
#define T_LIBRAW 1
#elif __has_include(<libraw/libraw.h>)
#include <libraw/libraw.h>
#define T_LIBRAW 1
#elif __has_include("/opt/homebrew/include/libraw/libraw.h")
#include "/opt/homebrew/include/libraw/libraw.h"
#define T_LIBRAW 1
#elif __has_include("/usr/local/include/libraw/libraw.h")
#include "/usr/local/include/libraw/libraw.h"
#define T_LIBRAW 1
#endif
#endif

/* ---- legacy nominal plan, included verbatim (pixels.h defines these before alignment.h) */
enum {
    MERGE_RAW_WIDTH = 8288, MERGE_RAW_HEIGHT = 5520, MERGE_WIDTH = 8256, MERGE_HEIGHT = 5504,
    MERGE_LEFT = 16, MERGE_TOP = 8, MERGE_ROW_BYTES = (8288 * 14 / 8 + 15) & ~15,
    MERGE_HALO = 2
};
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "../../../extensions/plugins/pixel_merge/alignment.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static int failures;
#define CHECK(c)                                                                     \
    do {                                                                             \
        if (!(c)) {                                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);             \
            ++failures;                                                              \
        }                                                                            \
    } while (0)
#define CHECK_EQ(a, b)                                                               \
    do {                                                                             \
        long long a_ = (long long)(a), b_ = (long long)(b);                          \
        if (a_ != b_) {                                                              \
            fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, a_, b_); \
            ++failures;                                                              \
        }                                                                            \
    } while (0)
#define CHECK_STR(a, b)                                                              \
    do {                                                                             \
        if (strcmp((a), (b))) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s = \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #a, (a), (b)); \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static char samples[512], work[512], p31[600], p27[600];

static int exists(const char *p)
{
    struct stat st;
    return !stat(p, &st);
}

/* ------------------------------------------------------------- nominal */
static void test_nominal(void)
{
    static const unsigned counts[] = {4, 8, 16, 32};
    unsigned checked = 0;
    for (unsigned c = 0; c < 4; ++c) {
        unsigned n = counts[c], scale = n >= 16 ? 2 : 1;
        for (unsigned i = 0; i < n; ++i) {
            struct merge_alignment plan = merge_nominal(i, scale);
            struct merge_offset off = merge_nominal_offset(&plan);  /* 1/16 px */
            int32_t dx, dy;
            nominal_shift(i, n, &dx, &dy);
            CHECK_EQ(dx, off.x * 16);
            CHECK_EQ(dy, off.y * 16);
            ++checked;
        }
    }
    /* Spot values from the header comment. */
    int32_t dx, dy;
    nominal_shift(1, 4, &dx, &dy);
    CHECK_EQ(dx, -256); CHECK_EQ(dy, 0);
    nominal_shift(6, 16, &dx, &dy);   /* step 2 (1,1), phase 1 (0.5,0) */
    CHECK_EQ(dx, -384); CHECK_EQ(dy, 256);
    printf("nominal_shift: %u frames match legacy merge_nominal/merge_nominal_offset\n", checked);
}

/* ------------------------------------------------------------ metadata */
struct expect {
    const char *path;
    int compression;
    uint64_t strip, bytes;
    uint32_t wb[4];
    const char *dto, *subsec;
    int32_t rdx, rdy;
    uint32_t pos_off;
};

static void check_meta(const struct expect *x, nef_meta *m)
{
    char err[256] = "";
    int rc = nef_read_meta(x->path, m, err, sizeof(err));
    if (rc) fprintf(stderr, "nef_read_meta: %s\n", err);
    CHECK_EQ(rc, 0);
    if (rc) return;
    CHECK_STR(m->make, "NIKON CORPORATION");
    CHECK_STR(m->model, "NIKON Z 7_2");
    CHECK_EQ(m->compression, x->compression);
    CHECK_EQ(m->info.raw_width, 8288); CHECK_EQ(m->info.raw_height, 5520);
    CHECK_EQ(m->info.left, 16); CHECK_EQ(m->info.top, 8);
    CHECK_EQ(m->info.width, 8256); CHECK_EQ(m->info.height, 5504);
    CHECK_EQ(m->strip_offset, x->strip); CHECK_EQ(m->strip_bytes, x->bytes);
    for (int c = 0; c < 4; ++c) CHECK_EQ(m->info.black[c], 1008);
    CHECK_EQ(m->info.white, 16383);
    for (int c = 0; c < 4; ++c) CHECK_EQ(m->info.wb_q10[c], x->wb[c]);
    CHECK_EQ(m->info.iso, 100);
    CHECK_EQ(m->exposure_time.n * 8, m->exposure_time.d);           /* 1/8 s */
    CHECK_EQ(m->info.exposure_num * 8, m->info.exposure_den);
    CHECK_EQ(m->fnumber.n, 11 * m->fnumber.d);
    CHECK_EQ(m->focal_length.n, 70 * m->focal_length.d);
    CHECK_EQ(m->exposure_program, 1);
    CHECK_EQ(m->exposure_bias.n, 0);
    CHECK_STR(m->datetime, x->dto);
    CHECK_STR(m->subsec, x->subsec);
    CHECK_STR(m->offset_time, "+01:00");
    CHECK_STR(m->lens_make, "NIKON");
    CHECK_STR(m->lens_model, "NIKKOR Z 24-70mm f/2.8 S");
    /* exiftool: SerialNumber 6000842, LensSerialNumber 20019155, LensInfo 24 70 2.8 2.8,
     * Artist/Copyright all spaces (unset), no ImageDescription. */
    CHECK_STR(m->body_serial, "6000842");
    CHECK_STR(m->lens_serial, "20019155");
    CHECK_STR(m->artist, "");
    CHECK_STR(m->copyright, "");
    CHECK_STR(m->image_description, "");
    CHECK_EQ(m->has_lens_spec, 1);
    CHECK_EQ(m->lens_spec[0].n, 24 * m->lens_spec[0].d);
    CHECK_EQ(m->lens_spec[1].n, 70 * m->lens_spec[1].d);
    CHECK_EQ(m->lens_spec[2].n * 10, 28 * m->lens_spec[2].d);
    CHECK_EQ(m->lens_spec[3].n * 10, 28 * m->lens_spec[3].d);
    CHECK_EQ(m->lens_id, 0);
    CHECK_EQ(m->info.orientation, 1);
    CHECK(!memcmp(m->cfa, "\0\1\1\2", 4));
    CHECK_EQ(m->info.recorded_valid, 1);
    CHECK_EQ(m->info.recorded_dx_q8, x->rdx);
    CHECK_EQ(m->info.recorded_dy_q8, x->rdy);
    CHECK_EQ(m->position_tag_offset, x->pos_off);
    CHECK(m->makernote_offset > 0);
    CHECK_EQ(m->makernote_bytes, x->compression == NEF_PACKED14 ? 194566 : 192908); /* exiftool */
    if (x->compression == NEF_LOSSLESS) {
        CHECK_EQ(m->lossless_version, 0x3046);
        for (int y = 0; y < 2; ++y)
            for (int xx = 0; xx < 2; ++xx) CHECK_EQ(m->lossless_seed[y][xx], 2048);
    }
    printf("meta %s: comp %d strip %llu+%llu crop %u,%u %ux%u black %u wb_q10 %u/%u/%u/%u iso %u "
           "exp %u/%u f %u/%u fl %u/%u %s.%s%s pos %d,%d Q8 @%u lens \"%s\"\n",
           strrchr(x->path, '/') + 1, m->compression, (unsigned long long)m->strip_offset,
           (unsigned long long)m->strip_bytes, m->info.left, m->info.top, m->info.width,
           m->info.height, m->info.black[0], m->info.wb_q10[0], m->info.wb_q10[1], m->info.wb_q10[2],
           m->info.wb_q10[3], m->info.iso, m->exposure_time.n, m->exposure_time.d, m->fnumber.n,
           m->fnumber.d, m->focal_length.n, m->focal_length.d, m->datetime, m->subsec, m->offset_time,
           m->info.recorded_dx_q8, m->info.recorded_dy_q8, m->position_tag_offset, m->lens_model);
}

/* ------------------------------------------------------------- LibRaw */
#ifdef T_LIBRAW
/* Count samples that differ from LibRaw's raw_image; -1 if LibRaw cannot decode. */
static long long libraw_mismatch(const char *path, const uint16_t *raw, uint32_t w, uint32_t h)
{
    libraw_data_t *d = libraw_init(0);
    if (!d) return -1;
    long long bad = -1;
    if (!libraw_open_file(d, path) && !libraw_unpack(d) && d->rawdata.raw_image &&
        d->sizes.raw_width == w && d->sizes.raw_height == h) {
        bad = 0;
        size_t pitch = d->sizes.raw_pitch / 2;
        for (uint32_t y = 0; y < h; ++y) {
            const uint16_t *a = d->rawdata.raw_image + y * pitch, *b = raw + (size_t)y * w;
            if (memcmp(a, b, (size_t)w * 2))
                for (uint32_t x = 0; x < w; ++x) bad += a[x] != b[x];
        }
    }
    libraw_close(d);
    return bad;
}
#endif

/* --------------------------------------------------------- decode tests */
static uint16_t *decode_and_bench(const char *path, nef_meta *m, const char *label)
{
    char err[256] = "";
    nef_reader *r = nef_open(path, m, err, sizeof(err));
    CHECK(r != 0);
    if (!r) { fprintf(stderr, "%s\n", err); return 0; }
    size_t n = (size_t)m->info.raw_width * m->info.raw_height;
    uint16_t *raw = malloc(n * 2);
    double t0 = now_s();
    int rc = nef_read_rows(r, 0, m->info.raw_height, raw);
    double dt = now_s() - t0;
    CHECK_EQ(rc, 0);
    uint64_t br = nef_bytes_read(r);
    CHECK(br >= m->strip_bytes - 16 && br <= m->strip_bytes + 16);
    printf("decode %s (%s): %.3f s, %.1f MB/s file, %.1f MB/s output, %.1f Mpix/s, %llu bytes read\n",
           label, m->compression == NEF_PACKED14 ? "packed14" : "lossless", dt, br / dt / 1e6,
           n * 2 / dt / 1e6, n / dt / 1e6, (unsigned long long)br);
    nef_close(r);
    if (rc) { free(raw); return 0; }
    return raw;
}

/* Random/backward access, clamping, against a full decode. */
static void test_access(const char *path, nef_meta *m, const uint16_t *full)
{
    const uint32_t w = m->info.raw_width, h = m->info.raw_height;
    nef_reader *r = nef_open(path, m, 0, 0);
    CHECK(r != 0);
    if (!r) return;
    uint16_t *buf = malloc((size_t)w * 2 * 64);
    struct { int y0; unsigned rows; } req[] = {
        {100, 8}, {104, 16}, {90, 4},        /* overlap / small backward step (ring)          */
        {3000, 33}, {2900, 40},               /* backward within ring                         */
        {1000, 8},                            /* backward beyond ring: restart                */
        {-5, 12}, {-1, 1}, {-2, 1},           /* top clamp                                    */
        {(int)h - 7, 20}, {(int)h + 3, 2},    /* bottom clamp                                 */
        {0, 3}, {(int)h - 1, 1}, {4000, 64},
    };
    unsigned bad = 0;
    for (unsigned k = 0; k < sizeof(req) / sizeof(req[0]); ++k) {
        CHECK_EQ(nef_read_rows(r, req[k].y0, req[k].rows, buf), 0);
        for (unsigned i = 0; i < req[k].rows; ++i) {
            long y = (long)req[k].y0 + i, s = y;
            if (y < 0) s = y & 1;
            else if (y >= (long)h) s = (long)h - 2 + (y & 1);
            if (memcmp(buf + (size_t)i * w, full + (size_t)s * w, (size_t)w * 2)) ++bad;
        }
    }
    CHECK_EQ(bad, 0);
    printf("random/backward/clamped access (%s): %u bad rows, %llu bytes read\n",
           m->compression == NEF_PACKED14 ? "packed14" : "lossless", bad,
           (unsigned long long)nef_bytes_read(r));
    free(buf);
    nef_close(r);
}

/* ------------------------------------------------------------ writer */
static void test_writer(const uint16_t *src, const nef_meta *m31)
{
    const uint32_t w = m31->info.raw_width, h = m31->info.raw_height;
    size_t n = (size_t)w * h;
    uint16_t *syn = malloc(n * 2);
    uint32_t s = 12345;
    for (size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        syn[i] = (uint16_t)((src[i] + (s >> 18)) & 0x3fff);   /* full 14-bit range */
    }
    syn[0] = 0; syn[1] = 16383; syn[n - 1] = 16383;
    char out[700], err[256] = "";
    snprintf(out, sizeof(out), "%s/test_nef_io_synth.NEF", work);
    double t0 = now_s();
    int rc = nef_write_synthetic(p31, out, syn, 1, 5, -3, err, sizeof(err));
    double dt = now_s() - t0;
    if (rc) fprintf(stderr, "nef_write_synthetic: %s\n", err);
    CHECK_EQ(rc, 0);
    if (!rc) {
        nef_meta m;
        CHECK_EQ(nef_read_meta(out, &m, err, sizeof(err)), 0);
        CHECK_EQ(m.compression, NEF_PACKED14);
        CHECK_EQ(m.info.recorded_valid, 1);
        CHECK_EQ(m.info.recorded_dx_q8, 5 * 16);    /* units 256: value 80 -> 80/256 px */
        CHECK_EQ(m.info.recorded_dy_q8, -3 * 16);
        CHECK_EQ(m.info.wb_q10[0], m31->info.wb_q10[0]);
        uint16_t *back = nef_load_full(out, &m, err, sizeof(err));
        CHECK(back != 0);
        size_t diff = 0;
        if (back) for (size_t i = 0; i < n; ++i) diff += back[i] != syn[i];
        CHECK_EQ(diff, 0);
        printf("write_synthetic: %.2f s, round trip %zu mismatches, pos -> %d,%d Q8\n", dt, diff,
               m.info.recorded_dx_q8, m.info.recorded_dy_q8);
#ifdef T_LIBRAW
        long long lb = back ? libraw_mismatch(out, syn, w, h) : -1;
        CHECK_EQ(lb, 0);
        printf("LibRaw decode of synthetic NEF: %lld mismatches\n", lb);
#endif
        free(back);
        /* All bytes outside the samples and the 0x54 payload must equal the template. */
        FILE *a = fopen(p31, "rb"), *b = fopen(out, "rb");
        size_t differ = 0, outside = 0;
        if (a && b) {
            static uint8_t ba[1 << 16], bb[1 << 16];
            uint64_t off = 0;
            size_t ka, kb;
            uint64_t ps = m.strip_offset, pe = m.strip_offset + (uint64_t)h * 14512;
            while ((ka = fread(ba, 1, sizeof(ba), a)) > 0 && (kb = fread(bb, 1, sizeof(bb), b)) == ka) {
                for (size_t i = 0; i < ka; ++i)
                    if (ba[i] != bb[i]) {
                        uint64_t o = off + i;
                        ++differ;
                        int in_pix = o >= ps && o < pe && (o - ps) % 14512 < 8288 * 14 / 8;
                        int in_pos = o >= m.position_tag_offset + 4 && o < m.position_tag_offset + 20;
                        if (!in_pix && !in_pos) ++outside;
                    }
                off += ka;
            }
        }
        if (a) fclose(a);
        if (b) fclose(b);
        CHECK_EQ(outside, 0);
        printf("template bytes changed outside samples/0x54: %zu (of %zu changed)\n", outside, differ);
    }
    /* No position requested: the original 0x54 payload stays. */
    rc = nef_write_synthetic(p31, out, syn, 0, 0, 0, err, sizeof(err));
    CHECK_EQ(rc, 0);
    if (!rc) {
        nef_meta m;
        CHECK_EQ(nef_read_meta(out, &m, err, sizeof(err)), 0);
        CHECK_EQ(m.info.recorded_dx_q8, m31->info.recorded_dx_q8);
        CHECK_EQ(m.info.recorded_dy_q8, m31->info.recorded_dy_q8);
    }
    /* A lossless template is refused. */
    CHECK(nef_write_synthetic(p27, out, syn, 0, 0, 0, err, sizeof(err)) != 0);
    remove(out);
    CHECK(!exists(out));
    free(syn);
}

/* ------------------------------------------------------------- burst */
static void test_burst_files(const uint16_t *full31, const uint16_t *full27)
{
    char dir[700], link[800], err[256] = "";
    snprintf(dir, sizeof(dir), "%s/test_nef_io_burst", work);
    mkdir(dir, 0755);
    const char *names[] = {"b_0003.nef", "b_0001.NEF", "b_0004.NEF", "b_0002.NEF", "._b_0005.NEF"};
    const char *targets[] = {p27, p31, p27, p31, p31};
    for (int i = 0; i < 5; ++i) {
        snprintf(link, sizeof(link), "%s/%s", dir, names[i]);
        remove(link);
        CHECK_EQ(symlink(targets[i], link), 0);
    }
    snprintf(link, sizeof(link), "%s/notes.txt", dir);
    FILE *f = fopen(link, "w");
    if (f) { fputs("x", f); fclose(f); }

    burst b;
    int rc = burst_open_dir(&b, dir, err, sizeof(err));
    if (rc) fprintf(stderr, "burst_open_dir: %s\n", err);
    CHECK_EQ(rc, 0);
    if (!rc) {
        CHECK_EQ(b.frames, 4);
        CHECK_EQ(b.from_files, 1);
        CHECK(strstr(b.paths[0], "b_0001.NEF") && strstr(b.paths[1], "b_0002.NEF") &&
              strstr(b.paths[2], "b_0003.nef") && strstr(b.paths[3], "b_0004.NEF"));
        CHECK_EQ(b.meta[0].compression, NEF_PACKED14);
        CHECK_EQ(b.meta[2].compression, NEF_LOSSLESS);
        for (unsigned i = 0; i < 4; ++i) {
            int32_t dx, dy;
            nominal_shift(i, 4, &dx, &dy);
            CHECK_EQ(b.nominal_dx_q8[i], dx);
            CHECK_EQ(b.nominal_dy_q8[i], dy);
        }
        ps_source src = burst_source(&b);
        const uint32_t w = 8288;
        uint16_t *buf = malloc((size_t)w * 2 * 16);
        unsigned bad = 0;
        int ys[] = {0, 16, 2000, 1990, -4, 5512, 300};
        for (unsigned k = 0; k < sizeof(ys) / sizeof(ys[0]); ++k)
            for (unsigned fr = 0; fr < 4; ++fr) {
                CHECK_EQ(src.read_rows(src.ctx, fr, ys[k], 16, buf), 0);
                const uint16_t *full = (fr & 1) ? full31 : full27;
                if (fr == 0 || fr == 1) full = full31;   /* sorted: 0001,0002 -> 0031 */
                else full = full27;
                for (unsigned i = 0; i < 16; ++i) {
                    long y = (long)ys[k] + i, s = y < 0 ? (y & 1) : y >= 5520 ? 5518 + (y & 1) : y;
                    if (memcmp(buf + (size_t)i * w, full + (size_t)s * w, (size_t)w * 2)) ++bad;
                }
            }
        CHECK_EQ(bad, 0);
        CHECK(b.file_bytes_read > 0);
        for (unsigned fr = 0; fr < 4; ++fr) CHECK(b.readers[fr] != 0);
        printf("burst_open_dir: 4 frames sorted, source rows ok (%u bad), %llu file bytes read\n", bad,
               (unsigned long long)b.file_bytes_read);
        /* Initial guess: all frames carry recorded positions (0031: 99,-180; 0027: 62,-194). */
        int32_t gx[PS_MAX_FRAMES], gy[PS_MAX_FRAMES];
        burst_initial_guess(&b, gx, gy);
        CHECK_EQ(gx[0], 0); CHECK_EQ(gy[0], 0);
        /* frame 1 nominal (-256,0); recorded delta (0,0) -> 1 px off on x: within 1 px -> taken */
        CHECK_EQ(gx[1], 0); CHECK_EQ(gy[1], 0);
        /* frame 2 nominal (-256,256); recorded (62-99, -194+180) = (-37,-14): 270 off on y -> nominal */
        CHECK_EQ(gx[2], -256); CHECK_EQ(gy[2], 256);
        free(buf);
        burst_free(&b);
        CHECK_EQ(b.frames, 0);
    }
    /* Wrong frame count. */
    snprintf(link, sizeof(link), "%s/b_0004.NEF", dir);
    remove(link);
    CHECK(burst_open_dir(&b, dir, err, sizeof(err)) != 0);
    printf("burst_open_dir with 3 files refused: %s\n", err);
    for (int i = 0; i < 5; ++i) {
        snprintf(link, sizeof(link), "%s/%s", dir, names[i]);
        remove(link);
    }
    snprintf(link, sizeof(link), "%s/notes.txt", dir);
    remove(link);
    rmdir(dir);
}

static void test_burst_memory(void)
{
    burst b;
    memset(&b, 0, sizeof(b));
    const uint32_t w = 6, h = 5;     /* odd height on purpose */
    b.frames = 4;
    for (unsigned i = 0; i < 4; ++i) {
        b.info[i].raw_width = w;
        b.info[i].raw_height = h;
        b.memory[i] = malloc(w * h * 2);
        for (uint32_t k = 0; k < w * h; ++k) b.memory[i][k] = (uint16_t)(i * 1000 + k);
        nominal_shift(i, 4, &b.nominal_dx_q8[i], &b.nominal_dy_q8[i]);
    }
    ps_source s = burst_source(&b);
    uint16_t out[12 * 6];
    CHECK_EQ(s.read_rows(s.ctx, 2, -3, 12, out), 0);
    /* rows -3..8 -> 1,0,1,0,1,2,3,4,3,4,3,4 (h=5: last even row 4, last odd row 3) */
    static const int expect[12] = {1, 0, 1, 0, 1, 2, 3, 4, 3, 4, 3, 4};
    for (int i = 0; i < 12; ++i) CHECK_EQ(out[i * w], 2000 + expect[i] * (int)w);
    CHECK(s.read_rows(s.ctx, 4, 0, 1, out) != 0);   /* frame out of range */

    /* Initial guess rules. */
    b.info[0].recorded_valid = 1; b.info[0].recorded_dx_q8 = 100; b.info[0].recorded_dy_q8 = -50;
    b.info[1].recorded_valid = 1; b.info[1].recorded_dx_q8 = 100 - 230; b.info[1].recorded_dy_q8 = -50 + 10;
    b.info[2].recorded_valid = 1; b.info[2].recorded_dx_q8 = 100 - 256 - 300; b.info[2].recorded_dy_q8 = 206;
    b.info[3].recorded_valid = 0; b.info[3].recorded_dx_q8 = 100; b.info[3].recorded_dy_q8 = 206;
    int32_t gx[PS_MAX_FRAMES], gy[PS_MAX_FRAMES];
    burst_initial_guess(&b, gx, gy);
    CHECK_EQ(gx[0], 0); CHECK_EQ(gy[0], 0);
    CHECK_EQ(gx[1], -230); CHECK_EQ(gy[1], 10);      /* recorded, within 1 px */
    CHECK_EQ(gx[2], -256); CHECK_EQ(gy[2], 256);     /* 300 Q8 off -> nominal */
    CHECK_EQ(gx[3], 0); CHECK_EQ(gy[3], 256);        /* not recorded -> nominal */
    b.info[0].recorded_valid = 0;
    burst_initial_guess(&b, gx, gy);
    CHECK_EQ(gx[1], -256); CHECK_EQ(gy[1], 0);
    burst_free(&b);
    CHECK(b.memory[0] == 0);
    printf("memory burst: clamping and initial guess ok\n");
}

/* NikonNEFInfo of the two samples (exiftool -VignetteInfo/-DistortionInfo values; NIKKOR Z
 * 24-70mm f/2.8 S at 70 mm f/11): the parsed rationals, then the DNG coefficients, which must
 * equal the exact conversion (rational arithmetic, correctly rounded; LENS_METADATA.md). */
struct shot_expect {
    int32_t vig[3], dist[3], scale;
    double k[3], kr[4];
};

static uint64_t dbits(double v) { uint64_t b; memcpy(&b, &v, 8); return b; }

static void check_lens_shot(const nef_meta *m, const struct shot_expect *x, const char *name)
{
    const ps_lens_shot *s = &m->lens_shot;
    CHECK_EQ(s->has_vignette, 1);
    CHECK_EQ(s->has_distortion, 1);
    CHECK_EQ(s->vig_radius_n, 88474); CHECK_EQ(s->vig_radius_d, 4096);       /* 21.6 mm */
    CHECK_EQ(s->dist_radius_n, 88474); CHECK_EQ(s->dist_radius_d, 4096);
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(s->vig_n[i], x->vig[i]); CHECK_EQ(s->vig_d[i], 1u << 20);
        CHECK_EQ(s->dist_n[i], x->dist[i]); CHECK_EQ(s->dist_d[i], 1u << 20);
    }
    CHECK_EQ(s->dist_scale_n, (uint32_t)x->scale); CHECK_EQ(s->dist_scale_d, 1u << 20);
    uint64_t k[PS_LENS_VIG_TERMS], kr[PS_LENS_WARP_TERMS];
    CHECK(ps_lens_shot_vignette(s, k) && ps_lens_shot_warp(s, kr));
    for (int i = 0; i < 3; ++i) CHECK_EQ(k[i], dbits(x->k[i]));
    for (int i = 0; i < 4; ++i) CHECK_EQ(kr[i], dbits(x->kr[i]));
    printf("NEFInfo %s: vignette %d/%d/%d, distortion %d/%d/%d, scale %d (/2^20): "
           "FixVignetteRadial %.9g %.9g %.9g, WarpRectilinear2 %.9g %.9g %.9g %.9g\n", name,
           s->vig_n[0], s->vig_n[1], s->vig_n[2], s->dist_n[0], s->dist_n[1], s->dist_n[2],
           (int)s->dist_scale_n, x->k[0], x->k[1], x->k[2], x->kr[0], x->kr[1], x->kr[2], x->kr[3]);
}

static void test_dng_meta(const nef_meta *m)
{
    ps_dng_meta d;
    nef_fill_dng_meta(m, 16512, 11008, "z7ii-pixelshift adaptive x2", &d);
    CHECK_EQ(d.width, 16512); CHECK_EQ(d.height, 11008);
    CHECK_STR(d.make, "NIKON CORPORATION");
    CHECK_STR(d.model, "NIKON Z 7_2");
    CHECK_STR(d.unique_model, "Nikon Z 7II");
    CHECK_STR(d.software, "z7ii-pixelshift adaptive x2");
    CHECK_STR(d.profile_name, "z7ii-pixelshift linear");
    CHECK_STR(d.datetime, "2020:12:12 11:50:45");
    CHECK_STR(d.lens_model, "NIKKOR Z 24-70mm f/2.8 S");
    CHECK_EQ(d.color_matrix1[0].n, 13705); CHECK_EQ(d.color_matrix1[0].d, 10000);
    CHECK_EQ(d.color_matrix1[8].n, 7618);
    CHECK_EQ(d.has_matrix2, 0);
    CHECK_EQ(d.illuminant1, 21);
    CHECK_EQ(d.iso, 100);
    CHECK_EQ(d.orientation, 1);
    /* 0031: R gain 1.94140625 -> neutral 1024/1988, B 1.150390625 -> 1024/1178 */
    CHECK_EQ(d.as_shot_neutral[0].n, 1024); CHECK_EQ(d.as_shot_neutral[0].d, 1988);
    CHECK_EQ(d.as_shot_neutral[1].n, 1); CHECK_EQ(d.as_shot_neutral[1].d, 1);
    CHECK_EQ(d.as_shot_neutral[2].n, 1024); CHECK_EQ(d.as_shot_neutral[2].d, 1178);
    CHECK_EQ(d.baseline_noise.n, 1); CHECK_EQ(d.baseline_noise.d, 1);
    CHECK_EQ(d.baseline_exposure.n, 0); CHECK_EQ(d.baseline_exposure.d, 1);
    CHECK_EQ(d.crop_width, 0);
    /* Not in the lens table: names, serial and LensSpecification as read; OpcodeList3 from
     * the shot's own NEFInfo coefficients (FixVignetteRadial + one-plane WarpRectilinear2). */
    CHECK_STR(d.lens_make, "NIKON");
    CHECK_STR(d.lens_serial, "20019155");
    CHECK_STR(d.body_serial, "6000842");
    CHECK(d.artist == 0 && d.copyright == 0 && d.image_description == 0);
    CHECK_EQ(d.has_lens_spec, 1);
    CHECK_EQ(d.opcode_list3_bytes, 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1);
    uint8_t ops[PS_DNG_OPCODE_LIST3_MAX];
    CHECK_EQ(ps_lens_opcode_list3_shot(0, &m->lens_shot, 16512, 11008, m->fnumber, ops, sizeof ops),
             d.opcode_list3_bytes);
    CHECK(!memcmp(ops, d.opcode_list3, d.opcode_list3_bytes));
    /* The same frame as if a Viltrox AF 14mm f/4.0 Z had been on the body (no NEFInfo data). */
    nef_meta v = *m;
    ps_lens_shot_parse(0, 0, &v.lens_shot);
    snprintf(v.lens_make, sizeof(v.lens_make), "%s", "");
    snprintf(v.lens_model, sizeof(v.lens_model), "%s", "Viltrox AF 14mm f/4.0 Z");
    snprintf(v.lens_serial, sizeof(v.lens_serial), "%s", "0");
    v.focal_length = (ps_urational){14, 1};
    v.fnumber = (ps_urational){8, 1};
    nef_fill_dng_meta(&v, 16512, 11008, "z7ii-pixelshift adaptive x2", &d);
    CHECK_STR(d.lens_make, "Viltrox");
    CHECK_STR(d.lens_model, "Viltrox AF 14mm f/4.0 Z/FE");
    CHECK(d.lens_serial == 0);
    CHECK_EQ(d.lens_spec[0].n, 14); CHECK_EQ(d.lens_spec[2].n, 4);
    CHECK_EQ(d.opcode_list3_bytes, 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1);   /* FixVignetteRadial + WarpRectilinear2 */
#ifdef T_LIBRAW
    libraw_data_t *lr = libraw_init(0);
    if (lr && !libraw_open_file(lr, p31)) {
        int bad = 0;
        for (int i = 0; i < 9; ++i) {
            double v = lr->color.cam_xyz[i / 3][i % 3] * 10000.0;
            long iv = (long)(v < 0 ? v - 0.5 : v + 0.5);
            bad += iv != d.color_matrix1[i].n;
        }
        CHECK_EQ(bad, 0);
        printf("ColorMatrix1 vs LibRaw cam_xyz: %d differences\n", bad);
    }
    if (lr) libraw_close(lr);
#endif
    printf("nef_fill_dng_meta ok\n");
}

static void test_errors(void)
{
    nef_meta m;
    char err[256] = "", bogus[700];
    CHECK(nef_read_meta("/nonexistent/file.NEF", &m, err, sizeof(err)) != 0);
    snprintf(bogus, sizeof(bogus), "%s/test_nef_io_bogus.NEF", work);
    FILE *f = fopen(bogus, "wb");
    if (f) { fputs("MM\0*not a nef at all", f); fclose(f); }
    CHECK(nef_read_meta(bogus, &m, err, sizeof(err)) != 0);
    remove(bogus);
    printf("error paths ok (%s)\n", err);
}

/* Another body: the same container with IFD0 Model "NIKON Z 6_2" must be refused before
 * anything else is read (only the first 1 MiB of the sample is copied). */
static void test_other_model(const char *src)
{
    char path[700], err[256] = "";
    snprintf(path, sizeof(path), "%s/test_nef_io_other_model.NEF", work);
    FILE *in = fopen(src, "rb"), *out = fopen(path, "wb");
    unsigned char *buf = malloc(1u << 20);
    size_t n = in && buf ? fread(buf, 1, 1u << 20, in) : 0, patched = 0;
    for (size_t i = 0; i + 12 <= n; ++i)
        if (!memcmp(buf + i, "NIKON Z 7_2", 12)) { buf[i + 8] = '6'; ++patched; }
    if (out) fwrite(buf, 1, n, out);
    if (in) fclose(in);
    if (out) fclose(out);
    free(buf);
    nef_meta m;
    CHECK(patched >= 1);
    CHECK(nef_read_meta(path, &m, err, sizeof(err)) != 0);
    CHECK(strstr(err, "Z 7II NEFs only") != 0);
    remove(path);
    printf("other body refused (%zu Model strings patched): %s\n", patched, err);
}

/* F14 (PRIOR_ART.md): a packed 14-bit strip must hold exactly rows x padded row bytes, as LibRaw
 * and the camera glue require; StripByteCounts 16 bytes longer (the file padded so the strip
 * still fits) or shorter is refused. */
static void test_strip_size(const char *src, uint64_t strip_bytes)
{
    char path[700], err[256] = "";
    snprintf(path, sizeof(path), "%s/test_nef_io_strip.NEF", work);
    FILE *in = fopen(src, "rb");
    if (!in) { CHECK(0); return; }
    fseek(in, 0, SEEK_END);
    long len = ftell(in);
    fseek(in, 0, SEEK_SET);
    unsigned char *buf = len > 0 ? malloc((size_t)len) : 0;
    size_t n = buf ? fread(buf, 1, (size_t)len, in) : 0;
    fclose(in);
    /* the raw SubIFD entry: tag 0x0117, LONG, count 1, value strip_bytes (little-endian) */
    unsigned char ent[12] = {0x17, 0x01, 4, 0, 1, 0, 0, 0};
    for (int i = 0; i < 4; ++i) ent[8 + i] = (unsigned char)(strip_bytes >> (8 * i));
    size_t at = 0, hits = 0;
    for (size_t i = 0; buf && i + 12 <= n && i < (1u << 20); ++i)
        if (!memcmp(buf + i, ent, 12)) { at = i; ++hits; }
    CHECK_EQ(hits, 1);
    static const int delta[3] = {16, -16, 0};
    for (int k = 0; k < 3 && hits == 1; ++k) {
        uint32_t v = (uint32_t)(strip_bytes + (int64_t)delta[k]);
        for (int i = 0; i < 4; ++i) buf[at + 8 + i] = (unsigned char)(v >> (8 * i));
        FILE *out = fopen(path, "wb");
        static const unsigned char pad[16];
        if (out) { fwrite(buf, 1, n, out); fwrite(pad, 1, sizeof pad, out); fclose(out); }  /* room for +16 */
        nef_meta m;
        err[0] = 0;
        int rc = nef_read_meta(path, &m, err, sizeof(err));
        if (delta[k]) CHECK(rc != 0);
        else CHECK_EQ(rc, 0);
        printf("packed strip %+d bytes: %s%s\n", delta[k], rc ? "refused: " : "accepted", rc ? err : "");
    }
    remove(path);
    free(buf);
}

/* MakerNote 0x0c white balance far outside the camera's range (R 2^32-1 over 1, B 1 over
 * 2^32-1) is refused; it overflowed the Q10 conversion (fuzz_nef_io, float-cast-overflow). */
static void test_wb_range(const char *src, uint64_t wb_offset)
{
    char path[700], err[256] = "";
    snprintf(path, sizeof(path), "%s/test_nef_io_wb.NEF", work);
    FILE *in = fopen(src, "rb");
    if (!in || !wb_offset) { if (in) fclose(in); CHECK(0); return; }
    fseek(in, 0, SEEK_END);
    long len = ftell(in);
    fseek(in, 0, SEEK_SET);
    unsigned char *buf = len > 0 ? malloc((size_t)len) : 0;
    size_t n = buf ? fread(buf, 1, (size_t)len, in) : 0;
    fclose(in);
    if (!buf || n != (size_t)len || wb_offset + 16 > n) { free(buf); CHECK(0); return; }
    static const unsigned char levels[16] = {0xff, 0xff, 0xff, 0xff, 1, 0, 0, 0,   /* R */
                                             1, 0, 0, 0, 0xff, 0xff, 0xff, 0xff};  /* B */
    memcpy(buf + wb_offset, levels, sizeof levels);
    FILE *out = fopen(path, "wb");
    if (out) { fwrite(buf, 1, n, out); fclose(out); }
    nef_meta m;
    int rc = nef_read_meta(path, &m, err, sizeof(err));
    CHECK(rc != 0);
    CHECK(strstr(err, "white balance") != 0);
    printf("white balance out of range: %s%s\n", rc ? "refused: " : "accepted", rc ? err : "");
    remove(path);
    free(buf);
}

/* A series is one exposure through one lens (the camera glue's merge_same_series): a frame
 * whose Exif ISO differs from the first frame's is refused, naming the field. */
static void test_burst_series(const char *src, const nef_meta *m)
{
    char path[700], err[256] = "";
    snprintf(path, sizeof(path), "%s/test_nef_io_series.NEF", work);
    FILE *in = fopen(src, "rb");
    if (!in || !m->iso_offset) { if (in) fclose(in); CHECK(0); return; }
    fseek(in, 0, SEEK_END);
    long len = ftell(in);
    fseek(in, 0, SEEK_SET);
    unsigned char *buf = len > 0 ? malloc((size_t)len) : 0;
    size_t n = buf ? fread(buf, 1, (size_t)len, in) : 0;
    fclose(in);
    uint32_t iso2 = m->info.iso == 200 ? 400 : 200;
    if (buf && m->iso_offset + 2 <= n) { buf[m->iso_offset] = (unsigned char)iso2; buf[m->iso_offset + 1] = (unsigned char)(iso2 >> 8); }
    FILE *out = fopen(path, "wb");
    if (out && buf) { fwrite(buf, 1, n, out); fclose(out); } else if (out) fclose(out);
    free(buf);
    char *same[2] = {(char *)src, (char *)src}, *mixed[2] = {(char *)src, path};
    burst b;
    CHECK_EQ(burst_open_files(&b, same, 2, err, sizeof(err)), 0);
    burst_free(&b);
    CHECK(burst_open_files(&b, mixed, 2, err, sizeof(err)) != 0);
    CHECK(strstr(err, "ISO differs") != 0);
    printf("series check: ISO %u then %u refused: %s\n", m->info.iso, iso2, err);
    remove(path);
}

int main(void)
{
    const char *e = getenv("Z7PS_SAMPLES"), *home = getenv("HOME");
    if (!home) home = ".";
    if (e) snprintf(samples, sizeof(samples), "%s", e);
    else snprintf(samples, sizeof(samples), "%s/z7ii-refs/samples-rpu", home);
    e = getenv("Z7PS_WORK");
    if (e) snprintf(work, sizeof(work), "%s", e);
    else snprintf(work, sizeof(work), "%s/z7ii-refs/work/nef_io", home);
    if (!exists(work)) {
        e = getenv("TMPDIR");
        snprintf(work, sizeof(work), "%s", e ? e : "/tmp");
        size_t l = strlen(work);
        if (l > 1 && work[l - 1] == '/') work[l - 1] = 0;
    }
    snprintf(p31, sizeof(p31), "%s/Z72_0031.NEF", samples);
    snprintf(p27, sizeof(p27), "%s/Z72_0027.NEF", samples);
#ifdef T_LIBRAW
    printf("LibRaw %s cross-check enabled\n", libraw_version());
#else
    printf("LibRaw cross-check not compiled in (skipped)\n");
#endif

    test_nominal();
    test_burst_memory();
    test_errors();

    if (!exists(p31) || !exists(p27)) {
        printf("samples not found in %s: NEF tests skipped\n", samples);
    } else {
        static const struct expect x31 = {p31, NEF_PACKED14, 5134848, 80106240, {1988, 1024, 1024, 1178},
                                          "2020:12:12 11:50:45", "57", 99, -180, 0x9504};
        static const struct expect x27 = {p27, NEF_LOSSLESS, 5120512, 48992260, {1978, 1024, 1024, 1186},
                                          "2020:12:12 11:47:42", "60", 62, -194, 0x9510};
        nef_meta m31, m27;
        check_meta(&x31, &m31);
        check_meta(&x27, &m27);
        test_strip_size(p31, x31.bytes);
        test_burst_series(p31, &m31);
        test_wb_range(p31, m31.wb_offset);
        static const struct shot_expect s31 = {
            {105883, -61110, 436975}, {23257, -26388, 50231}, 64005,
            {0x1.9c939c0306aedp-4, -0x1.db0cb24f117e7p-5, 0x1.a78e863b7d9cfp-2},
            {0x1.e28ba35be152ap-1, 0x1.560f2163f0975p-6, -0x1.83a04cf78ffbdp-6, 0x1.707982443c1a0p-5}};
        static const struct shot_expect s27 = {
            {106391, -62410, 437359}, {23127, -26435, 50080}, 63511,
            {0x1.9e8e5882611e1p-4, -0x1.e527c6fc00e66p-5, 0x1.a7edcf49049b5p-2},
            {0x1.e2c28318692e9p-1, 0x1.544c55fcb948bp-6, -0x1.847d33f9f8c44p-6, 0x1.6f87b84e20013p-5}};
        check_lens_shot(&m31, &s31, "Z72_0031");
        check_lens_shot(&m27, &s27, "Z72_0027");
        uint16_t *f31 = decode_and_bench(p31, &m31, "Z72_0031");
        uint16_t *f27 = decode_and_bench(p27, &m27, "Z72_0027");
#ifdef T_LIBRAW
        if (f31) {
            long long bad = libraw_mismatch(p31, f31, 8288, 5520);
            CHECK_EQ(bad, 0);
            printf("LibRaw cross-check Z72_0031 (packed14): %lld mismatches of %d samples\n", bad, 8288 * 5520);
        }
        if (f27) {
            long long bad = libraw_mismatch(p27, f27, 8288, 5520);
            CHECK_EQ(bad, 0);
            printf("LibRaw cross-check Z72_0027 (lossless): %lld mismatches of %d samples\n", bad, 8288 * 5520);
        }
#endif
        test_other_model(p31);
        if (f31) test_access(p31, &m31, f31);
        if (f27) test_access(p27, &m27, f27);
        test_dng_meta(&m31);
        if (f31 && f27) {
            test_writer(f27, &m31);
            test_burst_files(f31, f27);
        }
        free(f31);
        free(f27);
    }
    if (failures) {
        printf("test_nef_io: %d FAILURES\n", failures);
        return 1;
    }
    printf("test_nef_io: all tests passed\n");
    return 0;
}
