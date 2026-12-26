/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRCRAFT_MODEL_H
#define Z72_AIRCRAFT_MODEL_H

#include <stdint.h>
#include "aircraft_weights.h"

enum {
    AIRCRAFT_FRAME_W = 384,
    AIRCRAFT_FRAME_H = 256
};

struct aircraft_box {
    int score;
    unsigned x, y, width, height;
};

/* Shared mutually exclusive workspace: 288.0 KiB (294,912 B). */
static _Alignas(4) struct {
    union {
        int16_t s4_a[64 * 96 * 12];
        struct {
            int16_t p4[16 * 24 * 32];
            int16_t p5[8 * 12 * 48];
            int16_t t0[16 * 24 * 48];
            int16_t t1[16 * 24 * 32];
            int16_t t2[8 * 12 * 64];
        } net;
        int16_t p3_f[32 * 48 * 24];
    } scratch;
    union {
        int16_t s4_b[64 * 96 * 12];
        struct {
            int16_t p3[32 * 48 * 24];
            int16_t p3_tmp[32 * 48 * 12];
            int16_t out_p3[32 * 48 * 8];
        } s;
    } main;
} aircraft_ws;

static inline int aircraft_sig_q7(int v_q9)
{
    int idx = (v_q9 + 2048 + 16) >> 5;
    if (idx < 0) idx = 0;
    else if (idx > 128) idx = 128;
    return (int)aircraft_sig_q7_lut[idx];
}

static inline int aircraft_ext(int v_q9, const uint16_t *lut)
{
    int idx = (v_q9 + 1536 + 8) >> 4;
    if (idx < 0) idx = 0;
    else if (idx > 192) idx = 192;
    return (int)lut[idx];
}

