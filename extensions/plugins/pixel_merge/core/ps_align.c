/* SPDX-License-Identifier: MIT */
/*
 * ps_align.c: pass 1 of the merge, a displacement field per frame (DESIGN.md "Pass 1").
 *
 * Freestanding, integer only: no float, no runtime '/' or '%', no libc, no statics.
 *
 * Fixed-point formats used in this file
 * -------------------------------------
 *   S        green-quad signal, int16: S = g1 + g2 - black[G1] - black[G2], i.e. twice the
 *            black-subtracted green-quad value G of DESIGN.md (keeps the half DN).
 *            Quad (qx, qy) covers raw (ox + 2qx .. +1, oy + 2qy .. +1); its green centroid is
 *            at raw (ox + 2qx + 0.5, oy + 2qy + 0.5). ox/oy = active-area origin (even).
 *   g        reference gradients, int32: central differences S(x+1) - S(x-1) (= 2 dS/dqx).
 *   H        ICA Hessian sums of g*g^T over a patch, int64.
 *   H^-1     stored as three int32 mantissas m (|m| < 2^30) and one exponent E:
 *            H^-1 = m * 2^-E. Built with ONE ps_udiv64 per node.
 *   r        ICA residual, warped frame minus reference, S units in Q6 (int32).
 *   b        sum g * r, int64.
 *   V        node displacement in quad px, Q10 (int32). raw Q8 = V / 2.
 *   W        warp positions, quad px Q8. Bilinear warping, weights Q8. To cancel the
 *            phase error of interpolation (identical for bilinear and Catmull-Rom; about
 *            0.05 raw px at a 10 raw px period for a 1/4 quad px fraction), BOTH images are
 *            warped: the reference at s and the frame at V + s with
 *            s = (1/2 - frac(V)) / 2, so the two fractions add up to 1/2 and the two
 *            interpolation phase errors are (almost) equal and cancel in the residual.
 *   d        displacements in raw px Q8 (int32), as in ps_field.
 *   conf     Q12 (4096 = 1).
 *   A        affine slopes Q24 inside ps_align (Q16 in ps_field.affine_q16, reporting
 *            only), translation Q8 raw px; d = A (q - c) + t with c = (left + width/2,
 *            top + height/2). The fit demeans on the weighted node centroid (ps_affine_fit).
 *   noise    var(x) = alpha x + beta on black-subtracted 14-bit DN, alpha Q16, beta Q8.
 *   gain     frame brightness gain reference / frame per CFA site, Q16 (65536 = 1), from the
 *            median of 64 x 64 raw px block-mean ratios (Q14 per block; DESIGN.md "Pass 1",
 *            RESULTS.md "Frame brightness").
 *
 * Field storage: ps_field.dx_q8 points 8 int32 words into its allocation; the hidden header
 * words dx_q8[-8..-1] hold a magic, the node (0,0) raw position (left, top) and the affine
 * centre, so ps_field_eval() can work from raw coordinates (ps_field has no origin member).
 * Fields built elsewhere must use ps_field_alloc() (declared in ps_internal.h).
 */
#include "ps_internal.h"

enum {
    PSA_MAGIC = 0x50534644,      /* 'PSFD' */
    PSA_HDR = 8,                 /* hidden header words before dx_q8 */
    PSA_CHUNK_Q = 4,             /* quad rows per read call (8 raw rows) */
    PSA_NBINS = 64,              /* noise-model brightness bins */
    PSA_TILE = 16,               /* coarse tile in thumbnail px */
    PSA_TILT_T2 = 59,            /* (0.03 raw px)^2 in Q16: precision floor for weights */
    PSA_E2_MAX = 655,            /* (0.10 raw px)^2 in Q16: max predicted node error */
    PSA_IRLS_ITERS = 8,
    PSA_PHYS_K = 4,              /* cap of the alignment noise: 4 x the profile (psa_node_conf) */
    PSA_MERGE_K = 4,             /* cap of the merge noise slope: 4 x the profile (psa_noise_cap) */
    /* Frame brightness (psa_gain_*): per block of 32 x 32 quads (64 x 64 raw px, every quad
     * of every 2nd quad row: 512 quads) the mean of each colour (R, G1 + G2, B); the gain of a
     * frame is the median over blocks of reference mean / frame mean. */
    PSA_GB_SHIFT = 5,            /* block size 32 quads                                      */
    PSA_G_LO = 128 << 2,         /* usable block: reference mean at least 128 DN (Q2) ...    */
    PSA_G_LO_F = 64 << 2,        /* ... and frame mean at least 64 DN, no clipped sample     */
    PSA_G_DEAD = 131,            /* |gain - 1| below 0.2 % (Q16) is taken as 1               */
    PSA_G_BLOCKS = 32,           /* a colour's gain needs 32 usable blocks (else 1)           */
    PSA_G_RUN_DEAD = 328,        /* running green gain of the node search: beyond 0.5 % (Q16) */
    PSA_G_MIN = 32768,           /* gain range 0.5 .. 2 (Q16)                                 */
    PSA_G_MAX = 131072,
    PSA_W_GSUM = 8,              /* per quad of the block sums (every 2nd quad row)          */
    /* Cooperative scheduling (psa_poll): work as an estimate of cortex-a7 instructions
     * (emulator profile, rounded up); hal.yield and hal.cancelled run once per PSA_POLL_WORK
     * of it, besides once per node row. */
    PSA_POLL_WORK = 1 << 24,
    PSA_W_CONVERT = 64,          /* per quad converted into the ring                       */
    PSA_W_BIN = 16,              /* per noise block and brightness bin, psa_noise_estimate */
    PSA_W_COARSE = 1 << 20,      /* per node, psa_coarse (handheld)                        */
    PSA_W_MATCH = 1 << 19,       /* per node, psa_match_node                               */
    PSA_W_MATCH_HH = 1 << 21,    /* per node, psa_match_node with the handheld search      */
};

/* ------------------------------------------------------------------ helpers */

PS_INLINE int32_t psa_bits64(uint64_t v) { return 64 - (int32_t)ps_clz64(v); }
PS_INLINE uint64_t psa_abs64(int64_t v) { return v < 0 ? (uint64_t)(-v) : (uint64_t)v; }
PS_INLINE size_t psa_al(size_t b) { return ((b + 63u) & ~(size_t)63u) + 64u; }

/* round(num * 2^sh / den), den > 0, saturated to int32. */
static int32_t psa_div_shift(int64_t num, int64_t den, int32_t sh)
{
    if (den <= 0) return 0;
    int neg = num < 0;
    uint64_t un = psa_abs64(num), ud = (uint64_t)den;
    if (!un) return 0;
    while (sh > 0 && un < ((uint64_t)1 << 61)) { un <<= 1; --sh; }
    while (sh > 0) { ud >>= 1; --sh; if (!ud) return neg ? INT32_MIN + 1 : INT32_MAX; }
    while (sh < 0 && ud < ((uint64_t)1 << 61)) { ud <<= 1; ++sh; }
    while (sh < 0) { un >>= 1; ++sh; }
    uint64_t q = ps_udiv64(un + (ud >> 1), ud);
    if (q > 0x7fffffffu) q = 0x7fffffffu;
    return neg ? -(int32_t)q : (int32_t)q;
}

/* k-th smallest of v[0..n) (v is permuted). n > 0. */
static int32_t psa_select(int32_t *v, uint32_t n, uint32_t k)
{
    uint32_t lo = 0, hi = n - 1;
    if (k >= n) k = n - 1;
    while (lo < hi) {
        int32_t pivot = v[lo + ((hi - lo) >> 1)];
        uint32_t i = lo, j = hi;
        for (;;) {
            while (v[i] < pivot) ++i;
            while (v[j] > pivot) --j;
            if (i >= j) break;
            int32_t t = v[i]; v[i] = v[j]; v[j] = t;
            ++i; --j;
        }
        if (k <= j) hi = j; else lo = j + 1;
    }
    return v[k];
}

/* -------------------------------------------------------------- geometry */

typedef struct psa_geom {
    int32_t left, top, width, height;
    int32_t ox, oy, qw, qh;
    int32_t P, W2;               /* patch, patch stride with a 2-px border (P + 4) */
    int32_t step, nx, ny, n;
    int32_t sf, margin;
    int32_t handheld, rt, tw, th;
    int32_t ring_h;
    int32_t bw, bh;
    int32_t raw_width;
    int32_t cx, cy;
} psa_geom;

static int psa_geometry(const ps_params *p, const ps_frame_info *info, psa_geom *g)
{
    ps_zero(g, sizeof(*g));
    if (!p || !info) return 1;
    if (info->width < 64u || info->height < 64u) return 1;
    if (info->raw_width > 65535u || info->raw_height > 65535u) return 1;
    if (info->left + info->width > info->raw_width) return 1;
    if (info->top + info->height > info->raw_height) return 1;
    g->left = (int32_t)info->left;
    g->top = (int32_t)info->top;
    g->width = (int32_t)info->width;
    g->height = (int32_t)info->height;
    g->raw_width = (int32_t)info->raw_width;
    g->ox = g->left + (g->left & 1);
    g->oy = g->top + (g->top & 1);
    g->qw = (g->left + g->width - g->ox) >> 1;
    g->qh = (g->top + g->height - g->oy) >> 1;

    int32_t P = p->patch ? (int32_t)p->patch : 32;
    P &= ~1;
    int32_t pmax = ps_min32(g->qw, g->qh) - 8;
    pmax &= ~1;
    if (P > pmax) P = pmax;
    if (P > 128) P = 128;
    if (P < 8) return 1;
    g->P = P;
    g->W2 = P + 4;

    int32_t step = p->grid_step ? (int32_t)p->grid_step : 512;
    if (step < 16) step = 16;
    g->step = step;
    g->nx = (int32_t)ps_udiv32((uint32_t)(g->width + step - 1), (uint32_t)step) + 1;
    g->ny = (int32_t)ps_udiv32((uint32_t)(g->height + step - 1), (uint32_t)step) + 1;
    g->n = g->nx * g->ny;

    /* coarse offsets live in int8 (cdx/cdy): keep rt = ((search + 3) >> 2) + 1 <= 127 */
    int32_t search = ps_min32((int32_t)p->search, 500);
    g->handheld = search > 4;
    if (g->handheld) {
        g->rt = ((search + 3) >> 2) + 1;
        g->tw = g->qw >> 2;
        g->th = g->qh >> 2;
        if (g->tw < 2 * PSA_TILE || g->th < 2 * PSA_TILE) {
            g->handheld = 0;
            g->rt = g->tw = g->th = 0;
        }
    }
    g->sf = g->handheld ? 4 : ps_min32(search, 4);
    g->margin = g->sf + 5;
    int32_t rh;
    if (g->handheld)
        rh = P + 2 * (g->margin + 8) + 2 + 8 * g->rt + 4 * (PSA_TILE >> 1) + 24;
    else
        rh = P + 2 * g->margin + 2;
    if (rh > g->qh) rh = g->qh;
    g->ring_h = rh;
    g->bw = g->qw >> 4;
    g->bh = g->qh >> 4;
    g->cx = g->left + (g->width >> 1);
    g->cy = g->top + (g->height >> 1);
    return 0;
}

/* Patch origin (quad coordinates) of node i (column) or j (row). */
static int32_t psa_patch_x0(const psa_geom *g, int32_t i)
{
    int32_t x = ps_min32(g->left + i * g->step, g->left + g->width - 1);
    int32_t cq = (x - g->ox) >> 1;
    return ps_clamp32(cq - (g->P >> 1), 2, g->qw - g->P - 2);
}

static int32_t psa_patch_y0(const psa_geom *g, int32_t j)
{
    int32_t y = ps_min32(g->top + j * g->step, g->top + g->height - 1);
    int32_t cq = (y - g->oy) >> 1;
    return ps_clamp32(cq - (g->P >> 1), 2, g->qh - g->P - 2);
}

/* ---------------------------------------------------------- memory plan */

typedef struct psa_node {
    int32_t m[3];               /* H^-1 mantissas xx, xy, yy */
    int32_t e;                  /* H^-1 exponent */
    int32_t lam;                /* lambda_min mantissa ... */
    int32_t lam_sh;             /* ... times 2^lam_sh */
    int32_t sum_s;              /* sum of S over the patch */
    uint32_t gm2_q8;            /* mean |g|^2 over the patch, Q8 */
    uint32_t sig2_q8;           /* expected residual variance (S^2), Q8 */
    uint16_t conf_tex;          /* Q12, 0 = no texture */
    uint16_t pad;
} psa_node;

static size_t psa_persistent_bytes(const psa_geom *g, unsigned frames)
{
    size_t n = (size_t)g->n;
    size_t per = psa_al((n + PSA_HDR) * 4u) + psa_al(n * 4u) + psa_al(n * 2u);
    return psa_al(sizeof(ps_state)) + per * frames;
}

