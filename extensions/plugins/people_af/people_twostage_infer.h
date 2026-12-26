/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_TWOSTAGE_INFER_H
#define Z72_PEOPLE_TWOSTAGE_INFER_H

#include <stdint.h>
#include "subject_af_types.h"
#include "../bird_af/bird_twostage_conv.h"
#include "people_twostage_stage1_weights.h"
#include "people_twostage_stage2_weights.h"

enum {
    FACE_IMAGE_WIDTH = 384,
    FACE_IMAGE_HEIGHT = 256,
    PEOPLE_TS_TAG = 0x32504550u,

    PEOPLE_TS_HP3_OFF = -215,
    PEOPLE_TS_HP4_OFF = -238,
    PEOPLE_TS_FP3_OFF = -309,
    PEOPLE_TS_FP4_OFF = -348,
    PEOPLE_TS_HEAD_PREF_FLOOR = -113,
    PEOPLE_TS_S1_PRE_GATE = -209,
    PEOPLE_TS_JOINT_W1 = 160,
    PEOPLE_TS_JOINT_W2 = 96,
    PEOPLE_TS_JOINT_GATE = -109,
    PEOPLE_TS_S2_OBJ_FLOOR = -1200,
    PEOPLE_TS_VIS_GATE = 1328,
    PEOPLE_TS_EYE_SC_GATE = -350
};

struct face_hit {
    unsigned x, y, width, height;
    int score;
};

struct eye_point {
    int x, y, score;
};

struct eye_pair {
    struct eye_point p[2];
};

static inline int face_clamp(int value, int low, int high)
{
    return value < low ? low : (value > high ? high : value);
}

static inline int people_ts_abs(int value)
{
    return value < 0 ? -value : value;
}

static const uint8_t people_ts_sig_q7_lut[129] = {
    2, 2, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 5, 5, 5, 6,
    6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 12, 12, 13, 14, 14,
    15, 16, 17, 18, 19, 20, 21, 22, 23, 25, 26, 27, 29, 30, 31, 33,
    34, 36, 38, 39, 41, 43, 45, 46, 48, 50, 52, 54, 56, 58, 60, 62,
    64, 66, 68, 70, 72, 74, 76, 78, 80, 82, 83, 85, 87, 89, 90, 92,
    94, 95, 97, 98, 99, 101, 102, 103, 105, 106, 107, 108, 109, 110, 111, 112,
    113, 114, 114, 115, 116, 116, 117, 118, 118, 119, 119, 120, 120, 121, 121, 122,
    122, 122, 123, 123, 123, 124, 124, 124, 124, 124, 125, 125, 125, 125, 125, 126,
    126,
};

static const uint16_t people_ts_ext_p3_lut[193] = {
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6,
    7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 10, 10, 10, 11,
    11, 11, 12, 12, 12, 13, 13, 14, 14, 14, 15, 15, 16, 16, 17, 17,
    18, 19, 19, 20, 20, 21, 22, 22, 23, 24, 25, 25, 26, 27, 28, 29,
    30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 41, 42, 43, 45, 46, 47,
    49, 50, 52, 54, 55, 57, 59, 61, 63, 65, 67, 69, 71, 73, 76, 78,
    81, 83, 86, 89, 91, 94, 97, 100, 104, 107, 110, 114, 117, 121, 125, 129,
    133, 137, 142, 146, 151, 155, 160, 166, 171, 176, 182, 188, 194, 200, 206, 213,
    219, 226, 233, 241, 248, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256,
};

static const uint16_t people_ts_ext_p4_lut[193] = {
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6,
    6, 7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 10, 10, 10,
    11, 11, 11, 12, 12, 13, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17,
    18, 18, 19, 19, 20, 21, 21, 22, 23, 23, 24, 25, 26, 27, 27, 28,
    29, 30, 31, 32, 33, 34, 35, 36, 37, 39, 40, 41, 42, 44, 45, 47,
    48, 50, 51, 53, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 77,
    79, 82, 84, 87, 90, 93, 95, 98, 102, 105, 108, 112, 115, 119, 123, 126,
    130, 135, 139, 143, 148, 153, 157, 162, 168, 173, 178, 184, 190, 196, 202, 209,
    215, 222, 229, 236, 244, 252, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256,
};

