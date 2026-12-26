/* SPDX-License-Identifier: MIT */
/*
 * test_wrap: the desktop-only `wrap` path (other cameras' pixel-shift raws as Z 7II NEFs).
 * Without network or raw files: frame order/flip selection, canvas geometry (centre crop,
 * mirror and black padding, CFA sites kept under flips, level gain) and, when the CC0
 * template Z72_0031.NEF is present ($Z7PS_SAMPLES), the metadata written by
 * nef_write_wrapped and read back by nef_read_meta. Temporary files go to $Z7PS_WORK.
 */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "burst.h"
#include "nef_io.h"
#include "wrap.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

static int exists(const char *p)
{
    struct stat st;
    return !stat(p, &st);
}

/* Shifts of a 4-frame series given in a scrambled order and mirrored: the picker must undo it. */
static void test_pick_order(void)
{
    static const double nx[4] = {0, -1, -1, 0}, ny[4] = {0, 0, 1, 1};
    static const unsigned perm[4] = {2, 0, 3, 1};   /* source i holds nominal slot perm[i] */
    for (int flip = 0; flip < 4; ++flip) {
        double dx[4], dy[4];
        for (unsigned i = 0; i < 4; ++i) {
            double x = nx[perm[i]] - nx[perm[0]], y = ny[perm[i]] - ny[perm[0]];
            dx[i] = ((flip & WRAP_FLIP_H) ? -x : x) + 0.01 * i;
            dy[i] = ((flip & WRAP_FLIP_V) ? -y : y) - 0.01 * i;
        }
        int f = -1;
        unsigned order[4] = {9, 9, 9, 9};
        double rms = wrap_pick_order(dx, dy, 4, &f, order);
        CHECK(rms < 0.05);
        /* The square pattern has more than one exact relabelling (e.g. a vertical flip with
         * the order reversed): check that the chosen one maps the shifts onto the pattern. */
        for (unsigned k = 0; k < 4; ++k) {
            double ex = dx[order[k]] - dx[order[0]], ey = dy[order[k]] - dy[order[0]];
            if (f & WRAP_FLIP_H) ex = -ex;
            if (f & WRAP_FLIP_V) ey = -ey;
            CHECK(fabs(ex - nx[k]) < 0.05 && fabs(ey - ny[k]) < 0.05);
        }
        if (flip == WRAP_FLIP_NONE) {
            CHECK_EQ(f, WRAP_FLIP_NONE);
            for (unsigned k = 0; k < 4; ++k) CHECK_EQ(perm[order[k]], k);
        }
    }
}

/* Source sample value: encodes plane row, column and CFA site, above a black of 100. */
static uint16_t code(uint32_t y, uint32_t x)
{
    return (uint16_t)(100 + ((y & 1u) * 2u + (x & 1u)) * 1000u + ((y >> 1) % 31u) * 31u + (x >> 1) % 31u);
}

static void fill_src(wrap_src *s, uint32_t w, uint32_t h, uint32_t white)
{
    memset(s, 0, sizeof *s);
    s->width = w;
    s->height = h;
    s->white = white;
    for (int c = 0; c < 4; ++c) { s->black[c] = 100; s->wb[c] = 1.0; }
    s->px = malloc((size_t)w * h * sizeof(uint16_t));
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) s->px[(size_t)y * w + x] = code(y, x);
}

