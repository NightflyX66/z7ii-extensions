/* SPDX-License-Identifier: MIT */
/* Fixed-point helpers shared by every core file. Freestanding, integer only. */
#ifndef PS_FIXED_H
#define PS_FIXED_H

#include <stdint.h>
#include <stddef.h>

#if defined(__GNUC__) || defined(__clang__)
#define PS_INLINE static inline __attribute__((always_inline))
#define PS_LIKELY(x) __builtin_expect(!!(x), 1)
#define PS_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define PS_INLINE static inline
#define PS_LIKELY(x) (x)
#define PS_UNLIKELY(x) (x)
#endif

/* Hardware divide is used when the compiler says it exists (desktop, or a camera build
 * with -mcpu=cortex-a7); otherwise a shift-subtract loop. Never emits __aeabi_* calls. */
#if defined(__ARM_ARCH) && !defined(__aarch64__) && !(defined(__ARM_FEATURE_IDIV) && __ARM_FEATURE_IDIV)
#define PS_SOFT_DIVIDE 1
#endif

PS_INLINE uint32_t ps_udiv32(uint32_t n, uint32_t d)
{
    if (!d) return 0xffffffffu;
#ifdef PS_SOFT_DIVIDE
    uint32_t q = 0, r = 0;
    for (int i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= 1u << i; }
    }
    return q;
#else
    return n / d;
#endif
}

PS_INLINE uint64_t ps_udiv64(uint64_t n, uint64_t d)
{
    if (!d) return ~(uint64_t)0;
#if defined(PS_SOFT_DIVIDE) || (defined(__ARM_ARCH) && !defined(__aarch64__))
    /* 64-bit division is a libgcc call on 32-bit ARM even with idiv. */
    if (!(n >> 32) && !(d >> 32)) return ps_udiv32((uint32_t)n, (uint32_t)d);
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= (uint64_t)1 << i; }
    }
    return q;
#else
    return n / d;
#endif
}

PS_INLINE int32_t ps_sdiv32(int32_t n, int32_t d)
{
    uint32_t un = n < 0 ? (uint32_t)(-(int64_t)n) : (uint32_t)n;
    uint32_t ud = d < 0 ? (uint32_t)(-(int64_t)d) : (uint32_t)d;
    uint32_t q = ps_udiv32(un, ud);
    return ((n < 0) != (d < 0)) ? -(int32_t)q : (int32_t)q;
}

PS_INLINE int64_t ps_sdiv64(int64_t n, int64_t d)
{
    uint64_t un = n < 0 ? (uint64_t)(-n) : (uint64_t)n;
    uint64_t ud = d < 0 ? (uint64_t)(-d) : (uint64_t)d;
    uint64_t q = ps_udiv64(un, ud);
    return ((n < 0) != (d < 0)) ? -(int64_t)q : (int64_t)q;
}

/* Integer square root (floor). */
PS_INLINE uint32_t ps_isqrt64(uint64_t v)
{
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (uint32_t)r;
}

PS_INLINE uint32_t ps_isqrt32(uint32_t v) { return ps_isqrt64(v); }

PS_INLINE int32_t ps_abs32(int32_t v) { return v < 0 ? -v : v; }
PS_INLINE int32_t ps_min32(int32_t a, int32_t b) { return a < b ? a : b; }
PS_INLINE int32_t ps_max32(int32_t a, int32_t b) { return a > b ? a : b; }
PS_INLINE int32_t ps_clamp32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
PS_INLINE int64_t ps_clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Arithmetic shift right with rounding (works for negative values). */
PS_INLINE int32_t ps_rshr32(int32_t v, unsigned s) { return s ? (v + (1 << (s - 1))) >> s : v; }
PS_INLINE int64_t ps_rshr64(int64_t v, unsigned s) { return s ? (v + ((int64_t)1 << (s - 1))) >> s : v; }

/* Leading zero count for nonzero values. */
PS_INLINE unsigned ps_clz32(uint32_t v) { return v ? (unsigned)__builtin_clz(v) : 32u; }
PS_INLINE unsigned ps_clz64(uint64_t v) { return v ? (unsigned)__builtin_clzll(v) : 64u; }

PS_INLINE void ps_zero(void *dst, size_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    if (!(((uintptr_t)d | bytes) & 3u)) {
        uint32_t *w = (uint32_t *)dst;
        for (size_t i = 0; i < (bytes >> 2); ++i) w[i] = 0;
        return;
    }
    for (size_t i = 0; i < bytes; ++i) d[i] = 0;
}

PS_INLINE void ps_copy(void *dst, const void *src, size_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (!(((uintptr_t)d | (uintptr_t)s | bytes) & 3u)) {
        uint32_t *wd = (uint32_t *)dst;
        const uint32_t *ws = (const uint32_t *)src;
        for (size_t i = 0; i < (bytes >> 2); ++i) wd[i] = ws[i];
        return;
    }
    for (size_t i = 0; i < bytes; ++i) d[i] = s[i];
}

/* exp2(-x) for x in Q12 (x >= 0), result Q15 (32768 = 1.0). Table-free, accurate to ~1e-4. */
PS_INLINE uint32_t ps_exp2_neg_q12(uint32_t x_q12)
{
    uint32_t ip = x_q12 >> 12;
    if (ip >= 16) return 0;
    uint32_t f = x_q12 & 4095u;              /* fractional part Q12 */
    /* 2^-f ~ minimax cubic on [0,1]: 0.99990 - f*(0.69108 - f*(0.23059 - f*0.03951)), Q15 */
    uint32_t t = 1295u;                       /* 0.03951 */
    t = 7556u - ((t * f) >> 12);             /* 0.23059 */
    t = 22645u - ((t * f) >> 12);            /* 0.69108 */
    uint32_t v = 32765u - ((t * f) >> 12);
    return v >> ip;
}

#endif
