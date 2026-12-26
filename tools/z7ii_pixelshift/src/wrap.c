/* SPDX-License-Identifier: MIT */
/* wrap: other cameras' pixel-shift raws as Z 7II NEF test input (desktop only, see wrap.h). */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "wrap.h"
#include "nef_io.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef Z7PS_HAVE_LIBRAW
#include <libraw/libraw.h>
#endif

static void werr(char *err, size_t n, const char *fmt, ...)
{
    if (!err || !n) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

int wrap_available(void)
{
#ifdef Z7PS_HAVE_LIBRAW
    return 1;
#else
    return 0;
#endif
}

void wrap_free(wrap_src *s)
{
    if (!s) return;
    free(s->px);
    s->px = 0;
}

#ifdef Z7PS_HAVE_LIBRAW
static libraw_data_t *open_shot(const char *path, unsigned shot, char *err, size_t err_len)
{
    libraw_data_t *lr = libraw_init(0);
    if (!lr) { werr(err, err_len, "libraw_init failed"); return 0; }
#if LIBRAW_COMPILE_CHECK_VERSION_NOTLESS(0, 21)
    lr->rawparams.shot_select = shot;
#else
    lr->params.shot_select = shot;
#endif
    int rc = libraw_open_file(lr, path);
    if (rc != LIBRAW_SUCCESS) {
        werr(err, err_len, "%s: %s", path, libraw_strerror(rc));
        libraw_close(lr);
        return 0;
    }
    return lr;
}
#endif

unsigned wrap_shot_count(const char *path, char *err, size_t err_len)
{
#ifdef Z7PS_HAVE_LIBRAW
    libraw_data_t *lr = open_shot(path, 0, err, err_len);
    if (!lr) return 0;
    unsigned n = lr->idata.raw_count ? lr->idata.raw_count : 1u;
    libraw_close(lr);
    return n;
#else
    werr(err, err_len, "%s: wrap needs a build with LibRaw", path);
    return 0;
#endif
}

int wrap_load(const char *path, unsigned shot, wrap_src *s, char *err, size_t err_len)
{
    memset(s, 0, sizeof *s);
#ifdef Z7PS_HAVE_LIBRAW
    libraw_data_t *lr = open_shot(path, shot, err, err_len);
    if (!lr) return -1;
    s->shots = lr->idata.raw_count ? lr->idata.raw_count : 1u;
    s->shot = shot;
    if (shot >= s->shots) {
        werr(err, err_len, "%s: shot %u requested, the file has %u", path, shot, s->shots);
        libraw_close(lr);
        return -1;
    }
    snprintf(s->make, sizeof s->make, "%s", lr->idata.normalized_make[0] ? lr->idata.normalized_make : lr->idata.make);
    snprintf(s->model, sizeof s->model, "%s", lr->idata.normalized_model[0] ? lr->idata.normalized_model : lr->idata.model);
    int rc = libraw_unpack(lr);
    if (rc != LIBRAW_SUCCESS || !lr->rawdata.raw_image || lr->idata.filters == 0 || lr->idata.colors != 3) {
        werr(err, err_len, "%s: no Bayer raw data (%s)", path, rc != LIBRAW_SUCCESS ? libraw_strerror(rc) : "not a Bayer file");
        libraw_close(lr);
        return -1;
    }
    /* Origin on a red site: the first RGGB quad of the visible area. */
    int ox = -1, oy = -1;
    for (int j = 0; j < 2 && ox < 0; ++j)
        for (int i = 0; i < 2 && ox < 0; ++i)
            if (libraw_COLOR(lr, j, i) == 0 && libraw_COLOR(lr, j, i + 1) % 2 == 1 &&
                libraw_COLOR(lr, j + 1, i) % 2 == 1 && libraw_COLOR(lr, j + 1, i + 1) == 2) { ox = i; oy = j; }
    if (ox < 0) {
        werr(err, err_len, "%s: CFA is not an RGGB-type Bayer pattern", path);
        libraw_close(lr);
        return -1;
    }
    const unsigned lm = lr->sizes.left_margin, tm = lr->sizes.top_margin, pitch = lr->sizes.raw_pitch / 2u;
    s->width = (lr->sizes.width - (unsigned)ox) & ~1u;
    s->height = (lr->sizes.height - (unsigned)oy) & ~1u;
    if (s->width < 512 || s->height < 512 || tm + (unsigned)oy + s->height > lr->sizes.raw_height ||
        lm + (unsigned)ox + s->width > lr->sizes.raw_width) {
        werr(err, err_len, "%s: unexpected raw geometry", path);
        libraw_close(lr);
        return -1;
    }
    s->px = malloc((size_t)s->width * s->height * sizeof(uint16_t));
    if (!s->px) { werr(err, err_len, "out of memory"); libraw_close(lr); return -1; }
    for (uint32_t y = 0; y < s->height; ++y)
        memcpy(s->px + (size_t)y * s->width,
               lr->rawdata.raw_image + (size_t)(y + tm + (unsigned)oy) * pitch + lm + (unsigned)ox,
               s->width * sizeof(uint16_t));
    double g = lr->color.cam_mul[1] > 0 ? lr->color.cam_mul[1] : 1.0;
    for (int k = 0; k < 4; ++k) {
        int c = libraw_COLOR(lr, oy + k / 2, ox + k % 2);   /* 0 R, 1 G, 2 B, 3 G2 */
        unsigned b = lr->color.black + lr->color.cblack[c & 3];
        if (lr->color.cblack[4] && lr->color.cblack[5])
            b += lr->color.cblack[6 + ((oy + k / 2) % lr->color.cblack[4]) * lr->color.cblack[5] +
                                  (ox + k % 2) % lr->color.cblack[5]];
        s->black[k] = (uint16_t)(b > 65535 ? 65535 : b);
        double m = lr->color.cam_mul[c & 3];
        if (c == 3 && m <= 0) m = lr->color.cam_mul[1];
        s->wb[k] = m > 0 ? m / g : 1.0;
    }
    /* White: LibRaw's maximum, lowered to the per-channel linear_max where LibRaw has one above
     * black (PRIOR_ART.md F14): for Sony ARW it is the level the file declares (sony.cpp),
     * for Pentax PEF the one LibRaw reads from the file. Not for Nikon: there LibRaw derives
     * linear_max as maximum / 1.07 (15311 on a Z 7II), while the measured clip is 16383
     * (RESULTS.md, "Clip level"). */
    s->white = lr->color.maximum;
    if (strncmp(lr->idata.make, "Nikon", 5) && strncmp(lr->idata.make, "NIKON", 5))
        for (int c = 0; c < 4; ++c) {
            long lm = (long)lr->color.linear_max[c];
            if (lm > (long)s->black[0] && lm > (long)s->black[3] && (unsigned long)lm < s->white)
                s->white = (uint32_t)lm;
        }
    s->iso = (uint32_t)(lr->other.iso_speed + 0.5f);
    libraw_close(lr);
    if (s->white <= s->black[0] || s->white <= s->black[3]) {
        werr(err, err_len, "%s: white level %u not above black", path, s->white);
        wrap_free(s);
        return -1;
    }
    return 0;
#else
    (void)shot;
    werr(err, err_len, "%s: wrap needs a build with LibRaw", path);
    return -1;
#endif
}

/* ------------------------------------------------------------------ measure */

/* 2x2 box sum of the white-balanced, black-subtracted samples at every position of a
 * w x h window starting at (x0, y0); every 2x2 window holds one R, one B and two G. */
static float *box_lum(const wrap_src *s, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h)
{
    float *out = malloc((size_t)w * h * sizeof(float));
    if (!out) return 0;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            float acc = 0;
            for (uint32_t j = 0; j < 2; ++j)
                for (uint32_t i = 0; i < 2; ++i) {
                    uint32_t yy = y0 + y + j, xx = x0 + x + i;
                    unsigned site = (yy & 1u) * 2u + (xx & 1u);
                    float v = (float)s->px[(size_t)yy * s->width + xx] - (float)s->black[site];
                    acc += v * (float)s->wb[site];
                }
            out[(size_t)y * w + x] = acc;
        }
    return out;
}