static size_t psa_scratch_bytes(const psa_geom *g)
{
    size_t n = (size_t)g->n;
    size_t s = 0;
    s += psa_al(n * sizeof(psa_node));
    s += psa_al(n * (size_t)g->W2 * (size_t)g->W2 * 2u);
    s += psa_al((size_t)2 * PSA_CHUNK_Q * (size_t)g->raw_width * 2u);
    s += psa_al((size_t)g->ring_h * (size_t)g->qw * 2u);
    s += psa_al(((size_t)(g->P + 1) * (size_t)g->P + (size_t)(2 * g->P + 5) * (size_t)(g->P + 2)) * 4u);
    size_t bw = (size_t)(g->bw ? g->bw : 1), nb = (size_t)(g->bw * g->bh ? g->bw * g->bh : 1);
    s += psa_al(bw * 4u) * 3u + psa_al(bw * 8u) + psa_al(bw) + psa_al((size_t)g->qw * 2u);
    s += psa_al(nb * 4u) + psa_al(nb * 2u) + psa_al(nb * 4u);
    s += psa_al((size_t)PSA_NBINS * 8u) * 2u;    /* bin_x bin_v */
    s += psa_al(n * 4u) * 9u;                   /* mdx mdy mconf w t1 t2 rx ry fw */
    {                                           /* brightness blocks: gacc gclip gref */
        size_t gbw = (size_t)(g->qw >> PSA_GB_SHIFT), gbh = (size_t)(g->qh >> PSA_GB_SHIFT);
        s += psa_al((gbw ? gbw : 1u) * 12u) + psa_al(gbw ? gbw : 1u) + psa_al((gbw * gbh ? gbw * gbh : 1u) * 6u);
    }
    if (g->handheld) {
        size_t tsz = (size_t)g->tw * (size_t)g->th * 2u;
        s += psa_al(tsz) * 2u + psa_al((size_t)g->tw * 4u);
        s += psa_al(n) * 3u;
        s += psa_al((size_t)(2 * g->rt + 1) * 4u) * 2u;
    }
    return s + 256u;
}

size_t ps_align_memory(const ps_params *p, unsigned frames, const ps_frame_info *info)
{
    psa_geom g;
    if (!p || !info || frames < 2u || frames > PS_MAX_FRAMES) return 0;
    unsigned ref = p->reference_frame < frames ? p->reference_frame : 0u;
    if (psa_geometry(p, &info[ref], &g)) return psa_al(sizeof(ps_state));
    return psa_persistent_bytes(&g, frames) + psa_scratch_bytes(&g);
}

/* ----------------------------------------------------------- field access */

int ps_field_alloc(ps_field *f, ps_arena *a, uint32_t nodes_x, uint32_t nodes_y, uint32_t step,
                   int32_t left, int32_t top, int32_t centre_x, int32_t centre_y)
{
    if (!f || !a || !nodes_x || !nodes_y || !step) return PS_ERR_ARGS;
    size_t n = (size_t)nodes_x * nodes_y;
    int32_t *base = (int32_t *)ps_arena_alloc(a, (n + PSA_HDR) * 4u);
    int32_t *dy = (int32_t *)ps_arena_alloc(a, n * 4u);
    uint16_t *cf = (uint16_t *)ps_arena_alloc(a, n * 2u);
    if (!base || !dy || !cf) return PS_ERR_MEMORY;
    ps_zero(f, sizeof(*f));
    ps_zero(base, (n + PSA_HDR) * 4u);
    ps_zero(dy, n * 4u);
    ps_zero(cf, n * 2u);
    base[0] = PSA_MAGIC;
    base[1] = left;
    base[2] = top;
    base[3] = centre_x;
    base[4] = centre_y;
    f->nodes_x = nodes_x;
    f->nodes_y = nodes_y;
    f->step = step;
    f->dx_q8 = base + PSA_HDR;
    f->dy_q8 = dy;
    f->confidence = cf;
    return PS_OK;
}

/* Interpolation position along one axis: node index and weight Q16. */
static void psa_axis(int32_t t, uint32_t step, uint32_t nodes, uint32_t *idx, uint32_t *w16)
{
    if (t <= 0 || nodes < 2u) { *idx = 0; *w16 = 0; return; }
    uint32_t i;
    if (!(step & (step - 1u))) {
        uint32_t sh = 31u - (uint32_t)__builtin_clz(step);
        i = (uint32_t)t >> sh;
        /* The standard grids use 128 or 512. Avoid a software divide at
         * every field lookup on Cortex-A9, including the pair motion test. */
        *w16 = (uint32_t)(((uint64_t)((uint32_t)t & (step - 1u)) << 16) >> sh);
    } else {
        i = ps_udiv32((uint32_t)t, step);
        uint32_t rem = (uint32_t)t - i * step;
        *w16 = (uint32_t)ps_udiv64((uint64_t)rem << 16, step);
    }
    if (i >= nodes - 1u) { *idx = nodes - 2u; *w16 = 65536u; return; }
    *idx = i;
}

void ps_field_eval(const ps_field *f, int32_t x, int32_t y, int32_t *dx_q8, int32_t *dy_q8)
{
    int32_t ox = 0, oy = 0;
    if (!f) { *dx_q8 = 0; *dy_q8 = 0; return; }
    if (!f->dx_q8 || !f->dy_q8 || !f->nodes_x || !f->nodes_y || !f->step) {
        *dx_q8 = f->affine_q16[4];
        *dy_q8 = f->affine_q16[5];
        return;
    }
    const int32_t *hdr = f->dx_q8 - PSA_HDR;
    if (hdr[0] == PSA_MAGIC) { ox = hdr[1]; oy = hdr[2]; }
    uint32_t i, j, wx, wy;
    psa_axis(x - ox, f->step, f->nodes_x, &i, &wx);
    psa_axis(y - oy, f->step, f->nodes_y, &j, &wy);
    uint32_t nx = f->nodes_x;
    size_t k = (size_t)j * nx + i;
    uint32_t i1 = f->nodes_x > 1u ? 1u : 0u;
    size_t j1 = f->nodes_y > 1u ? nx : 0u;
    const int32_t *a[2] = { f->dx_q8, f->dy_q8 };
    int32_t out[2];
    for (int c = 0; c < 2; ++c) {
        const int32_t *d = a[c];
        int64_t top = (int64_t)d[k] * (int64_t)(65536u - wx) + (int64_t)d[k + i1] * (int64_t)wx;
        int64_t bot = (int64_t)d[k + j1] * (int64_t)(65536u - wx) +
                      (int64_t)d[k + j1 + i1] * (int64_t)wx;
        /* top, bot are Q24 (Q8 * Q16); drop 8 bits, weight by Q16, Q32 -> Q8. */
        int64_t v = ps_rshr64(top, 8) * (int64_t)(65536u - wy) + ps_rshr64(bot, 8) * (int64_t)wy;
        out[c] = (int32_t)ps_rshr64(v, 24);
    }
    *dx_q8 = out[0];
    *dy_q8 = out[1];
}

void ps_field_bounds(const ps_field *f, int32_t *min_dx, int32_t *max_dx,
                     int32_t *min_dy, int32_t *max_dy)
{
    int32_t a = 0, b = 0, c = 0, d = 0;
    if (f && f->dx_q8 && f->dy_q8 && f->nodes_x && f->nodes_y) {
        size_t n = (size_t)f->nodes_x * f->nodes_y;
        a = b = f->dx_q8[0];
        c = d = f->dy_q8[0];
        for (size_t k = 1; k < n; ++k) {
            a = ps_min32(a, f->dx_q8[k]); b = ps_max32(b, f->dx_q8[k]);
            c = ps_min32(c, f->dy_q8[k]); d = ps_max32(d, f->dy_q8[k]);
        }
    } else if (f) {
        a = b = f->affine_q16[4];
        c = d = f->affine_q16[5];
    }
    if (min_dx) *min_dx = a;
    if (max_dx) *max_dx = b;
    if (min_dy) *min_dy = c;
    if (max_dy) *max_dy = d;
}

/* ------------------------------------------------------------ streaming */

typedef struct psa_ctx {
    ps_job *job;
    psa_geom g;
    uint32_t work;               /* work since the last yield, see psa_poll */
    unsigned frame;
    int32_t bsum;                /* black[G1] + black[G2] */
    int32_t white;
    /* raw chunk */
    uint16_t *raw;
    int32_t raw_q0, raw_qn;
    /* ring of S rows */
    int16_t *ring;
    int32_t ring_y0, ring_n, ring_s0, next_q;
    /* noise statistics (reference pass only) */
    int noise_on;
    int32_t *nb_s, *nb_d, *nb_n;
    int64_t *nb_d2;
    uint8_t *nb_clip;
    uint16_t *prev_g2;           /* G2 samples of the previous quad row */
    uint32_t *blk_var;           /* Q4 DN^2, 0xffffffff = clipped/unused */
    uint16_t *blk_mean;          /* DN */
    uint32_t *blk_tmp;
    int64_t *bin_x, *bin_v;      /* PSA_NBINS noise-fit points (psa_noise_estimate); in the
                                  * arena, not on the 8 KiB camera task stack           */
    /* thumbnails (handheld) */
    int16_t *thumb;              /* where the current pass writes */
    int16_t *thumb_ref, *thumb_frm;
    int32_t *tacc;
    /* nodes */
    psa_node *nodes;
    int16_t *patches;
    int32_t *wtmp;
    /* per-frame scratch */
    int32_t *mdx, *mdy, *mconf, *w, *t1, *t2, *rx, *ry, *fw;
    int8_t *cdx, *cdy;
    uint8_t *cval;
    uint32_t *histx, *histy;
    /* frame brightness (psa_gain_*) */
    int32_t gbw, gbh;            /* brightness blocks per row and column (full blocks only)  */
    int32_t *gacc;               /* per block of the current block row: sums R, G, B        */
    uint8_t *gclip;              /* per block of the current block row: a clipped sample    */
    uint16_t *gref;              /* reference block means R, G, B (DN Q2), 0 = unusable     */
    uint32_t gn[3];              /* ratios collected for the streamed frame, per colour     */
    int gref_pass;               /* the reference is streamed: store its block means        */
    int32_t ggain;               /* green gain applied to the streamed frame in the node
                                  * search (psa_sad, psa_warp), Q16: running estimate        */
    int32_t gblack[4];           /* black per CFA site of the streamed frame               */
} psa_ctx;

static const int16_t *psa_row(const psa_ctx *c, int32_t y)
{
    if (y < 0) y = 0;
    if (y > c->g.qh - 1) y = c->g.qh - 1;
    if (y < c->ring_y0) y = c->ring_y0;
    if (y > c->ring_y0 + c->ring_n - 1) y = c->ring_y0 + c->ring_n - 1;
    int32_t s = c->ring_s0 + (y - c->ring_y0);
    if (s >= c->g.ring_h) s -= c->g.ring_h;
    return c->ring + (size_t)s * (size_t)c->g.qw;
}

static void psa_stream_reset(psa_ctx *c, unsigned frame, int noise_on, int16_t *thumb)
{
    c->frame = frame;
    c->raw_q0 = 0;
    c->raw_qn = 0;
    c->ring_y0 = 0;
    c->ring_n = 0;
    c->ring_s0 = 0;
    c->next_q = 0;
    c->noise_on = noise_on;
    c->thumb = thumb;
    if (noise_on) {
        ps_zero(c->nb_s, (size_t)c->g.bw * 4u);
        ps_zero(c->nb_d, (size_t)c->g.bw * 4u);
        ps_zero(c->nb_d2, (size_t)c->g.bw * 8u);
        ps_zero(c->nb_clip, (size_t)c->g.bw);
        ps_zero(c->nb_n, (size_t)c->g.bw * 4u);
    }
    if (thumb) ps_zero(c->tacc, (size_t)c->g.tw * 4u);
    if (c->gbw) {
        ps_zero(c->gacc, (size_t)c->gbw * 12u);
        ps_zero(c->gclip, (size_t)c->gbw);
    }
    c->gn[0] = c->gn[1] = c->gn[2] = 0;
    c->ggain = 65536;
    c->gref_pass = frame == c->job->params->reference_frame;
    const ps_frame_info *fi = &c->job->info[frame];
    for (int s = 0; s < 4; ++s) c->gblack[s] = (int32_t)fi->black[s];
}

/* Brightness of quad row q (raw rows r0, r1 from the active-area origin), for the frame
 * gains (finding F2): every quad of every 2nd quad row is summed per block of 32 x 32 quads.
 * At the end of a block row the reference pass stores the block means; a frame pass appends
 * reference mean / frame mean (Q14) of every usable block to the three colour lists in
 * blk_tmp (free after the noise estimate; it has room for 4 lists of gbw * gbh). */
static void psa_gain_row(psa_ctx *c, int32_t q, const uint16_t *r0, const uint16_t *r1)
{
    if ((q & 1) || (q >> PSA_GB_SHIFT) >= c->gbh || !c->gbw) return;
    const int32_t w = c->white;
    const int32_t b0 = c->gblack[0], b1 = c->gblack[1], b2 = c->gblack[2], b3 = c->gblack[3];
    for (int32_t bx = 0; bx < c->gbw; ++bx) {
        int32_t sr = 0, sg = 0, sb = 0, mx = 0;
        const int32_t k0 = bx << PSA_GB_SHIFT;
        for (int32_t k = k0; k < k0 + (1 << PSA_GB_SHIFT); ++k) {
            int32_t vr = r0[2 * k], vg1 = r0[2 * k + 1], vg2 = r1[2 * k], vb = r1[2 * k + 1];
            sr += vr;
            sg += vg1 + vg2;
            sb += vb;
            mx = ps_max32(mx, ps_max32(ps_max32(vr, vg1), ps_max32(vg2, vb)));
        }
        int32_t *a = c->gacc + 3 * bx;
        a[0] += sr - (b0 << PSA_GB_SHIFT);
        a[1] += sg - ((b1 + b2) << PSA_GB_SHIFT);
        a[2] += sb - (b3 << PSA_GB_SHIFT);
        if (mx >= w) c->gclip[bx] = 1;
    }
    if ((q & ((1 << PSA_GB_SHIFT) - 1)) != (1 << PSA_GB_SHIFT) - 2) return;
    /* block row complete: 16 rows x 32 quads = 512 quads, 2^9 R and B, 2^10 G samples */
    const int32_t by = q >> PSA_GB_SHIFT;
    const uint32_t nbk = (uint32_t)(c->gbw * c->gbh);
    int32_t *lists = (int32_t *)c->blk_tmp;
    for (int32_t bx = 0; bx < c->gbw; ++bx) {
        int32_t *a = c->gacc + 3 * bx;
        uint16_t *rm = c->gref + 3 * ((size_t)by * (size_t)c->gbw + (size_t)bx);
        for (int ch = 0; ch < 3; ++ch) {
            int32_t m = a[ch] < 0 ? 0 : ps_rshr32(a[ch], ch == 1 ? 8u : 7u);   /* mean, DN Q2 */
            if (m > 65535) m = 65535;
            if (c->gref_pass) {
                rm[ch] = (uint16_t)(c->gclip[bx] || m < PSA_G_LO ? 0 : m);
            } else if (rm[ch] && !c->gclip[bx] && m >= PSA_G_LO_F) {
                lists[(size_t)ch * nbk + c->gn[ch]++] = (int32_t)ps_udiv32((uint32_t)rm[ch] << 14, (uint32_t)m);
            }
            a[ch] = 0;
        }
        c->gclip[bx] = 0;
    }
}