static const uint16_t people_ts_s2_ext_q4_lut[193] = {
    64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
    64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
    64, 64, 64, 64, 64, 64, 64, 65, 67, 69, 71, 73, 76, 78, 80, 83,
    86, 88, 91, 94, 97, 100, 103, 107, 110, 114, 117, 121, 125, 129, 133, 137,
    141, 146, 150, 155, 160, 165, 170, 176, 181, 187, 193, 199, 206, 212, 219, 226,
    233, 240, 248, 256, 264, 272, 281, 290, 299, 309, 318, 328, 339, 350, 361, 372,
    384, 396, 409, 422, 435, 449, 463, 478, 493, 509, 525, 542, 559, 576, 595, 614,
    633, 653, 674, 695, 717, 740, 764, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768,
};

static inline int people_ts_sig_q7(int v_q9)
{
    int idx = (v_q9 + 2048 + 16) >> 5;
    if (idx < 0) idx = 0;
    else if (idx > 128) idx = 128;
    return (int)people_ts_sig_q7_lut[idx];
}

static inline int people_ts_ext_lut(int v_q9, const uint16_t *lut)
{
    int idx = (v_q9 + 1536 + 8) >> 4;
    if (idx < 0) idx = 0;
    else if (idx > 192) idx = 192;
    return (int)lut[idx];
}

static inline int people_ts_roi_q4_to_px(int val_q4, int side)
{
    return (int)(((int32_t)val_q4 * (int32_t)side * 2731 + (1 << 20)) >> 21);
}

/* Shared mutually exclusive workspace for Stage 1 (384.0 KiB) and Stage 2 (57.4 KiB). */
static _Alignas(4) union {
    struct {
        union {
            int16_t s4_a[64 * 96 * 16];
            int16_t p3_dw[32 * 48 * 16];
            struct {
                int16_t p4[16 * 24 * 32];
                int16_t p5[8 * 12 * 48];
                int16_t t0[16 * 24 * 32];
                int16_t t1[8 * 12 * 64];
                int16_t t2[4 * 6 * 96];
            } net;
            int16_t p3_f[32 * 48 * 24];
        } scratch;
        union {
            int16_t s4_b[64 * 96 * 16];
            int16_t p3[32 * 48 * 24];
        } main;
    } s1;
    struct {
        int16_t p1[24 * 24 * 12];
        int16_t p2[12 * 12 * 24];
        int16_t p3[6 * 6 * 48];
        int16_t t0[24 * 24 * 16];
        int16_t t1[24 * 24 * 12];
        unsigned char roi[48 * 48];
    } s2;
} people_ts_ws;

struct people_ts_cand {
    int score;
    int cx, cy, w, h;
};

