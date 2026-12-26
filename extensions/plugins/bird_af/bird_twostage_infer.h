/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_TWOSTAGE_INFER_H
#define Z72_BIRD_TWOSTAGE_INFER_H

#include <stdint.h>
#include "subject_af_peer.h"
#include "bird_twostage_conv.h"
#include "bird_twostage_stage1_weights.h"
#include "bird_twostage_stage2_weights.h"

enum {
    BIRD_TS_FRAME_W = 384,
    BIRD_TS_FRAME_H = 256,
    BIRD_TS_S8_W    = 48,
    BIRD_TS_S8_H    = 32,
    BIRD_TS_P3_N    = 48 * 32,
    BIRD_TS_P4_N    = 24 * 16,
    BIRD_TS_P5_N    = 12 * 8,
    BIRD_TS_S2_P1_N = 24 * 24,
    BIRD_TS_S2_P2_N = 12 * 12,
    BIRD_TS_S2_P3_N = 6 * 6
};

struct bird_ts_gates {
    int32_t s1_prefilter_q9;
    int32_t s1_head_roi_q9;
    int32_t s1_small_gate_q9;
    int32_t joint_w1_q8;
    int32_t joint_w2_q8;
    int32_t joint_gate_q9;
    int32_t s2_head_gate_q9;
    int32_t s2_eye_gate_q9;
    int32_t s2_eye_vis_q9;
    int32_t s2_eye_head_dist_q8;
};

/* Operating point aligned to <= 5% cross-domain FPR (-463). */
static const struct bird_ts_gates bird_ts_gates = {
    -1280, -690, 150,
    128, 128, -463,
    -1245, -532, -124,
    243
};

struct bird_ts_s1_dec {
    int32_t body_x_q4, body_y_q4, body_w_i, body_h_i, body_score;
    int32_t head_x_q4, head_y_q4, head_side_i, head_score;
    int32_t bhead_x_q4, bhead_y_q4, bhead_side_i, bhead_score;
    int32_t small_x_q4, small_y_q4, small_score;
};

struct bird_ts_roi_req {
    int32_t cx, cy, side;
};

struct bird_ts_s2_dec {
    int32_t head_x_q4, head_y_q4, head_side_q4, head_score;
    int32_t eye_x_q4, eye_y_q4, eye_score, eye_vis;
};

/* Stage 1 (218,112 B) and Stage 2 + roi48 (63,360 B) have strictly disjoint lifetimes. */
static _Alignas(4) union {
    struct {
        int16_t p3[BIRD_TS_P3_N * 20];
        int16_t p4[BIRD_TS_P4_N * 32];
        int16_t p5[BIRD_TS_P5_N * 48];
        int16_t scratch0[BIRD_TS_P3_N * 20];
        int16_t scratch1[BIRD_TS_P3_N * 8];
        int16_t out[BIRD_TS_P3_N * 12];
    } s1;
    struct {
        int16_t p1[BIRD_TS_S2_P1_N * 12];
        int16_t p2[BIRD_TS_S2_P2_N * 24];
        int16_t p3[BIRD_TS_S2_P3_N * 48];
        int16_t scratch0[BIRD_TS_S2_P1_N * 12];
        int16_t scratch1[BIRD_TS_S2_P1_N * 12];
        int16_t out[BIRD_TS_S2_P1_N * 8];
        uint8_t roi48[48 * 48];
    } s2;
} bird_ts_buf;

#if defined(__arm__)
static inline unsigned bird_ts_byte_reduce(bird_word value, int maximum)
{
    unsigned res = value & 255u;
    for (unsigned s = 8u; s < 32u; s += 8u) {
        unsigned b = (value >> s) & 255u;
        res = maximum ? (b > res ? b : res) : (b < res ? b : res);
    }
    return res;
}
#endif

