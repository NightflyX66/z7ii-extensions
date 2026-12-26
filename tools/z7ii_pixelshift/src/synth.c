/* SPDX-License-Identifier: MIT */
/*
 * Synthetic Z 7II burst generator with exact ground truth (desktop only, hosted C11).
 *
 * Forward model
 * -------------
 * Scene: L(x, y, c, t) is linear camera RGB in [0, 1] relative to the sensor white
 * (1.0 = white - black DN), a continuous function of the reference raw coordinates
 * (x, y) (pixel centres at integers, same convention as ps_core.h), channel c in {R, G, B}
 * and scene time t (= frame index; t = 0 is the reference frame time).
 *
 * Optics and sensor: the image on the sensor is L blurred by an isotropic Gaussian PSF
 * (sigma = psf_sigma_px raw px) and integrated over a 1 x 1 raw px box aperture (100% fill
 * factor). Call this B = L * PSF * box.
 *
 * Geometry: frame n is related to the reference by T_n(q) = c + R(theta_n)(q - c) + d_n,
 * c = active-area centre, so that the displacement d_n(q) = T_n(q) - q (ps_core.h
 * convention: position in frame n of the scene point seen at reference q, minus q) equals
 * d_n at the centre. Frame n raw pixel (u, v) measures channel CFA(u, v) (RGGB at even
 * raw x, y) of B(T_n^-1(u, v), t = n). The rotation of the box aperture itself is ignored
 * (rotations are a fraction of a degree).
 *
 * Noise (approximate Z 7II model, not a measured calibration): signal S = B * (white -
 * black) DN; photon noise is Poisson in electrons with gain alpha = 0.35 * ISO / 64 DN/e-
 * (var = alpha * S), read noise is Gaussian with sigma_r = 1.6 DN at ISO 64 rising
 * log-linearly (in log ISO) to 6.0 DN at ISO 6400 (beta = sigma_r^2). The value is
 * S + noise + black (1008 on every CFA site), rounded and clamped to 0..16383. 16383 is
 * the measured raw clip level of the Z 7II (RESULTS.md, "Clip level"). With exposure > 1
 * the scene is scaled by that factor first (L may then exceed 1), so bright parts clip.
 * Brightness drift between frames (gain_jitter, gain_jitter_colour, offset_jitter_dn): frame
 * n > 0 collects gain_n,c times the light of frame 0 (S scaled before the photon noise, as
 * mains or LED flicker and exposure errors do), and offset_n DN is added after the noise
 * (black drift). Frame 0 and the truth are unchanged (synth_frame_photometry).
 * Poisson draws use Knuth's method below 30 e- and a Gaussian approximation above.
 *
 * Ground truth: B(x, y, t = 0) sampled at the output positions x = left + j/s,
 * y = top + i/s for all three channels, scaled to the ps_sink contract (black 0,
 * white 65535), the scaled scene clamped to 1 (a clipped channel is 65535). It is noise free. motion_mask = 255 where B at some frame time differs from
 * B at t = 0 by more than 1% (relative, per channel, + 1e-4 absolute floor), dilated by
 * 2 output px.
 *
 * Band-limited truth (optional, truth_bl_sigma_out > 0): the same B(x, y, t = 0) further
 * blurred by an isotropic Gaussian of truth_bl_sigma_out OUTPUT px (sampled on the fine grid)
 * before the same point sampling. At scale 1 the point-sampled truth keeps the chart's
 * energy above the raw Nyquist limit (aliased), which no reconstruction on that grid can
 * reproduce; the eval reports PSNR against both truths (gap G3, RESULTS.md).
 *
 * Rendering: B is pre-rendered on a 4x oversampled grid (spacing 0.25 raw px) covering the
 * whole raw frame plus a margin for the displacements. L is evaluated per fine node (with
 * 2x2 supersampling for charts, analytic box averaging for edges and bar groups), then
 * convolved separably with the 1-D kernel (Gaussian * box), each tap integrated over its
 * fine cell. Frames and truth sample this grid bilinearly (exact nodes for scale 1 and 2).
 * The grid is processed in bands of raw rows so that full-size frames fit in memory.
 * With motion the band is re-rendered for every frame time where it meets the motion zone.
 *
 * Chart layout (active area split in 4 columns x 3 rows of cells, cw = width/4,
 * ch = height/3; "neutral v" means camera RGB (v/2.0, v, v/1.5), grey after the as-shot WB):
 *   row 0: Siemens star (72 cycles) | slanted edge black/white, 5 deg from vertical |
 *          colour slanted edge, 5 deg from horizontal | zone plate (chirp to 0.75 c/raw px)
 *   row 1: 24 Macbeth-like patches over columns 0-1 | vertical bar groups (periods 3, 2,
 *          1.5, 1.2, 1.0, 0.8, 0.6, 0.5 raw px; < 2 px is beyond Bayer sampling) |
 *          top half horizontal bar groups (same periods), bottom half neutral gradient
 *   row 2 (motion zone): leaves (blob texture, random per-frame blob displacement) |
 *          water (time-varying ripples) | street with a car (+2.5 px/frame) and a person
 *          (-1 px/frame) | grass under a cloud shadow (brightness +-10% across frames).
 *   Outside the active area: neutral 0.18.
 * With motion = 0 every frame sees t = 0. With SYNTH_IMAGE the base is the binned NEF and
 * the row 2 effects are overlaid only when motion = 1.
 */
#include "synth.h"

#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef Z7PS_HAVE_LIBRAW
#include <libraw/libraw.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { SYN_FINE = 4, SYN_BLACK = 1008, SYN_WHITE = 16383 };

/* As-shot white balance used for the metadata and the "neutral" chart colours. */
#define SYN_WB_R 2.0
#define SYN_WB_B 1.5

