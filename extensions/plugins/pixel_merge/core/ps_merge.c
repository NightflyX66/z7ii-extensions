/* SPDX-License-Identifier: MIT */
/*
 * ps_merge.c: pass 2 of the advanced pixel-shift merge (docs/advanced-pixel-shift/DESIGN.md,
 * "Pass 2"). Band-streamed kernel regression over all valid frames.
 *
 * Per band of output rows:
 *   1. reference rows -> per-quad guide (R, G, B in Q1, s = 16*sqrt(G)) -> local statistics for
 *      robustness and structure tensor -> kernel class per reference quad (u8);
 *   2. every non-reference valid frame: read the rows the band needs (field bounds + halo),
 *      evaluate the displacement field on a 16 raw px grid, warp the frame guide to the
 *      reference quads, robustness R (u8 per reference quad, 3x3 min filter), then gather
 *      accumulation of the 2x2 / 3x3 Bayer window into num/den (u32, +1024 offset);
 *   3. the reference frame last: weights floored, fallback class where the other frames were
 *      mostly rejected;
 *   4. normalise with a clz-normalised reciprocal (table + one Newton step), scale to 65535 at
 *      white, emit rows (and the coverage mask) in order.
 *
 * Units shared with ps_common.c (see its header block): s(x) = 16*sqrt(max(x,0)) on the
 * black-subtracted green quad value, gradients = forward differences of s between adjacent
 * quads, tensor = sum over the 3x3 quad neighbourhood (9 terms), d_tr in s-units Q12, d_th
 * dimensionless Q12.
 *
 * Additions to DESIGN.md, all measured on synthetic bursts (tests/test_core_merge.c):
 *   - robustness sigma^2 = max(var_ref, var_warped) + 2*noise/9 + unresolved detail, where the
 *     unresolved detail is the energy of (g1 - g2) above its noise expectation. Without the max,
 *     sharp edges at the 3x3 window border were rejected (bilinear warp blur); without the
 *     detail term, near-Nyquist texture (aliased differently in each shifted frame) was.
 *   - D uses lambda1_eff = max(lambda1_G, lambda1_R/2, lambda1_B/2) so chroma-only texture is
 *     not smoothed by the denoise kernel; anisotropic classes need green dominance and green
 *     pair agreement (no detail above the quad Nyquist limit, whose orientation is aliased).
 *
 *   - (integration) green-pair differences along both diagonals (g1 - g2 of the quad and g1 -
 *     g2 of the next quad) above 4x their noise expectation force D = 0: detail above the quad
 *     Nyquist limit (fine bars, zone plates, diagonal stripes) is invisible to the quad tensor
 *     and was blurred by the denoise kernel (4-frame chart: 43.2 -> 47.8 dB).
 *
 *   - (gap G1) same-site motion veto. Two frames whose displacements differ by an
 *     integer vector with an even sum (green lands on green: the reference and step 2 of the
 *     pixel-shift pattern, or steps 1 and 3) sample the same scene points with the same
 *     colour, so their green difference is noise plus jitter times gradient, with no aliasing.
 *     Every frame is paired with the reference or with the next such frame; where the mean
 *     z^2 = d^2 / (2 noise + (0.4 maxstep)^2) over the greens of 3x3 quads exceeds 5, R = 0
 *     for both frames of the pair. A pair is read and merged together (second frame buffer).
 *     Where two different frames tested against the reference both found motion, R = 0 for
 *     every frame (persistent motion); one hit alone vetoes only its own frame (a transient).
 *     Motion-region PSNR on the chart, 8 frames ISO 100: 36.9 -> 43.0 dB (RESULTS.md).
 *
 *   - local motion search: tiles of a frame that the robustness test
 *     rejected get an offset on top of the field from an integer block search; moved tiles are
 *     warped, tested (stricter sigma, no veto) and merged with it. See mg_local. Opt-in
 *     (ps_params.local_motion, default 0) after the held-out check in RESULTS.md: it gained
 *     only on the synthetic chart at 8 frames and lost 0.1-0.43 dB on held-out image scenes.
 *
 *   - (gap F1) clipped highlights. Samples at or above the frame's white level (16383 on the
 *     Z 7II, measured) stay in the accumulation; where every sample of a channel was clipped
 *     the output is exactly 65535 (see MG_CLIPPED). The robustness distance (MG_NZ_CLIPPED,
 *     MG_WCLIP) and the veto leave clipped channels and samples out: a clipped value bounds
 *     the scene but does not measure it, and clipped edges read as motion (2-stop
 *     over-exposed chart, 4 frames, adaptive: 31.5 -> 38.5 dB; RESULTS.md, "Clip level").
 *     Bands without a clipped sample run the unchanged code.
 *
 *   - (gap F2) frame brightness. A frame whose pass-1 gain (ps_state.gain_q16, per CFA site,
 *     Q16) is not 1 has its rows scaled after the read: v' = black + (v - black)*g, clipped
 *     samples kept at white and results above white set to white, so the clip scan,
 *     robustness, veto and accumulation see an equalised frame (3 % drift, 4 frames,
 *     adaptive: 48.1 -> 50.4 dB; RESULTS.md, "Frame brightness"). Unit gains skip it.
 *
 * Freestanding rules: integer only, no runtime '/' or '%', no libc, memory from the arena.
 */
#include "ps_internal.h"
#include "ps_assist.h"

enum {
    MG_LUT_N = 65,                 /* offsets -2..2 raw px at 1/16 px                       */
    MG_LUT_SIZE = 65 * 65,
    MG_ORIENT = 16,
    MG_DLEV = 8,
    MG_CLS_ANISO = 8,              /* iso classes 0..7, aniso 8 + o*8 + d                   */
    MG_CLS_FALLBACK = 136,
    MG_CLASSES_ADAPTIVE = 137,     /* 136 + fallback                                        */
    MG_BLOCK_SHIFT = 4,            /* field evaluated every 16 raw px                       */
    MG_CHUNK = 8,                  /* output rows per emit call                             */
    MG_OFFSET = 1024,              /* keeps num non-negative                                */
    MG_AUTO_BAND = 64,
    MG_REF_FLOOR = 32,             /* reference weight floor, Q15 (= 1 in the Q10 sums)     */
    MG_INVALID = -32768,
    MG_NONE = 255,                 /* no same-site partner                                  */
    MG_DEN = 16,                   /* words for the denominators of a planar row            */
    MG_GS = 8,                     /* int16 per guide quad: R2 G2 B2 sG sR sB g1-g2 g1-g2' */
    /* Noise term (mg_ref_stats) of a reference channel with a clipped sample in its 3x3
     * quads. It exceeds every squared difference of means (at most 30750^2 < 2^30), so
     * mg_robust leaves that channel out of the distance: a clipped sample bounds the value
     * but does not measure it, and clipped edges otherwise read as motion. */
    MG_NZ_CLIPPED = 0x3fffffff,
    MG_WCLIP = 32767,              /* warped guide value with a clipped source sample: mg_robust
                                    * leaves that channel out (values are at most 2 * 15375) */
    MG_FRAME_HALO = 20,            /* extra raw rows per frame read (window+bilinear+stats) */
    MG_LOCAL_R = 24,               /* local motion search radius, raw px (vertically limited
                                    * to the rows the frame buffer already holds)            */
    /* Cooperative scheduling (mg_poll): each kernel reports its work per row as an estimate
     * of cortex-a7 instructions (emulator profile, scale 1 and 2, 8256 px wide), rounded up;
     * hal.yield and hal.cancelled run once per MG_POLL_WORK of it. */
    MG_POLL_WORK = 1 << 24,
    MG_W_GUIDE = 128,              /* per guide quad of mg_ref_guide                        */
    MG_W_STATS = 512,              /* per stats quad of mg_ref_stats                        */
    MG_W_CLASS = 1024,             /* per quad of mg_classes                                */
    MG_W_WARP = 256,               /* per guide quad of mg_warp                             */
    MG_W_VETO = 512,               /* per guide quad of mg_veto                             */
    MG_W_VMEAN = 128,              /* per stats quad of the mg_veto 3x3 mean                */
    MG_W_ROBUST = 768,             /* per stats quad of mg_robust                           */
    MG_W_RMIN = 64,                /* per quad of mg_rmin                                   */
    MG_W_ACC3 = 192,               /* per output pixel of mg_accum, 3x3 window              */
    MG_W_ACC2 = 144,               /* per output pixel of mg_accum, 2x2 window              */
    MG_W_EMIT = 192,               /* per output pixel of mg_emit                           */
    MG_W_ZERO = 32,                /* per output pixel when the num/den rows are cleared    */
    MG_W_SCAN = 4,                 /* per raw sample of the clip scan (mg_any_clip)         */
    MG_W_GAIN = 12,                /* per raw sample of the brightness scaling (mg_gain)    */
    MG_W_TILE = 1 << 21,           /* per tile searched by mg_local                         */
    MG_W_LUT = 1 << 22,            /* per kernel class built by mg_build_lut                */
};

/* Accumulator bounds (mg_accum, mg_fold), checked at build time: kernel weights are at most
 * 32768 (Q15, ps_exp2_neg_q12), a 3x3 window gives one channel at most 5 samples (G: A + D),
 * samples are at most PS_Z7II_WHITE (ps_job_prepare) and black >= 0, so one window adds at
 * most 5 * 32768 * (PS_Z7II_WHITE + MG_OFFSET) >> 5 to a numerator word (the reference
 * shifts by 5, other frames multiply by rw <= 256 and shift by 13). PS_MAX_FRAMES frames must
 * stay below 2^32; the per-window sum before the shift (4 samples of one site) too; the
 * denominators below bit 31 (MG_CLIPPED). */
#define MG_BOUND_W 32768ull
#define MG_BOUND_V ((unsigned long long)PS_Z7II_WHITE + MG_OFFSET)
_Static_assert((unsigned long long)PS_MAX_FRAMES * ((5ull * MG_BOUND_W * MG_BOUND_V) >> 5) < (1ull << 32),
               "merge numerator accumulator overflows at PS_MAX_FRAMES frames");
_Static_assert(4ull * MG_BOUND_W * MG_BOUND_V < (1ull << 32), "per-window numerator overflows");
_Static_assert((unsigned long long)PS_MAX_FRAMES * 5ull * MG_BOUND_W * 257ull / 256ull < (1ull << 31),
               "merge denominator reaches MG_CLIPPED");
#undef MG_BOUND_W
#undef MG_BOUND_V

/* cos(k*pi/16), k = 0..31, Q15 (32767 for 1.0). sin(k*pi/16) = cos((k - 8)*pi/16). */
static const int32_t mg_cos32[32] = {
    32767, 32138, 30274, 27246, 23170, 18205, 12540, 6393,
    0, -6393, -12540, -18205, -23170, -27246, -30274, -32138,
    -32767, -32138, -30274, -27246, -23170, -18205, -12540, -6393,
    0, 6393, 12540, 18205, 23170, 27246, 30274, 32138,
};

PS_INLINE int32_t mg_cos(unsigned k) { return mg_cos32[k & 31u]; }
PS_INLINE int32_t mg_sin(unsigned k) { return mg_cos32[(k - 8u) & 31u]; }

/* ------------------------------------------------------------------ plan */

typedef struct mg_plan {
    uint32_t scale, sh, band_rows, out_w, out_h;
    uint32_t W, H, L, T, Wa, Ha;
    uint32_t rr_max;            /* reference raw rows per band                           */
    uint32_t nqr, nqc;          /* band quads: rows (max), columns                       */
    uint32_t qx0;               /* first active quad column                              */
    uint32_t gw, gh;            /* guide arrays (halo 2)                                 */
    uint32_t sw, shh;           /* stats arrays (halo 1)                                 */
    uint32_t ref_rows, frm_rows, range;
    uint32_t nb, ncorner, ngr;  /* field blocks per row, corners per row, grid rows      */
    uint32_t win, tensor, robust, fallback, classes, pairs, local;
    size_t bytes;
} mg_plan;

PS_INLINE size_t mg_al(size_t b) { return ((b + 63u) & ~(size_t)63u) + 64u; }

static int mg_plan_make(const ps_params *p, const ps_frame_info *ri, uint32_t range, mg_plan *pl)
{
    ps_zero(pl, sizeof(*pl));
    if (p->scale != 1u && p->scale != 2u) return PS_ERR_ARGS;
    if (!ri->raw_width || !ri->raw_height || ri->width < 4u || ri->height < 4u) return PS_ERR_ARGS;
    if ((ri->left | ri->top | ri->width | ri->height) & 1u) return PS_ERR_ARGS;
    if (ri->left + ri->width > ri->raw_width || ri->top + ri->height > ri->raw_height)
        return PS_ERR_ARGS;
    if (ri->raw_width < 8u || (ri->raw_width & 1u)) return PS_ERR_ARGS;

    pl->scale = p->scale;
    pl->sh = p->scale - 1u;
    uint32_t unit = 2u * p->scale;
    uint32_t br = p->band_rows ? p->band_rows : (uint32_t)MG_AUTO_BAND;
    br &= ~(unit - 1u);
    if (br < unit) br = unit;
    pl->W = ri->raw_width;
    pl->H = ri->raw_height;
    pl->L = ri->left;
    pl->T = ri->top;
    pl->Wa = ri->width;
    pl->Ha = ri->height;
    pl->out_w = ri->width * p->scale;
    pl->out_h = ri->height * p->scale;
    if (br > pl->out_h) br = pl->out_h;
    pl->band_rows = br;

    pl->rr_max = br >> pl->sh;
    pl->nqr = (pl->rr_max >> 1) + 1u;
    pl->qx0 = pl->L >> 1;
    pl->nqc = ((pl->L + pl->Wa - 1u) >> 1) - pl->qx0 + 1u;
    pl->gw = pl->nqc + 4u;
    pl->gh = pl->nqr + 4u;
    pl->sw = pl->nqc + 2u;
    pl->shh = pl->nqr + 2u;
    pl->ref_rows = 2u * pl->gh;
    pl->range = range;
    pl->frm_rows = pl->rr_max + (uint32_t)MG_FRAME_HALO + range;
    pl->nb = (pl->Wa + 15u) >> MG_BLOCK_SHIFT;
    pl->ncorner = pl->nb + 3u;
    pl->ngr = ((pl->rr_max + 12u) >> MG_BLOCK_SHIFT) + 3u;

    pl->win = p->algorithm == PS_ALG_FAST ? 2u : 3u;
    pl->tensor = p->algorithm != PS_ALG_FAST;
    pl->robust = p->motion == PS_MOTION_ON ||
                 (p->motion == PS_MOTION_AUTO && p->algorithm != PS_ALG_FAST);
    pl->fallback = p->algorithm != PS_ALG_FAST;
    pl->pairs = pl->robust && p->motion_pairs;
    pl->local = pl->robust && p->local_motion;
    pl->classes = pl->tensor ? (uint32_t)MG_CLASSES_ADAPTIVE : 1u;

    size_t qg = (size_t)pl->gw * pl->gh, qs = (size_t)pl->sw * pl->shh;
    size_t qb = (size_t)pl->nqr * pl->nqc;
    size_t t = 0;
    t += mg_al(256u * 4u);                                         /* reciprocal table */
    if (pl->tensor) t += mg_al(16384u * 2u);                        /* s LUT            */
    t += mg_al((size_t)pl->classes * MG_LUT_SIZE * 2u);             /* weight LUT       */
    t += mg_al((size_t)pl->ref_rows * pl->W * 2u);                  /* reference rows   */
    t += mg_al((size_t)pl->frm_rows * pl->W * 2u);                  /* frame rows       */
    t += mg_al(qg * MG_GS * 2u);                                    /* guide            */
    t += mg_al(qg * 3u * 2u);                                       /* warped guide     */
    if (pl->robust) {
        t += mg_al(qg * 2u);                                        /* veto z^2 sums    */
        t += mg_al(qg);                                             /* veto counts      */
        t += mg_al(qs);                                             /* veto             */
        t += mg_al(qs);                                             /* veto count       */
        if (pl->pairs) t += mg_al((size_t)pl->frm_rows * pl->W * 2u); /* pair frame rows */
        t += mg_al(qs * 3u * 2u);                                   /* mu               */
        t += mg_al(qs * 3u * 4u);                                   /* noise term       */
        t += mg_al(qs * 3u * 4u);                                   /* variance         */
        t += mg_al(qs * 4u);                                        /* unresolved detail */
        if (pl->local) {
            t += 2u * mg_al((size_t)pl->ngr * pl->nb * 2u);         /* tile offsets     */
            t += mg_al((size_t)pl->ngr * pl->nb);                   /* tile scratch     */
        }
    }
    t += mg_al(qs);                                                 /* R before min     */
    t += mg_al(qb);                                                 /* R final          */
    t += mg_al(qb);                                                 /* class            */
    t += mg_al(qb * 2u);                                            /* accumulated R    */
    t += mg_al((size_t)pl->ngr * pl->ncorner * 4u * 2u);            /* field grid       */
    t += mg_al((size_t)pl->ncorner * 4u * 2u);                      /* field row        */
    t += mg_al((size_t)pl->band_rows * pl->out_w * 6u * 4u);        /* num/den          */
    t += mg_al((size_t)MG_CHUNK * pl->out_w * 6u);                  /* output rows      */
    t += mg_al((size_t)MG_CHUNK * pl->out_w);                       /* mask rows        */
    pl->bytes = t;
    return PS_OK;
}