/* Full-frame 2x2 avg -> 2x2 pixel-unshuffle + stem 4->12 PW into 64x96x12. */
static void aircraft_s4_stem(const unsigned char *pixels, int16_t *dst)
{
    const struct bird_ts_layer *layer = &aircraft_layers[0];
    const int16_t *w_base = layer->weights;
    const int32_t *b_base = layer->bias;
    unsigned shift = layer->weight_shift;
    int round = 1 << (shift - 1u);
    for (unsigned sy = 0; sy < 64u; ++sy) {
        const unsigned char *r0 = pixels + (sy * 4u) * 384u;
        const unsigned char *r1 = r0 + 384u;
        const unsigned char *r2 = r1 + 384u;
        const unsigned char *r3 = r2 + 384u;
        int16_t *out_row = dst + sy * 96u * 12u;
        for (unsigned sx = 0; sx < 96u; ++sx) {
            unsigned x = sx * 4u;
            int f0 = 4 * ((((int)r0[x]      + (int)r0[x + 1u] + (int)r1[x]      + (int)r1[x + 1u] + 2) >> 2) - 128);
            int f1 = 4 * ((((int)r0[x + 2u] + (int)r0[x + 3u] + (int)r1[x + 2u] + (int)r1[x + 3u] + 2) >> 2) - 128);
            int f2 = 4 * ((((int)r2[x]      + (int)r2[x + 1u] + (int)r3[x]      + (int)r3[x + 1u] + 2) >> 2) - 128);
            int f3 = 4 * ((((int)r2[x + 2u] + (int)r2[x + 3u] + (int)r3[x + 2u] + (int)r3[x + 3u] + 2) >> 2) - 128);
            int16_t *out = out_row + sx * 12u;
#if defined(__arm__)
            bird_word v01, v23;
            __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v01) : "r"(f0), "r"(f1));
            __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v23) : "r"(f2), "r"(f3));
            const bird_word *wp = (const bird_word *)w_base;
            for (unsigned c = 0; c < 12u; c += 4u, wp += 8u) {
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
            for (unsigned c = 0; c < 12u; c += 4u) {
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

static struct aircraft_box aircraft_decode_grid(const int16_t *map, unsigned gw, unsigned gh,
                                                unsigned stride, const uint16_t *ext_lut,
                                                unsigned left, unsigned top, unsigned right, unsigned bottom)
{
    struct aircraft_box best = {-32768, 0u, 0u, 0u, 0u};
    int half = (int)(stride >> 1u);
    int scale = (int)(stride << 1u);
    for (unsigned y = 0; y < gh; ++y) {
        const int16_t *row = map + y * gw * 8u;
        for (unsigned x = 0; x < gw; ++x) {
            const int16_t *v = row + x * 8u;
            int sc = (int)v[0];
            if (sc <= best.score) continue;
            int dx = ((scale * aircraft_sig_q7((int)v[1]) + 64) >> 7) - half;
            int dy = ((scale * aircraft_sig_q7((int)v[2]) + 64) >> 7) - half;
            unsigned px = (unsigned)bird_ts_clamp((int)(stride * x) + dx, 1, AIRCRAFT_FRAME_W - 2);
            unsigned py = (unsigned)bird_ts_clamp((int)(stride * y) + dy, 1, AIRCRAFT_FRAME_H - 2);
            if (px < left || px >= right || py < top || py >= bottom) continue;
            unsigned bw = (unsigned)bird_ts_clamp(aircraft_ext((int)v[3], ext_lut), 4, AIRCRAFT_FRAME_W - 1);
            unsigned bh = (unsigned)bird_ts_clamp(aircraft_ext((int)v[4], ext_lut), 4, AIRCRAFT_FRAME_H - 1);
            best.score = sc;
            best.x = px;
            best.y = py;
            best.width = bw;
            best.height = bh;
        }
    }
    return best;
}

static struct aircraft_box aircraft_propose(const unsigned char *frame,
                                            unsigned left, unsigned top, unsigned right, unsigned bottom)
{
    const struct bird_ts_layer *L = aircraft_layers;

    aircraft_s4_stem(frame, aircraft_ws.main.s4_b);
    bird_ts_conv_dw(aircraft_ws.main.s4_b, aircraft_ws.scratch.s4_a, 96u, 64u, &L[1]);

    bird_ts_conv_dw(aircraft_ws.scratch.s4_a, aircraft_ws.main.s.p3_tmp, 96u, 64u, &L[2]);
    bird_ts_conv_pw(aircraft_ws.main.s.p3_tmp, aircraft_ws.main.s.p3, 48u, 32u, &L[3], 1);

    bird_ts_conv_dw(aircraft_ws.main.s.p3, aircraft_ws.scratch.net.t0, 48u, 32u, &L[4]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.p4, 24u, 16u, &L[5], 1);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u, 16u, &L[6]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 24u, 16u, &L[7], 1);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t1, 24u, 16u, &L[8], 1);
    bird_ts_add_sat(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u * 16u * 32u);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t0, 24u, 16u, &L[9]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.p5, 12u, 8u, &L[10], 1);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[11]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t2, 12u, 8u, &L[12], 1);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t2, aircraft_ws.scratch.net.t0, 12u, 8u, &L[13], 1);
    bird_ts_add_sat(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u * 8u * 48u);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[14]);
    bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t1, 6u, 4u, &L[15], 1);
    bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 6u, 4u, &L[16], 1);
    bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t1, 6u, 4u, &L[17], 1);
    bird_ts_upadd_sat(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t1, 12u, 8u, 48u);

    bird_ts_conv_pw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[18], 1);
    bird_ts_upadd_sat(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t0, 24u, 16u, 32u);
    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u, 16u, &L[19]);

    bird_ts_conv_pw(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 24u, 16u, &L[20], 0);
    struct aircraft_box p4 = aircraft_decode_grid(aircraft_ws.scratch.net.t0, 24u, 16u, 16u,
                                                  aircraft_ext_p4_lut, left, top, right, bottom);

    bird_ts_conv_pw(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 24u, 16u, &L[21], 1);
    bird_ts_upadd_sat(aircraft_ws.main.s.p3, aircraft_ws.scratch.net.t0, 48u, 32u, 24u);

    bird_ts_conv_dw(aircraft_ws.main.s.p3, aircraft_ws.scratch.p3_f, 48u, 32u, &L[22]);
    bird_ts_conv_pw(aircraft_ws.scratch.p3_f, aircraft_ws.main.s.out_p3, 48u, 32u, &L[23], 0);
    struct aircraft_box p3 = aircraft_decode_grid(aircraft_ws.main.s.out_p3, 48u, 32u, 8u,
                                                  aircraft_ext_p3_lut, left, top, right, bottom);

    if (p4.score > -32768) {
        int p4_adj = p4.score + AIRCRAFT_P4_OFF_Q9;
        if (p3.score == -32768 || p4_adj > p3.score) {
            p4.score = p4_adj;
            return p4;
        }
    }
    return p3;
}
#endif /* Z72_AIRCRAFT_MODEL_H */
