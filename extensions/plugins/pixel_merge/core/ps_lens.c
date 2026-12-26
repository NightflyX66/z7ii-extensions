/* SPDX-License-Identifier: MIT */
/*
 * ps_lens.c: lens identification and DNG lens metadata (see ps_lens.h).
 *
 * The table (ps_lens_db.h) is generated CC BY-SA 3.0 data; this file is MIT code.
 * Opcode layout (big-endian, DNG 1.6.0.0 chapter 6 and the DNG SDK dng_opcode_list::Spool):
 *   list:   u32 count, then per opcode: u32 id, u32 DNG version, u32 flags, u32 param bytes,
 *           params.
 *   FixVignetteRadial (id 3, 1.3.0.0): k0..k4, cx, cy (doubles); param bytes 56
 *           (dng_opcode_FixVignetteRadial::ParamBytes).
 *   WarpRectilinear2 (id 14, 1.6.0.0): u32 N; per plane 15 x kr, kt0, kt1,
 *           min_valid_radius, max_valid_radius (doubles); cx, cy; u32 reciprocalRadial.
 * Doubles are the IEEE-754 bit patterns from the table, so no floating point is needed.
 */
#include "ps_lens.h"
#include "ps_lens_db.h"
#include "ps_fixed.h"

_Static_assert(PS_LENS_OPCODES_MAX <= PS_DNG_OPCODE_LIST3_MAX, "OpcodeList3 fits ps_dng_meta");

enum {
    LENS_OP_FIX_VIGNETTE_RADIAL = 3, LENS_OP_WARP_RECTILINEAR2 = 14,
    LENS_FLAG_OPTIONAL = 1,
    LENS_DNG_1_3 = 0x01030000, LENS_DNG_1_6 = 0x01060000,
    LENS_RAT_MAX = 1u << 26,         /* operands are reduced below this before products */
    LENS_FNUM_MAX = 1u << 15         /* f-number operands for the stop comparison        */
};

#define LENS_DOUBLE_HALF 0x3fe0000000000000ull   /* 0.5 */
#define LENS_DOUBLE_ONE  0x3ff0000000000000ull   /* 1.0 */

uint32_t ps_lens_count(void)
{
    return PS_LENS_DB_COUNT;
}

const ps_lens_entry *ps_lens_at(uint32_t index)
{
    return index < PS_LENS_DB_COUNT ? &ps_lens_db[index] : 0;
}

/* Length without trailing spaces (NEF ASCII fields can be padded). */
static uint32_t lens_trimmed_len(const char *s, uint32_t max)
{
    uint32_t n = 0;
    while (n < max && s[n]) ++n;
    while (n && s[n - 1u] == ' ') --n;
    return n;
}

/* Lens names are compared ignoring ASCII case, spaces and '/', so the spellings seen for the
 * same lens ("f/1.2" / "F1.2", "14mm" / "14 mm", "VILTROX" / "Viltrox") match. The strings in
 * the table come from other Z bodies (LENS_METADATA.md); the focal length and f-number checks
 * of lens_fits still decide. */
static int lens_name_skip(char c)
{
    return c == ' ' || c == '/';
}