int wrap_measure(const wrap_src *a, const wrap_src *b, int search, double *dx, double *dy, double *score)
{
    if (a->width != b->width || a->height != b->height || search < 1 || search > 16) return -1;
    const uint32_t win = 2048;
    uint32_t w = a->width < win + 2u * (uint32_t)search + 4u ? a->width - 2u * (uint32_t)search - 4u : win;
    uint32_t h = a->height < win + 2u * (uint32_t)search + 4u ? a->height - 2u * (uint32_t)search - 4u : win;
    uint32_t x0 = (a->width - w) / 2u, y0 = (a->height - h) / 2u;
    uint32_t m = (uint32_t)search;
    float *la = box_lum(a, x0, y0, w, h);
    float *lb = box_lum(b, x0 - m, y0 - m, w + 2 * m, h + 2 * m);
    int n = 2 * search + 1;
    double *ssd = malloc((size_t)n * n * sizeof(double));
    if (!la || !lb || !ssd) { free(la); free(lb); free(ssd); return -1; }
    int bi = 0;
    for (int sy = -search; sy <= search; ++sy)
        for (int sx = -search; sx <= search; ++sx) {
            double acc = 0;
            for (uint32_t y = 0; y < h; ++y) {
                const float *pa = la + (size_t)y * w;
                const float *pb = lb + (size_t)(y + m + (uint32_t)(sy + search) - m) * (w + 2 * m) + (uint32_t)(sx + search);
                double row = 0;
                for (uint32_t x = 0; x < w; ++x) {
                    float d = pa[x] - pb[x];
                    row += (double)d * d;
                }
                acc += row;
            }
            int k = (sy + search) * n + (sx + search);
            ssd[k] = acc;
            if (acc < ssd[bi]) bi = k;
        }
    int ix = bi % n, iy = bi / n;
    double fx = 0, fy = 0, nb = 0;
    int cnt = 0;
    if (ix > 0 && ix < n - 1) {
        double l = ssd[bi - 1], c = ssd[bi], r = ssd[bi + 1], d = l - 2 * c + r;
        if (d > 0) fx = 0.5 * (l - r) / d;
        nb += l + r; cnt += 2;
    }
    if (iy > 0 && iy < n - 1) {
        double u = ssd[bi - n], c = ssd[bi], o = ssd[bi + n], d = u - 2 * c + o;
        if (d > 0) fy = 0.5 * (u - o) / d;
        nb += u + o; cnt += 2;
    }
    *dx = ix - search + fx;
    *dy = iy - search + fy;
    if (score) *score = cnt && nb > 0 ? ssd[bi] / (nb / cnt) : 1.0;
    free(la); free(lb); free(ssd);
    return 0;
}