/* Gain of the streamed frame, per colour, Q16: the median over usable blocks of reference
 * mean / frame mean (blocks with a clipped sample in either frame, or darker than
 * PSA_G_LO / PSA_G_LO_F, are left out; at least PSA_G_BLOCKS of them). The median ignores blocks whose content moved or
 * whose fine detail aliases differently at the frame's sensor offset. A colour without a
 * usable block takes the green gain, or 1. Results within PSA_G_DEAD of 1 become exactly 1. */
static uint32_t psa_gain_median(psa_ctx *c, int ch)
{
    uint32_t n = c->gn[ch];
    if (n < PSA_G_BLOCKS) return 0u;   /* the median of a few blocks follows their content */
    int32_t *list = (int32_t *)c->blk_tmp + (size_t)ch * (size_t)(c->gbw * c->gbh);
    return (uint32_t)psa_select(list, n, n >> 1) << 2;      /* Q14 -> Q16 */
}

PS_INLINE uint32_t psa_gain_limit(uint32_t v)
{
    if (v < PSA_G_MIN) v = PSA_G_MIN;
    if (v > PSA_G_MAX) v = PSA_G_MAX;
    return ps_abs32((int32_t)v - 65536) < PSA_G_DEAD ? 65536u : v;
}

/* Green gain of the part of the frame streamed so far (the block rows above and at the
 * current node row), used by the node search of the frame pass, so that brightness drift
 * does not bias the ICA or reject nodes for their residual. 1 until PSA_G_BLOCKS blocks are
 * known and within PSA_G_RUN_DEAD of 1: the estimate of the top rows is noisier than the
 * final one (a 0.2-0.4 % error moved nodes in moving areas on the small synthetic chart). */
static int32_t psa_gain_running(psa_ctx *c)
{
    uint32_t v = psa_gain_median(c, 1);
    if (!v) return 65536;
    v = psa_gain_limit(v);
    return ps_abs32((int32_t)v - 65536) < PSA_G_RUN_DEAD ? 65536 : (int32_t)v;
}

static void psa_gain_frame(psa_ctx *c, uint32_t *gain4)
{
    uint32_t gc[3];
    for (int ch = 0; ch < 3; ++ch) gc[ch] = psa_gain_median(c, ch);
    if (!gc[1]) gc[1] = 65536u;
    if (!gc[0]) gc[0] = gc[1];
    if (!gc[2]) gc[2] = gc[1];
    for (int ch = 0; ch < 3; ++ch) gc[ch] = psa_gain_limit(gc[ch]);
    gain4[0] = gc[0];
    gain4[1] = gain4[2] = gc[1];
    gain4[3] = gc[2];
}

static void psa_noise_block_row(psa_ctx *c, int32_t by)
{
    for (int32_t bx = 0; bx < c->g.bw; ++bx) {
        size_t k = (size_t)by * (size_t)c->g.bw + (size_t)bx;
        int64_t cnt = c->nb_n[bx];
        if (c->nb_clip[bx] || cnt < 128) {
            c->blk_var[k] = 0xffffffffu;
            c->blk_mean[k] = 0;
        } else {
            /* var(g) = var(L4) / 20, Q4: (n sum L^2 - (sum L)^2) * 16 / (20 n^2) */
            int64_t sd = c->nb_d[bx];
            int64_t num = cnt * c->nb_d2[bx] - sd * sd;
            int64_t v = num > 0 ? (int64_t)ps_udiv64((uint64_t)num * 4u, (uint64_t)(5 * cnt * cnt)) : 0;
            if (v > 0x7ffffffe) v = 0x7ffffffe;
            int32_t m = (int32_t)ps_sdiv64(c->nb_s[bx], 2 * cnt);
            if (m < 0) m = 0;
            if (m > 65535) m = 65535;
            c->blk_var[k] = (uint32_t)v;
            c->blk_mean[k] = (uint16_t)m;
        }
        c->nb_s[bx] = 0;
        c->nb_d[bx] = 0;
        c->nb_d2[bx] = 0;
        c->nb_clip[bx] = 0;
        c->nb_n[bx] = 0;
    }
}

static void psa_convert_row(psa_ctx *c, int32_t q)
{
    const psa_geom *g = &c->g;
    const uint16_t *r0 = c->raw + (size_t)(2 * (q - c->raw_q0)) * (size_t)g->raw_width + (size_t)g->ox;
    const uint16_t *r1 = r0 + g->raw_width;
    int32_t s;
    if (c->ring_n < g->ring_h) {
        s = c->ring_s0 + c->ring_n;
        if (s >= g->ring_h) s -= g->ring_h;
        c->ring_n++;
    } else {
        s = c->ring_s0;
        c->ring_s0 = s + 1 >= g->ring_h ? 0 : s + 1;
        c->ring_y0++;
    }
    int16_t *dst = c->ring + (size_t)s * (size_t)g->qw;
    const int32_t bsum = c->bsum;
    for (int32_t k = 0; k < g->qw; ++k) {
        int32_t v = (int32_t)r0[2 * k + 1] + (int32_t)r1[2 * k] - bsum;
        if (v > 32767) v = 32767;
        dst[k] = (int16_t)v;
    }
    psa_gain_row(c, q, r0, r1);
    if (c->noise_on && g->bw) {
        /* Noise sample per quad: L4 = 4 g1 - (sum of its 4 diagonal G2 neighbours), which
         * cancels linear gradients; var(L4) = 20 var(g) for white noise. */
        int32_t nq = ps_min32(g->bw << 4, g->qw - 1);
        uint16_t *pg = c->prev_g2;
        if (q > 0) {
            for (int32_t k = 0; k < nq; ++k) {
                int32_t g1 = r0[2 * k + 1], a = r1[2 * k], b = r1[2 * k + 2];
                int32_t pa = pg[k], pb = pg[k + 1];
                int32_t bx = k >> 4;
                int32_t d = 4 * g1 - a - b - pa - pb;
                c->nb_s[bx] += dst[k];
                c->nb_d[bx] += d;
                c->nb_d2[bx] += (int64_t)d * d;
                c->nb_n[bx]++;
                if (g1 >= c->white || a >= c->white || b >= c->white) c->nb_clip[bx] = 1;
            }
        }
        for (int32_t k = 0; k < g->qw; ++k) pg[k] = r1[2 * k];
        if ((q & 15) == 15 && (q >> 4) < g->bh) psa_noise_block_row(c, q >> 4);
    }
    if (c->thumb) {
        int32_t nq = g->tw << 2;
        for (int32_t k = 0; k < nq; ++k) c->tacc[k >> 2] += dst[k];
        if ((q & 3) == 3 && (q >> 2) < g->th) {
            int16_t *t = c->thumb + (size_t)(q >> 2) * (size_t)g->tw;
            for (int32_t k = 0; k < g->tw; ++k) {
                t[k] = (int16_t)ps_rshr32(c->tacc[k], 4);
                c->tacc[k] = 0;
            }
        }
    }
}

static int psa_poll(psa_ctx *c, uint32_t work);

/* Make sure quad rows up to `upto` (clamped) are in the ring. */
static int psa_advance(psa_ctx *c, int32_t upto)
{
    ps_job *job = c->job;
    const psa_geom *g = &c->g;
    if (upto > g->qh - 1) upto = g->qh - 1;
    while (c->next_q <= upto) {
        if (c->next_q >= c->raw_q0 + c->raw_qn) {
            int32_t q0 = c->next_q;
            int32_t qn = ps_min32(PSA_CHUNK_Q, g->qh - q0);
            int rc = ps_read(job, c->frame, g->oy + 2 * q0, (unsigned)(2 * qn), c->raw);
            if (rc) return rc == PS_ERR_CANCELLED ? PS_ERR_CANCELLED : PS_ERR_READ;
            c->raw_q0 = q0;
            c->raw_qn = qn;
        }
        uint32_t t0 = ps_prof_begin(job);
        int32_t last = ps_min32(upto, c->raw_q0 + c->raw_qn - 1);
        uint32_t rows = (uint32_t)(last - c->next_q + 1);
        for (; c->next_q <= last; ++c->next_q) psa_convert_row(c, c->next_q);
        ps_prof_end(job, PS_STAGE_NORMALIZE, t0);
        if (psa_poll(c, rows * (uint32_t)g->qw * (PSA_W_CONVERT + (PSA_W_GSUM >> 1)))) return PS_ERR_CANCELLED;
    }
    return PS_OK;
}

static int psa_check_cancel(psa_ctx *c)
{
    ps_job *job = c->job;
    c->work = 0;
    if (job->hal.yield) job->hal.yield(job->hal.ctx);
    if (job->hal.cancelled && job->hal.cancelled(job->hal.ctx)) return 1;
    return 0;
}

/* Adds `work` (PSA_W_* units); once PSA_POLL_WORK has built up, yields and checks for
 * cancellation (nonzero = cancelled). */
static int psa_poll(psa_ctx *c, uint32_t work)
{
    c->work += work;
    return c->work >= (uint32_t)PSA_POLL_WORK ? psa_check_cancel(c) : 0;
}

static void psa_progress(psa_ctx *c, uint32_t unit, uint32_t units)
{
    ps_job *job = c->job;
    if (job->hal.progress && units)
        job->hal.progress(job->hal.ctx, ps_udiv32(400u * unit, units));
}

/* ------------------------------------------------------- reference nodes */

static int16_t *psa_patch(const psa_ctx *c, int32_t k)
{
    return c->patches + (size_t)k * (size_t)c->g.W2 * (size_t)c->g.W2;
}

/* Store the patch of node k (patch origin px0, py0) and its Hessian data. */
static void psa_ref_node(psa_ctx *c, int32_t k, int32_t px0, int32_t py0)
{
    const psa_geom *g = &c->g;
    const int32_t P = g->P, W2 = g->W2;
    int16_t *pt = psa_patch(c, k);
    psa_node *nd = &c->nodes[k];
    for (int32_t yy = 0; yy < W2; ++yy) {
        const int16_t *row = psa_row(c, py0 - 2 + yy) + (px0 - 2);
        int16_t *d = pt + (size_t)yy * (size_t)W2;
        for (int32_t xx = 0; xx < W2; ++xx) d[xx] = row[xx];
    }
    int64_t a = 0, b = 0, cc = 0;
    int32_t ss = 0;
    for (int32_t y = 0; y < P; ++y) {
 const int16_t *r = pt + (size_t)(y + 2) * (size_t)W2 + 2;
        for (int32_t x = 0; x < P; ++x) {
            int32_t gx = r[x + 1] - r[x - 1];
            int32_t gy = r[x + W2] - r[x - W2];
            a += (int64_t)gx * gx;
            b += (int64_t)gx * gy;
            cc += (int64_t)gy * gy;
            ss += r[x];
        }
    }
    nd->sum_s = ss;
    nd->conf_tex = 0;
    nd->lam = 0;
    nd->lam_sh = 0;
    nd->m[0] = nd->m[1] = nd->m[2] = 0;
    nd->e = 0;
    uint64_t np = (uint64_t)(P * P);
    uint64_t gm = ps_udiv64((uint64_t)(a + cc) << 8, np);
    nd->gm2_q8 = gm > 0xffffffffu ? 0xffffffffu : (uint32_t)gm;

    int64_t mx = a > cc ? a : cc;
    if (mx <= 0) return;
    int32_t sh = psa_bits64((uint64_t)mx) - 30;
    if (sh < 0) sh = 0;
    int64_t a1 = a >> sh, b1 = b >> sh, c1 = cc >> sh;
    int64_t det = a1 * c1 - b1 * b1;
    if (det <= 0) return;
    int64_t diff = a1 - c1;
    uint32_t disc = ps_isqrt64((uint64_t)(diff * diff) + (uint64_t)(4 * b1 * b1));
    int64_t lam = (a1 + c1 - (int64_t)disc) >> 1;
    if (lam <= 0) return;
    nd->lam = (int32_t)lam;
    nd->lam_sh = sh;
    /* inverse: det normalised to [2^30, 2^31), one division */
    int32_t ed = psa_bits64((uint64_t)det) - 31;
    uint64_t d1 = ed >= 0 ? (uint64_t)det >> ed : (uint64_t)det << (-ed);
    uint64_t recip = ps_udiv64((uint64_t)1 << 62, d1);
    int64_t m0 = c1 * (int64_t)recip, m1 = -b1 * (int64_t)recip, m2 = a1 * (int64_t)recip;
    int32_t e = 62 + ed + sh;
    uint64_t mm = psa_abs64(m0);
    if (psa_abs64(m1) > mm) mm = psa_abs64(m1);
    if (psa_abs64(m2) > mm) mm = psa_abs64(m2);
    int32_t s = psa_bits64(mm) - 30;
    if (s > 0) { m0 >>= s; m1 >>= s; m2 >>= s; e -= s; }
    nd->m[0] = (int32_t)m0;
    nd->m[1] = (int32_t)m1;
    nd->m[2] = (int32_t)m2;
    nd->e = e;
    nd->conf_tex = 1;            /* provisional: final value after the noise model */
}