static char lens_name_fold(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static int lens_name_eq(const char *nef, uint32_t len, const char *name)
{
    if (!name[0] || len >= 256u) return 0;
    uint32_t i = 0, k = 0;
    for (;;) {
        while (i < len && lens_name_skip(nef[i])) ++i;
        while (k < PS_LENS_NAME && name[k] && lens_name_skip(name[k])) ++k;
        int nef_end = i >= len, name_end = k >= PS_LENS_NAME || !name[k];
        if (nef_end || name_end) return nef_end && name_end;
        if (lens_name_fold(nef[i]) != lens_name_fold(name[k])) return 0;
        ++i;
        ++k;
    }
}

/* Keep n/d with both below LENS_RAT_MAX (same value to a relative 2^-25 at worst). */
static void lens_rat_reduce(uint32_t *n, uint32_t *d)
{
    while (*n >= LENS_RAT_MAX || *d >= LENS_RAT_MAX) { *n >>= 1; *d >>= 1; }
}

/* The shot's focal length and f-number fit the lens (unknown values are not checked). */
static int lens_fits(const ps_lens_entry *e, ps_urational focal, ps_urational fnumber)
{
    if (focal.n && focal.d) {
        uint32_t fn = focal.n, fd = focal.d;
        lens_rat_reduce(&fn, &fd);
        if (!fd) return 0;
        /* min - 1 mm <= focal <= max + 1 mm */
        uint64_t lo_n = e->spec[0], lo_d = e->spec[1], hi_n = e->spec[2], hi_d = e->spec[3];
        if (!lo_d || !hi_d) return 0;
        if (lo_n > lo_d && (uint64_t)fn * lo_d < (lo_n - lo_d) * fd) return 0;
        if ((uint64_t)fn * hi_d > (hi_n + hi_d) * fd) return 0;
    }
    if (fnumber.n && fnumber.d) {
        uint32_t an = e->spec[4], ad = e->spec[5];
        /* the wider of the two maximum apertures */
        if (e->spec[7] && (uint64_t)e->spec[6] * ad < (uint64_t)an * e->spec[7]) { an = e->spec[6]; ad = e->spec[7]; }
        if (an && ad) {
            uint32_t nn = fnumber.n, nd = fnumber.d;
            lens_rat_reduce(&nn, &nd);
            if (!nd) return 0;
            /* f-number >= 0.95 x maximum aperture: 20 n ad >= 19 an nd */
            if (20u * (uint64_t)nn * ad < 19u * (uint64_t)an * nd) return 0;
        }
    }
    return 1;
}

const ps_lens_entry *ps_lens_find(const char *lens_model, uint32_t lens_id, ps_urational focal,
                                  ps_urational fnumber)
{
    if (lens_model) {
        uint32_t len = lens_trimmed_len(lens_model, 256);
        if (len) {
            for (uint32_t i = 0; i < PS_LENS_DB_COUNT; ++i) {
                const ps_lens_entry *e = &ps_lens_db[i];
                int hit = lens_name_eq(lens_model, len, e->model);
                for (uint32_t k = 0; !hit && k < PS_LENS_MATCHES; ++k)
                    hit = lens_name_eq(lens_model, len, e->match[k]);
                /* A string that names a lens decides: a shot that does not fit it is not
                 * matched by ID either. */
                if (hit) return lens_fits(e, focal, fnumber) ? e : 0;
            }
        }
    }
    if (!lens_id) return 0;
    for (uint32_t i = 0; i < PS_LENS_DB_COUNT; ++i) {
        const ps_lens_entry *e = &ps_lens_db[i];
        if (e->lens_id != lens_id) continue;
        /* A shared ID needs the focal length to tell the lenses apart. */
        if (e->lens_id_shared && !(focal.n && focal.d)) continue;
        if (lens_fits(e, focal, fnumber)) return e;
    }
    return 0;
}

static uint8_t *lens_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
    return p + 4;
}

static uint8_t *lens_be64(uint8_t *p, uint64_t v)
{
    p = lens_be32(p, (uint32_t)(v >> 32));
    return lens_be32(p, (uint32_t)v);
}

static uint8_t *lens_opcode(uint8_t *p, uint32_t id, uint32_t version, uint32_t params)
{
    p = lens_be32(p, id);
    p = lens_be32(p, version);
    p = lens_be32(p, LENS_FLAG_OPTIONAL);
    return lens_be32(p, params);
}

/* f-number ratio max(x, y) / min(x, y) as an unreduced fraction hi/lo, x = xn/xd, y = yn/yd
 * (all operands < 2^16, so hi and lo < 2^32). */