static inline void bird_ts_s8_input(const uint8_t *frame, int16_t *dst)
{
    for (unsigned y = 0; y < BIRD_TS_S8_H; ++y) {
        for (unsigned x = 0; x < BIRD_TS_S8_W; ++x) {
            const uint8_t *p = frame + (8u * y) * BIRD_TS_FRAME_W + 8u * x;
            int16_t *out = dst + (y * BIRD_TS_S8_W + x) * 8u;
            int q0, q1, q2, q3, hi, lo;
#if defined(__arm__)
            if (!((uintptr_t)frame & 3u)) {
                bird_word vlo = 0xffffffffu, vhi = 0u;
                int qs[4];
                for (unsigned i = 0; i < 4u; ++i) {
                    const uint8_t *q = p + (i >> 1u) * (4u * BIRD_TS_FRAME_W) + (i & 1u) * 4u;
                    unsigned total = 0u;
                    for (unsigned yy = 0; yy < 4u; ++yy) {
                        bird_word v = *(const bird_word *)(q + yy * BIRD_TS_FRAME_W), tmp;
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
                lo = (int)bird_ts_byte_reduce(vlo, 0);
                hi = (int)bird_ts_byte_reduce(vhi, 1);
            } else
#endif
            {
                unsigned ulo = 255u, uhi = 0u;
                int qs[4];
                for (unsigned i = 0; i < 4u; ++i) {
                    const uint8_t *q = p + (i >> 1u) * (4u * BIRD_TS_FRAME_W) + (i & 1u) * 4u;
                    unsigned sum = 0u;
                    for (unsigned yy = 0; yy < 4u; ++yy) {
                        for (unsigned xx = 0; xx < 4u; ++xx) {
                            unsigned px = q[yy * BIRD_TS_FRAME_W + xx];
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

static inline void bird_ts_stage1_infer(const uint8_t *frame)
{
    const struct bird_ts_layer *L = bird_ts_s1_layers;

    bird_ts_s8_input(frame, bird_ts_buf.s1.scratch0);

    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.scratch1, 48u, 32u, &L[0], 1);
    bird_ts_conv_dw(bird_ts_buf.s1.scratch1, bird_ts_buf.s1.scratch0, 48u, 32u, &L[1]);
    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.p3,       48u, 32u, &L[2], 1);

    bird_ts_conv_dw(bird_ts_buf.s1.p3,       bird_ts_buf.s1.scratch0, 48u, 32u, &L[3]);
    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.p4,       24u, 16u, &L[4], 1);

    bird_ts_conv_dw(bird_ts_buf.s1.p4,       bird_ts_buf.s1.scratch0, 24u, 16u, &L[5]);
    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.p5,       12u,  8u, &L[6], 1);

    bird_ts_conv_dw(bird_ts_buf.s1.p5,       bird_ts_buf.s1.scratch0, 12u,  8u, &L[7]);
    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.scratch1, 12u,  8u, &L[8], 1);
    bird_ts_conv_pw(bird_ts_buf.s1.scratch1, bird_ts_buf.s1.scratch0, 12u,  8u, &L[9], 1);
    bird_ts_add_sat(bird_ts_buf.s1.p5,       bird_ts_buf.s1.scratch0, BIRD_TS_P5_N * 48u);

    bird_ts_conv_dw(bird_ts_buf.s1.p5,       bird_ts_buf.s1.scratch0, 12u,  8u, &L[10]);
    bird_ts_conv_pw_tiled(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.scratch1, 6u, 4u, &L[11], 1);
    bird_ts_conv_pw_tiled(bird_ts_buf.s1.scratch1, bird_ts_buf.s1.scratch0, 6u, 4u, &L[12], 1);
    bird_ts_conv_pw_tiled(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.scratch1, 6u, 4u, &L[13], 1);

    bird_ts_upadd_sat(bird_ts_buf.s1.p5, bird_ts_buf.s1.scratch1, 12u, 8u, 48u);

    bird_ts_conv_pw(bird_ts_buf.s1.p5,       bird_ts_buf.s1.scratch0, 12u,  8u, &L[14], 1);
    bird_ts_upadd_sat(bird_ts_buf.s1.p4, bird_ts_buf.s1.scratch0, 24u, 16u, 32u);
    bird_ts_conv_dw(bird_ts_buf.s1.p4,       bird_ts_buf.s1.scratch0, 24u, 16u, &L[15]);

    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.scratch1, 24u, 16u, &L[16], 1);
    bird_ts_upadd_sat(bird_ts_buf.s1.p3, bird_ts_buf.s1.scratch1, 48u, 32u, 20u);

    bird_ts_conv_dw(bird_ts_buf.s1.p3,       bird_ts_buf.s1.scratch0, 48u, 32u, &L[17]);
    bird_ts_conv_pw(bird_ts_buf.s1.scratch0, bird_ts_buf.s1.out,      48u, 32u, &L[18], 0);
}

static inline void bird_ts_crop_roi_48(const uint8_t *frame, int cx, int cy, int side,
                                        uint8_t *roi_out, int *out_left, int *out_top, int *out_side)
{
    int s = bird_ts_clamp(side, 16, 256);
    int left = bird_ts_clamp(cx - (s >> 1), 0, 384 - s);
    int top  = bird_ts_clamp(cy - (s >> 1), 0, 256 - s);
    int max_q8 = (s - 1) << 8;
    uint16_t x0s[48], x1s[48];
    uint8_t fxs[48];
    for (int i = 0; i < 48; ++i) {
        int pos = (((2 * i + 1) * s * 683) >> 8) - 128;
        pos = bird_ts_clamp(pos, 0, max_q8);
        int idx = pos >> 8;
        x0s[i] = (uint16_t)(left + idx);
        x1s[i] = (uint16_t)(left + (idx + 1 < s ? idx + 1 : s - 1));
        fxs[i] = (uint8_t)(pos & 255);
    }
    for (int y = 0; y < 48; ++y) {
        int pos_y = (((2 * y + 1) * s * 683) >> 8) - 128;
        pos_y = bird_ts_clamp(pos_y, 0, max_q8);
        int iy = pos_y >> 8;
        int fy = pos_y & 255;
        const uint8_t *row0 = frame + (top + iy) * 384;
        const uint8_t *row1 = frame + (top + (iy + 1 < s ? iy + 1 : s - 1)) * 384;
        uint8_t *dst = roi_out + y * 48;
        for (int x = 0; x < 48; ++x) {
            int p00 = row0[x0s[x]], p01 = row0[x1s[x]];
            int p10 = row1[x0s[x]], p11 = row1[x1s[x]];
            int tv = (p00 << 8) + (p01 - p00) * (int)fxs[x];
            int bv = (p10 << 8) + (p11 - p10) * (int)fxs[x];
            dst[x] = (uint8_t)((((tv << 8) + (bv - tv) * fy) + (1 << 15)) >> 16);
        }
    }
    *out_left = left;
    *out_top  = top;
    *out_side = s;
}

static inline void bird_ts_roi_to_unshuffle_q9(const uint8_t *roi48, int16_t *dst_24x24x4)
{
    for (unsigned y = 0; y < 24u; ++y) {
        const uint8_t *r0 = roi48 + (2u * y) * 48u;
        const uint8_t *r1 = r0 + 48u;
        int16_t *out = dst_24x24x4 + y * 24u * 4u;
        for (unsigned x = 0; x < 24u; ++x) {
            unsigned x2 = 2u * x;
            out[4u * x + 0u] = (int16_t)(4 * ((int)r0[x2]      - 128));
            out[4u * x + 1u] = (int16_t)(4 * ((int)r0[x2 + 1u] - 128));
            out[4u * x + 2u] = (int16_t)(4 * ((int)r1[x2]      - 128));
            out[4u * x + 3u] = (int16_t)(4 * ((int)r1[x2 + 1u] - 128));
        }
    }
}

static inline void bird_ts_stage2_infer(const uint8_t *roi48)
{
    const struct bird_ts_layer *L = bird_ts_s2_layers;

    bird_ts_roi_to_unshuffle_q9(roi48, bird_ts_buf.s2.scratch0);

    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.scratch1, 24u, 24u, &L[0], 1);
    bird_ts_conv_dw(bird_ts_buf.s2.scratch1, bird_ts_buf.s2.scratch0, 24u, 24u, &L[1]);
    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.p1,       24u, 24u, &L[2], 1);

    bird_ts_conv_dw(bird_ts_buf.s2.p1,       bird_ts_buf.s2.scratch0, 24u, 24u, &L[3]);
    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.p2,       12u, 12u, &L[4], 1);

    bird_ts_conv_dw(bird_ts_buf.s2.p2,       bird_ts_buf.s2.scratch0, 12u, 12u, &L[5]);
    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.p3,        6u,  6u, &L[6], 1);

    bird_ts_conv_dw(bird_ts_buf.s2.p3,       bird_ts_buf.s2.scratch0,  6u,  6u, &L[7]);
    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.scratch1,  6u,  6u, &L[8], 1);
    bird_ts_conv_pw(bird_ts_buf.s2.scratch1, bird_ts_buf.s2.scratch0,  6u,  6u, &L[9], 1);
    bird_ts_add_sat(bird_ts_buf.s2.p3,       bird_ts_buf.s2.scratch0, BIRD_TS_S2_P3_N * 48u);

    bird_ts_conv_pw(bird_ts_buf.s2.p3,       bird_ts_buf.s2.scratch0,  6u,  6u, &L[10], 1);
    bird_ts_upadd_sat(bird_ts_buf.s2.p2,     bird_ts_buf.s2.scratch0, 12u, 12u, 24u);
    bird_ts_conv_dw(bird_ts_buf.s2.p2,       bird_ts_buf.s2.scratch0, 12u, 12u, &L[11]);

    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.scratch1, 12u, 12u, &L[12], 1);
    bird_ts_upadd_sat(bird_ts_buf.s2.p1,     bird_ts_buf.s2.scratch1, 24u, 24u, 12u);
    bird_ts_conv_dw(bird_ts_buf.s2.p1,       bird_ts_buf.s2.scratch0, 24u, 24u, &L[13]);

    bird_ts_conv_pw(bird_ts_buf.s2.scratch0, bird_ts_buf.s2.out,      24u, 24u, &L[14], 0);
}

