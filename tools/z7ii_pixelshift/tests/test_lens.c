/* SPDX-License-Identifier: MIT */
/* Tests for core/ps_lens.c (lens table match, OpcodeList3 serialisation, model accuracy) and
 * the optional tags of core/ps_dng.c, for Nikon Z 7II pixel-shift DNGs (8256 x 5504 at 1x,
 * 16512 x 11008 at 2x).
 *
 * The model checks rebuild the Lensfun mappings from the table's exact source coefficients
 * (ptlens, TCA, pa) and the pixel geometry alone, not from the generator's numbers, and apply
 * the DNG SDK formulas (dng_filter_warp::GetSrcPixelPosition, radial only;
 * dng_vignette_radial_function). Besides the real table, a table generated at build time from
 * the made-up fixture tests/data/lensfun_fixture.xml covers three-plane WarpRectilinear2 (TCA)
 * and FixVignetteRadial. Small DNGs are written to $Z7PS_WORK (default
 * ~/z7ii-refs/work/lens, else $TMPDIR or /tmp), checked with exiftool -validate and LibRaw
 * when available, and deleted. */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "ps_core.h"
#include "ps_dng.h"
#include "ps_lens.h"
#if defined(Z7PS_HAVE_LENS_FIXTURE)
#include "ps_lens_fixture_db.h"
#endif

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
#elif __has_include("/opt/homebrew/include/libraw/libraw.h")
#include "/opt/homebrew/include/libraw/libraw.h"
#define TEST_WITH_LIBRAW 1
#elif __has_include("/usr/local/include/libraw/libraw.h")
#include "/usr/local/include/libraw/libraw.h"
#define TEST_WITH_LIBRAW 1
#endif
#endif

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static const ps_urational NONE = {0, 0};
static ps_urational R(uint32_t n, uint32_t d) { ps_urational r = {n, d}; return r; }