static void lens_stop_ratio(uint32_t xn, uint32_t xd, uint32_t yn, uint32_t yd, uint64_t *hi, uint64_t *lo)
{
    uint64_t a = (uint64_t)xn * yd, b = (uint64_t)yn * xd;
    if (a >= b) { *hi = a; *lo = b; } else { *hi = b; *lo = a; }
}

const ps_lens_vignette *ps_lens_vignette_for(const ps_lens_entry *lens, ps_urational fnumber)
{
    if (!lens || !lens->vig_count || !fnumber.n || !fnumber.d) return 0;
    uint32_t n = fnumber.n, d = fnumber.d;
    while (n >= LENS_FNUM_MAX || d >= LENS_FNUM_MAX) { n >>= 1; d >>= 1; }
    if (!n || !d) return 0;
    const ps_lens_vignette *best = 0;
    uint64_t best_hi = 0, best_lo = 1;
    uint32_t count = lens->vig_count < PS_LENS_VIG_STOPS ? lens->vig_count : PS_LENS_VIG_STOPS;
    for (uint32_t i = 0; i < count; ++i) {
        const ps_lens_vignette *v = &lens->vig[i];
        if (!v->fnumber_n || !v->fnumber_d) continue;
        uint64_t hi, lo;
        lens_stop_ratio(n, d, v->fnumber_n, v->fnumber_d, &hi, &lo);
        /* smaller ratio = closer in stops: hi/lo < best_hi/best_lo (products < 2^64) */
        if (!best || hi * best_lo < best_hi * lo) { best = v; best_hi = hi; best_lo = lo; }
    }
    if (!best) return 0;
    /* within 1/6 stop: ratio <= 2^(1/6) = 1.12246..., i.e. 10000 hi <= 11225 lo */
    if (best_hi * 10000u > best_lo * 11225u) return 0;
    return best;
}

/* ------------------------------------------------------------ per-shot NEF lens data */

/* Extended precision without floating point: (-1)^neg m 2^e, m = 0 or bit 63 set. Every
 * operation is correct to about 2^-62 relative, far below the 2^-53 of the doubles made from
 * it. Only shifts, adds and 32 x 32 -> 64 multiplies (no division, no runtime helpers). */
typedef struct lens_x { uint64_t m; int32_t e; uint32_t neg; } lens_x;

static lens_x lx_make(uint64_t m, int32_t e, uint32_t neg)
{
    lens_x x = {0, 0, 0};
    if (!m) return x;
    while (!(m >> 63)) { m <<= 1; --e; }
    x.m = m;
    x.e = e;
    x.neg = neg;
    return x;
}

static lens_x lx_int(int64_t v)
{
    return v < 0 ? lx_make((uint64_t)0 - (uint64_t)v, 0, 1) : lx_make((uint64_t)v, 0, 0);
}

static lens_x lx_mul(lens_x a, lens_x b)
{
    if (!a.m || !b.m) return lx_make(0, 0, 0);
    uint64_t a0 = (uint32_t)a.m, a1 = a.m >> 32, b0 = (uint32_t)b.m, b1 = b.m >> 32;
    uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    uint64_t lo = (mid << 32) | (uint32_t)p00;
    uint64_t hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    int32_t e = a.e + b.e + 64;
    if (!(hi >> 63)) { hi = (hi << 1) | (lo >> 63); lo <<= 1; --e; }
    if (lo >> 63) {                                    /* round to nearest */
        ++hi;
        if (!hi) { hi = (uint64_t)1 << 63; ++e; }
    }
    lens_x x = {hi, e, a.neg ^ b.neg};
    return x;
}