/* Largest vertical displacement range (raw rows) the frame buffer is sized for. */
static uint32_t mg_range_bound(const ps_params *p)
{
    uint32_t s = p->search ? p->search : 4u;
    return 8u * s + 64u;
}

size_t ps_merge_memory(const ps_params *p, unsigned frames, const ps_frame_info *info)
{
    mg_plan pl;
    if (!p || !info || !frames) return 0;
    unsigned ref = p->reference_frame < frames ? p->reference_frame : 0u;
    if (mg_plan_make(p, &info[ref], mg_range_bound(p), &pl)) return 0;
    return pl.bytes;
}

/* --------------------------------------------------------------- context */

typedef struct mg_overlap {
    /* Keep the same directory stride (and cache capacity) on ARM and host. */
    _Alignas(8) uint16_t *data;
    int32_t first;
    uint32_t rows;
} mg_overlap;

typedef struct mg_ctx {
    ps_job *job;
    const ps_params *p;
    mg_plan pl;
    unsigned ref, frames, valid;

    uint32_t *rcp;
    uint16_t *slut;
    uint16_t *lut;
    uint16_t *refbuf, *frmbuf;
    mg_overlap *overlap;
    int16_t *guide;             /* MG_GS int16 per quad (halo 2), see MG_GS               */
    int16_t *warp;              /* R2, G2, B2 per quad (halo 2), MG_INVALID = outside    */
    int16_t *mu;                /* reference 3x3 mean, Q1, per stats quad                 */
    uint32_t *nz, *var;         /* noise term and 3x3 variance of the reference, Q2 DN^2 */
    uint32_t *hfv;              /* unresolved-detail variance per stats quad, Q2 DN^2    */
    uint8_t *rpre, *rfin, *cls;
    uint16_t *vz;               /* same-site veto: z^2 sum per guide quad, Q8            */
    uint8_t *vn, *veto;         /* tested greens per guide quad; veto per stats quad     */
    uint8_t *vcnt;              /* per stats quad: reference tests that found motion     */
    uint16_t *frmbuf2;          /* second frame buffer (pair veto)                       */
    uint8_t partner[PS_MAX_FRAMES];     /* same-site partner frame, MG_NONE = none        */
    uint8_t order[PS_MAX_FRAMES];       /* merge order: the frames of a pair adjacent     */
    uint16_t *accr;
    int16_t *tox, *toy;         /* local motion offset per 16x16 raw tile, raw px Q8      */
    uint8_t *tfl;               /* per tile scratch (support test)                        */
    int32_t tact;               /* a tile of the current frame has an offset              */
    int32_t *grid_dx, *grid_dy, *cdx, *cdy;
    uint32_t *acc;
    uint16_t *out;
    uint8_t *mask;

    int64_t lk[8];              /* lambda1 thresholds (Q24) for D levels 1..7, -1 = never */
    uint32_t scale_q16[3];
    int64_t clip_q8[3];         /* merged value (black subtracted, Q8) taken as clipped    */
    int32_t clip_g[4];          /* clip level in guide units: 2R, G1, G2, 2B (black off)   */
    int ref_clip;               /* the reference rows of the band hold a clipped sample   */
    int frm_clip;               /* the same for the current frame buffer                  */
    int band_clip;              /* some MG_CLIPPED mark was set in this band              */
    const ps_state *st;         /* frame gains (ps_state.gain_q16), 0 = none              */
    uint32_t alpha_q16, beta_q8;
    int32_t dmin[PS_MAX_FRAMES], dmax[PS_MAX_FRAMES];
    uint32_t translations;      /* fast, constant field, all guide windows in bounds */
    int planar;                 /* every frame is a translation: see mg_translation_rows  */
    uint32_t s1_q12, s2_q12, t_q12;
    int64_t mt2;                /* (rob_mt_q8)^2, Q16                                    */
    uint32_t thr, mask_mul;

    /* band state */
    uint32_t oy0, bh;
    struct mg_ctx *helper;        /* optional private row interpolation scratch */
#if defined(Z72_PIXEL_MERGE_PEER) && defined(Z72_SUBJECT_AF_SLAVE)
    ps_trial cpu;
#endif
    uint32_t next, tx, ty;
    int background;
    int32_t ry0, ry1, qy0, nqrb, refy0, m0, ngr_b;
    /* current frame buffer */
    int32_t fy0, lo, hi;
    /* cooperative scheduling, see mg_poll */
    uint32_t work;
    int stop;
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
    struct mg_peer_control *peer;
    struct mg_peer_buffer *peer_buffer;
    uint32_t peer_first;
    int peer_new_band, peer_new_lut;
#endif
} mg_ctx;

/* Adds `work` (MG_W_* units) and, once MG_POLL_WORK has built up, yields and checks for
 * cancellation. Returns nonzero once the job is cancelled: the kernel returns early and
 * mg_band returns PS_ERR_CANCELLED (the partial band is never emitted). The output does not
 * depend on where the merge yields. */
PS_INLINE int mg_poll(mg_ctx *c, uint32_t work)
{
    c->work += work;
    if (c->work < (uint32_t)MG_POLL_WORK) return c->stop;
    c->work = 0;
    ps_job *job = c->job;
    if (job->hal.yield) job->hal.yield(job->hal.ctx);
    if (job->hal.cancelled && job->hal.cancelled(job->hal.ctx)) c->stop = 1;
    return c->stop;
}

/* ------------------------------------------------------------ reciprocal */

/* Q30 seeds of 1/x for x in [0.5, 1) at the centre of 256 intervals. */
static void mg_build_rcp(uint32_t *tab)
{
    for (uint32_t i = 0; i < 256u; ++i)
        tab[i] = (uint32_t)ps_udiv64((uint64_t)1 << 40, 513u + 2u * i);
}

/* 1/x = y * 2^(sh - 62), y ~ 2^30..2^31. x must be nonzero. */
PS_INLINE uint32_t mg_recip(const uint32_t *tab, uint32_t x, unsigned *sh)
{
    unsigned n = (unsigned)__builtin_clz(x);
    uint32_t m = x << n;
    uint32_t y0 = tab[(m >> 23) & 255u];
    uint32_t xy = (uint32_t)(((uint64_t)m * y0) >> 32);
    uint32_t t = 0x80000000u - xy;
    *sh = n;
    return (uint32_t)(((uint64_t)y0 * t) >> 30);
}

/* ---------------------------------------------------------------- tables */

static void mg_build_class(uint16_t *dst, uint32_t k1_q12, uint32_t k2_q12, unsigned o)
{
    if (k1_q12 < 128u) k1_q12 = 128u;
    if (k2_q12 < 128u) k2_q12 = 128u;
    if (k1_q12 > (64u << 12)) k1_q12 = 64u << 12;
    if (k2_q12 > (64u << 12)) k2_q12 = 64u << 12;
    /* 1/k^2 in Q16 */
    int64_t i1 = (int64_t)ps_udiv64((uint64_t)1 << 40, (uint64_t)k1_q12 * k1_q12);
    int64_t i2 = (int64_t)ps_udiv64((uint64_t)1 << 40, (uint64_t)k2_q12 * k2_q12);
    int64_t c = mg_cos(o), s = mg_sin(o);
    /* Omega^-1 = i1 e1 e1^T + i2 e2 e2^T, e1 = (c, s), e2 = (-s, c); Q16 */
    int64_t A = (i1 * c * c + i2 * s * s) >> 30;
    int64_t B = ((i1 - i2) * c * s) >> 30;
    int64_t C = (i1 * s * s + i2 * c * c) >> 30;
    for (int iy = 0; iy < MG_LUT_N; ++iy) {
        int64_t dy = iy - 32;
        for (int ix = 0; ix < MG_LUT_N; ++ix) {
            int64_t dx = ix - 32;
            /* quadratic form in Q16 * (1/16 px)^2 = Q24 px^2 */
            int64_t e = A * dx * dx + 2 * B * dx * dy + C * dy * dy;
            if (e < 0) e = 0;
            /* exp(-e/2) = 2^(-e*log2(e)/2): Q24 -> Q12, log2(e) = 94548 Q16 */
            uint64_t x = ((uint64_t)e * 94548u) >> 29;
            dst[iy * MG_LUT_N + ix] = (uint16_t)(x >= (16u << 12) ? 0u : ps_exp2_neg_q12((uint32_t)x));
        }
    }
}

/* k = k_detail * ((1 - D) * f + D * k_denoise), all Q12. */
PS_INLINE uint32_t mg_sigma(uint32_t kd, uint32_t kn, uint32_t f, uint32_t d_q12)
{
    uint64_t m = (uint64_t)(4096u - d_q12) * f + (uint64_t)d_q12 * kn;   /* Q24 */
    return (uint32_t)(((uint64_t)kd * m) >> 24);
}

static void mg_build_lut(mg_ctx *c)
{
    const ps_params *p = c->p;
    /* 0 = auto: 0.30 raw px, or 0.15 px at scale 2 with 16+ frames, where the half-step
     * pattern samples every channel on a 0.5 px lattice and 0.30 px blurs it (40 vs 51 dB
     * in the core_merge report) */
    uint32_t kd = p->k_detail_q12;
    int kd_auto = !kd;
    if (!kd) kd = (c->pl.sh && c->job->frames >= 16u) ? 614u : 1229u;
    uint32_t kn = p->k_denoise_q12 ? p->k_denoise_q12 : (3u << 12);
    /* (gap G2) with the auto detail kernel the flat-area kernel keeps its size,
     * k_detail * k_denoise = 0.30 px * k_denoise, also where the detail kernel is 0.15 px
     * (scale 2, 16+ frames): halving it too cost 5.6 dB on the ISO 1600 image scene. */
    if (kd_auto && kd != 1229u) kn = (uint32_t)ps_udiv64((uint64_t)kn * 1229u + (kd >> 1), kd);
    if (!c->pl.tensor) {
        mg_build_class(c->lut, kd, kd, 0);
        return;
    }
    uint32_t st = p->k_stretch_q12 ? p->k_stretch_q12 : (4u << 12);
    uint32_t shr = p->k_shrink_q12 ? p->k_shrink_q12 : (2u << 12);
    uint32_t f1a = ps_udiv32(1u << 24, shr);       /* 1/k_shrink, Q12 */
    for (unsigned dl = 0; dl < MG_DLEV; ++dl) {
        uint32_t d = ps_udiv32(dl * 4096u, MG_DLEV - 1u);
        uint32_t k = mg_sigma(kd, kn, 4096u, d);
        mg_build_class(c->lut + (size_t)dl * MG_LUT_SIZE, k, k, 0);
        uint32_t k1 = mg_sigma(kd, kn, f1a, d);
        uint32_t k2 = mg_sigma(kd, kn, st, d);
        for (unsigned o = 0; o < MG_ORIENT; ++o) {
            if (mg_poll(c, MG_W_LUT)) return;
            mg_build_class(c->lut + (size_t)(MG_CLS_ANISO + o * MG_DLEV + dl) * MG_LUT_SIZE,
                           k1, k2, o);
        }
    }
    /* fallback (reference alone, where the other frames were rejected): a fixed 0.5 px
     * (gap G1; was k_detail * k_denoise = 0.9 px, which blurred moving areas) */
    /* fallback (the reference alone): k_detail * k_denoise. A fixed 0.5 px (tried)
     * gained 0.4 dB in moving areas at ISO 100 but lost 0.6 dB at ISO 1600. */
    uint32_t kf = (uint32_t)(((uint64_t)kd * kn) >> 12);
    mg_build_class(c->lut + (size_t)MG_CLS_FALLBACK * MG_LUT_SIZE, kf, kf, 0);

    /* D level dl = round(7*D) = #{k in 1..7 : sqrt(l1) <= tau_k},
     * tau_k = d_tr * (1 + d_th - (2k-1)/14). Stored as tau^2 in Q24. */
    uint32_t dtr = p->d_tr_q12 < 64u ? 64u : p->d_tr_q12;
    /* (gap G2) noise-scaled floor: pure noise gives the tensor an edge strength of
     * about 8*sqrt(alpha) s-units per gradient (s = 16*sqrt(x)), ~100 at ISO 1600 against a
     * fixed d_tr of 60, so D stayed 0 (no denoise kernel) everywhere at high ISO.
     * dtr >= 12 * 8 * sqrt(alpha), Q12. */
    {
        uint32_t nf = 12u * 8u * (ps_isqrt32(c->alpha_q16) << 4);     /* sqrt(alpha_q16) is Q8 */
        if (nf > dtr) dtr = nf;
    }
    for (unsigned k = 1; k < 8u; ++k) {
        int64_t q = 4096 + (int64_t)p->d_th_q12 - (int64_t)ps_udiv32((2u * k - 1u) * 4096u, 14u);
        int64_t tau = ((int64_t)dtr * q) >> 12;    /* Q12 s-units */
        c->lk[k] = tau > 0 ? tau * tau : -1;
    }
}

/* ------------------------------------------------------------ field grid */

static void mg_grid(mg_ctx *c, const ps_field *f)
{
    const mg_plan *pl = &c->pl;
    for (int32_t r = 0; r < c->ngr_b; ++r) {
        int32_t y = (int32_t)pl->T + 16 * (c->m0 + r);
        int32_t *gx = c->grid_dx + (size_t)r * pl->ncorner;
        int32_t *gy = c->grid_dy + (size_t)r * pl->ncorner;
        for (uint32_t k = 0; k < pl->ncorner; ++k) {
            int32_t x = (int32_t)pl->L + 16 * ((int32_t)k - 1);
            int32_t dx = 0, dy = 0;
            ps_field_eval(f, x, y, &dx, &dy);
            gx[k] = dx;
            gy[k] = dy;
        }
    }
}

/* Corner row at raw y (Q8): cdx/cdy in Q16. */
static void mg_field_row(mg_ctx *c, int32_t y_q8)
{
    const mg_plan *pl = &c->pl;
    int32_t rel = y_q8 - ((int32_t)pl->T + 16 * c->m0) * (1 << 8);   /* m0 may be negative */
    int32_t r = rel >> 12;
    if (r < 0) r = 0;
    if (r > c->ngr_b - 2) r = c->ngr_b - 2;
    int64_t t = rel - r * (1 << 12);
    const int32_t *ax = c->grid_dx + (size_t)r * pl->ncorner, *bx = ax + pl->ncorner;
    const int32_t *ay = c->grid_dy + (size_t)r * pl->ncorner, *by = ay + pl->ncorner;
    for (uint32_t k = 0; k < pl->ncorner; ++k) {
        c->cdx[k] = (int32_t)(((int64_t)ax[k] * 256) + ((((int64_t)bx[k] - ax[k]) * t) >> 4));
        c->cdy[k] = (int32_t)(((int64_t)ay[k] * 256) + ((((int64_t)by[k] - ay[k]) * t) >> 4));
    }
}

/* ------------------------------------------------------- reference stage */

static void mg_ref_guide(mg_ctx *c)
{
    const mg_plan *pl = &c->pl;
    const uint16_t *blk = c->job->info[c->ref].black;
    int32_t b0 = blk[0], b1 = blk[1], b2 = blk[2], b3 = blk[3];
    int32_t qmax = (int32_t)(pl->W >> 1) - 1;
    const uint16_t *sl = c->slut;
    for (int32_t gy = 0; gy < c->nqrb + 4; ++gy) {
        if (mg_poll(c, pl->gw * MG_W_GUIDE)) return;
        const uint16_t *r0 = c->refbuf + (size_t)(2 * gy) * pl->W;
        const uint16_t *r1 = r0 + pl->W;
        int16_t *g = c->guide + (size_t)gy * pl->gw * MG_GS;
        for (uint32_t gx = 0; gx < pl->gw; ++gx, g += MG_GS) {
            int32_t qx = (int32_t)pl->qx0 - 2 + (int32_t)gx;
            if (qx < 0) qx = 0;
            if (qx > qmax) qx = qmax;
            uint32_t u = (uint32_t)qx << 1;
            int32_t r = (int32_t)r0[u] - b0, g1 = (int32_t)r0[u + 1] - b1;
            int32_t g2 = (int32_t)r1[u] - b2, bb = (int32_t)r1[u + 1] - b3;
            g[0] = (int16_t)(2 * r);
            g[1] = (int16_t)(g1 + g2);
            g[2] = (int16_t)(2 * bb);
            g[6] = (int16_t)ps_clamp32(g1 - g2, -32767, 32767);
            /* the other diagonal: g1 against the G2 of the next quad (stripes along (-1, 1)
             * cancel in g1 - g2 but not here) */
            {
                uint32_t un = (uint32_t)(qx < qmax ? qx + 1 : qx) << 1;
                int32_t g2n = (int32_t)r1[un] - b2;
                g[7] = (int16_t)ps_clamp32(g1 - g2n, -32767, 32767);
            }
            if (sl) {
                g[3] = (int16_t)sl[ps_clamp32((g1 + g2) >> 1, 0, 16383)];
                g[4] = (int16_t)sl[ps_clamp32(r, 0, 16383)];
                g[5] = (int16_t)sl[ps_clamp32(bb, 0, 16383)];
            }
        }
    }
}

