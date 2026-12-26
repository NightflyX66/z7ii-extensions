/* SPDX-License-Identifier: MIT */
/*
 * lenscal.c: Lensfun calibration (vignetting pa, TCA linear/poly3, distortion ptlens) from
 * raw files (Nikon Z 7II NEFs; other full-frame bodies through lenscal_raw.c). See lenscal.h for the coordinate conventions and models, and
 * docs/advanced-pixel-shift/LENS_CALIBRATION.md for the shooting guide.
 */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "lenscal.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void lc_err(char *err, size_t n, const char *fmt, ...)
{
    if (!err || !n) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

/* Solve the n x n normal-equation system a x = b in place (Gaussian elimination with partial
 * pivoting; a is symmetric positive semi-definite, b is overwritten). Returns 0 on success,
 * -1 when the system is singular or too ill-conditioned for double precision.
 *
 * The singularity test is relative (PRIOR_ART.md F15): a pivot p from original row i in column
 * j fails when |p| <= LC_PIVOT_REL * n * sqrt(a_ii a_jj) of the input matrix. That bound does
 * not change when the unknowns are rescaled (p scales like sqrt(a_ii a_jj)), so a badly scaled
 * but well-posed fit still passes, while a near-singular one (nearly collinear basis
 * functions) fails instead of returning a meaningless solution. The elimination itself is
 * unchanged. LC_PIVOT_REL = 1e-13: about a thousand times the double rounding level, and
 * about 10^9 times below the smallest relative pivot of the lenscal fits in test_lenscal
 * (8.8e-5). */
#define LC_PIVOT_REL 1e-13
static int lc_solve_impl(int n, double *a, double *b, double *x, double *min_rel)
{
    if (n < 1) return -1;
    double *d0 = malloc((size_t)n * sizeof *d0);
    int *row = malloc((size_t)n * sizeof *row), rc = -1;
    if (!d0 || !row) goto out;
    for (int i = 0; i < n; ++i) {
        d0[i] = fabs(a[i * n + i]);
        row[i] = i;
        if (!(d0[i] > 0) || !isfinite(d0[i])) goto out;
    }
    double worst = INFINITY;
    for (int col = 0; col < n; ++col) {
        int piv = col;
        for (int r = col + 1; r < n; ++r)
            if (fabs(a[r * n + col]) > fabs(a[piv * n + col])) piv = r;
        double rel = fabs(a[piv * n + col]) / sqrt(d0[row[piv]] * d0[col]);
        if (rel < worst) worst = rel;
        if (!(rel > LC_PIVOT_REL * n)) goto out;
        if (piv != col) {
            for (int k = 0; k < n; ++k) { double t = a[col * n + k]; a[col * n + k] = a[piv * n + k]; a[piv * n + k] = t; }
            double t = b[col]; b[col] = b[piv]; b[piv] = t;
            int ti = row[col]; row[col] = row[piv]; row[piv] = ti;
        }
        for (int r = col + 1; r < n; ++r) {
            double f = a[r * n + col] / a[col * n + col];
            for (int k = col; k < n; ++k) a[r * n + k] -= f * a[col * n + k];
            b[r] -= f * b[col];
        }
    }
    for (int r = n - 1; r >= 0; --r) {
        double acc = b[r];
        for (int k = r + 1; k < n; ++k) acc -= a[r * n + k] * x[k];
        x[r] = acc / a[r * n + r];
    }
    if (min_rel) *min_rel = worst;
    rc = 0;
out:
    free(d0);
    free(row);
    return rc;
}

static int lc_solve(int n, double *a, double *b, double *x) { return lc_solve_impl(n, a, b, x, 0); }

int lc_solve_normal(int n, double *a, double *b, double *x, double *min_rel_pivot)
{
    return lc_solve_impl(n, a, b, x, min_rel_pivot);
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* Median of |v| (v is not modified). */
static double median_abs(const double *v, size_t n)
{
    if (!n) return 0;
    double *t = malloc(n * sizeof *t);
    if (!t) return 0;
    for (size_t i = 0; i < n; ++i) t[i] = fabs(v[i]);
    qsort(t, n, sizeof *t, cmp_double);
    double m = (n & 1) ? t[n / 2] : 0.5 * (t[n / 2 - 1] + t[n / 2]);
    free(t);
    return m;
}

static double huber(double e, double k)
{
    double a = fabs(e);
    return a <= k ? 1.0 : k / a;
}

/* ------------------------------------------------------------------ frame */

int lc_frame_from_raw(const uint16_t *raw, const ps_frame_info *fi, lc_frame *f, char *err, size_t err_len)
{
    memset(f, 0, sizeof *f);
    if (!raw || !fi || fi->width < 64 || fi->height < 64 || (fi->left | fi->top) & 1u ||
        fi->left + fi->width > fi->raw_width || fi->top + fi->height > fi->raw_height) {
        lc_err(err, err_len, "bad frame geometry");
        return -1;
    }
    f->w = fi->width & ~1u;
    f->h = fi->height & ~1u;
    f->pw = f->w / 2;
    f->ph = f->h / 2;
    double black[4] = {fi->black[0], fi->black[1], fi->black[2], fi->black[3]};
    f->white = (double)fi->white - black[1];
    size_t n = (size_t)f->pw * f->ph;
    for (int c = 0; c < 3; ++c) {
        f->p[c] = malloc(n * sizeof(float));
        if (!f->p[c]) { lc_frame_free(f); lc_err(err, err_len, "out of memory"); return -1; }
    }
    for (uint32_t i = 0; i < f->ph; ++i) {
        const uint16_t *r0 = raw + (size_t)(fi->top + 2u * i) * fi->raw_width + fi->left;
        const uint16_t *r1 = r0 + fi->raw_width;
        for (uint32_t j = 0; j < f->pw; ++j) {
            uint16_t s[4] = {r0[2 * j], r0[2 * j + 1], r1[2 * j], r1[2 * j + 1]};   /* R G1 G2 B */
            for (int k = 0; k < 4; ++k) if (s[k] >= fi->white) f->clipped++;
            size_t o = (size_t)i * f->pw + j;
            f->p[LC_R][o] = (float)(s[0] - black[0]);
            f->p[LC_G][o] = (float)(0.5 * ((s[1] - black[1]) + (s[2] - black[2])));
            f->p[LC_B][o] = (float)(s[3] - black[3]);
        }
    }
    return 0;
}

void lc_frame_free(lc_frame *f)
{
    if (!f) return;
    for (int c = 0; c < 3; ++c) { free(f->p[c]); f->p[c] = 0; }
    free(f->gfull);
    f->gfull = 0;
}

int lc_frame_add_green(lc_frame *f, const uint16_t *raw, const ps_frame_info *fi, char *err, size_t err_len)
{
    free(f->gfull);
    f->gfull = malloc((size_t)f->w * f->h * sizeof(float));
    if (!f->gfull) { lc_err(err, err_len, "out of memory"); return -1; }
    double black = fi->black[1];
    for (uint32_t y = 0; y < f->h; ++y) {
        const uint16_t *row = raw + (size_t)(fi->top + y) * fi->raw_width + fi->left;
        float *o = f->gfull + (size_t)y * f->w;
        for (uint32_t x = 0; x < f->w; ++x) {
            if (((x ^ y) & 1u) == 1u) { o[x] = (float)(row[x] - black); continue; }   /* G site */
            double acc = 0;
            int n = 0;
            if (x > 0) { acc += row[x - 1]; ++n; }
            if (x + 1 < f->w) { acc += row[x + 1]; ++n; }
            if (y > 0) { acc += row[(long)x - (long)fi->raw_width]; ++n; }
            if (y + 1 < f->h) { acc += row[x + fi->raw_width]; ++n; }
            o[x] = (float)(acc / n - black);
        }
    }
    return 0;
}

static double keys(double t);

/* Keys cubic interpolation of the full-resolution green at active pixel (x, y). */
static double green_full_at(const lc_frame *f, double x, double y)
{
    double fx = floor(x), fy = floor(y);
    int ix = (int)fx, iy = (int)fy;
    double tx = x - fx, ty = y - fy;
    double wx[4] = {keys(tx + 1), keys(tx), keys(1 - tx), keys(2 - tx)};
    double wy[4] = {keys(ty + 1), keys(ty), keys(1 - ty), keys(2 - ty)};
    double acc = 0;
    for (int b = 0; b < 4; ++b) {
        int yy = iy - 1 + b;
        if (yy < 0) yy = 0;
        if (yy >= (int)f->h) yy = (int)f->h - 1;
        const float *row = f->gfull + (size_t)yy * f->w;
        double racc = 0;
        for (int a = 0; a < 4; ++a) {
            int xx = ix - 1 + a;
            if (xx < 0) xx = 0;
            if (xx >= (int)f->w) xx = (int)f->w - 1;
            racc += wx[a] * row[xx];
        }
        acc += wy[b] * racc;
    }
    return acc;
}

/* Raw-pixel offset of plane sample (0, 0) inside the RGGB quad. */
static double plane_offset(int plane)
{
    return plane == LC_R ? 0.0 : plane == LC_G ? 0.5 : 1.0;
}

static double keys(double t)
{
    t = fabs(t);
    if (t < 1.0) return (1.5 * t - 2.5) * t * t + 1.0;
    if (t < 2.0) return ((-0.5 * t + 2.5) * t - 4.0) * t + 2.0;
    return 0.0;
}

/* Keys cubic interpolation of a plane at active-area pixel (x, y). */
static double plane_at(const lc_frame *f, int plane, double x, double y)
{
    double off = plane_offset(plane);
    double u = (x - off) * 0.5, v = (y - off) * 0.5;
    double fu = floor(u), fv = floor(v);
    int iu = (int)fu, iv = (int)fv;
    double tu = u - fu, tv = v - fv;
    double wu[4] = {keys(tu + 1), keys(tu), keys(1 - tu), keys(2 - tu)};
    double wv[4] = {keys(tv + 1), keys(tv), keys(1 - tv), keys(2 - tv)};
    const float *p = f->p[plane];
    double acc = 0;
    for (int b = 0; b < 4; ++b) {
        int yy = iv - 1 + b;
        if (yy < 0) yy = 0;
        if (yy >= (int)f->ph) yy = (int)f->ph - 1;
        const float *row = p + (size_t)yy * f->pw;
        double racc = 0;
        for (int a = 0; a < 4; ++a) {
            int xx = iu - 1 + a;
            if (xx < 0) xx = 0;
            if (xx >= (int)f->pw) xx = (int)f->pw - 1;
            racc += wu[a] * row[xx];
        }
        acc += wv[b] * racc;
    }
    return acc;
}

static double hugin_px(uint32_t w, uint32_t h) { return hypot((double)w, (double)h) / sqrt(13.0); }
static double corner_px(uint32_t w, uint32_t h) { return hypot((double)w, (double)h) * 0.5; }

/* ------------------------------------------------------------------ vignetting */

void lc_vig_blocks_free(lc_vig_blocks *b)
{
    if (!b) return;
    free(b->X); free(b->Y); free(b->S); free(b->I); free(b->frame);
    memset(b, 0, sizeof *b);
}

static int vig_push(lc_vig_blocks *b, double X, double Y, double S, double I, uint32_t frame)
{
    if (b->n == b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        double *nx = realloc(b->X, cap * sizeof *nx);
        if (!nx) return -1;
        b->X = nx;
        double *ny = realloc(b->Y, cap * sizeof *ny);
        if (!ny) return -1;
        b->Y = ny;
        double *ns = realloc(b->S, cap * sizeof *ns);
        if (!ns) return -1;
        b->S = ns;
        double *ni = realloc(b->I, cap * sizeof *ni);
        if (!ni) return -1;
        b->I = ni;
        uint32_t *nf = realloc(b->frame, cap * sizeof *nf);
        if (!nf) return -1;
        b->frame = nf;
        b->cap = cap;
    }
    b->X[b->n] = X; b->Y[b->n] = Y; b->S[b->n] = S; b->I[b->n] = I; b->frame[b->n] = frame;
    b->n++;
    return 0;
}

int lc_vig_add_frame(lc_vig_blocks *b, const lc_frame *f, int plane, uint32_t block, int mode,
                     double smooth_tol, char *err, size_t err_len)
{
    if (!block) block = 16;
    if (smooth_tol <= 0) smooth_tol = 0.005;
    uint32_t nbx = f->pw / block, nby = f->ph / block;
    size_t nb = (size_t)nbx * nby;
    if (nb < 64) { lc_err(err, err_len, "frame too small for %u-pixel blocks", block); return -1; }
    double *M = malloc(nb * sizeof *M);
    if (!M) { lc_err(err, err_len, "out of memory"); return -1; }
    double cx = (f->w - 1) * 0.5, cy = (f->h - 1) * 0.5, hd = corner_px(f->w, f->h);
    double off = plane_offset(plane);
    for (uint32_t by = 0; by < nby; ++by)
        for (uint32_t bx = 0; bx < nbx; ++bx) {
            double sum = 0, mx = 0;
            for (uint32_t i = 0; i < block; ++i) {
                const float *row = f->p[plane] + (size_t)(by * block + i) * f->pw + bx * block;
                for (uint32_t j = 0; j < block; ++j) { sum += row[j]; if (row[j] > mx) mx = row[j]; }
            }
            double mean = sum / ((double)block * block);
            M[(size_t)by * nbx + bx] = (mx >= 0.98 * f->white || mean <= 0.0) ? -1.0 : mean;   /* -1: unusable */
        }
    size_t before = b->n;
    int rc = 0;
    for (uint32_t by = 0; by < nby && !rc; ++by)
        for (uint32_t bx = 0; bx < nbx; ++bx) {
            double m = M[(size_t)by * nbx + bx];
            b->measured++;
            if (m <= 0) continue;
            if (mode == LC_VIG_SMOOTH) {
                if (bx == 0 || by == 0 || bx + 1 >= nbx || by + 1 >= nby) continue;
                double acc = 0;
                int ok = 1;
                for (int dy = -1; dy <= 1 && ok; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (!dx && !dy) continue;
                        double v = M[(size_t)(by + dy) * nbx + bx + dx];
                        if (v <= 0) { ok = 0; break; }
                        acc += log(v);
                    }
                if (!ok || fabs(log(m) - acc / 8.0) > smooth_tol) continue;
            }
            double x = 2.0 * (bx * block + (block - 1) * 0.5) + off - cx;
            double y = 2.0 * (by * block + (block - 1) * 0.5) + off - cy;
            if (vig_push(b, x / hd, y / hd, (x * x + y * y) / (hd * hd), m, b->frames)) {
                lc_err(err, err_len, "out of memory");
                rc = -1;
                break;
            }
        }
    free(M);
    if (rc) return rc;
    if (b->n - before < 64) {
        lc_err(err, err_len, "only %zu usable blocks (clipped, black or textured frame?)", b->n - before);
        b->n = before;
        return -1;
    }
    b->frames++;
    return 0;
}

/* Model terms of the illumination field of a block, without the constant 1. */
static int vig_illum_terms(int illum, double X, double Y, double *t)
{
    t[0] = X; t[1] = Y;
    if (illum < 2) return 2;
    t[2] = X * Y; t[3] = X * X - Y * Y;
    return 4;
}

int lc_fit_vignetting_blocks(const lc_vig_blocks *b, int illum, lc_vignetting *out,
                             char *err, size_t err_len)
{
    memset(out, 0, sizeof *out);
    if (illum < 1) illum = 1;
    if (illum > 2) illum = 2;
    const int nt = illum < 2 ? 2 : 4, per = 1 + nt;   /* per frame: level + illumination terms */
    const uint32_t F = b->frames;
    const int np = 3 + (int)F * per;
    size_t n = b->n;
    out->blocks = b->measured;
    if (!F || n < 64) { lc_err(err, err_len, "only %zu usable blocks", n); return -1; }
    double *p = calloc((size_t)np, sizeof *p), *A = malloc((size_t)np * np * sizeof *A),
           *g = malloc((size_t)np * sizeof *g), *d = malloc((size_t)np * sizeof *d),
           *E = malloc(n * sizeof *E), *W = malloc(n * sizeof *W);
    int rc = -1;
    if (!p || !A || !g || !d || !E || !W) { lc_err(err, err_len, "out of memory"); goto done; }
    for (size_t i = 0; i < n; ++i) W[i] = 1.0;

    /* Start: per frame, linear least squares of I = c0 + c1 s + c2 s^2 + c3 s^3 + c4 X + c5 Y;
     * k from the frame with the most blocks. */
    {
        size_t best_n = 0;
        for (uint32_t fr = 0; fr < F; ++fr) {
            double M6[36] = {0}, r6[6] = {0}, x[6];
            size_t cnt = 0;
            for (size_t i = 0; i < n; ++i) {
                if (b->frame[i] != fr) continue;
                double s = b->S[i], bas[6] = {1, s, s * s, s * s * s, b->X[i], b->Y[i]};
                for (int r = 0; r < 6; ++r) {
                    r6[r] += bas[r] * b->I[i];
                    for (int c = 0; c < 6; ++c) M6[r * 6 + c] += bas[r] * bas[c];
                }
                ++cnt;
            }
            if (cnt < 16 || lc_solve(6, M6, r6, x) || x[0] <= 0) { lc_err(err, err_len, "vignetting start fit failed"); goto done; }
            double *q = p + 3 + fr * per;
            q[0] = x[0]; q[1] = x[4] / x[0]; q[2] = x[5] / x[0];
            if (cnt > best_n) { best_n = cnt; p[0] = x[1] / x[0]; p[1] = x[2] / x[0]; p[2] = x[3] / x[0]; }
        }
    }
    /* Gauss-Newton on relative residuals with Huber weights. */
    double sigma = 1.0;
    for (int it = 0; it < 60; ++it) {
        for (size_t i = 0; i < n; ++i) {
            const double *q = p + 3 + b->frame[i] * per;
            double s = b->S[i], V = 1 + s * (p[0] + s * (p[1] + s * p[2])), t[4];
            vig_illum_terms(illum, b->X[i], b->Y[i], t);
            double G = 1;
            for (int k = 0; k < nt; ++k) G += q[1 + k] * t[k];
            double m = q[0] * V * G;
            E[i] = m > 0 ? (b->I[i] - m) / m : 1.0;
        }
        sigma = 1.4826 * median_abs(E, n);
        if (sigma < 1e-9) sigma = 1e-9;
        memset(A, 0, (size_t)np * np * sizeof *A);
        memset(g, 0, (size_t)np * sizeof *g);
        for (size_t i = 0; i < n; ++i) {
            uint32_t fr = b->frame[i];
            const double *q = p + 3 + fr * per;
            double s = b->S[i], V = 1 + s * (p[0] + s * (p[1] + s * p[2])), t[4];
            vig_illum_terms(illum, b->X[i], b->Y[i], t);
            double G = 1;
            for (int k = 0; k < nt; ++k) G += q[1 + k] * t[k];
            if (q[0] * V * G <= 0) continue;
            W[i] = huber(E[i] / sigma, 1.345);
            /* d ln m / d p (relative residual): k_j -> s^(j+1) / V, level -> 1 / L, terms -> t / G */
            int idx[8];
            double J[8];
            int nj = 0;
            idx[nj] = 0; J[nj++] = s / V;
            idx[nj] = 1; J[nj++] = s * s / V;
            idx[nj] = 2; J[nj++] = s * s * s / V;
            idx[nj] = 3 + (int)fr * per; J[nj++] = 1.0 / q[0];
            for (int k = 0; k < nt; ++k) { idx[nj] = 3 + (int)fr * per + 1 + k; J[nj++] = t[k] / G; }
            for (int r = 0; r < nj; ++r) {
                g[idx[r]] += W[i] * J[r] * E[i];
                for (int c = 0; c < nj; ++c) A[idx[r] * np + idx[c]] += W[i] * J[r] * J[c];
            }
        }
        double *Ac = malloc((size_t)np * np * sizeof *Ac), *gc = malloc((size_t)np * sizeof *gc);
        if (!Ac || !gc) { free(Ac); free(gc); lc_err(err, err_len, "out of memory"); goto done; }
        memcpy(Ac, A, (size_t)np * np * sizeof *A);
        memcpy(gc, g, (size_t)np * sizeof *g);
        int bad = lc_solve(np, Ac, gc, d);
        free(Ac); free(gc);
        if (bad) { lc_err(err, err_len, "vignetting fit singular"); goto done; }
        double step = 0;
        for (int k = 0; k < np; ++k) { p[k] += d[k]; step += fabs(d[k]); }
        if (step < 1e-12) break;
    }
    {
        double ss = 0, ws = 0;
        uint32_t used = 0;
        for (size_t i = 0; i < n; ++i) {
            ss += W[i] * E[i] * E[i];
            ws += W[i];
            if (fabs(E[i]) <= 3.0 * sigma + 1e-12) ++used;
        }
        out->k[0] = p[0]; out->k[1] = p[1]; out->k[2] = p[2];
        out->level = p[3]; out->gx = p[4]; out->gy = p[5];
        out->rms_rel = ws > 0 ? sqrt(ss / ws) : 0;
        out->used = used;
        double V1 = 1 + p[0] + p[1] + p[2];
        if (!(V1 > 0)) { lc_err(err, err_len, "vignetting fit gives a non-positive corner value"); goto done; }
        out->corner_ev = -log2(V1);
        /* formal error: var(corner_ev) = gr' (J'WJ)^-1 gr sigma_e^2, gr = d corner_ev / d k */
        double gr = -1.0 / (V1 * log(2.0));
        memset(d, 0, (size_t)np * sizeof *d);
        double *rhs = calloc((size_t)np, sizeof *rhs), *Ac = malloc((size_t)np * np * sizeof *Ac);
        if (rhs && Ac) {
            rhs[0] = rhs[1] = rhs[2] = gr;
            memcpy(Ac, A, (size_t)np * np * sizeof *A);
            if (!lc_solve(np, Ac, rhs, d)) {
                double v = gr * (d[0] + d[1] + d[2]);
                double s2 = ws > 0 ? ss / ws : 0;
                out->corner_ev_sigma = v > 0 ? sqrt(v * s2) : 0;
            }
        }
        free(rhs); free(Ac);
    }
    rc = 0;
done:
    free(p); free(A); free(g); free(d); free(E); free(W);
    return rc;
}

int lc_fit_vignetting(const lc_frame *f, int plane, uint32_t block, lc_vignetting *out,
                      char *err, size_t err_len)
{
    lc_vig_blocks b;
    memset(&b, 0, sizeof b);
    memset(out, 0, sizeof *out);
    int rc = lc_vig_add_frame(&b, f, plane, block, LC_VIG_FLAT, 0, err, err_len);
    if (!rc) rc = lc_fit_vignetting_blocks(&b, 1, out, err, err_len);
    lc_vig_blocks_free(&b);
    return rc;
}

/* ------------------------------------------------------------------ TCA */

typedef struct tca_tile { double r, delta, info; } tca_tile;

/* Radial shift delta (px) of `plane` against G in one tile: plane(q) ~ alpha G(q - delta u) + beta. */
static int tca_tile_shift(const lc_frame *f, int plane, uint32_t tx, uint32_t ty, uint32_t tile,
                          double cx, double cy, double ux, double uy, double *delta, double *info)
{
    uint32_t n = tile * tile;
    double off = plane_offset(plane);
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    float *Pv = malloc(n * sizeof(float));
    double *qx = malloc(n * sizeof(double)), *qy = malloc(n * sizeof(double));
    if (!Pv || !qx || !qy) { free(Pv); free(qx); free(qy); return -1; }
    uint32_t k = 0;
    for (uint32_t i = 0; i < tile; ++i)
        for (uint32_t j = 0; j < tile; ++j, ++k) {
            Pv[k] = f->p[plane][(size_t)(ty + i) * f->pw + tx + j];
            qx[k] = 2.0 * (tx + j) + off;
            qy[k] = 2.0 * (ty + i) + off;
            double g = plane_at(f, LC_G, qx[k], qy[k]);
            sx += g; sy += Pv[k]; sxx += g * g; syy += (double)Pv[k] * Pv[k]; sxy += g * Pv[k];
        }
    (void)cx; (void)cy;
    double mg = sx / n, mp = sy / n;
    double vg = sxx / n - mg * mg, vp = syy / n - mp * mp, cv = sxy / n - mg * mp;
    int rc = -1;
    if (vg <= 0 || vp <= 0 || sqrt(vg) < 0.01 * f->white) goto out;
    if (cv / sqrt(vg * vp) < 0.8) goto out;
    double alpha = cv / vg, beta = mp - alpha * mg, d = 0;
    const double h = 0.25;
    double res2 = 0, dg2 = 0;
    for (int it = 0; it < 12; ++it) {
        double A[9] = {0}, b[3] = {0};
        res2 = 0; dg2 = 0;
        for (k = 0; k < n; ++k) {
            double x = qx[k] - d * ux, y = qy[k] - d * uy;
            double g = plane_at(f, LC_G, x, y);
            double dg = (plane_at(f, LC_G, x - h * ux, y - h * uy) - plane_at(f, LC_G, x + h * ux, y + h * uy)) / (2 * h);
            double e = Pv[k] - (alpha * g + beta);
            double J[3] = {g, 1.0, alpha * dg};
            for (int r = 0; r < 3; ++r) {
                b[r] += J[r] * e;
                for (int c = 0; c < 3; ++c) A[r * 3 + c] += J[r] * J[c];
            }
            res2 += e * e;
            dg2 += alpha * alpha * dg * dg;
        }
        double s[3];
        if (lc_solve(3, A, b, s)) goto out;
        alpha += s[0]; beta += s[1]; d += s[2];
        if (fabs(d) > 4.0) goto out;
        if (fabs(s[2]) < 1e-7) break;
    }
    double sigma2 = res2 / (n > 3 ? n - 3 : 1);
    if (sigma2 <= 0) sigma2 = 1e-12;
    *delta = d;
    *info = dg2 / sigma2;
    rc = 0;
out:
    free(Pv); free(qx); free(qy);
    return rc;
}

/* Weighted robust fit of rho_R = v rho_G + c rho_G^2 + b rho_G^3 (terms = 1: linear). */
static void tca_fit(const tca_tile *t, uint32_t n, double hs, int terms, double coef[3], double *rms_px)
{
    double *e = malloc((n ? n : 1) * sizeof *e), *w = malloc((n ? n : 1) * sizeof *w);
    coef[0] = 1; coef[1] = coef[2] = 0;
    if (!e || !w) { free(e); free(w); *rms_px = 0; return; }
    for (uint32_t i = 0; i < n; ++i) w[i] = 1;
    for (int it = 0; it < 15; ++it) {
        double A[9] = {0}, b[3] = {0};
        for (uint32_t i = 0; i < n; ++i) {
            double rg = (t[i].r - t[i].delta) / hs, rr = t[i].r / hs;
            double bas[3] = {rg, rg * rg, rg * rg * rg};
            double wi = w[i] * t[i].info;
            for (int r = 0; r < terms; ++r) {
                b[r] += wi * bas[r] * rr;
                for (int c = 0; c < terms; ++c) A[r * terms + c] += wi * bas[r] * bas[c];
            }
        }
        double x[3] = {1, 0, 0};
        if (lc_solve(terms, A, b, x)) break;
        for (int k = 0; k < 3; ++k) coef[k] = k < terms ? x[k] : 0;
        for (uint32_t i = 0; i < n; ++i) {
            double rg = (t[i].r - t[i].delta) / hs, rr = t[i].r / hs;
            double model = rg * (coef[0] + rg * (coef[1] + rg * coef[2]));
            e[i] = (rr - model) * hs * sqrt(t[i].info);          /* standardised */
        }
        double sigma = 1.4826 * median_abs(e, n);
        if (sigma < 1e-12) sigma = 1e-12;
        for (uint32_t i = 0; i < n; ++i) w[i] = huber(e[i] / sigma, 1.345);
    }
    double ss = 0, ws = 0;
    for (uint32_t i = 0; i < n; ++i) {
        double rg = (t[i].r - t[i].delta) / hs, rr = t[i].r / hs;
        double model = rg * (coef[0] + rg * (coef[1] + rg * coef[2]));
        double px = (rr - model) * hs, wi = w[i] * t[i].info;
        ss += wi * px * px;
        ws += wi;
    }
    *rms_px = ws > 0 ? sqrt(ss / ws) : 0;
    free(e); free(w);
}

int lc_fit_tca(const lc_frame *f, uint32_t tile, lc_tca *out, char *err, size_t err_len)
{
    memset(out, 0, sizeof *out);
    if (!tile) tile = 24;
    double cx = (f->w - 1) * 0.5, cy = (f->h - 1) * 0.5, hd = corner_px(f->w, f->h), hs = hugin_px(f->w, f->h);
    uint32_t max_tiles = (f->pw / tile + 1) * (f->ph / tile + 1);
    tca_tile *t = malloc(max_tiles * sizeof *t);
    if (!t) { lc_err(err, err_len, "out of memory"); return -1; }
    for (int pi = 0; pi < 2; ++pi) {
        int plane = pi == 0 ? LC_R : LC_B;
        double off = plane_offset(plane);
        uint32_t n = 0;
        for (uint32_t ty = 4; ty + tile + 4 <= f->ph; ty += tile) {
            for (uint32_t tx = 4; tx + tile + 4 <= f->pw; tx += tile) {
                double xc = 2.0 * (tx + (tile - 1) * 0.5) + off - cx, yc = 2.0 * (ty + (tile - 1) * 0.5) + off - cy;
                double r = hypot(xc, yc);
                if (r < 0.1 * hd) continue;
                double d, info;
                if (tca_tile_shift(f, plane, tx, ty, tile, cx, cy, xc / r, yc / r, &d, &info)) continue;
                t[n].r = r; t[n].delta = d; t[n].info = info;
                ++n;
            }
        }
        if (n < 20) {
            free(t);
            lc_err(err, err_len, "only %u tiles with usable edges for %s; shoot a high-contrast target "
                   "that fills the frame", n, plane == LC_R ? "red" : "blue");
            return -1;
        }
        double lin[3], poly[3], rms_lin, rms_poly;
        tca_fit(t, n, hs, 1, lin, &rms_lin);
        tca_fit(t, n, hs, 3, poly, &rms_poly);
        if (plane == LC_R) {
            out->kr = lin[0]; out->vr = poly[0]; out->cr = poly[1]; out->br = poly[2];
            out->tiles_r = n; out->rms_px_r = rms_lin; out->corner_px_r = (lin[0] - 1) * hd;
        } else {
            out->kb = lin[0]; out->vb = poly[0]; out->cb = poly[1]; out->bb = poly[2];
            out->tiles_b = n; out->rms_px_b = rms_lin; out->corner_px_b = (lin[0] - 1) * hd;
        }
    }
    free(t);
    return 0;
}

/* ------------------------------------------------------------------ distortion */

int lc_lines_add(lc_lines *l, uint32_t line, double x, double y)
{
    while (line >= l->count) {
        if (l->count == l->cap) {
            uint32_t cap = l->cap ? l->cap * 2 : 16;
            lc_line *nl = realloc(l->line, cap * sizeof *nl);
            if (!nl) return -1;
            l->line = nl;
            l->cap = cap;
        }
        memset(&l->line[l->count], 0, sizeof l->line[0]);
        l->count++;
    }
    lc_line *L = &l->line[line];
    if (L->n == L->cap) {
        uint32_t cap = L->cap ? L->cap * 2 : 32;
        double *nx = realloc(L->x, cap * sizeof *nx);
        if (!nx) return -1;
        L->x = nx;
        double *ny = realloc(L->y, cap * sizeof *ny);
        if (!ny) return -1;
        L->y = ny;
        L->cap = cap;
    }
    L->x[L->n] = x;
    L->y[L->n] = y;
    L->n++;
    return 0;
}

void lc_lines_free(lc_lines *l)
{
    if (!l) return;
    for (uint32_t i = 0; i < l->count; ++i) { free(l->line[i].x); free(l->line[i].y); }
    free(l->line);
    memset(l, 0, sizeof *l);
}

int lc_read_points(const char *path, lc_lines *out, char *err, size_t err_len)
{
    memset(out, 0, sizeof *out);
    FILE *f = fopen(path, "r");
    if (!f) { lc_err(err, err_len, "%s: cannot open", path); return -1; }
    char buf[512];
    uint32_t line = 0, in_line = 0, lineno = 0;
    while (fgets(buf, sizeof buf, f)) {
        ++lineno;
        char *s = buf;
        while (*s && isspace((unsigned char)*s)) ++s;
        if (!*s) {                                  /* blank line: next straight line */
            if (in_line) { ++line; in_line = 0; }
            continue;
        }
        char *h = strchr(s, '#');
        if (h) *h = 0;
        if (!*s) continue;                          /* comment line */
        double x, y;
        if (sscanf(s, "%lf%*[ \t,;]%lf", &x, &y) != 2) {
            fclose(f);
            lc_lines_free(out);
            lc_err(err, err_len, "%s:%u: expected \"x y\"", path, lineno);
            return -1;
        }
        if (lc_lines_add(out, line, x, y)) { fclose(f); lc_lines_free(out); lc_err(err, err_len, "out of memory"); return -1; }
        in_line = 1;
    }
    fclose(f);
    if (!out->count) { lc_err(err, err_len, "%s: no points", path); return -1; }
    return 0;
}

double lc_ptlens_distort_px(double a, double b, double c, double r_u_px, uint32_t w, uint32_t h)
{
    double hs = hugin_px(w, h), u = r_u_px / hs;
    return hs * u * (a * u * u * u + b * u * u + c * u + 1.0 - a - b - c);
}

static double ptlens_undistort(double a, double b, double c, double rd)
{
    double d = 1.0 - a - b - c, ru = rd;
    for (int it = 0; it < 50; ++it) {
        double f = ru * (((a * ru + b) * ru + c) * ru + d) - rd;
        double df = ((4 * a * ru + 3 * b) * ru + 2 * c) * ru + d;
        if (df == 0) break;
        double step = f / df;
        ru -= step;
        if (fabs(step) < 1e-15) break;
    }
    return ru;
}

double lc_ptlens_undistort_px(double a, double b, double c, double r_d_px, uint32_t w, uint32_t h)
{
    double hs = hugin_px(w, h);
    return hs * ptlens_undistort(a, b, c, r_d_px / hs);
}

typedef struct dist_data {
    const lc_lines *lines;
    const uint8_t *const *keep;      /* per line, per point: 1 = used */
    double cx, cy, hs;
} dist_data;

/* Residuals (Hugin units) of every kept point for parameters p = a, b, c. Returns the count. */
static uint32_t dist_residuals(const dist_data *dd, const double p[3], double *e)
{
    uint32_t m = 0;
    for (uint32_t l = 0; l < dd->lines->count; ++l) {
        const lc_line *L = &dd->lines->line[l];
        uint32_t used = 0;
        for (uint32_t i = 0; i < L->n; ++i) used += dd->keep[l][i];
        if (used < 3) continue;
        double sx = 0, sy = 0;
        double *ux = malloc(L->n * sizeof *ux), *uy = malloc(L->n * sizeof *uy);
        if (!ux || !uy) { free(ux); free(uy); return m; }
        for (uint32_t i = 0; i < L->n; ++i) {
            double x = (L->x[i] - dd->cx) / dd->hs, y = (L->y[i] - dd->cy) / dd->hs, rd = hypot(x, y);
            double s = rd > 0 ? ptlens_undistort(p[0], p[1], p[2], rd) / rd : 1.0;
            ux[i] = x * s; uy[i] = y * s;
            if (dd->keep[l][i]) { sx += ux[i]; sy += uy[i]; }
        }
        double mx = sx / used, my = sy / used, sxx = 0, syy = 0, sxy = 0;
        for (uint32_t i = 0; i < L->n; ++i) {
            if (!dd->keep[l][i]) continue;
            double dx = ux[i] - mx, dy = uy[i] - my;
            sxx += dx * dx; syy += dy * dy; sxy += dx * dy;
        }
        /* normal = eigenvector of the smaller eigenvalue of the 2x2 scatter matrix */
        double theta = 0.5 * atan2(2 * sxy, sxx - syy);      /* direction of the line */
        double nx = -sin(theta), ny = cos(theta);
        /* fixed orientation, so the residual signs do not flip between evaluations */
        if (fabs(nx) >= fabs(ny) ? nx < 0 : ny < 0) { nx = -nx; ny = -ny; }
        for (uint32_t i = 0; i < L->n; ++i)
            if (dd->keep[l][i]) e[m++] = (ux[i] - mx) * nx + (uy[i] - my) * ny;
        free(ux); free(uy);
    }
    return m;
}

static int dist_lm(const dist_data *dd, double p[3], uint32_t m, double *e, double *J)
{
    double lambda = 1e-3;
    uint32_t k = dist_residuals(dd, p, e);
    if (k != m) return -1;
    double cost = 0;
    for (uint32_t i = 0; i < m; ++i) cost += e[i] * e[i];
    for (int it = 0; it < 100; ++it) {
        for (int j = 0; j < 3; ++j) {
            double hstep = 1e-6, q[3] = {p[0], p[1], p[2]};
            q[j] = p[j] + hstep;
            dist_residuals(dd, q, J + (size_t)j * m);
            q[j] = p[j] - hstep;
            double *tmp = J + (size_t)3 * m;
            dist_residuals(dd, q, tmp);
            for (uint32_t i = 0; i < m; ++i) J[(size_t)j * m + i] = (J[(size_t)j * m + i] - tmp[i]) / (2 * hstep);
        }
        double A[9] = {0}, g[3] = {0};
        for (int r = 0; r < 3; ++r) {
            for (uint32_t i = 0; i < m; ++i) g[r] -= J[(size_t)r * m + i] * e[i];
            for (int c = 0; c < 3; ++c)
                for (uint32_t i = 0; i < m; ++i) A[r * 3 + c] += J[(size_t)r * m + i] * J[(size_t)c * m + i];
        }
        int improved = 0;
        for (int tries = 0; tries < 20 && !improved; ++tries) {
            double B[9], bb[3] = {g[0], g[1], g[2]}, d[3];
            memcpy(B, A, sizeof B);
            for (int r = 0; r < 3; ++r) B[r * 3 + r] *= 1.0 + lambda;
            if (lc_solve(3, B, bb, d)) { lambda *= 10; continue; }
            double q[3] = {p[0] + d[0], p[1] + d[1], p[2] + d[2]};
            double *e2 = J + (size_t)3 * m;
            if (dist_residuals(dd, q, e2) != m) return -1;
            double c2 = 0;
            for (uint32_t i = 0; i < m; ++i) c2 += e2[i] * e2[i];
            if (c2 <= cost) {
                double change = fabs(d[0]) + fabs(d[1]) + fabs(d[2]);
                p[0] = q[0]; p[1] = q[1]; p[2] = q[2];
                memcpy(e, e2, m * sizeof *e);
                improved = 1;
                lambda = lambda > 1e-9 ? lambda * 0.3 : lambda;
                double rel = cost > 0 ? (cost - c2) / cost : 0;
                cost = c2;
                if (change < 1e-12 || rel < 1e-15) return 0;
            } else {
                lambda *= 10;
            }
        }
        if (!improved) return 0;
    }
    return 0;
}

int lc_fit_distortion(const lc_lines *lines, uint32_t w, uint32_t h, lc_distortion *out,
                      char *err, size_t err_len)
{
    memset(out, 0, sizeof *out);
    uint32_t total = 0, nlines = 0;
    for (uint32_t l = 0; l < lines->count; ++l)
        if (lines->line[l].n >= 3) { total += lines->line[l].n; ++nlines; }
    if (nlines < 2 || total < 2 * nlines + 6) {
        lc_err(err, err_len, "need at least 2 lines with 3 or more points (%u lines, %u points)", nlines, total);
        return -1;
    }
    uint8_t **keep = calloc(lines->count, sizeof *keep);
    double *e = malloc(total * sizeof *e), *J = malloc((size_t)4 * total * sizeof *J);
    int rc = -1;
    if (!keep || !e || !J) { lc_err(err, err_len, "out of memory"); goto done; }
    for (uint32_t l = 0; l < lines->count; ++l) {
        keep[l] = malloc(lines->line[l].n ? lines->line[l].n : 1);
        if (!keep[l]) { lc_err(err, err_len, "out of memory"); goto done; }
        memset(keep[l], 1, lines->line[l].n);
    }
    dist_data dd = {lines, (const uint8_t *const *)keep, (w - 1) * 0.5, (h - 1) * 0.5, hugin_px(w, h)};
    double p[3] = {0, 0, 0};
    uint32_t m = dist_residuals(&dd, p, e);
    double ss0 = 0;
    for (uint32_t i = 0; i < m; ++i) ss0 += e[i] * e[i];
    out->rms0_px = sqrt(ss0 / m) * dd.hs;
    if (dist_lm(&dd, p, m, e, J)) { lc_err(err, err_len, "distortion fit failed"); goto done; }
    /* One pass of outlier rejection (3.5 sigma, sigma from the MAD, at least 0.05 px). */
    {
        double sigma = 1.4826 * median_abs(e, m) * dd.hs, lim = 3.5 * sigma;
        if (lim < 0.05) lim = 0.05;
        uint32_t k = 0;
        for (uint32_t l = 0; l < lines->count; ++l) {
            const lc_line *L = &lines->line[l];
            uint32_t used = 0;
            for (uint32_t i = 0; i < L->n; ++i) used += keep[l][i];
            if (used < 3) continue;
            for (uint32_t i = 0; i < L->n; ++i) {
                if (!keep[l][i]) continue;
                if (fabs(e[k++]) * dd.hs > lim) { keep[l][i] = 0; out->rejected++; }
            }
        }
        if (out->rejected) {
            m = dist_residuals(&dd, p, e);
            if (m < 6 || dist_lm(&dd, p, m, e, J)) { lc_err(err, err_len, "distortion refit failed"); goto done; }
        }
    }
    {
        double ss = 0, mx = 0;
        for (uint32_t i = 0; i < m; ++i) { ss += e[i] * e[i]; if (fabs(e[i]) > mx) mx = fabs(e[i]); }
        out->a = p[0]; out->b = p[1]; out->c = p[2];
        out->rms_px = sqrt(ss / m) * dd.hs;
        out->max_px = mx * dd.hs;
        out->points = m;
        out->lines = 0;
        for (uint32_t l = 0; l < lines->count; ++l) {
            uint32_t used = 0;
            for (uint32_t i = 0; i < lines->line[l].n; ++i) used += keep[l][i];
            if (used >= 3) out->lines++;
        }
        double rc_px = corner_px(w, h);
        out->corner_px = lc_ptlens_distort_px(p[0], p[1], p[2], rc_px, w, h) - rc_px;
    }
    rc = 0;
done:
    if (keep) for (uint32_t l = 0; l < lines->count; ++l) free(keep[l]);
    free(keep); free(e); free(J);
    return rc;
}

/* ------------------------------------------------------------------ edge refinement */

static int refine_point(const lc_frame *f, double px, double py, double nx, double ny, int feature,
                        double search, double *ox, double *oy, double *strength)
{
    const double st = 0.25, plateau = 6.0;     /* profile step; plateau reach beyond the search */
    int K = (int)ceil((search + plateau) / st), S = (int)ceil(search / st);
    int N = 2 * K + 1;
    double *v = malloc((size_t)N * sizeof *v), *q = malloc((size_t)N * sizeof *q);
    if (!v || !q) { free(v); free(q); return -1; }
    for (int i = 0; i < N; ++i) {
        double t = (i - K) * st;
        /* average over 5 px along the feature (tangent = (ny, -nx)) against noise */
        double acc = 0;
        for (int a = -2; a <= 2; ++a) {
            double x = px + t * nx + a * ny, y = py + t * ny - a * nx;
            acc += f->gfull ? green_full_at(f, x, y) : plane_at(f, LC_G, x, y);
        }
        v[i] = acc / 5.0;
    }
    int rc = -1;
    double tbest;
    if (feature == LC_FEATURE_EDGE) {
        /* gradient peak inside the search window, then the crossing of the mid level between
         * the two plateaus 3-6 px on either side (unbiased for a symmetric edge) */
        for (int i = 1; i + 1 < N; ++i) q[i] = fabs(v[i + 1] - v[i - 1]);
        int best = K - S;
        for (int i = K - S; i <= K + S; ++i) if (q[i] > q[best]) best = i;
        if (best <= K - S + 1 || best >= K + S - 1) goto out;
        int i3 = (int)(3.0 / st), i6 = (int)(plateau / st);
        double lo = 0, hi = 0;
        for (int i = best - i6; i <= best - i3; ++i) lo += v[i];
        for (int i = best + i3; i <= best + i6; ++i) hi += v[i];
        lo /= (i6 - i3 + 1); hi /= (i6 - i3 + 1);
        double mid = 0.5 * (lo + hi);
        if (fabs(hi - lo) <= 0.0) goto out;
        int found = 0;
        tbest = 0;
        for (int d = 0; d < i3 && !found; ++d) {
            for (int sgn = -1; sgn <= 1 && !found; sgn += 2) {
                int i = best + sgn * d;
                double a0 = v[i] - mid, a1 = v[i + 1] - mid;
                if ((a0 <= 0 && a1 > 0) || (a0 >= 0 && a1 < 0)) {
                    tbest = (i - K + a0 / (a0 - a1)) * st;
                    found = 1;
                }
            }
        }
        if (!found) goto out;
        *strength = fabs(hi - lo);
    } else {
        double *t = malloc((size_t)N * sizeof *t);
        if (!t) goto out;
        for (int i = 0; i < N; ++i) t[i] = v[i];
        qsort(t, (size_t)N, sizeof *t, cmp_double);
        double med = t[N / 2], lo = t[0], hi = t[N - 1];
        free(t);
        int dark = med - lo > hi - med;
        for (int i = 0; i < N; ++i) q[i] = dark ? med - v[i] : v[i] - med;
        int best = K - S;
        for (int i = K - S; i <= K + S; ++i) if (q[i] > q[best]) best = i;
        if (best <= K - S + 1 || best >= K + S - 1) goto out;    /* at the window edge: not found */
        double y0 = q[best - 1], y1 = q[best], y2 = q[best + 1], den = y0 - 2 * y1 + y2;
        double frac = den < 0 ? 0.5 * (y0 - y2) / den : 0;
        if (frac > 0.5) frac = 0.5;
        if (frac < -0.5) frac = -0.5;
        tbest = (best - K + frac) * st;
        *strength = y1;
    }
    *ox = px + tbest * nx;
    *oy = py + tbest * ny;
    rc = 0;
out:
    free(v); free(q);
    return rc;
}

int lc_refine_lines(const lc_frame *f, const lc_lines *guides, int feature, double search_px,
                    double step_px, lc_lines *out, char *err, size_t err_len)
{
    memset(out, 0, sizeof *out);
    if (search_px <= 0) search_px = 8;
    if (step_px <= 0) step_px = 16;
    uint32_t outl = 0;
    for (uint32_t l = 0; l < guides->count; ++l) {
        const lc_line *G = &guides->line[l];
        if (G->n < 2) continue;
        double *sx = 0, *sy = 0, *ss = 0;
        uint32_t n = 0, cap = 0;
        double carry = 0;
        for (uint32_t s = 0; s + 1 < G->n; ++s) {
            double x0 = G->x[s], y0 = G->y[s], dx = G->x[s + 1] - x0, dy = G->y[s + 1] - y0;
            double len = hypot(dx, dy);
            if (len <= 0) continue;
            double tx = dx / len, ty = dy / len;
            for (double d = carry; d <= len; d += step_px) {
                double x = x0 + tx * d, y = y0 + ty * d, rx, ry, str;
                carry = d + step_px - len;
                if (x < search_px + 12 || y < search_px + 12 || x > f->w - search_px - 13 || y > f->h - search_px - 13) continue;
                if (refine_point(f, x, y, -ty, tx, feature, search_px, &rx, &ry, &str)) continue;
                if (n == cap) {
                    cap = cap ? cap * 2 : 64;
                    double *a = realloc(sx, cap * sizeof *a), *b = a ? realloc(sy, cap * sizeof *b) : 0,
                           *c = b ? realloc(ss, cap * sizeof *c) : 0;
                    if (a) sx = a;
                    if (b) sy = b;
                    if (c) ss = c;
                    if (!a || !b || !c) { free(sx); free(sy); free(ss); lc_lines_free(out); lc_err(err, err_len, "out of memory"); return -1; }
                }
                sx[n] = rx; sy[n] = ry; ss[n] = str; ++n;
            }
        }
        if (n >= 3) {
            /* drop weak responses (crossings, gaps): below 30 % of the line's median strength */
            double *t = malloc(n * sizeof *t);
            double med = 0;
            if (t) {
                memcpy(t, ss, n * sizeof *t);
                qsort(t, n, sizeof *t, cmp_double);
                med = t[n / 2];
                free(t);
            }
            uint32_t kept = 0;
            for (uint32_t i = 0; i < n; ++i)
                if (ss[i] >= 0.3 * med) {
                    if (lc_lines_add(out, outl, sx[i], sy[i])) { free(sx); free(sy); free(ss); lc_lines_free(out); return -1; }
                    ++kept;
                }
            if (kept) ++outl;
        }
        free(sx); free(sy); free(ss);
    }
    if (!out->count) { lc_err(err, err_len, "no feature points found along the guide lines"); return -1; }
    return 0;
}

/* ------------------------------------------------------------------ output */

static void xml_text(FILE *out, const char *s)
{
    for (; s && *s; ++s) {
        switch (*s) {
        case '&': fputs("&amp;", out); break;
        case '<': fputs("&lt;", out); break;
        case '>': fputs("&gt;", out); break;
        case '"': fputs("&quot;", out); break;
        default: fputc(*s, out);
        }
    }
}

int lc_write_xml(FILE *out, const lc_xml *x)
{
    fprintf(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(out, "<!DOCTYPE lensdatabase SYSTEM \"lensfun-database.dtd\">\n");
    fprintf(out, "<!--\n  Lens calibration for Lensfun (data/db, CC BY-SA 3.0 once contributed), measured with\n"
                 "  z7ii-pixelshift lenscal on linear raw data with the in-camera corrections off; the body\n"
                 "  is named in the comment of the calibration block.\n-->\n");
    fprintf(out, "<lensdatabase version=\"2\">\n");
    fprintf(out, "    <lens>\n");
    fprintf(out, "        <maker>"); xml_text(out, x->maker); fprintf(out, "</maker>\n");
    fprintf(out, "        <model>"); xml_text(out, x->model); fprintf(out, "</model>\n");
    fprintf(out, "        <mount>"); xml_text(out, x->mount ? x->mount : "Nikon Z"); fprintf(out, "</mount>\n");
    fprintf(out, "        <cropfactor>1</cropfactor>\n");
    fprintf(out, "        <calibration>\n");
    fprintf(out, "            <!-- ");
    xml_text(out, x->comment ? x->comment : "Taken with Nikon Z 7II");
    fprintf(out, " -->\n");
    if (x->has_distortion)
        fprintf(out, "            <distortion model=\"ptlens\" focal=\"%g\" a=\"%.6f\" b=\"%.6f\" c=\"%.6f\"/>\n",
                x->focal, x->distortion.a, x->distortion.b, x->distortion.c);
    if (x->has_tca) {
        if (x->tca_poly3)
            fprintf(out, "            <tca model=\"poly3\" focal=\"%g\" vr=\"%.7f\" cr=\"%.8f\" br=\"%.8f\" "
                         "vb=\"%.7f\" cb=\"%.8f\" bb=\"%.8f\"/>\n", x->focal, x->tca.vr, x->tca.cr, x->tca.br,
                    x->tca.vb, x->tca.cb, x->tca.bb);
        else
            fprintf(out, "            <tca model=\"linear\" focal=\"%g\" kr=\"%.7f\" kb=\"%.7f\"/>\n", x->focal,
                    x->tca.kr, x->tca.kb);
    }
    for (uint32_t i = 0; i < x->vignetting_count; ++i)
        for (uint32_t d = 0; d < x->distance_count; ++d)
            fprintf(out, "            <vignetting model=\"pa\" focal=\"%g\" aperture=\"%g\" distance=\"%g\" "
                         "k1=\"%.5f\" k2=\"%.5f\" k3=\"%.5f\"/>\n", x->focal, x->aperture[i], x->distance[d],
                    x->vignetting[i].k[0], x->vignetting[i].k[1], x->vignetting[i].k[2]);
    fprintf(out, "        </calibration>\n");
    fprintf(out, "    </lens>\n");
    fprintf(out, "</lensdatabase>\n");
    return ferror(out) ? -1 : 0;
}

static void json_text(FILE *out, const char *s)
{
    fputc('"', out);
    for (; s && *s; ++s) {
        if (*s == '"' || *s == '\\') fputc('\\', out);
        fputc(*s, out);
    }
    fputc('"', out);
}

void lc_write_json_hint(FILE *out, const lc_xml *x, const char *xml_name)
{
    const char *base = xml_name ? strrchr(xml_name, '/') : 0;
    base = base ? base + 1 : (xml_name ? xml_name : "calibration.xml");
    fprintf(out, "In tools/z7ii_pixelshift/data/lenses.json, entry with \"model\" for this lens, set:\n");
    fprintf(out, "      \"lensfun_model\": ");
    json_text(out, x->model);
    fprintf(out, ",\n      \"sources\": { ... \"calibration\": ");
    char text[512];
    snprintf(text, sizeof text, "own calibration on a Nikon Z 7II (z7ii-pixelshift lenscal), "
             "tools/z7ii_pixelshift/data/lensfun/%s", base);
    json_text(out, text);
    fprintf(out, " }\n");
    fprintf(out, "and copy %s to tools/z7ii_pixelshift/data/lensfun/%s, then run gen_lens_table.py "
                 "(docs/advanced-pixel-shift/LENS_CALIBRATION.md).\n", xml_name ? xml_name : base, base);
}