double wrap_pick_order(const double *dx, const double *dy, unsigned n, int *flip, unsigned *order)
{
    static const double nx[4] = {0, -1, -1, 0}, ny[4] = {0, 0, 1, 1};
    double best = 1e30;
    if (n != 4) return best;
    unsigned p[4];
    for (int f = 0; f < 4; ++f)
        for (p[0] = 0; p[0] < 4; ++p[0])
            for (p[1] = 0; p[1] < 4; ++p[1])
                for (p[2] = 0; p[2] < 4; ++p[2])
                    for (p[3] = 0; p[3] < 4; ++p[3]) {
                        if (p[0] == p[1] || p[0] == p[2] || p[0] == p[3] || p[1] == p[2] || p[1] == p[3] ||
                            p[2] == p[3])
                            continue;
                        double e = 0;
                        for (unsigned k = 0; k < 4; ++k) {
                            double ex = dx[p[k]] - dx[p[0]], ey = dy[p[k]] - dy[p[0]];
                            if (f & WRAP_FLIP_H) ex = -ex;
                            if (f & WRAP_FLIP_V) ey = -ey;
                            e += (ex - nx[k]) * (ex - nx[k]) + (ey - ny[k]) * (ey - ny[k]);
                        }
                        if (e < best - 1e-9) {
                            best = e;
                            *flip = f;
                            memcpy(order, p, sizeof p);
                        }
                    }
    return sqrt(best / 3.0);
}