static void mg_ref_stats(mg_ctx *c)
{
    const mg_plan *pl = &c->pl;
    const int32_t gw = (int32_t)pl->gw;
    for (int32_t sy = 0; sy < c->nqrb + 2; ++sy) {
        if (mg_poll(c, pl->sw * MG_W_STATS)) return;
        for (uint32_t sx = 0; sx < pl->sw; ++sx) {
            const int16_t *g0 = c->guide + ((size_t)sy * pl->gw + sx) * MG_GS;
            size_t si = ((size_t)sy * pl->sw + sx) * 3u;
            /* unresolved detail: energy of g1 - g2 above its noise expectation 2*noise(G) */
            {
                uint64_t hs = 0;
                int32_t gsum = 0;
                for (int32_t yy = 0; yy < 3; ++yy)
                    for (int32_t xx = 0; xx < 3; ++xx) {
                        const int16_t *q = g0 + (size_t)(yy * gw + xx) * MG_GS;
                        hs += (uint64_t)((int64_t)q[6] * q[6]);
                        gsum += q[1];
                    }
                uint32_t gdn = gsum > 0 ? (uint32_t)(((uint64_t)(uint32_t)gsum * 3641u) >> 16) : 0u;
                uint64_t nv = (((uint64_t)c->alpha_q16 * gdn) >> 8) + c->beta_q8;   /* Q8 */
                /* mean (g1-g2)^2 in Q2 = hs * 4/9; minus 2*nv (Q8 -> Q2: >> 6, x2) */
                uint64_t m = (hs * 29127u) >> 16;
                uint64_t e = nv >> 5;
                uint64_t hv = m > e ? m - e : 0u;
                c->hfv[(size_t)sy * pl->sw + sx] = hv > 0x3fffffffull ? 0x3fffffffu : (uint32_t)hv;
            }
            /* reference channels with a clipped sample in the 3x3 quads (see MG_NZ_CLIPPED) */
            uint32_t clipped = 0;
            if (c->ref_clip) {
                for (int32_t yy = 0; yy < 3; ++yy)
                    for (int32_t xx = 0; xx < 3; ++xx) {
                        const int16_t *q = g0 + (size_t)(yy * gw + xx) * MG_GS;
                        int32_t g1 = (q[1] + q[6]) >> 1, g2 = (q[1] - q[6]) >> 1;
                        if (q[0] >= c->clip_g[0]) clipped |= 1u;
                        if (g1 >= c->clip_g[1] || g2 >= c->clip_g[2]) clipped |= 2u;
                        if (q[2] >= c->clip_g[3]) clipped |= 4u;
                    }
                /* clipped greens also cap the unresolved-detail term (g1 - g2), so the R and
                 * B differences can no longer be judged against it */
                if (clipped & 2u) clipped = 7u;
            }
            for (unsigned ch = 0; ch < 3u; ++ch) {
                int32_t s1 = 0;
                uint64_t s2 = 0;
                for (int32_t yy = 0; yy < 3; ++yy) {
                    const int16_t *gr = g0 + (size_t)(yy * gw) * MG_GS + ch;
                    for (int32_t xx = 0; xx < 3; ++xx) {
                        int32_t v = gr[xx * MG_GS];
                        s1 += v;
                        s2 += (uint64_t)((int64_t)v * v);
                    }
                }
                int64_t v9 = (int64_t)(9u * s2) - (int64_t)s1 * s1;
                if (v9 < 0) v9 = 0;
                uint64_t var2 = ((uint64_t)v9 * 53024288u) >> 32;              /* /81, Q2   */
                int32_t mu2 = (int32_t)(((int64_t)s1 * 7282 + 32768) >> 16);  /* /9, Q1    */
                uint32_t mdn = s1 > 0 ? (uint32_t)(((uint64_t)(uint32_t)s1 * 3641u) >> 16) : 0u;
                uint64_t nv = (((uint64_t)c->alpha_q16 * mdn) >> 8) + c->beta_q8;  /* Q8 */
                if (ch == 1u) nv >>= 1;
                uint64_t nz = (nv * 58254u) >> 24;          /* 2*nv/9, Q2 DN^2 */
                c->mu[si + ch] = (int16_t)mu2;
                c->nz[si + ch] = nz > 0x3fffffffull ? 0x3fffffffu : (uint32_t)nz;
                if (clipped & (1u << ch)) c->nz[si + ch] = (uint32_t)MG_NZ_CLIPPED;
                c->var[si + ch] = var2 > 0x3fffffffull ? 0x3fffffffu : (uint32_t)var2;
            }
        }
    }
}

/* Structure tensor of one s-plane (offset `ch` in the guide) summed over the 3x3 quads
 * around g (g points at the top-left quad of the neighbourhood). */
PS_INLINE void mg_tensor(const int16_t *g, int32_t gws, int32_t *a, int32_t *b, int32_t *cc)
{
    int32_t sa = 0, sb = 0, sc = 0;
    for (int32_t py = 0; py < 3; ++py) {
        const int16_t *gr = g + py * gws;
        for (int32_t px = 0; px < 3; ++px) {
            int32_t s0 = gr[px * MG_GS];
            int32_t gx = gr[px * MG_GS + MG_GS] - s0;
            int32_t gy = gr[px * MG_GS + gws] - s0;
            sa += gx * gx;
            sb += gx * gy;
            sc += gy * gy;
        }
    }
    *a = sa;
    *b = sb;
    *cc = sc;
}

/* 2*lambda1 of [a b; b c] and the discriminant sqrt((a-c)^2 + 4b^2). */
PS_INLINE int64_t mg_l1x2(int32_t a, int32_t b, int32_t cc, uint32_t *disc)
{
    int64_t X = (int64_t)a - cc, Y = 2 * (int64_t)b;
    uint32_t d = ps_isqrt64((uint64_t)(X * X) + (uint64_t)(Y * Y));
    if (disc) *disc = d;
    return (int64_t)a + cc + d;
}

/*
 * Kernel class per reference quad of the band.
 *  - Tensor, anisotropy and orientation from the green s-plane (contract with ps_common.c).
 *  - Detail D from lambda1_eff = max(lambda1_G, lambda1_R/2, lambda1_B/2): a texture that only
 *    lives in R or B (no green modulation) still counts as detail. The /2 equalises the noise
 *    floor (a single R or B sample vs the mean of two greens).
 *  - Anisotropic only when the green tensor is coherent (A > 1.95), green dominates, and the
 *    two greens of the quads agree (sum of (g1 - g2)^2 below 4x its noise expectation):
 *    otherwise there is detail above the quad Nyquist limit, the quad-grid orientation is
 *    aliased and a stretched kernel would smear it.
 */
static void mg_classes(mg_ctx *c)
{
    const mg_plan *pl = &c->pl;
    size_t nq = (size_t)c->nqrb * pl->nqc;
    if (!pl->tensor) {
        for (size_t i = 0; i < nq; ++i) c->cls[i] = 0;
        return;
    }
    const int32_t gws = (int32_t)pl->gw * MG_GS;
    for (int32_t by = 0; by < c->nqrb; ++by) {
        if (mg_poll(c, pl->nqc * MG_W_CLASS)) return;
        uint8_t *crow = c->cls + (size_t)by * pl->nqc;
        for (uint32_t bx = 0; bx < pl->nqc; ++bx) {
            const int16_t *g = c->guide + ((size_t)(by + 1) * pl->gw + bx + 1u) * MG_GS;
            int32_t a, b, cc, ar, br, cr;
            mg_tensor(g + 3, gws, &a, &b, &cc);
            uint32_t disc;
            int64_t l2g = mg_l1x2(a, b, cc, &disc);
            int64_t l2c = 0;
            /* R and B only matter when they could raise lambda1 above green's and green alone
             * does not already give the smallest kernel (2*lambda1_c <= 2*tr_c). */
            if (c->lk[1] >= 0 && l2g * ((int64_t)1 << 23) <= c->lk[1]) {
                mg_tensor(g + 4, gws, &ar, &br, &cr);
                if ((int64_t)ar + cr > l2g) l2c = mg_l1x2(ar, br, cr, 0) >> 1;
                mg_tensor(g + 5, gws, &ar, &br, &cr);
                if ((int64_t)ar + cr > l2g) {
                    int64_t l2b = mg_l1x2(ar, br, cr, 0) >> 1;
                    if (l2b > l2c) l2c = l2b;
                }
            }
            int64_t l2 = l2g > l2c ? l2g : l2c;
            int64_t l1 = l2 * ((int64_t)1 << 23);   /* lambda1 in Q24 */
            unsigned dl = 0;
            for (unsigned k = 1; k < 8u; ++k) {
                if (c->lk[k] >= 0 && l1 <= c->lk[k]) dl = k;
                else break;
            }
            /* green pair disagreement vs noise: var(g1 - g2) = 2 * noise(G) */
            const int16_t *ctr = g + gws + MG_GS;
            uint32_t gdn = (uint32_t)ps_clamp32(ctr[1] >> 1, 0, 16383);
            uint64_t nv = (((uint64_t)c->alpha_q16 * gdn) >> 8) + c->beta_q8;  /* Q8 */
            uint64_t hf = 0, hf2 = 0;
            for (int32_t py = 0; py < 3; ++py)
                for (int32_t px = 0; px < 3; ++px) {
                    int32_t d = g[py * gws + px * MG_GS + 6];
                    int32_t d2 = g[py * gws + px * MG_GS + 7];
                    hf += (uint64_t)((int64_t)d * d);
                    hf2 += (uint64_t)((int64_t)d2 * d2);
                }
            int aniso_ok = (hf << 8) <= 72u * nv;    /* same rule as before for orientation */
            if (hf2 > hf) hf = hf2;                   /* detail along either diagonal */
            /* hf > 4 * 9 * 2 * nv  <=>  hf * 256 > 72 * nv_q8: detail above the quad Nyquist
             * limit, invisible to the quad tensor. Treat it as detail (D = 0, smallest kernel):
             * the denoise kernel would blur fine bars and zone plates that pixel shift resolves
             * (integration: -8 to -15 dB on those chart cells vs the fast mode). */
            int sub_quad = (hf << 8) > 72u * nv;
            if (sub_quad) dl = 0;
            unsigned cl = dl;
            int64_t tr = (int64_t)a + cc;
            if (tr > 0 && (int64_t)disc * 400 > tr * 361 && l2g >= l2c) {
                if (!sub_quad && aniso_ok) {
                    int64_t X = (int64_t)a - cc, Y = 2 * (int64_t)b;
                    while (X > 32767 || X < -32767 || Y > 32767 || Y < -32767) {
                        X >>= 1;
                        Y >>= 1;
                    }
                    /* e1 angle = atan2(Y, X)/2: best of 16 directions k*pi/8 for (X, Y) */
                    int32_t xi = (int32_t)X, yi = (int32_t)Y;
                    int32_t best = -0x7fffffff;
                    unsigned o = 0;
                    for (unsigned k = 0; k < MG_ORIENT; ++k) {
                        int32_t v = xi * mg_cos(2u * k) + yi * mg_sin(2u * k);
                        if (v > best) { best = v; o = k; }
                    }
                    cl = MG_CLS_ANISO + o * MG_DLEV + dl;
                }
            }
            crow[bx] = (uint8_t)cl;
        }
    }
}

/* ------------------------------------------------------------ robustness */

static int mg_node_flag(const mg_ctx *c, const ps_field *f, int32_t i, int32_t j)
{
    int32_t nx = (int32_t)f->nodes_x, ny = (int32_t)f->nodes_y;
    if (f->confidence && !f->confidence[j * nx + i]) return 1;
    int32_t mnx = 0x7fffffff, mxx = -0x7fffffff, mny = 0x7fffffff, mxy = -0x7fffffff;
    for (int32_t yy = j - 1; yy <= j + 1; ++yy) {
        if (yy < 0 || yy >= ny) continue;
        for (int32_t xx = i - 1; xx <= i + 1; ++xx) {
            if (xx < 0 || xx >= nx) continue;
            int32_t dx = f->dx_q8[yy * nx + xx], dy = f->dy_q8[yy * nx + xx];
            if (dx < mnx) mnx = dx;
            if (dx > mxx) mxx = dx;
            if (dy < mny) mny = dy;
            if (dy > mxy) mxy = dy;
        }
    }
    int64_t mx = (int64_t)mxx - mnx, my = (int64_t)mxy - mny;
    return mx * mx + my * my > c->mt2;
}

/* Index of the 16x16 raw tile (field block column k, grid row r of the band) at raw (x, y). */
PS_INLINE size_t mg_tile(const mg_ctx *c, int32_t x, int32_t y)
{
    int32_t k = (x - (int32_t)c->pl.L) >> 4, r = ((y - (int32_t)c->pl.T) >> 4) - c->m0;
    k = ps_clamp32(k, 0, (int32_t)c->pl.nb - 1);
    r = ps_clamp32(r, 0, c->ngr_b - 1);
    return (size_t)r * c->pl.nb + (size_t)k;
}

PS_INLINE int mg_tile_on(const mg_ctx *c, size_t t) { return c->tox[t] | c->toy[t]; }

static void mg_warp(mg_ctx *c, unsigned n)
{
    const mg_plan *pl = &c->pl;
    const uint16_t *blk = c->job->info[n].black;
    int32_t b0 = blk[0], b12 = blk[1] + blk[2], b3 = blk[3];
    const uint32_t W = pl->W;
    const uint32_t vspan = (uint32_t)(c->hi - c->lo) >= 4u ? (uint32_t)(c->hi - c->lo) - 4u : 0u;
    const int okrows = c->hi - c->lo >= 4;
    const int fclip = c->frm_clip;
    const uint32_t cl = c->job->info[n].white;
    for (int32_t gy = 0; gy < c->nqrb + 4; ++gy) {
        if (mg_poll(c, pl->gw * MG_W_WARP)) return;
        int32_t qy = c->qy0 - 2 + gy;
        int32_t y_q8 = qy * (1 << 9) + 128;          /* qy < 0 at the top border */
        mg_field_row(c, y_q8);
        int16_t *w = c->warp + (size_t)gy * pl->gw * 3u;
        for (uint32_t gx = 0; gx < pl->gw; ++gx, w += 3) {
            int32_t rel = (int32_t)gx - 2;
            int32_t k = rel >> 3;
            int64_t t = ((rel & 7) << 9) + 128;
            int32_t dx = c->cdx[k + 1] + (int32_t)((((int64_t)c->cdx[k + 2] - c->cdx[k + 1]) * t) >> 12);
            int32_t dy = c->cdy[k + 1] + (int32_t)((((int64_t)c->cdy[k + 2] - c->cdy[k + 1]) * t) >> 12);
            int32_t qx = (int32_t)pl->qx0 + rel;
            if (c->tact) {
                size_t ti = mg_tile(c, 2 * qx, 2 * qy);
                dx += (int32_t)c->tox[ti] * 256;
                dy += (int32_t)c->toy[ti] * 256;
            }
            int32_t fqx = (qx * (1 << 9) + (dx >> 8)) >> 1;   /* (x + 0.5 + d - 0.5) / 2 */
            int32_t fqy = (qy * (1 << 9) + (dy >> 8)) >> 1;
            int32_t u = (fqx >> 8) * 2, v = (fqy >> 8) * 2;
            if (!okrows || (uint32_t)u > W - 4u || (uint32_t)(v - c->lo) > vspan) {
                w[0] = (int16_t)MG_INVALID;
                continue;
            }
            if (!pl->robust) {
                w[0] = 0;
                continue;
            }
            uint32_t fx = (uint32_t)fqx & 255u, fy = (uint32_t)fqy & 255u;
            uint32_t w00 = (256u - fx) * (256u - fy), w10 = fx * (256u - fy);
            uint32_t w01 = (256u - fx) * fy, w11 = fx * fy;
            const uint16_t *p0 = c->frmbuf + (size_t)(v - c->fy0) * W + (uint32_t)u;
            const uint16_t *p1 = p0 + W, *p2 = p1 + W, *p3 = p2 + W;
            uint32_t sr = w00 * p0[0] + w10 * p0[2] + w01 * p2[0] + w11 * p2[2];
            uint32_t sg = w00 * ((uint32_t)p0[1] + p1[0]) + w10 * ((uint32_t)p0[3] + p1[2]) +
                          w01 * ((uint32_t)p2[1] + p3[0]) + w11 * ((uint32_t)p2[3] + p3[2]);
            uint32_t sb = w00 * p1[1] + w10 * p1[3] + w01 * p3[1] + w11 * p3[3];
            w[0] = (int16_t)((int32_t)(((sr << 1) + 32768u) >> 16) - 2 * b0);
            w[1] = (int16_t)((int32_t)((sg + 32768u) >> 16) - b12);
            w[2] = (int16_t)((int32_t)(((sb << 1) + 32768u) >> 16) - 2 * b3);
            if (fclip) {
                if (p0[0] >= cl || p0[2] >= cl || p2[0] >= cl || p2[2] >= cl) w[0] = (int16_t)MG_WCLIP;
                if (p0[1] >= cl || p1[0] >= cl || p0[3] >= cl || p1[2] >= cl || p2[1] >= cl ||
                    p3[0] >= cl || p2[3] >= cl || p3[2] >= cl)
                    w[1] = (int16_t)MG_WCLIP;
                if (p1[1] >= cl || p1[3] >= cl || p3[1] >= cl || p3[3] >= cl) w[2] = (int16_t)MG_WCLIP;
            }
        }
    }
}