/* Full-frame 2x2 avg -> 2x2 pixel-unshuffle + stem 4->16 PW into 64x96x16. */
static void people_ts_s4_stem(const unsigned char *pixels, int16_t *dst)
{
    const struct bird_ts_layer *layer = &people_ts_s1_layers[0];
    const int16_t *w_base = layer->weights;
    const int32_t *b_base = layer->bias;
    unsigned shift = layer->weight_shift;
    int round = 1 << (shift - 1u);
    for (unsigned sy = 0; sy < 64u; ++sy) {
        const unsigned char *r0 = pixels + (sy * 4u) * 384u;
        const unsigned char *r1 = r0 + 384u;
        const unsigned char *r2 = r1 + 384u;
        const unsigned char *r3 = r2 + 384u;
        int16_t *out_row = dst + sy * 96u * 16u;
        for (unsigned sx = 0; sx < 96u; ++sx) {
            unsigned x = sx * 4u;
            int f0 = 4 * ((((int)r0[x]     + (int)r0[x + 1u] + (int)r1[x]     + (int)r1[x + 1u] + 2) >> 2) - 128);
            int f1 = 4 * ((((int)r0[x + 2u] + (int)r0[x + 3u] + (int)r1[x + 2u] + (int)r1[x + 3u] + 2) >> 2) - 128);
            int f2 = 4 * ((((int)r2[x]     + (int)r2[x + 1u] + (int)r3[x]     + (int)r3[x + 1u] + 2) >> 2) - 128);
            int f3 = 4 * ((((int)r2[x + 2u] + (int)r2[x + 3u] + (int)r3[x + 2u] + (int)r3[x + 3u] + 2) >> 2) - 128);
            int16_t *out = out_row + sx * 16u;
#if defined(__arm__)
            bird_word v01, v23;
            __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v01) : "r"(f0), "r"(f1));
            __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v23) : "r"(f2), "r"(f3));
            const bird_word *wp = (const bird_word *)w_base;
            for (unsigned c = 0; c < 16u; c += 4u, wp += 8u) {
                int s0 = b_base[c] + round;
                int s1 = b_base[c + 1u] + round;
                int s2 = b_base[c + 2u] + round;
                int s3 = b_base[c + 3u] + round;
                __asm__("smlad %0, %4, %5, %0\n\tsmlad %1, %4, %6, %1\n\t"
                        "smlad %2, %4, %7, %2\n\tsmlad %3, %4, %8, %3"
                        : "+&r"(s0), "+&r"(s1), "+&r"(s2), "+&r"(s3)
                        : "r"(v01), "r"(wp[0]), "r"(wp[1]), "r"(wp[2]), "r"(wp[3]));
                __asm__("smlad %0, %4, %5, %0\n\tsmlad %1, %4, %6, %1\n\t"
                        "smlad %2, %4, %7, %2\n\tsmlad %3, %4, %8, %3"
                        : "+&r"(s0), "+&r"(s1), "+&r"(s2), "+&r"(s3)
                        : "r"(v23), "r"(wp[4]), "r"(wp[5]), "r"(wp[6]), "r"(wp[7]));
                s0 >>= shift; s1 >>= shift; s2 >>= shift; s3 >>= shift;
                bird_word p01, p23;
                __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                        : "+r"(s0), "+r"(s1), "=r"(p01) : : "cc");
                __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                        : "+r"(s2), "+r"(s3), "=r"(p23) : : "cc");
                *(bird_word *)(out + c) = p01;
                *(bird_word *)(out + c + 2u) = p23;
            }
#else
            _Alignas(4) int16_t feat[4] = {(int16_t)f0, (int16_t)f1, (int16_t)f2, (int16_t)f3};
            for (unsigned c = 0; c < 16u; c += 4u) {
                const int32_t *bias = b_base + c;
                int sums[4] = {bias[0], bias[1], bias[2], bias[3]};
                bird_dot4(feat, w_base + c * 4u, 1u, sums);
                out[c]      = bird_ts_act((sums[0] + round) >> shift, 1);
                out[c + 1u] = bird_ts_act((sums[1] + round) >> shift, 1);
                out[c + 2u] = bird_ts_act((sums[2] + round) >> shift, 1);
                out[c + 3u] = bird_ts_act((sums[3] + round) >> shift, 1);
            }
#endif
        }
    }
}

