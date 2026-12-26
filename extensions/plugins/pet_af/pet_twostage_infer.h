/* SPDX-License-Identifier: MIT */
/* Gen4 Unified Cat/Dog Two-Stage Pure-Integer Inference Engine.
 *
 * Matches bird_twostage (PR #45) architecture & operators:
 *   - Stage 1 (31,996 params, 3.18 M MACs): 8ch S8 (48x32) -> 12ch dense [body(5), head(4), small(3)]
 *   - Stage 2 (10,910 params, 0.76 M MACs): tight 48x48 ROI -> 24x24x4 unshuffle -> 10ch [head(4), eyeL(3), eyeR(3)]
 *   - Strictly disjoint-lifetime union BSS: S1 (218,112 B) vs S2+roi48 (63,360 B)
 *   - Strict S1+S2 joint gating (never runs S2 on full frame when S1 fails!)
 *   - Zero float, zero libm, zero heap, zero __aeabi_*
 */
#ifndef Z72_PET_TWOSTAGE_INFER_H
#define Z72_PET_TWOSTAGE_INFER_H

#include <stdint.h>
#include "subject_af_types.h"
#include "../bird_af/bird_twostage_conv.h"
#include "pet_twostage_s1_weights.h"
#include "pet_twostage_s2_weights.h"

enum {
    PET_TS_FRAME_W = 384,
    PET_TS_FRAME_H = 256,
    PET_TS_S8_W    = 48,
    PET_TS_S8_H    = 32,
    PET_TS_P3_N    = 48 * 32,
    PET_TS_P4_N    = 24 * 16,
    PET_TS_P5_N    = 12 * 8,
    PET_TS_S2_P1_N = 24 * 24,
    PET_TS_S2_P2_N = 12 * 12,
    PET_TS_S2_P3_N = 6 * 6
};

struct pet_ts_gates {
    int32_t s1_head_roi_q9;     /* Minimum S1 head score to trigger tight 48x48 S2 ROI */
    int32_t s1_small_roi_q9;    /* Minimum S1 small-head score fallback */
    int32_t joint_w1_q8;        /* Joint weight on S1 head Q9 */
    int32_t joint_w2_q8;        /* Joint weight on S2 mean-eye Q9 */
    int32_t joint_gate_q9;      /* Final S1+S2 joint display/AF threshold */
    int32_t s2_eye_lock_q9;     /* Enter dual-eye lock threshold */
    int32_t s2_eye_hold_q9;     /* Hold dual-eye lock hysteresis threshold */
    int32_t s2_eye_head_dist_q8;/* Max eye-to-head-center distance as Q8 ratio of head_side (243 ~= 0.95x) */
};

/* Calibrated from Gen4 S1 v7/v8 Q9 sweep (head=-400, small=+100 -> COCO s_only FPR 4.2-4.4%). */
static const struct pet_ts_gates pet_ts_default_gates = {
    -400,  /* s1_head_roi_q9 (was -900 on v6 ROI; v7/v8 full-frame sits ~380 LSB higher) */
     100,  /* s1_small_roi_q9 (was -500 which leaked 45% COCO; +100 aligns with bird_twostage +150) */
     140,  /* joint_w1_q8 */
     116,  /* joint_w2_q8 */
    -140,  /* joint_gate_q9 (was -260 in r3) */
     280,  /* s2_eye_lock_q9 (enter lock, guarded by min inter-eye distance) */
     180,  /* s2_eye_hold_q9 (Schmitt hysteresis hold threshold to prevent twitching) */
     243   /* s2_eye_head_dist_q8 (max eye-to-head-center distance ~= 0.95 * head_side) */
};

struct pet_ts_result {
    int32_t s1_head_q9;
    int32_t s2_eye_l_q9;
    int32_t s2_eye_r_q9;
    int32_t joint_q9;
    int32_t head_x, head_y, head_side;
    int32_t eye_lx, eye_ly;
    int32_t eye_rx, eye_ry;
    int     eye_lock;
    int     accepted;
};

