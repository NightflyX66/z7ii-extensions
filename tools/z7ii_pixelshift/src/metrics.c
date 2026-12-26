/* SPDX-License-Identifier: MIT */
/*
 * Image quality metrics and inspection writers (desktop only, hosted C11).
 *
 * quality_compare (all on the interior, `border` px excluded on each side):
 *   psnr_db         PSNR over R, G, B together, peak 65535, unbalanced camera values.
 *   psnr_luma_db    PSNR of luma Y = 0.2126 R' + 0.7152 G' + 0.0722 B' (X' = X * wb), peak 65535.
 *   ssim_luma       mean SSIM of Y, Gaussian 11x11 window sigma 1.5, K1 0.01, K2 0.03,
 *                   L = 65535 (Wang et al. 2004), over the window positions fully inside.
 *   false_color     mean over pixels of |(R'-G', B'-G')(img) - (R'-G', B'-G')(ref)| (Euclidean),
 *                   divided by the mean luma of ref.
 *   psnr_static_db  PSNR (RGB) where mask == 0 (whole interior when mask == 0).
 *   psnr_motion_db  PSNR (RGB) where mask != 0; NAN when there is no mask or it is empty.
 *   ghosting        mean |img - ref| (RGB) where mask != 0, divided by 65535; 0 without mask.
 *   PSNR of identical data is +INFINITY.
 *
 * mtf50_slanted_edge: ISO 12233 style (sfrmat-like) on the green channel:
 *   per-row derivative centroids (Hamming windowed) -> least-squares edge line ->
 *   (gap G2: the centroids use rows averaged over 5 rows, which keeps the edge
 *   position of the centre row, and only the part of |derivative| above 4 robust sigmas of
 *   its noise; without that, noise at ISO 1600 pulled every centroid towards the ROI centre,
 *   flattened the fitted slope and smeared the ESF, so MTF50 read 0.05 instead of ~0.19) ->
 *   pixels projected on the edge normal and binned at 1/4 px -> ESF -> central difference
 *   LSF with a Hamming window centred on its centroid -> DFT -> divide by the derivative's
 *   own response -> first frequency where MTF < 0.5 (linear interpolation).
 *   Near-horizontal edges are handled by transposing. Returns cycles per (output) pixel
 *   measured along the edge normal, or -1 when the ROI has no usable edge.
 */
#include "metrics.h"
#include "safe_out.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int cmp_double(const void *x, const void *y)
{
    double a = *(const double *)x, b = *(const double *)y;
    return a < b ? -1 : (a > b ? 1 : 0);
}

static double psnr_from_mse(double mse)
{
    if (mse <= 0) return INFINITY;
    return 10.0 * log10(65535.0 * 65535.0 / mse);
}

static double luma_of(const uint16_t *p, const double wb[3])
{
    return 0.2126 * p[0] * wb[0] + 0.7152 * p[1] * wb[1] + 0.0722 * p[2] * wb[2];
}