/* Decode top-1 usable candidate inside ROI from a P3 (48x32) or P4 (24x16) 12ch output map. */
static void people_ts_decode_grid(const int16_t *map, unsigned gw, unsigned gh, unsigned stride,
                                  unsigned ch_off, const uint16_t *ext_lut, int min_w, int max_w,
                                  int min_h, int max_h, const struct z72_subject_af_roi *roi,
                                  struct people_ts_cand *out)
{
    int best_s = -32768;
    int best_cx = 0, best_cy = 0, best_w = 0, best_h = 0;
    for (unsigned y = 0; y < gh; ++y) {
        const int16_t *row = map + y * gw * 12u;
        for (unsigned x = 0; x < gw; ++x) {
            const int16_t *p = row + x * 12u + ch_off;
            int sc = (int)p[0];
            if (sc <= best_s) continue;
            int w = people_ts_ext_lut((int)p[3], ext_lut);
            int h = people_ts_ext_lut((int)p[4], ext_lut);
            if (w < min_w || w > max_w || h < min_h || h > max_h) continue;
            int dx_sig = people_ts_sig_q7((int)p[1]);
            int dy_sig = people_ts_sig_q7((int)p[2]);
            int cx_q4, cy_q4;
            if (stride == 8u) {
                cx_q4 = face_clamp((int)(x << 7u) + (2 * dx_sig - 64), 0, (FACE_IMAGE_WIDTH - 1) << 4);
                cy_q4 = face_clamp((int)(y << 7u) + (2 * dy_sig - 64), 0, (FACE_IMAGE_HEIGHT - 1) << 4);
            } else {
                cx_q4 = face_clamp((int)(x << 8u) + (4 * dx_sig - 128), 0, (FACE_IMAGE_WIDTH - 1) << 4);
                cy_q4 = face_clamp((int)(y << 8u) + (4 * dy_sig - 128), 0, (FACE_IMAGE_HEIGHT - 1) << 4);
            }
            int cx = (cx_q4 + 8) >> 4;
            int cy = (cy_q4 + 8) >> 4;
            if (roi && !z72_subject_af_contains(roi, (unsigned)cx, (unsigned)cy)) continue;
            best_s = sc;
            best_cx = cx;
            best_cy = cy;
            best_w = w;
            best_h = h;
        }
    }
    out->score = best_s;
    out->cx = best_cx;
    out->cy = best_cy;
    out->w = best_w;
    out->h = best_h;
}

static void people_ts_combine_dual(const struct people_ts_cand *c3, const struct people_ts_cand *c4,
                                   int off3, int off4, struct people_ts_cand *out)
{
    int m3 = c3->score - off3;
    int m4 = c4->score - off4;
    if (m4 >= m3) {
        out->score = m4;
        out->cx = c4->cx;
        out->cy = c4->cy;
        out->w = c4->w;
        out->h = c4->h;
    } else {
        out->score = m3;
        out->cx = c3->cx;
        out->cy = c3->cy;
        out->w = c3->w;
        out->h = c3->h;
    }
}

static int people_ts_box_to_side(int w, int h, int is_head)
{
    int mx = w > h ? w : h;
    int mult = is_head ? 140 : 132;
    return face_clamp((mx * mult + 50) / 100, 20, 224);
}

static void people_ts_crop_roi_48(const unsigned char *pixels, int cx, int cy, int side,
                                  unsigned char *dst, int *out_left, int *out_top, int *out_side)
{
    int s = face_clamp(side, 16, 256);
    int left = face_clamp(cx - (s >> 1), 0, FACE_IMAGE_WIDTH - s);
    int top = face_clamp(cy - (s >> 1), 0, FACE_IMAGE_HEIGHT - s);
    unsigned off[48];
    for (unsigned i = 0; i < 48u; ++i) {
        unsigned o = (((2u * i + 1u) * (unsigned)s * 683u) >> 16u);
        off[i] = o < (unsigned)s ? o : (unsigned)(s - 1);
    }
    for (unsigned y = 0; y < 48u; ++y) {
        const unsigned char *row = pixels + ((unsigned)top + off[y]) * 384u + (unsigned)left;
        unsigned char *out = dst + y * 48u;
        for (unsigned x = 0; x < 48u; ++x)
            out[x] = row[off[x]];
    }
    *out_left = left;
    *out_top = top;
    *out_side = s;
}

struct people_ts_s2_out {
    int obj_sc;
    int cx, cy, w, h;
    int elx, ely, el_sc, el_vis;
    int erx, ery, er_sc, er_vis;
};

static void people_ts_run_stage2(const unsigned char *pixels, int cx, int cy, int side,
                                 struct people_ts_s2_out *res)
{
    const struct bird_ts_layer *L = people_ts_s2_layers;
    int left, top, act_s;
    people_ts_crop_roi_48(pixels, cx, cy, side, people_ts_ws.s2.roi, &left, &top, &act_s);