/* --------------------------------------------------------- noise model */

/* Physical noise profile of the Z 7II, 14-bit raw DN (black 1008, white 16383), from the
 * published sensor measurements of PhotonsToPhotos (W. J. Claff, "Read Noise in DNs versus
 * ISO Setting" and "Input-referred Read Noise versus ISO Setting", entry "Nikon Z 7II_14";
 * DESIGN.md "Noise profile" gives the source and its terms):
 *   alpha = 1 / gain = max(ISO, 64) / 228 DN per DN (unity gain at ISO 228, i.e. 6.19 EV
 *           above ISO 3.125; below ISO 64 the analog gain stays at ISO 64),
 *   beta  = (read noise in DN)^2 per 1/3-stop ISO setting (the dual-gain step at ISO 400 is in
 *           the data: 4.69 DN at ISO 320, 2.41 DN at ISO 400).
 * It is not a calibration of a given body. It is used as the fallback model and as the upper
 * cap of the alignment model (psa_node_conf). */
static const uint32_t psa_rn_iso[] = {
    32u, 40u, 50u, 64u, 80u, 100u, 125u, 160u, 200u, 250u, 320u, 400u, 500u, 640u, 800u,
    1000u, 1250u, 1600u, 2000u, 2500u, 3200u, 4000u, 5000u, 6400u, 8000u, 10000u, 12800u,
    16000u, 20000u, 25600u, 32000u, 40000u, 51200u, 102400u
};
/* read noise variance, DN^2 Q8 (read noise in DN: 1.15 1.16 1.16 1.15 1.41 1.77 2.04 2.93
 * 3.36 3.97 4.69 2.41 3.34 3.63 4.56 5.50 6.77 8.22 10.63 12.82 15.67 19.43 24.76 25.99
 * 32.00 41.07 51.27 65.80 81.57 102.54 126.24 158.68 202.25 401.71) */
static const uint32_t psa_rn_var_q8[] = {
    338u, 343u, 343u, 338u, 512u, 798u, 1067u, 2195u, 2896u, 4040u, 5634u, 1489u, 2856u, 3373u,
    5330u, 7750u, 11747u, 17318u, 28924u, 42055u, 62866u, 96618u, 156956u, 172951u, 262144u,
    431799u, 672885u, 1108364u, 1703417u, 2691539u, 4079611u, 6446122u, 10471756u, 41310351u
};

void ps_noise_profile(uint32_t iso, uint32_t *alpha_q16, uint32_t *beta_q8)
{
    enum { NRN = (int)(sizeof psa_rn_iso / sizeof psa_rn_iso[0]) };
    if (!iso) iso = 100;
    if (iso > 102400u) iso = 102400u;
    /* 65536 / 228.25 = 287.1 = 18372 / 64 */
    *alpha_q16 = (uint32_t)(((uint64_t)(iso < 64u ? 64u : iso) * 18372u) >> 6);
    /* between two settings take the larger variance (the profile is an upper bound) */
    int32_t i = 0;
    while (i < NRN - 1 && psa_rn_iso[i] < iso) ++i;
    uint32_t b = psa_rn_var_q8[i];
    if (i > 0 && psa_rn_iso[i] != iso && psa_rn_var_q8[i - 1] > b) b = psa_rn_var_q8[i - 1];
    *beta_q8 = b;
}

/* Least-squares line var = alpha x + beta through the bins selected by `inl`, with the
 * physical clamps; the ISO table when fewer than two bins are usable. */
static void psa_noise_fit(const int64_t *bx_, const int64_t *bv_, int32_t nbin, uint64_t inl,
                          uint32_t iso, ps_noise *out)
{
    int64_t n = 0, sx = 0, sv = 0, sxx = 0, sxv = 0;
    for (int32_t k = 0; k < nbin; ++k) {
        if (!((inl >> k) & 1u)) continue;
        int64_t x = bx_[k], v = bv_[k];
        n++; sx += x; sv += v; sxx += x * x; sxv += x * v;
    }
    uint32_t aq = 0, bq = 0;
    int ok = 0;
    if (n >= 2) {
        int64_t num = n * sxv - sx * sv;                  /* Q4 */
        int64_t den = n * sxx - sx * sx;
        int32_t a = (den > 0 && num > 0) ? psa_div_shift(num, den, 12) : 0;   /* Q16 */
        int64_t bnum = sv * 16 - (((int64_t)a * sx) >> 8);                    /* Q8 * n */
        if (bnum < 0) {
            /* negative intercept: fit through the origin instead */
            a = sx > 0 ? psa_div_shift(sv, sx, 12) : 0;
            bnum = 0;
        }
        aq = a > 0 ? (uint32_t)a : 0u;
        bq = (uint32_t)psa_div_shift(bnum, n, 0);
        ok = 1;
    } else if (n == 1) {
        uint32_t ia, ib;
        ps_noise_profile(iso, &ia, &ib);
        int64_t bq8 = sv * 16 - (((int64_t)ia * sx) >> 8);
        aq = ia;
        bq = bq8 > 0 ? (uint32_t)bq8 : 0u;
        ok = 1;
    }
    if (!ok) ps_noise_profile(iso, &aq, &bq);
    if (aq < 655u) aq = 655u;                             /* 0.01 */
    if (aq > 255u * 65536u) aq = 255u * 65536u;
    if (bq < 64u) bq = 64u;                               /* 0.25 DN^2 */
    if (bq > 0x3fffffffu) bq = 0x3fffffffu;
    out->alpha_q16 = aq;
    out->beta_q8 = bq;
}

/* Dark-signal fit of beta. The Z 7II NEF has no optical-black samples: the raw
 * margin outside the active area (left 16 columns, top 8 rows and the right/bottom strips) is
 * illuminated image, continuous with the active area and above the MakerNote black level on
 * both CC0 test NEFs (RESULTS.md), so read noise cannot be measured there. The intercept of
 * the line fit is an extrapolation from bins hundreds of DN above black, where alpha x is
 * 100-1000 times beta, and it came out 10-100 times too high (texture in the bins). Here beta
 * is taken where the scene is darkest instead: over the darkest 1/256 of the usable blocks
 * (at least 32; 173 of the 44,376 blocks of a full Z 7II frame), the bias-corrected low
 * quantile (same 20 % quantile and correction as the bins) of var_k - alpha mean_k. Real
 * shadows carry texture: on the CC0 NEFs the darkest 1/32 gave 89-116 DN^2, the darkest 1/256
 * 16-19 DN^2, so the set is kept small. Texture only adds variance, so this residual is an upper
 * bound of beta up to the estimator's noise, and an error in alpha moves it so that the model
 * stays right at the darkest brightness the frame has. It replaces the line fit's intercept
 * (which can also fall to the floor through-origin fallback while a dark patch shows read
 * noise), with the 0.25 DN^2 floor; alpha is unchanged. Uses blk_tmp as scratch. */
static void psa_noise_dark_beta(psa_ctx *c, uint32_t nb, uint32_t nvalid, ps_noise *nz)
{
    if (nvalid < 8u) return;
    uint32_t want = nvalid >> 8;
    if (want < 32u) want = 32u;
    if (want > nvalid) want = nvalid;
    int32_t *t = (int32_t *)c->blk_tmp;
    uint32_t cnt = 0;
    for (uint32_t k = 0; k < nb; ++k)
        if (c->blk_var[k] != 0xffffffffu) t[cnt++] = (int32_t)c->blk_mean[k];
    int32_t thr = psa_select(t, cnt, want - 1u);        /* mean of the want-th darkest block */
    uint32_t n = 0;
    for (uint32_t pass = 0; pass < 2u && n < want; ++pass)
        for (uint32_t k = 0; k < nb && n < want; ++k) {
            if (c->blk_var[k] == 0xffffffffu) continue;
            int32_t m = (int32_t)c->blk_mean[k];
            if (pass == 0u ? m >= thr : m != thr) continue;
            /* Q4: corrected variance minus alpha * mean (alpha Q16 * DN >> 12) */
            int64_t r = (((int64_t)c->blk_var[k] * 277) >> 8) - (((int64_t)nz->alpha_q16 * m) >> 12);
            if (r < -0x3fffffff) r = -0x3fffffff;
            if (r > 0x3fffffff) r = 0x3fffffff;
            t[n++] = (int32_t)r;
        }
    int32_t q = psa_select(t, n, ps_udiv32(n, 5u));
    int64_t b = (int64_t)q * 16;                          /* Q4 -> Q8 */
    if (b < 64) b = 64;                                   /* 0.25 DN^2, as psa_noise_fit */
    if (b > 0x3fffffff) b = 0x3fffffff;
    nz->beta_q8 = (uint32_t)b;
}

static int psa_noise_estimate(psa_ctx *c, const ps_frame_info *info, ps_state *st,
                              uint32_t *mean_dn)
{
    const psa_geom *g = &c->g;
    uint32_t nb = (uint32_t)(g->bw * g->bh);
    int32_t range = (int32_t)info->white - (int32_t)ps_min32(info->black[1], info->black[2]);
    int32_t bsh = 0;
    while ((range >> bsh) >= PSA_NBINS) ++bsh;
    /* overall mean for the SNR */
    uint64_t msum = 0;
    uint32_t mcnt = 0;
    for (uint32_t k = 0; k < nb; ++k)
        if (c->blk_var[k] != 0xffffffffu) { msum += c->blk_mean[k]; ++mcnt; }
    *mean_dn = mcnt ? (uint32_t)ps_udiv64(msum, mcnt) : 0u;

    /* per-bin points (x = mean DN, v = bias-corrected low quantile of the block variances, Q4),
     * in the arena to keep 1 KiB off the 8 KiB camera task stack (scripts/check_stack.sh) */
    int64_t *bx_ = c->bin_x, *bv_ = c->bin_v;
    int32_t nbin = 0;
    for (int32_t b = 0; b < PSA_NBINS; ++b) {
        if (psa_poll(c, nb * PSA_W_BIN)) return PS_ERR_CANCELLED;
        uint32_t cnt = 0;
        uint64_t xs = 0;
        for (uint32_t k = 0; k < nb; ++k) {
            if (c->blk_var[k] == 0xffffffffu) continue;
            if ((c->blk_mean[k] >> bsh) != (uint32_t)b) continue;
            c->blk_tmp[cnt++] = c->blk_var[k];
            xs += c->blk_mean[k];
        }
        if (cnt < 8u) continue;
        uint32_t q = (uint32_t)psa_select((int32_t *)c->blk_tmp, cnt, ps_udiv32(cnt, 5u));
        bv_[nbin] = ((int64_t)q * 277) >> 8;            /* low-quantile bias correction */
        bx_[nbin] = (int64_t)ps_udiv64(xs, cnt);
        ++nbin;
    }
    /* Consensus line (gap G2, RESULTS.md): in bins where most blocks carry texture even the low
     * quantile is texture, and a plain least-squares line through all bins followed it (alpha
     * 30 instead of 0.55 on the ISO 100 chart). Take the line through two bins that the most
     * bins agree with (0.7..1.4 times its prediction), with a slope and intercept >= 0, then
     * refit by least squares on those bins only. Cross-multiplied: no division in the loop. */
    uint64_t inl = 0;                                   /* inlier bit set, nbin <= 64 */
    {
        int32_t best = 0;
        for (int32_t i = 0; i < nbin; ++i)
            for (int32_t j = i + 1; j < nbin; ++j) {
                int64_t D = bx_[j] - bx_[i];
                int64_t dv = bv_[j] - bv_[i];
                if (D < 0) { D = -D; dv = -dv; }
                if (D == 0 || dv < 0) continue;
                int32_t lo = bx_[i] < bx_[j] ? i : j;
                /* prediction * D at x: v_lo * D + dv * (x - x_lo); intercept >= 0 */
                if (bv_[lo] * D - dv * bx_[lo] < 0) continue;
                int32_t cntk = 0;
                uint64_t set = 0;
                for (int32_t k = 0; k < nbin; ++k) {
                    int64_t P = bv_[lo] * D + dv * (bx_[k] - bx_[lo]);
                    int64_t V = bv_[k] * D * 10;
                    if (P > 0 && V >= 7 * P && V <= 14 * P) { ++cntk; set |= (uint64_t)1 << k; }
                }
                if (cntk > best) { best = cntk; inl = set; }
            }
        if (best < 2) inl = nbin >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << nbin) - 1u);
    }
    psa_noise_fit(bx_, bv_, nbin, inl, info->iso, &st->noise);
    psa_noise_dark_beta(c, nb, mcnt, &st->noise);
    /* the alignment weights (node texture confidence, residual allowance) keep the line
     * through all bins: with the consensus model the alignment error rose by up to 0.013 px
     * RMS (RESULTS.md, gap G2) */
    psa_noise_fit(bx_, bv_, nbin, nbin >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << nbin) - 1u), info->iso,
                  &st->align_noise);
    ps_noise_profile(info->iso, &st->phys.alpha_q16, &st->phys.beta_q8);
    return PS_OK;
}

static uint32_t psa_noise_var_q8(const ps_noise *nz, int32_t x_dn)
{
    if (x_dn < 0) x_dn = 0;
    uint64_t v = (((uint64_t)nz->alpha_q16 * (uint32_t)x_dn) >> 8) + nz->beta_q8;
    return v > 0x3fffffffu ? 0x3fffffffu : (uint32_t)v;
}