/* Rows of one frame in memory (the reference band or a frame buffer). */
typedef struct mg_view {
    const uint16_t *buf;
    int32_t y0, lo, hi;          /* buffer row 0 = raw row y0; valid raw rows [lo, hi)    */
    const uint16_t *black;
    const ps_field *f;           /* 0 = reference (zero displacement)                     */
    int clip;                    /* the valid rows hold a clipped sample                  */
} mg_view;

/* Global translation of two fields differs by an integer vector with an even sum (within
 * 1/4 raw px): the frames sample the same green sites. */
static int mg_same_site(const ps_field *a, const ps_field *b)
{
    int32_t tx = b->affine_q16[4] - (a ? a->affine_q16[4] : 0);
    int32_t ty = b->affine_q16[5] - (a ? a->affine_q16[5] : 0);
    int32_t ix = (tx + 128) >> 8, iy = (ty + 128) >> 8;
    int32_t fx = tx - ix * 256, fy = ty - iy * 256;
    return fx <= 64 && fx >= -64 && fy <= 64 && fy >= -64 && !((ix + iy) & 1);
}

/* Nearest green site (x + y odd for RGGB) to a raw position in Q8. */
PS_INLINE void mg_green_site(int32_t x_q8, int32_t y_q8, int32_t *gx, int32_t *gy)
{
    int32_t rx = (x_q8 + 128) >> 8, ry = (y_q8 + 128) >> 8;
    if (!((rx + ry) & 1)) {
        int32_t ex = x_q8 - rx * 256, ey = y_q8 - ry * 256;
        if (ps_abs32(ex) >= ps_abs32(ey)) rx += ex >= 0 ? 1 : -1;
        else ry += ey >= 0 ? 1 : -1;
    }
    *gx = rx;
    *gy = ry;
}

/*
 * Same-site veto of the pair (a, b) for the current band: c->veto (per stats quad) = 1 where
 * the two frames disagree beyond noise. For each green p of a reference guide quad, frame a
 * is read at its green site s_a nearest to p + d_a and frame b at s_b = s_a + (d_b - d_a)
 * (an integer vector with an even sum: the same scene point and colour). z^2 = d^2 /
 * (2 noise(x) + 0.16 maxstep^2), capped at 63, with x and maxstep (largest difference to the
 * four diagonal greens) from the reference at p, so a residual misalignment up to ~0.2 px on
 * an edge is not taken for motion. Displacements are evaluated once per 8 quads. A stats quad
 * whose 3x3 guide neighbourhood has a mean z^2 above 5 (at least 9 greens tested) is vetoed;
 * the 3x3 min filter of R then widens it by one quad. A further one-quad dilation cost
 * 0.3-0.7 dB in the static part next to moving objects and gained nothing in them.
 */
static void mg_veto(mg_ctx *c, const mg_view *va, const mg_view *vb)
{
    const mg_plan *pl = &c->pl;
    const uint16_t *brf = c->job->info[c->ref].black;
    const uint32_t clip = c->job->info[c->ref].white;
    const int vclip = c->ref_clip || va->clip || vb->clip;   /* clip tests needed */
    const int32_t W = (int32_t)pl->W, gw = (int32_t)pl->gw;
    const int32_t gh = c->nqrb + 4;
    ps_zero(c->vz, (size_t)gw * (size_t)gh * 2u);
    ps_zero(c->vn, (size_t)gw * (size_t)gh);
    ps_zero(c->veto, (size_t)pl->sw * pl->shh);
    for (int32_t gy = 1; gy < gh - 1; ++gy) {
        if (mg_poll(c, (uint32_t)gw * MG_W_VETO)) return;
        int32_t qy = c->qy0 - 2 + gy;
        const uint16_t *r0 = c->refbuf + (size_t)(2 * gy) * pl->W;   /* raw row 2 qy */
        int32_t dax = 0, day = 0, dbx = 0, dby = 0, ix = 0, iy = 0, ok = 0;
        for (int32_t gx = 1; gx < gw - 1; ++gx) {
            int32_t qx = (int32_t)pl->qx0 - 2 + gx;
            if (gx == 1 || !((gx - 2) & 7)) {
                /* displacements at the centre of this run of 8 quads */
                int32_t xc = 2 * (qx + 4), yc = 2 * qy + 1;
                dax = day = 0;
                if (va->f) ps_field_eval(va->f, xc, yc, &dax, &day);
                ps_field_eval(vb->f, xc, yc, &dbx, &dby);
                int32_t tx = dbx - dax, ty = dby - day;
                ix = (tx + 128) >> 8;
                iy = (ty + 128) >> 8;
                int32_t fx = tx - ix * 256, fy = ty - iy * 256;
                ok = fx <= 64 && fx >= -64 && fy <= 64 && fy >= -64 && !((ix + iy) & 1);
            }
            if (!ok) continue;
            uint32_t zs = 0, zn = 0;
            for (int32_t gi = 0; gi < 2; ++gi) {
                /* g1 at (2qx + 1, 2qy), g2 at (2qx, 2qy + 1) */
                int32_t u = 2 * qx + 1 - gi, yo = gi;
                if (u < 1 || u > W - 2) continue;
                const uint16_t *rc0 = r0 + (size_t)yo * pl->W;
                const uint16_t *rup = rc0 - pl->W, *rdn = rc0 + pl->W;
                /* a clipped reference green hides the gradient that sets the jitter allowance */
                if (vclip && (rc0[u] >= clip || rup[u - 1] >= clip || rup[u + 1] >= clip || rdn[u - 1] >= clip ||
                    rdn[u + 1] >= clip))
                    continue;
                int32_t gr = (int32_t)rc0[u] - (int32_t)brf[1 + gi];
                int32_t ms = 0;
                {
                    int32_t g2b = (int32_t)brf[2 - gi];             /* diagonal neighbours: other green site */
                    int32_t nb4[4] = { (int32_t)rup[u - 1] - g2b, (int32_t)rup[u + 1] - g2b,
                                       (int32_t)rdn[u - 1] - g2b, (int32_t)rdn[u + 1] - g2b };
                    for (int32_t m = 0; m < 4; ++m) {
                        int32_t e = ps_abs32(gr - nb4[m]);
                        if (e > ms) ms = e;
                    }
                }
                int32_t sax, say;
                mg_green_site(u * 256 + dax, (2 * qy + yo) * 256 + day, &sax, &say);
                int32_t sbx = sax + ix, sby = say + iy;
                if (sax < 0 || sax > W - 1 || say < va->lo || say >= va->hi) continue;
                if (sbx < 0 || sbx > W - 1 || sby < vb->lo || sby >= vb->hi) continue;
                uint32_t ra = va->buf[(size_t)(say - va->y0) * pl->W + (uint32_t)sax];
                uint32_t rb = vb->buf[(size_t)(sby - vb->y0) * pl->W + (uint32_t)sbx];
                /* a clipped sample bounds the value but does not measure it: not tested */
                if (vclip && (ra >= clip || rb >= clip)) continue;
                int32_t a = (int32_t)ra - (int32_t)va->black[1 + (say & 1)];
                int32_t b = (int32_t)rb - (int32_t)vb->black[1 + (sby & 1)];
                uint32_t xdn = gr > 0 ? (uint32_t)gr : 0u;
                uint64_t den = 2u * ((((uint64_t)c->alpha_q16 * xdn) >> 8) + c->beta_q8) +
                               (uint64_t)((int64_t)ms * ms) * 41u;            /* Q8 DN^2 */
                if (den < 64u) den = 64u;
                if (den > 0xffffffffull) den = 0xffffffffull;
                int32_t d = a - b;
                uint64_t d2 = (uint64_t)((int64_t)d * d);
                unsigned sh;
                uint32_t y = mg_recip(c->rcp, (uint32_t)den, &sh);
                uint64_t z = (d2 * y) >> (46u - sh);                                  /* Q8 */
                if (z > (63u << 8)) z = 63u << 8;        /* two fit in u16 */
                zs += (uint32_t)z;
                ++zn;
            }
            c->vz[(size_t)gy * (size_t)gw + (size_t)gx] = (uint16_t)zs;
            c->vn[(size_t)gy * (size_t)gw + (size_t)gx] = (uint8_t)zn;
        }
    }
    /* 3x3 mean -> veto per stats quad (stats (sy, sx) is centred on guide (sy + 1, sx + 1)) */
    const int32_t sh_ = c->nqrb + 2, sw = (int32_t)pl->sw;
    for (int32_t sy = 0; sy < sh_; ++sy) {
        if (mg_poll(c, (uint32_t)sw * MG_W_VMEAN)) return;
        for (int32_t sx = 0; sx < sw; ++sx) {
            uint32_t zs = 0, zn = 0;
            for (int32_t yy = 0; yy < 3; ++yy)
                for (int32_t xx = 0; xx < 3; ++xx) {
                    size_t gi = (size_t)(sy + yy) * (size_t)gw + (size_t)(sx + xx);
                    zs += c->vz[gi];
                    zn += c->vn[gi];
                }
            if (zn >= 9u && zs > zn * (5u << 8)) c->veto[(size_t)sy * (size_t)sw + (size_t)sx] = 1;
        }
    }
}

static void mg_robust(mg_ctx *c, unsigned n, const ps_field *f)
{
    const mg_plan *pl = &c->pl;
    const int32_t gw3 = (int32_t)pl->gw * 3;
    int has_nodes = f->nodes_x && f->nodes_y && f->dx_q8 && f->dy_q8 && f->step;
    uint32_t step = f->step ? f->step : 1u;
    int32_t nx = (int32_t)f->nodes_x, ny = (int32_t)f->nodes_y;
    const int fclip = c->frm_clip;

    for (int32_t sy = 0; sy < c->nqrb + 2; ++sy) {
        if (mg_poll(c, pl->sw * MG_W_ROBUST)) return;
        uint8_t *rp = c->rpre + (size_t)sy * pl->sw;
        const int16_t *wrow = c->warp + ((size_t)(sy + 1) * pl->gw + 1u) * 3u;
        if (!pl->robust) {
            for (uint32_t sx = 0; sx < pl->sw; ++sx)
                rp[sx] = wrow[sx * 3u] == (int16_t)MG_INVALID ? 0u : 255u;
            continue;
        }
        /* node row of this quad row */
        int32_t j = 0;
        int32_t qy = c->qy0 - 1 + sy;
        if (has_nodes) {
            int32_t yr = 2 * qy - (int32_t)pl->T + (int32_t)(step >> 1);
            j = yr > 0 ? (int32_t)ps_udiv32((uint32_t)yr, step) : 0;
            if (j > ny - 1) j = ny - 1;
        }
        int32_t i = 0, cur_i = -1, flag = 0;
        int32_t xi = 2 * ((int32_t)pl->qx0 - 1) - (int32_t)pl->L;   /* = -2 */
        int32_t nextb = (int32_t)step - (int32_t)(step >> 1);
        const int16_t *murow = c->mu + (size_t)sy * pl->sw * 3u;
        const uint32_t *nzrow = c->nz + (size_t)sy * pl->sw * 3u;
        const uint32_t *vrrow = c->var + (size_t)sy * pl->sw * 3u;
        const uint32_t *hfrow = c->hfv + (size_t)sy * pl->sw;
        for (uint32_t sx = 0; sx < pl->sw; ++sx, xi += 2) {
            const int16_t *w0 = wrow + (size_t)sx * 3u - gw3 - 3;
            int32_t s0 = 0, s1 = 0, s2 = 0, bad = 0;
            uint32_t q0 = 0, q1 = 0, q2 = 0;    /* sums of squares >> 4 */
            for (int32_t yy = 0; yy < 3; ++yy) {
                const int16_t *wr = w0 + yy * gw3;
                for (int32_t xx = 0; xx < 3; ++xx) {
                    int32_t a = wr[xx * 3], b = wr[xx * 3 + 1], d = wr[xx * 3 + 2];
                    bad |= a == (int16_t)MG_INVALID;
                    s0 += a;
                    s1 += b;
                    s2 += d;
                    q0 += (uint32_t)(a * a) >> 4;
                    q1 += (uint32_t)(b * b) >> 4;
                    q2 += (uint32_t)(d * d) >> 4;
                }
            }
            if (bad) {
                rp[sx] = 0;
                continue;
            }
            uint32_t wclip = 0;                 /* channels with a clipped warped source */
            if (fclip) {
                for (int32_t yy = 0; yy < 3; ++yy)
                    for (int32_t xx = 0; xx < 3; ++xx) {
                        const int16_t *wk = w0 + yy * gw3 + xx * 3;
                        wclip |= (uint32_t)(wk[0] == MG_WCLIP) | (uint32_t)(wk[1] == MG_WCLIP) << 1 |
                                 (uint32_t)(wk[2] == MG_WCLIP) << 2;
                    }
                if (wclip & 2u) wclip = 7u;      /* as in mg_ref_stats */
            }
            int32_t sums[3] = { s0, s1, s2 };
            uint32_t sq[3] = { q0, q1, q2 };
            uint64_t dist = 0;
            /* tile moved by the local motion search: the samples are compared with the stricter
             * sigma^2 = max(0.4 var_ref, 1.5 noise) (no warped variance, no detail term) */
            int comp = c->tact && mg_tile_on(c, mg_tile(c, 2 * ((int32_t)pl->qx0 - 1 + (int32_t)sx), 2 * qy));
            for (unsigned ch = 0; ch < 3u; ++ch) {
                int32_t muw = (int32_t)(((int64_t)sums[ch] * 7282 + 32768) >> 16);
                uint32_t ad = (uint32_t)ps_abs32(murow[sx * 3u + ch] - muw);
                uint32_t d2 = ad * ad;
                uint32_t nzv = nzrow[sx * 3u + ch];
                if (d2 <= nzv || (wclip >> ch & 1u)) continue;
                /* sigma^2 = max(var_ref, var_warped) + noise term (Q2) */
                int64_t v9 = ((int64_t)sq[ch] << 4) * 9 - (int64_t)sums[ch] * sums[ch];
                uint32_t vw = v9 > 0 ? (uint32_t)(((uint64_t)v9 * 53024288u) >> 32) : 0u;
                uint32_t vr = vrrow[sx * 3u + ch];
                uint64_t sg = (uint64_t)(vw > vr ? vw : vr) + nzv + hfrow[sx];
                if (comp) {
                    uint64_t a = ((uint64_t)vr * 410u) >> 10, b = ((uint64_t)nzv * 1539u) >> 10;
                    sg = a > b ? a : b;
                }
                if (sg < 4u) sg = 4u;
                if (sg > 0xffffffffull) sg = 0xffffffffull;
                unsigned sh;
                uint32_t y = mg_recip(c->rcp, (uint32_t)sg, &sh);
                dist += ((uint64_t)(d2 - nzv) * (uint32_t)(((uint64_t)y << sh) >> 34)) >> 16;   /* sh <= 29 */
            }
            if (has_nodes) {
                while (xi >= nextb && i < nx - 1) {
                    ++i;
                    nextb += (int32_t)step;
                }
                if (i != cur_i) {
                    cur_i = i;
                    flag = mg_node_flag(c, f, i, j);
                }
            }
            uint32_t s = flag ? c->s1_q12 : c->s2_q12;
            uint32_t e = dist >= (16u << 12) ? 0u : ps_exp2_neg_q12((uint32_t)dist);
            int32_t r = (int32_t)(((uint64_t)s * e) >> 15) - (int32_t)c->t_q12;
            r = ps_clamp32(r, 0, 4096);
            if (!comp && (c->veto[(size_t)sy * pl->sw + sx] || c->vcnt[(size_t)sy * pl->sw + sx] >= 2u)) r = 0;
            rp[sx] = (uint8_t)((r * 255 + 2048) >> 12);
        }
    }
    (void)n;
}