static lens_x lx_div(lens_x a, lens_x b)
{
    if (!a.m || !b.m) return lx_make(0, 0, 0);
    /* a.m / b.m is in (1/2, 2): one integer bit then 63 fraction bits, or 64 fraction bits. */
    uint64_t r = a.m, q;
    uint32_t bits = 64;
    if (r >= b.m) { r -= b.m; q = 1; bits = 63; } else q = 0;
    for (uint32_t i = 0; i < bits; ++i) {
        uint64_t carry = r >> 63;
        r <<= 1;
        q <<= 1;
        if (carry || r >= b.m) { r -= b.m; q |= 1u; }
    }
    int32_t e = a.e - b.e - (int32_t)bits;
    uint64_t carry = r >> 63;                          /* round to nearest */
    r <<= 1;
    if (carry || r >= b.m) {
        ++q;
        if (!q) { q = (uint64_t)1 << 63; ++e; }
    }
    lens_x x = {q, e, a.neg ^ b.neg};
    return x;
}

static lens_x lx_add(lens_x a, lens_x b)
{
    if (!a.m) return b;
    if (!b.m) return a;
    if (a.e < b.e || (a.e == b.e && a.m < b.m)) { lens_x t = a; a = b; b = t; }  /* |a| >= |b| */
    uint32_t d = (uint32_t)(a.e - b.e);
    uint64_t am = a.m >> 1, bm = d >= 63u ? 0 : (b.m >> 1) >> d;
    return lx_make(a.neg == b.neg ? am + bm : am - bm, a.e + 1, a.neg);
}

static lens_x lx_neg(lens_x a)
{
    a.neg ^= 1u;
    return a;
}

static lens_x lx_half(lens_x a)
{
    if (a.m) --a.e;
    return a;
}

/* Sign of a - b: -1, 0, 1. */
static int lx_cmp(lens_x a, lens_x b)
{
    lens_x d = lx_add(a, lx_neg(b));
    return !d.m ? 0 : d.neg ? -1 : 1;
}

static lens_x lx_sqrt(lens_x a)
{
    if (!a.m || a.neg) return lx_make(0, 0, 0);
    /* seed: integer square root of the top bits, then Newton y = (y + a / y) / 2 */
    uint64_t v = a.m;
    int32_t e = a.e;
    if (e & 1) { v >>= 1; ++e; }
    int32_t half = e >= 0 ? e >> 1 : -((-e) >> 1);
    lens_x y = lx_make(ps_isqrt64(v), half, 0);
    for (int i = 0; i < 4; ++i) y = lx_half(lx_add(y, lx_div(a, y)));
    return y;
}

/* Correctly rounded (to nearest even) IEEE-754 double bits; 0 when out of range. */
static uint64_t lx_bits(lens_x x)
{
    if (!x.m) return 0;
    uint64_t mant = x.m >> 11, rest = x.m & 0x7ffu;
    int32_t e = x.e + 63;
    if (rest > 0x400u || (rest == 0x400u && (mant & 1u))) {
        ++mant;
        if (mant >> 53) { mant >>= 1; ++e; }
    }
    int32_t biased = e + 1023;
    if (biased <= 0 || biased >= 2047) return 0;
    return (uint64_t)x.neg << 63 | (uint64_t)(uint32_t)biased << 52 | (mant & (((uint64_t)1 << 52) - 1u));
}

static lens_x lx_rat(int32_t n, uint32_t d)
{
    return lx_div(lx_int(n), lx_int(d));
}

/* Byte by byte on purpose: TIFF entries sit at 2 mod 4, and word loads the compiler would
 * merge these into fault where memory is not Normal (the emulator runs with the MMU off). */
static uint32_t lens_le16(const uint8_t *p)
{
    const volatile uint8_t *v = p;
    return (uint32_t)v[0] | (uint32_t)v[1] << 8;
}
static uint32_t lens_le32(const uint8_t *p) { return lens_le16(p) | lens_le16(p + 2) << 16; }

/* s^2 = (frame corner / R)^2, corner = 359 sqrt(13) / 60 mm (35.9 mm wide, 3:2), R = rn / rd. */
static lens_x lens_shot_s2(uint32_t rn, uint32_t rd)
{
    lens_x num = lx_mul(lx_int(359 * 359 * 13), lx_mul(lx_int(rd), lx_int(rd)));
    lens_x den = lx_mul(lx_int(3600), lx_mul(lx_int(rn), lx_int(rn)));
    return lx_div(num, den);
}