static void seterr(char *err, size_t len, const char *fmt, ...)
{
    if (!err || !len) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, len, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ PRNG */
static uint64_t splitmix64(uint64_t *x)
{
    uint64_t z = (*x += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

typedef struct rng { uint64_t s; } rng;

static void rng_seed(rng *r, uint64_t seed)
{
    uint64_t x = seed;
    r->s = splitmix64(&x);
    if (!r->s) r->s = 0x2545f4914f6cdd1dull;
}

/* xorshift64* */
static uint64_t rng_next(rng *r)
{
    uint64_t x = r->s;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    r->s = x;
    return x * 0x2545f4914f6cdd1dull;
}

static double rng_uniform(rng *r) { return (double)(rng_next(r) >> 11) * (1.0 / 9007199254740992.0); }

static double rng_gauss(rng *r)
{
    double u1 = rng_uniform(r), u2 = rng_uniform(r);
    if (u1 < 1e-300) u1 = 1e-300;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

static uint64_t hash4(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    uint64_t x = a * 0x9e3779b97f4a7c15ull;
    x = splitmix64(&x) ^ b;
    x = splitmix64(&x) ^ c;
    x = splitmix64(&x) ^ d;
    return splitmix64(&x);
}

static double hash_unit(uint64_t key) { return (double)(key >> 11) * (1.0 / 9007199254740992.0); }

static double hash_gauss(uint64_t key)
{
    rng r;
    rng_seed(&r, key);
    return rng_gauss(&r);
}

/* -------------------------------------------------------------- threads */
typedef void (*range_fn)(void *ctx, size_t i0, size_t i1);
typedef struct pfor {
    range_fn fn;
    void *ctx;
    size_t n, chunk;
    atomic_size_t next;
} pfor;

static void *pfor_worker(void *arg)
{
    pfor *p = (pfor *)arg;
    for (;;) {
        size_t i0 = atomic_fetch_add(&p->next, p->chunk);
        if (i0 >= p->n) break;
        size_t i1 = i0 + p->chunk;
        if (i1 > p->n) i1 = p->n;
        p->fn(p->ctx, i0, i1);
    }
    return 0;
}

static void parallel_for(size_t n, size_t chunk, range_fn fn, void *ctx)
{
#ifdef _SC_NPROCESSORS_ONLN
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
#else
    long ncpu = 4;
#endif
    int nt = ncpu > 0 ? (int)ncpu : 1;
    if (nt > 8) nt = 8;
    if (chunk == 0) chunk = 1;
    if (nt <= 1 || n <= chunk) {
        fn(ctx, 0, n);
        return;
    }
    pfor p;
    p.fn = fn;
    p.ctx = ctx;
    p.n = n;
    p.chunk = chunk;
    atomic_init(&p.next, 0);
    pthread_t th[8];
    int started = 0;
    for (int i = 0; i < nt - 1; ++i) {
        if (pthread_create(&th[started], 0, pfor_worker, &p) == 0) ++started;
    }
    pfor_worker(&p);
    for (int i = 0; i < started; ++i) pthread_join(th[i], 0);
}

/* ---------------------------------------------------------------- scene */
typedef struct scene {
    int kind, motion;
    unsigned frames;
    uint64_t seed;
    double left, top, width, height, cw, ch, m;
    double zy0, zy1;                 /* motion zone rows (raw y)                     */
    double patch[24][3];
    /* image scene */
    float *img;                      /* iw*ih*3, linear camera RGB [0,1]             */
    int iw, ih;
    double ik, icx, icy, acx, acy;   /* binned px per raw px, centres                */
    double wb_r, wb_b;               /* as-shot white balance over green             */
} scene;

static void neutral(double v, double out[3])
{
    out[0] = v / SYN_WB_R;
    out[1] = v;
    out[2] = v / SYN_WB_B;
}

static void set3(double out[3], double r, double g, double b)
{
    out[0] = r;
    out[1] = g;
    out[2] = b;
}

static void mix3(double out[3], const double a[3], double w)
{
    for (int c = 0; c < 3; ++c) out[c] = out[c] * (1.0 - w) + a[c] * w;
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

static double srgb_to_linear(double v)
{
    v /= 255.0;
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static void scene_init_patches(scene *s)
{
    static const unsigned char cc[24][3] = {
        {115, 82, 68},   {194, 150, 130}, {98, 122, 157},  {87, 108, 67},   {133, 128, 177},
        {103, 189, 170}, {214, 126, 44},  {80, 91, 166},   {193, 90, 99},   {94, 60, 108},
        {157, 188, 64},  {224, 163, 46},  {56, 61, 150},   {70, 148, 73},   {175, 54, 60},
        {231, 199, 31},  {187, 86, 149},  {8, 133, 161},   {243, 243, 242}, {200, 200, 200},
        {160, 160, 160}, {122, 122, 121}, {85, 85, 85},    {52, 52, 52}};
    for (int i = 0; i < 24; ++i) {
        double r = srgb_to_linear(cc[i][0]), g = srgb_to_linear(cc[i][1]),
               b = srgb_to_linear(cc[i][2]);
        /* A little channel cross-talk, as a camera's spectral overlap gives, then undo the
         * as-shot WB so that the patch looks right after WB. Exposure 0.85. */
        double cr = 0.85 * r + 0.12 * g + 0.03 * b;
        double cg = 0.10 * r + 0.80 * g + 0.10 * b;
        double cb = 0.03 * r + 0.12 * g + 0.85 * b;
        s->patch[i][0] = 0.85 * cr / SYN_WB_R;
        s->patch[i][1] = 0.85 * cg;
        s->patch[i][2] = 0.85 * cb / SYN_WB_B;
    }
}

/* Coverage of the half-plane s > 0 by a box of half size h whose normal is (nx, ny). */
static double edge_cov(double sd, double h, double nx, double ny)
{
    double w = 2.0 * h * (fabs(nx) + fabs(ny));
    if (w < 1e-12) return sd > 0 ? 1.0 : 0.0;
    return clampd(0.5 + sd / w, 0.0, 1.0);
}

/* Integral of a 50% duty square wave (1 on [0, P/2) of each period) from 0 to x. */
static double square_integral(double x, double period)
{
    double k = floor(x / period);
    double f = x - k * period;
    return k * period * 0.5 + (f < period * 0.5 ? f : period * 0.5);
}

/* Average of the square wave over [x - h, x + h]. */
static double square_avg(double x, double h, double period)
{
    if (h < 1e-9) {
        double f = x / period - floor(x / period);
        return f < 0.5 ? 1.0 : 0.0;
    }
    return (square_integral(x + h, period) - square_integral(x - h, period)) / (2.0 * h);
}

static const double bar_periods[8] = {3.0, 2.0, 1.5, 1.2, 1.0, 0.8, 0.6, 0.5};

/* Static chart content (rows 0-1, row 2 base textures). (lx, ly) cell-local, h = half
 * size of the sample's box for analytic averaging. */
static void chart_static(const scene *s, double x, double y, double h, double out[3])
{
    double ax = x - s->left, ay = y - s->top;
    if (ax < 0 || ay < 0 || ax >= s->width || ay >= s->height) {
        neutral(0.18, out);
        return;
    }
    int col = (int)(ax / s->cw), row = (int)(ay / s->ch);
    if (col > 3) col = 3;
    if (row > 2) row = 2;
    double lx = ax - col * s->cw, ly = ay - row * s->ch;
    double cx = s->cw * 0.5, cy = s->ch * 0.5;
    double m = s->m;
    neutral(0.18, out);
    switch (row * 4 + col) {
    case 0: { /* Siemens star, 72 cycles */
        double R = 0.45 * m, dx = lx - cx, dy = ly - cy;
        double r = sqrt(dx * dx + dy * dy);
        if (r < R) {
            if (r < 0.04 * R) {
                neutral(0.40, out);
            } else {
                double th = atan2(dy, dx);
                neutral(sin(72.0 * th) >= 0 ? 0.75 : 0.04, out);
            }
        }
        break;
    }
    case 1: { /* B/W slanted edge, 5 degrees from vertical */
        if (lx > 0.08 * s->cw && lx < 0.92 * s->cw && ly > 0.08 * s->ch && ly < 0.92 * s->ch) {
            double a = 5.0 * M_PI / 180.0, nx = cos(a), ny = -sin(a);
            double sd = (lx - cx) * nx + (ly - cy) * ny;
            double w = edge_cov(sd, h, nx, ny);
            double dark[3], light[3];
            neutral(0.05, dark);
            neutral(0.75, light);
            for (int c = 0; c < 3; ++c) out[c] = dark[c] * (1.0 - w) + light[c] * w;
        }
        break;
    }
    case 2: { /* colour slanted edge, 5 degrees from horizontal */
        if (lx > 0.08 * s->cw && lx < 0.92 * s->cw && ly > 0.08 * s->ch && ly < 0.92 * s->ch) {
            double a = 5.0 * M_PI / 180.0, nx = sin(a), ny = cos(a);
            double sd = (lx - cx) * nx + (ly - cy) * ny;
            double w = edge_cov(sd, h, nx, ny);
            const double c0[3] = {0.35, 0.12, 0.06}, c1[3] = {0.05, 0.20, 0.40};
            for (int c = 0; c < 3; ++c) out[c] = c0[c] * (1.0 - w) + c1[c] * w;
        }
        break;
    }
    case 3: { /* zone plate: local frequency k*r, 0.75 c/raw px at the rim */
        double R = 0.45 * m, dx = lx - cx, dy = ly - cy;
        double r2 = dx * dx + dy * dy;
        if (r2 < R * R) {
            double k = 0.75 / R;
            neutral(0.42 + 0.35 * cos(M_PI * k * r2), out);
        }
        break;
    }
    case 4:
    case 5: { /* Macbeth-like patches, 6 x 4 over two cells */
        double pw = 2.0 * s->cw / 6.0, ph = s->ch / 4.0;
        int pc = (int)(ax / pw), pr = (int)(ly / ph);
        if (pc > 5) pc = 5;
        if (pr > 3) pr = 3;
        double fx = ax - pc * pw, fy = ly - pr * ph;
        if (fx > 0.08 * pw && fx < 0.92 * pw && fy > 0.08 * ph && fy < 0.92 * ph) {
            const double *p = s->patch[pr * 6 + pc];
            set3(out, p[0], p[1], p[2]);
        } else {
            neutral(0.03, out);
        }
        break;
    }
    case 6: { /* vertical bar groups (vary along x), stacked */
        double gh = s->ch / 8.0;
        int g = (int)(ly / gh);
        if (g > 7) g = 7;
        double fy = ly - g * gh;
        double x0 = 0.1 * s->cw, x1 = 0.9 * s->cw;
        if (fy > 0.15 * gh && fy < 0.85 * gh && lx >= x0 && lx < x1) {
            double v = square_avg(lx - x0, h, bar_periods[g]);
            neutral(0.06 + 0.66 * v, out);
        } else {
            neutral(0.30, out);
        }
        break;
    }
    case 7: {
        if (ly < 0.5 * s->ch) { /* horizontal bar groups (vary along y), side by side */
            double gw = s->cw / 8.0;
            int g = (int)(lx / gw);
            if (g > 7) g = 7;
            double fx = lx - g * gw;
            double y0 = 0.05 * s->ch, y1 = 0.45 * s->ch;
            if (fx > 0.15 * gw && fx < 0.85 * gw && ly >= y0 && ly < y1) {
                double v = square_avg(ly - y0, h, bar_periods[g]);
                neutral(0.06 + 0.66 * v, out);
            } else {
                neutral(0.30, out);
            }
        } else { /* smooth gradient */
            double v = clampd((lx - 0.05 * s->cw) / (0.9 * s->cw), 0.0, 1.0);
            neutral(0.01 + 0.89 * v, out);
        }
        break;
    }
    case 8: /* leaves: dark base, blobs added by the motion layer */
        set3(out, 0.020, 0.050, 0.020);
        break;
    case 9: /* water base */
        set3(out, 0.030, 0.140, 0.180);
        break;
    case 10: { /* street: staggered bricks */
        double bw = fmax(4.0, m / 10.0), bh = bw * 0.5;
        double ry = ly / bh;
        int br = (int)floor(ry);
        double off = (br & 1) ? bw * 0.5 : 0.0;
        double fx = fmod(lx + off, bw), fy = ly - br * bh;
        double mort = 0.12 * bw;
        if (fx < mort || fy < mort * 0.7) {
            neutral(0.30, out);
        } else {
            double v = 0.85 + 0.3 * hash_unit(hash4(s->seed, 77, (uint64_t)(int64_t)br,
                                                    (uint64_t)(int64_t)floor((lx + off) / bw)));
            set3(out, 0.16 * v, 0.09 * v, 0.045 * v);
        }
        break;
    }
    case 11: { /* grass texture */
        double f = 1.0 + 0.25 * sin(2 * M_PI * x / 3.7) * sin(2 * M_PI * y / 5.3) +
                   0.15 * sin(2 * M_PI * (x + y) / 11.0);
        set3(out, 0.05 * f, 0.14 * f, 0.04 * f);
        break;
    }
    }
}

static double keys_w(double t)
{
    t = fabs(t);
    if (t < 1.0) return (1.5 * t - 2.5) * t * t + 1.0;
    if (t < 2.0) return ((-0.5 * t + 2.5) * t - 4.0) * t + 2.0;
    return 0.0;
}

static void image_eval(const scene *s, double x, double y, double out[3])
{
    double bx = s->icx + (x - s->acx) * s->ik, by = s->icy + (y - s->acy) * s->ik;
    int ix = (int)floor(bx), iy = (int)floor(by);
    double fx = bx - ix, fy = by - iy;
    double wx[4], wy[4];
    for (int k = 0; k < 4; ++k) {
        wx[k] = keys_w(fx - (k - 1));
        wy[k] = keys_w(fy - (k - 1));
    }
    double acc[3] = {0, 0, 0};
    for (int j = 0; j < 4; ++j) {
        int yy = iy + j - 1;
        if (yy < 0) yy = 0;
        if (yy >= s->ih) yy = s->ih - 1;
        const float *rowp = s->img + (size_t)yy * s->iw * 3;
        double ra[3] = {0, 0, 0};
        for (int i = 0; i < 4; ++i) {
            int xx = ix + i - 1;
            if (xx < 0) xx = 0;
            if (xx >= s->iw) xx = s->iw - 1;
            const float *p = rowp + (size_t)xx * 3;
            ra[0] += wx[i] * p[0];
            ra[1] += wx[i] * p[1];
            ra[2] += wx[i] * p[2];
        }
        for (int c = 0; c < 3; ++c) acc[c] += wy[j] * ra[c];
    }
    for (int c = 0; c < 3; ++c) out[c] = clampd(acc[c], 0.0, 1.0);
}

/* Row 2 time-dependent layer: leaves blobs, water ripples, cloud shadow, car, person. */
static void motion_layer(const scene *s, double x, double y, int t, double out[3])
{
    double ax = x - s->left, ay = y - s->top;
    if (ax < 0 || ax >= s->width || y < s->zy0 || y >= s->zy1) return;
    if (!s->motion) t = 0;
    int col = (int)(ax / s->cw);
    if (col > 3) col = 3;
    double lx = ax - col * s->cw, ly = ay - 2.0 * s->ch;
    double m = s->m;
    if (col == 0) { /* leaves */
        double g = fmax(4.0, m / 14.0);
        int bx0 = (int)floor(lx / g), by0 = (int)floor(ly / g);
        for (int j = -1; j <= 1; ++j) {
            for (int i = -1; i <= 1; ++i) {
                int bx = bx0 + i, by = by0 + j;
                uint64_t key = hash4(s->seed, 0x1eaf, (uint64_t)(int64_t)bx, (uint64_t)(int64_t)by);
                double u1 = hash_unit(key), u2 = hash_unit(key * 3 + 1), u3 = hash_unit(key * 5 + 2),
                       u4 = hash_unit(key * 7 + 3), u5 = hash_unit(key * 11 + 4), u6 = hash_unit(key * 13 + 5);
                double pcx = (bx + 0.2 + 0.6 * u1) * g, pcy = (by + 0.2 + 0.6 * u2) * g;
                if (t > 0) {
                    pcx += 0.5 * hash_gauss(hash4(key, (uint64_t)t, 1, 0));
                    pcy += 0.5 * hash_gauss(hash4(key, (uint64_t)t, 2, 0));
                }
                double rad = g * (0.30 + 0.25 * u3);
                double d = sqrt((lx - pcx) * (lx - pcx) + (ly - pcy) * (ly - pcy));
                double w = clampd((rad - d) + 0.5, 0.0, 1.0);
                if (w > 0) {
                    double colr[3] = {0.03 + 0.06 * u4, 0.10 + 0.18 * u5, 0.02 + 0.05 * u6};
                    mix3(out, colr, w);
                }
            }
        }
    } else if (col == 1) { /* water */
        double f = 1.0 + 0.25 * sin(2 * M_PI * (x / 9.0 + y / 23.0) - 0.9 * t) +
                   0.15 * sin(2 * M_PI * (x / 5.3 - y / 7.1) + 1.7 * t);
        for (int c = 0; c < 3; ++c) out[c] *= f;
    } else if (col == 3) { /* cloud shadow, brightness 0.6 * (1 +- 10%) */
        double dx = (lx - 0.5 * s->cw) / (0.40 * s->cw), dy = (ly - 0.5 * s->ch) / (0.35 * s->ch);
        double rn = sqrt(dx * dx + dy * dy);
        double mk = clampd((1.0 - rn) / 0.25, 0.0, 1.0);
        double fr = s->frames > 1 ? (double)t / (double)s->frames : 0.0;
        double sh = 0.6 * (1.0 + 0.1 * sin(2 * M_PI * fr));
        double f = 1.0 + mk * (sh - 1.0);
        for (int c = 0; c < 3; ++c) out[c] *= f;
    }
    /* car: starts in the street cell, +2.5 px per frame along x (may run into column 3) */
    {
        double carw = fmax(8.0, 0.40 * s->cw), carh = fmax(4.0, 0.25 * s->ch);
        double x0 = 2.0 * s->cw + 0.08 * s->cw + 2.5 * t, y0 = 0.12 * s->ch;
        double qx = ax - x0, qy = ly - y0;
        if (qx >= 0 && qx < carw && qy >= 0 && qy < carh) {
            set3(out, 0.30, 0.035, 0.025);
            /* windows */
            if (qy > 0.12 * carh && qy < 0.45 * carh &&
                ((qx > 0.12 * carw && qx < 0.45 * carw) || (qx > 0.55 * carw && qx < 0.88 * carw)))
                set3(out, 0.015, 0.02, 0.03);
        }
        /* wheels */
        double wr = 0.16 * carh;
        for (int k = 0; k < 2; ++k) {
            double wx = x0 + (k ? 0.78 : 0.22) * carw, wy = y0 + carh;
            double dd = (ax - wx) * (ax - wx) + (ly - wy) * (ly - wy);
            if (dd < wr * wr) neutral(0.02, out);
        }
    }
    /* person: ellipse body + head, -1 px per frame along x */
    {
        double rx = fmax(2.0, 0.05 * s->cw), ry = fmax(4.0, 0.14 * s->ch);
        double pcx = 2.0 * s->cw + 0.70 * s->cw - 1.0 * t, pcy = 0.70 * s->ch;
        double dx = (ax - pcx) / rx, dy = (ly - pcy) / ry;
        if (dx * dx + dy * dy < 1.0) set3(out, 0.10, 0.07, 0.20);
        double hr = rx * 0.85, hy = pcy - ry - hr * 0.9;
        double dd = (ax - pcx) * (ax - pcx) + (ly - hy) * (ly - hy);
        if (dd < hr * hr) set3(out, 0.33, 0.22, 0.13);
    }
}

static void scene_eval(const scene *s, double x, double y, int t, double h, double out[3])
{
    if (s->kind == SYNTH_IMAGE)
        image_eval(s, x, y, out);
    else
        chart_static(s, x, y, h, out);
    if (s->kind == SYNTH_CHART || s->motion) motion_layer(s, x, y, t, out);
}

/* --------------------------------------------------------------- render */
typedef struct render {
    const scene *s;
    int ss;                 /* supersampling per axis                              */
    double X0, Y0;          /* raw coords of fine node (0, 0)                      */
    int Wf, Hf;             /* fine grid size (global)                             */
    double *ker;            /* 2*KR+1 taps                                         */
    int KR;
    /* band job */
    int t, fi0, nrows;
    float *L, *T, *B;       /* work buffers                                        */
} render;

static void build_kernel(double sigma, double **ker, int *kr)
{
    int R = (int)ceil((0.5 + 4.0 * sigma) * SYN_FINE) + 1;
    double *k = (double *)calloc((size_t)(2 * R + 1), sizeof(double));
    *ker = k;
    *kr = R;
    if (!k) return;   /* synth_generate reports the missing kernel with the render buffers */
    double sum = 0;
    const int sub = 64;
    for (int j = -R; j <= R; ++j) {
        double acc = 0;
        for (int q = 0; q < sub; ++q) {
            double tt = (j + (q + 0.5) / sub - 0.5) / SYN_FINE;
            double g;
            if (sigma > 1e-3) {
                double a = M_SQRT2 * sigma;
                g = 0.5 * (erf((tt + 0.5) / a) - erf((tt - 0.5) / a));
            } else {
                g = fabs(tt) < 0.5 ? 1.0 : (fabs(tt) == 0.5 ? 0.5 : 0.0);
            }
            acc += g;
        }
        k[j + R] = acc / sub;
        sum += k[j + R];
    }
    for (int j = 0; j < 2 * R + 1; ++j) k[j] /= sum;
}

static void render_eval_rows(void *ctx, size_t r0, size_t r1)
{
    render *rc = (render *)ctx;
    int Lw = rc->Wf + 2 * rc->KR;
    int ss = rc->ss;
    double h = 0.5 / (SYN_FINE * ss);
    for (size_t r = r0; r < r1; ++r) {
        int gi = rc->fi0 - rc->KR + (int)r;
        double y = rc->Y0 + (double)gi / SYN_FINE;
        float *dst = rc->L + r * (size_t)Lw * 3;
        for (int j = 0; j < Lw; ++j) {
            double x = rc->X0 + (double)(j - rc->KR) / SYN_FINE;
            double acc[3] = {0, 0, 0}, v[3];
            for (int b = 0; b < ss; ++b) {
                double oy = ((b + 0.5) / ss - 0.5) / SYN_FINE;
                for (int a = 0; a < ss; ++a) {
                    double ox = ((a + 0.5) / ss - 0.5) / SYN_FINE;
                    scene_eval(rc->s, x + ox, y + oy, rc->t, h, v);
                    acc[0] += v[0];
                    acc[1] += v[1];
                    acc[2] += v[2];
                }
            }
            double inv = 1.0 / (ss * ss);
            dst[j * 3 + 0] = (float)(acc[0] * inv);
            dst[j * 3 + 1] = (float)(acc[1] * inv);
            dst[j * 3 + 2] = (float)(acc[2] * inv);
        }
    }
}

static void render_hconv_rows(void *ctx, size_t r0, size_t r1)
{
    render *rc = (render *)ctx;
    int Lw = rc->Wf + 2 * rc->KR, K = 2 * rc->KR + 1;
    for (size_t r = r0; r < r1; ++r) {
        const float *src = rc->L + r * (size_t)Lw * 3;
        float *dst = rc->T + r * (size_t)rc->Wf * 3;
        for (int j = 0; j < rc->Wf; ++j) {
            double a0 = 0, a1 = 0, a2 = 0;
            const float *p = src + (size_t)j * 3;
            for (int k = 0; k < K; ++k) {
                double w = rc->ker[k];
                a0 += w * p[k * 3 + 0];
                a1 += w * p[k * 3 + 1];
                a2 += w * p[k * 3 + 2];
            }
            dst[j * 3 + 0] = (float)a0;
            dst[j * 3 + 1] = (float)a1;
            dst[j * 3 + 2] = (float)a2;
        }
    }
}

static void render_vconv_rows(void *ctx, size_t r0, size_t r1)
{
    render *rc = (render *)ctx;
    int K = 2 * rc->KR + 1;
    size_t stride = (size_t)rc->Wf * 3;
    for (size_t r = r0; r < r1; ++r) {
        float *dst = rc->B + r * stride;
        for (size_t j = 0; j < stride; ++j) {
            double a = 0;
            const float *p = rc->T + r * stride + j;
            for (int k = 0; k < K; ++k) a += rc->ker[k] * p[(size_t)k * stride];
            dst[j] = (float)a;
        }
    }
}

/* Render fine rows [fi0, fi0+nrows) of B at scene time t into dst. */
static void render_band(render *rc, int t, int fi0, int nrows, float *dst)
{
    rc->t = t;
    rc->fi0 = fi0;
    rc->nrows = nrows;
    rc->B = dst;
    size_t lrows = (size_t)nrows + 2 * (size_t)rc->KR;
    parallel_for(lrows, 4, render_eval_rows, rc);
    parallel_for(lrows, 8, render_hconv_rows, rc);
    parallel_for((size_t)nrows, 8, render_vconv_rows, rc);
}

/* ------------------------------------------------------------ sampling */
typedef struct frame_geom {
    double dx, dy, cth, sth;     /* T_n: q -> c + R(theta)(q - c) + d  */
} frame_geom;

typedef struct sample_job {
    const render *rc;
    const float *B;              /* band fine rows start at fi0        */
    int fi0, fnrows;
    unsigned n;                  /* frame index                        */
    frame_geom g;
    double cx, cy;               /* rotation centre                    */
    uint32_t raw_w;
    int y0;                      /* first raw row of the band          */
    uint16_t *frame;
    double alpha, sigma_r;
    double exposure;             /* scene factor (synth_params.exposure) */
    double gain[3];              /* frame brightness per channel (synth_frame_photometry) */
    double offset;               /* frame offset, DN                                      */
    uint64_t seed;
} sample_job;

static void bilinear_fine(const float *B, int Wf, int nrows, double fx, double fy, float out[3])
{
    int ix = (int)floor(fx), iy = (int)floor(fy);
    double ax = fx - ix, ay = fy - iy;
    if (ix < 0) { ix = 0; ax = 0; }
    if (iy < 0) { iy = 0; ay = 0; }
    if (ix >= Wf - 1) { ix = Wf - 2; ax = 1; }
    if (iy >= nrows - 1) { iy = nrows - 2; ay = 1; }
    const float *p00 = B + ((size_t)iy * Wf + ix) * 3;
    const float *p10 = p00 + 3;
    const float *p01 = p00 + (size_t)Wf * 3;
    const float *p11 = p01 + 3;
    for (int c = 0; c < 3; ++c) {
        double top = p00[c] + (p10[c] - p00[c]) * ax;
        double bot = p01[c] + (p11[c] - p01[c]) * ax;
        out[c] = (float)(top + (bot - top) * ay);
    }
}

static double poisson_draw(rng *r, double lambda)
{
    if (lambda <= 0) return 0;
    if (lambda < 30.0) {
        double L = exp(-lambda), p = 1.0;
        int k = 0;
        do {
            ++k;
            p *= rng_uniform(r);
        } while (p > L && k < 1000);
        return (double)(k - 1);
    }
    double v = lambda + sqrt(lambda) * rng_gauss(r);
    return v < 0 ? 0 : v;
}

static void sample_rows(void *ctx, size_t r0, size_t r1)
{
    sample_job *sj = (sample_job *)ctx;
    const render *rc = sj->rc;
    double scale = (double)(SYN_WHITE - SYN_BLACK);
    for (size_t r = r0; r < r1; ++r) {
        int v = sj->y0 + (int)r;
        uint16_t *dst = sj->frame + (size_t)v * sj->raw_w;
        for (uint32_t u = 0; u < sj->raw_w; ++u) {
            /* T^-1(u, v) = c + R(-theta)((u, v) - c - d) */
            double px = u - sj->cx - sj->g.dx, py = v - sj->cy - sj->g.dy;
            double sx = sj->cx + sj->g.cth * px + sj->g.sth * py;
            double sy = sj->cy - sj->g.sth * px + sj->g.cth * py;
            double fx = (sx - rc->X0) * SYN_FINE, fy = (sy - rc->Y0) * SYN_FINE - sj->fi0;
            float rgb[3];
            bilinear_fine(sj->B, rc->Wf, sj->fnrows, fx, fy, rgb);
            int c = (v & 1) ? ((u & 1) ? 2 : 1) : ((u & 1) ? 1 : 0);
            double S = rgb[c] * sj->exposure * sj->gain[c] * scale;
            if (S < 0) S = 0;
            rng pr;
            rng_seed(&pr, hash4(sj->seed, sj->n, (uint64_t)v, u));
            double val = sj->alpha * poisson_draw(&pr, S / sj->alpha) + sj->sigma_r * rng_gauss(&pr) +
                         SYN_BLACK + sj->offset;
            long iv = lround(val);
            if (iv < 0) iv = 0;
            if (iv > SYN_WHITE) iv = SYN_WHITE;
            dst[u] = (uint16_t)iv;
        }
    }
}

/* --------------------------------------------------------- image scene */
#ifdef Z7PS_HAVE_LIBRAW
static int load_image_scene(const char *path, scene *s, char *err, size_t err_len)
{
    libraw_data_t *lr = libraw_init(0);
    if (!lr) {
        seterr(err, err_len, "libraw_init failed");
        return -1;
    }
    int rc = libraw_open_file(lr, path);
    if (rc != LIBRAW_SUCCESS) {
        seterr(err, err_len, "%s: %s", path, libraw_strerror(rc));
        libraw_close(lr);
        return -1;
    }
    rc = libraw_unpack(lr);
    if (rc != LIBRAW_SUCCESS || !lr->rawdata.raw_image) {
        seterr(err, err_len, "%s: unpack failed (%s)", path, libraw_strerror(rc));
        libraw_close(lr);
        return -1;
    }
    int vw = lr->sizes.width, vh = lr->sizes.height;
    int lm = lr->sizes.left_margin, tm = lr->sizes.top_margin;
    size_t pitch = lr->sizes.raw_pitch / 2;
    const uint16_t *raw = lr->rawdata.raw_image;
    double blk[4], maxv = lr->color.maximum;
    for (int c = 0; c < 4; ++c) blk[c] = (double)lr->color.black + lr->color.cblack[c];
    int bw = vw / 2, bh = vh / 2;
    s->img = (float *)malloc((size_t)bw * bh * 3 * sizeof(float));
    if (!s->img) {
        seterr(err, err_len, "out of memory for the image scene");
        libraw_close(lr);
        return -1;
    }
    /* colour of each site of the first quad (pattern repeats every 2 px) */
    int qc[2][2];
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) qc[j][i] = libraw_COLOR(lr, j, i);
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            double acc[3] = {0, 0, 0};
            int cnt[3] = {0, 0, 0};
            for (int j = 0; j < 2; ++j) {
                for (int i = 0; i < 2; ++i) {
                    int row = by * 2 + j, colp = bx * 2 + i;
                    int c4 = qc[j][i];
                    double v = raw[(size_t)(row + tm) * pitch + (size_t)(colp + lm)];
                    double nv = (v - blk[c4 & 3]) / (maxv - blk[c4 & 3]);
                    int c = (c4 == 3) ? 1 : c4;
                    if (c < 0 || c > 2) c = 1;
                    acc[c] += nv;
                    cnt[c]++;
                }
            }
            float *p = s->img + ((size_t)by * bw + bx) * 3;
            for (int c = 0; c < 3; ++c) {
                double v = cnt[c] ? acc[c] / cnt[c] : 0.0;
                p[c] = (float)clampd(v, 0.0, 1.0);
            }
        }
    }
    s->iw = bw;
    s->ih = bh;
    /* the scene keeps the image's camera RGB, so its as-shot white balance applies */
    const float *cm = lr->color.cam_mul;
    if (cm[0] > 0 && cm[1] > 0 && cm[2] > 0) {
        s->wb_r = clampd(cm[0] / cm[1], 0.1, 16.0);
        s->wb_b = clampd(cm[2] / cm[1], 0.1, 16.0);
    }
    libraw_close(lr);
    return 0;
}
#endif

/* ----------------------------------------------------------------- API */
void synth_default(synth_params *p)
{
    memset(p, 0, sizeof *p);
    p->scene = SYNTH_CHART;
    p->frames = 16;
    p->pattern = SYNTH_PIXELSHIFT;
    p->jitter_px = 0.03;
    p->handheld_px = 3.0;
    p->rotation_deg = 0.0;
    p->psf_sigma_px = 0.35;
    p->iso = 64;
    p->motion = 0;
    p->seed = 1;
}

void synth_frame_photometry(const synth_params *p, unsigned n, double gain[3], double *offset_dn)
{
    gain[0] = gain[1] = gain[2] = 1.0;
    *offset_dn = 0.0;
    if (!p || n == 0) return;
    /* own stream per frame: the draws do not move the displacements or the noise */
    rng r;
    rng_seed(&r, hash4(((uint64_t)p->seed << 4) ^ 0xf11cull, n, 0x9a17ull, 0));
    double common = 1.0 + p->gain_jitter * (2.0 * rng_uniform(&r) - 1.0);
    for (int c = 0; c < 3; ++c) gain[c] = common * (1.0 + p->gain_jitter_colour * (2.0 * rng_uniform(&r) - 1.0));
    *offset_dn = p->offset_jitter_dn * (2.0 * rng_uniform(&r) - 1.0);
}

void synth_truth_free(synth_truth *t)
{
    if (!t) return;
    free(t->rgb);
    free(t->motion_mask);
    free(t->rgb_bl);
    t->rgb = 0;
    t->motion_mask = 0;
    t->rgb_bl = 0;
}

/* Separable sampled-Gaussian blur of a band of fine rows (edge-clamped), for the
 * band-limited truth. src and dst are nrows x Wf x 3; tmp the same size. */
typedef struct blur_job {
    const float *src;
    float *tmp, *dst;
    int Wf, nrows, R;
    const double *k;
} blur_job;

static void blur_h_rows(void *ctx, size_t r0, size_t r1)
{
    blur_job *bj = (blur_job *)ctx;
    for (size_t r = r0; r < r1; ++r) {
        const float *s = bj->src + r * (size_t)bj->Wf * 3;
        float *d = bj->tmp + r * (size_t)bj->Wf * 3;
        for (int j = 0; j < bj->Wf; ++j)
            for (int c = 0; c < 3; ++c) {
                double a = 0;
                for (int k = -bj->R; k <= bj->R; ++k) {
                    int jj = j + k;
                    if (jj < 0) jj = 0;
                    if (jj > bj->Wf - 1) jj = bj->Wf - 1;
                    a += bj->k[k + bj->R] * s[(size_t)jj * 3 + c];
                }
                d[(size_t)j * 3 + c] = (float)a;
            }
    }
}

static void blur_v_rows(void *ctx, size_t r0, size_t r1)
{
    blur_job *bj = (blur_job *)ctx;
    size_t stride = (size_t)bj->Wf * 3;
    for (size_t r = r0; r < r1; ++r) {
        float *d = bj->dst + r * stride;
        for (size_t j = 0; j < stride; ++j) {
            double a = 0;
            for (int k = -bj->R; k <= bj->R; ++k) {
                int rr = (int)r + k;
                if (rr < 0) rr = 0;
                if (rr > bj->nrows - 1) rr = bj->nrows - 1;
                a += bj->k[k + bj->R] * bj->tmp[(size_t)rr * stride + j];
            }
            d[j] = (float)a;
        }
    }
}

static void free_frames(burst *b)
{
    for (unsigned n = 0; n < PS_MAX_FRAMES; ++n) {
        free(b->memory[n]);
        b->memory[n] = 0;
    }
}

int synth_generate(const synth_params *p, unsigned scale, burst *out, synth_truth *truth,
                   char *err, size_t err_len)
{
    if (!p || !out) {
        seterr(err, err_len, "synth_generate: null argument");
        return -1;
    }
    memset(out, 0, sizeof *out);
    if (truth) memset(truth, 0, sizeof *truth);
    if (p->frames < 1 || p->frames > PS_MAX_FRAMES) {
        seterr(err, err_len, "frames must be 1..%d", PS_MAX_FRAMES);
        return -1;
    }
    if (truth && (scale < 1 || scale > 4)) {
        seterr(err, err_len, "scale must be 1..4");
        return -1;
    }
    if (p->scene != SYNTH_CHART && p->scene != SYNTH_IMAGE) {
        seterr(err, err_len, "unknown scene %d", p->scene);
        return -1;
    }

    if (p->exposure < 0 || p->exposure > 1024.0) {
        seterr(err, err_len, "exposure must be 0..1024");
        return -1;
    }
    const double ex = p->exposure > 0 ? p->exposure : 1.0;
    if (p->gain_jitter < 0 || p->gain_jitter > 0.5 || p->gain_jitter_colour < 0 || p->gain_jitter_colour > 0.5 ||
        p->offset_jitter_dn < 0 || p->offset_jitter_dn > 1000.0) {
        seterr(err, err_len, "gain jitter must be 0..0.5, offset jitter 0..1000 DN");
        return -1;
    }

    scene s;
    memset(&s, 0, sizeof s);
    s.kind = p->scene;
    s.wb_r = SYN_WB_R;
    s.wb_b = SYN_WB_B;
    s.motion = p->motion ? 1 : 0;
    s.frames = p->frames;
    s.seed = ((uint64_t)p->seed << 1) ^ 0x5eedull;
    scene_init_patches(&s);

    if (s.kind == SYNTH_IMAGE) {
        if (!p->image_path) {
            seterr(err, err_len, "SYNTH_IMAGE needs image_path");
            return -1;
        }
#ifdef Z7PS_HAVE_LIBRAW
        if (load_image_scene(p->image_path, &s, err, err_len)) return -1;
#else
        seterr(err, err_len, "SYNTH_IMAGE needs LibRaw (built without Z7PS_HAVE_LIBRAW)");
        return -1;
#endif
    }

    /* geometry */
    uint32_t rw = p->raw_width, rh = p->raw_height, left = p->left, top = p->top,
             aw = p->width, ah = p->height;
    if (!rw || !rh || !aw || !ah) {
        if (s.kind == SYNTH_IMAGE) {
            /* one binned pixel = 0.5 raw px: the image covers iw/2 x ih/2 raw px */
            aw = ((uint32_t)(s.iw / 2) - 64u) & ~15u;
            ah = ((uint32_t)(s.ih / 2) - 64u) & ~15u;
            if (aw > 2048) aw = 2048;
            if (ah > 1360) ah = 1360;
            left = 16;
            top = 8;
            rw = aw + 32;
            rh = ah + 16;
        } else {
            rw = 8288;
            rh = 5520;
            left = 16;
            top = 8;
            aw = 8256;
            ah = 5504;
        }
    }
    if (aw < 16 || ah < 16 || left + aw > rw || top + ah > rh) {
        seterr(err, err_len, "bad geometry raw %ux%u active %u,%u %ux%u", rw, rh, left, top, aw, ah);
        free(s.img);
        return -1;
    }
    s.left = left;
    s.top = top;
    s.width = aw;
    s.height = ah;
    s.cw = aw / 4.0;
    s.ch = ah / 3.0;
    s.m = fmin(s.cw, s.ch);
    s.zy0 = top + 2.0 * s.ch;
    s.zy1 = top + 3.0 * s.ch;
    s.acx = left + (aw - 1) * 0.5;
    s.acy = top + (ah - 1) * 0.5;
    if (s.kind == SYNTH_IMAGE) {
        double k = 2.0;
        double kx = (double)s.iw / (aw + 16.0), ky = (double)s.ih / (ah + 16.0);
        if (kx < k) k = kx;
        if (ky < k) k = ky;
        s.ik = k;
        s.icx = (s.iw - 1) * 0.5;
        s.icy = (s.ih - 1) * 0.5;
        if (k < 2.0)
            fprintf(stderr, "synth: image scene magnified (%.3f binned px per raw px, < 2): less "
                            "detail than the sensor\n", k);
    }

    size_t frame_px = (size_t)rw * rh;
    double total_gb = (double)frame_px * 2.0 * p->frames / 1e9;
    if (total_gb > 1.0)
        fprintf(stderr, "synth: warning: %u frames of %ux%u need %.2f GB of RAM\n", p->frames, rw, rh,
                total_gb);

    /* displacements */
    frame_geom geo[PS_MAX_FRAMES];
    {
        rng r;
        rng_seed(&r, ((uint64_t)p->seed << 8) ^ 0xd15bull);
        for (unsigned n = 0; n < p->frames; ++n) {
            double dx = 0, dy = 0, th = 0;
            int32_t ndx = 0, ndy = 0;
            if (p->pattern == SYNTH_PIXELSHIFT) {
                nominal_shift(n, p->frames, &ndx, &ndy);
                dx = ndx / 256.0;
                dy = ndy / 256.0;
                double jx = rng_gauss(&r), jy = rng_gauss(&r);
                if (n > 0) {
                    dx += p->jitter_px * jx;
                    dy += p->jitter_px * jy;
                }
            } else {
                double ux = rng_uniform(&r), uy = rng_uniform(&r), ut = rng_uniform(&r);
                if (n > 0) {
                    dx = (2 * ux - 1) * p->handheld_px;
                    dy = (2 * uy - 1) * p->handheld_px;
                    th = (2 * ut - 1) * p->rotation_deg * M_PI / 180.0;
                }
            }
            geo[n].dx = dx;
            geo[n].dy = dy;
            geo[n].cth = cos(th);
            geo[n].sth = sin(th);
            out->nominal_dx_q8[n] = ndx;
            out->nominal_dy_q8[n] = ndy;
            out->truth_dx_q8[n] = (int32_t)lround(dx * 256.0);
            out->truth_dy_q8[n] = (int32_t)lround(dy * 256.0);
        }
        out->truth_valid = 1;
    }

    /* margin: largest distance between a raw pixel and its scene position */
    double maxd = 0;
    {
        double hx = fmax(s.acx, rw - s.acx), hy = fmax(s.acy, rh - s.acy);
        double hd = sqrt(hx * hx + hy * hy);
        for (unsigned n = 0; n < p->frames; ++n) {
            double d = sqrt(geo[n].dx * geo[n].dx + geo[n].dy * geo[n].dy) +
                       hd * (fabs(geo[n].sth) + (1.0 - geo[n].cth));
            if (d > maxd) maxd = d;
        }
    }
    int M = (int)ceil(maxd) + 3;

    /* frame metadata and memory */
    double alpha = 0.35 * (p->iso ? p->iso : 64) / 64.0;
    double iso_c = clampd((double)(p->iso ? p->iso : 64), 32.0, 204800.0);
    double sigma_r = exp(log(1.6) + (log(6.0) - log(1.6)) * (log(iso_c) - log(64.0)) /
                                        (log(6400.0) - log(64.0)));
    out->frames = p->frames;
    out->from_files = 0;
    for (unsigned n = 0; n < p->frames; ++n) {
        ps_frame_info *fi = &out->info[n];
        fi->raw_width = rw;
        fi->raw_height = rh;
        fi->left = left;
        fi->top = top;
        fi->width = aw;
        fi->height = ah;
        for (int c = 0; c < 4; ++c) fi->black[c] = SYN_BLACK;
        fi->white = SYN_WHITE;
        fi->wb_q10[0] = (uint32_t)lround(s.wb_r * 1024);
        fi->wb_q10[1] = 1024;
        fi->wb_q10[2] = 1024;
        fi->wb_q10[3] = (uint32_t)lround(s.wb_b * 1024);
        fi->iso = p->iso ? p->iso : 64;
        fi->exposure_num = 1;
        fi->exposure_den = 125;
        if (p->pattern == SYNTH_PIXELSHIFT) {
            fi->recorded_dx_q8 = out->nominal_dx_q8[n];
            fi->recorded_dy_q8 = out->nominal_dy_q8[n];
            fi->recorded_valid = 1;
        }
        fi->orientation = 1;
        nef_meta *nm = &out->meta[n];
        nm->info = *fi;
        nm->compression = NEF_PACKED14;
        snprintf(nm->make, sizeof nm->make, "NIKON CORPORATION");
        snprintf(nm->model, sizeof nm->model, "NIKON Z 7_2");
        nm->exposure_time.n = 1;
        nm->exposure_time.d = 125;
        nm->cfa[0] = 0;
        nm->cfa[1] = 1;
        nm->cfa[2] = 1;
        nm->cfa[3] = 2;
        out->memory[n] = (uint16_t *)malloc(frame_px * sizeof(uint16_t));
        if (!out->memory[n]) {
            seterr(err, err_len, "out of memory for frame %u (%zu bytes)", n, frame_px * 2);
            free_frames(out);
            free(s.img);
            return -1;
        }
    }

    uint32_t ow = 0, oh = 0;
    uint8_t *rawmask = 0;
    if (truth) {
        ow = aw * scale;
        oh = ah * scale;
        truth->width = ow;
        truth->height = oh;
        truth->scale = scale;
        truth->rgb = (uint16_t *)malloc((size_t)ow * oh * 3 * sizeof(uint16_t));
        truth->motion_mask = (uint8_t *)calloc((size_t)ow * oh, 1);
        rawmask = (uint8_t *)calloc((size_t)ow * oh, 1);
        if (p->truth_bl_sigma_out > 0)
            truth->rgb_bl = (uint16_t *)malloc((size_t)ow * oh * 3 * sizeof(uint16_t));
        if (!truth->rgb || !truth->motion_mask || !rawmask ||
            (p->truth_bl_sigma_out > 0 && !truth->rgb_bl)) {
            seterr(err, err_len, "out of memory for the ground truth");
            synth_truth_free(truth);
            free(rawmask);
            free_frames(out);
            free(s.img);
            return -1;
        }
    }

    /* fine grid and band plan */
    render rc;
    memset(&rc, 0, sizeof rc);
    rc.s = &s;
    rc.X0 = -M;
    rc.Y0 = -M;
    rc.Wf = (int)((rw - 1 + 2 * M) * SYN_FINE) + 1;
    rc.Hf = (int)((rh - 1 + 2 * M) * SYN_FINE) + 1;
    build_kernel(p->psf_sigma_px > 0 ? p->psf_sigma_px : 0.0, &rc.ker, &rc.KR);
    double fine_total = (double)rc.Wf * rc.Hf;
    rc.ss = (s.kind == SYNTH_CHART && fine_total < 80e6) ? 2 : 1;

    size_t row_bytes = (size_t)rc.Wf * 3 * sizeof(float) * SYN_FINE; /* per raw row of B */
    size_t band_budget = 96u << 20;
    int band = (int)(band_budget / row_bytes);
    if (band < 16) band = 16;
    if (band > (int)rh) band = (int)rh;
    int max_frows = (band - 1 + 2 * M) * SYN_FINE + 2;
    size_t lrows_max = (size_t)max_frows + 2 * (size_t)rc.KR;
    size_t Lw = (size_t)rc.Wf + 2 * (size_t)rc.KR;
    rc.L = (float *)malloc(lrows_max * Lw * 3 * sizeof(float));
    rc.T = (float *)malloc(lrows_max * (size_t)rc.Wf * 3 * sizeof(float));
    float *B0 = (float *)malloc((size_t)max_frows * rc.Wf * 3 * sizeof(float));
    float *Bn = s.motion ? (float *)malloc((size_t)max_frows * rc.Wf * 3 * sizeof(float)) : 0;
    float *Bbl = (truth && truth->rgb_bl) ? (float *)malloc((size_t)max_frows * rc.Wf * 3 * sizeof(float)) : 0;
    /* band-limit kernel on the fine grid: sigma in fine px = sigma_out / scale * SYN_FINE */
    double blk[64];
    int blR = 0;
    if (Bbl) {
        double sf = p->truth_bl_sigma_out / scale * SYN_FINE, sum = 0;
        blR = (int)ceil(4.0 * sf);
        if (blR > 31) blR = 31;
        for (int k = -blR; k <= blR; ++k) sum += blk[k + blR] = exp(-0.5 * k * k / (sf * sf));
        for (int k = 0; k <= 2 * blR; ++k) blk[k] /= sum;
    }
    if (!rc.ker || !rc.L || !rc.T || !B0 || (s.motion && !Bn) || (truth && truth->rgb_bl && !Bbl)) {
        seterr(err, err_len, "out of memory for the render buffers");
        free(rc.L);
        free(rc.T);
        free(B0);
        free(Bn);
        free(Bbl);
        free(rc.ker);
        if (truth) synth_truth_free(truth);
        free(rawmask);
        free_frames(out);
        free(s.img);
        return -1;
    }

    double Kraw = (double)rc.KR / SYN_FINE + 1.0;
    for (int y0 = 0; y0 < (int)rh; y0 += band) {
        int y1 = y0 + band;
        if (y1 > (int)rh) y1 = (int)rh;
        /* fine rows covering raw rows [y0 - M, y1 - 1 + M] */
        int fi0 = (int)((y0 - M - rc.Y0) * SYN_FINE);
        int fi1 = (int)((y1 - 1 + M - rc.Y0) * SYN_FINE) + 2;
        if (fi0 < 0) fi0 = 0;
        if (fi1 > rc.Hf) fi1 = rc.Hf;
        int nrows = fi1 - fi0;
        render_band(&rc, 0, fi0, nrows, B0);
        double by0 = rc.Y0 + (double)fi0 / SYN_FINE, by1 = rc.Y0 + (double)(fi1 - 1) / SYN_FINE;
        int need_motion = s.motion && by1 >= s.zy0 - Kraw && by0 <= s.zy1 + Kraw;

        /* truth rows of this band */
        uint32_t i0 = 0, i1 = 0;
        if (truth) {
            double a = ((double)y0 - top) * scale, b = ((double)y1 - top) * scale;
            i0 = a <= 0 ? 0 : (uint32_t)ceil(a);
            i1 = b <= 0 ? 0 : (uint32_t)ceil(b);
            if (i0 > oh) i0 = oh;
            if (i1 > oh) i1 = oh;
            if (Bbl) {
                /* rc.T is free until the next render_band */
                blur_job bj = {B0, rc.T, Bbl, rc.Wf, nrows, blR, blk};
                parallel_for((size_t)nrows, 8, blur_h_rows, &bj);
                parallel_for((size_t)nrows, 8, blur_v_rows, &bj);
            }
            for (uint32_t i = i0; i < i1; ++i) {
                double y = top + (double)i / scale;
                double fy = (y - rc.Y0) * SYN_FINE - fi0;
                for (uint32_t j = 0; j < ow; ++j) {
                    double x = left + (double)j / scale;
                    float v[3];
                    bilinear_fine(B0, rc.Wf, nrows, (x - rc.X0) * SYN_FINE, fy, v);
                    uint16_t *o = truth->rgb + ((size_t)i * ow + j) * 3;
                    for (int c = 0; c < 3; ++c) {
                        double q = clampd(v[c] * ex, 0.0, 1.0) * 65535.0;
                        o[c] = (uint16_t)lround(q);
                    }
                    if (Bbl) {
                        bilinear_fine(Bbl, rc.Wf, nrows, (x - rc.X0) * SYN_FINE, fy, v);
                        o = truth->rgb_bl + ((size_t)i * ow + j) * 3;
                        for (int c = 0; c < 3; ++c) o[c] = (uint16_t)lround(clampd(v[c] * ex, 0.0, 1.0) * 65535.0);
                    }
                }
            }
        }

        for (unsigned n = 0; n < p->frames; ++n) {
            const float *src = B0;
            if (need_motion && n > 0) {
                render_band(&rc, (int)n, fi0, nrows, Bn);
                src = Bn;
                if (truth) {
                    for (uint32_t i = i0; i < i1; ++i) {
                        double y = top + (double)i / scale;
                        if (y < s.zy0 - Kraw || y > s.zy1 + Kraw) continue;
                        double fy = (y - rc.Y0) * SYN_FINE - fi0;
                        for (uint32_t j = 0; j < ow; ++j) {
                            double fx = (left + (double)j / scale - rc.X0) * SYN_FINE;
                            float a[3], b[3];
                            bilinear_fine(B0, rc.Wf, nrows, fx, fy, a);
                            bilinear_fine(Bn, rc.Wf, nrows, fx, fy, b);
                            for (int c = 0; c < 3; ++c) {
                                float ref = fmaxf(fabsf(a[c]), fabsf(b[c]));
                                if (fabsf(a[c] - b[c]) > 0.01f * ref + 1e-4f) {
                                    rawmask[(size_t)i * ow + j] = 255;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            sample_job sj;
            sj.rc = &rc;
            sj.B = src;
            sj.fi0 = fi0;
            sj.fnrows = nrows;
            sj.n = n;
            sj.g = geo[n];
            sj.cx = s.acx;
            sj.cy = s.acy;
            sj.raw_w = rw;
            sj.y0 = y0;
            sj.frame = out->memory[n];
            sj.alpha = alpha;
            sj.sigma_r = sigma_r;
            sj.exposure = ex;
            synth_frame_photometry(p, n, sj.gain, &sj.offset);
            sj.seed = ((uint64_t)p->seed << 16) ^ 0x4015eull;
            /* the band render functions read rc.B only during render_band, so reuse is safe */
            parallel_for((size_t)(y1 - y0), 4, sample_rows, &sj);
        }
    }

    /* motion mask: dilate the difference map by 2 output px (5 x 5 max) */
    if (truth) {
        uint8_t *tmp = (uint8_t *)calloc((size_t)ow * oh, 1);
        if (tmp) {
            for (uint32_t i = 0; i < oh; ++i) {
                for (uint32_t j = 0; j < ow; ++j) {
                    uint8_t mx = 0;
                    for (int k = -2; k <= 2 && !mx; ++k) {
                        int jj = (int)j + k;
                        if (jj >= 0 && jj < (int)ow) mx = rawmask[(size_t)i * ow + (size_t)jj];
                    }
                    tmp[(size_t)i * ow + j] = mx;
                }
            }
            for (uint32_t i = 0; i < oh; ++i) {
                for (uint32_t j = 0; j < ow; ++j) {
                    uint8_t mx = 0;
                    for (int k = -2; k <= 2 && !mx; ++k) {
                        int ii = (int)i + k;
                        if (ii >= 0 && ii < (int)oh) mx = tmp[(size_t)ii * ow + j];
                    }
                    truth->motion_mask[(size_t)i * ow + j] = mx;
                }
            }
            free(tmp);
        } else {
            memcpy(truth->motion_mask, rawmask, (size_t)ow * oh);
        }
    }

    free(rawmask);
    free(rc.L);
    free(rc.T);
    free(B0);
    free(Bn);
    free(Bbl);
    free(rc.ker);
    free(s.img);
    return 0;
}
