/* SPDX-License-Identifier: MIT */
/* A burst = N raw frames + metadata, from NEF files on disk or from memory (synthetic). */
#ifndef Z7PS_BURST_H
#define Z7PS_BURST_H

#include "ps_core.h"
#include "nef_io.h"

typedef struct burst {
    unsigned frames;
    ps_frame_info info[PS_MAX_FRAMES];
    nef_meta meta[PS_MAX_FRAMES];          /* valid when from_files                         */
    int from_files;
    char *paths[PS_MAX_FRAMES];
    /* In-memory frames (synthetic): raw_width*raw_height u16 each, owned by the burst. */
    uint16_t *memory[PS_MAX_FRAMES];
    /* Nominal pixel-shift displacement per frame (core convention, Q8), see nominal_shift(). */
    int32_t nominal_dx_q8[PS_MAX_FRAMES], nominal_dy_q8[PS_MAX_FRAMES];
    /* Ground truth displacement (synthetic only), Q8; truth_valid says whether present. */
    int32_t truth_dx_q8[PS_MAX_FRAMES], truth_dy_q8[PS_MAX_FRAMES];
    int truth_valid;
    /* readers for file-backed bursts (lazily opened, kept open) */
    nef_reader *readers[PS_MAX_FRAMES];
    uint64_t file_bytes_read;
} burst;

/* Nominal displacement of frame `index` (in grid order) of an n-frame series, legacy convention:
 * x = {0,1,1,0}[index&3], y = {0,0,1,1}[index&3]; for n >= 16 phase = (index>>2)&3 with
 * half steps sx = {0,1,1,0}[phase]*0.5, sy = {0,0,1,1}[phase]*0.5;
 * d = (-x - sx, y + sy) raw px. (Matches merge_nominal/merge_nominal_offset in alignment.h.) */
void nominal_shift(unsigned index, unsigned frames, int32_t *dx_q8, int32_t *dy_q8);

/* Load every *.NEF in `dir` sorted by file name (grid order). 4, 8, 16 or 32 frames. */
int burst_open_dir(burst *b, const char *dir, char *err, size_t err_len);
/* Load the given NEFs in order. Every frame must have the first frame's raw geometry and the
 * same Exif ISO, exposure time, f-number, focal length and lens model (the camera glue's series
 * check); otherwise the call fails with an error naming the file and the field. */
int burst_open_files(burst *b, char **paths, unsigned n, char *err, size_t err_len);
/* ps_source over the burst (file or memory). */
ps_source burst_source(burst *b);
/* Initial displacement guess per frame: recorded MakerNote position relative to frame 0
 * when valid and within 1 px of nominal, else nominal. */
void burst_initial_guess(const burst *b, int32_t *dx_q8, int32_t *dy_q8);
void burst_free(burst *b);

#endif
