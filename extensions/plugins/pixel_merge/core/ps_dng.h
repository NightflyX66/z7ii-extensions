/* SPDX-License-Identifier: MIT */
/* This product includes DNG technology under license by Adobe. */
/* Streaming DNG writer for ps_core output (portable, freestanding, integer only).
 *
 * Output: little-endian classic TIFF, DNG 1.4 (backward 1.3), one main IFD with
 * PhotometricInterpretation LinearRaw (34892), 3 x 16-bit samples, uncompressed,
 * strips of `strip_rows` rows written in order, so the file can be produced with
 * sequential writes only (no seek): header, then pixel rows as ps_merge emits them.
 * Values are linear camera RGB, black level 0, white level 65535 (ps_sink contract).
 *
 * Tags written (at least): NewSubFileType, ImageWidth/Length, BitsPerSample, Compression=1,
 * Photometric, Make, Model, StripOffsets, Orientation, SamplesPerPixel, RowsPerStrip,
 * StripByteCounts, PlanarConfiguration=1, Software, DateTime, Exif IFD pointer,
 * DNGVersion, DNGBackwardVersion, UniqueCameraModel, BlackLevel, WhiteLevel,
 * DefaultScale, DefaultCropOrigin, DefaultCropSize, ColorMatrix1 (+ColorMatrix2 when given),
 * AsShotNeutral, BaselineExposure, BaselineNoise, BaselineSharpness, LinearResponseLimit,
 * CalibrationIlluminant1 (+2), NoiseProfile (when given), ProfileName,
 * and the Exif IFD (exposure, f-number, ISO, dates, focal length, lens make/model).
 * Written only when given: ImageDescription, Artist, Copyright, CameraSerialNumber (IFD0)
 * and BodySerialNumber (Exif) from body_serial, LensInfo (IFD0) and LensSpecification
 * (Exif) from lens_spec, LensSerialNumber (Exif), OpcodeList3 (IFD0, opaque big-endian
 * bytes, see ps_lens.h).
 */
#ifndef PS_DNG_H
#define PS_DNG_H

#include <stdint.h>
#include <stddef.h>

enum { PS_DNG_OPCODE_LIST3_MAX = 576 };    /* >= PS_LENS_OPCODES_MAX (ps_lens.h)    */

typedef struct ps_srational { int32_t n, d; } ps_srational;
typedef struct ps_urational { uint32_t n, d; } ps_urational;

typedef struct ps_dng_meta {
    uint32_t width, height;          /* output size                                     */
    uint8_t  orientation;            /* 1..8                                             */
    const char *make;                /* "NIKON CORPORATION"                              */
    const char *model;               /* "NIKON Z 7_2"                                    */
    const char *unique_model;        /* "Nikon Z 7II"                                    */
    const char *software;            /* "z7ii-pixelshift adaptive x2"                    */
    const char *datetime;            /* "YYYY:MM:DD HH:MM:SS" or 0                       */
    const char *subsec;              /* or 0                                             */
    const char *offset_time;         /* "+01:00" or 0                                    */
    const char *lens_make, *lens_model; /* or 0                                          */
    const char *profile_name;        /* or 0                                             */
    ps_urational exposure_time, fnumber, focal_length;
    uint16_t iso, exposure_program;
    ps_srational exposure_bias;
    ps_srational color_matrix1[9];   /* XYZ -> camera, illuminant 1                     */
    ps_srational color_matrix2[9];   /* optional, used when has_matrix2                  */
    uint8_t  has_matrix2;
    uint16_t illuminant1, illuminant2; /* EXIF light source codes (21 = D65, 17 = StdA)  */
    ps_urational as_shot_neutral[3];
    ps_srational baseline_exposure;  /* usually 0/1                                      */
    ps_urational baseline_noise;     /* 1/1 or lower for multi-frame noise reduction     */
    ps_urational baseline_sharpness; /* 1/1                                              */
    /* NoiseProfile: per-plane (S, O) doubles are required by the spec. They are passed as
     * IEEE-754 bit patterns computed by the caller, so the core stays float-free. */
    uint64_t noise_profile_bits[6];
    uint8_t  has_noise_profile;
    uint32_t crop_left, crop_top, crop_width, crop_height; /* DefaultCrop; 0 = full     */
    uint32_t strip_rows;             /* 0 = 64                                           */
    /* Optional, 0 / has_* = 0 when absent (the existing outputs do not change). */
    const char *image_description, *artist, *copyright; /* IFD0 270, 315, 33432          */
    const char *body_serial;         /* Exif 0xA431 BodySerialNumber + IFD0 50735        */
    const char *lens_serial;         /* Exif 0xA435 LensSerialNumber                     */
    ps_urational lens_spec[4];       /* min/max focal, f-number at min/max focal         */
    uint8_t  has_lens_spec;          /* -> Exif 0xA432 LensSpecification + IFD0 50736    */
    uint32_t opcode_list3_bytes;     /* 0 = no OpcodeList3                                */
    uint8_t  opcode_list3[PS_DNG_OPCODE_LIST3_MAX]; /* tag 51022, written as UNDEFINED   */
} ps_dng_meta;

typedef struct ps_dng_writer {
    int (*write)(void *ctx, const void *data, uint32_t bytes);   /* sequential */
    void *ctx;
    uint32_t width, height, rows_written;
    uint64_t bytes_written;
} ps_dng_writer;

/* Size of the header that ps_dng_begin will write (all IFDs and tag data before pixels). */
uint32_t ps_dng_header_bytes(const ps_dng_meta *m);

/* Write header. `scratch` must hold ps_dng_header_bytes(m) bytes. Returns 0 on success. */
int ps_dng_begin(ps_dng_writer *w, const ps_dng_meta *m, uint8_t *scratch);

/* Append rows of interleaved RGB u16 (host order; converted to little-endian if needed). */
int ps_dng_rows(ps_dng_writer *w, const uint16_t *rgb, uint32_t rows);

/* Check that every row was written. */
int ps_dng_end(ps_dng_writer *w);

#endif