void quality_compare(const uint16_t *img, const uint16_t *ref, const uint8_t *mask,
                     uint32_t w, uint32_t h, uint32_t border, const double wb_in[3],
                     quality_report *out)
{
    double wb[3] = {1.0, 1.0, 1.0};
    if (wb_in) {
        wb[0] = wb_in[0];
        wb[1] = wb_in[1];
        wb[2] = wb_in[2];
    }
    memset(out, 0, sizeof *out);
    out->psnr_motion_db = NAN;
    if (!img || !ref || w <= 2 * border || h <= 2 * border) {
        out->psnr_db = out->psnr_luma_db = out->psnr_static_db = NAN;
        out->ssim_luma = NAN;
        out->false_color = NAN;
        return;
    }
    uint32_t x0 = border, y0 = border, x1 = w - border, y1 = h - border;
    uint32_t iw = x1 - x0, ih = y1 - y0;

    double se = 0, se_l = 0, se_s = 0, se_m = 0, ae_m = 0, fc = 0, lsum = 0;
    uint64_t n = 0, ns = 0, nm = 0;
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            size_t k = (size_t)y * w + x;
            const uint16_t *a = img + k * 3, *b = ref + k * 3;
            double e2 = 0, ea = 0;
            for (int c = 0; c < 3; ++c) {
                double d = (double)a[c] - (double)b[c];
                e2 += d * d;
                ea += fabs(d);
            }
            se += e2;
            double la = luma_of(a, wb), lb = luma_of(b, wb);
            se_l += (la - lb) * (la - lb);
            lsum += lb;
            double cra = a[0] * wb[0] - a[1] * wb[1], cba = a[2] * wb[2] - a[1] * wb[1];
            double crb = b[0] * wb[0] - b[1] * wb[1], cbb = b[2] * wb[2] - b[1] * wb[1];
            fc += hypot(cra - crb, cba - cbb);
            ++n;
            if (mask) {
                if (mask[k]) {
                    se_m += e2;
                    ae_m += ea;
                    ++nm;
                } else {
                    se_s += e2;
                    ++ns;
                }
            }
        }
    }
    out->psnr_db = psnr_from_mse(se / (3.0 * (double)n));
    out->psnr_luma_db = psnr_from_mse(se_l / (double)n);
    double mean_l = lsum / (double)n;
    out->false_color = (fc / (double)n) / (mean_l > 1e-9 ? mean_l : 1.0);
    if (mask) {
        out->psnr_static_db = ns ? psnr_from_mse(se_s / (3.0 * (double)ns)) : NAN;
        out->psnr_motion_db = nm ? psnr_from_mse(se_m / (3.0 * (double)nm)) : NAN;
        out->ghosting = nm ? ae_m / (3.0 * (double)nm) / 65535.0 : 0.0;
    } else {
        out->psnr_static_db = out->psnr_db;
        out->ghosting = 0.0;
    }

    /* SSIM, streaming: horizontal Gaussian into an 11-row ring, then vertical. */
    enum { WIN = 11, HALF = 5 };
    if (iw < WIN || ih < WIN) {
        out->ssim_luma = NAN;
        return;
    }
    double g[WIN], gs = 0;
    for (int i = 0; i < WIN; ++i) {
        double t = i - HALF;
        g[i] = exp(-t * t / (2.0 * 1.5 * 1.5));
        gs += g[i];
    }
    for (int i = 0; i < WIN; ++i) g[i] /= gs;
    uint32_t vw = iw - (WIN - 1);
    double *ring = (double *)malloc((size_t)WIN * 5 * vw * sizeof(double));
    double *la = (double *)malloc((size_t)iw * sizeof(double));
    double *lb = (double *)malloc((size_t)iw * sizeof(double));
    if (!ring || !la || !lb) {
        free(ring);
        free(la);
        free(lb);
        out->ssim_luma = NAN;
        return;
    }
    const double L = 65535.0, C1 = (0.01 * L) * (0.01 * L), C2 = (0.03 * L) * (0.03 * L);
    double ssum = 0;
    uint64_t scount = 0;
    for (uint32_t r = 0; r < ih; ++r) {
        uint32_t y = y0 + r;
        for (uint32_t c = 0; c < iw; ++c) {
            size_t k = ((size_t)y * w + x0 + c) * 3;
            la[c] = luma_of(img + k, wb);
            lb[c] = luma_of(ref + k, wb);
        }
        double *slot = ring + (size_t)(r % WIN) * 5 * vw;
        for (uint32_t c = 0; c < vw; ++c) {
            double mx = 0, my = 0, xx = 0, yy = 0, xy = 0;
            for (int t = 0; t < WIN; ++t) {
                double a = la[c + t], b = lb[c + t], wt = g[t];
                mx += wt * a;
                my += wt * b;
                xx += wt * a * a;
                yy += wt * b * b;
                xy += wt * a * b;
            }
            slot[c] = mx;
            slot[vw + c] = my;
            slot[2 * vw + c] = xx;
            slot[3 * vw + c] = yy;
            slot[4 * vw + c] = xy;
        }
        if (r + 1 < WIN) continue;
        uint32_t rbase = r + 1 - WIN;
        for (uint32_t c = 0; c < vw; ++c) {
            double mx = 0, my = 0, xx = 0, yy = 0, xy = 0;
            for (int t = 0; t < WIN; ++t) {
                const double *s = ring + (size_t)((rbase + t) % WIN) * 5 * vw;
                double wt = g[t];
                mx += wt * s[c];
                my += wt * s[vw + c];
                xx += wt * s[2 * vw + c];
                yy += wt * s[3 * vw + c];
                xy += wt * s[4 * vw + c];
            }
            double vx = xx - mx * mx, vy = yy - my * my, cxy = xy - mx * my;
            double ss = ((2 * mx * my + C1) * (2 * cxy + C2)) /
                        ((mx * mx + my * my + C1) * (vx + vy + C2));
            ssum += ss;
            ++scount;
        }
    }
    out->ssim_luma = scount ? ssum / (double)scount : NAN;
    free(ring);
    free(la);
    free(lb);
}