static void test_canvas(void)
{
    const uint32_t W = NEF_Z7II_RAW_WIDTH, H = NEF_Z7II_RAW_HEIGHT;
    uint16_t *cv = malloc((size_t)W * H * sizeof(uint16_t));
    uint16_t black[4];
    uint32_t g;
    wrap_src s;
    /* Smaller source: centred, padding mirrored per plane; 14-bit white keeps the values. */
    fill_src(&s, 1000, 800, 16383);
    const uint32_t offx = (NEF_Z7II_WIDTH / 2 - 500) / 2, offy = (NEF_Z7II_HEIGHT / 2 - 400) / 2;
    for (int flip = 0; flip < 4; ++flip) {
        CHECK_EQ(wrap_canvas(&s, flip, WRAP_PAD_MIRROR, 1.0, cv, black, &g), 0);
        CHECK_EQ(g, 65536);
        CHECK_EQ(black[0], 100);
        /* every canvas sample comes from the same CFA site */
        unsigned bad_site = 0;
        for (uint32_t y = 0; y < H; y += 7)
            for (uint32_t x = 0; x < W; x += 5) {
                uint16_t v = cv[(size_t)y * W + x];
                if ((unsigned)(v - 100) / 1000u != (y & 1u) * 2u + (x & 1u)) ++bad_site;
            }
        CHECK_EQ(bad_site, 0);
        if (flip == WRAP_FLIP_NONE) {
            /* first source quad at the expected place */
            uint32_t y0 = NEF_Z7II_TOP + 2 * offy, x0 = NEF_Z7II_LEFT + 2 * offx;
            CHECK_EQ(cv[(size_t)y0 * W + x0], code(0, 0));
            CHECK_EQ(cv[(size_t)(y0 + 1) * W + x0 + 1], code(1, 1));
            CHECK_EQ(cv[(size_t)(y0 + 10) * W + x0 + 21], code(10, 21));
            /* mirror: the plane column left of the source repeats source plane column 0 */
            CHECK_EQ(cv[(size_t)y0 * W + x0 - 2], code(0, 0));
            CHECK_EQ(cv[(size_t)y0 * W + x0 - 4], code(0, 2));
        } else if (flip == WRAP_FLIP_HV) {
            /* first canvas quad of the source = last full quad of the source, rotated 180 deg */
            uint32_t y0 = NEF_Z7II_TOP + 2 * ((NEF_Z7II_HEIGHT / 2 - 399) / 2);
            uint32_t x0 = NEF_Z7II_LEFT + 2 * ((NEF_Z7II_WIDTH / 2 - 499) / 2);
            CHECK_EQ(cv[(size_t)y0 * W + x0], code(800 - 2, 1000 - 2));
            CHECK_EQ(cv[(size_t)y0 * W + x0 + 2], code(800 - 2, 1000 - 4));
        }
    }
    /* Black padding outside the source; level gain for a 12-bit white and a level scale. */
    CHECK_EQ(wrap_canvas(&s, WRAP_FLIP_NONE, WRAP_PAD_BLACK, 1.0, cv, black, &g), 0);
    CHECK_EQ(cv[0], 100);
    CHECK_EQ(cv[(size_t)(NEF_Z7II_TOP + 2 * offy) * W + NEF_Z7II_LEFT + 2 * offx - 2], 100);
    free(s.px);
    fill_src(&s, 1000, 800, 4195);   /* white - black = 4095: gain (16383-100)/4095 */
    CHECK_EQ(wrap_canvas(&s, WRAP_FLIP_NONE, WRAP_PAD_MIRROR, 0.5, cv, black, &g), 0);
    CHECK(fabs(g / 65536.0 - 0.5 * 16283.0 / 4095.0) < 1e-4);
    {
        uint32_t y0 = NEF_Z7II_TOP + 2 * offy, x0 = NEF_Z7II_LEFT + 2 * offx;
        double want = 100 + (code(4, 6) - 100) * (g / 65536.0);
        CHECK(fabs(cv[(size_t)(y0 + 4) * W + x0 + 6] - want) <= 0.5 + 1e-9);
    }
    free(s.px);
    /* Larger source: centre crop. */
    fill_src(&s, NEF_Z7II_WIDTH + 40, NEF_Z7II_HEIGHT + 20, 16383);
    CHECK_EQ(wrap_canvas(&s, WRAP_FLIP_NONE, WRAP_PAD_MIRROR, 1.0, cv, black, &g), 0);
    CHECK_EQ(cv[(size_t)NEF_Z7II_TOP * W + NEF_Z7II_LEFT], code(10, 20));
    free(s.px);
    free(cv);
}

