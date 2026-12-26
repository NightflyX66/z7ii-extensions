/* SPDX-License-Identifier: MIT */
/* Bursts of raw frames: NEF files on disk (lazy, kept-open readers) or memory frames. */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif

#include "burst.h"

#include <dirent.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

void nominal_shift(unsigned index, unsigned frames, int32_t *dx_q8, int32_t *dy_q8)
{
    static const uint8_t xs[4] = {0, 1, 1, 0}, ys[4] = {0, 0, 1, 1};
    unsigned step = index & 3u;
    unsigned phase = frames >= 16 ? (index >> 2) & 3u : 0;
    /* d = (-x - sx, y + sy) raw px, half steps sx, sy = 0.5 * {0,1,1,0}/{0,0,1,1}[phase]. */
    *dx_q8 = -(int32_t)xs[step] * 256 - (int32_t)xs[phase] * 128;
    *dy_q8 = (int32_t)ys[step] * 256 + (int32_t)ys[phase] * 128;
}

static void berr(char *err, size_t len, const char *msg, const char *what)
{
    if (err && len) snprintf(err, len, "%s%s%s", what ? what : "", what ? ": " : "", msg);
}

static int same_geometry(const ps_frame_info *a, const ps_frame_info *b)
{
    return a->raw_width == b->raw_width && a->raw_height == b->raw_height && a->left == b->left &&
           a->top == b->top && a->width == b->width && a->height == b->height && a->white == b->white;
}

/* One series = one exposure through one lens, as the camera glue requires (metadata.h
 * merge_series_fields: Exif ExposureTime, FNumber, ISO, FocalLength, LensModel identical in
 * every frame): the merge would otherwise mix frames of different brightness, noise or
 * geometry under frame 0's tags and noise model. Returns the name of the first differing
 * field, or 0. */
static const char *series_differs(const nef_meta *a, const nef_meta *b)
{
    if (a->exposure_time.n != b->exposure_time.n || a->exposure_time.d != b->exposure_time.d)
        return "exposure time";
    if (a->fnumber.n != b->fnumber.n || a->fnumber.d != b->fnumber.d) return "f-number";
    if (a->info.iso != b->info.iso) return "ISO";
    if (a->focal_length.n != b->focal_length.n || a->focal_length.d != b->focal_length.d) return "focal length";
    if (strcmp(a->lens_model, b->lens_model)) return "lens";
    return 0;
}

int burst_open_files(burst *b, char **paths, unsigned n, char *err, size_t err_len)
{
    memset(b, 0, sizeof(*b));
    if (!paths || n < 2 || n > PS_MAX_FRAMES) {
        berr(err, err_len, "a burst needs 2 to 32 frames", 0);
        return -1;
    }
    for (unsigned i = 0; i < n; ++i) {
        b->paths[i] = strdup(paths[i]);
        if (!b->paths[i]) { berr(err, err_len, "out of memory", 0); goto fail; }
        b->frames = i + 1;
        if (nef_read_meta(paths[i], &b->meta[i], err, err_len)) goto fail;
        b->info[i] = b->meta[i].info;
        if (i && !same_geometry(&b->info[0], &b->info[i])) {
            berr(err, err_len, "raw geometry differs from the first frame", paths[i]);
            goto fail;
        }
        const char *field = i ? series_differs(&b->meta[0], &b->meta[i]) : 0;
        if (field) {
            char msg[160];
            snprintf(msg, sizeof msg, "%s differs from the first frame; a series must be one exposure "
                     "through one lens (same ISO, exposure time, f-number, focal length and lens)", field);
            berr(err, err_len, msg, paths[i]);
            goto fail;
        }
        nominal_shift(i, n, &b->nominal_dx_q8[i], &b->nominal_dy_q8[i]);
    }
    b->frames = n;
    b->from_files = 1;
    return 0;
fail:
    burst_free(b);
    return -1;
}