/* ---------------------------------------------------------------- MTF50 */
static void hamming(double *wv, int n, double centre, double halfw)
{
    for (int i = 0; i < n; ++i) {
        double t = (i - centre) / halfw;
        wv[i] = fabs(t) <= 1.0 ? 0.54 + 0.46 * cos(M_PI * t) : 0.08;
    }
}

double mtf50_slanted_edge(const uint16_t *img, uint32_t w, uint32_t h,
                          uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh)
{
    if (!img || x0 + rw > w || y0 + rh > h || rw < 8 || rh < 8) return -1.0;
    /* green channel ROI */
    double *roi = (double *)malloc((size_t)rw * rh * sizeof(double));
    if (!roi) return -1.0;
    double gx = 0, gy = 0;
    for (uint32_t y = 0; y < rh; ++y)
        for (uint32_t x = 0; x < rw; ++x)
            roi[(size_t)y * rw + x] = img[(((size_t)(y0 + y)) * w + x0 + x) * 3 + 1];
    for (uint32_t y = 1; y + 1 < rh; ++y) {
        for (uint32_t x = 1; x + 1 < rw; ++x) {
            gx += fabs(roi[(size_t)y * rw + x + 1] - roi[(size_t)y * rw + x - 1]);
            gy += fabs(roi[(size_t)(y + 1) * rw + x] - roi[(size_t)(y - 1) * rw + x]);
        }
    }
    /* Work on an image where the transition is along x (edge near vertical). */
    int W = (int)rw, H = (int)rh;
    double *a = roi;
    if (gy > gx) {
        double *tr = (double *)malloc((size_t)rw * rh * sizeof(double));
        if (!tr) {
            free(roi);
            return -1.0;
        }
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) tr[(size_t)x * H + y] = roi[(size_t)y * W + x];
        free(roi);
        a = tr;
        int t = W;
        W = H;
        H = t;
    }
    double result = -1.0;
    double *cent = (double *)malloc((size_t)H * sizeof(double));
    double *der = (double *)malloc((size_t)W * sizeof(double));
    double *win = (double *)malloc((size_t)W * sizeof(double));
    double *sm = (double *)malloc((size_t)W * H * sizeof(double));
    double *ad = (double *)malloc((size_t)W * H * sizeof(double));
    int nb = 0;
    double *esf = 0, *cnt = 0, *lsf = 0;
    if (!cent || !der || !win || !sm || !ad) goto done;
    /* rows averaged over 5 rows (clamped) for the edge location only */
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            double acc = 0;
            for (int k = -2; k <= 2; ++k) {
                int yy = y + k < 0 ? 0 : (y + k > H - 1 ? H - 1 : y + k);
                acc += a[(size_t)yy * W + x];
            }
            sm[(size_t)y * W + x] = acc * 0.2;
        }
    /* noise floor of the derivative: robust sigma (MAD) of all |derivative| values */
    double dthr = 0;
    {
        size_t n = 0;
        for (int y = 0; y < H; ++y) {
            const double *row = sm + (size_t)y * W;
            for (int x = 1; x + 1 < W; ++x) ad[n++] = fabs(0.5 * (row[x + 1] - row[x - 1]));
        }
        size_t k = n / 2;
        qsort(ad, n, sizeof(double), cmp_double);
        /* |d| of Gaussian noise has median 0.6745 sigma; the edge covers few columns */
        if (n) dthr = 4.0 * ad[k] / 0.6745;
    }

    /* Two passes of per-row centroids: first unwindowed, then windowed around the fit. */
    double fa = 0, fb = 0; /* x_edge(y) = fa + fb * y */
    for (int pass = 0; pass < 2; ++pass) {
        double sy = 0, sx = 0, syy = 0, sxy = 0;
        int rows = 0;
        for (int y = 0; y < H; ++y) {
            const double *row = sm + (size_t)y * W;
            for (int x = 0; x < W; ++x) {
                double l = row[x > 0 ? x - 1 : 0], r = row[x + 1 < W ? x + 1 : W - 1];
                double d = fabs(0.5 * (r - l)) - dthr;
                der[x] = d > 0 ? d : 0;
            }
            if (pass == 1) {
                hamming(win, W, fa + fb * y, W * 0.5);
                for (int x = 0; x < W; ++x) der[x] *= win[x];
            }
            double s = 0, sw = 0;
            /* orientation independent: use |derivative| */
            for (int x = 0; x < W; ++x) {
                double d = fabs(der[x]);
                s += d * x;
                sw += d;
            }
            if (sw <= 0) continue;
            cent[y] = s / sw;
            sy += y;
            sx += cent[y];
            syy += (double)y * y;
            sxy += (double)y * cent[y];
            ++rows;
        }
        if (rows < 4) goto done;
        double den = rows * syy - sy * sy;
        if (fabs(den) < 1e-12) goto done;
        fb = (rows * sxy - sy * sx) / den;
        fa = (sx - fb * sy) / rows;
    }
    {
        double cosang = 1.0 / sqrt(1.0 + fb * fb);
        /* bins of 1/4 px along the normal, symmetric range that every row covers */
        double halfspan = (W * 0.5 - 2.0) * cosang;
        double centre_x = fa + fb * (H - 1) * 0.5;
        if (centre_x < 4 || centre_x > W - 4) goto done;
        double lim_l = (centre_x - 2.0) * cosang, lim_r = (W - 3.0 - centre_x) * cosang;
        if (lim_l < halfspan) halfspan = lim_l;
        if (lim_r < halfspan) halfspan = lim_r;
        /* also stay inside for the slanted rows */
        double slant = fabs(fb) * H * 0.5 * cosang;
        halfspan -= slant;
        if (halfspan < 3.0) goto done;
        nb = 2 * (int)floor(halfspan * 4.0);
        esf = (double *)calloc((size_t)nb, sizeof(double));
        cnt = (double *)calloc((size_t)nb, sizeof(double));
        lsf = (double *)calloc((size_t)nb, sizeof(double));
        if (!esf || !cnt || !lsf) goto done;
        for (int y = 0; y < H; ++y) {
            double xe = fa + fb * y;
            for (int x = 0; x < W; ++x) {
                double pd = (x - xe) * cosang;
                int b = (int)floor(pd * 4.0) + nb / 2;
                if (b < 0 || b >= nb) continue;
                esf[b] += a[(size_t)y * W + x];
                cnt[b] += 1;
            }
        }
        /* fill empty bins by linear interpolation of their neighbours */
        int first = -1, last = -1;
        for (int b = 0; b < nb; ++b) {
            if (cnt[b] > 0) {
                esf[b] /= cnt[b];
                if (first < 0) first = b;
                last = b;
            }
        }
        if (first < 0 || last - first < 8) goto done;
        for (int b = 0; b < first; ++b) esf[b] = esf[first];
        for (int b = last + 1; b < nb; ++b) esf[b] = esf[last];
        for (int b = first + 1; b < last; ++b) {
            if (cnt[b] > 0) continue;
            int e = b + 1;
            while (e < last && cnt[e] <= 0) ++e;
            int s0 = b - 1;
            for (int q = b; q < e; ++q) esf[q] = esf[s0] + (esf[e] - esf[s0]) * (q - s0) / (double)(e - s0);
            b = e;
        }
        /* LSF: central difference */
        for (int b = 0; b < nb; ++b) {
            double l = esf[b > 0 ? b - 1 : 0], r = esf[b + 1 < nb ? b + 1 : nb - 1];
            lsf[b] = 0.5 * (r - l);
        }
        double s = 0, sw = 0;
        for (int b = 0; b < nb; ++b) {
            s += fabs(lsf[b]) * b;
            sw += fabs(lsf[b]);
        }
        if (sw <= 0) goto done;
        double lc = s / sw;
        double *hw = (double *)malloc((size_t)nb * sizeof(double));
        if (!hw) goto done;
        double hwid = fmin(lc, nb - 1 - lc);
        if (hwid < 4) hwid = 4;
        hamming(hw, nb, lc, hwid);
        for (int b = 0; b < nb; ++b) lsf[b] *= hw[b];
        free(hw);
        /* DFT magnitude; bin spacing 0.25 px -> f_k = k / (nb * 0.25) cycles/px */
        double dc = 0;
        for (int b = 0; b < nb; ++b) dc += lsf[b];
        if (fabs(dc) < 1e-12) goto done;
        double prev_m = 1.0, prev_f = 0.0;
        for (int k = 1; k < nb / 2; ++k) {
            double re = 0, im = 0;
            for (int b = 0; b < nb; ++b) {
                double ph = -2.0 * M_PI * k * b / nb;
                re += lsf[b] * cos(ph);
                im += lsf[b] * sin(ph);
            }
            double f = k / (nb * 0.25);
            double m = sqrt(re * re + im * im) / fabs(dc);
            /* central difference over +-1 bin (0.25 px) has response sinc-like: sin(2 pi f d)/(2 pi f d) */
            double arg = 2.0 * M_PI * f * 0.25;
            double corr = sin(arg) / arg;
            if (corr > 0.1) m /= corr;
            if (m < 0.5) {
                result = prev_f + (f - prev_f) * (prev_m - 0.5) / (prev_m - m);
                break;
            }
            prev_m = m;
            prev_f = f;
            if (f > 2.0) break;
        }
    }