/* ------------------------------------------------------------------- canvas */

/* numpy 'symmetric' reflection of i into [0, n): ... 1 0 | 0 1 ... n-1 | n-1 n-2 ... */
static int64_t reflect(int64_t i, int64_t n)
{
    int64_t p = 2 * n;
    i %= p;
    if (i < 0) i += p;
    return i < n ? i : p - 1 - i;
}

int wrap_canvas(const wrap_src *s, int flip, int pad, double scale, uint16_t *canvas, uint16_t black_out[4],
                uint32_t *gain_q16)
{
    const uint32_t W = NEF_Z7II_RAW_WIDTH, H = NEF_Z7II_RAW_HEIGHT;
    const int64_t apw = NEF_Z7II_WIDTH / 2, aph = NEF_Z7II_HEIGHT / 2;        /* active, per plane */
    const int64_t apx0 = NEF_Z7II_LEFT / 2, apy0 = NEF_Z7II_TOP / 2;
    /* Flipping keeps the CFA sites when the origin moves by one column / row. */
    const uint32_t ox = (flip & WRAP_FLIP_H) ? 1u : 0u, oy = (flip & WRAP_FLIP_V) ? 1u : 0u;
    const int64_t spw = (int64_t)(s->width - 2 * ox) / 2, sph = (int64_t)(s->height - 2 * oy) / 2;
    /* Plane offset of the source inside the active area (negative = centre crop). */
    const int64_t offx = (apw - spw) / 2, offy = (aph - sph) / 2;
    int32_t gq[4];
    for (int c = 0; c < 4; ++c) {
        uint32_t b = s->black[c];
        double g = scale * (double)(16383u - (b < 16383u ? b : 16383u)) / (double)(s->white - b);
        gq[c] = (int32_t)(g * 65536.0 + 0.5);
        black_out[c] = (uint16_t)(b < 16383u ? b : 16383u);
    }
    *gain_q16 = (uint32_t)gq[1];
    for (uint32_t y = 0; y < H; ++y) {
        uint32_t sy_site = y & 1u;
        int64_t py = (int64_t)(y >> 1) - apy0;   /* active plane row */
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t sx_site = x & 1u, site = sy_site * 2u + sx_site;
            int64_t px = (int64_t)(x >> 1) - apx0;
            int in_active = px >= 0 && px < apw && py >= 0 && py < aph;
            if (pad == WRAP_PAD_BLACK && !in_active) { canvas[(size_t)y * W + x] = black_out[site]; continue; }
            int64_t ay = py < 0 ? 0 : py >= aph ? aph - 1 : py;   /* margins: edge of the active area */
            int64_t ax = px < 0 ? 0 : px >= apw ? apw - 1 : px;
            int64_t qy = ay - offy, qx = ax - offx;                /* source plane coordinate */
            if (qy < 0 || qy >= sph || qx < 0 || qx >= spw) {
                if (pad == WRAP_PAD_BLACK) { canvas[(size_t)y * W + x] = black_out[site]; continue; }
                qy = reflect(qy, sph);
                qx = reflect(qx, spw);
            }
            uint32_t fy = (uint32_t)(2 * qy) + oy + sy_site, fx = (uint32_t)(2 * qx) + ox + sx_site;
            if (flip & WRAP_FLIP_V) fy = s->height - 1u - fy;
            if (flip & WRAP_FLIP_H) fx = s->width - 1u - fx;
            int64_t v = s->px[(size_t)fy * s->width + fx];
            int64_t b = s->black[site];
            int64_t o = b + (((v - b) * gq[site] + (v >= b ? 32768 : -32768)) / 65536);
            canvas[(size_t)y * W + x] = (uint16_t)(o < 0 ? 0 : o > 16383 ? 16383 : o);
        }
    }
    return 0;
}
