/* SPDX-License-Identifier: MIT */
/* Freestanding pure-integer ARMv7-A fast convolution helpers for pet_af.
 * Modeled on upstream bird_twostage_conv.h (PR #45):
 *   1. pet_fast_conv_pw_tiled : L1D-cache-tiled 1x1 pointwise conv (4 output channels outer loop)
 *   2. pet_fast_conv_dw       : 3x3 depthwise conv with pre-increment sliding window,
 *                               smlabb/smlatt dual-channel MAC, usat #13 & pkhbt packed writeback.
 * Keeps zero float, zero heap, zero libm, and C11 strict-UB safety.
 */
#ifndef Z72_PET_FAST_CONV_H
#define Z72_PET_FAST_CONV_H

#include <stdint.h>
#include "../bird_af/bird_dot4.h"
#include "../bird_af/bird_fixed_infer.h"

static inline int16_t pet_fast_act(int value, int relu)
{
#if defined(__arm__)
    if (relu) __asm__("usat %0, #13, %1" : "=r"(value) : "r"(value) : "cc");
    else __asm__("ssat %0, #14, %1" : "=r"(value) : "r"(value) : "cc");
    return (int16_t)value;
#else
    return (int16_t)bird_fixed_clamp(value, relu ? 0 : -8192, 8191);
#endif
}

/* L1D-cache-tiled 1x1 pointwise conv (out & in must be multiples of 4).
 * Reuses each 4-channel weight block across all pixels in the tile. */
static inline void pet_fast_conv_pw_tiled(const int16_t *src, int16_t *dst,
                                          unsigned width, unsigned height,
                                          const struct bird_fixed_layer *layer, int relu)
{
    unsigned in = layer->in, out = layer->out, shift = layer->weight_shift;
    unsigned groups = in >> 2u;
    int round = shift ? (1 << (shift - 1u)) : 0;
    unsigned npix = width * height;
    for (unsigned c = 0u; c < out; c += 4u) {
        const int16_t *w_block = layer->weights + c * in;
        const int32_t b0 = layer->bias[c];
        const int32_t b1 = layer->bias[c + 1u];
        const int32_t b2 = layer->bias[c + 2u];
        const int32_t b3 = layer->bias[c + 3u];
        for (unsigned i = 0u; i < npix; ++i) {
            const int16_t *pixel = src + i * in;
            int16_t *output = dst + i * out + c;
            int sums[4] = {b0, b1, b2, b3};
            bird_dot4(pixel, w_block, groups, sums);
            output[0] = pet_fast_act((sums[0] + round) >> shift, relu);
            output[1] = pet_fast_act((sums[1] + round) >> shift, relu);
            output[2] = pet_fast_act((sums[2] + round) >> shift, relu);
            output[3] = pet_fast_act((sums[3] + round) >> shift, relu);
        }
    }
}

static inline void pet_fast_dw_border_px(const int16_t *src, int16_t *output,
                                         unsigned width, unsigned height,
                                         unsigned sy, unsigned sx, unsigned in,
                                         unsigned shift, int round, int relu,
                                         const int16_t *weights, const int32_t *bias,
                                         const int16_t *zero)
{
    const int16_t *p[9];
    for (int dy = -1; dy <= 1; ++dy) {
        unsigned yy = sy + (unsigned)dy;
        const int16_t *row = (yy < height) ? src + yy * width * in : (const int16_t *)0;
        for (int dx = -1; dx <= 1; ++dx) {
            unsigned xx = sx + (unsigned)dx;
            p[3 * (dy + 1) + (dx + 1)] = (row && xx < width) ? row + xx * in : zero;
        }
    }
#if defined(__arm__)
    for (unsigned c = 0u; c < in; c += 2u) {
        int lo = bias[c], hi = bias[c + 1u];
        const int16_t *w = weights + c;
        for (unsigned tap = 0u; tap < 9u; ++tap) {
            bird_word a = *(const bird_word *)(p[tap] + c);
            bird_word b = *(const bird_word *)(w + tap * in);
            __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1"
                    : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
        }
        output[c]      = pet_fast_act((lo + round) >> shift, relu);
        output[c + 1u] = pet_fast_act((hi + round) >> shift, relu);
    }
#else
    for (unsigned c = 0u; c < in; ++c) {
        int sum = bias[c];
        for (unsigned tap = 0u; tap < 9u; ++tap)
            sum += p[tap][c] * weights[tap * in + c];
        output[c] = pet_fast_act((sum + round) >> shift, relu);
    }
#endif
}