done:
    free(a);
    free(sm);
    free(ad);
    free(cent);
    free(der);
    free(win);
    free(esf);
    free(cnt);
    free(lsf);
    return result;
}

/* -------------------------------------------------------------- writers */
static void put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

int write_tiff16(const char *path, const uint16_t *rgb, uint32_t w, uint32_t h)
{
    if (!path || !rgb || !w || !h) return -1;
    uint64_t data_bytes = (uint64_t)w * h * 6;
    if (data_bytes > 0xffffffffull - 4096) return -1;
    enum { NTAGS = 12 };
    /* layout: header(8) | IFD(2 + 12*NTAGS + 4) | bps[3] (6) | xres(8) | yres(8) | data */
    uint32_t ifd_off = 8;
    uint32_t ifd_size = 2 + 12 * NTAGS + 4;
    uint32_t bps_off = ifd_off + ifd_size;
    uint32_t xres_off = bps_off + 6;
    uint32_t yres_off = xres_off + 8;
    uint32_t data_off = yres_off + 8;
    unsigned char hdr[512];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'I';
    hdr[1] = 'I';
    put16(hdr + 2, 42);
    put32(hdr + 4, ifd_off);
    unsigned char *p = hdr + ifd_off;
    put16(p, NTAGS);
    p += 2;
    struct { uint16_t tag, type; uint32_t count, value; } tags[NTAGS] = {
        {256, 4, 1, w},            /* ImageWidth          */
        {257, 4, 1, h},            /* ImageLength         */
        {258, 3, 3, bps_off},      /* BitsPerSample       */
        {259, 3, 1, 1},            /* Compression none    */
        {262, 3, 1, 2},            /* Photometric RGB     */
        {273, 4, 1, data_off},     /* StripOffsets        */
        {277, 3, 1, 3},            /* SamplesPerPixel     */
        {278, 4, 1, h},            /* RowsPerStrip        */
        {279, 4, 1, (uint32_t)data_bytes}, /* StripByteCounts */
        {282, 5, 1, xres_off},     /* XResolution         */
        {283, 5, 1, yres_off},     /* YResolution         */
        {296, 3, 1, 2},            /* ResolutionUnit inch */
    };
    for (int i = 0; i < NTAGS; ++i) {
        put16(p, tags[i].tag);
        put16(p + 2, tags[i].type);
        put32(p + 4, tags[i].count);
        if (tags[i].type == 3 && tags[i].count == 1) {
            put16(p + 8, tags[i].value);
        } else {
            put32(p + 8, tags[i].value);
        }
        p += 12;
    }
    put32(p, 0); /* next IFD */
    put16(hdr + bps_off, 16);
    put16(hdr + bps_off + 2, 16);
    put16(hdr + bps_off + 4, 16);
    put32(hdr + xres_off, 72);
    put32(hdr + xres_off + 4, 1);
    put32(hdr + yres_off, 72);
    put32(hdr + yres_off + 4, 1);
    safe_out so;
    if (safe_out_open(&so, path, "wb")) return -1;
    FILE *f = so.f;
    int ok = fwrite(hdr, 1, data_off, f) == data_off;
    unsigned char *row = (unsigned char *)malloc((size_t)w * 6);
    if (!row) ok = 0;
    for (uint32_t y = 0; ok && y < h; ++y) {
        const uint16_t *s = rgb + (size_t)y * w * 3;
        for (size_t i = 0; i < (size_t)w * 3; ++i) put16(row + i * 2, s[i]);
        ok = fwrite(row, 1, (size_t)w * 6, f) == (size_t)w * 6;
    }
    free(row);
    return safe_out_close(&so, ok);
}