/* FixVignetteRadial k0..k2 (x = r^2, r = 1 at the corner): v_i s^(2i). */
static void lens_shot_vig_terms(const ps_lens_shot *shot, lens_x k[3])
{
    lens_x s2 = lens_shot_s2(shot->vig_radius_n, shot->vig_radius_d), f = s2;
    for (int i = 0; i < 3; ++i) {
        k[i] = lx_mul(lx_rat(shot->vig_n[i], shot->vig_d[i]), f);
        f = lx_mul(f, s2);
    }
}

/* WarpRectilinear2 kr0..kr3 (r = 1 at the corner): m, m d_i s^i. */
static void lens_shot_warp_terms(const ps_lens_shot *shot, lens_x kr[4])
{
    lens_x s = lx_sqrt(lens_shot_s2(shot->dist_radius_n, shot->dist_radius_d)), f = s;
    /* m = 1 / (1 + e) = d / (d + n) */
    kr[0] = lx_div(lx_int(shot->dist_scale_d), lx_int((int64_t)shot->dist_scale_d + shot->dist_scale_n));
    for (int i = 0; i < 3; ++i) {
        kr[i + 1] = lx_mul(kr[0], lx_mul(lx_rat(shot->dist_n[i], shot->dist_d[i]), f));
        f = lx_mul(f, s);
    }
}

/* Signed rational at p: n / d with d > 0 and |n| <= limit d. */
static int lens_shot_rat(const uint8_t *p, uint32_t limit, int32_t *n, uint32_t *d)
{
    *n = (int32_t)lens_le32(p);
    *d = lens_le32(p + 4);
    if (!*d || *d > 0x7fffffffu) return 0;
    uint64_t mag = *n < 0 ? (uint64_t)0 - (uint64_t)(int64_t)*n : (uint64_t)*n;
    return mag <= (uint64_t)limit * *d;
}

/* Common header: "0100", R at 0x08 within 10..40 mm, degree at 0x10. */
static int lens_shot_header(const uint8_t *b, uint32_t degree, uint32_t *rn, uint32_t *rd)
{
    if (b[0] != '0' || b[1] != '1' || b[2] != '0' || b[3] != '0') return 0;
    *rn = lens_le32(b + 8);
    *rd = lens_le32(b + 12);
    if (!*rd || *rd > 0x7fffffffu || *rn > 0x7fffffffu) return 0;
    if ((uint64_t)*rn < 10u * (uint64_t)*rd || (uint64_t)*rn > 40u * (uint64_t)*rd) return 0;
    return lens_le32(b + 16) == degree;
}

enum { LENS_CHECK_STEPS = 64 };

static int lens_shot_vignette_ok(const ps_lens_shot *shot)
{
    lens_x k[3];
    lens_shot_vig_terms(shot, k);
    lens_x lo = lx_make(1, -1, 0), hi = lx_int(64), step = lx_make(1, -6, 0), x = lx_make(0, 0, 0);
    for (int i = 0; i <= LENS_CHECK_STEPS; ++i) {
        lens_x g = lx_add(k[1], lx_mul(k[2], x));
        g = lx_add(lx_int(1), lx_mul(x, lx_add(k[0], lx_mul(x, g))));
        if (lx_cmp(g, lo) < 0 || lx_cmp(g, hi) > 0) return 0;
        x = lx_add(x, step);
    }
    return 1;
}

static int lens_shot_warp_ok(const ps_lens_shot *shot)
{
    lens_x kr[4];
    lens_shot_warp_terms(shot, kr);
    lens_x step = lx_make(1, -6, 0), r = lx_make(0, 0, 0), prev = r;
    for (int i = 1; i <= LENS_CHECK_STEPS; ++i) {
        r = lx_add(r, step);
        lens_x f = lx_add(kr[2], lx_mul(kr[3], r));
        f = lx_add(kr[0], lx_mul(r, lx_add(kr[1], lx_mul(r, f))));
        lens_x g = lx_mul(r, f);                       /* source radius of corrected radius r */
        if (lx_cmp(g, prev) <= 0) return 0;
        prev = g;
    }
    return lx_cmp(prev, lx_make(5, -2, 0)) < 0;        /* corner below 1.25 */
}