/* 3x3 depthwise conv (even channels <= 72, stride 1 or 2).
 * Pre-increment interior sliding window avoids past-the-end pointer UB and Thumb-2 register spills. */
static inline void pet_fast_conv_dw(const int16_t *src, int16_t *dst,
                                    unsigned width, unsigned height,
                                    const struct bird_fixed_layer *layer, int relu)
{
    static _Alignas(4) const int16_t zero[72] = {0};
    unsigned in = layer->in, step = layer->stride, shift = layer->weight_shift;
    unsigned ow = width >> (step - 1u), oh = height >> (step - 1u);
    int round = shift ? (1 << (shift - 1u)) : 0;
    const int16_t *weights = layer->weights;
    const int32_t *bias = layer->bias;
    unsigned row_s = width * in;

    for (unsigned y = 0u; y < oh; ++y) {
        unsigned sy = y * step;
        int16_t *dst_row = dst + y * ow * in;
        if (sy == 0u || sy + 1u >= height) {
            for (unsigned x = 0u; x < ow; ++x)
                pet_fast_dw_border_px(src, dst_row + x * in, width, height, sy, x * step,
                                      in, shift, round, relu, weights, bias, zero);
            continue;
        }
        pet_fast_dw_border_px(src, dst_row, width, height, sy, 0u,
                              in, shift, round, relu, weights, bias, zero);
        unsigned x_end = (step == 1u)
            ? (ow > 1u ? ow - 1u : 1u)
            : ((ow * 2u - 1u < width) ? ow : (ow > 1u ? ow - 1u : 1u));
        const int16_t *r0_base = src + (sy - 1u) * row_s;
#if defined(__arm__)
        if (step == 1u && relu && x_end > 1u) {
            for (unsigned c = 0u; c < in; c += 2u) {
                int b0 = bias[c] + round, b1 = bias[c + 1u] + round;
                bird_word wc[9];
                const int16_t *wp = weights + c;
                for (unsigned t = 0u; t < 9u; ++t) wc[t] = *(const bird_word *)(wp + t * in);
                const int16_t *p0 = r0_base + in + c;
                const int16_t *p1 = p0 + row_s;
                const int16_t *p2 = p1 + row_s;
                bird_word a00 = *(const bird_word *)(p0 - in), a01 = *(const bird_word *)p0;
                bird_word a10 = *(const bird_word *)(p1 - in), a11 = *(const bird_word *)p1;
                bird_word a20 = *(const bird_word *)(p2 - in), a21 = *(const bird_word *)p2;
                int16_t *out = dst_row + c;
                for (unsigned x = 1u; x < x_end; ++x) {
                    p0 += in; p1 += in; p2 += in; out += in;
                    int lo = b0, hi = b1;
                    bird_word a02 = *(const bird_word *)p0;
                    bird_word a12 = *(const bird_word *)p1;
                    bird_word a22 = *(const bird_word *)p2;
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a00), "r"(wc[0]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a01), "r"(wc[1]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a02), "r"(wc[2]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a10), "r"(wc[3]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a11), "r"(wc[4]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a12), "r"(wc[5]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a20), "r"(wc[6]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a21), "r"(wc[7]));
                    __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a22), "r"(wc[8]));
                    lo >>= shift; hi >>= shift;
                    bird_word packed;
                    __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                            : "+r"(lo), "+r"(hi), "=r"(packed) : : "cc");
                    *(bird_word *)out = packed;
                    a00 = a01; a01 = a02;
                    a10 = a11; a11 = a12;
                    a20 = a21; a21 = a22;
                }
            }
        } else
#endif
        {
            for (unsigned x = 1u; x < x_end; ++x) {
                unsigned off = (x * step) * in;
                const int16_t *r0 = r0_base + off;
                const int16_t *r1 = r0 + row_s;
                const int16_t *r2 = r1 + row_s;
                int16_t *out = dst_row + x * in;
                for (unsigned c = 0u; c < in; ++c) {
                    int sum = bias[c]
                        + (r0 - in)[c] * weights[c]
                        + r0[c]        * weights[in + c]
                        + r0[c + in]   * weights[2u * in + c]
                        + (r1 - in)[c] * weights[3u * in + c]
                        + r1[c]        * weights[4u * in + c]
                        + r1[c + in]   * weights[5u * in + c]
                        + (r2 - in)[c] * weights[6u * in + c]
                        + r2[c]        * weights[7u * in + c]
                        + r2[c + in]   * weights[8u * in + c];
                    out[c] = pet_fast_act((sum + round) >> shift, relu);
                }
            }
        }
        if (x_end < ow)
            pet_fast_dw_border_px(src, dst_row + x_end * in, width, height, sy, x_end * step,
                                  in, shift, round, relu, weights, bias, zero);
    }
}