/* Cap of the slope of the merge's consensus model at PSA_MERGE_K times the physical profile:
 * alpha <= K alpha_p. The consensus fit is within 1.4 times the truth on the synthetic scenes
 * and 0.95 times the profile on the CC0 Z 7II NEFs, but on textured real scenes its low-quantile
 * bins are texture too (K-3 III frames at ISO 800: alpha 14.5-18.3 against 1.7-2.6 from
 * same-site frame pairs), which loosens the robustness and motion tests. beta is not capped:
 * capping it at 4 x the profile lowered the static PSNR on the synthetic image scenes by up to
 * 0.19 dB (RESULTS.md, "Merge noise cap"). Off (phys zero) when the model is given in params.
 * Returns 1 if alpha was lowered. */
static int psa_noise_cap(ps_noise *nz, const ps_noise *phys)
{
    if (!phys->alpha_q16) return 0;
    uint64_t am = (uint64_t)phys->alpha_q16 * PSA_MERGE_K;
    if (nz->alpha_q16 <= am) return 0;
    nz->alpha_q16 = (uint32_t)am;
    return 1;
}

/* Expected residual variance of a node patch (S^2, Q8) at mean signal xm: the alignment line,
 * capped at PSA_PHYS_K times the physical profile when `cap` is set. */
static uint32_t psa_node_sig2(const ps_state *st, int32_t xm, int cap)
{
    uint32_t v = psa_noise_var_q8(&st->align_noise, xm);
    if (cap) {
        uint64_t m = (uint64_t)psa_noise_var_q8(&st->phys, xm) * PSA_PHYS_K;
        if (v > m) v = (uint32_t)m;
    }
    return 4u * v;
}

/* Predicted node displacement error (raw px^2, Q16) from sig2 and the node's smallest
 * Hessian eigenvalue; -1 if the node has no usable texture. */
static int32_t psa_node_e2(const psa_node *nd, uint32_t s2)
{
    if (!nd->conf_tex || nd->lam <= 0) return -1;
    return psa_div_shift((int64_t)s2, nd->lam, 12 - nd->lam_sh);
}

/* Texture confidence of every node, once the noise model is known.
 * The line through all bins (align_noise) follows texture and is kept because the alignment
 * weights were tuned with it (DESIGN.md). On textured real scenes it can also run 10 to 400
 * times above the physical noise (K-3 III frames at ISO 800, RESULTS.md "Real-data alignment
 * regression"), and then the texture test rejects nearly every node. So when fewer than a
 * quarter of the nodes pass with it, it is capped at PSA_PHYS_K times the Z 7II profile at the
 * reference ISO (st->phys) for every node. Returns 1 if the cap was used. */
static int psa_node_conf(psa_ctx *c, const ps_state *st)
{
    const psa_geom *g = &c->g;
    int32_t np2 = 2 * g->P * g->P;
    int cap = 0;
    if (st->phys.alpha_q16 || st->phys.beta_q8) {
        int32_t pass = 0;
        for (int32_t k = 0; k < g->n; ++k) {
            const psa_node *nd = &c->nodes[k];
            int32_t e2 = psa_node_e2(nd, psa_node_sig2(st, ps_sdiv32(nd->sum_s, np2), 0));
            if (e2 >= 0 && e2 <= PSA_E2_MAX) ++pass;
        }
        cap = pass < (g->n >> 2);
    }
    for (int32_t k = 0; k < g->n; ++k) {
        psa_node *nd = &c->nodes[k];
        uint32_t s2 = psa_node_sig2(st, ps_sdiv32(nd->sum_s, np2), cap);
        nd->sig2_q8 = s2;
        int32_t e2 = psa_node_e2(nd, s2);
        if (e2 < 0 || e2 > PSA_E2_MAX) { nd->conf_tex = 0; continue; }
        uint32_t cf = ps_udiv32(4096u * PSA_TILT_T2, (uint32_t)(PSA_TILT_T2 + e2));
        nd->conf_tex = (uint16_t)(cf ? cf : 1u);
    }
    return cap;
}

/* ------------------------------------------------------------- matching */

static uint32_t psa_sad(const psa_ctx *c, const int16_t *pt, int32_t fx0, int32_t fy0, uint32_t limit)
{
    const psa_geom *g = &c->g;
    const int32_t P = g->P, W2 = g->W2;
    uint32_t sad = 0;
    int inside = fx0 >= 0 && fx0 + P <= g->qw;
    const int32_t g14 = c->ggain >> 2;                  /* frame gain, Q14 */
    for (int32_t y = 0; y < P; ++y) {
        const int16_t *fr = psa_row(c, fy0 + y);
        const int16_t *r = pt + (size_t)(y + 2) * (size_t)W2 + 2;
        if (g14 != 16384) {
            /* |S| <= 32767 and gain <= 2: the product fits in int32 */
            if (inside) {
                const int16_t *f = fr + fx0;
                for (int32_t x = 0; x < P; ++x) sad += (uint32_t)ps_abs32(((f[x] * g14 + 8192) >> 14) - r[x]);
            } else {
                for (int32_t x = 0; x < P; ++x) {
                    int32_t f = fr[ps_clamp32(fx0 + x, 0, g->qw - 1)];
                    sad += (uint32_t)ps_abs32(((f * g14 + 8192) >> 14) - r[x]);
                }
            }
        } else if (inside) {
            const int16_t *f = fr + fx0;
            for (int32_t x = 0; x < P; ++x) sad += (uint32_t)ps_abs32(f[x] - r[x]);
        } else {
            for (int32_t x = 0; x < P; ++x) {
                int32_t xx = ps_clamp32(fx0 + x, 0, g->qw - 1);
                sad += (uint32_t)ps_abs32(fr[xx] - r[x]);
            }
        }
        if (sad >= limit) return sad;
    }
    return sad;
}

/* Warp the frame at quad offset (wfx, wfy) and the reference patch of node k at (wrx, wry)
 * (all Q8; wr in [-0.25, 0.25] quad px) and return the ICA sums over the patch:
 * b = sum gw * r with r = frame(x + wf) - ref(x + wr) (Q6) and gw the central differences of
 * the warped reference (Q6, so that the residual of any amplitude mismatch between the two
 * interpolations is orthogonal to gw), and sum r^2 (Q12). */
static void psa_warp(const psa_ctx *c, int32_t k, int32_t px0, int32_t py0, int32_t wfx, int32_t wfy,
                     int32_t wrx, int32_t wry, int64_t *bx, int64_t *by, uint64_t *ssr)
{
    const psa_geom *g = &c->g;
    const int32_t P = g->P, W2 = g->W2, Q = P + 2;
    const int16_t *pt = psa_patch(c, k);
    int32_t *tf = c->wtmp;                                   /* (P + 1) x P   */
    int32_t *th = tf + (size_t)(P + 1) * (size_t)P;          /* (P + 3) x Q   */
    int32_t *tw = th + (size_t)(P + 3) * (size_t)Q;          /* Q x Q         */
    const int32_t fx = wfx & 255, fy = wfy & 255, sx0 = px0 + (wfx >> 8), sy0 = py0 + (wfy >> 8);
    const int32_t rfx = wrx & 255, rfy = wry & 255;
    const int32_t rvx = ps_clamp32(wrx >> 8, -1, 0), rvy = ps_clamp32(wry >> 8, -1, 0);
    int64_t ax = 0, ay = 0;
    uint64_t sr = 0;
    const int inside = sx0 >= 0 && sx0 + P <= g->qw - 1;
    /* frame: horizontal pass over P + 1 rows, Q6 */
    for (int32_t rr = 0; rr <= P; ++rr) {
        const int16_t *row = psa_row(c, sy0 + rr);
        int32_t *t = tf + (size_t)rr * (size_t)P;
        if (inside) {
            const int16_t *s = row + sx0;
            for (int32_t x = 0; x < P; ++x) t[x] = ((256 - fx) * s[x] + fx * s[x + 1]) >> 2;
        } else {
            for (int32_t x = 0; x < P; ++x) {
                int32_t a0 = row[ps_clamp32(sx0 + x, 0, g->qw - 1)];
                int32_t a1 = row[ps_clamp32(sx0 + x + 1, 0, g->qw - 1)];
                t[x] = ((256 - fx) * a0 + fx * a1) >> 2;
            }
        }
    }
    /* reference: warped over x, y in [-1, P] (Q x Q), Q6. Patch pixel (x, y) is at
     * pt[(y + 2) * W2 + x + 2]; samples used: x + rvx + {0, 1} in [-2, P + 1]. */
    for (int32_t rr = 0; rr < P + 3; ++rr) {
        const int16_t *pr = pt + (size_t)(rr + 1 + rvy) * (size_t)W2 + 1 + rvx;
        int32_t *u = th + (size_t)rr * (size_t)Q;
        for (int32_t x = 0; x < Q; ++x) u[x] = ((256 - rfx) * pr[x] + rfx * pr[x + 1]) >> 2;
    }
    for (int32_t y = 0; y < Q; ++y) {
        const int32_t *u0 = th + (size_t)y * (size_t)Q, *u1 = u0 + Q;
        int32_t *w = tw + (size_t)y * (size_t)Q;
        for (int32_t x = 0; x < Q; ++x) w[x] = ((256 - rfy) * u0[x] + rfy * u1[x] + 128) >> 8;
    }
    /* frame vertical pass, residual and sums */
    for (int32_t y = 0; y < P; ++y) {
        const int32_t *f0 = tf + (size_t)y * (size_t)P, *f1 = f0 + P;
        const int32_t *w = tw + (size_t)(y + 1) * (size_t)Q + 1;
        for (int32_t x = 0; x < P; ++x) {
            int32_t vf = ((256 - fy) * f0[x] + fy * f1[x] + 128) >> 8;
            if (c->ggain != 65536) vf = (int32_t)(((int64_t)vf * c->ggain + 32768) >> 16);
            int32_t res = vf - w[x];
            int32_t gx = w[x + 1] - w[x - 1];
            int32_t gy = w[x + Q] - w[x - Q];
            ax += (int64_t)gx * res;
            ay += (int64_t)gy * res;
            sr += (uint64_t)((int64_t)res * res);
        }
    }
    *bx = ax;
    *by = ay;
    *ssr = sr;
}

/* Delta = H^-1 * b / 2, quad px Q10 (b = sum of Q6 gradients times Q6 residuals, H in S units:
 * Delta_quad = 2 H^-1 b_S, b = 4096 b_S, Q10 -> 2 * 1024 / 4096 = 1/2). Clamped to +-1 quad px. */
static void psa_delta(const psa_node *nd, int64_t bx, int64_t by, int32_t *dx, int32_t *dy)
{
    uint64_t mb = psa_abs64(bx);
    if (psa_abs64(by) > mb) mb = psa_abs64(by);
    int32_t sb = psa_bits64(mb) - 30;
    if (sb < 0) sb = 0;
    int64_t b0 = bx >> sb, b1 = by >> sb;
    int64_t n0 = (int64_t)nd->m[0] * b0 + (int64_t)nd->m[1] * b1;
    int64_t n1 = (int64_t)nd->m[1] * b0 + (int64_t)nd->m[2] * b1;
    int32_t sh = sb - 1 - nd->e;
    int64_t v[2] = { n0, n1 };
    int32_t out[2];
    for (int i = 0; i < 2; ++i) {
        int64_t r;
        if (sh >= 0) {
            if (sh >= 40 || psa_abs64(v[i]) >= ((uint64_t)1 << (40 - sh))) r = v[i] < 0 ? -2048 : 2048;
            else r = v[i] * ((int64_t)1 << sh);   /* multiply: v[i] may be negative */
        } else {
            r = -sh >= 63 ? 0 : ps_rshr64(v[i], (unsigned)(-sh));
        }
        if (r > 1024) r = 1024;
        if (r < -1024) r = -1024;
        out[i] = (int32_t)r;
    }
    *dx = out[0];
    *dy = out[1];
}