static inline int32_t bird_ts_sigmoid_q8(int32_t x_q9)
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
    int32_t v1 = (int32_t)lut[idx + 1];
    return (v0 * (64 - rem) + v1 * rem + 32) >> 6;
}

static inline int32_t bird_ts_exp_q4(int32_t log_s_q9)
{
    static const uint16_t lut[49] = {
          2,   2,   3,   3,   4,   4,   5,   5,   6,   7,   8,   9,  10,  11,  12,  14,
         16,  18,  21,  23,  26,  30,  34,  38,  43,  49,  56,  63,  72,  81,  92, 104,
        118, 134, 152, 172, 195, 221, 250, 284, 321, 364, 413, 468, 530, 600, 680, 771,
        874
    };
    int32_t xc = bird_ts_clamp(log_s_q9, -1024, 2048) + 1024;
    int32_t idx = xc >> 6;
    int32_t rem = xc & 63;
    int32_t v0 = (int32_t)lut[idx];
    if (rem == 0) return v0;
    int32_t v1 = (int32_t)lut[idx + 1];
    return (v0 * (64 - rem) + v1 * rem + 32) >> 6;
}

static inline int32_t bird_ts_extent(int32_t log_s_q9)
{
    static const uint16_t lut[25] = {
        1, 1, 2, 2, 3, 4, 5, 6, 8, 10, 13, 17, 22, 28, 36, 46, 59, 76, 97, 125, 161, 206, 265, 340, 437
    };
    int32_t at = bird_ts_clamp(log_s_q9 + 1024, 0, 3072);
    int32_t idx = at >> 7;
    int32_t rem = at & 127;
    int32_t v0 = (int32_t)lut[idx];
    if (rem == 0) return v0;
    int32_t v1 = (int32_t)lut[idx + 1];
    return (v0 * (128 - rem) + v1 * rem + 64) >> 7;
}

