/* SPDX-License-Identifier: MIT */
/*
 * ps_core: portable pixel-shift / multi-frame super-resolution merge core.
 *
 * The same sources build for the camera module (clang --target=arm-none-eabi,
 * -mcpu=cortex-a9 -mthumb -mfloat-abi=soft -ffreestanding, no libc, no libgcc,
 * link with --no-undefined) and for the macOS desktop tool.
 *
 * Hard rules for every file in core/ (checked by tools/z7ii_pixelshift/scripts/check_core.sh):
 *   - C11, freestanding. Only <stdint.h>, <stddef.h> and core headers.
 *   - No float, no double (soft-float would need libgcc). Fixed point only.
 *   - No '/' or '%' on runtime values: use ps_udiv32()/ps_udiv64() from ps_fixed.h
 *     (division by a compile-time constant power of two must be written as a shift).
 *   - No malloc: all memory comes from a caller-provided ps_arena.
 *   - No libc calls (memset/memcpy): use ps_zero()/ps_copy() from ps_fixed.h.
 *   - No static mutable state: everything lives in the context, so two workers can run.
 *
 * Coordinate conventions
 *   - Raw coordinates are full-frame sensor coordinates (0..raw_width-1, 0..raw_height-1).
 *     The CFA is RGGB at (even x, even y) in raw coordinates (Z 7II: checked by the reader).
 *   - The active area is [left, left+width) x [top, top+height).
 *   - Output pixel (i, j) at scale s sits at reference raw position
 *         x = left + j/s,  y = top + i/s
 *     (pixel centres aligned at j = 0, same as the legacy merge's 2x phase layout).
 *   - A displacement d_n(q) is the position, in frame n raw coordinates, of the scene point
 *     seen at reference raw position q, minus q:  q_n = q + d_n(q).
 *     Example from the legacy plan: a frame taken after a +1 px X command has d = (-1, 0).
 *   - Displacements are Q8 (1/256 raw pixel) in int32.
 */
#ifndef PS_CORE_H
#define PS_CORE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS_MAX_FRAMES = 32 };

/* Raw clip level of the Z 7II in 14-bit NEFs (both the lossless and the packed mode, every
 * ISO): 16383, the ADC maximum. Measured on public Z 7II NEFs with clipped highlights, ISO 31
 * to 102400, all four CFA sites; the response is linear within 0.3 % up to it
 * (docs/advanced-pixel-shift/RESULTS.md, "Clip level"). ps_frame_info.white is this value,
 * and the merge treats samples at or above it as clipped. */
enum { PS_Z7II_WHITE = 16383 };

enum ps_status {
    PS_OK = 0,
    PS_ERR_ARGS = 1,
    PS_ERR_MEMORY = 2,
    PS_ERR_READ = 3,
    PS_ERR_WRITE = 4,
    PS_ERR_CANCELLED = 5,
    PS_ERR_ALIGN = 6,        /* ps_align: no frame other than the reference aligned
                              * (frames_aligned == 1). A single frame that fails is only
                              * dropped from the merge, without an error.               */
};

enum ps_algorithm {
    PS_ALG_FAST = 0,         /* global alignment, isotropic kernel, no robustness           */
    PS_ALG_ADAPTIVE = 1,     /* local field, anisotropic LUT kernels, robustness            */
    PS_ALG_HANDHELD = 2,     /* adaptive + wide search, dense field, motion-aware fallback  */
    /* PS_ALG_LEGACY and PS_ALG_REFERENCE live in the desktop tool, not in the core. */
};

enum ps_motion_mode { PS_MOTION_OFF = 0, PS_MOTION_ON = 1, PS_MOTION_AUTO = 2 };

/* ----------------------------------------------------------------- memory */
typedef struct ps_arena {
    uint8_t *base;
    size_t size;
    size_t used;
    size_t peak;
    uint32_t allocations;
} ps_arena;

void  ps_arena_init(ps_arena *a, void *base, size_t size);
/* 64-byte aligned bump allocation; returns 0 when exhausted (never aborts). */
void *ps_arena_alloc(ps_arena *a, size_t bytes);
size_t ps_arena_mark(const ps_arena *a);
void  ps_arena_release(ps_arena *a, size_t mark);

/* ----------------------------------------------------------- frame metadata */
typedef struct ps_frame_info {
    uint32_t raw_width, raw_height;      /* 8288 x 5520 on the Z 7II                     */
    uint32_t left, top, width, height;   /* active area: 16, 8, 8256, 5504               */
    uint16_t black[4];                   /* per CFA site R, G1, G2, B                    */
    uint16_t white;                      /* clip level: PS_Z7II_WHITE (16383) for 14-bit */
    uint32_t wb_q10[4];                  /* as-shot multipliers R, G1, G2, B, Q10        */
    uint32_t iso;                        /* ISO speed                                    */
    uint32_t exposure_num, exposure_den; /* shutter time as a rational                   */
    int32_t  recorded_dx_q8, recorded_dy_q8; /* IBIS position from MakerNote 0x54, Q8     */
    uint8_t  recorded_valid;
    uint8_t  orientation;                /* TIFF orientation 1..8                         */
} ps_frame_info;