static void lens_shot_vignette(const uint8_t *b, uint32_t bytes, ps_lens_shot *shot)
{
    static const uint8_t empty[5] = {0x14, 0x1c, 0x2c, 0x3c, 0x4c}, used[3] = {0x24, 0x34, 0x44};
    shot->has_vignette = 0;                            /* a repeated entry: the last one decides */
    if (bytes < 0x54u || !lens_shot_header(b, 8, &shot->vig_radius_n, &shot->vig_radius_d)) return;
    for (int i = 0; i < 5; ++i) if (lens_le32(b + empty[i])) return;
    uint32_t nonzero = 0;
    for (int i = 0; i < 3; ++i) {
        if (!lens_shot_rat(b + used[i], 64, &shot->vig_n[i], &shot->vig_d[i])) return;
        nonzero |= (uint32_t)shot->vig_n[i];
    }
    shot->has_vignette = nonzero && lens_shot_vignette_ok(shot);
}

static void lens_shot_distortion(const uint8_t *b, uint32_t bytes, ps_lens_shot *shot)
{
    shot->has_distortion = shot->distortion_off = 0;   /* a repeated entry: the last one decides */
    if (bytes < 0x48u || !lens_shot_header(b, 4, &shot->dist_radius_n, &shot->dist_radius_d)) return;
    /* Byte 4 (ExifTool DistortionCorrection): 0 no lens attached, 1 On (Optional), 2 Off,
     * 3 On (Required). Off: no distortion correction in the DNG (ps_lens.h). */
    if (b[4] == 2u) { shot->distortion_off = 1; return; }
    if ((b[4] != 1u && b[4] != 3u) || lens_le32(b + 0x2c)) return;   /* r^4 slot unused */
    uint32_t nonzero = 0;
    for (int i = 0; i < 3; ++i) {
        if (!lens_shot_rat(b + 0x14 + 8 * i, 1, &shot->dist_n[i], &shot->dist_d[i])) return;
        nonzero |= (uint32_t)shot->dist_n[i];
    }
    int32_t e;
    uint32_t d;
    if (!nonzero || !lens_shot_rat(b + 0x40, 1, &e, &d) || e < 0 || 2u * (uint64_t)e >= d) return;
    shot->dist_scale_n = (uint32_t)e;
    shot->dist_scale_d = d;
    shot->has_distortion = (uint8_t)lens_shot_warp_ok(shot);
}

uint32_t ps_lens_shot_parse(const uint8_t *b, uint32_t bytes, ps_lens_shot *shot)
{
    if (!shot) return 0;
    shot->has_vignette = shot->has_distortion = shot->distortion_off = 0;
    for (int i = 0; i < 3; ++i) {
        shot->vig_n[i] = shot->dist_n[i] = 0;
        shot->vig_d[i] = shot->dist_d[i] = 1;
    }
    shot->vig_radius_n = shot->dist_radius_n = shot->dist_scale_n = 0;
    shot->vig_radius_d = shot->dist_radius_d = shot->dist_scale_d = 1;
    static const uint8_t magic[6] = {'N', 'i', 'k', 'o', 'n', 0}, tiff[4] = {'I', 'I', 42, 0};
    if (!b || bytes < 20u || bytes > 0x100000u) return 0;
    for (int i = 0; i < 6; ++i) if (b[i] != magic[i]) return 0;
    for (int i = 0; i < 4; ++i) if (b[10 + i] != tiff[i]) return 0;
    /* offsets inside the block are relative to the TIFF header at byte 10 */
    uint32_t size = bytes - 10u, ifd = lens_le32(b + 14);
    if (ifd < 8u || ifd > size - 2u) return 0;
    uint32_t count = lens_le16(b + 10 + ifd);
    if (2u + 12u * (uint64_t)count > size - ifd) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *e = b + 10 + ifd + 2 + 12 * i;
        uint32_t tag = lens_le16(e), n = lens_le32(e + 4), at = lens_le32(e + 8);
        if ((tag != 5u && tag != 6u) || lens_le16(e + 2) != 7u || n <= 4u) continue;
        if (at > size || n > size - at) continue;
        if (tag == 5u) lens_shot_distortion(b + 10 + at, n, shot);
        else lens_shot_vignette(b + 10 + at, n, shot);
    }
    return (uint32_t)shot->has_vignette | (uint32_t)shot->has_distortion << 1;
}