static inline int32_t bird_ts_roi_to_img_q4(int32_t origin, int32_t side, int32_t cell, int32_t off_q9, int32_t max_px)
{
    int32_t pos_q8 = (cell << 8) + bird_ts_sigmoid_q8(off_q9);
    int32_t delta_q4 = ((((pos_q8 * side + 8) >> 4) * 2731) + (1 << 15)) >> 16;
    return bird_ts_clamp((origin << 4) + delta_q4, 0, (max_px - 1) << 4);
}

static inline void bird_ts_decode_stage1(const int16_t *map_hwc12, const struct z72_subject_af_roi *roi,
                                          struct bird_ts_s1_dec *d)
{
    int rl = (int)roi->left, rt = (int)roi->top, rr = (int)roi->right, rb = (int)roi->bottom;
    int32_t b_best = -32768, h_best = -32768, s_best = -32768;
    int32_t bx_q4 = 0, by_q4 = 0, bw_i = 0, bh_i = 0;
    int32_t hx_q4 = 0, hy_q4 = 0, hs_i = 0;
    int32_t sx_q4 = 0, sy_q4 = 0;

    for (int32_t y = 0; y < 32; ++y) {
        for (int32_t x = 0; x < 48; ++x) {
            const int16_t *cell = map_hwc12 + (y * 48 + x) * 12;
            int32_t bs = cell[0], hs = cell[5], ss = cell[9];
            if (bs > b_best) {
                int32_t xq4 = bird_ts_clamp((x << 7) + ((bird_ts_sigmoid_q8(cell[1]) + 1) >> 1), 0, 383 << 4);
                int32_t yq4 = bird_ts_clamp((y << 7) + ((bird_ts_sigmoid_q8(cell[2]) + 1) >> 1), 0, 255 << 4);
                int px = (xq4 + 8) >> 4, py = (yq4 + 8) >> 4;
                int bw = bird_ts_extent(cell[3]), bh = bird_ts_extent(cell[4]);
                if (px + (bw >> 1) >= rl && px - (bw >> 1) < rr &&
                    py + (bh >> 1) >= rt && py - (bh >> 1) < rb) {
                    b_best = bs; bx_q4 = xq4; by_q4 = yq4; bw_i = bw; bh_i = bh;
                }
            }
            if (hs > h_best) {
                int32_t xq4 = bird_ts_clamp((x << 7) + ((bird_ts_sigmoid_q8(cell[6]) + 1) >> 1), 0, 383 << 4);
                int32_t yq4 = bird_ts_clamp((y << 7) + ((bird_ts_sigmoid_q8(cell[7]) + 1) >> 1), 0, 255 << 4);
                unsigned px = (unsigned)((xq4 + 8) >> 4), py = (unsigned)((yq4 + 8) >> 4);
                if (z72_subject_af_contains(roi, px, py)) {
                    h_best = hs; hx_q4 = xq4; hy_q4 = yq4;
                    hs_i = bird_ts_clamp(bird_ts_extent(cell[8]), 6, 96);
                }
            }
            if (ss > s_best) {
                int32_t xq4 = bird_ts_clamp((x << 7) + ((bird_ts_sigmoid_q8(cell[10]) + 1) >> 1), 0, 383 << 4);
                int32_t yq4 = bird_ts_clamp((y << 7) + ((bird_ts_sigmoid_q8(cell[11]) + 1) >> 1), 0, 255 << 4);
                unsigned px = (unsigned)((xq4 + 8) >> 4), py = (unsigned)((yq4 + 8) >> 4);
                if (z72_subject_af_contains(roi, px, py)) {
                    s_best = ss; sx_q4 = xq4; sy_q4 = yq4;
                }
            }
        }
    }

    d->body_score  = b_best;
    d->body_x_q4   = bx_q4;
    d->body_y_q4   = by_q4;
    d->body_w_i    = bw_i;
    d->body_h_i    = bh_i;

    d->head_score  = h_best;
    d->head_x_q4   = hx_q4;
    d->head_y_q4   = hy_q4;
    d->head_side_i = hs_i;

    d->small_score = s_best;
    d->small_x_q4  = sx_q4;
    d->small_y_q4  = sy_q4;

    int32_t bh_best = -32768, bhx_q4 = 0, bhy_q4 = 0, bhs_i = 0;
    if (b_best > -32000) {
        int32_t rx = ((bw_i * 5) >> 3) + 6;
        int32_t ry = ((bh_i * 5) >> 3) + 6;
        int32_t bx_i = (bx_q4 + 8) >> 4;
        int32_t by_i = (by_q4 + 8) >> 4;
        int32_t x0 = bx_i - rx, x1 = bx_i + rx;
        int32_t y0 = by_i - ry, y1 = by_i + ry;
        for (int32_t y = 0; y < 32; ++y) {
            int32_t cy_c = (y << 3) + 4;
            if (cy_c < y0 || cy_c > y1) continue;
            for (int32_t x = 0; x < 48; ++x) {
                int32_t cx_c = (x << 3) + 4;
                if (cx_c < x0 || cx_c > x1) continue;
                const int16_t *cell = map_hwc12 + (y * 48 + x) * 12;
                int32_t hs = cell[5];
                if (hs > bh_best) {
                    int32_t xq4 = bird_ts_clamp((x << 7) + ((bird_ts_sigmoid_q8(cell[6]) + 1) >> 1), 0, 383 << 4);
                    int32_t yq4 = bird_ts_clamp((y << 7) + ((bird_ts_sigmoid_q8(cell[7]) + 1) >> 1), 0, 255 << 4);
                    unsigned px = (unsigned)((xq4 + 8) >> 4), py = (unsigned)((yq4 + 8) >> 4);
                    if (z72_subject_af_contains(roi, px, py)) {
                        bh_best = hs; bhx_q4 = xq4; bhy_q4 = yq4;
                        bhs_i = bird_ts_clamp(bird_ts_extent(cell[8]), 6, 96);
                    }
                }
            }
        }
    }
    d->bhead_score  = bh_best;
    d->bhead_x_q4   = bhx_q4;
    d->bhead_y_q4   = bhy_q4;
    d->bhead_side_i = bhs_i;
}