/* 3x3 min filter of R -> R final; accumulate coverage. */
static void mg_rmin(mg_ctx *c)
{
    const mg_plan *pl = &c->pl;
    for (int32_t by = 0; by < c->nqrb; ++by) {
        if (mg_poll(c, pl->nqc * MG_W_RMIN)) return;
        const uint8_t *a = c->rpre + (size_t)by * pl->sw;
        const uint8_t *b = a + pl->sw, *d = b + pl->sw;
        uint8_t *rf = c->rfin + (size_t)by * pl->nqc;
        uint16_t *ar = c->accr + (size_t)by * pl->nqc;
        for (uint32_t bx = 0; bx < pl->nqc; ++bx) {
            uint32_t m = a[bx];
            if (a[bx + 1] < m) m = a[bx + 1];
            if (a[bx + 2] < m) m = a[bx + 2];
            if (b[bx] < m) m = b[bx];
            if (b[bx + 1] < m) m = b[bx + 1];
            if (b[bx + 2] < m) m = b[bx + 2];
            if (d[bx] < m) m = d[bx];
            if (d[bx + 1] < m) m = d[bx + 1];
            if (d[bx + 2] < m) m = d[bx + 2];
            rf[bx] = (uint8_t)m;
            ar[bx] = (uint16_t)(ar[bx] + m);
        }
    }
}

/* ---------------------------------------------------------- local motion */

/*
 * Local motion compensation. The float `reference` mode follows
 * moving objects with its tile flow (16-32 px tiles); with its flow replaced by the global
 * one it lost its lead in moving regions entirely (chart 43.7 -> 35.3 dB, image 50.3 -> 44.9,
 * RESULTS.md), so the lead came from the local alignment, not from its robustness statistic.
 * The core field is global (affine + smooth residual), so moving objects can only be rejected.
 * Here, per 16x16 raw tile of a non-reference frame whose samples the robustness test rejected
 * (mean R below 250/255), an integer block search on the quad guide (R2, G2, B2) looks for a
 * local offset on top of the field: +-24 raw px in 2 px steps on every other quad, then 1, 1/2
 * and 1/4 px steps on all 64 quads. Vertically the search only reaches the rows the frame
 * buffer already holds for the band (its halo, about 6-8 rows beyond the field range): 26 more
 * rows per buffer (+1.7 MB at full size with pairs) changed motion-region PSNR by -0.2..+0.1 dB. The offset is kept when it halves the SSD of the field, when
 * a neighbouring tile found the same offset (within 1/4 px: single tiles were spurious matches
 * on periodic or aliased texture) and, for a frame with a same-site partner, when the pair test
 * found motion in the tile (with the pixel-shift pattern the field is exact elsewhere). A moved
 * tile is then warped, tested (stricter sigma, no same-site veto: the veto saw the unmoved frame)
 * and merged with its offset.
 */

/* Frame guide (R2, G2, B2) at quad position (Q8, bilinear between quads); 0 = outside. */
PS_INLINE int mg_sample(const mg_ctx *c, const uint16_t *blk, int32_t fqx, int32_t fqy, int32_t o[3])
{
    const mg_plan *pl = &c->pl;
    const uint32_t W = pl->W;
    int32_t u = (fqx >> 8) * 2, v = (fqy >> 8) * 2;
    if (u < 0 || u > (int32_t)W - 4 || v < c->lo || v > c->hi - 4) return 0;
    uint32_t fx = (uint32_t)fqx & 255u, fy = (uint32_t)fqy & 255u;
    uint32_t w00 = (256u - fx) * (256u - fy), w10 = fx * (256u - fy);
    uint32_t w01 = (256u - fx) * fy, w11 = fx * fy;
    const uint16_t *p0 = c->frmbuf + (size_t)(v - c->fy0) * W + (uint32_t)u;
    const uint16_t *p1 = p0 + W, *p2 = p1 + W, *p3 = p2 + W;
    uint32_t sr = w00 * p0[0] + w10 * p0[2] + w01 * p2[0] + w11 * p2[2];
    uint32_t sg = w00 * ((uint32_t)p0[1] + p1[0]) + w10 * ((uint32_t)p0[3] + p1[2]) +
                  w01 * ((uint32_t)p2[1] + p3[0]) + w11 * ((uint32_t)p2[3] + p3[2]);
    uint32_t sb = w00 * p1[1] + w10 * p1[3] + w01 * p3[1] + w11 * p3[3];
    o[0] = (int32_t)(((sr << 1) + 32768u) >> 16) - 2 * (int32_t)blk[0];
    o[1] = (int32_t)((sg + 32768u) >> 16) - (int32_t)blk[1] - (int32_t)blk[2];
    o[2] = (int32_t)(((sb << 1) + 32768u) >> 16) - 2 * (int32_t)blk[3];
    return 1;
}

/* SSD between the reference guide of the quads [qxa, qxa + 8) x [qya, qyb) (every `step`-th)
 * and the frame at displacement (dx, dy), raw px Q8. Outside the frame rows: a large cost. */
static uint64_t mg_tcost(const mg_ctx *c, const uint16_t *blk, int32_t qxa, int32_t qya, int32_t qyb,
                         int32_t dx, int32_t dy, int32_t step)
{
    const mg_plan *pl = &c->pl;
    uint64_t s = 0;
    for (int32_t qy = qya; qy < qyb; qy += step) {
        const int16_t *g = c->guide + ((size_t)(qy - c->qy0 + 2) * pl->gw +
                                       (size_t)(qxa - (int32_t)pl->qx0 + 2)) * MG_GS;
        for (int32_t qx = qxa; qx < qxa + 8; qx += step, g += step * MG_GS) {
            int32_t o[3];
            if (!mg_sample(c, blk, (qx * 512 + dx) >> 1, (qy * 512 + dy) >> 1, o)) return (uint64_t)1 << 62;
            for (int ch = 0; ch < 3; ++ch) {
                int64_t d = (int64_t)g[ch] - o[ch];
                s += (uint64_t)(d * d);
            }
        }
    }
    return s;
}

/* Tile offsets of frame n for the band (c->tox/toy); returns 1 when a tile moved. */
static int mg_local(mg_ctx *c, unsigned n, const ps_field *f)
{
    const mg_plan *pl = &c->pl;
    const uint16_t *blk = c->job->info[n].black;
    const int gate = c->partner[n] != MG_NONE;
    const size_t nt = (size_t)c->ngr_b * pl->nb;
    int any = 0;
    ps_zero(c->tox, nt * 2u);
    ps_zero(c->toy, nt * 2u);
    for (int32_t r = 0; r < c->ngr_b; ++r) {
        int32_t qya = ((int32_t)pl->T >> 1) + 8 * (c->m0 + r), qyb = qya + 8;
        if (qya < c->qy0) qya = c->qy0;
        if (qyb > c->qy0 + c->nqrb) qyb = c->qy0 + c->nqrb;
        if (qyb - qya < 2) continue;
        for (uint32_t k = 0; k < pl->nb; ++k) {
            int32_t qxa = (int32_t)pl->qx0 + 8 * (int32_t)k;
            if (qxa + 8 > (int32_t)(pl->qx0 + pl->nqc)) continue;
            uint32_t rs = 0, rn = 0, vh = 0;
            for (int32_t qy = qya; qy < qyb; ++qy) {
                size_t si = (size_t)(qy - c->qy0 + 1) * pl->sw + (size_t)(qxa - (int32_t)pl->qx0 + 1);
                for (int32_t i = 0; i < 8; ++i, ++si, ++rn) {
                    rs += c->rpre[si];
                    vh += c->veto[si] || c->vcnt[si] >= 2u;
                }
            }
            if (rs >= rn * 250u || (gate && !vh)) continue;
            if (mg_poll(c, MG_W_TILE)) return 0;
            int32_t fdx, fdy;
            ps_field_eval(f, 2 * qxa + 8, 2 * qya + 8, &fdx, &fdy);
            uint64_t c0 = mg_tcost(c, blk, qxa, qya, qyb, fdx, fdy, 1);
            uint64_t best = (uint64_t)1 << 63;
            int32_t bx = 0, by = 0;
            for (int32_t oy = -MG_LOCAL_R; oy <= MG_LOCAL_R; oy += 2)
                for (int32_t ox = -MG_LOCAL_R; ox <= MG_LOCAL_R; ox += 2) {
                    uint64_t cc = mg_tcost(c, blk, qxa, qya, qyb, fdx + ox * 256, fdy + oy * 256, 2);
                    if (cc < best) { best = cc; bx = ox * 256; by = oy * 256; }
                }
            best = mg_tcost(c, blk, qxa, qya, qyb, fdx + bx, fdy + by, 1);
            for (int32_t st = 256; st >= 64; st >>= 1) {
                int32_t cx = bx, cy = by;
                for (int32_t j = -1; j <= 1; ++j)
                    for (int32_t i = -1; i <= 1; ++i) {
                        if (!i && !j) continue;
                        uint64_t cc = mg_tcost(c, blk, qxa, qya, qyb, fdx + cx + i * st, fdy + cy + j * st, 1);
                        if (cc < best) { best = cc; bx = cx + i * st; by = cy + j * st; }
                    }
            }
            if ((bx | by) && 2u * best < c0) {
                size_t ti = (size_t)r * pl->nb + k;
                c->tox[ti] = (int16_t)bx;
                c->toy[ti] = (int16_t)by;
                any = 1;
            }
        }
    }
    if (!any) return 0;
    /* keep a moved tile only if a neighbour moved the same way (within 1/4 px) */
    for (int32_t r = 0; r < c->ngr_b; ++r)
        for (uint32_t k = 0; k < pl->nb; ++k) {
            size_t ti = (size_t)r * pl->nb + k;
            int sup = 0;
            if (mg_tile_on(c, ti))
                for (int32_t dj = -1; dj <= 1 && !sup; ++dj)
                    for (int32_t di = -1; di <= 1; ++di) {
                        int32_t rr = r + dj, kk = (int32_t)k + di;
                        if ((!di && !dj) || rr < 0 || kk < 0 || rr >= c->ngr_b || kk >= (int32_t)pl->nb) continue;
                        size_t tj = (size_t)rr * pl->nb + (size_t)kk;
                        if (mg_tile_on(c, tj) && ps_abs32(c->tox[tj] - c->tox[ti]) <= 64 &&
                            ps_abs32(c->toy[tj] - c->toy[ti]) <= 64) {
                            sup = 1;
                            break;
                        }
                    }
            c->tfl[ti] = (uint8_t)sup;
        }
    any = 0;
    for (size_t ti = 0; ti < nt; ++ti) {
        if (!c->tfl[ti]) c->tox[ti] = c->toy[ti] = 0;
        any |= mg_tile_on(c, ti);
    }
    return any != 0;
}

/* ---------------------------------------------------------- accumulation */

PS_INLINE void mg_fold(uint32_t *a, unsigned s00, uint32_t tA, uint32_t tB, uint32_t tC,
                       uint32_t tD, uint32_t dA, uint32_t dB, uint32_t dC, uint32_t dD)
{
    switch (s00) {
    case 0:
        a[0] += tA; a[1] += tB + tC; a[2] += tD;
        a[3] += dA; a[4] += dB + dC; a[5] += dD;
        break;
    case 1:
        a[0] += tB; a[1] += tA + tD; a[2] += tC;
        a[3] += dB; a[4] += dA + dD; a[5] += dC;
        break;
    case 2:
        a[0] += tC; a[1] += tA + tD; a[2] += tB;
        a[3] += dC; a[4] += dA + dD; a[5] += dB;
        break;
    default:
        a[0] += tD; a[1] += tB + tC; a[2] += tA;
        a[3] += dD; a[4] += dB + dC; a[5] += dA;
        break;
    }
}

/* Clipped samples. A raw sample at or above the frame's white level is clipped: 16383 on the
 * Z 7II, measured (docs/advanced-pixel-shift/RESULTS.md, "Clip level"). Where a window holds
 * a clipped sample of a channel, that channel's den word gets MG_CLIPPED (bit 31; the den
 * sums stay below 2^23). mg_emit then writes exactly 65535, the sink's white and the DNG
 * WhiteLevel, where the merged value is within 1 DN of the clip level: there every sample
 * that reached the channel was clipped, up to samples that carry no weight or sit within
 * 1 DN of it ("every frame clipped there", the clipped-sample rule of darktable's merge-HDR
 * job). Without this the fixed-point normalisation left fully clipped highlights at
 * 65533-65534, just below WhiteLevel, where converters treat them as valid colour.
 * Clipped samples are not left out where unclipped ones exist: in an equal-exposure burst the
 * unclipped samples there come from neighbouring scene points, and leaving the clipped ones
 * out darkened clipped areas next to edges (2-stop over-exposed chart, 4 frames: fast PSNR
 * 46.4 -> 22.5 dB; RESULTS.md, "Clip level"). A clipped sample stays in at the clip level, a
 * lower bound of the true value. Bands whose rows hold no clipped sample take the unchanged
 * fast path (mg_any_clip). */
#define MG_CLIPPED 0x80000000u

/* Marks the channels that have a clipped sample in the win x win window at p0 (rows p0,
 * p0 + W, ...); s00 is the CFA site of p0[0]. */
static void mg_clip_mark(uint32_t *a, const uint16_t *p0, uint32_t W, unsigned win, unsigned s00,
                         uint32_t clip)
{
    for (unsigned r = 0; r < win; ++r) {
        const uint16_t *row = p0 + (size_t)r * W;
        for (unsigned k = 0; k < win; ++k) {
            if (row[k] < clip) continue;
            unsigned site = s00 ^ (((r & 1u) << 1) | (k & 1u));
            a[3u + (site == 0u ? 0u : (site == 3u ? 2u : 1u))] |= MG_CLIPPED;
        }
    }
}

/* Nonzero when any of the n samples is >= clip (1 <= clip <= 65535): v + 65536 - clip carries
 * into bit 16 exactly then. One add and one or per sample, no branch. */
static int mg_any_clip(mg_ctx *c, const uint16_t *p, size_t n, uint32_t clip)
{
    const uint32_t add = 65536u - clip;
    uint32_t acc = 0;
    while (n) {
        size_t m = n < 4096u ? n : 4096u;
        if (mg_poll(c, (uint32_t)m * MG_W_SCAN)) return 0;
        size_t i = 0;
        for (; i + 8u <= m; i += 8u)
            acc |= (p[i] + add) | (p[i + 1] + add) | (p[i + 2] + add) | (p[i + 3] + add) |
                   (p[i + 4] + add) | (p[i + 5] + add) | (p[i + 6] + add) | (p[i + 7] + add);
        for (; i < m; ++i) acc |= p[i] + add;
        p += m;
        n -= m;
    }
    return (int)((acc >> 16) & 1u);
}

#define MG_W(x) (is_ref ? ((x) < MG_REF_FLOOR ? (uint32_t)MG_REF_FLOOR : (uint32_t)(x)) : (uint32_t)(x))