/* Fine search + ICA for node k around integer centre (cxq, cyq). Writes mdx/mdy/mconf[k]. */
static void psa_match_node(psa_ctx *c, int32_t k, int32_t px0, int32_t py0, int32_t cxq, int32_t cyq)
{
    const psa_geom *g = &c->g;
    const ps_params *p = c->job->params;
    psa_node *nd = &c->nodes[k];
    const int16_t *pt = psa_patch(c, k);
    const int32_t sf = g->sf;
    uint32_t sad[9 * 9];
    uint32_t best = 0xffffffffu;
    int32_t bxo = 0, byo = 0;
    c->mconf[k] = 0;
    c->mdx[k] = cxq * (1 << 9);
    c->mdy[k] = cyq * (1 << 9);
    uint32_t t0 = ps_prof_begin(c->job);
    for (int32_t oy = -sf; oy <= sf; ++oy)
        for (int32_t ox = -sf; ox <= sf; ++ox) {
            uint32_t s = psa_sad(c, pt, px0 + cxq + ox, py0 + cyq + oy, 0xffffffffu);
            sad[(oy + sf) * (2 * sf + 1) + (ox + sf)] = s;
            if (s < best || (s == best && ps_abs32(ox) + ps_abs32(oy) < ps_abs32(bxo) + ps_abs32(byo))) {
                best = s; bxo = ox; byo = oy;
            }
        }
    if (sf > 0 && (ps_abs32(bxo) == sf || ps_abs32(byo) == sf)) goto done;
    int32_t vx = (cxq + bxo) * (1 << 10), vy = (cyq + byo) * (1 << 10);
    if (sf > 0) {
        int32_t w = 2 * sf + 1, ci = (byo + sf) * w + (bxo + sf);
        /* 64-bit: SAD differences of large or high-contrast patches overflow (sm - sp) * 512 */
        int64_t sm = sad[ci - 1] >> 1, s0 = sad[ci] >> 1, sp = sad[ci + 1] >> 1;
        int64_t den = sm + sp - 2 * s0;
        if (den > 0) vx += (int32_t)ps_clamp64(ps_sdiv64((sm - sp) * 512, den), -512, 512);
        sm = sad[ci - w] >> 1; sp = sad[ci + w] >> 1;
        den = sm + sp - 2 * s0;
        if (den > 0) vy += (int32_t)ps_clamp64(ps_sdiv64((sm - sp) * 512, den), -512, 512);
    }
    int32_t sx = vx, sy = vy;
    uint64_t ssr = 0;
    int iters = p->ica_iterations;
    int have_res = 0;
    for (int it = 0; it < iters; ++it) {
        /* symmetric fractions: reference at s, frame at V + s, s = (1/2 - frac V) / 2 */
        int32_t srx = (512 - (vx & 1023)) >> 1, sry = (512 - (vy & 1023)) >> 1;   /* Q10 */
        int32_t wrx = (srx + 2) >> 2, wry = (sry + 2) >> 2;                       /* Q8 */
        int32_t wfx = (vx + srx + 2) >> 2, wfy = (vy + sry + 2) >> 2;
        int64_t bx, by;
        psa_warp(c, k, px0, py0, wfx, wfy, wrx, wry, &bx, &by, &ssr);
        have_res = 1;
        int32_t dx, dy;
        psa_delta(nd, bx, by, &dx, &dy);
        vx = (wfx - wrx) * 4 - dx;
        vy = (wfy - wry) * 4 - dy;
        if (ps_abs32(vx - sx) > 2048 || ps_abs32(vy - sy) > 2048) goto done;
        if (ps_abs32(dx) < 4 && ps_abs32(dy) < 4) break;
    }
    {
        /* the matched frame patch must lie inside the image (clamped samples are not data) */
        int32_t fx0 = px0 + (vx >> 10), fy0 = py0 + (vy >> 10);
        if (fx0 < 0 || fy0 < 0 || fx0 + g->P + 1 > g->qw - 1 || fy0 + g->P + 1 > g->qh - 1) goto done;
    }
    uint32_t cres = 4096u;
    if (have_res) {
        uint64_t msr = ps_udiv64(ssr >> 4, (uint64_t)(g->P * g->P));       /* Q8 S^2 */
        uint64_t allow = (uint64_t)nd->sig2_q8 + (nd->gm2_q8 >> 6) + 64u;
        uint64_t rho = ps_udiv64(msr << 8, allow);                           /* Q8 */
        if (rho >= 12u * 256u) cres = 0;
        else if (rho > 3u * 256u) cres = (uint32_t)ps_udiv64((12u * 256u - rho) * 4096u, 9u * 256u);
    }
    c->mdx[k] = (vx + 1) >> 1;
    c->mdy[k] = (vy + 1) >> 1;
    c->mconf[k] = (int32_t)(((uint32_t)nd->conf_tex * cres) >> 12);
done:
    ps_prof_end(c->job, PS_STAGE_ESTIMATE, t0);
}

/* Coarse SAD on thumbnails for node with patch origin (px0, py0). Result relative to `it`. */
static uint32_t psa_coarse(const psa_ctx *c, int32_t px0, int32_t py0, int32_t itx, int32_t ity,
                           int32_t *ox, int32_t *oy)
{
    const psa_geom *g = &c->g;
    int32_t tx0 = ps_clamp32(((px0 + (g->P >> 1)) >> 2) - (PSA_TILE >> 1), 0, g->tw - PSA_TILE);
    int32_t ty0 = ps_clamp32(((py0 + (g->P >> 1)) >> 2) - (PSA_TILE >> 1), 0, g->th - PSA_TILE);
    uint32_t best = 0xffffffffu;
    int32_t bx = 0, by = 0;
    for (int32_t dy = -g->rt; dy <= g->rt; ++dy)
        for (int32_t dx = -g->rt; dx <= g->rt; ++dx) {
            uint32_t s = 0;
            for (int32_t y = 0; y < PSA_TILE && s < best; ++y) {
                const int16_t *r = c->thumb_ref + (size_t)(ty0 + y) * (size_t)g->tw + tx0;
                int32_t fy = ps_clamp32(ty0 + y + ity + dy, 0, g->th - 1);
                const int16_t *f = c->thumb_frm + (size_t)fy * (size_t)g->tw;
                for (int32_t x = 0; x < PSA_TILE; ++x) {
                    int32_t fx = ps_clamp32(tx0 + x + itx + dx, 0, g->tw - 1);
                    s += (uint32_t)ps_abs32(f[fx] - r[x]);
                }
            }
            if (s < best || (s == best && ps_abs32(dx) + ps_abs32(dy) < ps_abs32(bx) + ps_abs32(by))) {
                best = s; bx = dx; by = dy;
            }
        }
    *ox = bx;
    *oy = by;
    return best;
}

static int32_t psa_hist_median(const uint32_t *h, int32_t rt)
{
    uint32_t tot = 0;
    for (int32_t i = 0; i < 2 * rt + 1; ++i) tot += h[i];
    if (!tot) return 0;
    uint32_t half = (tot + 1u) >> 1, cum = 0;
    for (int32_t i = 0; i < 2 * rt + 1; ++i) {
        cum += h[i];
        if (cum >= half) return i - rt;
    }
    return 0;
}

/* ------------------------------------------------------------------ fit */

/* Model value at node offset (X2, Y2) (raw px Q1 from the model centre), Q8. Slopes Q24:
 * |slope| < 1/16 (2^20) and |X2|, |Y2| < 2^14, so the sum stays below 2^35 in int64. */
PS_INLINE int32_t psa_model(const int32_t *A, int axis, int32_t X2, int32_t Y2)
{
    int64_t v = (int64_t)A[2 * axis] * X2 + (int64_t)A[2 * axis + 1] * Y2;   /* Q25 */
    return A[4 + axis] + (int32_t)ps_rshr64(v, 17);
}

/* round(n / d) for d > 0, either sign of n (one 64-bit divide). */
static int64_t psa_sdiv_round(int64_t n, int64_t d)
{
    int64_t q = (int64_t)ps_udiv64(psa_abs64(n) + ((uint64_t)d >> 1), (uint64_t)d);
    return n < 0 ? -q : q;
}

/* Solve the symmetric 2x2 system [a b; b c] (s0 s1) = (u0 u1), a, c > 0, with Jacobi
 * equilibration to 30 bits (products stay in int64) and Cramer's rule; out_k = s_k * 2^qo.
 * Refuses (returns 1) when 1 - rho^2 = det / (a c) < 1/4096. */
static int psa_solve2(int64_t a, int64_t b, int64_t c, int64_t u0, int64_t u1, int32_t qo,
                      int32_t *out)
{
    if (a <= 0 || c <= 0) return 1;
    int32_t ba = psa_bits64((uint64_t)a), bc = psa_bits64((uint64_t)c);
    int32_t ea = ba > 30 ? (ba - 30 + 1) >> 1 : 0, ec = bc > 30 ? (bc - 30 + 1) >> 1 : 0;
    int64_t m00 = ps_rshr64(a, (unsigned)(2 * ea)), m11 = ps_rshr64(c, (unsigned)(2 * ec));
    int64_t m01 = ps_rshr64(b, (unsigned)(ea + ec));
    int64_t r0 = u0 >> ea, r1 = u1 >> ec;
    uint64_t mr = psa_abs64(r0) > psa_abs64(r1) ? psa_abs64(r0) : psa_abs64(r1);
    int32_t er = psa_bits64(mr) - 31;
    if (er < 0) er = 0;
    r0 = ps_rshr64(r0, (unsigned)er);
    r1 = ps_rshr64(r1, (unsigned)er);
    int64_t det = m00 * m11 - m01 * m01;
    if (det <= 0 || det < ((m00 * m11) >> 12)) return 1;     /* ill-conditioned */
    out[0] = psa_div_shift(m11 * r0 - m01 * r1, det, er - ea + qo);
    out[1] = psa_div_shift(m00 * r1 - m01 * r0, det, er - ec + qo);
    return 0;
}

int ps_affine_fit(const int32_t *rx, const int32_t *ry, const int32_t *dx, const int32_t *dy,
                  const int32_t *w, int32_t n, int affine, int32_t *A, uint32_t *used)
{
    /* Bounds (int64): w <= 4096 (Q12), |X|, |Y| < 2^14 (raw Q1 within 8256 px), |d| < 2^17
     * (Q8), n < 2^16 nodes (grid step >= 32): every sum below stays under 2^59. */
    int64_t sw = 0, sdx = 0, sdy = 0, sX = 0, sY = 0;
    uint32_t cnt = 0;
    for (int32_t k = 0; k < n; ++k) {
        if (w[k] <= 0) continue;
        sw += w[k];
        sdx += (int64_t)w[k] * dx[k];
        sdy += (int64_t)w[k] * dy[k];
        sX += (int64_t)w[k] * rx[k];
        sY += (int64_t)w[k] * ry[k];
        ++cnt;
    }
    *used = cnt;
    if (!cnt || sw <= 0) return -1;
    /* rounded weighted means: node position (raw Q1) and displacement (Q8) */
    const int64_t xb = psa_sdiv_round(sX, sw), yb = psa_sdiv_round(sY, sw);
    const int64_t dbx = psa_sdiv_round(sdx, sw), dby = psa_sdiv_round(sdy, sw);
    if (affine && cnt >= 3) {
        /* Umeyama-style demeaning (findings F4, F5): positions and displacements are centred
         * on their weighted means, so the translation decouples from the slopes and only a
         * 2x2 system is left. The means are rounded; the exact centred moments follow from
         * the remainders e = sum w (v - vb) (|e| <= sw / 2):
         * sum w (X - Xm)(D - Dm) = sum w (X - xb)(D - db) - eX eD / sw. */
        const int64_t ex = sX - xb * sw, ey = sY - yb * sw;
        const int64_t edx = sdx - dbx * sw, edy = sdy - dby * sw;
        int64_t sxx = 0, sxy = 0, syy = 0, sxu = 0, syu = 0, sxv = 0, syv = 0;
        for (int32_t k = 0; k < n; ++k) {
            int64_t wk = w[k];
            if (wk <= 0) continue;
            int64_t X = rx[k] - xb, Y = ry[k] - yb, U = dx[k] - dbx, V = dy[k] - dby;
            sxx += wk * X * X; sxy += wk * X * Y; syy += wk * Y * Y;
            sxu += wk * X * U; syu += wk * Y * U;
            sxv += wk * X * V; syv += wk * Y * V;
        }
        sxx -= psa_sdiv_round(ex * ex, sw);
        sxy -= psa_sdiv_round(ex * ey, sw);
        syy -= psa_sdiv_round(ey * ey, sw);
        sxu -= psa_sdiv_round(ex * edx, sw);
        syu -= psa_sdiv_round(ey * edx, sw);
        sxv -= psa_sdiv_round(ex * edy, sw);
        syv -= psa_sdiv_round(ey * edy, sw);
        /* slopes: Q8 / Q1 -> Q7, << 17 = Q24 */
        int32_t sx[2], sy[2];
        if (!psa_solve2(sxx, sxy, syy, sxu, syu, 17, sx) &&
            !psa_solve2(sxx, sxy, syy, sxv, syv, 17, sy)) {
            /* sanity: slopes beyond 1/16 are not a rigid camera motion */
            const int32_t lim = 1 << 20;
            if (ps_abs32(sx[0]) < lim && ps_abs32(sx[1]) < lim &&
                ps_abs32(sy[0]) < lim && ps_abs32(sy[1]) < lim) {
                /* Scaled by multiplication: << on a negative int64_t is undefined in C11. */
                const int64_t q17 = (int64_t)1 << 17;
                /* t(centre) = Dm - S Xm in Q25: Dm = db + eD / sw (Q8 << 17), S Xm = S (xb, yb)
                 * + S (eX, eY) / sw (Q24 * Q1); |S| < 2^20 and |e| < 2^27, so S e < 2^48. */
                int64_t tx = (dbx * q17 + psa_sdiv_round(edx * q17, sw))
                           - ((int64_t)sx[0] * xb + (int64_t)sx[1] * yb)
                           - psa_sdiv_round((int64_t)sx[0] * ex + (int64_t)sx[1] * ey, sw);
                int64_t ty = (dby * q17 + psa_sdiv_round(edy * q17, sw))
                           - ((int64_t)sy[0] * xb + (int64_t)sy[1] * yb)
                           - psa_sdiv_round((int64_t)sy[0] * ex + (int64_t)sy[1] * ey, sw);
                tx = ps_rshr64(tx, 17);
                ty = ps_rshr64(ty, 17);
                if (psa_abs64(tx) < ((uint64_t)1 << 30) && psa_abs64(ty) < ((uint64_t)1 << 30)) {
                    A[0] = sx[0]; A[1] = sx[1]; A[2] = sy[0]; A[3] = sy[1];
                    A[4] = (int32_t)tx; A[5] = (int32_t)ty;
                    return 0;
                }
            }
        }
    }
    A[0] = A[1] = A[2] = A[3] = 0;
    A[4] = (int32_t)dbx;
    A[5] = (int32_t)dby;
    return 1;
}

/* Weighted fit of the model to nodes with w > 0. affine: 0/1. A out (slopes Q24). Returns
 * 0 on success (affine or translation only), nonzero when no node has weight. */
static int psa_fit_once(psa_ctx *c, int affine, int32_t *A, uint32_t *used)
{
    return ps_affine_fit(c->rx, c->ry, c->mdx, c->mdy, c->w, c->g.n, affine, A, used) < 0;
}

