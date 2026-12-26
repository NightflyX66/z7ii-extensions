/* SPDX-License-Identifier: MIT */
/* Desktop NEF reader/writer for Nikon Z 7II (macOS/Linux, hosted C11). */
#ifndef Z7PS_NEF_IO_H
#define Z7PS_NEF_IO_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "ps_core.h"
#include "ps_dng.h"
#include "ps_lens.h"

/* The only supported body: Nikon Z 7II (Exif Model "NIKON Z 7_2"), FX image area, 14-bit.
 * nef_read_meta refuses every other camera, image area and bit depth. Black level (1008 at
 * 14 bits on the Z 7II) and white balance are read from the MakerNote of each file. */
#define NEF_Z7II_MAKE "NIKON CORPORATION"
#define NEF_Z7II_MODEL "NIKON Z 7_2"
enum {
    NEF_Z7II_RAW_WIDTH = 8288, NEF_Z7II_RAW_HEIGHT = 5520,   /* full-size raw SubIFD      */
    NEF_Z7II_LEFT = 16, NEF_Z7II_TOP = 8,                    /* MakerNote 0x45 crop area  */
    NEF_Z7II_WIDTH = 8256, NEF_Z7II_HEIGHT = 5504            /* exactly 3:2               */
};

/* MakerNote 0x93 NEFCompression values of the Z 7II that are read: 14-bit "Uncompressed"
 * (stored packed, 10) and "Lossless compressed" (3). The Z 7II has no High Efficiency
 * modes; its lossy "Compressed" setting and 12-bit files are refused. */
enum nef_compression { NEF_PACKED14 = 10, NEF_LOSSLESS = 3, NEF_UNSUPPORTED = 0 };

typedef struct nef_meta {
    ps_frame_info info;               /* geometry, black, white, wb, iso, recorded position  */
    int compression;                  /* enum nef_compression (MakerNote 0x93)               */
    uint64_t strip_offset, strip_bytes;
    char make[64], model[64], lens_make[64], lens_model[128];
    char datetime[24], subsec[8], offset_time[8];
    ps_urational exposure_time, fnumber, focal_length;
    uint16_t exposure_program;
    ps_srational exposure_bias;
    uint8_t cfa[4];                   /* 0=R 1=G 2=B, row-major 2x2 (must be 0,1,1,2)         */
    /* Lossless-decoder seed: MakerNote 0x96 version and the four initial predictors. */
    uint16_t lossless_version;
    int16_t  lossless_seed[2][2];
    uint32_t makernote_offset, makernote_bytes; /* absolute file offset/size of MakerNote 0x927c */
    uint32_t position_tag_offset;     /* absolute offset of the 0x54 payload, 0 if absent    */
    int32_t recorded_x16, recorded_y16; /* 0x54 position rounded to 1/16 px as upstream output.c */
    /* Copied to the DNG when present (empty string = absent). Spaces trimmed at the end. */
    char artist[128], copyright[128], image_description[128];   /* IFD0 0x13b, 0x8298, 0x10e */
    char body_serial[40];             /* Exif 0xa431, else MakerNote 0x1d                     */
    char lens_serial[40];             /* Exif 0xa435                                          */
    ps_urational lens_spec[4];        /* Exif 0xa432 LensSpecification                        */
    uint8_t has_lens_spec;
    /* Nikon LensData (MakerNote 0x98) LensID: not decoded (the block is encrypted), always 0. */
    uint16_t lens_id;
    /* The lens's own vignetting and distortion coefficients for this shot: raw SubIFD tag
     * 0xc7d5 NikonNEFInfo, parsed by ps_lens_shot_parse (has_* = 0 when absent). */
    ps_lens_shot lens_shot;
    /* Absolute file offsets of values that nef_write_wrapped rewrites in place (0 = absent):
     * Exif 0x8827 ISO (SHORT[1]) and 0x8832 RecommendedExposureIndex (LONG[1]), MakerNote
     * 0x3d black level (SHORT[4]) and 0x0c WB levels (RATIONAL[>=4]), IFD0 0x13b Artist. */
    uint64_t iso_offset, rei_offset, black_offset, wb_offset, artist_offset;
    uint32_t artist_bytes;
} nef_meta;

/* Parse metadata. Returns 0 on success, nonzero with a message in err otherwise. */
int nef_read_meta(const char *path, nef_meta *meta, char *err, size_t err_len);

/* Streaming row reader (one open file, sequential decode, seeks backwards by restarting). */
typedef struct nef_reader nef_reader;
nef_reader *nef_open(const char *path, const nef_meta *meta, char *err, size_t err_len);
/* Same contract as ps_source.read_rows for one frame: clamps out-of-range rows by
 * replicating the nearest row of the same parity. */
int nef_read_rows(nef_reader *r, int y0, unsigned rows, uint16_t *dst);
void nef_close(nef_reader *r);
uint64_t nef_bytes_read(const nef_reader *r);   /* file bytes actually read */

/* Whole-frame convenience: returns malloc'd raw_width*raw_height u16. */
uint16_t *nef_load_full(const char *path, nef_meta *meta, char *err, size_t err_len);

/* Writer for synthetic bursts: copy `template_path` (a packed 14-bit Z 7II NEF) to `out_path`,
 * replacing the raw strip with `raw` (raw_width*raw_height u16, values <= 16383) and, if
 * position_valid, rewriting the MakerNote 0x54 recorded-position payload with (dx,dy) in
 * 1/16 px units when that tag exists. All other bytes are kept. Returns 0 on success. */
int nef_write_synthetic(const char *template_path, const char *out_path, const uint16_t *raw,
                        int position_valid, int32_t pos_dx_q4, int32_t pos_dy_q4,
                        char *err, size_t err_len);

/* Metadata that nef_write_wrapped writes into the copy of the template (desktop test input
 * made from other cameras' raw files, see tools/z7ii_pixelshift/scripts/realdata_regression.sh). */
typedef struct nef_wrap_meta {
    uint32_t iso;                     /* Exif ISO and RecommendedExposureIndex              */
    uint16_t black[4];                /* MakerNote 0x3d, per CFA site R, G1, G2, B            */
    uint32_t wb_r_512, wb_b_512;      /* MakerNote 0x0c R and B levels over G, Q9 (G = 512)   */
    char artist[40];                  /* IFD0 Artist (provenance note), cut to the field size;
                                       * empty = keep the template's                       */
} nef_wrap_meta;

/* nef_write_synthetic plus the metadata above, written in place into the template's own
 * fields (the template must have all of them except 0x8832 and Artist). */
int nef_write_wrapped(const char *template_path, const char *out_path, const uint16_t *raw,
                      int32_t pos_dx_q4, int32_t pos_dy_q4, const nef_wrap_meta *wm,
                      char *err, size_t err_len);

/* Fill ps_dng_meta from frame metadata (colour matrices for the Z 7II included), then apply
 * the lens data (core/ps_lens.h): normalised lens names and LensSpecification from the table,
 * and OpcodeList3 from the shot's own NEFInfo coefficients first, the table second. The
 * strings point into `m`. */
void nef_fill_dng_meta(const nef_meta *m, uint32_t out_w, uint32_t out_h, const char *software,
                       ps_dng_meta *dng);

#endif