static void test_metadata(const char *tmpl, const char *work)
{
    char out[700], err[512];
    snprintf(out, sizeof out, "%s/test_wrap_frame.NEF", work);
    uint16_t *raw = malloc((size_t)NEF_Z7II_RAW_WIDTH * NEF_Z7II_RAW_HEIGHT * sizeof(uint16_t));
    for (size_t i = 0; i < (size_t)NEF_Z7II_RAW_WIDTH * NEF_Z7II_RAW_HEIGHT; ++i) raw[i] = (uint16_t)(256 + i % 977);
    nef_wrap_meta wm;
    memset(&wm, 0, sizeof wm);
    wm.iso = 800;
    wm.black[0] = 256; wm.black[1] = 257; wm.black[2] = 258; wm.black[3] = 259;
    wm.wb_r_512 = 1272;   /* 2.484 */
    wm.wb_b_512 = 932;    /* 1.820 */
    snprintf(wm.artist, sizeof wm.artist, "wrap IMGP9855.PEF s3 g1.0000");
    CHECK_EQ(nef_write_wrapped(tmpl, out, raw, -16, 16, &wm, err, sizeof err), 0);
    nef_meta m;
    CHECK_EQ(nef_read_meta(out, &m, err, sizeof err), 0);
    CHECK_EQ(m.info.iso, 800);
    CHECK_EQ(m.info.black[0], 256);
    CHECK_EQ(m.info.black[3], 259);
    CHECK_EQ(m.info.white, 16383);
    CHECK_EQ(m.info.wb_q10[0], 1272 * 2);   /* R over the G mean, Q10 */
    CHECK_EQ(m.info.wb_q10[3], 932 * 2);
    CHECK_EQ(m.info.wb_q10[1], 1024);
    CHECK(m.info.recorded_valid);
    CHECK_EQ(m.info.recorded_dx_q8, -256);
    CHECK_EQ(m.info.recorded_dy_q8, 256);
    CHECK(!strcmp(m.artist, "wrap IMGP9855.PEF s3 g1.0000"));
    char e2[512];
    uint16_t *back = nef_load_full(out, &m, e2, sizeof e2);
    CHECK(back && !memcmp(back, raw, (size_t)NEF_Z7II_RAW_WIDTH * NEF_Z7II_RAW_HEIGHT * sizeof(uint16_t)));
    free(back);
    remove(out);
    free(raw);
    printf("wrap metadata round trip: ISO, black, WB, position and Artist read back\n");
}

int main(void)
{
    test_pick_order();
    test_canvas();
    const char *e = getenv("Z7PS_SAMPLES"), *home = getenv("HOME");
    char samples[512], work[512], tmpl[600];
    if (!home) home = ".";
    snprintf(samples, sizeof samples, "%s", e ? e : "");
    if (!e) snprintf(samples, sizeof samples, "%s/z7ii-refs/samples-rpu", home);
    e = getenv("Z7PS_WORK");
    if (e) snprintf(work, sizeof work, "%s", e);
    else snprintf(work, sizeof work, "%s/z7ii-refs/work", home);
    if (!exists(work)) {
        e = getenv("TMPDIR");
        snprintf(work, sizeof work, "%s", e ? e : "/tmp");
        size_t l = strlen(work);
        if (l > 1 && work[l - 1] == '/') work[l - 1] = 0;
    }
    snprintf(tmpl, sizeof tmpl, "%s/Z72_0031.NEF", samples);
    if (exists(tmpl)) test_metadata(tmpl, work);
    else printf("template %s not found: metadata round trip skipped\n", tmpl);
    printf("LibRaw %s\n", wrap_available() ? "available: wrap command enabled" : "not compiled in: wrap command disabled");
    if (failures) { fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    printf("test_wrap: OK\n");
    return 0;
}