static const ps_lens_entry *by_model(const char *model)
{
    for (uint32_t i = 0; i < ps_lens_count(); ++i)
        if (!strcmp(ps_lens_at(i)->model, model)) return ps_lens_at(i);
    return 0;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static double dbl(uint64_t bits) { double d; memcpy(&d, &bits, 8); return d; }
static double be_dbl(const uint8_t *p) { return dbl(be64(p)); }
static uint32_t rd16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

#define L35 "Viltrox AF 35mm f/1.2 LAB Z"
#define L14 "Viltrox AF 14mm f/4.0 Z"          /* what the body writes */
#define L14N "Viltrox AF 14mm f/4.0 Z/FE"      /* normalised: the Lensfun model name */

static void test_table(void)
{
    CHECK(ps_lens_count() == 2, "2 lenses, got %u", ps_lens_count());
    CHECK(ps_lens_at(ps_lens_count()) == 0, "out of range");
    for (uint32_t i = 0; i < ps_lens_count(); ++i) {
        const ps_lens_entry *e = ps_lens_at(i);
        CHECK(memchr(e->make, 0, sizeof e->make) && memchr(e->model, 0, sizeof e->model), "NUL-terminated");
        CHECK(e->spec[1] && e->spec[3] && e->spec[5] && e->spec[7], "spec denominators");
    }
    const ps_lens_entry *e35 = by_model(L35), *e14 = by_model(L14N);
    CHECK(e35 && e14, "both Viltrox lenses in the table");
    if (!e35 || !e14) return;
    CHECK(!strcmp(e35->make, "Viltrox") && !strcmp(e14->make, "Viltrox"), "make");
    CHECK(e35->lens_id == 2820 && e35->lens_id_shared && e14->lens_id == 0, "lens ids");
    /* 35 mm: vignetting only (lens data from Nikon NEFs, f/1.2..f/8, reused up to f/22) */
    CHECK(e35->warp_planes == 0, "35 mm: no distortion or TCA data");
    CHECK(e35->vig_count == 26, "35 mm: FixVignetteRadial at 26 third stops f/1.2..f/22, got %u", e35->vig_count);
    /* 14 mm: Lensfun distortion (one plane, no TCA) + own vignetting at f/10 used for f/4..f/22 */
    CHECK(e14->warp_planes == 1, "14 mm: one-plane WarpRectilinear2 (distortion only)");
    CHECK(e14->vig_count == 16, "14 mm: FixVignetteRadial at 16 third stops f/4..f/22, got %u", e14->vig_count);
    CHECK(e35->constant_serial[0] == 20013077u, "35 mm constant serial");
    /* Lensfun misc.xml:2940-2951, exact decimals */
    CHECK(e14->ptlens_e8[0] == 3431000 && e14->ptlens_e8[1] == -11264000 && e14->ptlens_e8[2] == 9647000,
          "ptlens a b c");
}

static void test_find(void)
{
    const ps_lens_entry *e35 = by_model(L35), *e14 = by_model(L14N);
    CHECK(ps_lens_find(L35, 0, R(35, 1), R(12, 10)) == e35, "35 by name");
    CHECK(ps_lens_find(L35 "   ", 0, R(35, 1), R(56, 10)) == e35, "trailing spaces ignored");
    CHECK(ps_lens_find("Viltrox AF 35mm f/1.2 Z", 0, R(35, 1), R(8, 1)) == e35, "old lens firmware string");
    CHECK(ps_lens_find(L35, 0, NONE, NONE) == e35, "unknown focal/aperture not checked");
    CHECK(ps_lens_find(L35, 0, R(16, 1), R(56, 10)) == 0, "focal 16 mm does not fit the 35 mm");
    CHECK(ps_lens_find(L35, 0, R(36, 1), NONE) == e35 && ps_lens_find(L35, 0, R(37, 1), NONE) == 0,
          "focal tolerance 1 mm");
    CHECK(ps_lens_find(L35, 0, R(35, 1), R(1, 1)) == 0, "f/1.0 is wider than the lens");
    CHECK(ps_lens_find(L35, 0, R(35, 1), R(115, 100)) == e35, "f/1.15 within 5 %%");
    CHECK(ps_lens_find(L35, 0, R(35, 1), R(113, 100)) == 0, "f/1.13 rejected");
    CHECK(ps_lens_find(L35, 2820, R(16, 1), NONE) == 0, "a fitting ID does not override a name");
    CHECK(ps_lens_find("viltrox af 35mm f/1.2 lab z", 0, R(35, 1), NONE) == e35, "case ignored");
    CHECK(ps_lens_find("VILTROX AF 35 mm F1.2 LAB Z", 0, R(35, 1), R(12, 10)) == e35, "spaces and '/' ignored");
    CHECK(ps_lens_find("  Viltrox AF 14mm F4.0 Z", 0, R(14, 1), R(4, 1)) == e14, "14 mm, F4.0 spelling");
    CHECK(ps_lens_find("Viltrox AF 14mm f/4.0 Z FE", 0, R(14, 1), NONE) == e14, "Z FE for Z/FE");
    CHECK(ps_lens_find("Viltrox AF 35mm f/1.2 LAB", 0, R(35, 1), NONE) == 0, "a shorter name does not match");
    CHECK(ps_lens_find("Viltrox AF 35mm f/1.2 LAB Z II", 0, R(35, 1), NONE) == 0, "a longer name does not match");
    CHECK(ps_lens_find("VILTROX AF 35MM F1.2 LAB Z", 0, R(14, 1), NONE) == 0, "tolerant name, focal still checked");
    CHECK(ps_lens_find(L14, 0, R(14, 1), R(4, 1)) == e14, "14 by name");
    CHECK(ps_lens_find(L14, 0, R(140, 10), R(16, 1)) == e14, "14 at f/16, focal 140/10");
    CHECK(ps_lens_find(L14, 0, R(24, 1), NONE) == 0, "focal 24 mm does not fit the 14 mm");
    CHECK(ps_lens_find(L14, 0, R(14, 1), R(28, 10)) == 0, "f/2.8 does not fit the 14 mm");
    CHECK(ps_lens_find("NIKKOR Z 24-70mm f/2.8 S", 13, R(70, 1), R(11, 1)) == 0, "Nikkor: not in the table");
    CHECK(ps_lens_find("", 0, NONE, NONE) == 0 && ps_lens_find(0, 0, NONE, NONE) == 0, "nothing");
    /* LensID is secondary: 2820 is shared with the Viltrox AF 16mm F1.8 (exiv2). */
    CHECK(ps_lens_find(0, 2820, R(35, 1), R(2, 1)) == e35, "ID 2820 at 35 mm");
    CHECK(ps_lens_find("Viltrox AF 16/1.8 Z", 2820, R(16, 1), R(18, 10)) == 0, "ID 2820 at 16 mm: the 16/1.8");
    CHECK(ps_lens_find(0, 2820, NONE, NONE) == 0, "shared ID without focal length");
    CHECK(ps_lens_find(0, 2821, R(35, 1), NONE) == 0, "other ID");
    /* huge rationals are reduced, not overflowed */
    CHECK(ps_lens_find(L35, 0, R(3500000000u, 100000000u), R(4000000000u, 1000000000u)) == e35, "large rationals");
}

static void test_serial(void)
{
    const ps_lens_entry *e35 = by_model(L35), *e14 = by_model(L14N);
    CHECK(ps_lens_serial_is_constant(e35, "20013077"), "35 mm constant serial");
    CHECK(ps_lens_serial_is_constant(e35, " 20013077  "), "padded");
    CHECK(!ps_lens_serial_is_constant(e35, "20013078"), "other serial kept");
    CHECK(!ps_lens_serial_is_constant(e35, "A20013077"), "not numeric: kept");
    CHECK(ps_lens_serial_is_constant(e14, "0"), "14 mm writes 0");
    CHECK(ps_lens_serial_is_constant(0, "0000") && ps_lens_serial_is_constant(0, "   ") &&
          ps_lens_serial_is_constant(0, 0), "empty or zero: dropped for every lens");
    CHECK(!ps_lens_serial_is_constant(0, "20019155"), "Nikkor serial kept");
}

/* Parse an OpcodeList3 and check every field against the entry (vig = the expected
 * FixVignetteRadial gain or 0). Returns the number of opcodes seen. */
static unsigned check_opcodes(const uint8_t *b, uint32_t n, const ps_lens_entry *e, const ps_lens_vignette *vig)
{
    CHECK(n >= 4, "list too short");
    uint32_t count = be32(b), off = 4;
    unsigned seen = 0;
    CHECK(count == (vig ? 1u : 0u) + (e->warp_planes ? 1u : 0u), "opcode count %u", count);
    for (uint32_t k = 0; k < count && off + 16 <= n; ++k) {
        uint32_t id = be32(b + off), ver = be32(b + off + 4), flags = be32(b + off + 8), bytes = be32(b + off + 12);
        const uint8_t *p = b + off + 16;
        CHECK(off + 16 + bytes <= n, "opcode %u inside the list", k);
        CHECK(flags == 1, "opcode %u optional", k);
        if (id == 3) {
            /* DNG 1.3 FixVignetteRadial: k0..k4, cx, cy (SDK ParamBytes = 7 x 8) */
            CHECK(k == 0 && vig, "FixVignetteRadial first, only when expected");
            CHECK(ver == 0x01030000u && bytes == 56, "FVR version/size %08x %u", ver, bytes);
            for (int i = 0; i < 5 && vig; ++i) CHECK(be64(p + 8 * i) == vig->k[i], "FVR k%d", i);
            CHECK(be_dbl(p + 40) == 0.5 && be_dbl(p + 48) == 0.5, "FVR centre");
        } else if (id == 14) {
            /* DNG 1.6 WarpRectilinear2: N, N x (15 kr, kt0, kt1, min, max), cx, cy, reciprocal */
            uint32_t planes = e->warp_planes;
            CHECK(k == count - 1, "WarpRectilinear2 last");
            CHECK(ver == 0x01060000u && bytes == 4 + planes * 19 * 8 + 16 + 4, "WR2 version/size %08x %u", ver, bytes);
            CHECK(be32(p) == planes, "WR2 %u planes", planes);
            const uint8_t *q = p + 4;
            for (uint32_t c = 0; c < planes; ++c, q += 19 * 8) {
                for (int i = 0; i < 15; ++i) CHECK(be64(q + 8 * i) == e->warp_kr[c][i], "WR2 plane %u kr%d", c, i);
                CHECK(be_dbl(q + 15 * 8) == 0.0 && be_dbl(q + 16 * 8) == 0.0, "WR2 kt");
                CHECK(be_dbl(q + 17 * 8) == 0.0 && be_dbl(q + 18 * 8) == 1.0, "WR2 valid radius");
            }
            CHECK(be_dbl(q) == 0.5 && be_dbl(q + 8) == 0.5, "WR2 centre");
            CHECK(be32(q + 16) == 0, "WR2 not reciprocal");
        } else {
            CHECK(0, "unexpected opcode %u (no WarpRectilinear fallback is written)", id);
        }
        off += 16 + bytes;
        ++seen;
    }
    CHECK(off == n, "list length %u, parsed %u", n, off);
    return seen;
}

static void test_opcodes(void)
{
    const ps_lens_entry *e35 = by_model(L35), *e14 = by_model(L14N);
    uint8_t buf[PS_DNG_OPCODE_LIST3_MAX];
    uint32_t n1 = ps_lens_opcode_list3(e14, 8256, 5504, R(8, 1), buf, sizeof buf);
    CHECK(n1 == 4 + 72 + 192 && n1 == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1, "14 mm list %u bytes", n1);
    CHECK(check_opcodes(buf, n1, e14, ps_lens_vignette_for(e14, R(8, 1))) == 2,
          "two opcodes: FixVignetteRadial, WarpRectilinear2");
    /* big-endian on the wire: count 2, then opcode id 3 */
    static const uint8_t head[8] = {0, 0, 0, 2, 0, 0, 0, 3};
    CHECK(!memcmp(buf, head, 8), "big-endian header");
    uint8_t buf2[PS_DNG_OPCODE_LIST3_MAX];
    CHECK(ps_lens_opcode_list3(e14, 16512, 11008, R(8, 1), buf2, sizeof buf2) == n1 && !memcmp(buf, buf2, n1),
          "x2 output: same normalised opcodes");
    CHECK(ps_lens_opcode_list3(e14, 96, 64, R(8, 1), buf2, sizeof buf2) == n1, "any 3:2 size");
    uint32_t nw = ps_lens_opcode_list3(e14, 8256, 5504, NONE, buf2, sizeof buf2);
    CHECK(nw == 4 + PS_LENS_WARP2_BYTES_1 && check_opcodes(buf2, nw, e14, 0) == 1,
          "f-number unknown: WarpRectilinear2 only");
    CHECK(ps_lens_opcode_list3(e14, 8256, 5500, R(8, 1), buf2, sizeof buf2) == 0, "not 3:2: no opcode");
    CHECK(ps_lens_opcode_list3(e14, 5504, 8256, R(8, 1), buf2, sizeof buf2) == 0, "portrait storage: no opcode");
    CHECK(ps_lens_opcode_list3(e14, 8256, 5504, R(8, 1), buf2, n1 - 1) == 0, "cap too small");
    uint32_t n35 = ps_lens_opcode_list3(e35, 8256, 5504, R(2, 1), buf2, sizeof buf2);
    CHECK(n35 == 4 + PS_LENS_VIGNETTE_BYTES && check_opcodes(buf2, n35, e35, ps_lens_vignette_for(e35, R(2, 1))) == 1,
          "35 mm: FixVignetteRadial only");
    CHECK(ps_lens_opcode_list3(e35, 8256, 5504, NONE, buf2, sizeof buf2) == 0, "35 mm, f-number unknown: no opcode");
    CHECK(ps_lens_opcode_list3(0, 8256, 5504, R(8, 1), buf2, sizeof buf2) == 0, "no lens");
    CHECK(PS_LENS_OPCODES_MAX == 4 + 72 + 496 && PS_LENS_OPCODES_MAX <= PS_DNG_OPCODE_LIST3_MAX, "sizes");
}

/* Lensfun ptlens (Hugin coordinates, r = 1 at half the short side): distorted radius of an
 * undistorted radius, both in pixels. */
static double lensfun_src_px(const ps_lens_entry *e, double r_px, double half_short_px)
{
    double a = e->ptlens_e8[0] / 1e8, b = e->ptlens_e8[1] / 1e8, c = e->ptlens_e8[2] / 1e8;
    double u = r_px / half_short_px;
    return half_short_px * u * (a * u * u * u + b * u * u + c * u + 1.0 - a - b - c);
}

/* DNG SDK WarpRectilinear2: src = centre + d * f(r), r = |d| / R, f = sum kr_i r^i. */
static double dng_src_px(const uint64_t kr[15], double r_px, double norm_radius)
{
    double r = r_px / norm_radius, f = 0;
    for (int i = 14; i >= 0; --i) f = f * r + dbl(kr[i]);
    return r_px * f;
}

static void test_fit(void)
{
    const ps_lens_entry *e = by_model(L14N);
    if (!e) return;
    static const uint32_t sizes[2][2] = {{8256, 5504}, {16512, 11008}};
    for (int s = 0; s < 2; ++s) {
        double W = sizes[s][0], H = sizes[s][1];
        double norm = sqrt(W * W / 4 + H * H / 4), half_short = H / 2;
        CHECK(fabs(norm / half_short - e->hugin_scale_e8 / 1e8) < 2e-8, "scale %.9f vs table %.9f",
              norm / half_short, e->hugin_scale_e8 / 1e8);
        double err2 = 0, prev2 = -1;
        int mono2 = 1;
        const int N = 200000;
        for (int i = 0; i <= N; ++i) {
            double r = norm * i / N;
            double ref = lensfun_src_px(e, r, half_short);
            double w2 = dng_src_px(e->warp_kr[0], r, norm);
            if (fabs(w2 - ref) > err2) err2 = fabs(w2 - ref);
            if (w2 <= prev2) mono2 = 0;
            prev2 = w2;
        }
        printf("fit %gx%g: corner radius %.1f px; WarpRectilinear2 max |error| vs Lensfun %.3g px\n",
               W, H, norm, err2);
        CHECK(mono2, "warp one-to-one");
        CHECK(err2 < (s == 0 ? 1e-6 : 2e-6), "WarpRectilinear2 vs Lensfun: %.3g px", err2);
        /* The corrected frame stays inside the source: every edge point samples inside. */
        int inside = 1;
        for (int i = 0; i <= 1000; ++i) {
            double x = W / 2 * i / 1000, ys[2] = {H / 2, H / 2 * i / 1000};
            double xs[2] = {x, W / 2};
            for (int k = 0; k < 2; ++k) {
                double r = sqrt(xs[k] * xs[k] + ys[k] * ys[k]);
                if (r == 0) continue;
                double f = dng_src_px(e->warp_kr[0], r, norm) / r;
                if (xs[k] * f > W / 2 + 1e-6 || ys[k] * f > H / 2 + 1e-6) inside = 0;
            }
        }
        CHECK(inside, "WarpRectilinear2 samples inside the source along the frame edge");
    }
}

#if defined(Z7PS_HAVE_LENS_FIXTURE)
static const ps_lens_entry *fixture(const char *model)
{
    for (uint32_t i = 0; i < PS_LENS_FIXTURE_DB_COUNT; ++i)
        if (!strcmp(ps_lens_fixture_db[i].model, model)) return &ps_lens_fixture_db[i];
    return 0;
}

/* Lensfun: green r_d = r_u F(r_u) (Hugin units), red/blue r = r_d (b r_d^2 + c r_d + v). */
static double lensfun_plane_px(const ps_lens_entry *e, int plane, double r_px, double half_short)
{
    double d = lensfun_src_px(e, r_px, half_short) / half_short;
    if (plane == 1) return d * half_short;
    int k = plane == 0 ? 0 : 1;                 /* tca_e8: vr, vb, cr, cb, br, bb */
    double v = e->tca_e8[k] / 1e8, c = e->tca_e8[2 + k] / 1e8, b = e->tca_e8[4 + k] / 1e8;
    return half_short * d * (b * d * d + c * d + v);
}

/* DNG SDK FixVignetteRadial gain at x = r^2 (dng_vignette_radial_function::Evaluate). */
static double dng_gain(const ps_lens_vignette *v, double x)
{
    double sum = 0;
    for (int i = 4; i >= 0; --i) sum = x * (dbl(v->k[i]) + sum);
    return sum + 1.0;
}

/* The Viltrox gains against the Lensfun-format pa terms of data/lensfun (corner and mid-radius,
 * DNG x = r^2 with r = 1 at the corner, the same point as Lensfun's pa radius at crop 1). */
static void test_viltrox_vignetting(void)
{
    static const struct { const char *model; uint32_t n, d; double k1, k2, k3; } cal[] = {
        {L35, 12, 10, -2.43263, 3.04516, -1.42860},   /* viltrox_35mm_f1.2_lab_z.xml */
        {L35, 2, 1, -0.87198, 0.46916, -0.15741},
        {L35, 8, 1, -0.13068, -0.18159, -0.03934},
        {L14N, 10, 1, -2.24290, 2.54581, -1.16993},   /* viltrox_14mm_vignetting.xml */
        {L14N, 4, 1, -2.24290, 2.54581, -1.16993},    /* the only entry, used at every f-number */
    };
    for (unsigned i = 0; i < sizeof cal / sizeof cal[0]; ++i) {
        const ps_lens_entry *e = by_model(cal[i].model);
        const ps_lens_vignette *v = e ? ps_lens_vignette_for(e, R(cal[i].n, cal[i].d)) : 0;
        CHECK(v != 0, "%s f/%g: gain", cal[i].model, (double)cal[i].n / cal[i].d);
        if (!v) continue;
        double worst = 0;
        for (int j = 0; j <= 100; ++j) {
            double x = j / 100.0, V = 1 + x * (cal[i].k1 + x * (cal[i].k2 + x * cal[i].k3));
            double err = fabs(dng_gain(v, x) * V - 1.0);
            if (err > worst) worst = err;
        }
        double V1 = 1 + cal[i].k1 + cal[i].k2 + cal[i].k3;
        printf("vignetting %s f/%g: corner gain %.4f (%.2f EV), max |gain x V - 1| %.2e\n", cal[i].model,
               (double)cal[i].n / cal[i].d, dng_gain(v, 1.0), log2(dng_gain(v, 1.0)), worst);
        /* bound: the generator's minimax error (ps_lens_db.h notes): 4.8e-3 for the 35 mm at
         * f/1.2, 1.3e-2 for the 14 mm (2.9 EV corner falloff) */
        double tol = strcmp(cal[i].model, L14N) ? 5e-3 : 1.4e-2;
        CHECK(worst < tol && fabs(dng_gain(v, 1.0) * V1 - 1.0) < tol, "%s f/%g: gain = 1 / V", cal[i].model,
              (double)cal[i].n / cal[i].d);
    }
}

static void test_fixture(void)
{
    const ps_lens_entry *e20 = fixture("Test 20mm f/1.8 full"), *e50 = fixture("Test 50mm f/2 linear");
    CHECK(e20 && e50, "fixture lenses");
    if (!e20 || !e50) return;
    CHECK(e20->warp_planes == 3 && e50->warp_planes == 3, "TCA: three planes");
    CHECK(e20->vig_count == 23 && e50->vig_count == 22, "vignetting stops %u %u", e20->vig_count, e50->vig_count);

    /* Three planes against the Lensfun model at the 45 MP and 2x sizes. */
    static const uint32_t sizes[2][2] = {{8256, 5504}, {16512, 11008}};
    const ps_lens_entry *lenses[2] = {e20, e50};
    for (int l = 0; l < 2; ++l) {
        const ps_lens_entry *e = lenses[l];
        for (int s = 0; s < 2; ++s) {
            double W = sizes[s][0], H = sizes[s][1], norm = sqrt(W * W / 4 + H * H / 4), half = H / 2;
            double worst = 0, ca_corner[3] = {0, 0, 0};
            for (int c = 0; c < 3; ++c) {
                double prev = -1;
                int mono = 1;
                for (int i = 0; i <= 100000; ++i) {
                    double r = norm * i / 100000;
                    double ref = lensfun_plane_px(e, c, r, half), got = dng_src_px(e->warp_kr[c], r, norm);
                    if (fabs(ref - got) > worst) worst = fabs(ref - got);
                    if (got <= prev) mono = 0;
                    prev = got;
                    if (i == 100000) ca_corner[c] = got;
                }
                CHECK(mono, "plane %d one-to-one", c);
            }
            printf("fixture %s %gx%g: 3-plane WarpRectilinear2 max |error| vs Lensfun %.3g px; "
                   "corner R-G %.3f px, B-G %.3f px\n", e->model, W, H, worst,
                   ca_corner[0] - ca_corner[1], ca_corner[2] - ca_corner[1]);
            CHECK(worst < (s == 0 ? 1e-6 : 2e-6), "3-plane warp vs Lensfun %.3g px", worst);
        }
    }

    /* FixVignetteRadial: gain x Lensfun pa = 1 at the calibrated stops (r_pa = rho, crop 1). */
    static const struct { uint32_t n, d; double k[3]; } cal[4] = {
        {18, 10, {-1.6918, 1.2131, -0.3405}}, {28, 10, {-0.5983, -0.2525, 0.2098}},
        {56, 10, {-0.7101, 0.2038, -0.0151}}, {16, 1, {-0.7507, 0.2936, -0.0674}},
    };
    double worst = 0;
    for (int i = 0; i < 4; ++i) {
        const ps_lens_vignette *v = ps_lens_vignette_for(e20, R(cal[i].n, cal[i].d));
        CHECK(v && (uint64_t)v->fnumber_n * cal[i].d == (uint64_t)cal[i].n * v->fnumber_d, "stop f/%g",
              (double)cal[i].n / cal[i].d);
        if (!v) continue;
        for (int j = 0; j <= 20000; ++j) {
            double x = j / 20000.0;
            double V = 1 + x * (cal[i].k[0] + x * (cal[i].k[1] + x * cal[i].k[2]));
            double err = fabs(dng_gain(v, x) * V - 1);
            if (err > worst) worst = err;
        }
    }
    printf("fixture FixVignetteRadial: max |gain x V - 1| %.3g at the calibrated stops (table bound %.3g); "
           "f/1.8 corner gain %.4f = %.3f EV\n", worst, e20->vig_error_e9 * 1e-9,
           dng_gain(ps_lens_vignette_for(e20, R(18, 10)), 1.0), log2(dng_gain(ps_lens_vignette_for(e20, R(18, 10)), 1.0)));
    CHECK(worst <= e20->vig_error_e9 * 1e-9 + 1e-12 && worst < 1e-3, "gain fit %.3g", worst);

    /* Stop selection: nearest in stops within 1/6 stop, else none. */
    CHECK(ps_lens_vignette_for(e20, R(2, 1))->fnumber_n == 20, "f/2");
    CHECK(ps_lens_vignette_for(e20, R(5600, 1000))->fnumber_n == 56, "f/5.6 as 5600/1000");
    CHECK(ps_lens_vignette_for(e20, R(6, 1))->fnumber_n == 63, "f/6 -> f/6.3 (nearer in stops)");
    CHECK(ps_lens_vignette_for(e20, R(14, 10)) == 0, "f/1.4: wider than the calibration");
    CHECK(ps_lens_vignette_for(e20, R(25, 1)) == 0, "f/25: beyond f/22 + 1/6 stop");
    CHECK(ps_lens_vignette_for(e20, R(23, 1))->fnumber_n == 220, "f/23 -> f/22");
    CHECK(ps_lens_vignette_for(e20, NONE) == 0 && ps_lens_vignette_for(0, R(2, 1)) == 0, "unknown");
    CHECK(ps_lens_vignette_for(e20, R(4000000000u, 1000000000u))->fnumber_n == 40, "huge rational");

    uint8_t buf[PS_DNG_OPCODE_LIST3_MAX];
    uint32_t n = ps_lens_opcode_list3(e20, 8256, 5504, R(28, 10), buf, sizeof buf);
    CHECK(n == PS_LENS_OPCODES_MAX && n == 572, "full list %u bytes", n);
    CHECK(check_opcodes(buf, n, e20, ps_lens_vignette_for(e20, R(28, 10))) == 2, "FixVignetteRadial + WarpRectilinear2");
    n = ps_lens_opcode_list3(e20, 8256, 5504, NONE, buf, sizeof buf);
    CHECK(n == 4 + PS_LENS_WARP2_BYTES_3 && check_opcodes(buf, n, e20, 0) == 1, "unknown f-number: warp only");
    CHECK(ps_lens_opcode_list3(e20, 8256, 5504, R(28, 10), buf, PS_LENS_OPCODES_MAX - 1) == 0, "cap");
}
#endif

static void test_apply(void)
{
    const ps_lens_entry *e14 = by_model(L14N), *e35 = by_model(L35);
    ps_dng_meta m;
    memset(&m, 0, sizeof m);
    m.width = 8256; m.height = 5504;
    m.lens_model = L14; m.lens_serial = "0";
    ps_lens_apply(e14, &m);
    CHECK(m.lens_make && !strcmp(m.lens_make, "Viltrox") && !strcmp(m.lens_model, L14N), "names");
    CHECK(m.lens_serial == 0, "serial 0 dropped");
    CHECK(m.has_lens_spec && m.lens_spec[0].n == 14 && m.lens_spec[2].n == 4 && m.lens_spec[3].d == 1, "spec");
    CHECK(m.opcode_list3_bytes == 4 + PS_LENS_WARP2_BYTES_1, "opcodes %u", m.opcode_list3_bytes);

    memset(&m, 0, sizeof m);
    m.width = 8256; m.height = 5504;
    m.lens_model = "Viltrox AF 35mm f/1.2 Z"; m.lens_serial = "20013077";
    ps_lens_apply(e35, &m);
    CHECK(!strcmp(m.lens_model, L35) && m.lens_serial == 0 && m.opcode_list3_bytes == 0, "35 mm");

    memset(&m, 0, sizeof m);
    m.width = 8256; m.height = 5504;
    m.lens_make = "NIKON"; m.lens_model = "NIKKOR Z 24-70mm f/2.8 S"; m.lens_serial = "20019155";
    ps_lens_apply(0, &m);
    CHECK(!strcmp(m.lens_make, "NIKON") && m.lens_serial && !m.has_lens_spec && !m.opcode_list3_bytes,
          "unknown lens left as read from the NEF");
    m.lens_serial = "0000";
    ps_lens_apply(0, &m);
    CHECK(m.lens_serial == 0, "zero serial dropped for any lens");
}

/* ------------------------------------------------------------- per-shot NEFInfo data */

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32le(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static void put_rat(uint8_t *p, int32_t n, uint32_t d) { put32le(p, (uint32_t)n); put32le(p + 4, d); }

enum { NI_DIST = 10 + 8 + 2 + 2 * 12 + 4, NI_VIG = NI_DIST + 84, NI_BYTES = NI_VIG + 116 };

/* A NikonNEFInfo value laid out as the Z 7II writes it ("Nikon\0" 01 01 00 00, a TIFF with
 * entry 5 DistortionInfo (84 bytes) and entry 6 VignetteInfo (116 bytes); placeholders 0/1
 * as in the camera's files). Coefficients are numerators over 2^20. */
static void make_nefinfo(uint8_t b[NI_BYTES], const int32_t v[3], const int32_t d[3], int32_t e)
{
    memset(b, 0, NI_BYTES);
    memcpy(b, "Nikon\0\1\1\0\0II*\0", 14);
    put32le(b + 14, 8);
    uint8_t *ifd = b + 18;
    put16(ifd, 2);
    put16(ifd + 2, 5); put16(ifd + 4, 7); put32le(ifd + 6, 84); put32le(ifd + 10, NI_DIST - 10);
    put16(ifd + 14, 6); put16(ifd + 16, 7); put32le(ifd + 18, 116); put32le(ifd + 22, NI_VIG - 10);
    uint8_t *q = b + NI_DIST;
    memcpy(q, "0100\1\1", 6);
    put_rat(q + 8, 88474, 4096);
    put32le(q + 16, 4);
    for (int i = 0; i < 3; ++i) put_rat(q + 0x14 + 8 * i, d[i], 1u << 20);
    put_rat(q + 0x2c, 0, 1); put_rat(q + 0x34, 0, 1);
    put_rat(q + 0x40, e, 1u << 20);
    q = b + NI_VIG;
    memcpy(q, "0100\1\1", 6);
    put_rat(q + 8, 88474, 4096);
    put32le(q + 16, 8);
    put_rat(q + 0x14, 0, 1u << 20);
    for (int i = 0; i < 3; ++i) {
        put_rat(q + 0x1c + 16 * i, 0, 1);
        put_rat(q + 0x24 + 16 * i, v[i], 1u << 20);
    }
    put_rat(q + 0x4c, 0, 1);
    put_rat(q + 0x54, 1, 1);
    put_rat(q + 0x60, 410, 1024);
}

/* Z72_0027.NEF (NIKKOR Z 24-70mm f/2.8 S at 70 mm f/11) */
static const int32_t NI_V27[3] = {106391, -62410, 437359}, NI_D27[3] = {23127, -26435, 50080};
static const int32_t NI_E27 = 63511;
/* the same coefficients converted exactly (rational arithmetic, correctly rounded) */
static const double NI_K27[3] = {0x1.9e8e5882611e1p-4, -0x1.e527c6fc00e66p-5, 0x1.a7edcf49049b5p-2};
static const double NI_KR27[4] = {0x1.e2c28318692e9p-1, 0x1.544c55fcb948bp-6, -0x1.847d33f9f8c44p-6,
                                  0x1.6f87b84e20013p-5};

static void test_shot(void)
{
    uint8_t b[NI_BYTES], c[NI_BYTES];
    ps_lens_shot shot, other;
    make_nefinfo(b, NI_V27, NI_D27, NI_E27);
    CHECK(ps_lens_shot_parse(b, NI_BYTES, &shot) == 3u && shot.has_vignette && shot.has_distortion,
          "synthetic NEFInfo: vignetting and distortion");
    CHECK(shot.vig_radius_n == 88474 && shot.vig_radius_d == 4096 && shot.dist_scale_n == 63511u,
          "radius and scale read");
    uint64_t k[PS_LENS_VIG_TERMS], kr[PS_LENS_WARP_TERMS];
    CHECK(ps_lens_shot_vignette(&shot, k) && ps_lens_shot_warp(&shot, kr), "coefficients");
    for (int i = 0; i < 3; ++i) CHECK(dbl(k[i]) == NI_K27[i], "k%d %.17g, exact %.17g", i, dbl(k[i]), NI_K27[i]);
    CHECK(k[3] == 0 && k[4] == 0, "k3 = k4 = 0");
    for (int i = 0; i < 4; ++i) CHECK(dbl(kr[i]) == NI_KR27[i], "kr%d %.17g, exact %.17g", i, dbl(kr[i]), NI_KR27[i]);
    for (int i = 4; i < PS_LENS_WARP_TERMS; ++i) CHECK(kr[i] == 0, "kr%d = 0", i);

    /* The model in the DNG's terms: the same gain and source radius as Nikon's polynomials at
     * the same point on the sensor (r = 1 at 21.6 mm for Nikon, at the 3:2 corner for DNG). */
    const double R_mm = 88474.0 / 4096.0, corner_mm = 35.9 * sqrt(13.0) / 6.0, m = 1.0 / (1.0 + NI_E27 / 1048576.0);
    double worst_g = 0, worst_w = 0;
    for (int i = 0; i <= 1000; ++i) {
        double r = i / 1000.0, x = r * r, rho = r * corner_mm / R_mm;
        double g_dng = 1 + x * (dbl(k[0]) + x * (dbl(k[1]) + x * dbl(k[2])));
        double g_nik = 1 + NI_V27[0] / 1048576.0 * rho * rho + NI_V27[1] / 1048576.0 * pow(rho, 4) +
                       NI_V27[2] / 1048576.0 * pow(rho, 6);
        double w_dng = dng_src_px(kr, r * 4961.2, 4961.2) / 4961.2;
        double w_nik = m * r * (1 + NI_D27[0] / 1048576.0 * rho + NI_D27[1] / 1048576.0 * rho * rho +
                                NI_D27[2] / 1048576.0 * rho * rho * rho);
        if (fabs(g_dng / g_nik - 1) > worst_g) worst_g = fabs(g_dng / g_nik - 1);
        if (fabs(w_dng - w_nik) > worst_w) worst_w = fabs(w_dng - w_nik);
    }
    CHECK(worst_g < 1e-14 && worst_w < 1e-14, "DNG model = Nikon model: gain %.3g, radius %.3g", worst_g, worst_w);

    /* Rejected blocks (each keeps the other block). */
    struct { uint32_t at; uint32_t value; uint32_t flags; const char *what; } bad[] = {
        {NI_VIG + 0, '1' | '1' << 8 | '0' << 16 | '0' << 24, 2, "vignette version 1100"},
        {NI_VIG + 16, 6, 2, "vignette degree 6"},
        {NI_VIG + 0x2c, 5, 2, "vignette odd slot set"},
        {NI_VIG + 0x14, 1, 2, "vignette r^0 slot set"},
        {NI_VIG + 8, 88474u * 3u, 2, "vignette radius 64.8 mm"},
        {NI_VIG + 0x28, 0, 2, "vignette zero denominator"},
        {NI_VIG + 0x44, (uint32_t)-(1 << 22), 2, "vignette gain below 1/2"},
        {NI_DIST + 0, '0' | '2' << 8 | '0' << 16 | '0' << 24, 1, "distortion version 0200"},
        {NI_DIST + 4, 0, 1, "distortion: no lens"},
        {NI_DIST + 16, 3, 1, "distortion degree 3"},
        {NI_DIST + 0x2c, 7, 1, "distortion r^4 slot set"},
        {NI_DIST + 0x40, (uint32_t)-5, 1, "negative scale"},
        {NI_DIST + 0x40, 1u << 19, 1, "scale e = 1/2"},
        {NI_DIST + 0x24, (uint32_t)-(1 << 20), 1, "distortion folds back"},
        {NI_DIST + 0x24, 1u << 19, 1, "distortion corner beyond 1.25"},
        {14, 9, 0, "IFD offset past the block"},
    };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        memcpy(c, b, NI_BYTES);
        if (bad[i].at == NI_DIST + 4) c[bad[i].at] = 0;
        else put32le(c + bad[i].at, bad[i].value);
        if (bad[i].at == 14) put32le(c + 14, NI_BYTES);
        CHECK(ps_lens_shot_parse(c, NI_BYTES, &other) == bad[i].flags, "%s: flags %u", bad[i].what,
              ps_lens_shot_parse(c, NI_BYTES, &other));
    }
    static const int32_t zero[3] = {0, 0, 0};
    make_nefinfo(c, NI_V27, zero, 0);
    CHECK(ps_lens_shot_parse(c, NI_BYTES, &other) == 1u, "zero distortion (Viltrox on a Z 8): vignetting only");
    make_nefinfo(c, zero, NI_D27, NI_E27);
    CHECK(ps_lens_shot_parse(c, NI_BYTES, &other) == 2u, "zero vignetting: distortion only");
    CHECK(ps_lens_shot_parse(b, NI_VIG + 0x50, &other) == 2u, "truncated vignette block dropped");
    /* A repeated VignetteInfo entry that fails the checks must not leave the first one's flag
     * set over partly overwritten coefficients. */
    memcpy(c, b, NI_BYTES);
    put16(c + 20, 6); put32le(c + 24, 116); put32le(c + 28, NI_VIG - 10);
    put16(c + 32, 6); put32le(c + 36, 84); put32le(c + 40, NI_DIST - 10);
    CHECK(ps_lens_shot_parse(c, NI_BYTES, &other) == 0 && !ps_lens_shot_vignette(&other, k),
          "repeated entry, invalid last: dropped (flags %u)", ps_lens_shot_parse(c, NI_BYTES, &other));
    CHECK(ps_lens_shot_parse(b, 19, &other) == 0 && !other.has_vignette, "too short");
    memcpy(c, b, NI_BYTES); c[10] = 'M'; c[11] = 'M';
    CHECK(ps_lens_shot_parse(c, NI_BYTES, &other) == 0, "big-endian block not read");
    CHECK(ps_lens_shot_parse(0, 0, &other) == 0 && !ps_lens_shot_vignette(&other, k) && !ps_lens_shot_warp(&other, kr),
          "absent");

    /* Precedence: shot data, then the table, per opcode. */
    const ps_lens_entry *e35 = by_model(L35), *e14 = by_model(L14N);
    uint8_t buf[PS_DNG_OPCODE_LIST3_MAX];
    uint32_t n = ps_lens_opcode_list3_shot(0, &shot, 8256, 5504, NONE, buf, sizeof buf);
    CHECK(n == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1, "lens not in the table: %u bytes", n);
    if (n == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1) {
        CHECK(be32(buf) == 2 && be32(buf + 4) == 3 && be32(buf + 76) == 14, "FixVignetteRadial then WarpRectilinear2");
        for (int i = 0; i < 5; ++i) CHECK(be64(buf + 20 + 8 * i) == k[i], "FVR k%d from the shot", i);
        CHECK(be_dbl(buf + 60) == 0.5 && be_dbl(buf + 68) == 0.5, "FVR centre");
        CHECK(be32(buf + 92) == 1, "one plane");
        for (int i = 0; i < 15; ++i) CHECK(be64(buf + 96 + 8 * i) == kr[i], "WR2 kr%d from the shot", i);
        CHECK(be_dbl(buf + 96 + 17 * 8) == 0.0 && be_dbl(buf + 96 + 18 * 8) == 1.0, "WR2 valid radius");
    }
    uint8_t buf2[PS_DNG_OPCODE_LIST3_MAX];
    CHECK(ps_lens_opcode_list3_shot(0, &shot, 16512, 11008, R(11, 1), buf2, sizeof buf2) == n && !memcmp(buf, buf2, n),
          "x2 frame: same opcodes");
    CHECK(ps_lens_opcode_list3_shot(0, &shot, 8256, 5500, NONE, buf2, sizeof buf2) == 0, "shot data needs 3:2");
    if (e35) {
        make_nefinfo(c, NI_V27, zero, 0);
        ps_lens_shot_parse(c, NI_BYTES, &other);
        n = ps_lens_opcode_list3_shot(e35, &other, 8256, 5504, R(2, 1), buf2, sizeof buf2);
        CHECK(n == 4 + PS_LENS_VIGNETTE_BYTES && be64(buf2 + 20) == k[0] &&
              be64(buf2 + 20) != ps_lens_vignette_for(e35, R(2, 1))->k[0], "35 mm: the shot's vignetting wins");
        n = ps_lens_opcode_list3_shot(e35, &other, 8256, 5504, R(30, 1), buf2, sizeof buf2);
        CHECK(n == 4 + PS_LENS_VIGNETTE_BYTES, "shot vignetting also outside the table's f-numbers");
    }
    if (e14) {
        make_nefinfo(c, NI_V27, zero, 0);
        ps_lens_shot_parse(c, NI_BYTES, &other);
        n = ps_lens_opcode_list3_shot(e14, &other, 8256, 5504, R(8, 1), buf2, sizeof buf2);
        CHECK(n == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1 && be64(buf2 + 20) == k[0] &&
              be64(buf2 + 96) == e14->warp_kr[0][0], "14 mm: shot vignetting, table distortion");
        n = ps_lens_opcode_list3_shot(e14, &shot, 8256, 5504, R(8, 1), buf2, sizeof buf2);
        CHECK(n == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1 && be64(buf2 + 96) == kr[0],
              "14 mm: the shot's distortion wins");
        ps_lens_shot_parse(0, 0, &other);
        uint8_t buf3[PS_DNG_OPCODE_LIST3_MAX];
        uint32_t n1 = ps_lens_opcode_list3_shot(e14, &other, 8256, 5504, R(8, 1), buf2, sizeof buf2);
        CHECK(n1 && n1 == ps_lens_opcode_list3(e14, 8256, 5504, R(8, 1), buf3, sizeof buf3) && !memcmp(buf2, buf3, n1),
              "no shot data: table only, as before");
    }
    /* DistortionInfo byte 4 (PRIOR_ART.md F16; ExifTool DistortionCorrection: 1 On (Optional),
     * 2 Off, 3 On (Required)). 3 behaves like 1; 2 drops every WarpRectilinear2, the table's
     * too, and keeps the vignetting; an unknown value ignores the block (the table applies). */
    {
        uint8_t b3[PS_DNG_OPCODE_LIST3_MAX], c2[NI_BYTES];
        memcpy(c2, b, NI_BYTES); c2[NI_DIST + 4] = 3;
        CHECK(ps_lens_shot_parse(c2, NI_BYTES, &other) == 3u && !other.distortion_off,
              "byte 4 = 3 (On, required): distortion used");
        const uint32_t n1 = 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1;
        CHECK(ps_lens_opcode_list3_shot(0, &other, 8256, 5504, NONE, b3, sizeof b3) == n1 && !memcmp(b3, buf, n1),
              "byte 4 = 3: same opcodes as 1");
        c2[NI_DIST + 4] = 2;
        CHECK(ps_lens_shot_parse(c2, NI_BYTES, &other) == 1u && other.distortion_off && !ps_lens_shot_warp(&other, kr),
              "byte 4 = 2 (Off): no distortion, vignetting kept");
        uint32_t n2 = ps_lens_opcode_list3_shot(0, &other, 8256, 5504, NONE, b3, sizeof b3);
        CHECK(n2 == 4 + PS_LENS_VIGNETTE_BYTES && be32(b3) == 1 && be32(b3 + 4) == 3 && !memcmp(b3 + 4, buf + 4, n2 - 4),
              "byte 4 = 2: FixVignetteRadial only (%u bytes)", n2);
        if (e14) {
            n2 = ps_lens_opcode_list3_shot(e14, &other, 8256, 5504, R(8, 1), b3, sizeof b3);
            CHECK(n2 == 4 + PS_LENS_VIGNETTE_BYTES && be32(b3 + 4) == 3,
                  "byte 4 = 2, lens with table distortion: no table warp either (%u bytes)", n2);
        }
        c2[NI_DIST + 4] = 4;
        CHECK(ps_lens_shot_parse(c2, NI_BYTES, &other) == 1u && !other.distortion_off,
              "byte 4 = 4 (undocumented): block ignored");
        if (e14) {
            n2 = ps_lens_opcode_list3_shot(e14, &other, 8256, 5504, R(8, 1), b3, sizeof b3);
            CHECK(n2 == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1 && be64(b3 + 96) == e14->warp_kr[0][0],
                  "byte 4 = 4: table distortion applies");
        }
        /* A repeated DistortionInfo: the last entry decides, Off included. */
        memcpy(c2, b, NI_BYTES);
        c2[NI_DIST + 4] = 2;
        put16(c2 + 32, 5);           /* entry 6 -> a second DistortionInfo (the vignette block) */
        put32le(c2 + 36, 84); put32le(c2 + 40, NI_DIST - 10);
        CHECK(ps_lens_shot_parse(c2, NI_BYTES, &other) == 0 && other.distortion_off, "repeated Off entry");
        c2[NI_DIST + 4] = 1;
        CHECK(ps_lens_shot_parse(c2, NI_BYTES, &other) == 2u && !other.distortion_off, "repeated On entry");
    }
    ps_dng_meta dm;
    memset(&dm, 0, sizeof dm);
    dm.width = 8256; dm.height = 5504;
    dm.lens_make = "NIKON"; dm.lens_model = "NIKKOR Z 24-70mm f/2.8 S"; dm.lens_serial = "20019155";
    ps_lens_apply_shot(0, &shot, &dm);
    CHECK(!strcmp(dm.lens_model, "NIKKOR Z 24-70mm f/2.8 S") && dm.lens_serial && !dm.has_lens_spec &&
          dm.opcode_list3_bytes == 4 + PS_LENS_VIGNETTE_BYTES + PS_LENS_WARP2_BYTES_1 &&
          !memcmp(dm.opcode_list3, buf, dm.opcode_list3_bytes), "apply: unknown lens keeps its names, gets the shot's opcodes");
}


/* ------------------------------------------------- opcode validity (PRIOR_ART.md F13) */

/* The DNG SDK rejects the whole file, optional flag or not, when an opcode it knows carries a
 * non-finite term, a centre outside [0, 1], an invalid valid-radius range or a plane count
 * other than 1 or 3 (dng_opcodes.cpp, dng_lens_correction.cpp). It also sizes the 16-bit
 * FixVignetteRadial gain table from max(g(0), g(1)) only, so a gain that peaks between centre
 * and corner would saturate. Checks every emitted list for both; returns the number of
 * FixVignetteRadial gains whose maximum is not at an endpoint (sampled at 1001 points, with
 * a relative tolerance of 1e-12). */
static unsigned g_lists_checked;
static unsigned validate_list(const uint8_t *b, uint32_t n, const char *what)
{
    unsigned interior = 0;
    ++g_lists_checked;
    CHECK(n >= 4 && be32(b) >= 1 && be32(b) <= 2, "%s: opcode count", what);
    uint32_t off = 4;
    for (uint32_t k = 0; n >= 4 && k < be32(b); ++k) {
        CHECK(off + 16 <= n, "%s: opcode %u header", what, k);
        if (off + 16 > n) break;
        uint32_t id = be32(b + off), bytes = be32(b + off + 12);
        const uint8_t *p = b + off + 16;
        CHECK(off + 16 + bytes <= n, "%s: opcode %u inside the list", what, k);
        if (off + 16 + bytes > n) break;
        unsigned nd = 0, bad = 0;
        if (id == 3 && bytes == 56) {
            double kv[5];
            for (int i = 0; i < 7; ++i) { double v = be_dbl(p + 8 * i); if (!isfinite(v)) ++bad; if (i < 5) kv[i] = v; }
            nd = 7;
            double cx = be_dbl(p + 40), cy = be_dbl(p + 48);
            CHECK(cx >= 0 && cx <= 1 && cy >= 0 && cy <= 1, "%s: FVR centre %g %g", what, cx, cy);
            double g0 = 1, g1 = 1 + kv[0] + kv[1] + kv[2] + kv[3] + kv[4], gmax = 0, gmin = 1e300;
            for (int j = 0; j <= 1000; ++j) {
                double x = j / 1000.0, g = 0;
                for (int i = 4; i >= 0; --i) g = x * (kv[i] + g);
                g += 1;
                if (g > gmax) gmax = g;
                if (g < gmin) gmin = g;
            }
            CHECK(gmin > 0, "%s: FVR gain %g <= 0", what, gmin);
            double end = g0 > g1 ? g0 : g1;
            if (gmax > end * (1 + 1e-12)) ++interior;
        } else if (id == 14 && bytes >= 4) {
            uint32_t planes = be32(p);
            CHECK(planes == 1 || planes == 3, "%s: WR2 %u planes", what, planes);
            CHECK(bytes == 4 + planes * 19 * 8 + 16 + 4, "%s: WR2 size %u", what, bytes);
            if (bytes != 4 + planes * 19 * 8 + 16 + 4) break;
            const uint8_t *q = p + 4;
            for (uint32_t c = 0; c < planes; ++c, q += 19 * 8) {
                for (int i = 0; i < 19; ++i) if (!isfinite(be_dbl(q + 8 * i))) ++bad;
                nd += 19;
                double lo = be_dbl(q + 17 * 8), hi = be_dbl(q + 18 * 8);
                CHECK(lo >= 0 && lo < hi && hi <= 1, "%s: WR2 valid radius %g..%g", what, lo, hi);
            }
            for (int i = 0; i < 2; ++i) if (!isfinite(be_dbl(q + 8 * i))) ++bad;
            nd += 2;
            CHECK(be_dbl(q) >= 0 && be_dbl(q) <= 1 && be_dbl(q + 8) >= 0 && be_dbl(q + 8) <= 1, "%s: WR2 centre", what);
            CHECK(be32(q + 16) <= 1, "%s: WR2 reciprocal flag", what);
        } else {
            CHECK(0, "%s: opcode %u id %u, %u bytes", what, k, id, bytes);
        }
        CHECK(nd && !bad, "%s: opcode %u: %u of %u doubles not finite", what, id, bad, nd);
        off += 16 + bytes;
    }
    CHECK(off == n, "%s: list length %u, parsed %u", what, n, off);
    return interior;
}

static unsigned validate_entry(const ps_lens_entry *e, const char *what)
{
    static const uint32_t sizes[2][2] = {{8256, 5504}, {16512, 11008}};
    uint8_t buf[PS_DNG_OPCODE_LIST3_MAX];
    char tag[160];
    unsigned interior = 0;
    for (int s = 0; s < 2; ++s)
        for (uint32_t v = 0; v <= e->vig_count; ++v) {
            ps_urational f = v < e->vig_count ? R(e->vig[v].fnumber_n, e->vig[v].fnumber_d) : NONE;
            uint32_t n = ps_lens_opcode_list3(e, sizes[s][0], sizes[s][1], f, buf, sizeof buf);
            if (!n) continue;
            snprintf(tag, sizeof tag, "%s %s %ux%u f/%g", what, e->model, sizes[s][0], sizes[s][1],
                     f.d ? (double)f.n / f.d : 0.0);
            interior += validate_list(buf, n, tag);
        }
    return interior;
}

static uint64_t fz_state = 0x2545f4914f6cdd1dull;
static uint32_t fz_next(void)
{
    fz_state ^= fz_state << 13; fz_state ^= fz_state >> 7; fz_state ^= fz_state << 17;
    return (uint32_t)(fz_state >> 32);
}
static int32_t fz_range(int32_t lo, int32_t hi) { return lo + (int32_t)(fz_next() % (uint32_t)(hi - lo + 1)); }

static void test_opcode_validity(void)
{
    unsigned interior = 0;
    g_lists_checked = 0;
    for (uint32_t i = 0; i < ps_lens_count(); ++i) interior += validate_entry(ps_lens_at(i), "table");
#if defined(Z7PS_HAVE_LENS_FIXTURE)
    for (uint32_t i = 0; i < PS_LENS_FIXTURE_DB_COUNT; ++i) interior += validate_entry(&ps_lens_fixture_db[i], "fixture");
#endif
    CHECK(interior == 0, "table/fixture: %u vignetting gains peak inside the frame", interior);
    unsigned tables = g_lists_checked;

    /* The two CC0 Z 7II NEFs' own coefficients (numerators over 2^20 as ExifTool reads them; the scale e of Z72_0027 for both). */
    static const int32_t V31[3] = {105883, -61110, 436975}, D31[3] = {23257, -26388, 50231};
    uint8_t nb[NI_BYTES], buf[PS_DNG_OPCODE_LIST3_MAX];
    ps_lens_shot shot;
    const int32_t *vv[2] = {NI_V27, V31}, *dd[2] = {NI_D27, D31};
    for (int i = 0; i < 2; ++i) {
        make_nefinfo(nb, vv[i], dd[i], NI_E27);
        CHECK(ps_lens_shot_parse(nb, NI_BYTES, &shot) == 3u, "CC0 shot %d parsed", i);
        uint32_t n = ps_lens_opcode_list3_shot(0, &shot, 8256, 5504, NONE, buf, sizeof buf);
        CHECK(validate_list(buf, n, i ? "Z72_0031 shot" : "Z72_0027 shot") == 0, "CC0 shot %d: gain peaks inside", i);
    }

    /* Every NEFInfo block the parser accepts gives finite, in-range opcodes: random
     * coefficients over and beyond the parser's limits (|v| up to 2, |d| up to 1/2, e up to
     * 0.6, R 5..45 mm). Gains peaking inside the frame are counted, not rejected: the parser
     * accepts them (the SDK then saturates its table there instead of refusing the file). */
    unsigned accepted = 0, fuzz_interior = 0, cases = 20000;
    for (unsigned t = 0; t < cases; ++t) {
        int32_t v[3], d[3];
        for (int i = 0; i < 3; ++i) { v[i] = fz_range(-(2 << 20), 2 << 20); d[i] = fz_range(-(1 << 19), 1 << 19); }
        make_nefinfo(nb, v, d, fz_range(-1000, 629146));
        uint32_t rn = (uint32_t)fz_range(5 * 4096, 45 * 4096);
        put_rat(nb + NI_DIST + 8, (int32_t)rn, 4096);
        put_rat(nb + NI_VIG + 8, (int32_t)rn, 4096);
        if (!ps_lens_shot_parse(nb, NI_BYTES, &shot)) continue;
        ++accepted;
        uint32_t n = ps_lens_opcode_list3_shot(0, &shot, 16512, 11008, NONE, buf, sizeof buf);
        CHECK(n > 0, "fuzz %u: accepted block, no opcode", t);
        if (n) fuzz_interior += validate_list(buf, n, "fuzz");
    }
    CHECK(accepted > cases / 20, "fuzz: only %u of %u blocks accepted", accepted, cases);
    printf("opcode validity: %u table/fixture lists, 2 CC0 shots, %u of %u random NEFInfo blocks accepted, "
           "all finite and in range; vignetting maximum inside the frame: table 0, CC0 0, random %u\n",
           tables, accepted, cases, fuzz_interior);
}

typedef struct mem_out { uint8_t *buf; size_t cap, len; } mem_out;
static int mem_write(void *ctx, const void *data, uint32_t bytes)
{
    mem_out *o = ctx;
    if (o->len + bytes > o->cap) return -1;
    memcpy(o->buf + o->len, data, bytes);
    o->len += bytes;
    return 0;
}

static int run_cmd(const char *cmd, char *out, size_t cap)
{
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    size_t n = fread(out, 1, cap - 1, p);
    out[n] = 0;
    return pclose(p);
}

/* Find a tag in a little-endian IFD; returns the entry or 0, checks ascending order. */
static const uint8_t *ifd_find(const uint8_t *b, uint32_t ifd, uint32_t tag, int *sorted)
{
    uint32_t n = rd16(b + ifd), prev = 0;
    const uint8_t *hit = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = b + ifd + 2 + 12 * i;
        if (i && rd16(e) <= prev) *sorted = 0;
        prev = rd16(e);
        if (prev == tag) hit = e;
    }
    return hit;
}