static inline void bird_ts_propose_roi(const struct bird_ts_s1_dec *s1, int32_t head_roi_gate_q9,
                                        const struct z72_subject_af_roi *roi, struct bird_ts_roi_req *req)
{
    int32_t bs = s1->body_score, hs = s1->head_score, bhs = s1->bhead_score;
    int32_t bw = s1->body_w_i, bh = s1->body_h_i;

    if (bhs >= head_roi_gate_q9 && bhs >= hs - 256) {
        req->cx   = (s1->bhead_x_q4 + 8) >> 4;
        req->cy   = (s1->bhead_y_q4 + 8) >> 4;
        req->side = bird_ts_clamp(((s1->bhead_side_i * 820 + 256) >> 9) + 12, 24, 72);
    } else if (hs > -32000 && (bs <= -32000 || (hs >= head_roi_gate_q9 && hs >= bs - 256))) {
        req->cx   = (s1->head_x_q4 + 8) >> 4;
        req->cy   = (s1->head_y_q4 + 8) >> 4;
        req->side = bird_ts_clamp(((s1->head_side_i * 820 + 256) >> 9) + 12, 24, 72);
    } else {
        int32_t bmax = bw > bh ? bw : bh;
        int32_t bx   = (s1->body_x_q4 + 8) >> 4;
        int32_t by   = (s1->body_y_q4 + 8) >> 4;
        if (bhs > -2560 && bmax > 80) {
            int32_t bhx = (s1->bhead_x_q4 + 8) >> 4;
            int32_t bhy = (s1->bhead_y_q4 + 8) >> 4;
            req->cx   = (bhx * 166 + bx * 90 + 128) >> 8;
            req->cy   = (bhy * 166 + by * 90 + 128) >> 8;
            req->side = bird_ts_clamp((bmax * 148 + 128) >> 8, 36, 88);
        } else {
            req->cx   = bx;
            req->cy   = by - ((bh * 31 + 128) >> 8);
            req->side = bird_ts_clamp((bmax * 166 + 128) >> 8, 32, 88);
        }
        req->cx = bird_ts_clamp(req->cx, (int)roi->left, (int)roi->right - 1);
        req->cy = bird_ts_clamp(req->cy, (int)roi->top,  (int)roi->bottom - 1);
    }
}

static inline void bird_ts_decode_stage2(const int16_t *map_hwc8, int32_t left, int32_t top, int32_t side,
                                          const struct z72_subject_af_roi *roi, struct bird_ts_s2_dec *d)
{
    int32_t h_best = -32768, e_best = -32768;
    int32_t hx_q4 = 0, hy_q4 = 0, hs_q4 = 0;
    int32_t ex_q4 = 0, ey_q4 = 0, e_vis = -32768;

    for (int32_t y = 0; y < 24; ++y) {
        for (int32_t x = 0; x < 24; ++x) {
            const int16_t *cell = map_hwc8 + (y * 24 + x) * 8;
            if (cell[0] > h_best) {
                int32_t xq4 = bird_ts_roi_to_img_q4(left, side, x, cell[1], 384);
                int32_t yq4 = bird_ts_roi_to_img_q4(top,  side, y, cell[2], 256);
                unsigned px = (unsigned)((xq4 + 8) >> 4), py = (unsigned)((yq4 + 8) >> 4);
                if (z72_subject_af_contains(roi, px, py)) {
                    h_best = cell[0]; hx_q4 = xq4; hy_q4 = yq4;
                    int32_t h_exp = bird_ts_exp_q4(cell[3]);
                    hs_q4 = bird_ts_clamp((h_exp * side * 2731 + (1 << 15)) >> 16, 6 << 4, 96 << 4);
                }
            }
            if (cell[4] > e_best) {
                int32_t xq4 = bird_ts_roi_to_img_q4(left, side, x, cell[5], 384);
                int32_t yq4 = bird_ts_roi_to_img_q4(top,  side, y, cell[6], 256);
                unsigned px = (unsigned)((xq4 + 8) >> 4), py = (unsigned)((yq4 + 8) >> 4);
                if (z72_subject_af_contains(roi, px, py)) {
                    e_best = cell[4]; ex_q4 = xq4; ey_q4 = yq4; e_vis = cell[7];
                }
            }
        }
    }

    d->head_score   = h_best;
    d->head_x_q4    = hx_q4;
    d->head_y_q4    = hy_q4;
    d->head_side_q4 = hs_q4;

    d->eye_score    = e_best;
    d->eye_x_q4     = ex_q4;
    d->eye_y_q4     = ey_q4;
    d->eye_vis      = e_vis;
}