/* Robust start (a): component-wise median translation of the measured nodes. */
static void psa_median_start(psa_ctx *c, int32_t *A)
{
    const int32_t n = c->g.n;
    uint32_t m = 0;
    for (int32_t k = 0; k < n; ++k)
        if (c->mconf[k] > 0) { c->t1[m] = c->mdx[k]; c->t2[m] = c->mdy[k]; ++m; }
    A[4] = psa_select(c->t1, m, m >> 1);
    A[5] = psa_select(c->t2, m, m >> 1);
}

/* Robust start (b): the measured node whose value has the largest confidence within
 * +-0.15 px (Q8 38) on both axes. Candidates are subsampled to at most 1024 per frame. */
static void psa_consensus_start(psa_ctx *c, int32_t *A)
{
    const int32_t n = c->g.n, T = 38;
    uint32_t m = 0;
    for (int32_t k = 0; k < n; ++k)
        if (c->mconf[k] > 0) ++m;
    uint32_t sh = 0;
    while ((m >> sh) > 1024u) ++sh;
    uint64_t best = 0;
    uint32_t idx = 0;
    for (int32_t k = 0; k < n; ++k) {
        if (c->mconf[k] <= 0) continue;
        if (idx++ & ((1u << sh) - 1u)) continue;
        uint64_t sc = 0;
        for (int32_t q = 0; q < n; ++q) {
            if (c->mconf[q] <= 0) continue;
            if (ps_abs32(c->mdx[q] - c->mdx[k]) <= T && ps_abs32(c->mdy[q] - c->mdy[k]) <= T)
                sc += (uint64_t)c->mconf[q];
        }
        if (sc > best) {
            best = sc;
            A[4] = c->mdx[k];
            A[5] = c->mdy[k];
        }
    }
}

/* Tukey IRLS from A. Residual scale c = 4 * max(median residual, 0.02 px): over all measured
 * nodes (inlier_scale = 0), or over the nodes within 0.5 px of the model (inlier_scale = 1).
 * Leaves the final weights in c->w. */
static void psa_irls(psa_ctx *c, int affine, int32_t *A, int inlier_scale)
{
    const int32_t n = c->g.n;
    for (int it = 0; it < PSA_IRLS_ITERS; ++it) {
        uint32_t q = 0;
        for (int32_t k = 0; k < n; ++k) {
            if (c->mconf[k] <= 0) continue;
            int32_t ex = c->mdx[k] - psa_model(A, 0, c->rx[k], c->ry[k]);
            int32_t ey = c->mdy[k] - psa_model(A, 1, c->rx[k], c->ry[k]);
            int32_t rr = (int32_t)ps_isqrt64((uint64_t)((int64_t)ex * ex + (int64_t)ey * ey));
            c->t2[k] = rr;
            if (!inlier_scale || rr < 128) c->t1[q++] = rr;
        }
        int32_t med = q ? psa_select(c->t1, q, q >> 1) : 5;
        int32_t cc = 4 * ps_max32(med, 5);                       /* 0.02 px Q8 = 5 */
        uint64_t inv = ps_udiv64((uint64_t)1 << 40, (uint64_t)cc * (uint64_t)cc);
        for (int32_t k = 0; k < n; ++k) {
            c->w[k] = 0;
            if (c->mconf[k] <= 0) continue;
            uint64_t u = ((uint64_t)c->t2[k] * (uint64_t)c->t2[k] * inv) >> 28;   /* Q12 */
            if (u >= 4096u) continue;
            uint32_t tw = (uint32_t)(((4096u - u) * (4096u - u)) >> 12);
            c->w[k] = (int32_t)(((uint32_t)c->mconf[k] * tw) >> 12);
            if (!c->w[k]) c->w[k] = 1;
        }
        uint32_t used = 0;
        if (psa_fit_once(c, affine, A, &used) || (int32_t)used < 3) break;
    }
}

/* Confidence explained by model A inside a fixed 0.25 px (Q8 64) Tukey window. */
static uint64_t psa_score(const psa_ctx *c, const int32_t *A)
{
    const int32_t n = c->g.n;
    uint64_t s = 0;
    for (int32_t k = 0; k < n; ++k) {
        if (c->mconf[k] <= 0) continue;
        int32_t ex = c->mdx[k] - psa_model(A, 0, c->rx[k], c->ry[k]);
        int32_t ey = c->mdy[k] - psa_model(A, 1, c->rx[k], c->ry[k]);
        uint64_t r2 = (uint64_t)((int64_t)ex * ex + (int64_t)ey * ey);
        if (r2 >= 64u * 64u) continue;
        uint64_t u = r2;                             /* r2 / 64^2 in Q12 */
        uint64_t tw = ((4096u - u) * (4096u - u)) >> 12;
        s += ((uint64_t)(uint32_t)c->mconf[k] * tw) >> 12;
    }
    return s;
}

/* Robust fit of frame f from mdx/mdy/mconf; fills field nodes, affine, stats. */
static void psa_fit_frame(psa_ctx *c, ps_field *f, ps_align_stats *stats, int32_t pdx, int32_t pdy)
{
    const psa_geom *g = &c->g;
    const ps_params *p = c->job->params;
    const int32_t n = g->n;
    int affine = p->field_model >= 1;
    int32_t A[6] = { 0, 0, 0, 0, pdx, pdy };
    uint32_t meas = 0, accepted = 0;

    /* node centre positions relative to the model centre, raw Q1 */
    for (int32_t j = 0; j < g->ny; ++j) {
        int32_t py0 = psa_patch_y0(g, j);
        int32_t cy2 = 2 * (g->oy + 2 * py0 + g->P) - 1;
        for (int32_t i = 0; i < g->nx; ++i) {
            int32_t px0 = psa_patch_x0(g, i);
            int32_t k = j * g->nx + i;
            c->rx[k] = 2 * (g->ox + 2 * px0 + g->P) - 1 - 2 * g->cx;
            c->ry[k] = cy2 - 2 * g->cy;
            if (c->mconf[k] > 0) ++meas;
        }
    }

    /* spread: max over nodes of the 3x3 range of measured displacements */
    uint32_t spread = 0;
    for (int32_t j = 0; j < g->ny; ++j)
        for (int32_t i = 0; i < g->nx; ++i) {
            int32_t k = j * g->nx + i;
            if (c->mconf[k] <= 0) continue;
            int32_t lx = c->mdx[k], hx = lx, ly = c->mdy[k], hy = ly, cnt = 0;
            for (int32_t dj = -1; dj <= 1; ++dj)
                for (int32_t di = -1; di <= 1; ++di) {
                    int32_t ii = i + di, jj = j + dj;
                    if (ii < 0 || jj < 0 || ii >= g->nx || jj >= g->ny) continue;
                    int32_t q = jj * g->nx + ii;
                    if (c->mconf[q] <= 0) continue;
                    lx = ps_min32(lx, c->mdx[q]); hx = ps_max32(hx, c->mdx[q]);
                    ly = ps_min32(ly, c->mdy[q]); hy = ps_max32(hy, c->mdy[q]);
                    ++cnt;
                }
            if (cnt > 1) {
                uint32_t s = (uint32_t)ps_max32(hx - lx, hy - ly);
                if (s > spread) spread = s;
            }
        }

    int32_t need = ps_max32(3, n >> 4);   /* 1/16 of the nodes: flat scenes have few textured ones */
    int valid = 0;
    uint32_t rms = 0;
    for (int32_t k = 0; k < n; ++k) c->fw[k] = 0;
    if ((int32_t)meas >= need) {
        /* Two robust starts, kept apart because periodic or aliased texture can lock many nodes
         * onto wrong SAD minima (full-size chart: up to 60% of the accepted nodes, scattered
         * over several wrong values): (a) the component-wise median translation with the
         * residual scale from all nodes, (b) the confidence-weighted consensus translation
         * (densest cluster) with the scale from its inliers. The model that explains more
         * confidence within a fixed 0.25 px Tukey window wins; ties keep (a). */
        int32_t Aa[6];
        A[0] = A[1] = A[2] = A[3] = 0;
        psa_median_start(c, A);
        psa_irls(c, affine, A, 0);
        for (int q = 0; q < 6; ++q) Aa[q] = A[q];
        uint64_t score_a = psa_score(c, Aa);
        int32_t Ab[6] = { 0, 0, 0, 0, A[4], A[5] };
        psa_consensus_start(c, Ab);
        psa_irls(c, affine, Ab, 1);
        uint64_t score_b = psa_score(c, Ab);
        if (score_b > score_a) {
            for (int q = 0; q < 6; ++q) A[q] = Ab[q];
        } else {
            A[0] = A[1] = A[2] = A[3] = 0;
            psa_median_start(c, A);
            psa_irls(c, affine, A, 0);    /* deterministic: restores the weights of (a) */
        }
        accepted = 0;
        uint64_t s2 = 0;
        for (int32_t k = 0; k < n; ++k) {
            if (c->w[k] <= 0) continue;
            int32_t ex = c->mdx[k] - psa_model(A, 0, c->rx[k], c->ry[k]);
            int32_t ey = c->mdy[k] - psa_model(A, 1, c->rx[k], c->ry[k]);
            s2 += (uint64_t)((int64_t)ex * ex + (int64_t)ey * ey);
            c->fw[k] = c->w[k];
            ++accepted;
        }
        if (accepted) rms = ps_isqrt64(ps_udiv64(s2, accepted));
        valid = (int32_t)accepted >= need;
    }

    uint32_t t0 = ps_prof_begin(c->job);
    /* local residuals (model 2): measured minus model at accepted nodes */
    int local = valid && p->field_model == 2;
    if (local) {
        for (int32_t k = 0; k < n; ++k) {
            if (c->fw[k] > 0) {
                c->t1[k] = c->mdx[k] - psa_model(A, 0, c->rx[k], c->ry[k]);
                c->t2[k] = c->mdy[k] - psa_model(A, 1, c->rx[k], c->ry[k]);
            }
        }
    }
    for (int32_t j = 0; j < g->ny; ++j)
        for (int32_t i = 0; i < g->nx; ++i) {
            int32_t k = j * g->nx + i;
            int32_t X2 = 2 * (g->left + i * g->step - g->cx);
            int32_t Y2 = 2 * (g->top + j * g->step - g->cy);
            int32_t dx = psa_model(A, 0, X2, Y2), dy = psa_model(A, 1, X2, Y2);
            if (local) {
                int32_t vxs[9], vys[9];
                uint32_t m = 0;
                for (int32_t dj = -1; dj <= 1; ++dj)
                    for (int32_t di = -1; di <= 1; ++di) {
                        int32_t ii = i + di, jj = j + dj;
                        if (ii < 0 || jj < 0 || ii >= g->nx || jj >= g->ny) continue;
                        int32_t q = jj * g->nx + ii;
                        if (c->fw[q] <= 0) continue;
                        vxs[m] = c->t1[q];
                        vys[m] = c->t2[q];
                        ++m;
                    }
                if (m) {
                    dx += ps_clamp32(psa_select(vxs, m, m >> 1), -512, 512);
                    dy += ps_clamp32(psa_select(vys, m, m >> 1), -512, 512);
                }
            }
            f->dx_q8[k] = dx;
            f->dy_q8[k] = dy;
            f->confidence[k] = (uint16_t)ps_clamp32(c->fw[k], 0, 4096);
        }
    /* public model: slopes Q24 -> Q16 (reporting only; the nodes above use Q24) */
    for (int q = 0; q < 4; ++q) f->affine_q16[q] = ps_rshr32(A[q], 8);
    f->affine_q16[4] = A[4];
    f->affine_q16[5] = A[5];
    f->spread_q8 = spread;
    f->residual_q8 = (uint16_t)(rms > 65535u ? 65535u : rms);
    f->valid = (uint8_t)(valid ? 1 : 0);
    stats->nodes_total = (uint32_t)n;
    stats->nodes_accepted = valid ? accepted : 0u;
    stats->residual_rms_q8 = rms;
    ps_prof_end(c->job, PS_STAGE_ALIGN, t0);
}

/* -------------------------------------------------------------- driver */

static int psa_reference_pass(psa_ctx *c, unsigned ref, uint32_t units)
{
    const psa_geom *g = &c->g;
    psa_stream_reset(c, ref, g->bw > 0, g->handheld ? c->thumb_ref : 0);
    for (int32_t j = 0; j < g->ny; ++j) {
        if (psa_check_cancel(c)) return PS_ERR_CANCELLED;
        int32_t py0 = psa_patch_y0(g, j);
        int rc = psa_advance(c, py0 + g->P + 1);
        if (rc) return rc;
        uint32_t t0 = ps_prof_begin(c->job);
        for (int32_t i = 0; i < g->nx; ++i) psa_ref_node(c, j * g->nx + i, psa_patch_x0(g, i), py0);
        ps_prof_end(c->job, PS_STAGE_ESTIMATE, t0);
        psa_progress(c, (uint32_t)(j + 1), units * (uint32_t)g->ny);
    }
    /* the rest of the frame feeds the noise statistics and the thumbnail */
    return psa_advance(c, g->qh - 1);
}