    /* On-the-fly 2x2 pixel-unshuffle (4*(px-128)) -> stem 4->12 PW on 24x24. */
    const struct bird_ts_layer *stem = &L[0];
    unsigned shift = stem->weight_shift;
    int round = 1 << (shift - 1u);
    for (unsigned y = 0; y < 24u; ++y) {
        const unsigned char *r0 = people_ts_ws.s2.roi + (y * 2u) * 48u;
        const unsigned char *r1 = r0 + 48u;
        int16_t *out_row = people_ts_ws.s2.t1 + y * 24u * 12u;
        for (unsigned x = 0; x < 24u; ++x) {
            _Alignas(4) int16_t feat[4];
            feat[0] = (int16_t)(4 * ((int)r0[x * 2u]      - 128));
            feat[1] = (int16_t)(4 * ((int)r0[x * 2u + 1u] - 128));
            feat[2] = (int16_t)(4 * ((int)r1[x * 2u]      - 128));
            feat[3] = (int16_t)(4 * ((int)r1[x * 2u + 1u] - 128));
            int16_t *out = out_row + x * 12u;
            for (unsigned c = 0; c < 12u; c += 4u) {
                const int32_t *bias = stem->bias + c;
                int sums[4] = {bias[0], bias[1], bias[2], bias[3]};
                bird_dot4(feat, stem->weights + c * 4u, 1u, sums);
                out[c]      = bird_ts_act((sums[0] + round) >> shift, 1);
                out[c + 1u] = bird_ts_act((sums[1] + round) >> shift, 1);
                out[c + 2u] = bird_ts_act((sums[2] + round) >> shift, 1);
                out[c + 3u] = bird_ts_act((sums[3] + round) >> shift, 1);
            }
        }
    }

    bird_ts_conv_dw(people_ts_ws.s2.t1, people_ts_ws.s2.t0, 24u, 24u, &L[1]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p1, 24u, 24u, &L[2], 1);

    bird_ts_conv_dw(people_ts_ws.s2.p1, people_ts_ws.s2.t0, 24u, 24u, &L[3]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p2, 12u, 12u, &L[4], 1);

    bird_ts_conv_dw(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, &L[5]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p3, 6u, 6u, &L[6], 1);

    bird_ts_conv_dw(people_ts_ws.s2.p3, people_ts_ws.s2.t0, 6u, 6u, &L[7]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p3, 6u, 6u, &L[8], 1);