static const char *ifd_ascii(const uint8_t *b, const uint8_t *e)
{
    if (!e || rd16(e + 2) != 2) return "";
    return rd32(e + 4) <= 4 ? (const char *)e + 8 : (const char *)b + rd32(e + 8);
}

static const char *work_dir(char *buf, size_t cap)
{
    const char *dir = getenv("Z7PS_WORK");
    const char *home = getenv("HOME");
    struct stat st;
    if (dir) snprintf(buf, cap, "%s", dir);
    else if (home) {
        snprintf(buf, cap, "%s/z7ii-refs/work", home);
        if (stat(buf, &st) == 0) { snprintf(buf, cap, "%s/z7ii-refs/work/lens", home); mkdir(buf, 0755); }
    } else buf[0] = 0;
    if (!buf[0] || stat(buf, &st) != 0) snprintf(buf, cap, "%s", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    return buf;
}

/* Write a small 3:2 DNG for `lens` (0 = from the table by the LensModel string) and check it
 * with the tag parser, exiftool and LibRaw. expect_ops: what exiftool prints for OpcodeList3. */
static void dng_case(const char *tag, const ps_lens_entry *lens, const char *lens_model, ps_urational focal,
                     ps_urational fnumber, const char *expect_ops)
{
    const uint32_t W = 96, H = 64;
    ps_dng_meta m;
    memset(&m, 0, sizeof m);
    m.width = W; m.height = H; m.orientation = 1;
    m.make = "NIKON CORPORATION"; m.model = "NIKON Z 7_2"; m.unique_model = "Nikon Z 7II";
    m.software = "z7ii-pixelshift test_lens";
    m.datetime = "2026:12:11 10:00:00";
    static const int32_t cm[9] = {13705, -6004, -1400, -5464, 13568, 2062, -940, 1706, 7618};
    for (int i = 0; i < 9; ++i) { m.color_matrix1[i].n = cm[i]; m.color_matrix1[i].d = 10000; }
    m.illuminant1 = 21;
    for (int c = 0; c < 3; ++c) m.as_shot_neutral[c] = R(1, 1);
    m.baseline_noise = R(1, 1); m.baseline_sharpness = R(1, 1);
    m.exposure_time = R(1, 100); m.fnumber = fnumber; m.focal_length = focal; m.iso = 100;
    m.lens_model = lens_model; m.lens_serial = "0";
    m.artist = "Test Artist"; m.copyright = "CC0 test"; m.image_description = "lens test";
    m.body_serial = "6000842";
    if (!lens) lens = ps_lens_find(m.lens_model, 0, m.focal_length, m.fnumber);
    CHECK(lens != 0, "%s: lens", tag);
    if (!lens) return;
    ps_lens_apply(lens, &m);
    CHECK(m.opcode_list3_bytes > 4, "%s: opcodes in the small 3:2 DNG", tag);

    uint32_t hb = ps_dng_header_bytes(&m);
    CHECK(hb > 0, "header");
    uint8_t *scratch = malloc(hb);
    mem_out o = {malloc(hb + (size_t)W * H * 6), hb + (size_t)W * H * 6, 0};
    ps_dng_writer w = {mem_write, &o, 0, 0, 0, 0};
    uint16_t *rgb = malloc((size_t)W * H * 6);
    for (uint32_t i = 0; i < W * H * 3; ++i) rgb[i] = (uint16_t)(i * 37u);
    CHECK(ps_dng_begin(&w, &m, scratch) == PS_OK && ps_dng_rows(&w, rgb, H) == PS_OK && ps_dng_end(&w) == PS_OK,
          "write");
    const uint8_t *b = o.buf;
    int sorted = 1;
    const uint8_t *op = ifd_find(b, 8, 51022, &sorted);
    CHECK(op && rd16(op + 2) == 7 && rd32(op + 4) == m.opcode_list3_bytes &&
          !memcmp(b + rd32(op + 8), m.opcode_list3, m.opcode_list3_bytes), "OpcodeList3 bytes");
    if (op) check_opcodes(b + rd32(op + 8), rd32(op + 4), lens, ps_lens_vignette_for(lens, fnumber));
    const uint8_t *li = ifd_find(b, 8, 50736, &sorted);
    CHECK(li && rd16(li + 2) == 5 && rd32(li + 4) == 4 && rd32(b + rd32(li + 8)) == lens->spec[0], "LensInfo");
    CHECK(!strcmp(ifd_ascii(b, ifd_find(b, 8, 315, &sorted)), "Test Artist"), "Artist");
    CHECK(!strcmp(ifd_ascii(b, ifd_find(b, 8, 33432, &sorted)), "CC0 test"), "Copyright");
    CHECK(!strcmp(ifd_ascii(b, ifd_find(b, 8, 270, &sorted)), "lens test"), "ImageDescription");
    CHECK(!strcmp(ifd_ascii(b, ifd_find(b, 8, 50735, &sorted)), "6000842"), "CameraSerialNumber");
    const uint8_t *ex = ifd_find(b, 8, 34665, &sorted);
    uint32_t exif = ex ? rd32(ex + 8) : 0;
    CHECK(exif, "Exif IFD");
    if (exif) {
        CHECK(!strcmp(ifd_ascii(b, ifd_find(b, exif, 42033, &sorted)), "6000842"), "BodySerialNumber");
        CHECK(!strcmp(ifd_ascii(b, ifd_find(b, exif, 42035, &sorted)), lens->make), "LensMake");
        CHECK(!strcmp(ifd_ascii(b, ifd_find(b, exif, 42036, &sorted)), lens->model), "LensModel");
        CHECK(ifd_find(b, exif, 42037, &sorted) == 0, "no LensSerialNumber (0)");
        const uint8_t *ls = ifd_find(b, exif, 42034, &sorted);
        CHECK(ls && rd32(ls + 4) == 4 && rd32(b + rd32(ls + 8) + 16) == lens->spec[4], "LensSpecification");
    }
    CHECK(sorted, "tags ascending");

    char dirbuf[400];
    const char *dir = work_dir(dirbuf, sizeof dirbuf);
    char path[512], cmd[1024], out[8192];
    snprintf(path, sizeof path, "%s/lens_test_%s.dng", dir, tag);
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(o.buf, 1, o.len, f) == o.len, "write %s", path);
    if (f) fclose(f);
    snprintf(cmd, sizeof cmd, "exiftool -validate -warning -error -a '%s' 2>&1", path);
    int rc = run_cmd(cmd, out, sizeof out);
    if (rc == -1 || strstr(out, "not found")) {
        printf("lens dng: exiftool not available, skipped\n");
    } else {
        printf("lens dng %s: exiftool -validate:\n%s", tag, out);
        CHECK(strstr(out, "Validate") && strstr(out, ": OK"), "exiftool validate not OK");
        snprintf(cmd, sizeof cmd, "exiftool -s -s -s -n -LensMake -LensModel -ExifIFD:LensInfo -IFD0:DNGLensInfo "
                 "-SerialNumber -IFD0:CameraSerialNumber -Artist -Copyright -ImageDescription '%s'", path);
        run_cmd(cmd, out, sizeof out);
        printf("%s", out);
        char expect[512];
        double f0 = (double)lens->spec[0] / lens->spec[1], a0 = (double)lens->spec[4] / lens->spec[5];
        snprintf(expect, sizeof expect, "%s\n%s\n%g %g %g %g\n%g %g %g %g\n6000842\n6000842\nTest Artist\nCC0 test\nlens test\n",
                 lens->make, lens->model, f0, f0, a0, a0, f0, f0, a0, a0);
        CHECK(!strcmp(out, expect), "%s: exiftool fields", tag);
        snprintf(cmd, sizeof cmd, "exiftool -s -s -s -OpcodeList3 '%s'", path);
        run_cmd(cmd, out, sizeof out);
        printf("OpcodeList3: %s", out);
        char want[128];
        snprintf(want, sizeof want, "%s\n", expect_ops);
        CHECK(!strcmp(out, want), "%s: exiftool OpcodeList3 '%s', expected '%s'", tag, out, expect_ops);
    }
#ifdef TEST_WITH_LIBRAW
    libraw_data_t *lr = libraw_init(0);
    int e1 = libraw_open_file(lr, path);
    int e2 = e1 ? -1 : libraw_unpack(lr);
    CHECK(e1 == 0 && e2 == 0, "libraw open %d unpack %d", e1, e2);
    if (!e1) printf("lens dng %s: LibRaw %s: lens '%s' '%s', %ux%u\n", tag, libraw_version(), lr->lens.LensMake,
                    lr->lens.Lens, lr->sizes.raw_width, lr->sizes.raw_height);
    libraw_close(lr);
#endif
    remove(path);
    free(scratch); free(o.buf); free(rgb);
}

static void test_dng(void)
{
    dng_case("14mm", 0, L14, R(14, 1), R(8, 1), "FixVignetteRadial, WarpRectilinear2");
    dng_case("35mm", 0, L35, R(35, 1), R(12, 10), "FixVignetteRadial");
#if defined(Z7PS_HAVE_LENS_FIXTURE)
    dng_case("fixture20", fixture("Test 20mm f/1.8 full"), "Test 20mm f/1.8 full", R(20, 1), R(28, 10),
             "FixVignetteRadial, WarpRectilinear2");
#endif
}

int main(void)
{
    test_table();
    test_find();
    test_serial();
    test_opcodes();
    test_fit();
    test_apply();
    test_shot();
    test_opcode_validity();
    test_viltrox_vignetting();
#if defined(Z7PS_HAVE_LENS_FIXTURE)
    test_fixture();
#else
    printf("test_lens: fixture table not generated (no Python 3), fixture tests skipped\n");
#endif
    test_dng();
    if (g_fail) { printf("test_lens: %d FAILURES\n", g_fail); return 1; }
    printf("test_lens: all passed\n");
    return 0;
}