static inline int bird_ts_fuse_fd(const struct bird_ts_s1_dec *s1, const struct bird_ts_s2_dec *s2,
                                   const struct z72_subject_af_roi *roi, int xmin, int xmax, int ymin, int ymax,
                                   struct z72_subject_af_hit *hit, struct z72_subject_af_peer_eye *eye_out)
{
    const struct bird_ts_gates *g = &bird_ts_gates;
    int px = 0, py = 0, pw = 0, ph = 0, target = 0;

    if (s2) {
        int use_bh = (s1->bhead_score >= s1->head_score - 256) && (s1->bhead_score > -32000);
        int32_t c_hx_q4  = use_bh ? s1->bhead_x_q4   : s1->head_x_q4;
        int32_t c_hy_q4  = use_bh ? s1->bhead_y_q4   : s1->head_y_q4;
        int32_t c_hs_i   = use_bh ? s1->bhead_side_i : s1->head_side_i;
        int32_t c_hscore = use_bh ? s1->bhead_score  : s1->head_score;

        int32_t s1_best  = s1->body_score > s1->head_score ? s1->body_score : s1->head_score;
        int32_t s2_best  = s2->head_score > s2->eye_score  ? s2->head_score : s2->eye_score;
        int32_t joint_sc = (g->joint_w1_q8 * s1_best + g->joint_w2_q8 * s2_best + 128) >> 8;
        int main_acc = (s1_best >= g->s1_prefilter_q9) && (joint_sc >= g->joint_gate_q9);

        int s2_head_ok = s2->head_score >= g->s2_head_gate_q9;
        int32_t dx_q4 = s2->eye_x_q4 - s2->head_x_q4;
        int32_t dy_q4 = s2->eye_y_q4 - s2->head_y_q4;
        int32_t lim_q4 = (s2->head_side_q4 * g->s2_eye_head_dist_q8 + 128) >> 8;
        if (lim_q4 < (12 << 4)) lim_q4 = 12 << 4;
        int e_near = (!s2_head_ok) || ((dx_q4 * dx_q4 + dy_q4 * dy_q4) <= (lim_q4 * lim_q4));
        int s2_eye_ok = (s2->eye_score >= g->s2_eye_gate_q9) && (s2->eye_vis >= g->s2_eye_vis_q9) && e_near;

        if (main_acc && s2_eye_ok) {
            int eye_x = (s2->eye_x_q4 + 8) >> 4;
            int eye_y = (s2->eye_y_q4 + 8) >> 4;
            int parent_side;
            if (s2_head_ok) {
                px = (s2->head_x_q4 + 8) >> 4;
                py = (s2->head_y_q4 + 8) >> 4;
                parent_side = (s2->head_side_q4 + 8) >> 4;
            } else {
                int32_t cdx_q4 = s2->eye_x_q4 - c_hx_q4;
                int32_t cdy_q4 = s2->eye_y_q4 - c_hy_q4;
                int32_t lim_c = (((c_hs_i << 4) * g->s2_eye_head_dist_q8) + 128) >> 8;
                if (lim_c < (12 << 4)) lim_c = 12 << 4;
                if (c_hscore >= g->s1_head_roi_q9 &&
                    (cdx_q4 * cdx_q4 + cdy_q4 * cdy_q4) <= (lim_c * lim_c)) {
                    px = (c_hx_q4 + 8) >> 4;
                    py = (c_hy_q4 + 8) >> 4;
                    parent_side = c_hs_i;
                } else {
                    px = eye_x;
                    py = eye_y;
                    parent_side = bird_ts_clamp(c_hs_i, 16, 48);
                }
            }
            parent_side = bird_ts_clamp(parent_side, 8, 96);
            int max_d = (parent_side - 1) >> 1;
            px = bird_ts_clamp(px, eye_x - max_d, eye_x + max_d);
            px = bird_ts_clamp(px, (eye_x + 2) >> 1, (382 + eye_x) >> 1);
            px = bird_ts_clamp(px, xmin, xmax);
            py = bird_ts_clamp(py, eye_y - max_d, eye_y + max_d);
            py = bird_ts_clamp(py, (eye_y + 2) >> 1, (254 + eye_y) >> 1);
            py = bird_ts_clamp(py, ymin, ymax);
            pw = parent_side;
            ph = parent_side;
            eye_out->tag  = Z72_BIRD_EYE_TAG;
            eye_out->dx   = (int16_t)(eye_x - px);
            eye_out->dy   = (int16_t)(eye_y - py);
            eye_out->side = (uint16_t)bird_ts_clamp((parent_side * 22 + 50) / 100, 4, 28);
            target = Z72_BIRD_HEAD;
        } else if (main_acc && s2_head_ok) {
            px = bird_ts_clamp((s2->head_x_q4 + 8) >> 4, xmin, xmax);
            py = bird_ts_clamp((s2->head_y_q4 + 8) >> 4, ymin, ymax);
            pw = ph = bird_ts_clamp((s2->head_side_q4 + 8) >> 4, 8, 96);
            target = Z72_BIRD_HEAD;
        } else if (main_acc && c_hscore >= g->s1_head_roi_q9) {
            px = bird_ts_clamp((c_hx_q4 + 8) >> 4, xmin, xmax);
            py = bird_ts_clamp((c_hy_q4 + 8) >> 4, ymin, ymax);
            pw = ph = bird_ts_clamp(c_hs_i, 8, 96);
            target = Z72_BIRD_HEAD;
        } else if (main_acc && s1->body_score > -32000) {
            int bpx = (s1->body_x_q4 + 8) >> 4;
            int bpy = (s1->body_y_q4 + 8) >> 4;
            if (z72_subject_af_contains(roi, (unsigned)bpx, (unsigned)bpy)) {
                px = bird_ts_clamp(bpx, xmin, xmax);
                py = bird_ts_clamp(bpy, ymin, ymax);
                pw = bird_ts_clamp(s1->body_w_i, 2, 383);
                ph = bird_ts_clamp(s1->body_h_i, 2, 255);
                target = Z72_BIRD_BODY;
            }
        }
    }