    bird_ts_conv_pw(people_ts_ws.s2.p3, people_ts_ws.s2.t0, 6u, 6u, &L[9], 1);
    bird_ts_upadd_sat(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, 24u);
    bird_ts_conv_dw(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, &L[10]);

    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.t1, 12u, 12u, &L[11], 1);
    bird_ts_upadd_sat(people_ts_ws.s2.p1, people_ts_ws.s2.t1, 24u, 24u, 12u);
    bird_ts_conv_dw(people_ts_ws.s2.p1, people_ts_ws.s2.t1, 24u, 24u, &L[12]);

    /* Final 12->16 head (ch0..12 active, ch13..15 zero pad). */
    bird_ts_conv_pw(people_ts_ws.s2.t1, people_ts_ws.s2.t0, 24u, 24u, &L[13], 0);

    const int16_t *map = people_ts_ws.s2.t0;
    int obj_best = -32768, el_best = -32768, er_best = -32768;
    unsigned oi = 0u, li = 0u, ri = 0u;
    for (unsigned i = 0; i < 576u; ++i) {
        const int16_t *p = map + i * 16u;
        if ((int)p[0] > obj_best) { obj_best = (int)p[0]; oi = i; }
        if ((int)p[5] > el_best)  { el_best  = (int)p[5]; li = i; }
        if ((int)p[8] > er_best)  { er_best  = (int)p[8]; ri = i; }
    }

    const int16_t *op = map + oi * 16u;
    int ox = (int)(oi % 24u), oy = (int)(oi / 24u);
    int odx_q4 = (people_ts_sig_q7((int)op[1]) >> 1) - 16;
    int ody_q4 = (people_ts_sig_q7((int)op[2]) >> 1) - 16;
    int rx_q4 = face_clamp(ox * 32 + odx_q4, 0, 768);
    int ry_q4 = face_clamp(oy * 32 + ody_q4, 0, 768);
    int rw_q4 = people_ts_ext_lut((int)op[3], people_ts_s2_ext_q4_lut);
    int rh_q4 = people_ts_ext_lut((int)op[4], people_ts_s2_ext_q4_lut);

    res->obj_sc = obj_best;
    res->cx = face_clamp(left + people_ts_roi_q4_to_px(rx_q4, act_s), 0, FACE_IMAGE_WIDTH - 1);
    res->cy = face_clamp(top  + people_ts_roi_q4_to_px(ry_q4, act_s), 0, FACE_IMAGE_HEIGHT - 1);
    res->w  = face_clamp(people_ts_roi_q4_to_px(rw_q4, act_s), 12, 144);
    res->h  = face_clamp(people_ts_roi_q4_to_px(rh_q4, act_s), 6, 208);

    const int16_t *lp = map + li * 16u;
    int lx = (int)(li % 24u), ly = (int)(li / 24u);
    int elx_q4 = face_clamp(lx * 32 + ((people_ts_sig_q7((int)lp[6]) + 2) >> 2), 0, 768);
    int ely_q4 = face_clamp(ly * 32 + ((people_ts_sig_q7((int)lp[7]) + 2) >> 2), 0, 768);
    res->el_sc  = el_best;
    res->el_vis = (int)lp[11];
    res->elx    = face_clamp(left + people_ts_roi_q4_to_px(elx_q4, act_s), 0, FACE_IMAGE_WIDTH - 1);
    res->ely    = face_clamp(top  + people_ts_roi_q4_to_px(ely_q4, act_s), 0, FACE_IMAGE_HEIGHT - 1);

    const int16_t *rp = map + ri * 16u;
    int rx = (int)(ri % 24u), ry = (int)(ri / 24u);
    int erx_q4 = face_clamp(rx * 32 + ((people_ts_sig_q7((int)rp[9])  + 2) >> 2), 0, 768);
    int ery_q4 = face_clamp(ry * 32 + ((people_ts_sig_q7((int)rp[10]) + 2) >> 2), 0, 768);
    res->er_sc  = er_best;
    res->er_vis = (int)rp[12];
    res->erx    = face_clamp(left + people_ts_roi_q4_to_px(erx_q4, act_s), 0, FACE_IMAGE_WIDTH - 1);
    res->ery    = face_clamp(top  + people_ts_roi_q4_to_px(ery_q4, act_s), 0, FACE_IMAGE_HEIGHT - 1);
}

static unsigned people_ts_build_eyes(const struct people_ts_s2_out *s2, int bx, int by, int bw, int bh,
                                     struct eye_pair *eyes)
{
    int hw = (bw - 1) >> 1;
    int hh = (bh - 1) >> 1;
    int l_ok = s2->el_vis >= PEOPLE_TS_VIS_GATE && s2->el_sc >= PEOPLE_TS_EYE_SC_GATE &&
               people_ts_abs(s2->elx - bx) <= hw && people_ts_abs(s2->ely - by) <= hh;
    int r_ok = s2->er_vis >= PEOPLE_TS_VIS_GATE && s2->er_sc >= PEOPLE_TS_EYE_SC_GATE &&
               people_ts_abs(s2->erx - bx) <= hw && people_ts_abs(s2->ery - by) <= hh;
    if (l_ok && r_ok &&
        people_ts_abs(s2->elx - s2->erx) + people_ts_abs(s2->ely - s2->ery) < 3) {
        if (s2->el_vis < s2->er_vis) l_ok = 0;
        else r_ok = 0;
    }
    eyes->p[0].x = s2->elx;
    eyes->p[0].y = s2->ely;
    eyes->p[0].score = s2->el_vis;
    eyes->p[1].x = s2->erx;
    eyes->p[1].y = s2->ery;
    eyes->p[1].score = s2->er_vis;
    return (unsigned)(l_ok ? 1u : 0u) | (unsigned)(r_ok ? 2u : 0u);
}

/* Standalone Stage 2 eye localization for native camera faces (job->is_face == 1). */
static inline unsigned people_twostage_eyes(const unsigned char *pixels, const struct face_hit *box,
                                            struct eye_pair *eyes)
{
    struct people_ts_s2_out s2;
    int side = people_ts_box_to_side((int)box->width, (int)box->height, 0);
    people_ts_run_stage2(pixels, (int)box->x, (int)box->y, side, &s2);
    return people_ts_build_eyes(&s2, (int)box->x, (int)box->y, (int)box->width, (int)box->height, eyes);
}