/* Disjoint-lifetime union BSS: max(218,112 B, 63,360 B) = 218,112 B (0 heap). */
static _Alignas(4) union {
    struct {
        int16_t p3[PET_TS_P3_N * 20];
        int16_t p4[PET_TS_P4_N * 32];
        int16_t p5[PET_TS_P5_N * 48];
        int16_t scratch0[PET_TS_P3_N * 20];
        int16_t scratch1[PET_TS_P3_N * 8];
        int16_t out[PET_TS_P3_N * 12];
    } s1;
    struct {
        int16_t p1[PET_TS_S2_P1_N * 12];
        int16_t p2[PET_TS_S2_P2_N * 24];
        int16_t p3[PET_TS_S2_P3_N * 48];
        int16_t scratch0[PET_TS_S2_P1_N * 12];
        int16_t scratch1[PET_TS_S2_P1_N * 12];
        int16_t out[PET_TS_S2_P1_N * 12];
        uint8_t roi48[48 * 48];
    } s2;
} pet_ts_buf;

static inline int32_t pet_ts_sigmoid_q8(int32_t x_q9)
{
    static const uint16_t lut[65] = {
          5,   5,   6,   7,   8,   8,  10,  11,  12,  14,  15,  17,  19,  22,  24,  27,
         31,  34,  38,  42,  47,  52,  57,  63,  69,  75,  82,  89,  97, 104, 112, 120,
        128, 136, 144, 152, 159, 167, 174, 181, 187, 193, 199, 204, 209, 214, 218, 222,
        225, 229, 232, 234, 237, 239, 241, 242, 244, 245, 246, 248, 248, 249, 250, 251,
        251
    };
    int32_t xc = bird_ts_clamp(x_q9, -2048, 2048) + 2048;
    int32_t idx = xc >> 6;
    int32_t rem = xc & 63;
    int32_t v0 = (int32_t)lut[idx];
    if (rem == 0) return v0;
    return (v0 * (64 - rem) + (int32_t)lut[idx + 1] * rem + 32) >> 6;
}

static inline int32_t pet_ts_extent(int32_t log_s_q9)
{
    static const uint16_t lut[25] = {
        1, 1, 2, 2, 3, 4, 5, 6, 8, 10, 13, 17, 22, 28, 36, 46, 59, 76, 97, 125, 161, 206, 265, 340, 437
    };
    int32_t at = bird_ts_clamp(log_s_q9 + 1024, 0, 3072);
    int32_t idx = at >> 7;
    int32_t rem = at & 127;
    int32_t v0 = (int32_t)lut[idx];
    if (rem == 0) return v0;
    return (v0 * (128 - rem) + (int32_t)lut[idx + 1] * rem + 64) >> 7;
}

#if defined(__arm__)
static inline unsigned pet_ts_byte_reduce(bird_word value, int maximum)
{
    unsigned res = value & 255u;
    for (unsigned s = 8u; s < 32u; s += 8u) {
        unsigned b = (value >> s) & 255u;
        res = maximum ? (b > res ? b : res) : (b < res ? b : res);
    }
    return res;
}
#endif