PS_INLINE void mg_accum(mg_ctx *c, const ps_frame_info *info, uint32_t first, uint32_t end,
                        uint32_t *acc, const int is_ref, const int win3, const int chk)
{
    const mg_plan *pl = &c->pl;
    const uint32_t W = pl->W, sh = pl->sh, out_w = pl->out_w, nqc = pl->nqc;
    const uint32_t win = win3 ? 3u : 2u;
    const uint16_t *buf = is_ref ? c->refbuf : c->frmbuf;
    const int32_t by0 = is_ref ? c->refy0 : c->fy0;
    int32_t lo, hi;
    if (is_ref) {
        lo = c->refy0 < 0 ? 0 : c->refy0;
        hi = c->refy0 + 2 * (c->nqrb + 4);
        if (hi > (int32_t)pl->H) hi = (int32_t)pl->H;
    } else {
        lo = c->lo;
        hi = c->hi;
    }
    if (hi - lo < (int32_t)win) return;
    const uint32_t vspan = (uint32_t)(hi - lo) - win;
    const uint32_t umax = W - win;
    const uint16_t *blk = info->black;
    uint32_t offs[4];
    for (unsigned s = 0; s < 4u; ++s) offs[s] = (uint32_t)MG_OFFSET - blk[s];
    const uint32_t step = 256u >> sh;
    const int use_fb = is_ref && pl->fallback;
    const uint32_t thr = c->thr;
    const uint32_t clip = info->white;   /* clip level, see MG_CLIPPED */

    for (uint32_t i = first; i < end; ++i, acc += (size_t)out_w * 6u) {
        if (!c->background && mg_poll(c, out_w * (win3 ? (uint32_t)MG_W_ACC3 : (uint32_t)MG_W_ACC2))) return;
        uint32_t oi = c->oy0 + i;
        int32_t y_q8 = (int32_t)(pl->T << 8) + (int32_t)(oi << (8u - sh));
        if (!is_ref) mg_field_row(c, y_q8);
        int32_t qr = (int32_t)((pl->T + (oi >> sh)) >> 1) - c->qy0;
        const uint8_t *rrow = c->rfin + (size_t)qr * nqc;
        const uint8_t *crow = c->cls + (size_t)qr * nqc;
        const uint16_t *arow = c->accr + (size_t)qr * nqc;
        uint32_t *arow_acc = acc;
        for (uint32_t k = 0; k < pl->nb; ++k) {
            uint32_t j0 = k << (MG_BLOCK_SHIFT + sh);
            uint32_t j1 = j0 + (16u << sh);
            if (j1 > out_w) j1 = out_w;
            int32_t dx = 0, dy = 0, ddx = 0, ddy = 0;
            if (!is_ref) {
                dx = c->cdx[k + 1];
                dy = c->cdy[k + 1];
                ddx = (c->cdx[k + 2] - dx) >> (MG_BLOCK_SHIFT + sh);
                ddy = (c->cdy[k + 2] - dy) >> (MG_BLOCK_SHIFT + sh);
                if (c->tact) {
                    size_t ti = mg_tile(c, (int32_t)(pl->L + 16u * k), y_q8 >> 8);
                    dx += (int32_t)c->tox[ti] * 256;
                    dy += (int32_t)c->toy[ti] * 256;
                }
            }
            int32_t qx = (int32_t)((pl->L + 16u * k) << 8);
            for (uint32_t j = j0; j < j1; ++j, qx += (int32_t)step, dx += ddx, dy += ddy) {
                int32_t qnx = qx + (dx >> 8), qny = y_q8 + (dy >> 8);
                uint32_t qc = j >> (1u + sh);
                uint32_t rw;
                unsigned cl;
                if (is_ref) {
                    rw = 256u;
                    cl = crow[qc];
                    if (use_fb && arow[qc] < thr) cl = MG_CLS_FALLBACK;
                } else {
                    uint32_t r = rrow[qc];
                    if (!r) continue;
                    rw = r + (r >> 7);
                    cl = crow[qc];
                }
                int32_t u0, v0;
                if (win3) {
                    u0 = ((qnx + 128) >> 8) - 1;
                    v0 = ((qny + 128) >> 8) - 1;
                } else {
                    u0 = qnx >> 8;
                    v0 = qny >> 8;
                }
                int32_t ix0, iy0;
                if ((uint32_t)u0 > umax || (uint32_t)(v0 - lo) > vspan) {
                    if (!is_ref) continue;
                    u0 = ps_clamp32(u0, 0, (int32_t)umax);
                    v0 = ps_clamp32(v0, lo, lo + (int32_t)vspan);
                    ix0 = ps_clamp32(((u0 * 256 - qnx) + 520) >> 4, 0, win3 ? 32 : 48);
                    iy0 = ps_clamp32(((v0 * 256 - qny) + 520) >> 4, 0, win3 ? 32 : 48);
                } else {
                    ix0 = ((u0 * 256 - qnx) + 520) >> 4;
                    iy0 = ((v0 * 256 - qny) + 520) >> 4;
                }
                const uint16_t *w = c->lut + (size_t)cl * MG_LUT_SIZE + (uint32_t)(iy0 * MG_LUT_N + ix0);
                const uint16_t *p0 = buf + (size_t)(v0 - by0) * W + (uint32_t)u0;
                const uint16_t *p1 = p0 + W;
                unsigned s00 = (((unsigned)v0 & 1u) << 1) | ((unsigned)u0 & 1u);
                uint32_t nA, nB, nC, nD, dA, dB, dC, dD;
                if (win3) {
                    const uint16_t *p2 = p1 + W;
                    uint32_t w00 = MG_W(w[0]), w01 = MG_W(w[16]), w02 = MG_W(w[32]);
                    uint32_t w10 = MG_W(w[16 * MG_LUT_N]), w11 = MG_W(w[16 * MG_LUT_N + 16]);
                    uint32_t w12 = MG_W(w[16 * MG_LUT_N + 32]);
                    uint32_t w20 = MG_W(w[32 * MG_LUT_N]), w21 = MG_W(w[32 * MG_LUT_N + 16]);
                    uint32_t w22 = MG_W(w[32 * MG_LUT_N + 32]);
                    if (chk && ((p0[0] >= clip) | (p0[1] >= clip) | (p0[2] >= clip) | (p1[0] >= clip) |
                                (p1[1] >= clip) | (p1[2] >= clip) | (p2[0] >= clip) | (p2[1] >= clip) |
                                (p2[2] >= clip))) {
                        mg_clip_mark(arow_acc + (size_t)j * 6u, p0, W, 3u, s00, clip);
                    }
                    nA = w00 * p0[0] + w02 * p0[2] + w20 * p2[0] + w22 * p2[2];
                    dA = w00 + w02 + w20 + w22;
                    nB = w01 * p0[1] + w21 * p2[1];
                    dB = w01 + w21;
                    nC = w10 * p1[0] + w12 * p1[2];
                    dC = w10 + w12;
                    nD = w11 * p1[1];
                    dD = w11;
                } else {
                    uint32_t w00 = MG_W(w[0]), w01 = MG_W(w[16]);
                    uint32_t w10 = MG_W(w[16 * MG_LUT_N]), w11 = MG_W(w[16 * MG_LUT_N + 16]);
                    if (chk && ((p0[0] >= clip) | (p0[1] >= clip) | (p1[0] >= clip) | (p1[1] >= clip))) {
                        mg_clip_mark(arow_acc + (size_t)j * 6u, p0, W, 2u, s00, clip);
                    }
                    nA = w00 * p0[0]; dA = w00;
                    nB = w01 * p0[1]; dB = w01;
                    nC = w10 * p1[0]; dC = w10;
                    nD = w11 * p1[1]; dD = w11;
                }
                nA += offs[s00] * dA;
                nB += offs[s00 ^ 1u] * dB;
                nC += offs[s00 ^ 2u] * dC;
                nD += offs[s00 ^ 3u] * dD;
                /* num in Q10 weight units, den kept in Q15 (32x finer): flooring a small
                 * den on its own would bias low-weight groups bright. mg_emit undoes the 32. */
                if (is_ref || rw == 256u) {
                    nA >>= 5; nB >>= 5; nC >>= 5; nD >>= 5;
                } else {
                    nA = (uint32_t)(((uint64_t)nA * rw) >> 13);
                    nB = (uint32_t)(((uint64_t)nB * rw) >> 13);
                    nC = (uint32_t)(((uint64_t)nC * rw) >> 13);
                    nD = (uint32_t)(((uint64_t)nD * rw) >> 13);
                    dA = (dA * rw) >> 8;
                    dB = (dB * rw) >> 8;
                    dC = (dC * rw) >> 8;
                    dD = (dD * rw) >> 8;
                }
                mg_fold(arow_acc + (size_t)j * 6u, s00, nA, nB, nC, nD, dA, dB, dC, dD);
            }
        }
    }
}

#undef MG_W

/* With clip tests (one generic copy): used for a frame and band only when the rows read for
 * the band hold a clipped sample, so the specialised copies below keep their speed. */
static void mg_accum_clip(mg_ctx *c, const ps_frame_info *info, uint32_t first, uint32_t end,
                          uint32_t *acc, int is_ref, int win3)
{
    mg_accum(c, info, first, end, acc, is_ref, win3, 1);
}

/* Accumulate frame n (the reference when is_ref), testing clipped samples where needed. */
static void mg_accum_rows(mg_ctx *c, const ps_frame_info *info, uint32_t first, uint32_t end,
                          uint32_t *acc, int is_ref)
{
    if (is_ref ? c->ref_clip : c->frm_clip) {
        mg_accum_clip(c, info, first, end, acc, is_ref, c->pl.win == 3u);
    } else if (is_ref) {
        if (c->pl.win == 3u) mg_accum(c, info, first, end, acc, 1, 1, 0);
        else mg_accum(c, info, first, end, acc, 1, 0, 0);
    } else {
        if (c->pl.win == 3u) mg_accum(c, info, first, end, acc, 0, 1, 0);
        else mg_accum(c, info, first, end, acc, 0, 0, 0);
    }
}

/* ------------------------------------------------------- normalise, emit */

/* One output row from the accumulator; chk: the band holds MG_CLIPPED marks. */
PS_INLINE void mg_emit_row(const mg_ctx *c, const uint32_t *a, uint16_t *o, uint32_t out_w, const int chk)
{
    for (uint32_t j = 0; j < out_w; ++j, a += 6, o += 3) {
        for (unsigned ch = 0; ch < 3u; ++ch) {
            const uint32_t dw = a[3 + ch];
            const uint32_t den = chk ? dw & ~MG_CLIPPED : dw;
            uint32_t v = 0;
            if (den) {
                unsigned n;
                uint32_t y = mg_recip(c->rcp, den, &n);
                int64_t q = (int64_t)(((uint64_t)a[ch] * y) >> (49u - n));   /* num Q10 / den Q15 */
                q -= (int64_t)MG_OFFSET << 8;
                if (q > 0) {
                    uint64_t s = ((uint64_t)q * c->scale_q16[ch]) >> 24;
                    v = s > 65535u ? 65535u : (uint32_t)s;
                    if (chk && dw != den && q >= c->clip_q8[ch]) v = 65535u;   /* see MG_CLIPPED */
                }
            }
            o[ch] = (uint16_t)v;
        }
    }
}

#ifdef Z72_PIXEL_MERGE_PEER
#include "ps_merge_peer.h"
#endif

/* mg_emit_row for a planar row: one reciprocal per phase and channel instead of per value. */
static void mg_emit_planar(const mg_ctx *c, const uint32_t *a, uint16_t *o)
{
    const mg_plan *pl = &c->pl;
    const uint32_t half = pl->Wa >> 1, phases = 2u * pl->scale;
    const uint32_t *den = a + pl->out_w * 3u;
    const uint8_t *flags = c->band_clip ? (const uint8_t *)(den + MG_DEN) : 0;
    uint32_t reciprocal[MG_DEN], shift[MG_DEN], scale[3], clip[3];
    for (unsigned j = 0; j < phases; ++j)
        for (unsigned ch = 0; ch < 3u; ++ch) {
            unsigned n = 0;
            const uint32_t d = den[j * 3u + ch];
            reciprocal[j * 3u + ch] = d ? mg_recip(c->rcp, d, &n) : 0u;
            shift[j * 3u + ch] = 49u - n;
        }
    for (unsigned ch = 0; ch < 3u; ++ch) {
        scale[ch] = c->scale_q16[ch];
        clip[ch] = c->clip_q8[ch] > 0 ? (uint32_t)c->clip_q8[ch] : 1u;
    }
    /* Walk each plane at unit stride. Bound the RGB destination span so
     * all phases of a tile can update the same few cache lines. */
    for (uint32_t start = 0; start < half; start += 128u) {
        const uint32_t end = start + 128u < half ? start + 128u : half;
        for (unsigned k = 0; k < 3u * phases; ++k) {
            const unsigned j = k / 3u, ch = k % 3u;
            const uint32_t recip = reciprocal[k], sh = shift[k], gain = scale[ch], white = clip[ch];
            const uint32_t *src = a + k * half;
            const uint8_t *bits = flags ? flags + j * half : 0;
            uint16_t *dst = o + (size_t)start * 3u * phases + k;
            for (uint32_t x = start; x < end; ++x, dst += 3u * phases) {
                uint64_t v = ((uint64_t)src[x] * recip) >> sh;
                uint32_t value = 0;
                if (v > (MG_OFFSET << 8)) {
                    v -= MG_OFFSET << 8;
                    const uint64_t s = (v * gain) >> 24;
                    value = s > 65535u ? 65535u : (uint32_t)s;
                    if (bits && ((bits[x] >> ch) & 1u) && v >= white) value = 65535u;
                }
                *dst = (uint16_t)value;
            }
        }
    }
}

static int mg_emit(mg_ctx *c)
{
    ps_job *job = c->job;
    const mg_plan *pl = &c->pl;
    const uint32_t out_w = pl->out_w, sh = pl->sh;
    for (uint32_t r0 = 0; r0 < c->bh; r0 += MG_CHUNK) {
        uint32_t rows = c->bh - r0 < (uint32_t)MG_CHUNK ? c->bh - r0 : (uint32_t)MG_CHUNK;
        uint32_t t0 = ps_prof_begin(job);
        for (uint32_t i = 0; i < rows; ++i) {
            if (mg_poll(c, out_w * MG_W_EMIT)) return PS_ERR_CANCELLED;
            const uint32_t *a = c->acc + (size_t)(r0 + i) * out_w * 6u;
            uint16_t *o = c->out + (size_t)i * out_w * 3u;
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
            if (c->peer && r0 + i >= c->peer_first)
                mg_peer_emit_row(c, r0 + i, o);
            else
#endif
            if (c->planar) mg_emit_planar(c, a, o);
            else if (c->band_clip) mg_emit_row(c, a, o, out_w, 1);
            else mg_emit_row(c, a, o, out_w, 0);
            if (job->sink.emit_mask) {
                uint32_t oi = c->oy0 + r0 + i;
                int32_t qr = (int32_t)((pl->T + (oi >> sh)) >> 1) - c->qy0;
                const uint16_t *ar = c->accr + (size_t)qr * pl->nqc;
                uint8_t *m = c->mask + (size_t)i * out_w;
                for (uint32_t j = 0; j < out_w; ++j) {
                    uint32_t v = (ar[j >> (1u + sh)] * c->mask_mul + 32768u) >> 16;   /* rounded: full = 255 */
                    m[j] = (uint8_t)(v > 255u ? 255u : v);
                }
            }
        }
        ps_prof_end(job, PS_STAGE_NORMALIZE_OUT, t0);
        t0 = ps_prof_begin(job);
        int rc = job->sink.emit_rows(job->sink.ctx, c->oy0 + r0, rows, c->out);
        if (!rc && job->sink.emit_mask)
            rc = job->sink.emit_mask(job->sink.ctx, c->oy0 + r0, rows, c->mask);
        ps_prof_end(job, PS_STAGE_WRITE, t0);
        if (job->profile) {
            job->profile->bytes_written += (uint64_t)rows * out_w * 6u;
            job->profile->write_calls++;
        }
        if (rc) return PS_ERR_WRITE;
    }
    return PS_OK;
}

/* ------------------------------------------------------------- top level */

PS_INLINE int mg_cancelled(const ps_job *job)
{
    return job->hal.cancelled && job->hal.cancelled(job->hal.ctx);
}

#define MG_ALLOC(dst, type, bytes)                                   \
    do {                                                             \
        (dst) = (type *)ps_arena_alloc(job->arena, (bytes));         \
        if (!(dst)) { rc = PS_ERR_MEMORY; goto done; }               \
    } while (0)

static int mg_band(mg_ctx *c);

/* Brightness equalisation (finding F2): scale `rows` raw rows of frame n in buf (first raw row
 * y0, full raw width) to the reference brightness with the frame's per-site gains from
 * ps_align: v' = black + (v - black) * gain. Clipped samples stay at the clip level, and a
 * scaled value at or above it becomes the clip level (the reference would have clipped
 * there too), so the clip handling of the merge applies unchanged. Frames with unit gains
 * (every frame of a series without brightness drift) are left untouched. */
static void mg_gain(mg_ctx *c, unsigned n, uint16_t *buf, int32_t y0, uint32_t rows)
{
    const ps_state *st = c->st;
    if (!st || !((st->gain_mask >> n) & 1u)) return;
    const ps_frame_info *fi = &c->job->info[n];
    const int32_t white = (int32_t)fi->white;
    const uint32_t W = c->pl.W;
    for (uint32_t r = 0; r < rows; ++r) {
        if (mg_poll(c, W * MG_W_GAIN)) return;
        uint16_t *row = buf + (size_t)r * W;
        const unsigned s0 = ((unsigned)(y0 + (int32_t)r) & 1u) << 1;   /* CFA site of column 0 */
        for (unsigned e = 0; e < 2u; ++e) {
            const int32_t g = (int32_t)st->gain_q16[n][s0 + e];
            const int32_t b = (int32_t)fi->black[s0 + e];
            if (g == 65536) continue;
            for (uint32_t x = e; x < W; x += 2u) {
                int32_t v = row[x];
                if (v >= white) continue;
                /* |v - b| < 2^14 and g <= 2^17: the product fits in int32 */
                v = b + (((v - b) * g + 32768) >> 16);
                row[x] = (uint16_t)(v < 0 ? 0 : (v > white ? white : v));
            }
        }
    }
}

/* Preserve original samples before mg_gain. Each processor may see only
 * every second band. Reuse exactly matching prefixes, including parity
 * padding. A retry at the same y, or an arena without space, is safe. */
static int mg_read(mg_ctx *c, unsigned n, int32_t y0, uint32_t rows, uint16_t *dst)
{
    ps_job *job = c->job;
    if (!c->overlap || job->band_step > 2u) return ps_read(job, n, y0, rows, dst);
    const uint32_t step = job->band_step ? job->band_step : 1u;
    const uint32_t advance = step * c->pl.band_rows;
    const uint32_t shift = advance >> c->pl.sh;
    const size_t width = c->pl.W;
    mg_overlap *o = c->overlap + n;
    const int more = advance < c->pl.out_h - c->oy0;
    uint32_t skip = 0;
    if (o->data && o->first == y0) skip = rows < o->rows ? rows : o->rows;
    if (more && !o->rows && rows > shift) {
        o->rows = rows - shift;
        o->data = ps_arena_alloc(job->arena, width * o->rows * sizeof(*dst));
    }
    if (!o->data) return ps_read(job, n, y0, rows, dst);
    if (skip) ps_copy(dst, o->data, width * skip * sizeof(*dst));
    int rc = skip == rows ? PS_OK : ps_read(job, n, y0 + (int32_t)skip, rows - skip, dst + width * skip);
    if (!rc && more && rows == shift + o->rows) {
        ps_copy(o->data, dst + width * shift, width * o->rows * sizeof(*dst));
        o->first = y0 + (int32_t)shift;
    }
    return rc;
}