/* Filter eyes against an existing native camera eye so we never duplicate it. */
static inline unsigned people_twostage_filter_known(const struct eye_pair *eyes, unsigned mask,
                                                    int side, int known_x, int known_y)
{
    if (known_x < 0 || !mask) return mask;
    int min_d = side / 6;
    if (min_d < 3) min_d = 3;
    int min_d2 = min_d * min_d;
    unsigned out_mask = 0u;
    for (unsigned i = 0; i < 2u; ++i) {
        if (!(mask & (1u << i))) continue;
        int dx = eyes->p[i].x - known_x;
        int dy = eyes->p[i].y - known_y;
        if (dx * dx + dy * dy >= min_d2) out_mask |= (1u << i);
    }
    return out_mask;
}

/* Full two-stage People AF inference (Stage 1 Dual-Scale S4 -> empty-frame short-circuit -> Stage 2).
 * Returns 1 on acceptance, or 0 on miss. */
static int people_twostage_detect(const unsigned char *pixels, const struct z72_subject_af_roi *roi,
                                  struct face_hit *box, struct eye_pair *eyes, unsigned *eye_mask)
{
    const struct bird_ts_layer *L = people_ts_s1_layers;

    /* 1. Full-frame S4 stem -> s4_dw -> p3_dw -> p3_pw into p3[32x48x24] (0 redundant halo rows). */
    people_ts_s4_stem(pixels, people_ts_ws.s1.scratch.s4_a);
    bird_ts_conv_dw(people_ts_ws.s1.scratch.s4_a, people_ts_ws.s1.main.s4_b, 96u, 64u, &L[1]);
    bird_ts_conv_dw(people_ts_ws.s1.main.s4_b, people_ts_ws.s1.scratch.p3_dw, 96u, 64u, &L[2]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.p3_dw, people_ts_ws.s1.main.p3, 48u, 32u, &L[3], 1);