static inline void pet_ts_s8_input(const uint8_t *frame, int16_t *dst)
{
    for (unsigned y = 0; y < PET_TS_S8_H; ++y) {
        for (unsigned x = 0; x < PET_TS_S8_W; ++x) {
            const uint8_t *p = frame + (8u * y) * PET_TS_FRAME_W + 8u * x;
            int16_t *out = dst + (y * PET_TS_S8_W + x) * 8u;
            int q0, q1, q2, q3, hi, lo;
#if defined(__arm__)
            if (!((uintptr_t)frame & 3u)) {
                bird_word vlo = 0xffffffffu, vhi = 0u;
                int qs[4];
                for (unsigned i = 0u; i < 4u; ++i) {
                    const uint8_t *q = p + (i >> 1u) * (4u * PET_TS_FRAME_W) + (i & 1u) * 4u;
                    unsigned total = 0u;
                    for (unsigned yy = 0u; yy < 4u; ++yy) {
                        bird_word v = *(const bird_word *)(q + yy * PET_TS_FRAME_W), tmp;
                        __asm__("usada8 %[total], %[val], %[zero], %[total]\n\t"
                                "usub8  %[tmp], %[val], %[lo]\n\t"
                                "sel    %[lo], %[lo], %[val]\n\t"
                                "usub8  %[tmp], %[val], %[hi]\n\t"
                                "sel    %[hi], %[val], %[hi]"
                                : [total] "+&r"(total), [lo] "+&r"(vlo), [hi] "+&r"(vhi), [tmp] "=&r"(tmp)
                                : [val] "r"(v), [zero] "r"(0u) : "cc");
                    }
                    qs[i] = (int)(total >> 2u) - 512;
                }
                q0 = qs[0]; q1 = qs[1]; q2 = qs[2]; q3 = qs[3];
                lo = (int)pet_ts_byte_reduce(vlo, 0);
                hi = (int)pet_ts_byte_reduce(vhi, 1);
            } else
#endif
            {
                unsigned ulo = 255u, uhi = 0u;
                int qs[4];
                for (unsigned i = 0u; i < 4u; ++i) {
                    const uint8_t *q = p + (i >> 1u) * (4u * PET_TS_FRAME_W) + (i & 1u) * 4u;
                    unsigned sum = 0u;
                    for (unsigned yy = 0u; yy < 4u; ++yy) {
                        const uint8_t *row = q + yy * PET_TS_FRAME_W;
                        for (unsigned xx = 0u; xx < 4u; ++xx) {
                            unsigned px = row[xx];
                            sum += px;
                            if (px < ulo) ulo = px;
                            if (px > uhi) uhi = px;
                        }
                    }
                    qs[i] = (int)(sum >> 2u) - 512;
                }
                q0 = qs[0]; q1 = qs[1]; q2 = qs[2]; q3 = qs[3];
                lo = (int)ulo; hi = (int)uhi;
            }
            out[0] = (int16_t)q0;
            out[1] = (int16_t)q1;
            out[2] = (int16_t)q2;
            out[3] = (int16_t)q3;
            out[4] = (int16_t)(4 * (hi - lo));
            out[5] = (int16_t)bird_ts_clamp(((q1 + q3) - (q0 + q2)) >> 1, -512, 511);
            out[6] = (int16_t)bird_ts_clamp(((q2 + q3) - (q0 + q1)) >> 1, -512, 511);
            out[7] = (int16_t)bird_ts_clamp(((q0 + q1 + q2 + q3) >> 2) + 512 - 4 * lo, 0, 1020);
        }
    }
}

static inline void pet_ts_stage1_infer(const uint8_t *frame)
{
    const struct bird_ts_layer *L = pet_ts_s1_layers;
    pet_ts_s8_input(frame, pet_ts_buf.s1.scratch0);

    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.scratch1, 48u, 32u, &L[0], 1);
    bird_ts_conv_dw(pet_ts_buf.s1.scratch1, pet_ts_buf.s1.scratch0, 48u, 32u, &L[1]);
    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.p3,       48u, 32u, &L[2], 1);

    bird_ts_conv_dw(pet_ts_buf.s1.p3,       pet_ts_buf.s1.scratch0, 48u, 32u, &L[3]);
    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.p4,       24u, 16u, &L[4], 1);

    bird_ts_conv_dw(pet_ts_buf.s1.p4,       pet_ts_buf.s1.scratch0, 24u, 16u, &L[5]);
    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.p5,       12u,  8u, &L[6], 1);

    bird_ts_conv_dw(pet_ts_buf.s1.p5,       pet_ts_buf.s1.scratch0, 12u,  8u, &L[7]);
    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.scratch1, 12u,  8u, &L[8], 1);
    bird_ts_conv_pw(pet_ts_buf.s1.scratch1, pet_ts_buf.s1.scratch0, 12u,  8u, &L[9], 1);
    bird_ts_add_sat(pet_ts_buf.s1.p5,       pet_ts_buf.s1.scratch0, PET_TS_P5_N * 48u);

    bird_ts_conv_dw(pet_ts_buf.s1.p5,       pet_ts_buf.s1.scratch0, 12u,  8u, &L[10]);
    bird_ts_conv_pw_tiled(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.scratch1, 6u, 4u, &L[11], 1);
    bird_ts_conv_pw_tiled(pet_ts_buf.s1.scratch1, pet_ts_buf.s1.scratch0, 6u, 4u, &L[12], 1);
    bird_ts_conv_pw_tiled(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.scratch1, 6u, 4u, &L[13], 1);
    bird_ts_upadd_sat(pet_ts_buf.s1.p5, pet_ts_buf.s1.scratch1, 12u, 8u, 48u);

    bird_ts_conv_pw(pet_ts_buf.s1.p5,       pet_ts_buf.s1.scratch0, 12u,  8u, &L[14], 1);
    bird_ts_upadd_sat(pet_ts_buf.s1.p4, pet_ts_buf.s1.scratch0, 24u, 16u, 32u);
    bird_ts_conv_dw(pet_ts_buf.s1.p4,       pet_ts_buf.s1.scratch0, 24u, 16u, &L[15]);

    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.scratch1, 24u, 16u, &L[16], 1);
    bird_ts_upadd_sat(pet_ts_buf.s1.p3, pet_ts_buf.s1.scratch1, 48u, 32u, 20u);

    bird_ts_conv_dw(pet_ts_buf.s1.p3,       pet_ts_buf.s1.scratch0, 48u, 32u, &L[17]);
    bird_ts_conv_pw(pet_ts_buf.s1.scratch0, pet_ts_buf.s1.out,      48u, 32u, &L[18], 0);
}