/* With motion off, mg_warp + mg_robust + mg_rmin yield 255 everywhere
 * provided all the 4x4 guide windows of the active quads and their one-quad
 * border are inside the RAW. For a translation the first sample of a guide
 * window is 2 * (quad + floor(displacement / 512)). Check the two extremes
 * once. This also leaves room for every 2x2 accumulation window. */
static int mg_full_coverage(const ps_frame_info *ri, int32_t dx, int32_t dy)
{
    int32_t x = (int32_t)ri->left + 2 * (dx >> 9);
    int32_t y = (int32_t)ri->top + 2 * (dy >> 9);
    return x >= 2 && y >= 2 && (uint32_t)x + ri->width <= ri->raw_width - 4u &&
           (uint32_t)y + ri->height <= ri->raw_height - 4u;
}

/* One horizontal phase of a translated row. Each step advances two RAW
 * columns, so the four CFA sites, offsets and weights repeat exactly.
 * At R=255 the multiplier in mg_accum is 256. Shift each numerator by 5
 * BEFORE summing the greens, just like the general kernel. */
PS_INLINE void mg_phase(uint32_t *restrict dst, uint32_t step, uint32_t width,
                        const uint16_t *src, uint32_t stride, const uint32_t *wt,
                        unsigned site, const uint16_t *black, uint32_t clip, int chk)
{
    const uint32_t pos[4] = {0, 1, stride, stride + 1u};
    const uint16_t *r = src + pos[site], *g1 = src + pos[site ^ 1u];
    const uint16_t *g2 = src + pos[site ^ 2u], *b = src + pos[site ^ 3u];
    uint32_t wr = wt[site], wg1 = wt[site ^ 1u], wg2 = wt[site ^ 2u], wb = wt[site ^ 3u];
    uint32_t br = wr * (MG_OFFSET - (uint32_t)black[0]), bg1 = wg1 * (MG_OFFSET - (uint32_t)black[1]);
    uint32_t bg2 = wg2 * (MG_OFFSET - (uint32_t)black[2]), bb = wb * (MG_OFFSET - (uint32_t)black[3]);
    for (uint32_t x = 0; x < width; x += 2u) {
        uint32_t *a = dst + (size_t)x * step;
        a[0] += (r[x] * wr + br) >> 5;
        a[1] += ((g1[x] * wg1 + bg1) >> 5) + ((g2[x] * wg2 + bg2) >> 5);
        a[2] += (b[x] * wb + bb) >> 5;
        a[3] += wr;
        a[4] += wg1 + wg2;
        a[5] += wb;
        if (chk) {
            if (r[x] >= clip) a[3] |= MG_CLIPPED;
            if (g1[x] >= clip || g2[x] >= clip) a[4] |= MG_CLIPPED;
            if (b[x] >= clip) a[5] |= MG_CLIPPED;
        }
    }
}

/* mg_phase for the planar accumulator: numerators only, `count` output pixels in three
 * contiguous planes. The denominators are the same for all of them (mg_translation_rows);
 * clipped samples set bits 0..2 (R, G, B) of the pixel's flag byte. */
PS_INLINE void mg_phase_planar(uint32_t *restrict r_, uint32_t *restrict g_, uint32_t *restrict b_,
                               uint8_t *restrict flags, uint32_t count, const uint16_t *src,
                               uint32_t stride, const uint32_t *wt, unsigned site,
                               const uint16_t *black, uint32_t clip, int chk)
{
    const uint32_t pos[4] = {0, 1, stride, stride + 1u};
    const uint16_t *r = src + pos[site], *g1 = src + pos[site ^ 1u];
    const uint16_t *g2 = src + pos[site ^ 2u], *b = src + pos[site ^ 3u];
    uint32_t wr = wt[site], wg1 = wt[site ^ 1u], wg2 = wt[site ^ 2u], wb = wt[site ^ 3u];
    uint32_t br = wr * (MG_OFFSET - (uint32_t)black[0]), bg1 = wg1 * (MG_OFFSET - (uint32_t)black[1]);
    uint32_t bg2 = wg2 * (MG_OFFSET - (uint32_t)black[2]), bb = wb * (MG_OFFSET - (uint32_t)black[3]);
    for (uint32_t k = 0; k < count; ++k) {
        uint32_t x = 2u * k;
        r_[k] += (r[x] * wr + br) >> 5;
        g_[k] += ((g1[x] * wg1 + bg1) >> 5) + ((g2[x] * wg2 + bg2) >> 5);
        b_[k] += (b[x] * wb + bb) >> 5;
        if (chk)
            flags[k] = (uint8_t)(flags[k] | (r[x] >= clip) | (g1[x] >= clip || g2[x] >= clip) << 1 |
                                 (b[x] >= clip) << 2);
    }
}

/* With c->planar a row of the accumulator (out_w * 6 words) holds, per output column phase,
 * planes of R, G and B numerators (out_w * 3 words in all), then the denominators (3 words per
 * phase, MG_DEN words) and one flag byte per output pixel, one run per phase. */
static void mg_translation_rows(mg_ctx *c, unsigned n, uint32_t begin, uint32_t end)
{
    const mg_plan *pl = &c->pl;
    const ps_frame_info *fi = &c->job->info[n];
    int is_ref = n == c->ref;
    uint32_t shift = 8u - pl->sh, first = c->ty >> 8;
    for (uint32_t i = begin; i < end; ++i) {
        if (!c->background && mg_poll(c, pl->out_w * MG_W_ACC2)) return;
        uint32_t y = c->ty + (i << shift);
        const uint16_t *row = c->frmbuf + (size_t)((y >> 8) - first) * pl->W;
        uint32_t *out = c->acc + (size_t)i * pl->out_w * 6u;
        if (!is_ref && c->job->sink.emit_mask && !(i & (2u * pl->scale - 1u))) {
            uint16_t *mask = c->accr + (size_t)(i >> (1u + pl->sh)) * pl->nqc;
            for (uint32_t k = 0; k < pl->nqc; ++k) mask[k] += 255u;
        }
        uint32_t iy = (520u - (y & 255u)) >> 4;
        for (uint32_t j = 0; j < 2u * pl->scale; ++j) {
            uint32_t x = c->tx + (j << shift);
            const uint16_t *src = row + (x >> 8);
            uint32_t ix = (520u - (x & 255u)) >> 4;
            const uint16_t *w = c->lut + iy * MG_LUT_N + ix;
            uint32_t wt[4] = {w[0], w[16], w[16 * MG_LUT_N], w[16 * MG_LUT_N + 16]};
            if (is_ref)
                for (unsigned k = 0; k < 4; ++k) if (wt[k] < MG_REF_FLOOR) wt[k] = MG_REF_FLOOR;
            unsigned site = ((y >> 7) & 2u) | ((x >> 8) & 1u);
            if (c->planar) {
                const uint32_t half = pl->Wa >> 1;
                uint32_t *num = out + j * 3u * half, *den = out + pl->out_w * 3u + j * 3u;
                uint8_t *flags = (uint8_t *)(out + pl->out_w * 3u + MG_DEN) + j * half;
                den[0] += wt[site];
                den[1] += wt[site ^ 1u] + wt[site ^ 2u];
                den[2] += wt[site ^ 3u];
                if (c->frm_clip) mg_phase_planar(num, num + half, num + 2u * half, flags, half, src,
                                                 pl->W, wt, site, fi->black, fi->white, 1);
                else mg_phase_planar(num, num + half, num + 2u * half, flags, half, src, pl->W, wt,
                                     site, fi->black, fi->white, 0);
                continue;
            }
            if (c->frm_clip) mg_phase(out + j * 6u, 6u * pl->scale, pl->Wa, src, pl->W, wt, site,
                                      fi->black, fi->white, 1);
            else mg_phase(out + j * 6u, 6u * pl->scale, pl->Wa, src, pl->W, wt, site,
                          fi->black, fi->white, 0);
        }
    }
}

static void mg_rows(mg_ctx *c, unsigned n, unsigned first, unsigned end)
{
    if ((c->translations >> n) & 1u) mg_translation_rows(c, n, first, end);
    else mg_accum_rows(c, &c->job->info[n], first, end,
                       c->acc + (size_t)first * c->pl.out_w * 6u, n == c->ref);
}

/* Allocate rows dynamically within a single frame. The producer also
 * computes rows and can finish the band before the other core wakes.
 * Each row keeps the same summation order, clipping and rounding. */
static void mg_slice(void *ctx, unsigned n, unsigned lane)
{
    mg_ctx *owner = ctx, *c = lane ? owner->helper : owner;
    const unsigned chunk = (c->translations >> n) & 1u ? 2u : 1u;
    for (;;) {
        unsigned first = __atomic_fetch_add(&owner->next, chunk, __ATOMIC_RELAXED);
        if (first >= c->bh) return;
        mg_rows(c, n, first, first + chunk < c->bh ? first + chunk : c->bh);
        if (c->stop) {
            __atomic_store_n(&owner->next, c->bh, __ATOMIC_RELAXED);
            return;
        }
    }
}

static unsigned mg_trial_tick(const ps_job *job)
{
#if defined(Z72_PIXEL_MERGE_PEER) && defined(Z72_SUBJECT_AF_SLAVE)
    (void)job;
    return mg_peer_counter();
#else
    return job->hal.ticks_us(job->hal.ctx);
#endif
}

static int mg_accumulate(mg_ctx *c, unsigned n)
{
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
    if (c->peer) return mg_peer_accum(c, &c->job->info[n], n == c->ref);
#endif
    mg_ctx *helper = c->helper;
    if (!helper || c->bh < 8u) {
        mg_rows(c, n, 0, c->bh);
        return c->stop ? PS_ERR_CANCELLED : PS_OK;
    }
#if defined(Z72_PIXEL_MERGE_PEER) && defined(Z72_SUBJECT_AF_SLAVE)
    ps_trial *trial = &c->cpu;
#else
    ps_trial *trial = c->job->hal.ticks_us ? c->job->assist->trial : 0;
#endif
    int measure = trial && trial->samples < PS_TRIAL_END;
    unsigned start = measure ? mg_trial_tick(c->job) : 0;
    if (!ps_trial_pair(trial)) {
        mg_rows(c, n, 0, c->bh);
        if (measure && ps_trial_add(trial, mg_trial_tick(c->job) - start) &&
            !ps_trial_pair(trial) && c->job->assist)
            __atomic_store_n(&c->job->assist->state, PS_ASLEEP, __ATOMIC_RELEASE);
        return c->stop ? PS_ERR_CANCELLED : PS_OK;
    }
    /* Only the interpolated field row (cdx/cdy) needs private arrays. */
    ps_copy(helper, c, sizeof(*c));
    helper->background = 1;
    helper->cdx = (int32_t *)(helper + 1);
    helper->cdy = helper->cdx + c->pl.ncorner;
    c->next = 0;
#if defined(Z72_PIXEL_MERGE_PEER) && defined(Z72_SUBJECT_AF_SLAVE)
    merge_post_parallel_rows(mg_slice, c, n);
#else
    ps_assist *q = c->job->assist;
    ps_assist_offer(q, mg_slice, c, n, 1);
    mg_slice(c, n, 0);
    /* Join a claimed slice even on cancellation, before changing the
     * frame or releasing its arena. Unclaimed work never blocks. */
    if (!ps_assist_withdraw(q))
        while (ps_assist_state(q) == PS_RUNNING) c->job->hal.yield(c->job->hal.ctx);
#endif
    if (measure) ps_trial_add(trial, mg_trial_tick(c->job) - start);
    return c->stop ? PS_ERR_CANCELLED : PS_OK;
}

static int mg_translation(mg_ctx *c, unsigned n)
{
    const mg_plan *pl = &c->pl;
    int32_t dx = 0, dy = 0;
    if (n != c->ref) ps_field_eval(&c->job->field[n], (int32_t)pl->L, c->ry0, &dx, &dy);
    c->tx = (uint32_t)((int32_t)(pl->L << 8) + dx);
    c->ty = (uint32_t)(c->ry0 * 256 + dy);
    uint32_t shift = 8u - pl->sh, first = c->ty >> 8;
    /* Only the sample rows, including the last lower neighbour. */
    uint32_t rows = ((c->ty + ((c->bh - 1u) << shift)) >> 8) - first + 2u;
    int rc = mg_read(c, n, (int32_t)first, rows, c->frmbuf);
    if (rc) return rc;
    if (n != c->ref) mg_gain(c, n, c->frmbuf, (int32_t)first, rows);
    c->frm_clip = mg_any_clip(c, c->frmbuf, (size_t)rows * pl->W, c->job->info[n].white);
    c->band_clip |= c->frm_clip;
    if (c->stop) return PS_ERR_CANCELLED;
    uint32_t t0 = ps_prof_begin(c->job);
    rc = mg_accumulate(c, n);
    ps_prof_end(c->job, PS_STAGE_ACCUMULATE, t0);
    return rc;
}

