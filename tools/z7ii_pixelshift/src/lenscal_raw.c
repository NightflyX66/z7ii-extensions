/* SPDX-License-Identifier: MIT */
/*
 * lenscal_raw.c: raw input for `lenscal` only (desktop). Nikon Z 7II NEFs go through the
 * project's own reader (nef_io.c); other full-frame bodies (Nikon Z FX NEFs, Sony full-frame
 * ARWs) are decoded with LibRaw when the tool is built with it. The optics of a lens and the
 * Lensfun normalisation (crop factor 1, 3:2 frame) are the same on every full-frame body, so
 * vignetting, TCA and distortion measured on these files hold for the Z 7II. The merge and DNG
 * pipeline never uses this path: it stays Z 7II only (nef_io.h).
 */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "lenscal.h"
#include "nef_io.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef Z7PS_HAVE_LIBRAW
#include <libraw/libraw.h>
#endif

static void rerr(char *err, size_t n, const char *fmt, ...)
{
    if (!err || !n) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

/* Upper-case letters and digits only; "II"/"III" suffixes as 2/3 ("Z 6III" -> "Z63",
 * "Z 7_2" -> "Z72"). */
static void body_key(const char *model, char *out, size_t n)
{
    size_t k = 0;
    for (const char *s = model; *s && k + 1 < n; ++s)
        if (isalnum((unsigned char)*s)) out[k++] = (char)toupper((unsigned char)*s);
    out[k] = 0;
    if (k >= 4 && !strcmp(out + k - 3, "III")) { out[k - 3] = '3'; out[k - 2] = 0; }
    else if (k >= 3 && !strcmp(out + k - 2, "II")) { out[k - 2] = '2'; out[k - 1] = 0; }
}

int lc_body_full_frame(const char *make, const char *model)
{
    char key[64];
    const char *m = model;
    if (!make || !model) return 0;
    if (!strncasecmp(m, "NIKON ", 6)) m += 6;
    body_key(m, key, sizeof key);
    if (!strncasecmp(make, "NIKON", 5)) {
        /* Nikon Z bodies with an FX (36 x 24 mm) sensor. */
        static const char *const fx[] = {"Z5", "Z52", "Z6", "Z62", "Z63", "Z7", "Z72", "Z8", "Z9", "ZF", 0};
        for (int i = 0; fx[i]; ++i) if (!strcmp(key, fx[i])) return 1;
        return 0;
    }
    if (!strncasecmp(make, "SONY", 4)) {
        /* Sony full-frame E-mount bodies: ILCE-7*, ILCE-9*, ILCE-1* (APS-C bodies are ILCE-5xxx/6xxx). */
        return !strncmp(key, "ILCE7", 5) || !strncmp(key, "ILCE9", 5) || !strcmp(key, "ILCE1") ||
               !strncmp(key, "ILCE1M", 6);
    }
    return 0;
}

void lc_raw_free(lc_raw *r)
{
    if (!r) return;
    free(r->raw);
    r->raw = 0;
}

static int load_z7ii(const char *path, lc_raw *r, char *err, size_t err_len)
{
    nef_meta m;
    uint16_t *raw = nef_load_full(path, &m, err, err_len);
    if (!raw) return -1;
    if (strcmp(m.model, NEF_Z7II_MODEL) || m.info.width != NEF_Z7II_WIDTH || m.info.height != NEF_Z7II_HEIGHT ||
        m.info.left != NEF_Z7II_LEFT || m.info.top != NEF_Z7II_TOP) {
        rerr(err, err_len, "%s: not a full-frame Nikon Z 7II NEF (model '%s', %ux%u at %u,%u)", path, m.model,
             m.info.width, m.info.height, m.info.left, m.info.top);
        free(raw);
        return -1;
    }
    r->raw = raw;
    r->info = m.info;
    snprintf(r->make, sizeof r->make, "%s", m.make);
    snprintf(r->model, sizeof r->model, "%s", m.model);
    snprintf(r->lens_model, sizeof r->lens_model, "%s", m.lens_model);
    r->fnumber = m.fnumber.d ? (double)m.fnumber.n / m.fnumber.d : 0.0;
    r->focal = m.focal_length.d ? (double)m.focal_length.n / m.focal_length.d : 0.0;
    r->focal35 = r->focal;
    r->z7ii = 1;
    r->decoder = "nef_io";
    return 0;
}

#ifdef Z7PS_HAVE_LIBRAW
static int load_libraw(const char *path, lc_raw *r, char *err, size_t err_len)
{
    libraw_data_t *lr = libraw_init(0);
    if (!lr) { rerr(err, err_len, "libraw_init failed"); return -1; }
    int rc = libraw_open_file(lr, path);
    if (rc != LIBRAW_SUCCESS) {
        rerr(err, err_len, "%s: %s", path, libraw_strerror(rc));
        libraw_close(lr);
        return -1;
    }
    snprintf(r->make, sizeof r->make, "%s", lr->idata.normalized_make[0] ? lr->idata.normalized_make : lr->idata.make);
    snprintf(r->model, sizeof r->model, "%s", lr->idata.normalized_model[0] ? lr->idata.normalized_model : lr->idata.model);
    snprintf(r->lens_model, sizeof r->lens_model, "%s", lr->lens.Lens[0] ? lr->lens.Lens : lr->lens.makernotes.Lens);
    r->fnumber = lr->other.aperture;
    r->focal = lr->other.focal_len;
    r->focal35 = lr->lens.FocalLengthIn35mmFormat ? lr->lens.FocalLengthIn35mmFormat
                                                    : lr->lens.makernotes.FocalLengthIn35mmFormat;
    if (!lc_body_full_frame(r->make, r->model)) {
        rerr(err, err_len, "%s: %s %s is not a supported full-frame body (lenscal reads Nikon Z FX NEFs and "
             "Sony ILCE-7/9/1 ARWs besides the Z 7II)", path, r->make, r->model);
        libraw_close(lr);
        return -1;
    }
    if (r->focal > 0 && r->focal35 > 0 && fabs(r->focal35 / r->focal - 1.0) > 0.05) {
        rerr(err, err_len, "%s: Exif FocalLengthIn35mmFormat %.0f mm at %.1f mm: the frame is cropped (DX/APS-C "
             "crop mode); lenscal needs the full 36 x 24 mm frame", path, r->focal35, r->focal);
        libraw_close(lr);
        return -1;
    }
    rc = libraw_unpack(lr);
    if (rc != LIBRAW_SUCCESS || !lr->rawdata.raw_image || lr->idata.filters == 0 || lr->idata.colors != 3) {
        rerr(err, err_len, "%s: no Bayer raw data (%s)", path, rc != LIBRAW_SUCCESS ? libraw_strerror(rc) : "not a Bayer file");
        libraw_close(lr);
        return -1;
    }
    unsigned vw = lr->sizes.width, vh = lr->sizes.height, lm = lr->sizes.left_margin, tm = lr->sizes.top_margin;
    unsigned rw = lr->sizes.raw_width, rh = lr->sizes.raw_height, pitch = lr->sizes.raw_pitch / 2u;
    double aspect = (double)vw / vh;
    if (fabs(aspect - 1.5) > 0.015 || vw < 3000) {
        rerr(err, err_len, "%s: %ux%u is not a full 3:2 frame", path, vw, vh);
        libraw_close(lr);
        return -1;
    }
    /* Move the origin to a red site so the frame starts with an RGGB quad. */
    int ox = -1, oy = -1;
    for (int j = 0; j < 2 && ox < 0; ++j)
        for (int i = 0; i < 2 && ox < 0; ++i)
            if (libraw_COLOR(lr, j, i) == 0 && libraw_COLOR(lr, j, i + 1) % 2 == 1 &&
                libraw_COLOR(lr, j + 1, i) % 2 == 1 && libraw_COLOR(lr, j + 1, i + 1) == 2) { ox = i; oy = j; }
    if (ox < 0) {
        rerr(err, err_len, "%s: CFA is not an RGGB-type Bayer pattern", path);
        libraw_close(lr);
        return -1;
    }
    r->raw = malloc((size_t)rw * rh * sizeof(uint16_t));
    if (!r->raw) { rerr(err, err_len, "out of memory"); libraw_close(lr); return -1; }
    for (unsigned y = 0; y < rh; ++y)
        memcpy(r->raw + (size_t)y * rw, lr->rawdata.raw_image + (size_t)y * pitch, rw * sizeof(uint16_t));
    memset(&r->info, 0, sizeof r->info);
    r->info.raw_width = rw;
    r->info.raw_height = rh;
    r->info.left = lm + (unsigned)ox;
    r->info.top = tm + (unsigned)oy;
    r->info.width = (vw - (unsigned)ox) & ~1u;
    r->info.height = (vh - (unsigned)oy) & ~1u;
    /* Odd margins would put a red site at an odd offset; lc_frame_from_raw needs even ones,
     * so shift the buffer instead of the origin. */
    if ((r->info.left | r->info.top) & 1u) {
        unsigned sx = r->info.left & 1u, sy = r->info.top & 1u;
        for (unsigned y = 0; y + sy < rh; ++y)
            memmove(r->raw + (size_t)y * rw, r->raw + (size_t)(y + sy) * rw + sx, (rw - sx) * sizeof(uint16_t));
        r->info.left -= sx;
        r->info.top -= sy;
    }
    for (int k = 0; k < 4; ++k) {
        int c = libraw_COLOR(lr, oy + k / 2, ox + k % 2);   /* 0 R, 1 G, 2 B, 3 G2 */
        double b = (double)lr->color.black + lr->color.cblack[c & 3];
        r->info.black[k] = (uint16_t)(b + 0.5);
    }
    r->info.white = (uint16_t)(lr->color.maximum > 65535 ? 65535 : lr->color.maximum);
    r->info.iso = (uint32_t)(lr->other.iso_speed + 0.5f);
    r->z7ii = 0;
    r->decoder = "LibRaw";
    libraw_close(lr);
    return 0;
}
#endif

int lc_raw_load(const char *path, lc_raw *r, char *err, size_t err_len)
{
    memset(r, 0, sizeof *r);
    char e1[512] = "";
    nef_meta m;
    if (!nef_read_meta(path, &m, e1, sizeof e1) && !strcmp(m.model, NEF_Z7II_MODEL))
        return load_z7ii(path, r, err, err_len);
#ifdef Z7PS_HAVE_LIBRAW
    return load_libraw(path, r, err, err_len);
#else
    rerr(err, err_len, "%s: %s; other bodies than the Z 7II need a build with LibRaw", path,
         e1[0] ? e1 : "not a Nikon Z 7II NEF");
    return -1;
#endif
}

/* ------------------------------------------------------------------ PGM input */

int lc_frame_from_pgm(const char *path, lc_frame *f, char *err, size_t err_len)
{
    memset(f, 0, sizeof *f);
    FILE *in = fopen(path, "rb");
    if (!in) { rerr(err, err_len, "%s: cannot open", path); return -1; }
    char magic[3] = {0};
    unsigned w = 0, h = 0, maxv = 0;
    int ok = fscanf(in, "%2s", magic) == 1 && !strcmp(magic, "P5");
    /* header fields, '#' comments allowed between them */
    unsigned *fld[3] = {&w, &h, &maxv};
    for (int i = 0; ok && i < 3; ++i) {
        int c;
        while ((c = fgetc(in)) != EOF && (isspace(c) || c == '#'))
            if (c == '#') while ((c = fgetc(in)) != EOF && c != '\n') {}
        if (c == EOF) { ok = 0; break; }
        ungetc(c, in);
        ok = fscanf(in, "%u", fld[i]) == 1;
    }
    if (ok) ok = fgetc(in) != EOF;   /* single whitespace before the data */
    /* 65536 x 65536 at most, as nef_io.c: keeps w * h * sizeof(float) far from size_t wrap */
    if (!ok || w < 64 || h < 64 || w > 65536 || h > 65536 || maxv == 0 || maxv > 65535) {
        fclose(in);
        rerr(err, err_len, "%s: not a binary PGM (P5)", path);
        return -1;
    }
    f->w = w & ~1u;
    f->h = h & ~1u;
    f->pw = f->w / 2;
    f->ph = f->h / 2;
    f->white = maxv;
    f->gfull = malloc((size_t)f->w * f->h * sizeof(float));
    f->p[LC_G] = malloc((size_t)f->pw * f->ph * sizeof(float));
    unsigned bpp = maxv > 255 ? 2 : 1;
    unsigned char *row = malloc((size_t)w * bpp);
    if (!f->gfull || !f->p[LC_G] || !row) {
        free(row);
        fclose(in);
        lc_frame_free(f);
        rerr(err, err_len, "out of memory");
        return -1;
    }
    for (unsigned y = 0; y < h; ++y) {
        if (fread(row, bpp, w, in) != w) {
            free(row);
            fclose(in);
            lc_frame_free(f);
            rerr(err, err_len, "%s: truncated", path);
            return -1;
        }
        if (y >= f->h) continue;
        for (unsigned x = 0; x < f->w; ++x)
            f->gfull[(size_t)y * f->w + x] = bpp == 2 ? (float)(row[2 * x] << 8 | row[2 * x + 1]) : (float)row[x];
    }
    free(row);
    fclose(in);
    for (uint32_t i = 0; i < f->ph; ++i)
        for (uint32_t j = 0; j < f->pw; ++j) {
            const float *a = f->gfull + (size_t)(2 * i) * f->w + 2 * j, *b = a + f->w;
            f->p[LC_G][(size_t)i * f->pw + j] = 0.25f * (a[0] + a[1] + b[0] + b[1]);
        }
    return 0;
}