    /* 2. P4 -> P5 -> P5_ctx -> P6 -> FPN P6..P4. */
    bird_ts_conv_dw(people_ts_ws.s1.main.p3, people_ts_ws.s1.scratch.net.t0, 48u, 32u, &L[4]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p4, 24u, 16u, &L[5], 1);

    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.t0, 24u, 16u, &L[6]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p5, 12u, 8u, &L[7], 1);

    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p5, people_ts_ws.s1.scratch.net.t0, 12u, 8u, &L[8]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.t1, 12u, 8u, &L[9], 1);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t1, people_ts_ws.s1.scratch.net.t0, 12u, 8u, &L[10], 1);
    bird_ts_add_sat(people_ts_ws.s1.scratch.net.p5, people_ts_ws.s1.scratch.net.t0, 12u * 8u * 48u);

    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p5, people_ts_ws.s1.scratch.net.t0, 12u, 8u, &L[11]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.t2, 6u, 4u, &L[12], 1);
    bird_ts_conv_pw_tiled(people_ts_ws.s1.scratch.net.t2, people_ts_ws.s1.scratch.net.t1, 6u, 4u, &L[13], 1);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t1, people_ts_ws.s1.scratch.net.t0, 6u, 4u, &L[14], 1);

    bird_ts_upadd_sat(people_ts_ws.s1.scratch.net.p5, people_ts_ws.s1.scratch.net.t0, 12u, 8u, 48u);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.p5, people_ts_ws.s1.scratch.net.t1, 12u, 8u, &L[15], 1);
    bird_ts_upadd_sat(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.t1, 24u, 16u, 32u);
    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.t0, 24u, 16u, &L[16]);

    /* 3. Coarse P4 Head (24x16) decode before releasing P4 buffers. */
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p4, 24u, 16u, &L[19], 0);
    struct people_ts_cand h4, f4;
    people_ts_decode_grid(people_ts_ws.s1.scratch.net.p4, 24u, 16u, 16u, 0u, people_ts_ext_p4_lut,
                          20, 144, 14, 208, roi, &h4);
    people_ts_decode_grid(people_ts_ws.s1.scratch.net.p4, 24u, 16u, 16u, 5u, people_ts_ext_p4_lut,
                          20, 144, 14, 208, roi, &f4);

    /* 4. FPN P4 -> P3 + smooth + Fine P3 Head (48x32). */
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p4, 24u, 16u, &L[17], 1);
    bird_ts_upadd_sat(people_ts_ws.s1.main.p3, people_ts_ws.s1.scratch.net.p4, 48u, 32u, 24u);
    bird_ts_conv_dw(people_ts_ws.s1.main.p3, people_ts_ws.s1.scratch.p3_f, 48u, 32u, &L[18]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.p3_f, people_ts_ws.s1.main.p3, 48u, 32u, &L[20], 0);

    struct people_ts_cand h3, f3, head, face;
    people_ts_decode_grid(people_ts_ws.s1.main.p3, 48u, 32u, 8u, 0u, people_ts_ext_p3_lut,
                          10, 56, 6, 84, roi, &h3);
    people_ts_decode_grid(people_ts_ws.s1.main.p3, 48u, 32u, 8u, 5u, people_ts_ext_p3_lut,
                          10, 56, 6, 84, roi, &f3);
    people_ts_combine_dual(&h3, &h4, PEOPLE_TS_HP3_OFF, PEOPLE_TS_HP4_OFF, &head);
    people_ts_combine_dual(&f3, &f4, PEOPLE_TS_FP3_OFF, PEOPLE_TS_FP4_OFF, &face);

    /* 5. Head-priority candidate selection + empty-frame Stage 2 short-circuit. */
    int use_head = (head.score >= PEOPLE_TS_HEAD_PREF_FLOOR) || (head.score >= face.score);
    const struct people_ts_cand *pick = use_head ? &head : &face;
    if (pick->score < PEOPLE_TS_S1_PRE_GATE) {
        if (eye_mask) *eye_mask = 0u;
        return 0;
    }

    /* 6. Stage 2 verification, rectangular box blend, and dual-eye localization. */
    struct people_ts_s2_out s2;
    int side = people_ts_box_to_side(pick->w, pick->h, use_head);
    people_ts_run_stage2(pixels, pick->cx, pick->cy, side, &s2);

    int joint = (PEOPLE_TS_JOINT_W1 * pick->score + PEOPLE_TS_JOINT_W2 * s2.obj_sc + 128) >> 8;
    if (joint < PEOPLE_TS_JOINT_GATE || s2.obj_sc < PEOPLE_TS_S2_OBJ_FLOOR) {
        if (eye_mask) *eye_mask = 0u;
        return 0;
    }

    int ox = face_clamp((pick->cx + s2.cx + 1) >> 1, 0, FACE_IMAGE_WIDTH - 1);
    int oy = face_clamp((pick->cy + s2.cy + 1) >> 1, 0, FACE_IMAGE_HEIGHT - 1);
    int ow = face_clamp((pick->w  + s2.w  + 1) >> 1, 16, 128);
    int oh = face_clamp((pick->h  + s2.h  + 1) >> 1, 2, 192);
    int max_w = 2 * (ox < FACE_IMAGE_WIDTH - 1 - ox ? ox : FACE_IMAGE_WIDTH - 1 - ox);
    int max_h = 2 * (oy < FACE_IMAGE_HEIGHT - 1 - oy ? oy : FACE_IMAGE_HEIGHT - 1 - oy);
    if (ow > max_w) ow = max_w;
    if (oh > max_h) oh = max_h;
    if (ow < 16 || oh < 2 || (roi && !z72_subject_af_contains(roi, (unsigned)ox, (unsigned)oy))) {
        if (eye_mask) *eye_mask = 0u;
        return 0;
    }

    box->x = (unsigned)ox;
    box->y = (unsigned)oy;
    box->width = (unsigned)ow;
    box->height = (unsigned)oh;
    box->score = joint;

    unsigned em = 0u;
    if (eyes) em = people_ts_build_eyes(&s2, ox, oy, ow, oh, eyes);
    if (eye_mask) *eye_mask = em;
    return 1;
}

#endif /* Z72_PEOPLE_TWOSTAGE_INFER_H */