int ps_merge(ps_job *job)
{
    if (!job || !job->params || !job->info || !job->arena || !job->sink.emit_rows) return PS_ERR_ARGS;
    if (job->frames < 1u || job->frames > PS_MAX_FRAMES) return PS_ERR_ARGS;
    const ps_params *p = job->params;
    mg_ctx ctx;
    mg_ctx *c = &ctx;
    ps_zero(c, sizeof(*c));
    c->job = job;
    c->p = p;
    c->frames = job->frames;
    c->ref = p->reference_frame < job->frames ? p->reference_frame : 0u;
    const ps_frame_info *ri = &job->info[c->ref];

    /* frames, vertical displacement bounds */
    uint32_t bound = mg_range_bound(p), range = 0;
    c->valid = 1;
    for (unsigned n = 0; n < job->frames; ++n) {
        if (n == c->ref || !job->field[n].valid) continue;
        c->valid++;
        int32_t mnx, mxx, mny, mxy;
        ps_field_bounds(&job->field[n], &mnx, &mxx, &mny, &mxy);
        if (p->algorithm == PS_ALG_FAST && p->motion != PS_MOTION_ON &&
            mnx == mxx && mny == mxy && job->field[n].step && !job->general &&
            mg_full_coverage(ri, mnx, mny))
            c->translations |= 1u << n;
        int32_t dmin = mny >> 8, dmax = (mxy + 255) >> 8;
        if (dmax < dmin) dmax = dmin;
        if ((uint32_t)(dmax - dmin) > bound) {
            int32_t mid = (dmin + dmax) >> 1;
            dmin = mid - (int32_t)(bound >> 1);
            dmax = dmin + (int32_t)bound;
        }
        c->dmin[n] = dmin;
        c->dmax[n] = dmax;
        if ((uint32_t)(dmax - dmin) > range) range = (uint32_t)(dmax - dmin);
    }
    int rc = mg_plan_make(p, ri, range, &c->pl);
    if (rc) return rc;
    /* The reference is an exact zero shift. With no tensor or motion
     * statistics it is first needed at accumulation, with its weight floor. */
    if (!c->pl.tensor && !c->pl.robust && !job->general && mg_full_coverage(ri, 0, 0))
        c->translations |= 1u << c->ref;
    if (!c->pl.tensor && !c->pl.robust && c->pl.out_w >= 16u) {
        c->planar = 1;
        for (unsigned n = 0; n < job->frames; ++n)
            if ((n == c->ref || job->field[n].valid) && !((c->translations >> n) & 1u)) c->planar = 0;
    }
    /* same-site partners (robust modes): the reference when the frame lands green on green on
     * it, else the next unpaired frame that does. Merge order: the frames tested against the
     * reference first (their hits are counted: two of them finding motion at the same place
     * veto every frame there, see mg_robust), then the rest with each pair adjacent. */
    {
        unsigned k = 0;
        for (unsigned n = 0; n < PS_MAX_FRAMES; ++n) c->partner[n] = MG_NONE;
        if (c->pl.robust)
            for (unsigned n = 0; n < job->frames; ++n)
                if (n != c->ref && job->field[n].valid && mg_same_site(0, &job->field[n])) {
                    c->partner[n] = (uint8_t)c->ref;
                    c->order[k++] = (uint8_t)n;
                }
        for (unsigned n = 0; n < job->frames; ++n) {
            if (n == c->ref || !job->field[n].valid || c->partner[n] != MG_NONE) continue;
            c->order[k++] = (uint8_t)n;
            if (!c->pl.pairs) continue;
            for (unsigned m = n + 1; m < job->frames; ++m) {
                if (m == c->ref || !job->field[m].valid || c->partner[m] != MG_NONE) continue;
                if (mg_same_site(&job->field[n], &job->field[m])) {
                    c->partner[n] = (uint8_t)m;
                    c->partner[m] = (uint8_t)n;
                    c->order[k++] = (uint8_t)m;
                    break;
                }
            }
        }
    }
    if (job->out_width && (job->out_width != c->pl.out_w || job->out_height != c->pl.out_h))
        return PS_ERR_ARGS;
    job->out_width = c->pl.out_w;
    job->out_height = c->pl.out_h;
    if (ri->white <= ri->black[0] || ri->white <= ri->black[3] ||
        2u * ri->white <= (uint32_t)ri->black[1] + ri->black[2])
        return PS_ERR_ARGS;

    /* noise model: params, else the estimate from ps_align, else an ISO table */
    ps_state *st = ps_job_state(job);
    c->st = st;
    if (st && (st->noise.alpha_q16 || st->noise.beta_q8)) {
        c->alpha_q16 = st->noise.alpha_q16;
        c->beta_q8 = st->noise.beta_q8;
    } else {
        uint32_t iso = ri->iso ? ri->iso : 64u;
        if (iso > 102400u) iso = 102400u;
        c->alpha_q16 = ps_udiv32(iso << 16, 160u);              /* ~0.4 DN/DN at ISO 64 */
        uint32_t sd_q4 = 32u + ps_udiv32(iso << 4, 800u);       /* read noise, Q4       */
        c->beta_q8 = sd_q4 * sd_q4;
    }
    /* per field: a given value replaces the estimate (zero = estimate), same floors as ps_align */
    if (p->noise_alpha_q16) c->alpha_q16 = (uint32_t)ps_clamp64(p->noise_alpha_q16, 655, 255 * 65536);
    if (p->noise_beta_q8) c->beta_q8 = (uint32_t)ps_clamp64(p->noise_beta_q8, 64, 0x3fffffff);
    c->s1_q12 = p->rob_s1_q12;
    c->s2_q12 = p->rob_s2_q12;
    c->t_q12 = p->rob_t_q12;
    c->mt2 = (int64_t)p->rob_mt_q8 * p->rob_mt_q8;
    {
        uint32_t t = (c->valid - 1u) >> 2;
        if (t < 1u) t = 1u;
        c->thr = t * 255u;
        c->mask_mul = c->valid > 1u ? ps_udiv32(65536u, c->valid - 1u) : 0u;
    }
    c->scale_q16[0] = ps_udiv32(65535u << 16, (uint32_t)ri->white - ri->black[0]);
    c->scale_q16[1] = ps_udiv32(65535u << 16,
                                (uint32_t)ri->white - (((uint32_t)ri->black[1] + ri->black[2]) >> 1));
    c->scale_q16[2] = ps_udiv32(65535u << 16, (uint32_t)ri->white - ri->black[3]);
    c->clip_q8[0] = ((int64_t)ri->white - ri->black[0] - 1) * 256;
    c->clip_q8[1] = ((int64_t)ri->white - (((uint32_t)ri->black[1] + ri->black[2]) >> 1) - 1) * 256;
    c->clip_q8[2] = ((int64_t)ri->white - ri->black[3] - 1) * 256;
    c->clip_g[0] = 2 * ((int32_t)ri->white - ri->black[0]);
    c->clip_g[1] = (int32_t)ri->white - ri->black[1];
    c->clip_g[2] = (int32_t)ri->white - ri->black[2];
    c->clip_g[3] = 2 * ((int32_t)ri->white - ri->black[3]);

    size_t mark = ps_arena_mark(job->arena);
    const mg_plan *pl = &c->pl;
    size_t qg = (size_t)pl->gw * pl->gh, qs = (size_t)pl->sw * pl->shh;
    size_t qb = (size_t)pl->nqr * pl->nqc;
    uint32_t t0 = ps_prof_begin(job);
    MG_ALLOC(c->rcp, uint32_t, 256u * 4u);
    if (pl->tensor) MG_ALLOC(c->slut, uint16_t, 16384u * 2u);
    MG_ALLOC(c->lut, uint16_t, (size_t)pl->classes * MG_LUT_SIZE * 2u);
    MG_ALLOC(c->refbuf, uint16_t, (size_t)pl->ref_rows * pl->W * 2u);
    MG_ALLOC(c->frmbuf, uint16_t, (size_t)pl->frm_rows * pl->W * 2u);
    MG_ALLOC(c->guide, int16_t, qg * MG_GS * 2u);
    MG_ALLOC(c->warp, int16_t, qg * 3u * 2u);
    if (pl->robust) {
        MG_ALLOC(c->vz, uint16_t, qg * 2u);
        MG_ALLOC(c->vn, uint8_t, qg);
        MG_ALLOC(c->veto, uint8_t, qs);
        MG_ALLOC(c->vcnt, uint8_t, qs);
        if (pl->pairs) MG_ALLOC(c->frmbuf2, uint16_t, (size_t)pl->frm_rows * pl->W * 2u);
        MG_ALLOC(c->mu, int16_t, qs * 3u * 2u);
        MG_ALLOC(c->nz, uint32_t, qs * 3u * 4u);
        MG_ALLOC(c->var, uint32_t, qs * 3u * 4u);
        MG_ALLOC(c->hfv, uint32_t, qs * 4u);
        if (pl->local) {
            MG_ALLOC(c->tox, int16_t, (size_t)pl->ngr * pl->nb * 2u);
            MG_ALLOC(c->toy, int16_t, (size_t)pl->ngr * pl->nb * 2u);
            MG_ALLOC(c->tfl, uint8_t, (size_t)pl->ngr * pl->nb);
        }
    }
    MG_ALLOC(c->rpre, uint8_t, qs);
    MG_ALLOC(c->rfin, uint8_t, qb);
    MG_ALLOC(c->cls, uint8_t, qb);
    MG_ALLOC(c->accr, uint16_t, qb * 2u);
    MG_ALLOC(c->grid_dx, int32_t, (size_t)pl->ngr * pl->ncorner * 4u);
    MG_ALLOC(c->grid_dy, int32_t, (size_t)pl->ngr * pl->ncorner * 4u);
    MG_ALLOC(c->cdx, int32_t, (size_t)pl->ncorner * 4u);
    MG_ALLOC(c->cdy, int32_t, (size_t)pl->ncorner * 4u);
    MG_ALLOC(c->acc, uint32_t, (size_t)pl->band_rows * pl->out_w * 6u * 4u);
    MG_ALLOC(c->out, uint16_t, (size_t)MG_CHUNK * pl->out_w * 6u);
    MG_ALLOC(c->mask, uint8_t, (size_t)MG_CHUNK * pl->out_w);
    mg_build_rcp(c->rcp);
    if (c->slut)
        for (uint32_t x = 0; x < 16384u; ++x) c->slut[x] = (uint16_t)ps_isqrt32(x << 8);
    mg_build_lut(c);
    ps_prof_end(job, PS_STAGE_KERNEL, t0);
    if (c->stop) { rc = PS_ERR_CANCELLED; goto done; }
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
    if (!job->band_step) mg_peer_open(c);
    /* An older peer splits each accumulator across chips. It requires the
     * general row layout, even if a failed band must be retried locally. */
    if (c->peer) c->translations = c->planar = 0;
#endif
#if defined(Z72_PIXEL_MERGE_PEER) && defined(Z72_SUBJECT_AF_SLAVE)
    int parallel = job->band_step && merge_post_has_helper();
#else
    int parallel = job->assist && job->hal.yield;
#endif
    if (parallel && pl->band_rows >= 8u)
        c->helper = ps_arena_alloc(job->arena, sizeof(*c) + (size_t)pl->ncorner * 2u * sizeof(int32_t));
    if (c->helper && job->assist && ps_assist_state(job->assist) == PS_ASLEEP)
        __atomic_store_n(&job->assist->state, PS_IDLE, __ATOMIC_RELEASE);
    /* All required buffers have been allocated. The first band can use any
     * remaining scratch for overlaps without raising the arena requirement. */
    if (job->reuse_rows && job->band_step <= 2u && pl->band_rows < pl->out_h) {
        size_t bytes = job->frames * sizeof(*c->overlap);
        c->overlap = ps_arena_alloc(job->arena, bytes);
        if (c->overlap) ps_zero(c->overlap, bytes);
    }

    {
        uint32_t nbands = 0;
        for (uint32_t y = 0; y < pl->out_h; y += pl->band_rows) ++nbands;
        const unsigned step = job->band_step ? job->band_step : 1u;
        const unsigned first = job->band_step ? job->band_first : 0u;
        for (uint32_t b = first; b < nbands; b += step) {
            uint32_t oy = b * pl->band_rows;
            if (mg_cancelled(job)) { rc = PS_ERR_CANCELLED; goto done; }
            c->oy0 = oy;
            c->bh = pl->out_h - oy < pl->band_rows ? pl->out_h - oy : pl->band_rows;
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
            mg_peer_begin_band(c);
#endif
            rc = mg_band(c);
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
            if (rc == MG_PEER_FAILED) {
                mg_peer_close(c);
                c->work = 0;
                rc = mg_band(c);
            }
#endif
            if (rc) goto done;
            if (job->hal.progress)
                job->hal.progress(job->hal.ctx, 400u + ps_udiv32(600u * (b + 1u), nbands));
            if (job->hal.yield) job->hal.yield(job->hal.ctx);
            c->work = 0;
        }
    }
    rc = PS_OK;
done:
#if defined(Z72_PIXEL_MERGE_PEER) && !defined(Z72_SUBJECT_AF_SLAVE)
    mg_peer_close(c);
#endif
    if (job->profile) {
        if (job->arena->peak > job->profile->arena_peak) job->profile->arena_peak = job->arena->peak;
        job->profile->arena_allocations = job->arena->allocations;
    }
    ps_arena_release(job->arena, mark);
    return rc;
}

static int mg_band(mg_ctx *c)
{
    ps_job *job = c->job;
    const mg_plan *pl = &c->pl;
    int rc;

    c->ry0 = (int32_t)(pl->T + (c->oy0 >> pl->sh));
    c->ry1 = (int32_t)(pl->T + ((c->oy0 + c->bh - 1u) >> pl->sh));
    c->qy0 = c->ry0 >> 1;
    c->nqrb = (c->ry1 >> 1) - c->qy0 + 1;
    c->refy0 = 2 * c->qy0 - 4;
    c->m0 = (c->ry0 - 6 - (int32_t)pl->T) >> MG_BLOCK_SHIFT;
    c->ngr_b = ((c->ry1 + 6 - (int32_t)pl->T) >> MG_BLOCK_SHIFT) - c->m0 + 2;
    if (c->ngr_b > (int32_t)pl->ngr) c->ngr_b = (int32_t)pl->ngr;

    /* reference rows, guide, statistics, classes */
    uint32_t t0;
    int translated_ref = (c->translations >> c->ref) & 1u;
    c->band_clip = 0;
    if (!translated_ref) {
        rc = mg_read(c, c->ref, c->refy0, (unsigned)(2 * (c->nqrb + 4)), c->refbuf);
        if (rc) return rc;
        t0 = ps_prof_begin(job);
        c->ref_clip = mg_any_clip(c, c->refbuf, (size_t)(2 * (c->nqrb + 4)) * pl->W, job->info[c->ref].white);
        c->band_clip = c->ref_clip;
        if (pl->tensor || pl->robust) mg_ref_guide(c);
        if (pl->robust) mg_ref_stats(c);
        ps_prof_end(job, PS_STAGE_NORMALIZE, t0);
    }
    t0 = ps_prof_begin(job);
    mg_classes(c);
    ps_prof_end(job, PS_STAGE_KERNEL, t0);
    if (c->stop) return PS_ERR_CANCELLED;

    t0 = ps_prof_begin(job);
    for (uint32_t i = 0; i < c->bh; ++i) {
        if (mg_poll(c, pl->out_w * MG_W_ZERO)) break;
        ps_zero(c->acc + (size_t)i * pl->out_w * 6u,
                c->planar ? ((size_t)pl->out_w * 3u + MG_DEN) * 4u + pl->out_w
                          : (size_t)pl->out_w * 6u * 4u);
    }
    ps_zero(c->accr, (size_t)c->nqrb * pl->nqc * 2u);
    if (c->vcnt) ps_zero(c->vcnt, (size_t)pl->sw * pl->shh);
    ps_prof_end(job, PS_STAGE_ACCUMULATE, t0);
    if (c->stop) return PS_ERR_CANCELLED;

    for (unsigned oi = 0; oi + 1u < c->valid; ++oi) {
        unsigned n = c->order[oi];
        if (mg_cancelled(job)) return PS_ERR_CANCELLED;
        if ((c->translations >> n) & 1u) {
            rc = mg_translation(c, n);
            if (rc) return rc;
            continue;
        }
        unsigned m = c->partner[n];
        int pair = m != MG_NONE && m != c->ref;     /* both frames of the pair in memory */
        mg_view vw[2];
        uint16_t *bufs[2] = { c->frmbuf, c->frmbuf2 };
        for (int k = 0; k < 1 + pair; ++k) {
            unsigned fn = k ? m : n;
            int32_t fy0 = (c->ry0 - 8 + c->dmin[fn]) & ~1;
            int32_t need_end = c->ry1 + 10 + c->dmax[fn];
            uint32_t rows = (uint32_t)(need_end - fy0 + 1);
            if (rows > pl->frm_rows) rows = pl->frm_rows;
            rc = mg_read(c, fn, fy0, rows, bufs[k]);
            if (rc) return rc;
            mg_gain(c, fn, bufs[k], fy0, rows);
            vw[k].buf = bufs[k];
            vw[k].y0 = fy0;
            vw[k].lo = fy0 < 0 ? 0 : fy0;
            vw[k].hi = fy0 + (int32_t)rows;
            if (vw[k].hi > (int32_t)pl->H) vw[k].hi = (int32_t)pl->H;
            vw[k].black = job->info[fn].black;
            vw[k].f = &job->field[fn];
            vw[k].clip = vw[k].hi > vw[k].lo &&
                         mg_any_clip(c, bufs[k] + (size_t)(vw[k].lo - fy0) * pl->W,
                                     (size_t)(vw[k].hi - vw[k].lo) * pl->W, job->info[fn].white);
            if (c->stop) return PS_ERR_CANCELLED;
        }
        t0 = ps_prof_begin(job);
        if (pair) {
            mg_veto(c, &vw[0], &vw[1]);
        } else if (m == c->ref) {
            mg_view vr;
            vr.buf = c->refbuf;
            vr.y0 = c->refy0;
            vr.lo = c->refy0 < 0 ? 0 : c->refy0;
            vr.hi = c->refy0 + 2 * (c->nqrb + 4);
            if (vr.hi > (int32_t)pl->H) vr.hi = (int32_t)pl->H;
            vr.black = job->info[c->ref].black;
            vr.f = 0;
            vr.clip = c->ref_clip;
            mg_veto(c, &vr, &vw[0]);
            for (size_t i = 0; i < (size_t)pl->sw * pl->shh; ++i) c->vcnt[i] = (uint8_t)(c->vcnt[i] + c->veto[i]);
        } else if (c->veto) {
            ps_zero(c->veto, (size_t)pl->sw * pl->shh);
        }
        ps_prof_end(job, PS_STAGE_ROBUST, t0);
        if (c->stop) return PS_ERR_CANCELLED;

        for (int k = 0; k < 1 + pair; ++k) {
            unsigned fn = k ? m : n;
            const ps_field *f = &job->field[fn];
            c->frmbuf = bufs[k];
            c->fy0 = vw[k].y0;
            c->lo = vw[k].lo;
            c->hi = vw[k].hi;
            c->frm_clip = vw[k].clip;
            c->band_clip |= vw[k].clip;
            c->tact = 0;                         /* the tile offsets are the previous frame's */

            t0 = ps_prof_begin(job);
            mg_grid(c, f);                       /* field interpolation + warp: applying the alignment */
            mg_warp(c, fn);
            ps_prof_end(job, PS_STAGE_ALIGN, t0);
            t0 = ps_prof_begin(job);
            mg_robust(c, fn, f);
            if (pl->local && mg_local(c, fn, f)) {
                c->tact = 1;
                mg_warp(c, fn);
                mg_robust(c, fn, f);
            }
            mg_rmin(c);
            ps_prof_end(job, PS_STAGE_ROBUST, t0);

            t0 = ps_prof_begin(job);
            rc = mg_accumulate(c, fn);
            ps_prof_end(job, PS_STAGE_ACCUMULATE, t0);
            if (rc) {
                c->frmbuf = bufs[0];
                return rc;
            }
        }
        c->frmbuf = bufs[0];
        if (pair) ++oi;
    }

    if (mg_cancelled(job)) return PS_ERR_CANCELLED;
    if (translated_ref) {
        rc = mg_translation(c, c->ref);
        return rc ? rc : mg_emit(c);
    }
    t0 = ps_prof_begin(job);
    rc = mg_accumulate(c, c->ref);
    ps_prof_end(job, PS_STAGE_ACCUMULATE, t0);
    if (rc) return rc;

    return mg_emit(c);
}