static unsigned char srgb8(double v)
{
    if (v <= 0) return 0;
    if (v >= 1) return 255;
    double s = v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
    long q = lround(s * 255.0);
    return (unsigned char)(q < 0 ? 0 : (q > 255 ? 255 : q));
}

int write_preview_ppm(const char *path, const uint16_t *rgb, uint32_t w, uint32_t h,
                      const double wb_in[3])
{
    if (!path || !rgb || !w || !h) return -1;
    double wb[3] = {1, 1, 1};
    if (wb_in) {
        wb[0] = wb_in[0];
        wb[1] = wb_in[1];
        wb[2] = wb_in[2];
    }
    /* 256-entry-per-channel LUT would need 65536 x 3 entries; compute on the fly but cache
     * the gamma curve on a 16-bit domain. */
    unsigned char *lut = (unsigned char *)malloc(65536);
    if (!lut) return -1;
    for (unsigned i = 0; i < 65536; ++i) lut[i] = srgb8(i / 65535.0);
    safe_out so;
    if (safe_out_open(&so, path, "wb")) {
        free(lut);
        return -1;
    }
    FILE *f = so.f;
    int ok = fprintf(f, "P6\n%u %u\n255\n", w, h) > 0;
    unsigned char *row = (unsigned char *)malloc((size_t)w * 3);
    if (!row) ok = 0;
    for (uint32_t y = 0; ok && y < h; ++y) {
        const uint16_t *s = rgb + (size_t)y * w * 3;
        for (size_t i = 0; i < (size_t)w; ++i) {
            for (int c = 0; c < 3; ++c) {
                double v = s[i * 3 + c] * wb[c];
                unsigned q = v >= 65535.0 ? 65535u : (v <= 0 ? 0u : (unsigned)(v + 0.5));
                row[i * 3 + c] = lut[q];
            }
        }
        ok = fwrite(row, 1, (size_t)w * 3, f) == (size_t)w * 3;
    }
    free(row);
    free(lut);
    return safe_out_close(&so, ok);
}

int write_pgm8(const char *path, const uint8_t *g, uint32_t w, uint32_t h)
{
    if (!path || !g || !w || !h) return -1;
    safe_out so;
    if (safe_out_open(&so, path, "wb")) return -1;
    FILE *f = so.f;
    int ok = fprintf(f, "P5\n%u %u\n255\n", w, h) > 0;
    if (ok) ok = fwrite(g, 1, (size_t)w * h, f) == (size_t)w * h;
    return safe_out_close(&so, ok);
}
