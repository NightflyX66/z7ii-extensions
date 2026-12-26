/* SPDX-License-Identifier: MIT */
/*
 * test_affine_fit: the integer weighted affine fit of pass 1 (ps_affine_fit, ps_align.c)
 * against a double-precision oracle on the same integer inputs (findings F4 and F5 of
 * docs/advanced-pixel-shift/PRIOR_ART.md).
 *
 * Geometry: full Z 7II raw frame (8256 x 5504), model centre at the frame centre, node
 * offsets in raw px Q1 and displacements in Q8, as in ps_align. Randomized cases:
 *   grid     nodes on the whole frame (step 128, 256 or 512 raw px), noiseless affine truth
 *   cluster  nodes on a grid inside a random sub-rectangle (128..2048 raw px a side),
 *            0.05 px noise, random weights
 *   sparse   3..40 random nodes inside a random sub-rectangle, 0.05 px noise
 *   tilted   nodes along a random band of the frame (narrow in one direction), 0.05 px noise
 * Truth: slopes up to +-1/32, translation up to +-120 px.
 *
 * Oracle: weighted least squares on the centred normal equations in long double. The figure
 * is the displacement difference between the integer model and the oracle at the four frame
 * corners (the farthest points from any node set). A fit that falls back to translation only
 * is counted; a fallback on a node set the oracle finds well conditioned (1 - rho^2 >= 1/1024
 * for the weighted node positions) with slopes below 0.9 x the 1/16 sanity limit is an error.
 *
 * Limits: corner error <= 0.005 px on every solved case, no unexpected fallback, and the
 * translation-only path equals the rounded weighted mean.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps_core.h"
#include "ps_internal.h"

enum { FW = 8256, FH = 5504, CX = FW / 2, CY = FH / 2, NMAX = 8192 };

static uint64_t rng_s = 0x9e3779b97f4a7c15ull;
static uint64_t rng_u64(void)
{
    rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17;
    return rng_s;
}
static double rng_unit(void) { return (double)(rng_u64() >> 11) * (1.0 / 9007199254740992.0); }
static double rng_range(double a, double b) { return a + (b - a) * rng_unit(); }
static double rng_gauss(void)
{
    double u = rng_unit(), v = rng_unit();
    if (u < 1e-300) u = 1e-300;
    return sqrt(-2.0 * log(u)) * cos(2.0 * M_PI * v);
}

static int32_t rx[NMAX], ry[NMAX], dx[NMAX], dy[NMAX], w[NMAX];

typedef struct {
    double s[4], t[2];   /* truth: slopes (dimensionless), translation at the centre (px) */
} truth;

static void add_node(int32_t *n, double x, double y, const truth *tr, double noise, int wrand)
{
    if (*n >= NMAX) return;
    int32_t X = (int32_t)lround(2.0 * (x - CX)), Y = (int32_t)lround(2.0 * (y - CY));
    double xp = X / 2.0, yp = Y / 2.0;
    double ddx = tr->t[0] + tr->s[0] * xp + tr->s[1] * yp + noise * rng_gauss();
    double ddy = tr->t[1] + tr->s[2] * xp + tr->s[3] * yp + noise * rng_gauss();
    rx[*n] = X; ry[*n] = Y;
    dx[*n] = (int32_t)lround(ddx * 256.0);
    dy[*n] = (int32_t)lround(ddy * 256.0);
    w[*n] = wrand ? 1 + (int32_t)(rng_u64() % 4096u) : 4096;
    ++*n;
}

/* Oracle on the same integer data. Out: slopes per Q1 unit in Q8 units, translation Q8 at
 * the centre; rho_c = 1 - rho^2 of the weighted node positions. Returns 0 if solvable. */