static int is_nef_name(const char *name)
{
    size_t l = strlen(name);
    if (l < 5 || name[0] == '.') return 0;   /* hidden files, incl. macOS "._" AppleDouble */
    const char *ext = name + l - 4;
    return ext[0] == '.' && (ext[1] == 'N' || ext[1] == 'n') && (ext[2] == 'E' || ext[2] == 'e') &&
           (ext[3] == 'F' || ext[3] == 'f');
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int burst_open_dir(burst *b, const char *dir, char *err, size_t err_len)
{
    memset(b, 0, sizeof(*b));
    DIR *d = opendir(dir);
    if (!d) { berr(err, err_len, "cannot open directory", dir); return -1; }
    char *names[PS_MAX_FRAMES + 1];
    unsigned n = 0;
    int too_many = 0, rc = -1;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!is_nef_name(de->d_name)) continue;
        if (n == PS_MAX_FRAMES) { too_many = 1; break; }
        size_t len = strlen(dir) + strlen(de->d_name) + 2;
        names[n] = malloc(len);
        if (!names[n]) break;
        snprintf(names[n], len, "%s/%s", dir, de->d_name);
        ++n;
    }
    closedir(d);
    qsort(names, n, sizeof(names[0]), cmp_str);
    if (too_many || (n != 4 && n != 8 && n != 16 && n != 32)) {
        char msg[96];
        snprintf(msg, sizeof(msg), "found %s%u NEF files, need 4, 8, 16 or 32", too_many ? "more than " : "", n);
        berr(err, err_len, msg, dir);
    } else {
        rc = burst_open_files(b, names, n, err, err_len);
    }
    for (unsigned i = 0; i < n; ++i) free(names[i]);
    return rc;
}

/* Row of the same CFA parity, clamped into [0, h) (same rule as the NEF reader). */
static uint32_t clamp_row(int64_t y, uint32_t h)
{
    if (y >= 0 && y < (int64_t)h) return (uint32_t)y;
    uint32_t parity = (uint32_t)(y & 1);
    if (y < 0) return parity < h ? parity : h - 1;
    if (h == 1) return 0;
    return ((h - 1) & 1u) == parity ? h - 1 : h - 2;
}

/* Readers may be used from worker threads: one lock per frame slot, one for the counters. */
static pthread_mutex_t frame_lock[PS_MAX_FRAMES];
static pthread_mutex_t count_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t lock_once = PTHREAD_ONCE_INIT;
static void init_locks(void)
{
    for (unsigned i = 0; i < PS_MAX_FRAMES; ++i) pthread_mutex_init(&frame_lock[i], 0);
}

static int burst_read_rows(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    burst *b = ctx;
    if (!b || frame >= b->frames || !dst) return -1;
    const ps_frame_info *in = &b->info[frame];
    const uint32_t w = in->raw_width, h = in->raw_height;
    if (b->memory[frame]) {
        const uint16_t *src = b->memory[frame];
        for (unsigned i = 0; i < rows; ++i)
            memcpy(dst + (size_t)i * w, src + (size_t)clamp_row((int64_t)y0 + i, h) * w, (size_t)w * 2);
        return 0;
    }
    if (!b->from_files || !b->paths[frame]) return -1;
    pthread_once(&lock_once, init_locks);
    pthread_mutex_lock(&frame_lock[frame]);
    int rc = -1;
    if (!b->readers[frame]) b->readers[frame] = nef_open(b->paths[frame], &b->meta[frame], 0, 0);
    nef_reader *r = b->readers[frame];
    if (r) {
        uint64_t before = nef_bytes_read(r);
        rc = nef_read_rows(r, y0, rows, dst);
        uint64_t delta = nef_bytes_read(r) - before;
        pthread_mutex_lock(&count_lock);
        b->file_bytes_read += delta;
        pthread_mutex_unlock(&count_lock);
    }
    pthread_mutex_unlock(&frame_lock[frame]);
    return rc;
}

ps_source burst_source(burst *b)
{
    ps_source s;
    s.ctx = b;
    s.read_rows = burst_read_rows;
    return s;
}

void burst_initial_guess(const burst *b, int32_t *dx_q8, int32_t *dy_q8)
{
    for (unsigned i = 0; i < b->frames && i < PS_MAX_FRAMES; ++i) {
        int32_t nx = b->nominal_dx_q8[i], ny = b->nominal_dy_q8[i];
        dx_q8[i] = nx;
        dy_q8[i] = ny;
        if (!i || !b->info[0].recorded_valid || !b->info[i].recorded_valid) continue;
        int32_t rx = b->info[i].recorded_dx_q8 - b->info[0].recorded_dx_q8;
        int32_t ry = b->info[i].recorded_dy_q8 - b->info[0].recorded_dy_q8;
        int32_t ex = rx - nx, ey = ry - ny;
        if (ex < 0) ex = -ex;
        if (ey < 0) ey = -ey;
        if (ex <= 256 && ey <= 256) {   /* within 1 raw px of nominal (camera: 16/16 px) */
            dx_q8[i] = rx;
            dy_q8[i] = ry;
        }
    }
}

void burst_free(burst *b)
{
    if (!b) return;
    for (unsigned i = 0; i < PS_MAX_FRAMES; ++i) {
        nef_close(b->readers[i]);
        free(b->paths[i]);
        free(b->memory[i]);
    }
    memset(b, 0, sizeof(*b));
}