static inline void pet_ts_crop_roi_48(const uint8_t *frame, int cx, int cy, int side,
                                      uint8_t *roi_out, int *out_left, int *out_top, int *out_side)
{
    int s = bird_ts_clamp(side, 16, 256);
    int left = bird_ts_clamp(cx - (s >> 1), 0, PET_TS_FRAME_W - s);
    int top  = bird_ts_clamp(cy - (s >> 1), 0, PET_TS_FRAME_H - s);
    int xs[48];
    for (int i = 0; i < 48; ++i) {
        int off = ((2 * i + 1) * s * 683) >> 16;
        if (off >= s) off = s - 1;
        xs[i] = left + off;
    }
    for (int y = 0; y < 48; ++y) {
        int off_y = ((2 * y + 1) * s * 683) >> 16;
        if (off_y >= s) off_y = s - 1;
        const uint8_t *row = frame + (top + off_y) * PET_TS_FRAME_W;
        uint8_t *dst = roi_out + y * 48;
        for (int x = 0; x < 48; ++x)
            dst[x] = row[xs[x]];
    }
    *out_left = left;
    *out_top  = top;
    *out_side = s;
}

static inline void pet_ts_stage2_infer(const uint8_t *roi48)
{
    const struct bird_ts_layer *L = pet_ts_s2_layers;
    for (unsigned y = 0; y < 24u; ++y) {
        const uint8_t *r0 = roi48 + (2u * y) * 48u;
        const uint8_t *r1 = r0 + 48u;
        int16_t *out = pet_ts_buf.s2.scratch0 + y * 24u * 4u;
        for (unsigned x = 0; x < 24u; ++x) {
            unsigned x2 = 2u * x;
            out[4u * x + 0u] = (int16_t)(4 * ((int)r0[x2]      - 128));
            out[4u * x + 1u] = (int16_t)(4 * ((int)r0[x2 + 1u] - 128));
            out[4u * x + 2u] = (int16_t)(4 * ((int)r1[x2]      - 128));
            out[4u * x + 3u] = (int16_t)(4 * ((int)r1[x2 + 1u] - 128));
        }
    }
    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.scratch1, 24u, 24u, &L[0], 1);
    bird_ts_conv_dw(pet_ts_buf.s2.scratch1, pet_ts_buf.s2.scratch0, 24u, 24u, &L[1]);
    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.p1,       24u, 24u, &L[2], 1);

    bird_ts_conv_dw(pet_ts_buf.s2.p1,       pet_ts_buf.s2.scratch0, 24u, 24u, &L[3]);
    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.p2,       12u, 12u, &L[4], 1);

    bird_ts_conv_dw(pet_ts_buf.s2.p2,       pet_ts_buf.s2.scratch0, 12u, 12u, &L[5]);
    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.p3,        6u,  6u, &L[6], 1);

    bird_ts_conv_dw(pet_ts_buf.s2.p3,       pet_ts_buf.s2.scratch0,  6u,  6u, &L[7]);
    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.scratch1,  6u,  6u, &L[8], 1);
    bird_ts_conv_pw(pet_ts_buf.s2.scratch1, pet_ts_buf.s2.scratch0,  6u,  6u, &L[9], 1);
    bird_ts_add_sat(pet_ts_buf.s2.p3,       pet_ts_buf.s2.scratch0, PET_TS_S2_P3_N * 48u);

    bird_ts_conv_pw(pet_ts_buf.s2.p3,       pet_ts_buf.s2.scratch0,  6u,  6u, &L[10], 1);
    bird_ts_upadd_sat(pet_ts_buf.s2.p2,     pet_ts_buf.s2.scratch0, 12u, 12u, 24u);
    bird_ts_conv_dw(pet_ts_buf.s2.p2,       pet_ts_buf.s2.scratch0, 12u, 12u, &L[11]);

    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.scratch1, 12u, 12u, &L[12], 1);
    bird_ts_upadd_sat(pet_ts_buf.s2.p1,     pet_ts_buf.s2.scratch1, 24u, 24u, 12u);
    bird_ts_conv_dw(pet_ts_buf.s2.p1,       pet_ts_buf.s2.scratch0, 24u, 24u, &L[13]);

    bird_ts_conv_pw(pet_ts_buf.s2.scratch0, pet_ts_buf.s2.out,      24u, 24u, &L[14], 0);
}