static int oracle(int32_t n, long double *S, long double *T, double *rho_c)
{
    long double sw = 0, mx = 0, my = 0, mdx = 0, mdy = 0;
    for (int32_t k = 0; k < n; ++k) {
        if (w[k] <= 0) continue;
        sw += w[k]; mx += (long double)w[k] * rx[k]; my += (long double)w[k] * ry[k];
        mdx += (long double)w[k] * dx[k]; mdy += (long double)w[k] * dy[k];
    }
    mx /= sw; my /= sw; mdx /= sw; mdy /= sw;
    long double a = 0, b = 0, c = 0, ux = 0, vx = 0, uy = 0, vy = 0;
    for (int32_t k = 0; k < n; ++k) {
        if (w[k] <= 0) continue;
        long double X = rx[k] - mx, Y = ry[k] - my, wk = w[k];
        a += wk * X * X; b += wk * X * Y; c += wk * Y * Y;
        ux += wk * X * (dx[k] - mdx); vx += wk * Y * (dx[k] - mdx);
        uy += wk * X * (dy[k] - mdy); vy += wk * Y * (dy[k] - mdy);
    }
    long double det = a * c - b * b;
    *rho_c = (a > 0 && c > 0) ? (double)(det / (a * c)) : 0.0;
    if (!(det > 0)) return 1;
    S[0] = (c * ux - b * vx) / det; S[1] = (a * vx - b * ux) / det;
    S[2] = (c * uy - b * vy) / det; S[3] = (a * vy - b * uy) / det;
    T[0] = mdx - S[0] * mx - S[1] * my;
    T[1] = mdy - S[2] * mx - S[3] * my;
    return 0;
}

/* Corner error (px) of the integer model A (slopes Q24, t Q8) against the oracle. */
static double corner_error(const int32_t *A, const long double *S, const long double *T)
{
    static const int32_t cx[4] = { 0, FW - 1, 0, FW - 1 }, cy[4] = { 0, 0, FH - 1, FH - 1 };
    double mx = 0;
    for (int q = 0; q < 4; ++q) {
        long double X = 2.0L * (cx[q] - CX), Y = 2.0L * (cy[q] - CY);
        long double ix = A[4] / 256.0L + (A[0] * X + A[1] * Y) / 33554432.0L;   /* 2^25 */
        long double iy = A[5] / 256.0L + (A[2] * X + A[3] * Y) / 33554432.0L;
        long double ox = (T[0] + S[0] * X + S[1] * Y) / 256.0L;
        long double oy = (T[1] + S[2] * X + S[3] * Y) / 256.0L;
        double e = (double)sqrtl((ix - ox) * (ix - ox) + (iy - oy) * (iy - oy));
        if (e > mx) mx = e;
    }
    return mx;
}

static void random_truth(truth *tr)
{
    for (int q = 0; q < 4; ++q) tr->s[q] = rng_range(-1.0 / 32, 1.0 / 32) * (rng_u64() & 1 ? 1.0 : 0.05);
    tr->t[0] = rng_range(-120, 120);
    tr->t[1] = rng_range(-120, 120);
}

typedef struct {
    const char *name;
    unsigned cases, solved, fallback, unexpected, over;
    double emax;
    double *e;      /* corner errors of solved cases */
} tally;

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void run_case(tally *t, int32_t n)
{
    int32_t A[6];
    uint32_t used = 0;
    long double S[4], T[2];
    double rho_c = 0;
    t->cases++;
    int orc = oracle(n, S, T, &rho_c);
    int rc = ps_affine_fit(rx, ry, dx, dy, w, n, 1, A, &used);
    if (rc < 0) { t->unexpected++; return; }
    if (rc == 1 || orc) {
        t->fallback++;
        /* expected: ill-conditioned node set, or oracle slopes near the 1/16 sanity limit
         * (8 Q8 per raw Q1); anything else is a fit that should have been solved */
        int steep = 0;
        for (int q = 0; !orc && q < 4; ++q) steep |= fabsl(S[q]) > 0.9L * 8.0L;
        if (!orc && rho_c >= 1.0 / 1024 && !steep) t->unexpected++;
        return;
    }
    double e = corner_error(A, S, T);
    t->e[t->solved++] = e;
    if (e > t->emax) t->emax = e;
    if (e > 0.005) t->over++;
}

static int report(tally *t)
{
    double p50 = 0, p99 = 0;
    if (t->solved) {
        qsort(t->e, t->solved, sizeof(double), cmp_d);
        p50 = t->e[t->solved / 2];
        p99 = t->e[(unsigned)(0.99 * (t->solved - 1))];
    }
    printf("  %-8s cases %5u  solved %5u  translation-only %4u (unexpected %u)  corner error px:"
           " median %.6f  p99 %.6f  max %.6f  over 0.005: %u\n",
           t->name, t->cases, t->solved, t->fallback, t->unexpected, p50, p99, t->emax, t->over);
    return t->unexpected || t->over;
}