    if (!target && s1->small_score >= g->s1_small_gate_q9) {
        px = bird_ts_clamp((s1->small_x_q4 + 8) >> 4, xmin, xmax);
        py = bird_ts_clamp((s1->small_y_q4 + 8) >> 4, ymin, ymax);
        pw = ph = 12;
        target = Z72_BIRD_SMALL;
    }
    if (!target) return 0;

    hit->x      = z72_subject_af_fraction((unsigned)px, BIRD_TS_FRAME_W);
    hit->y      = z72_subject_af_fraction((unsigned)py, BIRD_TS_FRAME_H);
    hit->width  = z72_subject_af_fraction((unsigned)pw, BIRD_TS_FRAME_W);
    hit->height = z72_subject_af_fraction((unsigned)ph, BIRD_TS_FRAME_H);
    return target;
}

struct bird_ts_track_state {
    uint32_t epoch;
    struct z72_subject_af_roi roi;
    int16_t cx, cy, side;
    int16_t vx, vy;
    uint8_t valid, fast_streak;
};

static struct bird_ts_track_state bird_ts_track;

static inline void bird_ts_track_reset(void)
{
    bird_ts_track.valid = 0u;
    bird_ts_track.fast_streak = 0u;
}

static inline void bird_ts_track_update(uint32_t epoch, const struct z72_subject_af_roi *roi,
                                        int cx, int cy, int side, uint8_t streak)
{
    if (bird_ts_track.valid && bird_ts_track.epoch == epoch) {
        int dx = bird_ts_clamp(cx - bird_ts_track.cx, -40, 40);
        int dy = bird_ts_clamp(cy - bird_ts_track.cy, -40, 40);
        bird_ts_track.vx = (int16_t)((bird_ts_track.vx + dx) / 2);
        bird_ts_track.vy = (int16_t)((bird_ts_track.vy + dy) / 2);
    } else {
        bird_ts_track.vx = 0;
        bird_ts_track.vy = 0;
    }
    bird_ts_track.epoch = epoch;
    bird_ts_track.roi   = *roi;
    bird_ts_track.cx    = (int16_t)cx;
    bird_ts_track.cy    = (int16_t)cy;
    bird_ts_track.side  = (int16_t)side;
    bird_ts_track.valid = 1u;
    bird_ts_track.fast_streak = streak;
}

static inline int bird_ts_try_fast_stage2(const unsigned char *frame, const struct z72_subject_af_roi *roi,
                                          uint32_t epoch, int (*current)(uint32_t),
                                          int xmin, int xmax, int ymin, int ymax,
                                          struct z72_subject_af_hit *hit, struct z72_subject_af_peer_eye *eye_out)
{
    enum { BIRD_TS_FAST_MAX_STREAK = 1 };
    if (!bird_ts_track.valid || bird_ts_track.fast_streak >= BIRD_TS_FAST_MAX_STREAK) return 0;

    int pred_cx = bird_ts_clamp(bird_ts_track.cx + (bird_ts_track.vx / 2), xmin, xmax);
    int pred_cy = bird_ts_clamp(bird_ts_track.cy + (bird_ts_track.vy / 2), ymin, ymax);
    if (!z72_subject_af_contains(roi, (unsigned)pred_cx, (unsigned)pred_cy)) return 0;

    int fast_side = bird_ts_clamp(((bird_ts_track.side * 820 + 256) >> 9) + 16, 28, 88);
    int left = 0, top = 0, side = 48;
    bird_ts_crop_roi_48(frame, pred_cx, pred_cy, fast_side, bird_ts_buf.s2.roi48, &left, &top, &side);
    bird_ts_stage2_infer(bird_ts_buf.s2.roi48);
    if (current && !current(epoch)) return -1;

    struct bird_ts_s2_dec s2;
    bird_ts_decode_stage2(bird_ts_buf.s2.out, left, top, side, roi, &s2);

    const struct bird_ts_gates *g = &bird_ts_gates;
    if (s2.head_score < g->s2_head_gate_q9) return 0; /* Require confirmed head in Stage 2 */

    int32_t s2_best = s2.head_score > s2.eye_score ? s2.head_score : s2.eye_score;
    if (s2_best < g->joint_gate_q9) return 0; /* Enforce full <=5% FPR threshold (-463) */

    int32_t dx_q4 = s2.eye_x_q4 - s2.head_x_q4;
    int32_t dy_q4 = s2.eye_y_q4 - s2.head_y_q4;
    int32_t lim_q4 = (s2.head_side_q4 * g->s2_eye_head_dist_q8 + 128) >> 8;
    if (lim_q4 < (12 << 4)) lim_q4 = 12 << 4;
    int e_near = (dx_q4 * dx_q4 + dy_q4 * dy_q4) <= (lim_q4 * lim_q4);
    int s2_eye_ok = (s2.eye_score >= g->s2_eye_gate_q9) && (s2.eye_vis >= g->s2_eye_vis_q9) && e_near;