int ps_lens_shot_vignette(const ps_lens_shot *shot, uint64_t k[PS_LENS_VIG_TERMS])
{
    if (!shot || !shot->has_vignette) return 0;
    lens_x t[3];
    lens_shot_vig_terms(shot, t);
    for (int i = 0; i < PS_LENS_VIG_TERMS; ++i) k[i] = i < 3 ? lx_bits(t[i]) : 0;
    return 1;
}

int ps_lens_shot_warp(const ps_lens_shot *shot, uint64_t kr[PS_LENS_WARP_TERMS])
{
    if (!shot || !shot->has_distortion) return 0;
    lens_x t[4];
    lens_shot_warp_terms(shot, t);
    for (int i = 0; i < PS_LENS_WARP_TERMS; ++i) kr[i] = i < 4 ? lx_bits(t[i]) : 0;
    return 1;
}

/* ------------------------------------------------------------------- OpcodeList3 */

uint32_t ps_lens_opcode_list3(const ps_lens_entry *lens, uint32_t width, uint32_t height,
                              ps_urational fnumber, uint8_t *out, uint32_t cap)
{
    return ps_lens_opcode_list3_shot(lens, 0, width, height, fnumber, out, cap);
}

uint32_t ps_lens_opcode_list3_shot(const ps_lens_entry *lens, const ps_lens_shot *shot,
                                   uint32_t width, uint32_t height, ps_urational fnumber,
                                   uint8_t *out, uint32_t cap)
{
    if (!out || !width || !height) return 0;
    int table = lens && lens->warp_aspect[0] && lens->warp_aspect[1] &&
        (uint64_t)width * lens->warp_aspect[1] == (uint64_t)height * lens->warp_aspect[0];
    int frame32 = (uint64_t)width * 2u == (uint64_t)height * 3u;
    uint64_t vk[PS_LENS_VIG_TERMS], wk[PS_LENS_WARP_TERMS];
    const uint64_t *vig_k = 0;
    const uint64_t (*warp)[PS_LENS_WARP_TERMS] = 0;
    uint32_t planes = 0;
    if (frame32 && ps_lens_shot_vignette(shot, vk)) vig_k = vk;
    else if (table) {
        const ps_lens_vignette *vig = ps_lens_vignette_for(lens, fnumber);
        if (vig) vig_k = vig->k;
    }
    if (shot && shot->distortion_off) { /* the body's distortion correction was Off */ }
    else if (frame32 && ps_lens_shot_warp(shot, wk)) { warp = &wk; planes = 1; }
    else if (table && (lens->warp_planes == 1u || lens->warp_planes == 3u)) {
        warp = lens->warp_kr;
        planes = lens->warp_planes;
    }
    uint32_t count = 0, bytes = 4;
    if (vig_k) { ++count; bytes += PS_LENS_VIGNETTE_BYTES; }
    if (planes) { ++count; bytes += planes == 3u ? PS_LENS_WARP2_BYTES_3 : PS_LENS_WARP2_BYTES_1; }
    if (!count || cap < bytes) return 0;

    uint8_t *p = lens_be32(out, count);
    if (vig_k) {
        p = lens_opcode(p, LENS_OP_FIX_VIGNETTE_RADIAL, LENS_DNG_1_3, PS_LENS_VIGNETTE_BYTES - 16u);
        for (unsigned i = 0; i < PS_LENS_VIG_TERMS; ++i) p = lens_be64(p, vig_k[i]);
        p = lens_be64(p, LENS_DOUBLE_HALF);                     /* cx */
        p = lens_be64(p, LENS_DOUBLE_HALF);                     /* cy */
    }
    if (planes) {
        uint32_t params = (planes == 3u ? PS_LENS_WARP2_BYTES_3 : PS_LENS_WARP2_BYTES_1) - 16u;
        p = lens_opcode(p, LENS_OP_WARP_RECTILINEAR2, LENS_DNG_1_6, params);
        p = lens_be32(p, planes);                               /* 1: all colours; 3: R, G, B */
        for (uint32_t c = 0; c < planes; ++c) {
            for (unsigned i = 0; i < PS_LENS_WARP_TERMS; ++i) p = lens_be64(p, warp[c][i]);
            p = lens_be64(p, 0);                                /* kt0 */
            p = lens_be64(p, 0);                                /* kt1 */
            p = lens_be64(p, 0);                                /* min_valid_radius 0.0 */
            p = lens_be64(p, LENS_DOUBLE_ONE);                  /* max_valid_radius 1.0 */
        }
        p = lens_be64(p, LENS_DOUBLE_HALF);                     /* cx */
        p = lens_be64(p, LENS_DOUBLE_HALF);                     /* cy */
        p = lens_be32(p, 0);                                    /* reciprocalRadial: no */
    }
    return (uint32_t)(p - out) == bytes ? bytes : 0;
}