/* --------------------------------------------------------------- platform */
typedef struct ps_source {
    void *ctx;
    /* Read raw rows [y0, y0+rows) of frame `frame` (full raw width, u16, stride
     * raw_width) into dst. y0 may be < 0 or rows may run past raw_height: the
     * implementation must clamp (replicate edge rows of the same CFA parity).
     * Sequential calls with increasing y0 are the fast path. Returns 0 on success. */
    int (*read_rows)(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst);
} ps_source;

typedef struct ps_hal {
    void *ctx;
    uint32_t (*ticks_us)(void *ctx);                 /* monotonic microseconds, may wrap */
    int  (*cancelled)(void *ctx);                    /* nonzero = stop now               */
    void (*progress)(void *ctx, unsigned permille);  /* 0..1000                          */
    void (*yield)(void *ctx);                        /* optional, may be 0               */
} ps_hal;

/* Merged output: linear camera RGB, black subtracted, scaled so that the
 * sensor white point maps to 65535, NOT white balanced, no gamma.
 * Rows arrive in order. rgb is interleaved R,G,B u16, `rows` x out_width. */
typedef struct ps_sink {
    void *ctx;
    int (*emit_rows)(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb);
    /* Optional diagnostics: per-output-row robustness/coverage map (u8, out_width).
     * 255 = all frames trusted, 0 = only the reference contributed. May be 0. */
    int (*emit_mask)(void *ctx, uint32_t y0, uint32_t rows, const uint8_t *mask);
} ps_sink;

/* ------------------------------------------------------------- parameters */
typedef struct ps_params {
    uint8_t  algorithm;          /* enum ps_algorithm                                    */
    uint8_t  scale;              /* 1 or 2                                               */
    uint8_t  motion;             /* enum ps_motion_mode                                  */
    uint8_t  reference_frame;    /* index of the reference frame (default 0)             */
    uint16_t band_rows;          /* output rows per band (multiple of 2*scale), 0 = auto */

    /* alignment */
    uint16_t grid_step;          /* raw px between field nodes (default 512, handheld 128) */
    uint16_t patch;              /* patch size in quad (2x2) pixels (default 32)         */
    uint16_t search;             /* integer search radius in quad pixels (default 2, handheld 16; max 500) */
    uint8_t  ica_iterations;     /* inverse-compositional LK iterations (default 4)      */
    uint8_t  field_model;        /* 0 = translation, 1 = affine, 2 = affine + local residual */
    uint8_t  motion_pairs;       /* robust modes: 1 (default) = same-site motion test also
                                  * between two non-reference frames (one more frame buffer
                                  * of arena, ~2-2.5 MB on the Z 7II); 0 = only frames that
                                  * land green on green on the reference are tested     */
    uint8_t  local_motion;       /* robust modes: 1 = per-tile local motion search in the
                                  * merge (ps_merge.c mg_local, opt-in after the held-out
                                  * check in RESULTS.md: it helped only the synthetic chart
                                  * at 8 frames and costs time); 0 (default) = off, no tile
                                  * offset arrays in the arena                           */

    /* kernel (Wronski 2019 / Lafenetre 2023 names), all Q12 */
    uint32_t k_detail_q12;       /* base kernel sigma in raw px Q12; 0 = auto (0.30 px, 0.15 px at scale 2 with 16+ frames) */
    uint32_t k_denoise_q12;      /* flat-area enlargement (default 3.0)                  */
    uint32_t d_th_q12;           /* edge-strength threshold                              */
    uint32_t d_tr_q12;           /* edge-strength transition                             */
    uint32_t k_stretch_q12;      /* along-edge stretch (default 4.0)                     */
    uint32_t k_shrink_q12;       /* across-edge shrink (default 2.0)                     */

    /* robustness, Q12 */
    uint32_t rob_t_q12;          /* 0.12                                                 */
    uint32_t rob_s1_q12;         /* scale when the local flow is irregular (2)           */
    uint32_t rob_s2_q12;         /* scale otherwise (12)                                 */
    uint32_t rob_mt_q8;          /* flow-spread threshold in raw px, Q8 (0.8 px)         */

    /* noise model sigma^2 = alpha * x + beta on black-subtracted 14-bit DN.
     * alpha Q16, beta Q8. Each field: zero = estimate from the reference frame. */
    uint32_t noise_alpha_q16;
    uint32_t noise_beta_q8;
} ps_params;