/* Pure-integer local 3x3 peak soft-argmax refinement with optional exclusion disc (returns frame px coords + peak Q9). */
static inline int32_t pet_ts_decode_eye_local3x3(const int16_t *map_hwc12, int ch,
                                                 int left, int top, int side,
                                                 int excl_x, int excl_y, int excl_r2,
                                                 int32_t *out_x, int32_t *out_y,
                                                 int *out_bx, int *out_by)
{
    int32_t best = -32768;
    int bx = 12, by = 12;
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 24; ++x) {
            if (excl_r2 > 0) {
                int ex = x - excl_x;
                int ey = y - excl_y;
                if (ex * ex + ey * ey < excl_r2) continue;
            }
            int32_t v = map_hwc12[(y * 24 + x) * 12 + ch];
            if (v > best) { best = v; bx = x; by = y; }
        }
    }
    int32_t wsum = 0, xsum = 0, ysum = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        int yy = by + dy;
        if (yy < 0 || yy >= 24) continue;
        for (int dx = -1; dx <= 1; ++dx) {
            int xx = bx + dx;
            if (xx < 0 || xx >= 24) continue;
            int32_t d = map_hwc12[(yy * 24 + xx) * 12 + ch] - best + 1024;
            int32_t w = d > 0 ? (d >> 2) : 0;
            wsum += w;
            xsum += w * (2 * xx + 1);
            ysum += w * (2 * yy + 1);
        }
    }
    /* Division-free integer reciprocal for 3x3 weighted centroid (0 __aeabi_idiv). */
    int32_t nx_48 = (2 * bx + 1);
    int32_t ny_48 = (2 * by + 1);
    if (wsum > 0) {
        int32_t qx = 0, qy = 0, remx = xsum, remy = ysum;
        for (int s = 5; s >= 0; --s) {
            int32_t d = wsum << s;
            if (remx >= d) { remx -= d; qx |= (1 << s); }
            if (remy >= d) { remy -= d; qy |= (1 << s); }
        }
        nx_48 = qx;
        ny_48 = qy;
    }
    /* Division-free: side * n / 48 ~= (side * n * 1365) >> 16 */
    *out_x = bird_ts_clamp(left + (((nx_48 * side) * 1365 + 32768) >> 16), 0, PET_TS_FRAME_W - 1);
    *out_y = bird_ts_clamp(top  + (((ny_48 * side) * 1365 + 32768) >> 16), 0, PET_TS_FRAME_H - 1);
    if (out_bx) *out_bx = bx;
    if (out_by) *out_by = by;
    return best;
}

/* Complete Gen4 two-stage inference with ROI-aware S1 peak selection & strict S1+S2 joint gating. */
static inline int pet_ts_run(const uint8_t *frame,
                             const struct z72_subject_af_roi *roi,
                             const struct pet_ts_gates *g,
                             struct pet_ts_result *res)
{
    res->s1_head_q9 = -32768;
    res->s2_eye_l_q9 = -32768;
    res->s2_eye_r_q9 = -32768;
    res->joint_q9 = -32768;
    res->eye_lock = 0;
    res->accepted = 0;

    pet_ts_stage1_infer(frame);