    if (!s2_eye_ok && s2.head_score < g->joint_gate_q9) return 0;

    int px = (s2.head_x_q4 + 8) >> 4;
    int py = (s2.head_y_q4 + 8) >> 4;
    int parent_side = bird_ts_clamp((s2.head_side_q4 + 8) >> 4, 8, 96);

    if (s2_eye_ok) {
        int eye_x = (s2.eye_x_q4 + 8) >> 4;
        int eye_y = (s2.eye_y_q4 + 8) >> 4;
        int max_d = (parent_side - 1) >> 1;
        px = bird_ts_clamp(px, eye_x - max_d, eye_x + max_d);
        px = bird_ts_clamp(px, (eye_x + 2) >> 1, (382 + eye_x) >> 1);
        px = bird_ts_clamp(px, xmin, xmax);
        py = bird_ts_clamp(py, eye_y - max_d, eye_y + max_d);
        py = bird_ts_clamp(py, (eye_y + 2) >> 1, (254 + eye_y) >> 1);
        py = bird_ts_clamp(py, ymin, ymax);
        eye_out->tag  = Z72_BIRD_EYE_TAG;
        eye_out->dx   = (int16_t)(eye_x - px);
        eye_out->dy   = (int16_t)(eye_y - py);
        eye_out->side = (uint16_t)bird_ts_clamp((parent_side * 22 + 50) / 100, 4, 28);
    } else {
        px = bird_ts_clamp(px, xmin, xmax);
        py = bird_ts_clamp(py, ymin, ymax);
    }

    hit->x      = z72_subject_af_fraction((unsigned)px, BIRD_TS_FRAME_W);
    hit->y      = z72_subject_af_fraction((unsigned)py, BIRD_TS_FRAME_H);
    hit->width  = z72_subject_af_fraction((unsigned)parent_side, BIRD_TS_FRAME_W);
    hit->height = z72_subject_af_fraction((unsigned)parent_side, BIRD_TS_FRAME_H);
    bird_ts_track_update(epoch, roi, px, py, parent_side, (uint8_t)(bird_ts_track.fast_streak + 1u));
    return Z72_BIRD_HEAD;
}

static inline int bird_twostage_detect(const unsigned char *frame, const struct z72_subject_af_roi *roi,
                                  uint32_t epoch, int (*current)(uint32_t),
                                  struct z72_subject_af_hit *hit, struct z72_subject_af_peer_eye *eye_out)
{
    eye_out->tag = 0;
    int xmin = (int)roi->left > 1 ? (int)roi->left : 1;
    int xmax = (int)roi->right - 1 < 382 ? (int)roi->right - 1 : 382;
    int ymin = (int)roi->top > 1 ? (int)roi->top : 1;
    int ymax = (int)roi->bottom - 1 < 254 ? (int)roi->bottom - 1 : 254;
    if (xmin > xmax || ymin > ymax) return 0;

    if (bird_ts_track.epoch != epoch ||
        bird_ts_track.roi.left != roi->left || bird_ts_track.roi.top != roi->top ||
        bird_ts_track.roi.right != roi->right || bird_ts_track.roi.bottom != roi->bottom) {
        bird_ts_track = (struct bird_ts_track_state){.epoch = epoch, .roi = *roi};
    }

    int fast = bird_ts_try_fast_stage2(frame, roi, epoch, current, xmin, xmax, ymin, ymax, hit, eye_out);
    if (fast < 0) return 0;
    if (fast > 0) return fast;

    bird_ts_stage1_infer(frame);
    if (current && !current(epoch)) return 0;

    struct bird_ts_s1_dec s1;
    bird_ts_decode_stage1(bird_ts_buf.s1.out, roi, &s1);

    int32_t s1_best = s1.body_score > s1.head_score ? s1.body_score : s1.head_score;
    if (s1_best < bird_ts_gates.s1_prefilter_q9) {
        bird_ts_track_reset();
        return bird_ts_fuse_fd(&s1, (const struct bird_ts_s2_dec *)0, roi, xmin, xmax, ymin, ymax, hit, eye_out);
    }

    struct bird_ts_roi_req req;
    bird_ts_propose_roi(&s1, bird_ts_gates.s1_head_roi_q9, roi, &req);

    int left = 0, top = 0, side = 48;
    bird_ts_crop_roi_48(frame, req.cx, req.cy, req.side, bird_ts_buf.s2.roi48, &left, &top, &side);
    bird_ts_stage2_infer(bird_ts_buf.s2.roi48);
    if (current && !current(epoch)) return 0;

    struct bird_ts_s2_dec s2;
    bird_ts_decode_stage2(bird_ts_buf.s2.out, left, top, side, roi, &s2);
    int target = bird_ts_fuse_fd(&s1, &s2, roi, xmin, xmax, ymin, ymax, hit, eye_out);
    if (target == Z72_BIRD_HEAD) {
        int hx = (int)(((uint32_t)hit->x * BIRD_TS_FRAME_W + 32768u) >> 16);
        int hy = (int)(((uint32_t)hit->y * BIRD_TS_FRAME_H + 32768u) >> 16);
        int hs = (int)(((uint32_t)hit->width * BIRD_TS_FRAME_W + 32768u) >> 16);
        bird_ts_track_update(epoch, roi, hx, hy, hs, 0u);
    } else {
        bird_ts_track_reset();
    }
    return target;
}

#endif /* Z72_BIRD_TWOSTAGE_INFER_H */