void ps_params_default(ps_params *p, enum ps_algorithm algorithm, unsigned scale);

/* ------------------------------------------------------------ alignment */
typedef struct ps_field {
    uint32_t nodes_x, nodes_y;   /* grid nodes                                            */
    uint32_t step;               /* raw px between nodes; node (0,0) at (left, top)       */
    int32_t *dx_q8, *dy_q8;      /* nodes_x*nodes_y each                                  */
    uint16_t *confidence;        /* per node, 0..4096 (Q12); 0 = rejected/interpolated    */
    int32_t  affine_q16[6];      /* global model: d = A*(q - centre) + t                  */
                                 /* a00 a01 a10 a11 (Q16, identity = 0), tx ty (Q8)       */
    uint32_t spread_q8;          /* max local flow spread (raw px Q8)                     */
    uint16_t residual_q8;        /* RMS fit residual of accepted nodes (raw px Q8)        */
    uint8_t  valid;              /* 0 = alignment failed, frame excluded                  */
} ps_field;

typedef struct ps_align_stats {
    uint32_t nodes_total, nodes_accepted;
    uint32_t residual_rms_q8;
} ps_align_stats;

/* -------------------------------------------------------------- profiling */
enum ps_stage {
    PS_STAGE_READ = 0,       /* source read_rows (includes NEF decode on the desktop)  */
    PS_STAGE_NORMALIZE,      /* black subtraction / guide images                       */
    PS_STAGE_ESTIMATE,       /* block matching + ICA                                   */
    PS_STAGE_ALIGN,          /* field fitting / interpolation, warp of each frame      */
    PS_STAGE_KERNEL,         /* structure tensor + kernel classes                      */
    PS_STAGE_ROBUST,         /* robustness                                             */
    PS_STAGE_ACCUMULATE,     /* kernel regression accumulation                         */
    PS_STAGE_NORMALIZE_OUT,  /* num/den division, fallback                             */
    PS_STAGE_WRITE,          /* sink emit_rows                                         */
    PS_STAGE_COUNT
};

typedef struct ps_profile {
    uint64_t stage_us[PS_STAGE_COUNT];
    uint64_t bytes_read_pixels;      /* u16 samples * 2 delivered by read_rows */
    uint64_t rows_read;
    uint64_t bytes_written;          /* bytes passed to emit_rows               */
    uint32_t read_calls, write_calls;
    size_t   arena_peak;
    uint32_t arena_allocations;
} ps_profile;

/* -------------------------------------------------------------- top level */
typedef struct ps_job {
    const ps_params *params;
    unsigned frames;                         /* 2..PS_MAX_FRAMES                      */
    const ps_frame_info *info;               /* frames entries                        */
    int32_t init_dx_q8[PS_MAX_FRAMES];       /* initial guess (nominal or recorded)   */
    int32_t init_dy_q8[PS_MAX_FRAMES];
    ps_source source;
    ps_sink sink;
    ps_hal hal;
    ps_arena *arena;
    ps_profile *profile;                     /* may be 0                              */
    ps_field field[PS_MAX_FRAMES];           /* filled by ps_align                    */
    ps_align_stats align_stats[PS_MAX_FRAMES];
    uint32_t out_width, out_height;          /* filled by ps_job_prepare              */
    uint32_t frames_aligned;                 /* filled by ps_align: frames with a valid field,
                                              * the reference included (1 = reference only,
                                              * then ps_align returns PS_ERR_ALIGN); 0 until
                                              * ps_align has run. ps_merge uses exactly these. */
    void *state;                             /* core-private (ps_state), set by ps_align */
    uint32_t align_mask;                     /* zero: align all non-reference frames */
    unsigned band_first, band_step;          /* zero step: emit every complete band */
    /* Optional, local to this processor. Neither is part of the peer protocol. */
    unsigned reuse_rows;                     /* immutable source, reuse band overlap in spare arena */
    unsigned general;                        /* tests: general kernel for every frame, no translation path */
    struct ps_assist *assist;                /* one helper for disjoint rows, or NULL */
} ps_job;

/* Bytes of arena the job needs (upper bound) for the given params and frame info. */
size_t ps_job_memory(const ps_params *p, unsigned frames, const ps_frame_info *info);

/* Validate and fill out_width/out_height. */
int ps_job_prepare(ps_job *job);

/* Pass 1: estimate a displacement field per frame (reference frame gets zero field). */
int ps_align(ps_job *job);

/* Pass 2: merge, streaming output rows to job->sink. Requires ps_align first. */
int ps_merge(ps_job *job);

#ifdef __cplusplus
}
#endif
#endif