static int psa_frame_pass(psa_ctx *c, unsigned frame, int32_t pq_x, int32_t pq_y,
                          uint32_t unit, uint32_t units)
{
    const psa_geom *g = &c->g;
    const int32_t vix = (pq_x + 512) >> 10, viy = (pq_y + 512) >> 10;   /* quad px */
    const int32_t itx = (pq_x + 2048) >> 12, ity = (pq_y + 2048) >> 12; /* thumb px */
    psa_stream_reset(c, frame, 0, g->handheld ? c->thumb_frm : 0);
    if (g->handheld) {
        ps_zero(c->histx, (size_t)(2 * g->rt + 1) * 4u);
        ps_zero(c->histy, (size_t)(2 * g->rt + 1) * 4u);
    }
    for (int32_t k = 0; k < g->n; ++k) { c->mconf[k] = 0; c->mdx[k] = pq_x >> 1; c->mdy[k] = pq_y >> 1; }
    for (int32_t j = 0; j < g->ny; ++j) {
        if (psa_check_cancel(c)) return PS_ERR_CANCELLED;
        int32_t py0 = psa_patch_y0(g, j);
        int32_t cmin = viy, cmax = viy, gcx = vix, gcy = viy;
        int rc;
        if (g->handheld) {
            int32_t ty0 = ps_clamp32(((py0 + (g->P >> 1)) >> 2) - (PSA_TILE >> 1), 0, g->th - PSA_TILE);
            int32_t tneed = ps_clamp32(ty0 + PSA_TILE - 1 + ity + g->rt, 0, g->th - 1);
            rc = psa_advance(c, 4 * tneed + 3);
            if (rc) return rc;
            uint32_t t0 = ps_prof_begin(c->job);
            for (int32_t i = 0; i < g->nx; ++i) {
                int32_t k = j * g->nx + i, ox, oy;
                c->cval[k] = 0;
                if (!c->nodes[k].conf_tex) continue;
                if (psa_poll(c, PSA_W_COARSE)) return PS_ERR_CANCELLED;
                psa_coarse(c, psa_patch_x0(g, i), py0, itx, ity, &ox, &oy);
                c->cdx[k] = (int8_t)ox;
                c->cdy[k] = (int8_t)oy;
                c->cval[k] = 1;
                c->histx[ox + g->rt]++;
                c->histy[oy + g->rt]++;
            }
            ps_prof_end(c->job, PS_STAGE_ESTIMATE, t0);
            int32_t mx = psa_hist_median(c->histx, g->rt), my = psa_hist_median(c->histy, g->rt);
            cmin = 0x7fffffff;
            cmax = -0x7fffffff;
            for (int32_t i = 0; i < g->nx; ++i) {
                int32_t k = j * g->nx + i;
                int32_t ox = mx, oy = my;
                if (c->cval[k] && ps_abs32(c->cdx[k] - mx) <= 2 && ps_abs32(c->cdy[k] - my) <= 2) {
                    ox = c->cdx[k];
                    oy = c->cdy[k];
                }
                /* reuse cdx/cdy for the fine centre in quad px relative to the global one */
                c->cdx[k] = (int8_t)(ox - mx);
                c->cdy[k] = (int8_t)(oy - my);
                cmin = ps_min32(cmin, 4 * (ity + oy));
                cmax = ps_max32(cmax, 4 * (ity + oy));
            }
            gcx = 4 * (itx + mx);
            gcy = 4 * (ity + my);
        }
        int32_t lo = py0 + cmin - g->margin, hi = py0 + g->P - 1 + cmax + g->margin;
        rc = psa_advance(c, hi);
        if (rc) return rc;
        /* hi < 0 (search window wholly above the frame) leaves the ring empty: skip the row */
        if (c->ring_n <= 0) {
            psa_progress(c, unit * (uint32_t)g->ny + (uint32_t)(j + 1), units * (uint32_t)g->ny);
            continue;
        }
        int32_t lo_ok = ps_max32(lo, 0) >= c->ring_y0;
        c->ggain = psa_gain_running(c);
        for (int32_t i = 0; i < g->nx; ++i) {
            int32_t k = j * g->nx + i;
            if (!c->nodes[k].conf_tex) continue;
            int32_t cx = vix, cy = viy;
            if (g->handheld) {
                cx = gcx + 4 * c->cdx[k];
                cy = gcy + 4 * c->cdy[k];
                if (ps_max32(py0 + cy - g->margin, 0) < c->ring_y0) continue;
            } else if (!lo_ok) {
                continue;
            }
            if (psa_poll(c, g->handheld ? (uint32_t)PSA_W_MATCH_HH : (uint32_t)PSA_W_MATCH))
                return PS_ERR_CANCELLED;
            psa_match_node(c, k, psa_patch_x0(g, i), py0, cx, cy);
        }
        psa_progress(c, unit * (uint32_t)g->ny + (uint32_t)(j + 1), units * (uint32_t)g->ny);
    }
    /* the brightness histogram covers the whole frame, like the reference's */
    return psa_advance(c, g->qh - 1);
}

int ps_align(ps_job *job)
{
    if (!job || !job->params || !job->info || !job->arena || !job->source.read_rows) return PS_ERR_ARGS;
    if (job->frames < 2u || job->frames > PS_MAX_FRAMES) return PS_ERR_ARGS;
    const ps_params *p = job->params;
    const unsigned frames = job->frames;
    const unsigned ref = p->reference_frame;
    if (ref >= frames) return PS_ERR_ARGS;
    const ps_frame_info *info = &job->info[ref];
    job->frames_aligned = 0;

    psa_ctx cx;
    psa_ctx *c = &cx;
    ps_zero(c, sizeof(*c));
    c->job = job;
    if (psa_geometry(p, info, &c->g)) return PS_ERR_ARGS;
    const psa_geom *g = &c->g;
    c->bsum = (int32_t)info->black[1] + (int32_t)info->black[2];
    c->white = info->white ? (int32_t)info->white : (int32_t)PS_Z7II_WHITE;

    ps_arena *ar = job->arena;
    ps_state *st = (ps_state *)ps_arena_alloc(ar, sizeof(ps_state));
    if (!st) return PS_ERR_MEMORY;
    ps_zero(st, sizeof(*st));
    job->state = st;
    for (unsigned f = 0; f < frames; ++f) {
        int rc = ps_field_alloc(&job->field[f], ar, (uint32_t)g->nx, (uint32_t)g->ny, (uint32_t)g->step,
                                g->left, g->top, g->cx, g->cy);
        if (rc) return rc;
        ps_zero(&job->align_stats[f], sizeof(job->align_stats[f]));
    }

    size_t mark = ps_arena_mark(ar);
    size_t n = (size_t)g->n;
    int ok = 1;
#define PSA_GET(ptr, type, bytes) do { ptr = (type)ps_arena_alloc(ar, (bytes)); if (!(ptr)) ok = 0; } while (0)
    PSA_GET(c->nodes, psa_node *, n * sizeof(psa_node));
    PSA_GET(c->patches, int16_t *, n * (size_t)g->W2 * (size_t)g->W2 * 2u);
    PSA_GET(c->raw, uint16_t *, (size_t)2 * PSA_CHUNK_Q * (size_t)g->raw_width * 2u);
    PSA_GET(c->ring, int16_t *, (size_t)g->ring_h * (size_t)g->qw * 2u);
    PSA_GET(c->wtmp, int32_t *, ((size_t)(g->P + 1) * (size_t)g->P + (size_t)(2 * g->P + 5) * (size_t)(g->P + 2)) * 4u);
    size_t bw = (size_t)(g->bw ? g->bw : 1), nb = (size_t)(g->bw * g->bh ? g->bw * g->bh : 1);
    PSA_GET(c->nb_s, int32_t *, bw * 4u);
    PSA_GET(c->nb_d, int32_t *, bw * 4u);
    PSA_GET(c->nb_d2, int64_t *, bw * 8u);
    PSA_GET(c->nb_clip, uint8_t *, bw);
    PSA_GET(c->nb_n, int32_t *, bw * 4u);
    PSA_GET(c->prev_g2, uint16_t *, (size_t)g->qw * 2u);
    PSA_GET(c->blk_var, uint32_t *, nb * 4u);
    PSA_GET(c->blk_mean, uint16_t *, nb * 2u);
    PSA_GET(c->blk_tmp, uint32_t *, nb * 4u);
    PSA_GET(c->bin_x, int64_t *, (size_t)PSA_NBINS * 8u);
    PSA_GET(c->bin_v, int64_t *, (size_t)PSA_NBINS * 8u);
    PSA_GET(c->mdx, int32_t *, n * 4u);
    PSA_GET(c->mdy, int32_t *, n * 4u);
    PSA_GET(c->mconf, int32_t *, n * 4u);
    PSA_GET(c->w, int32_t *, n * 4u);
    PSA_GET(c->t1, int32_t *, n * 4u);
    PSA_GET(c->t2, int32_t *, n * 4u);
    PSA_GET(c->rx, int32_t *, n * 4u);
    PSA_GET(c->ry, int32_t *, n * 4u);
    PSA_GET(c->fw, int32_t *, n * 4u);
    c->gbw = g->qw >> PSA_GB_SHIFT;
    c->gbh = g->qh >> PSA_GB_SHIFT;
    if (c->gbw > (g->bw >> 1) || c->gbh > (g->bh >> 1)) c->gbw = c->gbh = 0;   /* lists fit blk_tmp */
    if (!c->gbh) c->gbw = 0;
    {
        size_t gbw = (size_t)(c->gbw ? c->gbw : 1), gnb = (size_t)(c->gbw * c->gbh ? c->gbw * c->gbh : 1);
        PSA_GET(c->gacc, int32_t *, gbw * 12u);
        PSA_GET(c->gclip, uint8_t *, gbw);
        PSA_GET(c->gref, uint16_t *, gnb * 6u);
        if (c->gref) ps_zero(c->gref, gnb * 6u);
    }
    if (g->handheld) {
        size_t tsz = (size_t)g->tw * (size_t)g->th * 2u;
        PSA_GET(c->thumb_ref, int16_t *, tsz);
        PSA_GET(c->thumb_frm, int16_t *, tsz);
        PSA_GET(c->tacc, int32_t *, (size_t)g->tw * 4u);
        PSA_GET(c->cdx, int8_t *, n);
        PSA_GET(c->cdy, int8_t *, n);
        PSA_GET(c->cval, uint8_t *, n);
        PSA_GET(c->histx, uint32_t *, (size_t)(2 * g->rt + 1) * 4u);
        PSA_GET(c->histy, uint32_t *, (size_t)(2 * g->rt + 1) * 4u);
    }
#undef PSA_GET
    if (!ok) { ps_arena_release(ar, mark); return PS_ERR_MEMORY; }
    if (c->blk_var) for (size_t k = 0; k < nb; ++k) c->blk_var[k] = 0xffffffffu;
    if (job->profile && ar->peak > job->profile->arena_peak) job->profile->arena_peak = ar->peak;

    for (unsigned f = 0; f < PS_MAX_FRAMES; ++f)
        for (int s = 0; s < 4; ++s) st->gain_q16[f][s] = 65536u;
    st->gain_mask = 0;
    int rc = psa_reference_pass(c, ref, frames);
    if (rc) { ps_arena_release(ar, mark); return rc; }

    uint32_t t0 = ps_prof_begin(job);
    uint32_t mean_dn = 0;
    rc = psa_noise_estimate(c, info, st, &mean_dn);
    if (rc) { ps_arena_release(ar, mark); return rc; }
    /* a given field replaces its estimate (zero = estimate), with the same floors */
    if (p->noise_alpha_q16)
        st->noise.alpha_q16 = st->align_noise.alpha_q16 =
            (uint32_t)ps_clamp64(p->noise_alpha_q16, 655, 255 * 65536);
    if (p->noise_beta_q8)
        st->noise.beta_q8 = st->align_noise.beta_q8 = (uint32_t)ps_clamp64(p->noise_beta_q8, 64, 0x3fffffff);
    if (p->noise_alpha_q16 || p->noise_beta_q8) st->phys.alpha_q16 = st->phys.beta_q8 = 0u;
    st->noise_fit = st->noise;
    st->noise_capped = (uint32_t)psa_noise_cap(&st->noise, &st->phys);
    {
        uint32_t var = psa_noise_var_q8(&st->noise, (int32_t)mean_dn);       /* Q8 */
        uint32_t sd_q4 = ps_isqrt32(var);                           /* Q4 */
        uint64_t snr = sd_q4 ? ps_udiv64((uint64_t)mean_dn << 12, sd_q4) : 0u;
        st->snr_q8 = snr > 0xffffffffu ? 0xffffffffu : (uint32_t)snr;
    }
    st->align_capped = (uint32_t)psa_node_conf(c, st);
    ps_prof_end(job, PS_STAGE_ALIGN, t0);

    /* reference: zero field */
    {
        ps_field *f = &job->field[ref];
        f->valid = 1;
        job->align_stats[ref].nodes_total = (uint32_t)n;
        job->align_stats[ref].nodes_accepted = (uint32_t)n;
        for (size_t k = 0; k < n; ++k) f->confidence[k] = 4096;
    }

    unsigned valid_frames = 0, unit = 1;
    for (unsigned f = 0; f < frames; ++f) {
        if (f == ref || (job->align_mask && !(job->align_mask & (1u << f)))) continue;
        int32_t pdx = job->init_dx_q8[f] - job->init_dx_q8[ref];
        int32_t pdy = job->init_dy_q8[f] - job->init_dy_q8[ref];
        int32_t pq_x = 2 * pdx, pq_y = 2 * pdy;                       /* quad Q10 */
        rc = psa_frame_pass(c, f, pq_x, pq_y, unit, frames);
        if (rc) { ps_arena_release(ar, mark); return rc; }
        psa_gain_frame(c, st->gain_q16[f]);
        for (int s = 0; s < 4; ++s)
            if (st->gain_q16[f][s] != 65536u) st->gain_mask |= 1u << f;
        psa_fit_frame(c, &job->field[f], &job->align_stats[f], pdx, pdy);
        if (job->field[f].valid) ++valid_frames;
        ++unit;
    }
    if (job->profile && ar->peak > job->profile->arena_peak) job->profile->arena_peak = ar->peak;
    ps_arena_release(ar, mark);
    if (job->hal.progress) job->hal.progress(job->hal.ctx, 400u);
    job->frames_aligned = valid_frames + 1u;
    return valid_frames ? PS_OK : PS_ERR_ALIGN;
}