int ps_lens_serial_is_constant(const ps_lens_entry *lens, const char *serial)
{
    if (!serial) return 1;
    uint32_t len = lens_trimmed_len(serial, 64);
    uint32_t start = 0;
    while (start < len && serial[start] == ' ') ++start;
    if (start == len) return 1;
    int zero = 1, digits = 1;
    uint64_t value = 0;
    for (uint32_t i = start; i < len; ++i) {
        char ch = serial[i];
        if (ch != '0') zero = 0;
        if (ch < '0' || ch > '9') { digits = 0; continue; }
        if (value <= 0xffffffffull) value = value * 10u + (uint64_t)(ch - '0');
    }
    if (zero) return 1;
    if (!lens || !digits || value > 0xffffffffull) return 0;
    for (uint32_t k = 0; k < PS_LENS_SERIALS; ++k)
        if (lens->constant_serial[k] && lens->constant_serial[k] == (uint32_t)value) return 1;
    return 0;
}

void ps_lens_apply(const ps_lens_entry *lens, ps_dng_meta *m)
{
    ps_lens_apply_shot(lens, 0, m);
}

void ps_lens_apply_shot(const ps_lens_entry *lens, const ps_lens_shot *shot, ps_dng_meta *m)
{
    if (!m) return;
    if (m->lens_serial && ps_lens_serial_is_constant(lens, m->lens_serial)) m->lens_serial = 0;
    if (!lens) {
        m->opcode_list3_bytes = ps_lens_opcode_list3_shot(0, shot, m->width, m->height, m->fnumber,
                                                          m->opcode_list3, PS_DNG_OPCODE_LIST3_MAX);
        return;
    }
    m->lens_make = lens->make;
    m->lens_model = lens->model;
    for (unsigned i = 0; i < 4u; ++i) {
        m->lens_spec[i].n = lens->spec[2u * i];
        m->lens_spec[i].d = lens->spec[2u * i + 1u];
    }
    m->has_lens_spec = 1;
    m->opcode_list3_bytes = ps_lens_opcode_list3_shot(lens, shot, m->width, m->height, m->fnumber,
                                                      m->opcode_list3, PS_DNG_OPCODE_LIST3_MAX);
}
