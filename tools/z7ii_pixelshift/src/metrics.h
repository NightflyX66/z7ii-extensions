/* SPDX-License-Identifier: MIT */
/* Image quality and alignment metrics (desktop only). Inputs follow the ps_sink contract. */
#ifndef Z7PS_METRICS_H
#define Z7PS_METRICS_H

#include <stdint.h>

typedef struct quality_report {
    double psnr_db;               /* on all three channels, interior (border excluded)       */
    double psnr_luma_db;
    double ssim_luma;
    double false_color;           /* mean |chroma| error vs truth (0 = none), luma-normalised */
    double psnr_static_db;        /* PSNR outside the motion mask (if mask given)            */
    double psnr_motion_db;        /* PSNR inside the motion mask                              */
    double ghosting;              /* mean abs error inside motion mask / white                */
} quality_report;

/* Compare `img` to `ref` (both w x h interleaved RGB u16). `border` px are ignored.
 * mask may be 0. Images are white balanced with wb (R,G,B gains, G = 1) before luma. */
void quality_compare(const uint16_t *img, const uint16_t *ref, const uint8_t *mask,
                     uint32_t w, uint32_t h, uint32_t border, const double wb[3],
                     quality_report *out);

/* MTF50 in cycles/pixel (output pixels) from a slanted-edge ROI (ISO 12233-style, green). */
double mtf50_slanted_edge(const uint16_t *img, uint32_t w, uint32_t h,
                          uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh);

/* Write a 16-bit RGB TIFF or 8-bit PPM preview (simple gamma) for inspection. */
int write_tiff16(const char *path, const uint16_t *rgb, uint32_t w, uint32_t h);
int write_preview_ppm(const char *path, const uint16_t *rgb, uint32_t w, uint32_t h,
                      const double wb[3]);
int write_pgm8(const char *path, const uint8_t *g, uint32_t w, uint32_t h);

#endif