    int32_t h_best = -32768, s_best = -32768;
    int32_t hx = 192, hy = 128, hs = 64;
    int32_t sx = 192, sy = 128;
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 48; ++x) {
            const int16_t *cell = pet_ts_buf.s1.out + (y * 48 + x) * 12;
            if (cell[5] > h_best) {
                int32_t cx = (x << 3) + ((pet_ts_sigmoid_q8(cell[6]) + 16) >> 5);
                int32_t cy = (y << 3) + ((pet_ts_sigmoid_q8(cell[7]) + 16) >> 5);
                if (!roi || z72_subject_af_contains(roi, (unsigned)bird_ts_clamp(cx, 0, PET_TS_FRAME_W - 1),
                                                    (unsigned)bird_ts_clamp(cy, 0, PET_TS_FRAME_H - 1))) {
                    h_best = cell[5];
                    hx = cx;
                    hy = cy;
                    int32_t hw = pet_ts_extent(cell[3]);
                    int32_t hh = pet_ts_extent(cell[4]);
                    hs = bird_ts_clamp(hw > hh ? hw : hh, 16, 224);
                }
            }
            if (cell[9] > s_best) {
                int32_t cx = (x << 3) + 4;
                int32_t cy = (y << 3) + 4;
                if (!roi || z72_subject_af_contains(roi, (unsigned)cx, (unsigned)cy)) {
                    s_best = cell[9];
                    sx = cx;
                    sy = cy;
                }
            }
        }
    }

    int use_small = (h_best < g->s1_head_roi_q9 && s_best >= g->s1_small_roi_q9);
    int32_t s1_score = use_small ? s_best : h_best;
    int32_t roi_cx = use_small ? sx : hx;
    int32_t roi_cy = use_small ? sy : hy;
    int32_t roi_s  = use_small ? 48 : ((hs * 1178) >> 10); /* ~1.15x */

    res->s1_head_q9 = s1_score;
    res->head_x = roi_cx;
    res->head_y = roi_cy;
    res->head_side = roi_s;

    /* STRICT S1+S2 JOINT GATE: abort immediately if S1 sees no plausible pet head! */
    if (s1_score < (use_small ? g->s1_small_roi_q9 : g->s1_head_roi_q9))
        return 0;

    int left = 0, top = 0, side = 48;
    pet_ts_crop_roi_48(frame, roi_cx, roi_cy, roi_s, pet_ts_buf.s2.roi48, &left, &top, &side);
    pet_ts_stage2_infer(pet_ts_buf.s2.roi48);

    int lbx = 12, lby = 12, rbx = 12, rby = 12;
    int32_t el_q9 = pet_ts_decode_eye_local3x3(pet_ts_buf.s2.out, 4, left, top, side,
                                                 0, 0, 0, &res->eye_lx, &res->eye_ly, &lbx, &lby);
    int32_t er_q9 = pet_ts_decode_eye_local3x3(pet_ts_buf.s2.out, 7, left, top, side,
                                                 0, 0, 0, &res->eye_rx, &res->eye_ry, &rbx, &rby);

    /* Minimum inter-eye distance & overlap suppression: prevent both channels from collapsing onto one eye. */
    int32_t min_dist = bird_ts_clamp(roi_s >> 2, 10, 48);
    int32_t min_d2 = min_dist * min_dist;
    int32_t dx = res->eye_lx - res->eye_rx;
    int32_t dy = res->eye_ly - res->eye_ry;
    int32_t d2 = dx * dx + dy * dy;
    if (d2 < min_d2) {
        /* Suppress weaker eye inside a 5-cell disc (~21% of S2 ROI) around stronger eye peak and retry. */
        const int excl_r2 = 25;
        if (el_q9 >= er_q9) {
            int32_t r2_x = 0, r2_y = 0;
            int32_t r2_q9 = pet_ts_decode_eye_local3x3(pet_ts_buf.s2.out, 7, left, top, side,
                                                       lbx, lby, excl_r2, &r2_x, &r2_y, &rbx, &rby);
            if (r2_q9 > -32768) {
                res->eye_rx = r2_x;
                res->eye_ry = r2_y;
                er_q9 = r2_q9;
            }
        } else {
            int32_t l2_x = 0, l2_y = 0;
            int32_t l2_q9 = pet_ts_decode_eye_local3x3(pet_ts_buf.s2.out, 4, left, top, side,
                                                       rbx, rby, excl_r2, &l2_x, &l2_y, &lbx, &lby);
            if (l2_q9 > -32768) {
                res->eye_lx = l2_x;
                res->eye_ly = l2_y;
                el_q9 = l2_q9;
            }
        }
        dx = res->eye_lx - res->eye_rx;
        dy = res->eye_ly - res->eye_ry;
        d2 = dx * dx + dy * dy;
    }
    /* Also require both eyes within s2_eye_head_dist_q8 (Q8 ratio of head_side) of head center. */
    int32_t max_eh = (res->head_side * g->s2_eye_head_dist_q8) >> 8;
    int32_t max_eh_d2 = max_eh * max_eh;
    int32_t lhx = res->eye_lx - res->head_x, lhy = res->eye_ly - res->head_y;
    int32_t rhx = res->eye_rx - res->head_x, rhy = res->eye_ry - res->head_y;
    int eye_in_head = (lhx * lhx + lhy * lhy <= max_eh_d2) && (rhx * rhx + rhy * rhy <= max_eh_d2);
    int eye_geom_ok = (d2 >= min_d2) && eye_in_head;
    int32_t mean_eye_q9 = (el_q9 + er_q9) >> 1;

    res->s2_eye_l_q9 = el_q9;
    res->s2_eye_r_q9 = er_q9;
    res->joint_q9 = (g->joint_w1_q8 * s1_score + g->joint_w2_q8 * mean_eye_q9) >> 8;

    /* Schmitt-trigger hysteresis + temporal eye-pair smoothing to suppress lock twitch/jitter. */
    static struct {
        int locked;
        int miss;
        int32_t lx, ly, rx, ry;
    } pet_ts_eye_state;

    if (res->joint_q9 < g->joint_gate_q9) {
        if (++pet_ts_eye_state.miss > 2) {
            pet_ts_eye_state.locked = 0;
            pet_ts_eye_state.miss = 0;
        }
        return 0;
    }

    res->accepted = 1;
    int32_t lock_thr = pet_ts_eye_state.locked ? g->s2_eye_hold_q9 : g->s2_eye_lock_q9;
    if (eye_geom_ok && mean_eye_q9 >= lock_thr) {
        if (pet_ts_eye_state.locked) {
            /* Apply gentle EMA (3/4 prev + 1/4 cur) with 2px deadband on eye coords while holding lock. */
            int32_t dlx = res->eye_lx - pet_ts_eye_state.lx;
            int32_t dly = res->eye_ly - pet_ts_eye_state.ly;
            int32_t drx = res->eye_rx - pet_ts_eye_state.rx;
            int32_t dry = res->eye_ry - pet_ts_eye_state.ry;
            if (dlx * dlx + dly * dly <= 900 && drx * drx + dry * dry <= 900) {
                res->eye_lx = (dlx >= -2 && dlx <= 2) ? pet_ts_eye_state.lx : ((3 * pet_ts_eye_state.lx + res->eye_lx + 2) >> 2);
                res->eye_ly = (dly >= -2 && dly <= 2) ? pet_ts_eye_state.ly : ((3 * pet_ts_eye_state.ly + res->eye_ly + 2) >> 2);
                res->eye_rx = (drx >= -2 && drx <= 2) ? pet_ts_eye_state.rx : ((3 * pet_ts_eye_state.rx + res->eye_rx + 2) >> 2);
                res->eye_ry = (dry >= -2 && dry <= 2) ? pet_ts_eye_state.ry : ((3 * pet_ts_eye_state.ry + res->eye_ry + 2) >> 2);
            }
        }
        pet_ts_eye_state.locked = 1;
        pet_ts_eye_state.miss = 0;
        pet_ts_eye_state.lx = res->eye_lx;
        pet_ts_eye_state.ly = res->eye_ly;
        pet_ts_eye_state.rx = res->eye_rx;
        pet_ts_eye_state.ry = res->eye_ry;
        res->eye_lock = 1;
    } else if (++pet_ts_eye_state.miss > 2) {
        pet_ts_eye_state.locked = 0;
        pet_ts_eye_state.miss = 0;
    }
    return 1;
}

#endif /* Z72_PET_TWOSTAGE_INFER_H */