/* Dispatch helper: routes eligible PW (kernel==1, mult-of-4) and DW (kernel==3, even<=72)
 * to the fast PR #45 kernels, falling back cleanly to bird_fixed_conv otherwise. */
static inline void pet_fast_conv(const int16_t *src, int16_t *dst,
                                 unsigned width, unsigned height,
                                 const struct bird_fixed_layer *layer, int relu)
{
    if (layer->depthwise && layer->kernel == 3u && layer->in <= 72u && !(layer->in & 1u) &&
        (layer->stride == 1u || layer->stride == 2u)) {
        pet_fast_conv_dw(src, dst, width, height, layer, relu);
        return;
    }
    if (!layer->depthwise && layer->kernel == 1u && layer->stride == 1u &&
        !(layer->in & 3u) && !(layer->out & 3u)) {
        pet_fast_conv_pw_tiled(src, dst, width, height, layer, relu);
        return;
    }
    bird_fixed_conv(src, dst, width, height, layer, relu);
}

#if defined(__arm__)
static inline unsigned pet_s8_byte_reduce(bird_word value, int maximum)
{
    unsigned res = value & 255u;
    for (unsigned s = 8u; s < 32u; s += 8u) {
        unsigned b = (value >> s) & 255u;
        res = maximum ? (b > res ? b : res) : (b < res ? b : res);
    }
    return res;
}
#endif

/* Pixel-level 8-channel S8 feature extractor (PR #45 bird_ts_s8_input formula).
 * Writes directly to dst (48 * 32 * 8 int16_t) with zero intermediate memcpy.
 * Uses ARMv7-A usada8/usub8/sel SIMD fast path when frame is 4-byte aligned. */
static inline void pet_s8_input(const uint8_t *frame, int16_t *dst)
{
    for (unsigned y = 0u; y < BIRD_BODY_H; ++y) {
        for (unsigned x = 0u; x < BIRD_BODY_W; ++x) {
            const uint8_t *p = frame + (8u * y) * BIRD_FRAME_W + 8u * x;
            int16_t *out = dst + (y * BIRD_BODY_W + x) * 8u;
            int q0, q1, q2, q3, hi, lo;
#if defined(__arm__)
            if (!((uintptr_t)frame & 3u)) {
                bird_word vlo = 0xffffffffu, vhi = 0u;
                int qs[4];
                for (unsigned i = 0u; i < 4u; ++i) {
                    const uint8_t *q = p + (i >> 1u) * (4u * BIRD_FRAME_W) + (i & 1u) * 4u;
                    unsigned total = 0u;
                    for (unsigned yy = 0u; yy < 4u; ++yy) {
                        bird_word v = *(const bird_word *)(q + yy * BIRD_FRAME_W), tmp;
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
                lo = (int)pet_s8_byte_reduce(vlo, 0);
                hi = (int)pet_s8_byte_reduce(vhi, 1);
            } else
#endif
            {
                unsigned ulo = 255u, uhi = 0u;
                int qs[4];
                for (unsigned i = 0u; i < 4u; ++i) {
                    const uint8_t *q = p + (i >> 1u) * (4u * BIRD_FRAME_W) + (i & 1u) * 4u;
                    unsigned sum = 0u;
                    for (unsigned yy = 0u; yy < 4u; ++yy) {
                        for (unsigned xx = 0u; xx < 4u; ++xx) {
                            unsigned px = q[yy * BIRD_FRAME_W + xx];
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
            out[5] = (int16_t)bird_fixed_clamp(((q1 + q3) - (q0 + q2)) >> 1, -512, 511);
            out[6] = (int16_t)bird_fixed_clamp(((q2 + q3) - (q0 + q1)) >> 1, -512, 511);
            out[7] = (int16_t)bird_fixed_clamp(((q0 + q1 + q2 + q3) >> 2) + 512 - 4 * lo, 0, 1020);
        }
    }
}

#endif