int main(int argc, char **argv)
{
    unsigned reps = argc > 1 ? (unsigned)atoi(argv[1]) : 3000;
    int fail = 0;
    tally tg = { "grid", 0, 0, 0, 0, 0, 0, 0 }, tc = { "cluster", 0, 0, 0, 0, 0, 0, 0 };
    tally ts = { "sparse", 0, 0, 0, 0, 0, 0, 0 }, tt = { "tilted", 0, 0, 0, 0, 0, 0, 0 };
    tally *all[4] = { &tg, &tc, &ts, &tt };
    for (int q = 0; q < 4; ++q) all[q]->e = (double *)malloc(sizeof(double) * reps);
    truth tr;

    for (unsigned r = 0; r < reps; ++r) {
        int32_t n = 0;
        /* grid: whole frame, noiseless */
        random_truth(&tr);
        int32_t step = 128 << (rng_u64() % 3u);
        int wr = (int)(rng_u64() & 1);
        for (int32_t y = step / 2; y < FH; y += step)
            for (int32_t x = step / 2; x < FW; x += step) add_node(&n, x, y, &tr, 0.0, wr);
        run_case(&tg, n);

        /* cluster: grid inside a random sub-rectangle */
        n = 0;
        random_truth(&tr);
        double cw = rng_range(128, 2048), chh = rng_range(128, 2048);
        double x0 = rng_range(0, FW - cw), y0 = rng_range(0, FH - chh);
        double cs = rng_range(32, 128);
        for (double y = y0; y < y0 + chh; y += cs)
            for (double x = x0; x < x0 + cw; x += cs) add_node(&n, x, y, &tr, 0.05, 1);
        run_case(&tc, n);

        /* sparse: few random nodes in a random sub-rectangle */
        n = 0;
        random_truth(&tr);
        cw = rng_range(256, FW); chh = rng_range(256, FH);
        x0 = rng_range(0, FW - cw); y0 = rng_range(0, FH - chh);
        int32_t m = 3 + (int32_t)(rng_u64() % 38u);
        for (int32_t k = 0; k < m; ++k)
            add_node(&n, rng_range(x0, x0 + cw), rng_range(y0, y0 + chh), &tr, 0.05, 1);
        run_case(&ts, n);

        /* tilted: a narrow band at a random angle through a random point */
        n = 0;
        random_truth(&tr);
        double ang = rng_range(0, M_PI), half = rng_range(64, 512);
        double px = rng_range(0, FW), py = rng_range(0, FH);
        for (int32_t k = 0; k < 400; ++k) {
            double along = rng_range(-6000, 6000), across = rng_range(-half, half);
            double x = px + along * cos(ang) - across * sin(ang);
            double y = py + along * sin(ang) + across * cos(ang);
            if (x < 0 || y < 0 || x >= FW || y >= FH) continue;
            add_node(&n, x, y, &tr, 0.05, 1);
        }
        if (n >= 3) run_case(&tt, n);
    }
    printf("test_affine_fit: %u repetitions, integer fit vs long double oracle\n", reps);
    for (int q = 0; q < 4; ++q) fail |= report(all[q]);

    /* translation only: rounded weighted mean */
    {
        int32_t n = 0, A[6];
        uint32_t used;
        random_truth(&tr);
        for (int32_t k = 0; k < 50; ++k) add_node(&n, rng_range(0, FW), rng_range(0, FH), &tr, 0.3, 1);
        long double sw = 0, sx = 0, sy = 0;
        for (int32_t k = 0; k < n; ++k) { sw += w[k]; sx += (long double)w[k] * dx[k]; sy += (long double)w[k] * dy[k]; }
        int rc = ps_affine_fit(rx, ry, dx, dy, w, n, 0, A, &used);
        int ok = rc == 1 && used == 50u && !A[0] && !A[1] && !A[2] && !A[3] &&
                 A[4] == (int32_t)llroundl(sx / sw) && A[5] == (int32_t)llroundl(sy / sw);
        for (int32_t k = 0; k < n; ++k) w[k] = 0;
        ok = ok && ps_affine_fit(rx, ry, dx, dy, w, n, 1, A, &used) == -1 && used == 0u;
        printf("  translation-only and empty paths: %s\n", ok ? "ok" : "FAIL");
        fail |= !ok;
    }
    for (int q = 0; q < 4; ++q) free(all[q]->e);
    printf("test_affine_fit: %s\n", fail ? "FAIL" : "OK");
    return fail;
}
