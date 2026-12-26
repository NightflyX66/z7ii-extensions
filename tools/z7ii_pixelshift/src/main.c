/* SPDX-License-Identifier: MIT */
/* This product includes DNG technology under license by Adobe. */
/*
 * z7ii-pixelshift: desktop driver for the Z 7II pixel-shift / multi-frame merge.
 *
 *   merge  : NEF burst (directory or file list) -> DNG (LinearRaw), any algorithm
 *   synth  : write a full-size synthetic NEF burst from the CC0 template + truth.json
 *   eval   : in-memory synthetic burst + ground truth, quality and alignment metrics
 *   bench  : per-stage timing, memory, allocations, I/O, MP/s (JSON/CSV)
 *   lenscal: Lensfun calibration (vignetting, TCA, distortion) from Z 7II NEFs (other
 *            full-frame raws through LibRaw, calibration only)
 *
 * Algorithms: fast, adaptive, handheld (ps_core, the camera sources), legacy (the current
 * in-camera merge, desktop driver), reference (float IPOL v1.2.2 style implementation).
 */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#if !defined(__APPLE__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#if defined(__APPLE__)
#include <sys/mount.h>
#include <sys/param.h>
#else
#include <sys/statfs.h>
#endif
#endif

#include "burst.h"
#include "metrics.h"
#include "modes.h"
#include "nef_io.h"
#include "ps_core.h"
#include "ps_dng.h"
#include "ps_internal.h"
#include "synth.h"
#include "lenscal.h"
#include "ps_lens.h"
#include "safe_out.h"
#include "wrap.h"

/* Default CC0 Z 7II template NEF (raw.pixls.us Z72_0031.NEF, packed 14-bit): $Z7PS_TEMPLATE,
 * else ~/z7ii-refs/samples-rpu/Z72_0031.NEF. */
static const char *default_template(void)
{
    static char path[1024];
    const char *e = getenv("Z7PS_TEMPLATE"), *home = getenv("HOME");
    if (e && *e) return e;
#ifdef _WIN32
    if (!home || !*home) home = getenv("USERPROFILE");
#endif
    snprintf(path, sizeof path, "%s/z7ii-refs/samples-rpu/Z72_0031.NEF", home && *home ? home : ".");
    return path;
}
#define DEFAULT_TEMPLATE default_template()
#define OUT_BUFFER_BYTES (8u << 20)

/* ------------------------------------------------------------------ utilities */

enum { ALG_FAST = 0, ALG_ADAPTIVE = 1, ALG_HANDHELD = 2, ALG_LEGACY = 3, ALG_REFERENCE = 4,
       ALG_COUNT = 5 };
static const char *const alg_names[ALG_COUNT] = {"fast", "adaptive", "handheld", "legacy",
                                                 "reference"};

static volatile sig_atomic_t g_cancel = 0;
static uint64_t g_mallocs = 0;      /* allocations made by this desktop driver */
static int g_quiet = 0;

static void on_sigint(int sig)
{
    (void)sig;
    if (g_cancel) {
        safe_out_abort();
        _exit(130);
    }
    g_cancel = 1;
}

/* Where no loop polls g_cancel: end at once, without leaving temporary files. */
static void on_abort(int sig)
{
    safe_out_abort();
    _exit(128 + sig);
}

static void *xmalloc(size_t n)
{
    ++g_mallocs;
    return malloc(n ? n : 1);
}

static void *xcalloc(size_t n, size_t sz)
{
    ++g_mallocs;
    return calloc(n ? n : 1, sz ? sz : 1);
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void die_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "z7ii-pixelshift: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

static uint64_t peak_rss_bytes(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters;
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters) ?
        (uint64_t)counters.PeakWorkingSetSize : 0;
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru)) return 0;
#if defined(__APPLE__)
    return (uint64_t)ru.ru_maxrss;          /* bytes on macOS */
#else
    return (uint64_t)ru.ru_maxrss * 1024u;  /* KiB on Linux */
#endif
#endif
}

static uint64_t free_disk_bytes(const char *dir)
{
#ifdef _WIN32
    ULARGE_INTEGER free_bytes;
    return GetDiskFreeSpaceExA(dir, &free_bytes, 0, 0) ? free_bytes.QuadPart : 0;
#else
    struct statfs st;
    if (statfs(dir, &st)) return 0;
    return (uint64_t)st.f_bavail * (uint64_t)st.f_bsize;
#endif
}

static int ensure_dir(const char *dir)
{
    struct stat st;
    if (!stat(dir, &st)) return S_ISDIR(st.st_mode) ? 0 : -1;
#ifdef _WIN32
    return _mkdir(dir);
#else
    return mkdir(dir, 0755);
#endif
}

/* An output must not be one of the inputs, nor share its file with another output: the
 * command would destroy one of them. Unused entries are 0. Returns -1 with a message. */
static int check_outputs(const char *const *out, unsigned nout, const char *const *in, unsigned nin)
{
    for (unsigned i = 0; i < nout; ++i) {
        for (unsigned k = 0; k < nin; ++k)
            if (same_file(out[i], in[k])) {
                die_msg("refusing to overwrite the input %s", in[k]);
                return -1;
            }
        struct stat st;
        /* sharing a device such as /dev/null is harmless */
        if (!out[i] || (!stat(out[i], &st) && !S_ISREG(st.st_mode))) continue;
        for (unsigned k = i + 1; k < nout; ++k)
            if (same_file(out[i], out[k])) {
                die_msg("%s is given for two outputs", out[k]);
                return -1;
            }
    }
    return 0;
}

static int parse_alg(const char *s)
{
    for (int i = 0; i < ALG_COUNT; ++i)
        if (!strcmp(s, alg_names[i])) return i;
    return -1;
}

/* Comma separated algorithm list -> flags. Returns 0 on success. */
static int parse_alg_list(const char *s, int *want)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", s);
    for (int i = 0; i < ALG_COUNT; ++i) want[i] = 0;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(0, ",")) {
        if (!strcmp(tok, "all")) {
            for (int i = 0; i < ALG_COUNT; ++i) want[i] = 1;
            continue;
        }
        int a = parse_alg(tok);
        if (a < 0) return -1;
        want[a] = 1;
    }
    return 0;
}

static int parse_motion(const char *s)
{
    if (!strcmp(s, "auto")) return PS_MOTION_AUTO;
    if (!strcmp(s, "on")) return PS_MOTION_ON;
    if (!strcmp(s, "off")) return PS_MOTION_OFF;
    return -1;
}

static int is_z7ii_geometry(const ps_frame_info *in)
{
    return in->raw_width == 8288 && in->raw_height == 5520 && in->left == 16 && in->top == 8 &&
           in->width == 8256 && in->height == 5504;
}

/* JSON number (null for inf/nan). */
static void jnum(FILE *f, double v)
{
    if (isfinite(v)) fprintf(f, "%.6g", v);
    else fprintf(f, "null");
}

/* ----------------------------------------------------------------------- HAL */

typedef struct hal_ctx {
    const char *label;
    int last;
    int tty;
} hal_ctx;

static uint32_t hal_ticks(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static int hal_cancelled(void *ctx)
{
    (void)ctx;
    return g_cancel != 0;
}

static void hal_progress(void *ctx, unsigned permille)
{
    hal_ctx *h = ctx;
    if (g_quiet || !h) return;
    int pc = (int)(permille / 10u);
    if (pc > 100) pc = 100;
    if (h->tty) {
        if (pc != h->last) fprintf(stderr, "\r  %-10s %3d%%", h->label, pc);
    } else if (pc / 25 != h->last / 25) {
        fprintf(stderr, "  %-10s %3d%%\n", h->label, pc);
    }
    h->last = pc;
}

static ps_hal make_hal(hal_ctx *h, const char *label)
{
    h->label = label;
    h->last = -1;
    h->tty = isatty(2);
    ps_hal hal = {h, hal_ticks, hal_cancelled, hal_progress, 0};
    return hal;
}

static void hal_done(hal_ctx *h)
{
    if (!g_quiet && h->tty && h->last >= 0) fprintf(stderr, "\n");
}

/* ------------------------------------------------------- buffered file output */

typedef struct outfile {
    safe_out so;          /* so.f = 0: null output (count only) */
    uint8_t *buf;
    size_t fill;
    double write_s;       /* time spent in fwrite/fclose */
    uint64_t bytes;
    int error;
} outfile;

static int out_flush(outfile *o)
{
    if (o->so.f && o->fill) {
        double t0 = now_s();
        if (fwrite(o->buf, 1, o->fill, o->so.f) != o->fill) o->error = 1;
        o->write_s += now_s() - t0;
    }
    o->fill = 0;
    return o->error ? -1 : 0;
}

static int out_write(void *ctx, const void *data, uint32_t bytes)
{
    outfile *o = ctx;
    const uint8_t *p = data;
    o->bytes += bytes;
    if (!o->so.f) return 0;
    while (bytes) {
        size_t room = OUT_BUFFER_BYTES - o->fill;
        size_t n = bytes < room ? bytes : room;
        memcpy(o->buf + o->fill, p, n);
        o->fill += n;
        p += n;
        bytes -= (uint32_t)n;
        if (o->fill == OUT_BUFFER_BYTES && out_flush(o)) return -1;
    }
    return o->error ? -1 : 0;
}

static int out_open(outfile *o, const char *path)
{
    memset(o, 0, sizeof *o);
    if (!path) return 0;
    if (safe_out_open(&o->so, path, "wb")) return -1;
    setvbuf(o->so.f, 0, _IONBF, 0);
    o->buf = xmalloc(OUT_BUFFER_BYTES);
    if (o->buf) return 0;
    safe_out_close(&o->so, 0);
    errno = ENOMEM;
    return -1;
}

/* ok = 0 discards the file (an earlier file of that name stays as it was). */
static int out_close(outfile *o, int ok)
{
    int rc = out_flush(o) || !ok ? -1 : 0;
    if (o->so.f) {
        double t0 = now_s();
        /* push the data to the device, so storage_write is not just the page-cache copy
         * (a pipe has no device to flush) */
        if (!rc && o->so.tmp) {
            int fd = fileno(o->so.f);
#if defined(__APPLE__) && defined(F_FULLFSYNC)
            if (fcntl(fd, F_FULLFSYNC) == -1 && fsync(fd)) rc = -1;
#elif defined(_WIN32)
            if (_commit(fd)) rc = -1;
#else
            if (fsync(fd)) rc = -1;
#endif
        }
        if (safe_out_close(&o->so, !rc)) rc = -1;
        o->write_s += now_s() - t0;
    }
    free(o->buf);
    o->buf = 0;
    return rc;
}

/* ------------------------------------------------------------------- the sink */

typedef struct out_sink {
    uint32_t w, h, next_row;
    ps_dng_writer *dng;
    outfile *of;
    double dng_rows_s;       /* time in ps_dng_rows (includes the buffered writes) */
    double write_s_in_rows;  /* fwrite time while inside ps_dng_rows */
    uint16_t *full;          /* optional full image capture */
    uint8_t *mask;           /* optional mask capture */
    uint32_t pf, pw, ph;     /* preview: box factor and size */
    uint32_t *pacc;
    int mask_seen;
    int error;
} out_sink;

static int sink_emit_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    out_sink *s = ctx;
    if (y0 != s->next_row || y0 + rows > s->h) {
        s->error = 1;
        return -1;
    }
    s->next_row = y0 + rows;
    if (s->dng) {
        double t0 = now_s(), w0 = s->of->write_s;
        int rc = ps_dng_rows(s->dng, rgb, rows);
        s->dng_rows_s += now_s() - t0;
        s->write_s_in_rows += s->of->write_s - w0;
        if (rc) {
            s->error = 1;
            return -1;
        }
    }
    if (s->full) memcpy(s->full + (size_t)y0 * s->w * 3, rgb, (size_t)rows * s->w * 6);
    if (s->pacc) {
        for (uint32_t r = 0; r < rows; ++r) {
            uint32_t *acc = s->pacc + (size_t)((y0 + r) / s->pf) * s->pw * 3;
            const uint16_t *src = rgb + (size_t)r * s->w * 3;
            for (uint32_t x = 0; x < s->w; ++x) {
                uint32_t *a = acc + (x / s->pf) * 3;
                a[0] += src[3 * x];
                a[1] += src[3 * x + 1];
                a[2] += src[3 * x + 2];
            }
        }
    }
    return 0;
}

static int sink_emit_mask(void *ctx, uint32_t y0, uint32_t rows, const uint8_t *mask)
{
    out_sink *s = ctx;
    s->mask_seen = 1;
    if (s->mask && y0 + rows <= s->h) memcpy(s->mask + (size_t)y0 * s->w, mask, (size_t)rows * s->w);
    return 0;
}

static ps_sink make_sink(out_sink *s)
{
    ps_sink k = {s, sink_emit_rows, s->mask ? sink_emit_mask : 0};
    return k;
}

/* Preview image (box-averaged) from the accumulator; returns malloc'd rgb. */
static uint16_t *sink_preview(const out_sink *s)
{
    uint16_t *img = xmalloc((size_t)s->pw * s->ph * 6);
    if (!img) return 0;
    for (uint32_t y = 0; y < s->ph; ++y) {
        uint32_t ny = (y + 1) * s->pf <= s->h ? s->pf : s->h - y * s->pf;
        for (uint32_t x = 0; x < s->pw; ++x) {
            uint32_t nx = (x + 1) * s->pf <= s->w ? s->pf : s->w - x * s->pf;
            uint32_t n = nx * ny;
            for (int c = 0; c < 3; ++c)
                img[((size_t)y * s->pw + x) * 3 + c] =
                    (uint16_t)((s->pacc[((size_t)y * s->pw + x) * 3 + c] + n / 2) / n);
        }
    }
    return img;
}

/* -------------------------------------------------------------- running a mode */

typedef struct run_cfg {
    int alg;
    unsigned scale;
    int motion;          /* enum ps_motion_mode */
    unsigned ref;
    int verbose;
    unsigned grid_step;  /* core field node spacing override (raw px), 0 = default */
    int local_motion;    /* --local-motion: ps_params.local_motion = 1 (default off) */
    int fail_unaligned;  /* 1 = PS_ERR_ALIGN (no frame aligned) fails the run, as on the camera;
                          * 0 = merge the reference alone with a warning (eval, bench) */
} run_cfg;

typedef struct run_result {
    int rc;
    double wall_s;
    ps_profile prof;
    size_t arena_bytes;        /* reserved arena (core) */
    uint32_t out_w, out_h;
    unsigned valid_frames;     /* frames merged (core: ps_job.frames_aligned)              */
    int32_t meas_dx[PS_MAX_FRAMES], meas_dy[PS_MAX_FRAMES];
    uint8_t meas_ok[PS_MAX_FRAMES];
    /* alignment error against the synthetic truth (px); -1 = n/a */
    double align_rms_px, align_max_px, grid_rms_px, grid_max_px;
    double noise_alpha, noise_beta;   /* core noise model, -1 = n/a */
    double align_alpha, align_beta;   /* noise model of the alignment weights, -1 = n/a */
    int align_capped;                 /* alignment model capped at the profile, -1 = n/a */
    double fit_alpha, fit_beta;       /* merge model before the profile cap, -1 = n/a */
    int noise_capped;                 /* merge model capped at the profile, -1 = n/a */
    uint32_t nodes_total, nodes_accepted;
    double gain[PS_MAX_FRAMES][3];    /* core modes: brightness gain R, G, B per frame (1 = none) */
    /* per frame, core modes only: alignment outcome before the merge */
    uint8_t field_valid[PS_MAX_FRAMES];
    uint32_t frame_nodes_total[PS_MAX_FRAMES], frame_nodes_accepted[PS_MAX_FRAMES];
    int32_t fit_tx_q8[PS_MAX_FRAMES], fit_ty_q8[PS_MAX_FRAMES];   /* global fit translation */
    uint32_t fit_rms_q8[PS_MAX_FRAMES];
    int have_frame_stats;
} run_result;

static unsigned default_scale(int alg, unsigned frames)
{
    (void)alg;
    return frames >= 16 ? 2u : 1u;
}

/* Output scale actually used by a mode. */
static unsigned effective_scale(int alg, unsigned frames, unsigned requested)
{
    if (alg == ALG_LEGACY) return frames >= 16 ? 2u : 1u;
    return requested ? requested : default_scale(alg, frames);
}

/* Whether `alg` can run on this burst; fills why when not. */
static int alg_supported(int alg, const burst *b, char *why, size_t len)
{
    if (alg == ALG_LEGACY) {
        if (b->frames != 4 && b->frames != 8 && b->frames != 16 && b->frames != 32) {
            snprintf(why, len, "legacy needs 4, 8, 16 or 32 frames");
            return 0;
        }
        for (unsigned n = 0; n < b->frames; ++n)
            if (!is_z7ii_geometry(&b->info[n])) {
                snprintf(why, len, "legacy needs the full Z 7II geometry (use --full)");
                return 0;
            }
    }
    return 1;
}

static void alignment_error(const burst *b, unsigned ref, run_result *r)
{
    r->align_rms_px = r->align_max_px = -1;
    if (!b->truth_valid) return;
    double s2 = 0, mx = 0;
    unsigned n = 0;
    for (unsigned f = 0; f < b->frames; ++f) {
        if (f == ref || !r->meas_ok[f]) continue;
        double ex = (r->meas_dx[f] - (b->truth_dx_q8[f] - b->truth_dx_q8[ref])) / 256.0;
        double ey = (r->meas_dy[f] - (b->truth_dy_q8[f] - b->truth_dy_q8[ref])) / 256.0;
        double e = sqrt(ex * ex + ey * ey);
        s2 += e * e;
        if (e > mx) mx = e;
        ++n;
    }
    if (n) {
        r->align_rms_px = sqrt(s2 / n);
        r->align_max_px = mx;
    }
}

static int run_core(burst *b, const run_cfg *cfg, ps_sink sink, ps_hal hal, run_result *r)
{
    ps_params p;
    ps_params_default(&p, (enum ps_algorithm)cfg->alg, cfg->scale);
    p.motion = (uint8_t)cfg->motion;
    p.reference_frame = (uint8_t)cfg->ref;
    if (cfg->grid_step) p.grid_step = (uint16_t)cfg->grid_step;
    if (cfg->local_motion) p.local_motion = 1;

    static ps_job job;   /* large (fields); one job at a time */
    memset(&job, 0, sizeof job);
    job.params = &p;
    job.reuse_rows = b->from_files != 0;
    job.frames = b->frames;
    job.info = b->info;
    burst_initial_guess(b, job.init_dx_q8, job.init_dy_q8);
    job.source = burst_source(b);
    job.sink = sink;
    job.hal = hal;
    job.profile = &r->prof;

    size_t need = ps_job_memory(&p, b->frames, b->info);
    if (!need) return PS_ERR_ARGS;
    void *mem = xmalloc(need);
    if (!mem) return PS_ERR_MEMORY;
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    r->arena_bytes = need;
    if (cfg->verbose)
        fprintf(stderr, "  %s: arena %.1f MB (ps_job_memory)\n", alg_names[cfg->alg], need / 1e6);

    int rc = ps_job_prepare(&job);
    if (rc == PS_OK) {
        rc = ps_align(&job);
        if (rc == PS_ERR_ALIGN && !cfg->fail_unaligned) {
            die_msg("warning: no frame could be aligned, output is the reference frame only");
            rc = PS_OK;
        }
    }
    if (rc == PS_OK || rc == PS_ERR_ALIGN) {
        ps_state *st = ps_job_state(&job);
        if (st) {
            r->noise_alpha = st->noise.alpha_q16 / 65536.0;
            r->noise_beta = st->noise.beta_q8 / 256.0;
            r->align_alpha = st->align_noise.alpha_q16 / 65536.0;
            r->align_beta = st->align_noise.beta_q8 / 256.0;
            r->align_capped = (int)st->align_capped;
            r->fit_alpha = st->noise_fit.alpha_q16 / 65536.0;
            r->fit_beta = st->noise_fit.beta_q8 / 256.0;
            r->noise_capped = (int)st->noise_capped;
            for (unsigned f = 0; f < b->frames; ++f) {
                r->gain[f][0] = st->gain_q16[f][0] / 65536.0;
                r->gain[f][1] = st->gain_q16[f][1] / 65536.0;
                r->gain[f][2] = st->gain_q16[f][3] / 65536.0;
            }
        }
        for (unsigned f = 0; f < b->frames; ++f) {
            r->nodes_total += job.align_stats[f].nodes_total;
            r->nodes_accepted += job.align_stats[f].nodes_accepted;
            r->frame_nodes_total[f] = job.align_stats[f].nodes_total;
            r->frame_nodes_accepted[f] = job.align_stats[f].nodes_accepted;
            r->fit_rms_q8[f] = job.align_stats[f].residual_rms_q8;
            r->field_valid[f] = job.field[f].valid;
            r->fit_tx_q8[f] = job.field[f].affine_q16[4];
            r->fit_ty_q8[f] = job.field[f].affine_q16[5];
        }
        r->have_frame_stats = 1;
        if (getenv("Z7PS_DUMP_FIELD"))
            for (unsigned f = 1; f < b->frames; ++f) {
                const ps_field *fd = &job.field[f];
                fprintf(stderr, "field %u: %ux%u step %u valid %u spread %.2f resid %.3f affine %d %d %d %d %.3f %.3f\n", f,
                        fd->nodes_x, fd->nodes_y, fd->step, fd->valid, fd->spread_q8 / 256.0, fd->residual_q8 / 256.0,
                        fd->affine_q16[0], fd->affine_q16[1], fd->affine_q16[2], fd->affine_q16[3],
                        fd->affine_q16[4] / 256.0, fd->affine_q16[5] / 256.0);
                for (uint32_t y = 0; fd->dx_q8 && y < fd->nodes_y; ++y) {
                    for (uint32_t x = 0; x < fd->nodes_x; ++x) {
                        size_t k = (size_t)y * fd->nodes_x + x;
                        fprintf(stderr, " %+5.2f,%+5.2f/%4u", fd->dx_q8[k] / 256.0, fd->dy_q8[k] / 256.0,
                                fd->confidence[k]);
                    }
                    fprintf(stderr, "\n");
                }
            }
        if (rc == PS_OK) rc = ps_merge(&job);
    }
    if (rc == PS_OK || rc == PS_ERR_WRITE || rc == PS_ERR_ALIGN) {
        const ps_frame_info *in = &b->info[0];
        int32_t cx = (int32_t)(in->left + in->width / 2), cy = (int32_t)(in->top + in->height / 2);
        unsigned counted = 0;
        double g2 = 0, gmax = 0;
        unsigned gn = 0;
        for (unsigned f = 0; f < b->frames; ++f) {
            const ps_field *fd = &job.field[f];
            r->meas_ok[f] = fd->valid && fd->dx_q8;
            if (!r->meas_ok[f]) continue;
            ++counted;
            ps_field_eval(fd, cx, cy, &r->meas_dx[f], &r->meas_dy[f]);
            if (!b->truth_valid || f == cfg->ref) continue;
            /* grid: the synthetic truth is a uniform translation (no rotation in eval) */
            for (int gy = 0; gy < 9; ++gy)
                for (int gx = 0; gx < 9; ++gx) {
                    int32_t x = (int32_t)(in->left + (uint32_t)((2 * gx + 1) * (int)in->width / 18));
                    int32_t y = (int32_t)(in->top + (uint32_t)((2 * gy + 1) * (int)in->height / 18));
                    int32_t dx, dy;
                    ps_field_eval(fd, x, y, &dx, &dy);
                    double ex = (dx - (b->truth_dx_q8[f] - b->truth_dx_q8[cfg->ref])) / 256.0;
                    double ey = (dy - (b->truth_dy_q8[f] - b->truth_dy_q8[cfg->ref])) / 256.0;
                    double e2 = ex * ex + ey * ey;
                    g2 += e2;
                    if (sqrt(e2) > gmax) gmax = sqrt(e2);
                    ++gn;
                }
        }
        if (gn) {
            r->grid_rms_px = sqrt(g2 / gn);
            r->grid_max_px = gmax;
        }
        r->valid_frames = job.frames_aligned;
        if (counted != job.frames_aligned)
            die_msg("internal: %u valid fields but frames_aligned %u", counted, job.frames_aligned);
    }
    free(mem);
    return rc;
}

static int run_algorithm(burst *b, const run_cfg *cfg, ps_sink sink, run_result *r)
{
    memset(r, 0, sizeof *r);
    r->grid_rms_px = r->grid_max_px = -1;
    r->noise_alpha = r->noise_beta = -1;
    r->align_alpha = r->align_beta = -1;
    r->align_capped = -1;
    r->fit_alpha = r->fit_beta = -1;
    r->noise_capped = -1;
    r->out_w = b->info[0].width * cfg->scale;
    r->out_h = b->info[0].height * cfg->scale;
    hal_ctx hc;
    ps_hal hal = make_hal(&hc, alg_names[cfg->alg]);
    double t0 = now_s();
    int rc;
    switch (cfg->alg) {
    case ALG_LEGACY:
        rc = legacy_merge(b, sink, hal, &r->prof, r->meas_dx, r->meas_dy);
        for (unsigned f = 0; f < b->frames; ++f) r->meas_ok[f] = 1;
        r->valid_frames = b->frames;
        break;
    case ALG_REFERENCE: {
        reference_params rp = {cfg->scale, cfg->motion != PS_MOTION_OFF, 0, 3};
        rc = reference_merge(b, &rp, sink, hal, &r->prof, r->meas_dx, r->meas_dy);
        for (unsigned f = 0; f < b->frames; ++f) r->meas_ok[f] = 1;
        r->valid_frames = b->frames;
        break;
    }
    default:
        rc = run_core(b, cfg, sink, hal, r);
        break;
    }
    r->wall_s = now_s() - t0;
    hal_done(&hc);
    r->rc = rc;
    alignment_error(b, cfg->alg >= ALG_LEGACY ? 0 : cfg->ref, r);
    return rc;
}

static const char *status_name(int rc)
{
    switch (rc) {
    case PS_OK: return "ok";
    case PS_ERR_ARGS: return "invalid arguments";
    case PS_ERR_MEMORY: return "out of memory";
    case PS_ERR_READ: return "read error";
    case PS_ERR_WRITE: return "write error";
    case PS_ERR_CANCELLED: return "cancelled";
    case PS_ERR_ALIGN: return "alignment failed";
    default: return "error";
    }
}

/* ----------------------------------------------------------- benchmark record */

enum { BS_NEF_READ, BS_DECODE, BS_NORMALISE, BS_ESTIMATE, BS_ALIGN, BS_RECON, BS_DEMOSAIC,
       BS_COLOUR, BS_DNG, BS_WRITE, BS_COUNT };
static const char *const bs_names[BS_COUNT] = {
    "nef_read", "raw_decompression", "sample_normalisation", "displacement_estimation",
    "alignment", "reconstruction", "demosaicing", "colour_processing", "dng_generation",
    "storage_write"};

typedef struct bench_rec {
    char label[48];
    const char *alg;
    unsigned frames, scale;
    uint32_t out_w, out_h;
    double stage_s[BS_COUNT];
    int stage_na[BS_COUNT];
    const char *na_why[BS_COUNT];
    double total_s;
    uint64_t peak_rss;        /* process high-water mark so far (inputs, generator, earlier runs) */
    uint64_t peak_rss_rise;   /* growth of that mark during this run (0 = under an earlier peak) */
    size_t arena_reserved, arena_peak;
    uint64_t allocations;
    uint64_t bytes_read, bytes_written;
    double mps;
    double storage_wait_s;
    const char *input_mode;
    double noise_alpha, noise_beta;   /* core noise model of the reference, -1 = n/a */
    unsigned frames_aligned;          /* frames merged, reference included (all for legacy) */
} bench_rec;

static void bench_na(bench_rec *br, int stage, const char *why)
{
    br->stage_na[stage] = 1;
    br->na_why[stage] = why;
    br->stage_s[stage] = 0;
}

/* Fill a record from a run plus the desktop-side times. nef_read_s/decode_s < 0 = the read
 * and decode happened inside the merge (READ stage); nef_read_s == 0 with no file bytes =
 * in-memory frames. bytes_written = 0: nothing stored. */
static void bench_fill(bench_rec *br, const char *label, const run_cfg *cfg, const burst *b,
                       const run_result *r, double nef_read_s, double decode_s, uint64_t file_bytes,
                       double dng_s, double write_s, uint64_t bytes_written, double total_s,
                       uint64_t mallocs, const char *input_mode)
{
    memset(br, 0, sizeof *br);
    snprintf(br->label, sizeof br->label, "%s", label);
    br->alg = alg_names[cfg->alg];
    br->frames = b->frames;
    br->scale = cfg->scale;
    br->out_w = r->out_w;
    br->out_h = r->out_h;
    const uint64_t *us = r->prof.stage_us;
    if (nef_read_s < 0) {
        bench_na(br, BS_NEF_READ, "included in raw_decompression: streaming read+decode");
        br->stage_s[BS_DECODE] = us[PS_STAGE_READ] * 1e-6;
    } else if (nef_read_s == 0 && !file_bytes) {
        bench_na(br, BS_NEF_READ, "in-memory frames: no file read");
        bench_na(br, BS_DECODE, "in-memory frames: no decode; row copies are in the total only");
    } else {
        br->stage_s[BS_NEF_READ] = nef_read_s;
        br->stage_s[BS_DECODE] = decode_s + us[PS_STAGE_READ] * 1e-6;  /* + memcpy reads */
    }
    br->stage_s[BS_NORMALISE] = us[PS_STAGE_NORMALIZE] * 1e-6;
    br->stage_s[BS_ESTIMATE] = us[PS_STAGE_ESTIMATE] * 1e-6;
    br->stage_s[BS_ALIGN] = us[PS_STAGE_ALIGN] * 1e-6;
    if (cfg->alg == ALG_LEGACY)
        bench_na(br, BS_ALIGN, "included in displacement_estimation: one global shift per frame");
    else if (cfg->alg == ALG_REFERENCE)
        bench_na(br, BS_ALIGN, "applied inside reconstruction: per-tile flow used by the gather");
    /* reconstruction includes the num/den normalisation to output values */
    br->stage_s[BS_RECON] = (us[PS_STAGE_KERNEL] + us[PS_STAGE_ROBUST] + us[PS_STAGE_ACCUMULATE] +
                             us[PS_STAGE_NORMALIZE_OUT]) * 1e-6;
    bench_na(br, BS_DEMOSAIC, cfg->alg == ALG_LEGACY
                                  ? "joint with reconstruction: nearest-site placement"
                                  : "joint with reconstruction: kernel regression on the CFA");
    bench_na(br, BS_COLOUR, "none: the DNG keeps camera RGB; normalisation is in reconstruction");
    br->stage_s[BS_DNG] = dng_s;
    if (bytes_written) br->stage_s[BS_WRITE] = write_s;
    else bench_na(br, BS_WRITE, "nothing stored: no output file");
    br->total_s = total_s;
    br->peak_rss = peak_rss_bytes();
    br->arena_reserved = r->arena_bytes;
    br->arena_peak = r->prof.arena_peak;
    br->allocations = (uint64_t)r->prof.arena_allocations + mallocs;
    br->bytes_read = file_bytes ? file_bytes : r->prof.bytes_read_pixels;
    br->bytes_written = bytes_written;
    br->mps = total_s > 0 ? (double)r->out_w * r->out_h / 1e6 / total_s : 0;
    br->storage_wait_s = (nef_read_s > 0 ? nef_read_s : 0) + write_s;
    br->input_mode = input_mode;
    br->noise_alpha = r->noise_alpha;
    br->noise_beta = r->noise_beta;
    br->frames_aligned = r->valid_frames;
}

static void bench_print(const bench_rec *br)
{
    printf("\nbenchmark %s: %s, %u frames (%u aligned), scale %u, output %ux%u (%s)\n", br->label, br->alg,
           br->frames, br->frames_aligned, br->scale, br->out_w, br->out_h, br->input_mode);
    for (int i = 0; i < BS_COUNT; ++i) {
        if (br->stage_na[i])
            printf("  %2d %-24s     n/a  (%s)\n", i + 1, bs_names[i], br->na_why[i] ? br->na_why[i] : "");
        else
            printf("  %2d %-24s %8.3f s\n", i + 1, bs_names[i], br->stage_s[i]);
    }
    printf("     total                    %8.3f s   %.2f MP/s (output MP / total)\n", br->total_s,
           br->mps);
    printf("     arena reserved %.1f MB, arena/heap peak %.1f MB; process peak RSS %.1f MB (high-water"
           " mark incl. inputs and earlier runs), rise in this run %.1f MB\n",
           br->arena_reserved / 1e6, br->arena_peak / 1e6, br->peak_rss / 1e6, br->peak_rss_rise / 1e6);
    printf("     allocations %llu, bytes read %.1f MB, written %.1f MB, storage wait %.3f s\n",
           (unsigned long long)br->allocations, br->bytes_read / 1e6, br->bytes_written / 1e6,
           br->storage_wait_s);
    if (br->noise_alpha >= 0)
        printf("     noise model (reference frame): alpha %.4f DN/DN, beta %.2f DN^2\n", br->noise_alpha,
               br->noise_beta);
}

static int bench_write_json(const char *path, const bench_rec *r, unsigned n)
{
    safe_out so;
    if (safe_out_open(&so, path, "w")) return -1;
    FILE *f = so.f;
    fprintf(f, "{\n  \"tool\": \"z7ii-pixelshift\",\n  \"runs\": [\n");
    for (unsigned i = 0; i < n; ++i) {
        const bench_rec *b = &r[i];
        fprintf(f, "    {\"label\": \"%s\", \"algorithm\": \"%s\", \"frames\": %u, \"frames_aligned\": %u, "
                   "\"scale\": %u, \"out_width\": %u, \"out_height\": %u, \"input_mode\": \"%s\",\n     \"stages_s\": {",
                b->label, b->alg, b->frames, b->frames_aligned, b->scale, b->out_w, b->out_h, b->input_mode);
        for (int s = 0; s < BS_COUNT; ++s) {
            fprintf(f, "%s\"%s\": ", s ? ", " : "", bs_names[s]);
            if (b->stage_na[s]) fprintf(f, "null");
            else jnum(f, b->stage_s[s]);
        }
        fprintf(f, "},\n     \"total_s\": ");
        jnum(f, b->total_s);
        fprintf(f, ", \"mp_per_s\": ");
        jnum(f, b->mps);
        fprintf(f, ", \"process_peak_rss_bytes\": %llu, \"peak_rss_rise_bytes\": %llu, "
                   "\"arena_reserved_bytes\": %zu, \"arena_peak_bytes\": %zu, "
                   "\"allocations\": %llu, \"bytes_read\": %llu, \"bytes_written\": %llu, "
                   "\"storage_wait_s\": ",
                (unsigned long long)b->peak_rss, (unsigned long long)b->peak_rss_rise, b->arena_reserved,
                b->arena_peak, (unsigned long long)b->allocations, (unsigned long long)b->bytes_read,
                (unsigned long long)b->bytes_written);
        jnum(f, b->storage_wait_s);
        fprintf(f, "}%s\n", i + 1 < n ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    return safe_out_close(&so, 1);
}

static int bench_write_csv(const char *path, const bench_rec *r, unsigned n)
{
    safe_out so;
    if (safe_out_open(&so, path, "w")) return -1;
    FILE *f = so.f;
    fprintf(f, "label,algorithm,frames,scale,out_width,out_height,input_mode");
    for (int s = 0; s < BS_COUNT; ++s) fprintf(f, ",%s_s", bs_names[s]);
    fprintf(f, ",total_s,mp_per_s,process_peak_rss_bytes,peak_rss_rise_bytes,arena_reserved_bytes,"
               "arena_peak_bytes,allocations,"
               "bytes_read,bytes_written,storage_wait_s,frames_aligned\n");
    for (unsigned i = 0; i < n; ++i) {
        const bench_rec *b = &r[i];
        fprintf(f, "%s,%s,%u,%u,%u,%u,\"%s\"", b->label, b->alg, b->frames, b->scale, b->out_w, b->out_h,
                b->input_mode);
        for (int s = 0; s < BS_COUNT; ++s) {
            if (b->stage_na[s]) fprintf(f, ",");
            else fprintf(f, ",%.6f", b->stage_s[s]);
        }
        fprintf(f, ",%.6f,%.4f,%llu,%llu,%zu,%zu,%llu,%llu,%llu,%.6f,%u\n", b->total_s, b->mps,
                (unsigned long long)b->peak_rss, (unsigned long long)b->peak_rss_rise, b->arena_reserved,
                b->arena_peak,
                (unsigned long long)b->allocations, (unsigned long long)b->bytes_read,
                (unsigned long long)b->bytes_written, b->storage_wait_s, b->frames_aligned);
    }
    return safe_out_close(&so, 1);
}

/* ------------------------------------------------------- merge to a DNG file */

typedef struct merge_out {
    const char *dng_path;     /* 0 = null output (DNG still generated, not stored) */
    const char *mask_path, *tiff_path, *preview_path;
    int capture_full;         /* keep the whole image in memory (eval) */
} merge_out;

typedef struct merge_report {
    run_result run;
    double dng_s, write_s;    /* DNG generation (header + rows minus fwrite), storage write */
    uint64_t bytes_written;
    double total_s;
    int extra_failed;         /* the DNG is fine, but a mask, TIFF or preview was not written */
    uint16_t *full;           /* when capture_full */
    uint8_t *mask;
} merge_report;

static int sink_fail(out_sink *s, int rc)
{
    free(s->full);
    free(s->mask);
    free(s->pacc);
    s->full = 0;
    s->mask = 0;
    s->pacc = 0;
    return rc;
}

/* Run one algorithm on the burst into a DNG (or null) writer plus optional extras. */
static int merge_to_outputs(burst *b, const run_cfg *cfg, const merge_out *mo, merge_report *rep)
{
    memset(rep, 0, sizeof *rep);
    const unsigned ref = cfg->alg >= ALG_LEGACY ? 0 : cfg->ref;
    const uint32_t ow = b->info[0].width * cfg->scale, oh = b->info[0].height * cfg->scale;
    double t_start = now_s();

    out_sink s;
    memset(&s, 0, sizeof s);
    s.w = ow;
    s.h = oh;
    int need_full = mo->capture_full || mo->tiff_path;
    if (need_full) {
        size_t bytes = (size_t)ow * oh * 6;
        if (bytes > (1u << 30)) fprintf(stderr, "note: keeping the %.2f GB image in memory\n", bytes / 1e9);
        s.full = xmalloc(bytes);
        if (!s.full) return sink_fail(&s, PS_ERR_MEMORY);
    }
    if (mo->mask_path || mo->capture_full) {
        s.mask = xcalloc((size_t)ow * oh, 1);
        if (!s.mask) return sink_fail(&s, PS_ERR_MEMORY);
    }
    if (mo->preview_path) {
        s.pf = (ow + 2047) / 2048;
        if (!s.pf) s.pf = 1;
        s.pw = (ow + s.pf - 1) / s.pf;
        s.ph = (oh + s.pf - 1) / s.pf;
        s.pacc = xcalloc((size_t)s.pw * s.ph * 3, sizeof(uint32_t));
        if (!s.pacc) return sink_fail(&s, PS_ERR_MEMORY);
    }

    /* DNG header */
    outfile of;
    ps_dng_writer w;
    memset(&w, 0, sizeof w);
    char software[96];
    snprintf(software, sizeof software, "z7ii-pixelshift %s x%u", alg_names[cfg->alg], cfg->scale);
    double t0 = now_s();
    if (out_open(&of, mo->dng_path)) {
        die_msg("cannot create %s: %s", mo->dng_path, strerror(errno));
        return sink_fail(&s, PS_ERR_WRITE);
    }
    ps_dng_meta dm;
    nef_fill_dng_meta(&b->meta[ref], ow, oh, software, &dm);
    /* noise reduction from averaging: about 1/sqrt(frames per output sample) */
    double neff = (double)b->frames / (cfg->scale * cfg->scale);
    if (neff < 1) neff = 1;
    dm.baseline_noise.n = (uint32_t)lround(10000.0 / sqrt(neff));
    dm.baseline_noise.d = 10000;
    uint32_t hb = ps_dng_header_bytes(&dm);
    uint8_t *scratch = hb ? xmalloc(hb) : 0;
    w.write = out_write;
    w.ctx = &of;
    if (!scratch || ps_dng_begin(&w, &dm, scratch)) {
        die_msg("cannot build the DNG header (%ux%u)", ow, oh);
        free(scratch);
        out_close(&of, 0);
        return sink_fail(&s, PS_ERR_WRITE);
    }
    free(scratch);
    double hdr_s = now_s() - t0 - of.write_s;
    s.dng = &w;
    s.of = &of;

    int rc = run_algorithm(b, cfg, make_sink(&s), &rep->run);
    if (rc == PS_OK && s.error) rc = PS_ERR_WRITE;
    if (rc == PS_OK && ps_dng_end(&w)) rc = PS_ERR_WRITE;
    if (out_close(&of, rc == PS_OK) && rc == PS_OK) rc = PS_ERR_WRITE;

    rep->dng_s = hdr_s + s.dng_rows_s - s.write_s_in_rows;
    rep->write_s = of.write_s;
    rep->bytes_written = of.bytes;

    if (rc == PS_OK && mo->mask_path) {
        if (!s.mask_seen)
            fprintf(stderr, "note: %s produces no coverage mask; %s not written\n", alg_names[cfg->alg],
                    mo->mask_path);
        else if (write_pgm8(mo->mask_path, s.mask, ow, oh)) {
            die_msg("cannot write %s", mo->mask_path);
            rep->extra_failed = 1;
        }
    }
    if (!s.mask_seen && s.mask) {
        free(s.mask);
        s.mask = 0;
    }
    double wb[3] = {1, 1, 1};
    if (b->info[ref].wb_q10[1]) {
        wb[0] = (double)b->info[ref].wb_q10[0] / b->info[ref].wb_q10[1];
        wb[2] = (double)b->info[ref].wb_q10[3] / b->info[ref].wb_q10[1];
    }
    if (rc == PS_OK && mo->tiff_path && write_tiff16(mo->tiff_path, s.full, ow, oh)) {
        die_msg("cannot write %s", mo->tiff_path);
        rep->extra_failed = 1;
    }
    if (rc == PS_OK && mo->preview_path) {
        uint16_t *pv = sink_preview(&s);
        if (!pv || write_preview_ppm(mo->preview_path, pv, s.pw, s.ph, wb)) {
            die_msg("cannot write %s", mo->preview_path);
            rep->extra_failed = 1;
        }
        free(pv);
    }
    free(s.pacc);
    if (mo->capture_full) {
        rep->full = s.full;
        rep->mask = s.mask;
    } else {
        free(s.full);
        free(s.mask);
    }
    rep->total_s = now_s() - t_start;
    return rc;
}

/* ------------------------------------------------- preloading NEFs (bench) */

/* Read every NEF fully (timed: storage read), then decode it (timed), and build a memory
 * burst. The merge then reads from memory (READ stage = memcpy). */
static int preload_burst(const burst *fb, burst *mb, double *read_s, double *decode_s,
                         uint64_t *file_bytes)
{
    memset(mb, 0, sizeof *mb);
    *read_s = *decode_s = 0;
    *file_bytes = 0;
    mb->frames = fb->frames;
    memcpy(mb->info, fb->info, sizeof mb->info);
    memcpy(mb->meta, fb->meta, sizeof mb->meta);
    memcpy(mb->nominal_dx_q8, fb->nominal_dx_q8, sizeof mb->nominal_dx_q8);
    memcpy(mb->nominal_dy_q8, fb->nominal_dy_q8, sizeof mb->nominal_dy_q8);
    uint8_t *buf = xmalloc(4u << 20);
    if (!buf) return -1;
    for (unsigned n = 0; n < fb->frames; ++n) {
        double t0 = now_s();
        FILE *f = fopen(fb->paths[n], "rb");
        if (!f) { die_msg("%s: %s", fb->paths[n], strerror(errno)); free(buf); return -1; }
        setvbuf(f, 0, _IONBF, 0);
        size_t got;
        while ((got = fread(buf, 1, 4u << 20, f)) > 0) *file_bytes += got;
        fclose(f);
        *read_s += now_s() - t0;
        char err[256];
        nef_meta m;
        t0 = now_s();
        mb->memory[n] = nef_load_full(fb->paths[n], &m, err, sizeof err);
        ++g_mallocs;
        *decode_s += now_s() - t0;
        if (!mb->memory[n]) {
            die_msg("%s", err);
            free(buf);
            return -1;
        }
    }
    free(buf);
    return 0;
}

/* --------------------------------------------------------------- arguments */

typedef struct args {
    int argc;
    char **argv;
    int i;
} args;

static const char *next_value(args *a, const char *opt)
{
    if (a->i + 1 >= a->argc) {
        die_msg("%s needs a value", opt);
        exit(2);
    }
    return a->argv[++a->i];
}

static unsigned next_uint(args *a, const char *opt)
{
    const char *v = next_value(a, opt);
    char *end;
    unsigned long x = strtoul(v, &end, 10);
    if (*end || end == v) {
        die_msg("%s: bad number '%s'", opt, v);
        exit(2);
    }
    return (unsigned)x;
}

static double next_double(args *a, const char *opt)
{
    const char *v = next_value(a, opt);
    char *end;
    double x = strtod(v, &end);
    if (*end || end == v) {
        die_msg("%s: bad number '%s'", opt, v);
        exit(2);
    }
    return x;
}

static void usage(FILE *f)
{
    fprintf(f,
"usage: z7ii-pixelshift <command> [options]\n"
"\n"
"  merge  --input DIR | --files A.NEF B.NEF ...  --output OUT.dng\n"
"         [--algorithm legacy|reference|adaptive|fast|handheld] (default adaptive)\n"
"         [--scale 1|2] (default 2 for >= 16 frames, else 1; legacy uses its own rule)\n"
"         [--motion-compensation auto|on|off] [--local-motion] [--reference N]\n"
"         [--benchmark] [--bench-json F] [--bench-csv F] [--mask F.pgm] [--tiff F.tif]\n"
"         [--preview F.ppm] [--null-output] [--align-report F.tsv] [--quiet]\n"
"         core modes exit 3 and write no output if no frame aligns to the reference\n"
"  synth  --output DIR --frames N [--scene chart|image] [--image NEF] [--template NEF]\n"
"         [--pattern pixelshift|handheld] [--iso N] [--motion] [--jitter PX] [--seed S]\n"
"         [--exposure F] (scene x F before the sensor: F > 1 clips highlights at 16383)\n"
"         [--gain-jitter F] [--gain-jitter-colour F] [--offset-jitter DN] (frames 1.. get a\n"
"         brightness gain uniform in 1 +- F, per channel 1 +- F, offset +- DN: flicker, drift)\n"
"         full-size burst written as NEFs (about 85 MB each) + truth.json\n"
"  eval   [--frames N] [--scene chart|image] [--image NEF] [--iso N] [--motion]\n"
"         [--pattern pixelshift|handheld] [--jitter PX] [--seed S] [--scale 1|2] [--exposure F]\n"
"         [--gain-jitter F] [--gain-jitter-colour F] [--offset-jitter DN]\n"
"         [--algorithms list] [--small | --full] [--json F] [--csv F] [--outdir DIR]\n"
"         [--motion-compensation auto|on|off] [--local-motion]\n"
"         [--require ALG:DB[:RMS[:MTF]] ...] (exit 3 if ALG's PSNR (static part with --motion)\n"
"         < DB, it used fewer than all frames, alignment RMS > RMS px or MTF50 < MTF c/px)\n"
"  wrap   --output DIR [--template NEF] [--name P] [--flip auto|none|h|v|hv] [--order auto|LIST]\n"
"         [--pad mirror|black] [--search PX] [--iso N] [--level-scale S]\n"
"         RAW[@SHOT] ...  (needs LibRaw; desktop tests only)\n"
"         other cameras' pixel-shift raws (e.g. Sony ARW, Pentax multi-shot PEF) as Z 7II NEFs\n"
"         with their real ISO, black and WB; frames reordered/flipped to the Z 7II pattern\n"
"  bench  [--input DIR | --files ...] [--frames N] [--algorithms list] [--small | --full]\n"
"         [--nef-dir DIR] [--stream] [--output-dir DIR] [--json F] [--csv F] [--motion]\n"
"         [--local-motion]\n"
"  lenscal --model NAME --focal MM [--maker NAME] [--mount NAME] [--comment TEXT] [--xml OUT.xml]\n"
"         [--vignetting RAW ...] [--vignetting-mode flat|smooth] [--smooth-tol T]\n"
"         [--illumination linear|quadratic] [--tca RAW ...] [--tca-model linear|poly3]\n"
"         [--distortion-points P.txt [--distortion-nef RAW | --distortion-pgm IMG.pgm]\n"
"         [--feature edge|line] [--search PX] [--step PX] [--write-points F.txt] [--frame WxH]]\n"
"         [--distance M,M] [--distortion-nef RAW --export-green F.pgm]  (image for guide points)\n"
"         Lensfun calibration from raw files (in-camera corrections off), written as a Lensfun\n"
"         <lens> entry. RAW: Nikon Z 7II NEF; with LibRaw also other full-frame Nikon Z NEFs and\n"
"         Sony ILCE-7/9/1 ARWs (calibration only); see docs/advanced-pixel-shift/LENS_CALIBRATION.md\n"
"  licenses   third-party data notices (Lensfun-derived lens table, CC BY-SA 3.0)\n"
"  --version  version and licences\n"
"\n"
"  --local-motion  robust modes (adaptive, handheld): per-tile local motion search in the\n"
"                  merge (ps_params.local_motion). Off by default: held out it helped only\n"
"                  the synthetic chart at 8 frames, cost 0.1-0.4 dB on image scenes and\n"
"                  makes the merge 1.5-2x slower on moving content (RESULTS.md).\n"
"\n"
"algorithm lists are comma separated (fast,adaptive,handheld,reference,legacy or all).\n"
"\n"
"licences: code MIT; the built-in lens table contains Lensfun-derived data under\n"
"CC BY-SA 3.0 (the Lensfun project and contributors). See 'z7ii-pixelshift licenses' and NOTICE.\n");
}

/* ------------------------------------------------------------------- merge */

/* Per-frame alignment outcome as TSV (merge --align-report). For core modes: field valid,
 * accepted/total nodes, fit RMS and the global fit translation for every frame, plus the
 * displacement at the image centre for the frames that were used. */
static int write_align_report(const char *path, const burst *b, const run_cfg *cfg, const run_result *r)
{
    safe_out so;
    if (safe_out_open(&so, path, "w")) return -1;
    FILE *f = so.f;
    fprintf(f, "algorithm\tframe\tused\tfield_valid\tnodes_accepted\tnodes_total\tfit_rms_px\tfit_dx_px\tfit_dy_px"
               "\tcentre_dx_px\tcentre_dy_px\tnominal_dx_px\tnominal_dy_px\tiso\tnoise_alpha\tnoise_beta"
               "\talign_alpha\talign_beta\talign_capped\tfit_alpha\tfit_beta\tnoise_capped\tgain_r\tgain_g\tgain_b\n");
    for (unsigned k = 0; k < b->frames; ++k) {
        fprintf(f, "%s\t%u\t%u\t", alg_names[cfg->alg], k, r->meas_ok[k] ? 1u : 0u);
        if (r->have_frame_stats)
            fprintf(f, "%u\t%u\t%u\t%.3f\t%.3f\t%.3f\t", r->field_valid[k], r->frame_nodes_accepted[k],
                    r->frame_nodes_total[k], r->fit_rms_q8[k] / 256.0, r->fit_tx_q8[k] / 256.0, r->fit_ty_q8[k] / 256.0);
        else
            fprintf(f, "NA\tNA\tNA\tNA\tNA\tNA\t");
        if (r->meas_ok[k]) fprintf(f, "%.3f\t%.3f\t", r->meas_dx[k] / 256.0, r->meas_dy[k] / 256.0);
        else fprintf(f, "NA\tNA\t");
        fprintf(f, "%.2f\t%.2f\t%u\t", b->nominal_dx_q8[k] / 256.0, b->nominal_dy_q8[k] / 256.0, b->info[k].iso);
        if (r->noise_alpha >= 0) fprintf(f, "%.4f\t%.2f\t", r->noise_alpha, r->noise_beta);
        else fprintf(f, "NA\tNA\t");
        if (r->align_alpha >= 0) fprintf(f, "%.4f\t%.2f\t%d\t", r->align_alpha, r->align_beta, r->align_capped);
        else fprintf(f, "NA\tNA\tNA\t");
        if (r->fit_alpha >= 0) fprintf(f, "%.4f\t%.2f\t%d\t", r->fit_alpha, r->fit_beta, r->noise_capped);
        else fprintf(f, "NA\tNA\tNA\t");
        /* brightness gain the core applied to the frame (ps_state.gain_q16), 1 = none */
        if (r->have_frame_stats)
            fprintf(f, "%.4f\t%.4f\t%.4f\n", r->gain[k][0], r->gain[k][1], r->gain[k][2]);
        else
            fprintf(f, "NA\tNA\tNA\n");
    }
    return safe_out_close(&so, 1);
}

static int cmd_merge(int argc, char **argv)
{
    args a = {argc, argv, 1};
    const char *input = 0, *output = 0, *bench_json = 0, *bench_csv = 0, *mask = 0, *tiff = 0,
               *preview = 0, *align_report = 0;
    char *files[PS_MAX_FRAMES + 1];
    unsigned nfiles = 0, scale = 0, ref = 0;
    int alg = ALG_ADAPTIVE, motion = PS_MOTION_AUTO, motion_given = 0, benchmark = 0,
        null_output = 0, ref_given = 0;
    unsigned grid_step = 0;
    int local_motion = 0;
    for (; a.i < argc; ++a.i) {
        const char *o = argv[a.i];
        if (!strcmp(o, "--input")) input = next_value(&a, o);
        else if (!strcmp(o, "--files")) {
            while (a.i + 1 < argc && strncmp(argv[a.i + 1], "--", 2)) {
                if (nfiles == PS_MAX_FRAMES) { die_msg("too many files (max 32)"); return 2; }
                files[nfiles++] = argv[++a.i];
            }
        } else if (!strcmp(o, "--output")) output = next_value(&a, o);
        else if (!strcmp(o, "--algorithm")) {
            alg = parse_alg(next_value(&a, o));
            if (alg < 0) { die_msg("unknown algorithm"); return 2; }
        } else if (!strcmp(o, "--scale")) {
            scale = next_uint(&a, o);
            if (scale != 1 && scale != 2) { die_msg("--scale must be 1 or 2"); return 2; }
        } else if (!strcmp(o, "--motion-compensation")) {
            motion = parse_motion(next_value(&a, o));
            motion_given = 1;
            if (motion < 0) { die_msg("--motion-compensation auto|on|off"); return 2; }
        } else if (!strcmp(o, "--reference")) { ref = next_uint(&a, o); ref_given = 1; }
        else if (!strcmp(o, "--benchmark")) benchmark = 1;
        else if (!strcmp(o, "--bench-json")) { bench_json = next_value(&a, o); benchmark = 1; }
        else if (!strcmp(o, "--bench-csv")) { bench_csv = next_value(&a, o); benchmark = 1; }
        else if (!strcmp(o, "--mask")) mask = next_value(&a, o);
        else if (!strcmp(o, "--tiff")) tiff = next_value(&a, o);
        else if (!strcmp(o, "--preview")) preview = next_value(&a, o);
        else if (!strcmp(o, "--null-output")) null_output = 1;
        else if (!strcmp(o, "--align-report")) align_report = next_value(&a, o);
        else if (!strcmp(o, "--grid-step")) {
            grid_step = next_uint(&a, o);
            if (grid_step < 32 || grid_step > 4096) { die_msg("--grid-step 32..4096"); return 2; }
        }
        else if (!strcmp(o, "--quiet")) g_quiet = 1;
        else if (!strcmp(o, "--local-motion")) local_motion = 1;
        else { die_msg("merge: unknown option %s", o); usage(stderr); return 2; }
    }
    if ((!input && !nfiles) || (input && nfiles)) { die_msg("merge: give --input DIR or --files"); return 2; }
    if (!output && !null_output) { die_msg("merge: --output OUT.dng (or --null-output) required"); return 2; }

    burst b;
    char err[512];
    if (input ? burst_open_dir(&b, input, err, sizeof err) : burst_open_files(&b, files, nfiles, err, sizeof err)) {
        die_msg("%s", err);
        return 1;
    }
    const char *const outs[] = {null_output ? 0 : output, mask, tiff, preview, align_report, bench_json,
                                bench_csv};
    if (check_outputs(outs, sizeof outs / sizeof outs[0], (const char *const *)b.paths, b.frames)) {
        burst_free(&b);
        return 2;
    }
    char why[128];
    if (!alg_supported(alg, &b, why, sizeof why)) { die_msg("%s", why); burst_free(&b); return 2; }
    if (ref >= b.frames) { die_msg("--reference must be < %u", b.frames); burst_free(&b); return 2; }
    if (alg >= ALG_LEGACY && ref_given && ref) fprintf(stderr, "note: %s always uses frame 0 as reference\n", alg_names[alg]);
    if (alg == ALG_LEGACY && (scale && scale != effective_scale(alg, b.frames, 0)))
        fprintf(stderr, "note: legacy uses scale %u for %u frames (--scale ignored)\n",
                effective_scale(alg, b.frames, 0), b.frames);
    if (alg == ALG_LEGACY && motion_given) fprintf(stderr, "note: legacy has no motion compensation\n");
    if (alg == ALG_FAST && motion_given && motion != PS_MOTION_OFF)
        fprintf(stderr, "note: fast has no robustness; --motion-compensation is passed to the core\n");

    run_cfg cfg = {alg, effective_scale(alg, b.frames, scale), motion, ref, !g_quiet, grid_step, local_motion, 1};
    if (!motion_given) {
        ps_params dp;
        if (alg <= ALG_HANDHELD) {
            ps_params_default(&dp, (enum ps_algorithm)alg, cfg.scale);
            cfg.motion = dp.motion;
        }
    }
    if (!g_quiet)
        fprintf(stderr, "merge: %u frames, %s, scale %u, output %ux%u\n", b.frames, alg_names[alg], cfg.scale,
                b.info[0].width * cfg.scale, b.info[0].height * cfg.scale);
    if (output && !null_output) {
        uint64_t need = (uint64_t)b.info[0].width * cfg.scale * b.info[0].height * cfg.scale * 6 + (1u << 20);
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", output);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0; else snprintf(dir, sizeof dir, ".");
        uint64_t fr = free_disk_bytes(dir);
        if (fr && fr < need + (200u << 20)) {
            die_msg("not enough free disk for %.0f MB of DNG (%.0f MB free)", need / 1e6, fr / 1e6);
            burst_free(&b);
            return 1;
        }
    }

    uint64_t m0 = g_mallocs, rss0 = peak_rss_bytes();
    merge_out mo = {null_output ? 0 : output, mask, tiff, preview, 0};
    merge_report rep;
    signal(SIGINT, on_sigint);
    int rc = merge_to_outputs(&b, &cfg, &mo, &rep);
    /* No frame aligned: fail (exit 3, no output) instead of writing the reference frame
     * alone as a merge, as the camera does (MERGE_ALIGN_ERROR). The per-frame lines and the
     * --align-report are still written. */
    const int unaligned = rc == PS_ERR_ALIGN;
    if (rc != PS_OK && !unaligned) {
        die_msg("merge failed: %s", status_name(rc));
        burst_free(&b);
        return rc == PS_ERR_CANCELLED ? 130 : 1;
    }
    if (unaligned)
        die_msg("merge failed: no frame aligned to the reference (1/%u frames), nothing written", b.frames);
    else if (rep.run.valid_frames < b.frames)
        die_msg("warning: only %u/%u frames aligned; the output merges those frames only",
                rep.run.valid_frames, b.frames);
    if (!g_quiet) {
        if (unaligned) fprintf(stderr, "merge: alignment failed after %.2f s", rep.total_s);
        else fprintf(stderr, "merge: done in %.2f s", rep.total_s);
        fprintf(stderr, ", %u/%u frames aligned", rep.run.valid_frames, b.frames);
        if (output && !null_output && !unaligned)
            fprintf(stderr, ", wrote %s (%.1f MB)", output, rep.bytes_written / 1e6);
        fprintf(stderr, "\n");
        for (unsigned f = 0; f < b.frames; ++f)
            if (rep.run.meas_ok[f])
                fprintf(stderr, "  frame %2u: displacement (%+.3f, %+.3f) px, nominal (%+.2f, %+.2f)\n", f,
                        rep.run.meas_dx[f] / 256.0, rep.run.meas_dy[f] / 256.0, b.nominal_dx_q8[f] / 256.0,
                        b.nominal_dy_q8[f] / 256.0);
            else if (rep.run.have_frame_stats && f)
                fprintf(stderr, "  frame %2u: not aligned (excluded); nodes %u/%u accepted, global fit (%+.3f, %+.3f) px\n",
                        f, rep.run.frame_nodes_accepted[f], rep.run.frame_nodes_total[f], rep.run.fit_tx_q8[f] / 256.0,
                        rep.run.fit_ty_q8[f] / 256.0);
            else
                fprintf(stderr, "  frame %2u: not aligned (excluded)\n", f);
    }
    if (align_report && write_align_report(align_report, &b, &cfg, &rep.run)) {
        die_msg("cannot write %s", align_report);
        burst_free(&b);
        return 1;
    }
    if (unaligned) {
        burst_free(&b);
        return 3;
    }
    int status = rep.extra_failed;
    if (benchmark) {
        bench_rec br;
        bench_fill(&br, "merge", &cfg, &b, &rep.run, -1, 0, b.file_bytes_read, rep.dng_s, rep.write_s,
                   mo.dng_path ? rep.bytes_written : 0, rep.total_s, g_mallocs - m0,
                   "streaming NEF read+decode");
        br.peak_rss_rise = peak_rss_bytes() - rss0;
        bench_print(&br);
        if (bench_json && bench_write_json(bench_json, &br, 1)) {
            die_msg("cannot write %s", bench_json);
            status = 1;
        }
        if (bench_csv && bench_write_csv(bench_csv, &br, 1)) {
            die_msg("cannot write %s", bench_csv);
            status = 1;
        }
    }
    burst_free(&b);
    return status;
}

/* -------------------------------------------------------------------- wrap */

static const char *const flip_names[4] = {"none", "h", "v", "hv"};

/* Other cameras' pixel-shift raws (LibRaw) as Z 7II NEFs for desktop regression tests. */
static int cmd_wrap(int argc, char **argv)
{
    args a = {argc, argv, 1};
    const char *outdir = 0, *tmpl = DEFAULT_TEMPLATE, *name = "wrap";
    const char *inputs[PS_MAX_FRAMES];
    unsigned ninputs = 0, search = 3, iso_override = 0;
    double level_scale = 1.0;
    int flip = -1, pad = WRAP_PAD_MIRROR, order_given = 0;
    unsigned order[PS_MAX_FRAMES];
    for (; a.i < argc; ++a.i) {
        const char *o = argv[a.i];
        if (!strcmp(o, "--output")) outdir = next_value(&a, o);
        else if (!strcmp(o, "--template")) tmpl = next_value(&a, o);
        else if (!strcmp(o, "--name")) name = next_value(&a, o);
        else if (!strcmp(o, "--iso")) {
            iso_override = next_uint(&a, o);
            if (!iso_override || iso_override > 409600) { die_msg("--iso 1..409600"); return 2; }
        } else if (!strcmp(o, "--level-scale")) {
            level_scale = next_double(&a, o);
            if (!(level_scale >= 0.05 && level_scale <= 1.0)) { die_msg("--level-scale 0.05..1"); return 2; }
        } else if (!strcmp(o, "--search")) {
            search = next_uint(&a, o);
            if (search < 1 || search > 16) { die_msg("--search 1..16"); return 2; }
        } else if (!strcmp(o, "--pad")) {
            const char *v = next_value(&a, o);
            if (!strcmp(v, "mirror")) pad = WRAP_PAD_MIRROR;
            else if (!strcmp(v, "black")) pad = WRAP_PAD_BLACK;
            else { die_msg("--pad mirror|black"); return 2; }
        } else if (!strcmp(o, "--flip")) {
            const char *v = next_value(&a, o);
            flip = -2;
            for (int k = 0; k < 4; ++k) if (!strcmp(v, flip_names[k])) flip = k;
            if (!strcmp(v, "auto")) flip = -1;
            if (flip == -2) { die_msg("--flip auto|none|h|v|hv"); return 2; }
        } else if (!strcmp(o, "--order")) {
            const char *v = next_value(&a, o);
            if (strcmp(v, "auto")) {
                unsigned n = 0;
                for (const char *c = v; *c && n < PS_MAX_FRAMES;) {
                    char *end;
                    unsigned long x = strtoul(c, &end, 10);
                    if (end == c || x >= PS_MAX_FRAMES) { die_msg("--order: bad list '%s'", v); return 2; }
                    order[n++] = (unsigned)x;
                    c = *end == ',' ? end + 1 : end;
                    if (*end && *end != ',') { die_msg("--order: bad list '%s'", v); return 2; }
                }
                order_given = (int)n;
            }
        } else if (!strcmp(o, "--quiet")) g_quiet = 1;
        else if (o[0] == '-' && o[1] == '-') { die_msg("wrap: unknown option %s", o); usage(stderr); return 2; }
        else {
            if (ninputs == PS_MAX_FRAMES) { die_msg("too many inputs"); return 2; }
            inputs[ninputs++] = o;
        }
    }
    if (!wrap_available()) { die_msg("wrap needs a build with LibRaw (pkg-config libraw)"); return 2; }
    if (!outdir || !ninputs) { die_msg("wrap: --output DIR and raw files are required"); usage(stderr); return 2; }

    /* Expand inputs: FILE@N = shot N; a multi-shot file without @ = all of its shots. */
    char err[512];
    char *paths[PS_MAX_FRAMES];
    unsigned shots[PS_MAX_FRAMES], n = 0;
    for (unsigned i = 0; i < ninputs; ++i) {
        char *p = strdup(inputs[i]);
        if (!p) { die_msg("out of memory"); return 1; }
        char *at = strrchr(p, '@');
        long shot = -1;
        if (at && at[1]) {
            char *end;
            long v = strtol(at + 1, &end, 10);
            if (!*end && v >= 0) { shot = v; *at = 0; }
        }
        unsigned count = shot >= 0 ? 1u : wrap_shot_count(p, err, sizeof err);
        if (!count) { die_msg("%s", err); free(p); return 1; }
        for (unsigned k = 0; k < count; ++k) {
            if (n == PS_MAX_FRAMES) { die_msg("more than %d frames", PS_MAX_FRAMES); free(p); return 2; }
            paths[n] = k ? strdup(p) : p;
            shots[n++] = shot >= 0 ? (unsigned)shot : k;
        }
    }
    if (n < 2) { die_msg("wrap: a burst needs 2 frames or more"); return 2; }
    if (order_given && (unsigned)order_given != n) { die_msg("--order needs %u entries", n); return 2; }
    /* every entry in range (order[0] included: it indexes src, paths and shots below) */
    for (unsigned i = 0; order_given && i < n; ++i) {
        int bad = order[i] >= n;
        for (unsigned j = 0; j < i && !bad; ++j) bad = order[i] == order[j];
        if (bad) { die_msg("--order is not a permutation of 0..%u", n - 1); return 2; }
    }
    if ((flip < 0 || !order_given) && n != 4) {
        die_msg("wrap: the automatic flip/order needs 4 frames; give --flip and --order");
        return 2;
    }
    nef_meta tm;
    if (nef_read_meta(tmpl, &tm, err, sizeof err)) { die_msg("template: %s", err); return 1; }
    if (tm.compression != NEF_PACKED14) { die_msg("template must be a packed 14-bit NEF"); return 1; }
    if (!tm.iso_offset || !tm.black_offset || !tm.wb_offset) {
        die_msg("template lacks the ISO, black level or WB field");
        return 1;
    }

    for (unsigned k = 0; k < n; ++k) {
        char p[1200];
        const char *one = p;
        snprintf(p, sizeof p, "%s/%s_%02u.NEF", outdir, name, k);
        if (check_outputs(&one, 1, (const char *const *)paths, n) || check_outputs(&one, 1, &tmpl, 1)) return 2;
    }

    static wrap_src src[PS_MAX_FRAMES];
    int rc = 1;
    uint16_t *canvas = 0;
    safe_out tsv_out = {0, 0, 0};
    FILE *tsv = 0;
    double dx[PS_MAX_FRAMES] = {0}, dy[PS_MAX_FRAMES] = {0}, score[PS_MAX_FRAMES] = {0};
    for (unsigned i = 0; i < n; ++i) {
        if (wrap_load(paths[i], shots[i], &src[i], err, sizeof err)) { die_msg("%s", err); goto out; }
        if (i && (src[i].width != src[0].width || src[i].height != src[0].height)) {
            die_msg("%s: frame size differs from the first frame", paths[i]);
            goto out;
        }
        if (!g_quiet)
            fprintf(stderr, "wrap: %s shot %u/%u: %s %s, %ux%u, ISO %u, black %u %u %u %u, white %u\n", paths[i],
                    shots[i], src[i].shots, src[i].make, src[i].model, src[i].width, src[i].height, src[i].iso,
                    src[i].black[0], src[i].black[1], src[i].black[2], src[i].black[3], src[i].white);
    }
    /* Shifts of every frame against frame 0, source orientation. */
    for (unsigned i = 1; i < n; ++i)
        if (wrap_measure(&src[0], &src[i], (int)search, &dx[i], &dy[i], &score[i])) {
            die_msg("shift measurement failed");
            goto out;
        }
    unsigned auto_order[4];
    int auto_flip = 0;
    double fit = n == 4 ? wrap_pick_order(dx, dy, 4, &auto_flip, auto_order) : -1;
    if (flip < 0) flip = auto_flip;
    if (!order_given)
        for (unsigned k = 0; k < n; ++k) order[k] = n == 4 ? auto_order[k] : k;
    if (!g_quiet) {
        for (unsigned i = 0; i < n; ++i)
            fprintf(stderr, "wrap: source frame %u: shift (%+.3f, %+.3f) px vs frame 0, SSD ratio %.3f\n", i, dx[i],
                    dy[i], score[i]);
        if (n == 4)
            fprintf(stderr, "wrap: best match to the Z 7II pattern: flip %s, order %u,%u,%u,%u, rms %.3f px\n",
                    flip_names[auto_flip], auto_order[0], auto_order[1], auto_order[2], auto_order[3], fit);
        fprintf(stderr, "wrap: writing with flip %s, order", flip_names[flip]);
        for (unsigned k = 0; k < n; ++k) fprintf(stderr, "%c%u", k ? ',' : ' ', order[k]);
        fprintf(stderr, ", pad %s\n", pad == WRAP_PAD_BLACK ? "black" : "mirror");
    }

    if (ensure_dir(outdir)) { die_msg("cannot create %s", outdir); goto out; }
    canvas = xmalloc((size_t)NEF_Z7II_RAW_WIDTH * NEF_Z7II_RAW_HEIGHT * sizeof(uint16_t));
    char tpath[1200];
    snprintf(tpath, sizeof tpath, "%s/wrap.tsv", outdir);
    if (!safe_out_open(&tsv_out, tpath, "w")) tsv = tsv_out.f;
    if (!canvas || !tsv) { die_msg("cannot write %s", tpath); goto out; }
    fprintf(tsv, "frame\tfile\tsource\tshot\tmake\tmodel\tiso\tblack_r\tblack_g1\tblack_g2\tblack_b\tsource_white"
                 "\tgain\twb_r\twb_b\tflip\tpad\tshift_dx_px\tshift_dy_px\tssd_ratio\tpattern_rms_px\n");
    for (unsigned k = 0; k < n; ++k) {
        const wrap_src *s = &src[order[k]];
        uint16_t black[4];
        uint32_t gain_q16;
        wrap_canvas(s, flip, pad, level_scale, canvas, black, &gain_q16);
        nef_wrap_meta wm;
        memset(&wm, 0, sizeof wm);
        wm.iso = iso_override ? iso_override : s->iso;
        memcpy(wm.black, black, sizeof black);
        wm.wb_r_512 = (uint32_t)(s->wb[0] * 512.0 + 0.5);
        wm.wb_b_512 = (uint32_t)(s->wb[3] * 512.0 + 0.5);
        const char *base = strrchr(paths[order[k]], '/');
        base = base ? base + 1 : paths[order[k]];
        snprintf(wm.artist, sizeof wm.artist, "wrap %s s%u g%.4f", base, shots[order[k]], gain_q16 / 65536.0);
        /* Recorded position = the Z 7II nominal of this slot (1/16 px, camera convention). */
        int32_t ndx, ndy;
        nominal_shift(k, n, &ndx, &ndy);
        char out[1200], fname[256];
        snprintf(fname, sizeof fname, "%s_%02u.NEF", name, k);
        snprintf(out, sizeof out, "%s/%s", outdir, fname);
        if (nef_write_wrapped(tmpl, out, canvas, ndx / 16, ndy / 16, &wm, err, sizeof err)) {
            die_msg("%s", err);
            goto out;
        }
        /* Shift of this output frame against output frame 0, in output orientation. */
        double ex = dx[order[k]] - dx[order[0]], ey = dy[order[k]] - dy[order[0]];
        if (flip & WRAP_FLIP_H) ex = -ex;
        if (flip & WRAP_FLIP_V) ey = -ey;
        fprintf(tsv, "%u\t%s\t%s\t%u\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%.5f\t%.4f\t%.4f\t%s\t%s\t%.3f\t%.3f\t%.3f\t%.3f\n", k,
                fname, base, shots[order[k]], s->make, s->model, wm.iso, black[0], black[1], black[2], black[3],
                s->white, gain_q16 / 65536.0, s->wb[0], s->wb[3], flip_names[flip],
                pad == WRAP_PAD_BLACK ? "black" : "mirror", ex, ey, order[k] == order[0] ? 0.0 : score[order[k]], fit);
        if (!g_quiet) fprintf(stderr, "wrap: wrote %s (shift %+.3f, %+.3f px)\n", out, ex, ey);
    }
    rc = 0;
out:
    if (tsv && safe_out_close(&tsv_out, !rc) && !rc) {
        die_msg("cannot write %s/wrap.tsv", outdir);
        rc = 1;
    }
    free(canvas);
    for (unsigned i = 0; i < n; ++i) { wrap_free(&src[i]); free(paths[i]); }
    return rc;
}

/* ------------------------------------------------------------------- synth */

typedef struct synth_opts {
    synth_params sp;
    int small, full;
    unsigned scale;
    int motion_cm;          /* --motion-compensation, -1 = mode default */
    int local_motion;       /* --local-motion */
    unsigned grid_step;     /* --grid-step, 0 = 128 for small bursts, mode default for full */
} synth_opts;

/* Parse options shared by synth/eval/bench. Returns 1 if consumed, 0 if unknown. */
static int parse_synth_opt(args *a, synth_opts *so)
{
    const char *o = a->argv[a->i];
    if (!strcmp(o, "--frames")) so->sp.frames = next_uint(a, o);
    else if (!strcmp(o, "--scene")) {
        const char *v = next_value(a, o);
        if (!strcmp(v, "chart")) so->sp.scene = SYNTH_CHART;
        else if (!strcmp(v, "image")) so->sp.scene = SYNTH_IMAGE;
        else { die_msg("--scene chart|image"); exit(2); }
    } else if (!strcmp(o, "--image")) so->sp.image_path = next_value(a, o);
    else if (!strcmp(o, "--pattern")) {
        const char *v = next_value(a, o);
        if (!strcmp(v, "pixelshift")) so->sp.pattern = SYNTH_PIXELSHIFT;
        else if (!strcmp(v, "handheld")) so->sp.pattern = SYNTH_HANDHELD;
        else { die_msg("--pattern pixelshift|handheld"); exit(2); }
    } else if (!strcmp(o, "--iso")) so->sp.iso = next_uint(a, o);
    else if (!strcmp(o, "--motion")) so->sp.motion = 1;
    else if (!strcmp(o, "--jitter")) so->sp.jitter_px = next_double(a, o);
    else if (!strcmp(o, "--exposure")) {
        so->sp.exposure = next_double(a, o);
        if (!(so->sp.exposure > 0 && so->sp.exposure <= 1024.0)) { die_msg("--exposure 0..1024"); exit(2); }
    }
    else if (!strcmp(o, "--gain-jitter")) {
        so->sp.gain_jitter = next_double(a, o);
        if (!(so->sp.gain_jitter >= 0 && so->sp.gain_jitter <= 0.5)) { die_msg("--gain-jitter 0..0.5"); exit(2); }
    } else if (!strcmp(o, "--gain-jitter-colour")) {
        so->sp.gain_jitter_colour = next_double(a, o);
        if (!(so->sp.gain_jitter_colour >= 0 && so->sp.gain_jitter_colour <= 0.5)) {
            die_msg("--gain-jitter-colour 0..0.5");
            exit(2);
        }
    } else if (!strcmp(o, "--offset-jitter")) {
        so->sp.offset_jitter_dn = next_double(a, o);
        if (!(so->sp.offset_jitter_dn >= 0 && so->sp.offset_jitter_dn <= 1000.0)) {
            die_msg("--offset-jitter 0..1000");
            exit(2);
        }
    }
    else if (!strcmp(o, "--handheld-px")) so->sp.handheld_px = next_double(a, o);
    else if (!strcmp(o, "--seed")) so->sp.seed = next_uint(a, o);
    else if (!strcmp(o, "--small")) { so->small = 1; so->full = 0; }
    else if (!strcmp(o, "--full")) { so->full = 1; so->small = 0; }
    else if (!strcmp(o, "--scale")) {
        so->scale = next_uint(a, o);
        if (so->scale != 1 && so->scale != 2) { die_msg("--scale must be 1 or 2"); exit(2); }
    } else if (!strcmp(o, "--grid-step")) {
        so->grid_step = next_uint(a, o);
        if (so->grid_step < 32 || so->grid_step > 4096) { die_msg("--grid-step 32..4096"); exit(2); }
    } else if (!strcmp(o, "--motion-compensation")) {
        so->motion_cm = parse_motion(next_value(a, o));
        if (so->motion_cm < 0) { die_msg("--motion-compensation auto|on|off"); exit(2); }
    } else if (!strcmp(o, "--local-motion")) so->local_motion = 1;
    else return 0;
    return 1;
}

static int check_frames(unsigned n)
{
    if (n != 4 && n != 8 && n != 16 && n != 32) {
        die_msg("--frames must be 4, 8, 16 or 32");
        return -1;
    }
    return 0;
}

/* Small geometry: 1024 x 704 active inside a 1056 x 736 raw frame (other tests use it). */
static void synth_geometry(synth_opts *so)
{
    if (so->full) {
        so->sp.raw_width = 8288;
        so->sp.raw_height = 5520;
        so->sp.left = 16;
        so->sp.top = 8;
        so->sp.width = 8256;
        so->sp.height = 5504;
    } else {
        so->sp.raw_width = 1056;
        so->sp.raw_height = 736;
        so->sp.left = 16;
        so->sp.top = 16;
        so->sp.width = 1024;
        so->sp.height = 704;
    }
}

static int write_truth_json(const char *path, const burst *b, const synth_params *sp,
                            char names[][32])
{
    safe_out so;
    if (safe_out_open(&so, path, "w")) return -1;
    FILE *f = so.f;
    fprintf(f, "{\n  \"generator\": \"z7ii-pixelshift synth\",\n  \"convention\": \"d = position in frame n "
               "of the scene point seen at reference raw q, minus q (raw px); frame 0 is the reference\",\n");
    fprintf(f, "  \"frames\": %u, \"scene\": \"%s\", \"pattern\": \"%s\", \"iso\": %u, \"motion\": %d, "
               "\"jitter_px\": %g, \"handheld_px\": %g, \"psf_sigma_px\": %g, \"seed\": %u, \"exposure\": %g,\n",
            b->frames, sp->scene == SYNTH_IMAGE ? "image" : "chart",
            sp->pattern == SYNTH_HANDHELD ? "handheld" : "pixelshift", sp->iso, sp->motion, sp->jitter_px,
            sp->handheld_px, sp->psf_sigma_px, sp->seed, sp->exposure > 0 ? sp->exposure : 1.0);
    fprintf(f, "  \"geometry\": {\"raw_width\": %u, \"raw_height\": %u, \"left\": %u, \"top\": %u, "
               "\"width\": %u, \"height\": %u},\n",
            b->info[0].raw_width, b->info[0].raw_height, b->info[0].left, b->info[0].top, b->info[0].width,
            b->info[0].height);
    fprintf(f, "  \"gain_jitter\": %g, \"gain_jitter_colour\": %g, \"offset_jitter_dn\": %g,\n", sp->gain_jitter,
            sp->gain_jitter_colour, sp->offset_jitter_dn);
    double pg[PS_MAX_FRAMES][3], po[PS_MAX_FRAMES];
    for (unsigned n = 0; n < b->frames && n < PS_MAX_FRAMES; ++n) synth_frame_photometry(sp, n, pg[n], &po[n]);
    fprintf(f, "  \"displacements\": [\n");
    for (unsigned n = 0; n < b->frames; ++n)
        fprintf(f, "    {\"frame\": %u, \"file\": \"%s\", \"true_dx\": %.6f, \"true_dy\": %.6f, "
                   "\"nominal_dx\": %.4f, \"nominal_dy\": %.4f, \"recorded_valid\": %d, \"recorded_dx\": %.4f, "
                   "\"recorded_dy\": %.4f, \"gain\": [%.6f, %.6f, %.6f], \"offset_dn\": %.3f}%s\n",
                n, names[n], b->truth_dx_q8[n] / 256.0, b->truth_dy_q8[n] / 256.0, b->nominal_dx_q8[n] / 256.0,
                b->nominal_dy_q8[n] / 256.0, b->info[n].recorded_valid, b->info[n].recorded_dx_q8 / 256.0,
                b->info[n].recorded_dy_q8 / 256.0, pg[n][0], pg[n][1], pg[n][2], po[n], n + 1 < b->frames ? "," : "");
    fprintf(f, "  ]\n}\n");
    return safe_out_close(&so, 1);
}

static int32_t q8_to_q4(int32_t v)
{
    return v >= 0 ? (v + 8) >> 4 : -((-v + 8) >> 4);
}

/* The names write_burst_nefs will use must not be the template or the scene image. */
static int check_burst_names(const char *dir, const char *prefix, unsigned frames, const char *tmpl,
                             const synth_params *sp)
{
    const char *const in[] = {tmpl, sp->scene == SYNTH_IMAGE ? sp->image_path : 0};
    for (unsigned n = 0; n < frames; ++n) {
        char p[1200];
        const char *one = p;
        snprintf(p, sizeof p, "%s/%s_%02u.NEF", dir, prefix, n);
        if (check_outputs(&one, 1, in, 2)) return -1;
    }
    return 0;
}

/* Write a memory burst as NEFs from the template, with the burst's ISO, black level and white
 * balance. names receives the file names. *written counts the files that are complete. */
static int write_burst_nefs(const burst *b, const char *dir, const char *tmpl, const char *prefix,
                            char names[][32], unsigned *written)
{
    *written = 0;
    for (unsigned n = 0; n < b->frames; ++n) {
        snprintf(names[n], 32, "%s_%02u.NEF", prefix, n);
        char path[1200], err[512];
        snprintf(path, sizeof path, "%s/%s", dir, names[n]);
        const ps_frame_info *in = &b->info[n];
        nef_wrap_meta wm;
        memset(&wm, 0, sizeof wm);
        wm.iso = in->iso;
        for (int c = 0; c < 4; ++c) wm.black[c] = (uint16_t)in->black[c];
        wm.wb_r_512 = (in->wb_q10[0] * 512u + in->wb_q10[1] / 2) / in->wb_q10[1];
        wm.wb_b_512 = (in->wb_q10[3] * 512u + in->wb_q10[1] / 2) / in->wb_q10[1];
        /* Always write a position (the template has its own valid one: inheriting it would
         * make every frame's recorded delta 0). Handheld frames record 0. */
        int32_t px = b->info[n].recorded_valid ? q8_to_q4(b->info[n].recorded_dx_q8) : 0;
        int32_t py = b->info[n].recorded_valid ? q8_to_q4(b->info[n].recorded_dy_q8) : 0;
        if (nef_write_wrapped(tmpl, path, b->memory[n], px, py, &wm, err, sizeof err)) {
            die_msg("%s", err);
            return -1;
        }
        ++*written;
        if (!g_quiet) fprintf(stderr, "  wrote %s\n", path);
    }
    return 0;
}

static int check_disk(const char *dir, unsigned frames)
{
    uint64_t need = (uint64_t)frames * 90u * 1000000u + 500u * 1000000u;
    uint64_t fr = free_disk_bytes(dir);
    fprintf(stderr, "synth: writing %u NEFs of about 85 MB each (%.0f MB); %.0f MB free\n", frames,
            frames * 85.0, fr / 1e6);
    if (fr < need) {
        die_msg("refusing: need at least %.0f MB free (frames*90 MB + 500 MB)", need / 1e6);
        return -1;
    }
    return 0;
}

static int cmd_synth(int argc, char **argv)
{
    args a = {argc, argv, 1};
    synth_opts so;
    memset(&so, 0, sizeof so);
    so.motion_cm = -1;
    synth_default(&so.sp);
    so.sp.frames = 0;
    so.full = 1;
    const char *outdir = 0, *tmpl = DEFAULT_TEMPLATE;
    for (; a.i < argc; ++a.i) {
        const char *o = argv[a.i];
        if (!strcmp(o, "--output")) outdir = next_value(&a, o);
        else if (!strcmp(o, "--template")) tmpl = next_value(&a, o);
        else if (!strcmp(o, "--quiet")) g_quiet = 1;
        else if (!strcmp(o, "--small") || !strcmp(o, "--scale")) {
            die_msg("synth always writes full-size NEFs (use eval for small in-memory bursts)");
            return 2;
        } else if (!parse_synth_opt(&a, &so)) { die_msg("synth: unknown option %s", o); return 2; }
    }
    if (!outdir || !so.sp.frames) { die_msg("synth: --output DIR and --frames N required"); return 2; }
    if (check_frames(so.sp.frames)) return 2;
    if (so.sp.scene == SYNTH_IMAGE && !so.sp.image_path) so.sp.image_path = tmpl;

    char err[512];
    nef_meta tm;
    if (nef_read_meta(tmpl, &tm, err, sizeof err)) { die_msg("template: %s", err); return 1; }
    if (tm.compression != NEF_PACKED14) { die_msg("template must be a packed 14-bit NEF"); return 1; }
    so.sp.raw_width = tm.info.raw_width;
    so.sp.raw_height = tm.info.raw_height;
    so.sp.left = tm.info.left;
    so.sp.top = tm.info.top;
    so.sp.width = tm.info.width;
    so.sp.height = tm.info.height;
    if (ensure_dir(outdir)) { die_msg("cannot create %s", outdir); return 1; }
    if (check_disk(outdir, so.sp.frames)) return 1;
    if (check_burst_names(outdir, "SYN", so.sp.frames, tmpl, &so.sp)) return 2;

    burst b;
    memset(&b, 0, sizeof b);
    double t0 = now_s();
    if (!g_quiet) fprintf(stderr, "synth: rendering %u frames at %ux%u (this takes a while)\n", so.sp.frames,
                          so.sp.raw_width, so.sp.raw_height);
    if (synth_generate(&so.sp, 1, &b, 0, err, sizeof err)) { die_msg("%s", err); return 1; }
    if (!g_quiet) fprintf(stderr, "synth: rendered in %.1f s\n", now_s() - t0);
    char names[PS_MAX_FRAMES][32];
    unsigned written;
    int rc = write_burst_nefs(&b, outdir, tmpl, "SYN", names, &written);
    if (!rc) {
        char path[1200];
        snprintf(path, sizeof path, "%s/truth.json", outdir);
        rc = write_truth_json(path, &b, &so.sp, names);
        if (rc) die_msg("cannot write %s", path);
        else if (!g_quiet) fprintf(stderr, "  wrote %s\n", path);
    }
    burst_free(&b);
    return rc ? 1 : 0;
}

/* -------------------------------------------------------------------- eval */

typedef struct eval_row {
    int alg;
    int skipped;
    char note[96];
    int rc;
    quality_report q;
    double mtf50;
    double psnr_bl;               /* PSNR vs the band-limited truth (all channels), -1 = n/a */
    double align_rms, align_max, grid_rms, grid_max;
    double time_s, mps;
    unsigned valid_frames;
    double noise_alpha, noise_beta;
    double mask_mean;             /* mean of the coverage mask (0..255) inside the border, -1 = n/a */
} eval_row;

static int cmd_eval(int argc, char **argv)
{
    args a = {argc, argv, 1};
    synth_opts so;
    memset(&so, 0, sizeof so);
    so.motion_cm = -1;
    synth_default(&so.sp);
    so.sp.iso = 100;
    so.small = 1;
    const char *json = 0, *csv = 0, *outdir = 0;
    int want[ALG_COUNT];
    parse_alg_list("fast,adaptive,handheld,reference,legacy", want);
    struct { int alg; double db, rms, mtf; } req[8];
    unsigned nreq = 0;
    int verbose = 0;
    for (; a.i < argc; ++a.i) {
        const char *o = argv[a.i];
        if (!strcmp(o, "--verbose")) verbose = 1;
        else if (!strcmp(o, "--json")) json = next_value(&a, o);
        else if (!strcmp(o, "--csv")) csv = next_value(&a, o);
        else if (!strcmp(o, "--outdir")) outdir = next_value(&a, o);
        else if (!strcmp(o, "--quiet")) g_quiet = 1;
        else if (!strcmp(o, "--algorithms")) {
            if (parse_alg_list(next_value(&a, o), want)) { die_msg("bad --algorithms"); return 2; }
        } else if (!strcmp(o, "--require")) {
            const char *v = next_value(&a, o);
            char name[32];
            double db;
            double rms = -1, mtf = -1;
            if (nreq == 8 || sscanf(v, "%31[a-z]:%lf:%lf:%lf", name, &db, &rms, &mtf) < 2 ||
                parse_alg(name) < 0) {
                die_msg("--require ALG:DB[:RMS[:MTF]]");
                return 2;
            }
            req[nreq].alg = parse_alg(name);
            req[nreq].db = db;
            req[nreq].rms = rms;
            req[nreq].mtf = mtf;
            ++nreq;
        } else if (!parse_synth_opt(&a, &so)) { die_msg("eval: unknown option %s", o); return 2; }
    }
    if (check_frames(so.sp.frames)) return 2;
    if (so.sp.scene == SYNTH_IMAGE && !so.sp.image_path) so.sp.image_path = DEFAULT_TEMPLATE;
    const char *const outs[] = {json, csv};
    if (check_outputs(outs, 2, &so.sp.image_path, 1)) return 2;
    synth_geometry(&so);
    if (so.sp.scene == SYNTH_IMAGE && !so.full) {
        /* image scenes keep the generator's own native size (2 binned px per raw px) */
        so.sp.raw_width = so.sp.raw_height = so.sp.width = so.sp.height = 0;
    }
    unsigned scale = so.scale ? so.scale : (so.sp.frames >= 16 ? 2u : 1u);
    if (outdir && ensure_dir(outdir)) { die_msg("cannot create %s", outdir); return 1; }
    /* second truth, band-limited by a 0.30 output px Gaussian (the auto detail kernel at
     * scale 1; 0.15 raw px at scale 2): the point-sampled chart truth keeps aliased energy
     * above the output Nyquist limit that no reconstruction on that grid can reproduce
     * (RESULTS.md, gap G3). Reported as PSNR-BL next to the point-sampled PSNR. */
    so.sp.truth_bl_sigma_out = 0.30;

    burst b;
    synth_truth truth;
    memset(&b, 0, sizeof b);
    memset(&truth, 0, sizeof truth);
    char err[512];
    double t0 = now_s();
    if (synth_generate(&so.sp, scale, &b, &truth, err, sizeof err)) { die_msg("%s", err); return 1; }
    const ps_frame_info *in = &b.info[0];
    if (!g_quiet)
        fprintf(stderr, "eval: synthetic %s burst, %u frames, %s, ISO %u%s, active %ux%u, scale %u (%.1f s)\n",
                so.sp.scene == SYNTH_IMAGE ? "image" : "chart", b.frames,
                so.sp.pattern == SYNTH_HANDHELD ? "handheld" : "pixel shift", so.sp.iso,
                so.sp.motion ? ", motion" : "", in->width, in->height, scale, now_s() - t0);

    double wb[3] = {(double)in->wb_q10[0] / in->wb_q10[1], 1.0, (double)in->wb_q10[3] / in->wb_q10[1]};
    const uint32_t ow = truth.width, oh = truth.height, border = 16 * scale;
    /* slanted B/W edge: chart cell (column 1, row 0) */
    double cw = in->width / 4.0, ch = in->height / 3.0;
    /* ROI around the cell centre, at most 128 x 176 raw px (same as the small chart) */
    double rw_raw = fmin(0.5 * cw, 128.0), rh_raw = fmin(0.7 * ch, 176.0);
    uint32_t mx0 = (uint32_t)((1.5 * cw - 0.5 * rw_raw) * scale), my0 = (uint32_t)((0.5 * ch - 0.5 * rh_raw) * scale);
    uint32_t mrw = (uint32_t)(rw_raw * scale), mrh = (uint32_t)(rh_raw * scale);
    int chart = so.sp.scene == SYNTH_CHART;
    double mtf_truth = chart ? mtf50_slanted_edge(truth.rgb, ow, oh, mx0, my0, mrw, mrh) : -1;
    const uint8_t *qmask = so.sp.motion ? truth.motion_mask : 0;

    int write_failed = 0;
    if (outdir) {
        char p[1200];
        snprintf(p, sizeof p, "%s/truth.ppm", outdir);
        if (write_preview_ppm(p, truth.rgb, ow, oh, wb)) { die_msg("cannot write %s", p); write_failed = 1; }
        if (qmask) {
            snprintf(p, sizeof p, "%s/truth_motion_mask.pgm", outdir);
            if (write_pgm8(p, truth.motion_mask, ow, oh)) { die_msg("cannot write %s", p); write_failed = 1; }
        }
    }

    signal(SIGINT, on_sigint);
    eval_row rows[ALG_COUNT];
    unsigned nrows = 0;
    static const int order[ALG_COUNT] = {ALG_LEGACY, ALG_FAST, ALG_ADAPTIVE, ALG_HANDHELD, ALG_REFERENCE};
    for (int oi = 0; oi < ALG_COUNT; ++oi) {
        int alg = order[oi];
        if (!want[alg]) continue;
        eval_row *er = &rows[nrows++];
        memset(er, 0, sizeof *er);
        er->alg = alg;
        er->mask_mean = -1;
        er->mtf50 = er->psnr_bl = er->align_rms = er->align_max = er->grid_rms = er->grid_max = -1;
        char why[128];
        if (!alg_supported(alg, &b, why, sizeof why)) {
            er->skipped = 1;
            snprintf(er->note, sizeof er->note, "skipped: %s", why);
            continue;
        }
        if (effective_scale(alg, b.frames, scale) != scale) {
            er->skipped = 1;
            snprintf(er->note, sizeof er->note, "skipped: legacy scale %u != %u",
                     effective_scale(alg, b.frames, scale), scale);
            continue;
        }
        run_cfg cfg = {alg, scale, PS_MOTION_AUTO, 0, 0, 0, 0, 0};
        if (alg <= ALG_HANDHELD) {
            ps_params dp;
            ps_params_default(&dp, (enum ps_algorithm)alg, scale);
            cfg.motion = dp.motion;
        } else if (alg == ALG_REFERENCE) cfg.motion = PS_MOTION_ON;
        if (so.motion_cm >= 0) cfg.motion = so.motion_cm;
        cfg.grid_step = so.grid_step;
        cfg.local_motion = so.local_motion;
        /* A small burst has 1/8 of the width: keep a comparable node count (the align tests
         * use 128 at this size; 512 leaves 2 x 1 nodes, which moving objects dominate). */
        if (!cfg.grid_step && !is_z7ii_geometry(&b.info[0])) cfg.grid_step = 128;
        char ppm[1200];
        if (outdir) snprintf(ppm, sizeof ppm, "%s/%s.ppm", outdir, alg_names[alg]);
        merge_out mo = {0, 0, 0, outdir ? ppm : 0, 1};
        merge_report rep;
        er->rc = merge_to_outputs(&b, &cfg, &mo, &rep);
        write_failed |= rep.extra_failed;
        if (er->rc != PS_OK) {
            snprintf(er->note, sizeof er->note, "failed: %s", status_name(er->rc));
            free(rep.full);
            free(rep.mask);
            continue;
        }
        quality_compare(rep.full, truth.rgb, qmask, ow, oh, border, wb, &er->q);
        if (truth.rgb_bl) {
            quality_report qb;
            quality_compare(rep.full, truth.rgb_bl, 0, ow, oh, border, wb, &qb);
            er->psnr_bl = qb.psnr_db;
        }
        if (chart) er->mtf50 = mtf50_slanted_edge(rep.full, ow, oh, mx0, my0, mrw, mrh);
        if (verbose)
            for (unsigned f = 1; f < b.frames; ++f)
            {
                double tg[3], toff;
                synth_frame_photometry(&so.sp, f, tg, &toff);
                fprintf(stderr, "  %s frame %2u: measured (%+.3f, %+.3f) truth (%+.3f, %+.3f) gain %.4f %.4f %.4f "
                                "truth %.4f %.4f %.4f%s\n",
                        alg_names[alg], f, rep.run.meas_dx[f] / 256.0, rep.run.meas_dy[f] / 256.0,
                        b.truth_dx_q8[f] / 256.0, b.truth_dy_q8[f] / 256.0, rep.run.gain[f][0], rep.run.gain[f][1],
                        rep.run.gain[f][2], 1.0 / tg[0], 1.0 / tg[1], 1.0 / tg[2], rep.run.meas_ok[f] ? "" : " (excluded)");
            }
        er->align_rms = rep.run.align_rms_px;
        er->align_max = rep.run.align_max_px;
        er->grid_rms = rep.run.grid_rms_px;
        er->grid_max = rep.run.grid_max_px;
        er->time_s = rep.run.wall_s;
        er->mps = rep.run.wall_s > 0 ? (double)ow * oh / 1e6 / rep.run.wall_s : 0;
        er->valid_frames = rep.run.valid_frames;
        er->noise_alpha = rep.run.noise_alpha;
        er->noise_beta = rep.run.noise_beta;
        if (rep.mask && ow > 2 * border && oh > 2 * border) {
            double ms = 0;
            for (uint32_t y = border; y < oh - border; ++y)
                for (uint32_t x = border; x < ow - border; ++x) ms += rep.mask[(size_t)y * ow + x];
            er->mask_mean = ms / ((double)(ow - 2 * border) * (oh - 2 * border));
        }
        if (outdir && rep.mask) {
            char p[1200];
            snprintf(p, sizeof p, "%s/%s_mask.pgm", outdir, alg_names[alg]);
            if (write_pgm8(p, rep.mask, ow, oh)) { die_msg("cannot write %s", p); write_failed = 1; }
        }
        free(rep.full);
        free(rep.mask);
        if (g_cancel) break;
    }

    /* table */
    printf("\n%u frames, %s, %s, ISO %u%s, output %ux%u (scale %u), border %u px", b.frames,
           chart ? "chart" : "image", so.sp.pattern == SYNTH_HANDHELD ? "handheld" : "pixel shift", so.sp.iso,
           so.sp.motion ? ", motion" : "", ow, oh, scale, border);
    if (chart) printf(", truth MTF50 %.3f c/px", mtf_truth);
    printf("\n");
    printf("%-10s %7s %7s %7s %8s %7s %7s %7s %7s %6s %8s %8s %8s %7s %6s %5s %6s\n", "algorithm", "PSNR",
           "PSNR-BL", "PSNR-Y", "SSIM-Y", "falseC", "PSNRst", "PSNRmo", "ghost", "MTF50", "alignRMS", "alignMax",
           "gridRMS", "time_s", "MP/s", "used", "cover");
    for (unsigned i = 0; i < nrows; ++i) {
        const eval_row *r = &rows[i];
        if (r->skipped || r->rc != PS_OK) {
            printf("%-10s %s\n", alg_names[r->alg], r->note);
            continue;
        }
        printf("%-10s %7.2f %7.2f %7.2f %8.5f %7.4f %7.2f %7.2f %7.4f %6.3f %8.4f %8.4f ", alg_names[r->alg],
               r->q.psnr_db, r->psnr_bl, r->q.psnr_luma_db, r->q.ssim_luma, r->q.false_color, r->q.psnr_static_db,
               r->q.psnr_motion_db, r->q.ghosting, r->mtf50, r->align_rms, r->align_max);
        if (r->grid_rms >= 0) printf("%8.4f ", r->grid_rms);
        else printf("%8s ", "-");
        printf("%7.2f %6.2f %2u/%-2u ", r->time_s, r->mps, r->valid_frames, b.frames);
        if (r->mask_mean >= 0) printf("%6.1f\n", r->mask_mean);
        else printf("%6s\n", "-");
    }
    printf("PSNR-BL: against the truth band-limited by a 0.30 output px Gaussian (whole image).\n"
           "PSNRst/PSNRmo: outside/inside the motion mask (nan without --motion); alignment errors in raw px\n"
           "(alignRMS/Max at the image centre vs truth; gridRMS: core field over a 9x9 grid).\n");

    if (json) {
        safe_out out;
        if (safe_out_open(&out, json, "w")) { die_msg("cannot write %s", json); write_failed = 1; }
        else {
            FILE *f = out.f;
            fprintf(f, "{\n  \"frames\": %u, \"scene\": \"%s\", \"pattern\": \"%s\", \"iso\": %u, \"motion\": %d, "
                       "\"scale\": %u, \"out_width\": %u, \"out_height\": %u, \"truth_mtf50\": ",
                    b.frames, chart ? "chart" : "image", so.sp.pattern == SYNTH_HANDHELD ? "handheld" : "pixelshift",
                    so.sp.iso, so.sp.motion, scale, ow, oh);
            jnum(f, mtf_truth);
            fprintf(f, ",\n  \"results\": [\n");
            for (unsigned i = 0; i < nrows; ++i) {
                const eval_row *r = &rows[i];
                fprintf(f, "    {\"algorithm\": \"%s\", \"status\": \"%s\"", alg_names[r->alg],
                        r->skipped ? r->note : status_name(r->rc));
                if (!r->skipped && r->rc == PS_OK) {
                    const double v[] = {r->q.psnr_db, r->q.psnr_luma_db, r->q.ssim_luma, r->q.false_color,
                                        r->q.psnr_static_db, r->q.psnr_motion_db, r->q.ghosting, r->mtf50,
                                        r->align_rms, r->align_max, r->grid_rms, r->grid_max, r->time_s,
                                        r->mps, r->noise_alpha, r->noise_beta, r->psnr_bl, r->mask_mean};
                    const char *k[] = {"psnr_db", "psnr_luma_db", "ssim_luma", "false_color", "psnr_static_db",
                                       "psnr_motion_db", "ghosting", "mtf50", "align_rms_px", "align_max_px",
                                       "grid_rms_px", "grid_max_px", "time_s", "mp_per_s", "noise_alpha",
                                       "noise_beta", "psnr_bl_db", "mask_mean"};
                    for (unsigned j = 0; j < sizeof v / sizeof v[0]; ++j) {
                        fprintf(f, ", \"%s\": ", k[j]);
                        jnum(f, (v[j] < 0 && j >= 7) ? NAN : v[j]);
                    }
                    fprintf(f, ", \"frames_used\": %u", r->valid_frames);
                }
                fprintf(f, "}%s\n", i + 1 < nrows ? "," : "");
            }
            fprintf(f, "  ]\n}\n");
            if (safe_out_close(&out, 1)) { die_msg("cannot write %s", json); write_failed = 1; }
        }
    }
    if (csv) {
        safe_out out;
        if (safe_out_open(&out, csv, "w")) { die_msg("cannot write %s", csv); write_failed = 1; }
        else {
            FILE *f = out.f;
            fprintf(f, "algorithm,status,frames,iso,motion,scale,psnr_db,psnr_luma_db,ssim_luma,false_color,"
                       "psnr_static_db,psnr_motion_db,ghosting,mtf50,align_rms_px,align_max_px,grid_rms_px,"
                       "grid_max_px,time_s,mp_per_s,frames_used,psnr_bl_db,mask_mean\n");
            for (unsigned i = 0; i < nrows; ++i) {
                const eval_row *r = &rows[i];
                fprintf(f, "%s,%s,%u,%u,%d,%u", alg_names[r->alg], r->skipped ? "skipped" : status_name(r->rc),
                        b.frames, so.sp.iso, so.sp.motion, scale);
                if (!r->skipped && r->rc == PS_OK)
                    fprintf(f, ",%.4f,%.4f,%.6f,%.6f,%.4f,%.4f,%.6f,%.4f,%.5f,%.5f,%.5f,%.5f,%.4f,%.3f,%u,%.4f,%.2f\n",
                            r->q.psnr_db, r->q.psnr_luma_db, r->q.ssim_luma, r->q.false_color, r->q.psnr_static_db,
                            r->q.psnr_motion_db, r->q.ghosting, r->mtf50, r->align_rms, r->align_max, r->grid_rms,
                            r->grid_max, r->time_s, r->mps, r->valid_frames, r->psnr_bl, r->mask_mean);
                else
                    fprintf(f, ",,,,,,,,,,,,,,,,,\n");
            }
            if (safe_out_close(&out, 1)) { die_msg("cannot write %s", csv); write_failed = 1; }
        }
    }

    int status = write_failed;
    for (unsigned i = 0; i < nrows; ++i)
        if (!rows[i].skipped && rows[i].rc != PS_OK) status = 1;
    for (unsigned k = 0; k < nreq; ++k) {
        int found = 0;
        for (unsigned i = 0; i < nrows; ++i) {
            const eval_row *r = &rows[i];
            if (r->alg != req[k].alg || r->skipped) continue;
            found = 1;
            double v = so.sp.motion ? r->q.psnr_static_db : r->q.psnr_db;
            if (r->rc != PS_OK || !(v >= req[k].db)) {
                die_msg("check failed: %s PSNR %.2f dB < %.2f dB", alg_names[r->alg], v, req[k].db);
                status = 3;
            }
            if (r->rc == PS_OK && r->valid_frames != b.frames) {
                die_msg("check failed: %s used %u of %u frames", alg_names[r->alg], r->valid_frames, b.frames);
                status = 3;
            }
            if (r->rc == PS_OK && req[k].rms >= 0 && !(r->align_rms <= req[k].rms)) {
                die_msg("check failed: %s alignment RMS %.4f px > %.4f px", alg_names[r->alg], r->align_rms,
                        req[k].rms);
                status = 3;
            }
            if (r->rc == PS_OK && req[k].mtf >= 0 && !(r->mtf50 >= req[k].mtf)) {
                die_msg("check failed: %s MTF50 %.3f < %.3f c/px", alg_names[r->alg], r->mtf50, req[k].mtf);
                status = 3;
            }
        }
        if (!found) {
            die_msg("check failed: %s did not run", alg_names[req[k].alg]);
            status = 3;
        }
    }
    synth_truth_free(&truth);
    burst_free(&b);
    return g_cancel ? 130 : status;
}

/* -------------------------------------------------------------------- bench */

static int cmd_bench(int argc, char **argv)
{
    args a = {argc, argv, 1};
    synth_opts so;
    memset(&so, 0, sizeof so);
    so.motion_cm = -1;
    synth_default(&so.sp);
    so.sp.iso = 100;
    so.small = 1;
    const char *json = 0, *csv = 0, *input = 0, *nef_dir = 0, *outdir = 0;
    char *files[PS_MAX_FRAMES + 1];
    unsigned nfiles = 0;
    int stream = 0, keep = 0;
    int want[ALG_COUNT];
    parse_alg_list("fast,adaptive,handheld,reference,legacy", want);
    for (; a.i < argc; ++a.i) {
        const char *o = argv[a.i];
        if (!strcmp(o, "--json")) json = next_value(&a, o);
        else if (!strcmp(o, "--csv")) csv = next_value(&a, o);
        else if (!strcmp(o, "--input")) input = next_value(&a, o);
        else if (!strcmp(o, "--files")) {
            while (a.i + 1 < argc && strncmp(argv[a.i + 1], "--", 2)) {
                if (nfiles == PS_MAX_FRAMES) { die_msg("too many files"); return 2; }
                files[nfiles++] = argv[++a.i];
            }
        } else if (!strcmp(o, "--nef-dir")) nef_dir = next_value(&a, o);
        else if (!strcmp(o, "--output-dir")) outdir = next_value(&a, o);
        else if (!strcmp(o, "--stream")) stream = 1;
        else if (!strcmp(o, "--keep")) keep = 1;
        else if (!strcmp(o, "--quiet")) g_quiet = 1;
        else if (!strcmp(o, "--algorithms")) {
            if (parse_alg_list(next_value(&a, o), want)) { die_msg("bad --algorithms"); return 2; }
        } else if (!parse_synth_opt(&a, &so)) { die_msg("bench: unknown option %s", o); return 2; }
    }
    char err[512];
    burst fb, mb;
    memset(&fb, 0, sizeof fb);
    memset(&mb, 0, sizeof mb);
    int file_based = input || nfiles;
    char created[PS_MAX_FRAMES][32];
    char prefix[24] = "SYN";
    unsigned ncreated = 0;
    int status = 1;
    const char *const outs[] = {json, csv};
    if (!file_based) {
        if (check_frames(so.sp.frames)) return 2;
        synth_geometry(&so);
        if (nef_dir) {
            if (!so.full) { die_msg("--nef-dir needs --full (NEFs have the Z 7II geometry)"); return 2; }
            if (ensure_dir(nef_dir) || check_disk(nef_dir, so.sp.frames)) return 1;
            /* Without --keep the NEFs are deleted at the end: use names of our own, so that a
             * SYN_*.NEF burst already in the directory is neither replaced nor deleted. */
            if (!keep) snprintf(prefix, sizeof prefix, "BENCH%ld", (long)getpid());
            if (check_burst_names(nef_dir, prefix, so.sp.frames, DEFAULT_TEMPLATE, &so.sp)) return 2;
            for (unsigned n = 0; !keep && n < so.sp.frames; ++n) {
                char p[1200];
                snprintf(p, sizeof p, "%s/%s_%02u.NEF", nef_dir, prefix, n);
                safe_out_on_abort(p);
            }
        }
        if (!g_quiet) fprintf(stderr, "bench: generating a synthetic %u-frame burst (%s)\n", so.sp.frames,
                              so.full ? "full size" : "small");
        if (synth_generate(&so.sp, 1, &mb, 0, err, sizeof err)) { die_msg("%s", err); return 1; }
        if (nef_dir) {
            if (write_burst_nefs(&mb, nef_dir, DEFAULT_TEMPLATE, prefix, created, &ncreated)) goto out;
            burst_free(&mb);
            char *paths[PS_MAX_FRAMES];
            static char pbuf[PS_MAX_FRAMES][1200];
            for (unsigned n = 0; n < ncreated; ++n) {
                snprintf(pbuf[n], sizeof pbuf[n], "%s/%s", nef_dir, created[n]);
                paths[n] = pbuf[n];
            }
            if (burst_open_files(&fb, paths, ncreated, err, sizeof err)) { die_msg("%s", err); goto out; }
            file_based = 1;
        }
    } else if (input ? burst_open_dir(&fb, input, err, sizeof err)
                     : burst_open_files(&fb, files, nfiles, err, sizeof err)) {
        die_msg("%s", err);
        return 1;
    }
    if (check_outputs(outs, 2, (const char *const *)fb.paths, fb.frames)) { status = 2; goto out; }

    double nef_read_s = -1, decode_s = 0;
    uint64_t file_bytes = 0;
    const char *mode = "in-memory synthetic frames (read = memcpy, no decode)";
    burst *b = &mb;
    if (file_based && !stream) {
        if (!g_quiet) fprintf(stderr, "bench: reading and decoding %u NEFs\n", fb.frames);
        if (preload_burst(&fb, &mb, &nef_read_s, &decode_s, &file_bytes)) goto out;
        mode = "NEF preload: fread timed (page cache may be warm), then decode (page-cache re-read) timed";
    } else if (file_based) {
        b = &fb;
        mode = "streaming NEF read+decode inside the merge";
    } else {
        nef_read_s = 0;
    }
    if (outdir && ensure_dir(outdir)) { die_msg("cannot create %s", outdir); goto out; }

    signal(SIGINT, on_sigint);
    bench_rec recs[ALG_COUNT];
    unsigned nrec = 0;
    status = 0;
    static const int order[ALG_COUNT] = {ALG_LEGACY, ALG_FAST, ALG_ADAPTIVE, ALG_HANDHELD, ALG_REFERENCE};
    for (int oi = 0; oi < ALG_COUNT && !g_cancel; ++oi) {
        int alg = order[oi];
        if (!want[alg]) continue;
        char why[128];
        if (!alg_supported(alg, b, why, sizeof why)) {
            printf("\nbenchmark %s: skipped (%s)\n", alg_names[alg], why);
            continue;
        }
        unsigned scale = effective_scale(alg, b->frames, so.scale);
        run_cfg cfg = {alg, scale, PS_MOTION_AUTO, 0, 0, 0, 0, 0};
        if (alg <= ALG_HANDHELD) {
            ps_params dp;
            ps_params_default(&dp, (enum ps_algorithm)alg, scale);
            cfg.motion = dp.motion;
        } else if (alg == ALG_REFERENCE) cfg.motion = PS_MOTION_ON;
        if (so.motion_cm >= 0) cfg.motion = so.motion_cm;
        cfg.grid_step = so.grid_step;
        cfg.local_motion = so.local_motion;
        if (!cfg.grid_step && !is_z7ii_geometry(&b->info[0])) cfg.grid_step = 128;
        char dng[1200];
        /* a DNG kept by an earlier --keep run is neither replaced nor deleted without --keep */
        if (outdir && keep) snprintf(dng, sizeof dng, "%s/bench_%s.dng", outdir, alg_names[alg]);
        else if (outdir) snprintf(dng, sizeof dng, "%s/bench_%s.%ld.dng", outdir, alg_names[alg], (long)getpid());
        merge_out mo = {outdir ? dng : 0, 0, 0, 0, 0};
        merge_report rep;
        uint64_t m0 = g_mallocs, rss0 = peak_rss_bytes();
        int rc = merge_to_outputs(b, &cfg, &mo, &rep);
        if (rc != PS_OK) {
            printf("\nbenchmark %s: failed (%s)\n", alg_names[alg], status_name(rc));
            status = 1;
            continue;
        }
        double total = rep.total_s + (nef_read_s > 0 ? nef_read_s : 0) + decode_s;
        uint64_t fbytes = file_bytes ? file_bytes : (b == &fb ? fb.file_bytes_read : 0);
        if (b == &fb) fb.file_bytes_read = 0;
        bench_fill(&recs[nrec], alg_names[alg], &cfg, b, &rep.run, nef_read_s, decode_s, fbytes, rep.dng_s,
                   rep.write_s, outdir ? rep.bytes_written : 0, total, g_mallocs - m0, mode);
        recs[nrec].peak_rss_rise = peak_rss_bytes() - rss0;
        bench_print(&recs[nrec]);
        if (!outdir) printf("     (no --output-dir: %.1f MB of DNG generated but not stored)\n", rep.bytes_written / 1e6);
        ++nrec;
        if (outdir && !keep) remove(dng);
    }
    if (nef_read_s >= 0 && file_based)
        printf("\nnote: nef_read and raw_decompression are shared by all algorithms (done once, counted in "
               "each total).\n");
    if (json && bench_write_json(json, recs, nrec)) { die_msg("cannot write %s", json); status = 1; }
    if (csv && bench_write_csv(csv, recs, nrec)) { die_msg("cannot write %s", csv); status = 1; }
out:
    if (ncreated && !keep) {
        for (unsigned n = 0; n < ncreated; ++n) {
            char p[1200];
            snprintf(p, sizeof p, "%s/%s", nef_dir, created[n]);
            remove(p);
        }
    }
    burst_free(&fb);
    burst_free(&mb);
    return g_cancel ? 130 : status;
}

/* ----------------------------------------------------------------- lenscal */

static int lenscal_is_option(const char *s)
{
    return s[0] == '-' && s[1] == '-';
}

/* Collect file arguments after an option until the next --option. */
static int lenscal_files(args *a, const char **files, int max, int n)
{
    while (a->i + 1 < a->argc && !lenscal_is_option(a->argv[a->i + 1])) {
        if (n >= max) { die_msg("lenscal: too many files"); exit(2); }
        files[n++] = a->argv[++a->i];
    }
    return n;
}

/* Load a raw as colour planes: Z 7II NEFs, or (calibration only) another full-frame body
 * through LibRaw (lenscal_raw.c). */
static int lenscal_load(const char *path, lc_raw *rw, lc_frame *f, int green_full)
{
    char err[512];
    if (lc_raw_load(path, rw, err, sizeof err)) { die_msg("%s", err); return -1; }
    int rc = -1;
    if (lc_frame_from_raw(rw->raw, &rw->info, f, err, sizeof err)) { die_msg("%s: %s", path, err); goto done; }
    if (green_full && lc_frame_add_green(f, rw->raw, &rw->info, err, sizeof err)) {
        die_msg("%s: %s", path, err);
        lc_frame_free(f);
        goto done;
    }
    printf("%s: %s %s (%s, %ux%u), lens '%s', %.1f mm, f/%.1f, black %u, %u clipped samples\n", path, rw->make,
           rw->model, rw->decoder, f->w, f->h, rw->lens_model, rw->focal, rw->fnumber, rw->info.black[1], f->clipped);
    if (!rw->z7ii)
        printf("  note: not a Z 7II; used for calibration only (same optics and normalised frame on any full-frame body)\n");
    rc = 0;
done:
    lc_raw_free(rw);
    return rc;
}

static int cmd_lenscal(int argc, char **argv)
{
    enum { MAXF = 64 };
    args a = {argc, argv, 0};
    const char *model = 0, *maker = "Viltrox", *xml = 0, *points = 0, *dist_nef = 0, *write_points = 0,
               *export_green = 0, *dist_pgm = 0, *mount = "Nikon Z", *comment = 0;
    const char *vig_files[MAXF], *tca_files[MAXF];
    int nvig = 0, ntca = 0, feature = LC_FEATURE_EDGE, poly3 = 0, vig_mode = LC_VIG_FLAT, illum = 0;
    double focal = 0, search = 8, step = 16, smooth_tol = 0.005;
    double distances[8] = {10, 1000};
    uint32_t ndist = 2, frame_w = 8256, frame_h = 5504;
    for (a.i = 1; a.i < a.argc; ++a.i) {
        const char *o = a.argv[a.i];
        if (!strcmp(o, "--model")) model = next_value(&a, o);
        else if (!strcmp(o, "--maker")) maker = next_value(&a, o);
        else if (!strcmp(o, "--mount")) mount = next_value(&a, o);
        else if (!strcmp(o, "--comment")) comment = next_value(&a, o);
        else if (!strcmp(o, "--focal")) focal = next_double(&a, o);
        else if (!strcmp(o, "--xml")) xml = next_value(&a, o);
        else if (!strcmp(o, "--vignetting")) nvig = lenscal_files(&a, vig_files, MAXF, nvig);
        else if (!strcmp(o, "--vignetting-mode")) {
            const char *v = next_value(&a, o);
            if (!strcmp(v, "flat")) vig_mode = LC_VIG_FLAT;
            else if (!strcmp(v, "smooth")) vig_mode = LC_VIG_SMOOTH;
            else { die_msg("--vignetting-mode: flat or smooth"); return 2; }
        }
        else if (!strcmp(o, "--smooth-tol")) smooth_tol = next_double(&a, o);
        else if (!strcmp(o, "--illumination")) {
            const char *v = next_value(&a, o);
            if (!strcmp(v, "linear")) illum = 1;
            else if (!strcmp(v, "quadratic")) illum = 2;
            else { die_msg("--illumination: linear or quadratic"); return 2; }
        }
        else if (!strcmp(o, "--tca")) ntca = lenscal_files(&a, tca_files, MAXF, ntca);
        else if (!strcmp(o, "--tca-model")) {
            const char *v = next_value(&a, o);
            if (!strcmp(v, "poly3")) poly3 = 1;
            else if (!strcmp(v, "linear")) poly3 = 0;
            else { die_msg("--tca-model: linear or poly3"); return 2; }
        }
        else if (!strcmp(o, "--distortion-points")) points = next_value(&a, o);
        else if (!strcmp(o, "--distortion-nef")) dist_nef = next_value(&a, o);
        else if (!strcmp(o, "--distortion-pgm")) dist_pgm = next_value(&a, o);
        else if (!strcmp(o, "--frame")) {
            const char *v = next_value(&a, o);
            unsigned fw, fh;
            if (sscanf(v, "%ux%u", &fw, &fh) != 2 || fw < 64 || fh < 64) { die_msg("--frame: WxH in pixels"); return 2; }
            frame_w = fw; frame_h = fh;
        }
        else if (!strcmp(o, "--write-points")) write_points = next_value(&a, o);
        else if (!strcmp(o, "--export-green")) export_green = next_value(&a, o);
        else if (!strcmp(o, "--feature")) {
            const char *v = next_value(&a, o);
            if (!strcmp(v, "edge")) feature = LC_FEATURE_EDGE;
            else if (!strcmp(v, "line")) feature = LC_FEATURE_LINE;
            else { die_msg("--feature: edge or line"); return 2; }
        }
        else if (!strcmp(o, "--search")) search = next_double(&a, o);
        else if (!strcmp(o, "--step")) step = next_double(&a, o);
        else if (!strcmp(o, "--distance")) {
            const char *v = next_value(&a, o);
            ndist = 0;
            for (const char *p = v; *p && ndist < 8;) {
                char *end;
                double d = strtod(p, &end);
                if (end == p || d <= 0) { die_msg("--distance: comma separated metres"); return 2; }
                distances[ndist++] = d;
                p = *end == ',' ? end + 1 : end;
                if (*end && *end != ',') { die_msg("--distance: comma separated metres"); return 2; }
            }
        }
        else { die_msg("lenscal: unknown option %s", o); usage(stderr); return 2; }
    }
    if (dist_nef && dist_pgm) { die_msg("lenscal: --distortion-nef or --distortion-pgm, not both"); return 2; }
    {
        const char *const outs[] = {xml, write_points, export_green}, *const in[] = {points, dist_nef, dist_pgm};
        if (check_outputs(outs, 3, in, 3) || check_outputs(outs, 3, vig_files, (unsigned)nvig) ||
            check_outputs(outs, 3, tca_files, (unsigned)ntca)) return 2;
    }
    if (illum == 0) illum = vig_mode == LC_VIG_SMOOTH ? 2 : 1;
    char body[160] = "";
    if (export_green) {
        /* The uncorrected full-resolution green of the lines raw as an 8-bit PGM (square-root
         * tone curve), so guide points can be read off in image-area pixel coordinates. */
        if (!dist_nef) { die_msg("lenscal: --export-green needs --distortion-nef"); return 2; }
        lc_raw rw;
        lc_frame f;
        if (lenscal_load(dist_nef, &rw, &f, 1)) return 1;
        safe_out green;
        FILE *pg = safe_out_open(&green, export_green, "wb") ? 0 : green.f;
        int ok = pg != 0;
        if (pg) {
            fprintf(pg, "P5\n%u %u\n255\n", f.w, f.h);
            unsigned char *row = malloc(f.w);
            ok = row != 0;
            for (uint32_t y = 0; ok && y < f.h; ++y) {
                for (uint32_t x = 0; x < f.w; ++x) {
                    double v = f.gfull[(size_t)y * f.w + x] / f.white;
                    v = v <= 0 ? 0 : v >= 1 ? 1 : sqrt(v);
                    row[x] = (unsigned char)(v * 255.0 + 0.5);
                }
                ok = fwrite(row, 1, f.w, pg) == f.w;
            }
            free(row);
            ok = !safe_out_close(&green, ok);
        }
        lc_frame_free(&f);
        if (!ok) { die_msg("%s: cannot write", export_green); return 1; }
        printf("wrote %s (%ux%u, image-area pixels, no corrections)\n", export_green, f.w, f.h);
        if (!points && !nvig && !ntca) return 0;
    }
    if (!model || focal <= 0) { die_msg("lenscal: --model and --focal are required"); return 2; }
    if (!nvig && !ntca && !points) { die_msg("lenscal: nothing to do (--vignetting, --tca or --distortion-points)"); return 2; }
    if ((dist_nef || dist_pgm) && !points) { die_msg("lenscal: --distortion-nef/--distortion-pgm need --distortion-points (guide lines)"); return 2; }

    lc_xml x;
    memset(&x, 0, sizeof x);
    x.maker = maker; x.model = model; x.focal = focal; x.mount = mount;
    x.distance = distances; x.distance_count = ndist;
    double apertures[MAXF];
    lc_vignetting vig[MAXF];
    char err[512];
    int status = 0;

    /* Vignetting: frames grouped by aperture; several frames of one aperture are fitted
     * jointly (shared k1..k3, own level and light field each). */
    if (nvig) {
        lc_vig_blocks groups[MAXF];
        memset(groups, 0, sizeof groups);
        uint32_t ng = 0;
        for (int i = 0; i < nvig; ++i) {
            lc_raw rw;
            lc_frame f;
            if (lenscal_load(vig_files[i], &rw, &f, 0)) return 1;
            if (!body[0]) snprintf(body, sizeof body, "%s %s", rw.make, rw.model);
            if (fabs((rw.focal > 0 ? rw.focal : focal) - focal) > 1.0)
                printf("  note: Exif focal length differs from --focal %g\n", focal);
            if (!(rw.fnumber > 0)) { die_msg("%s: no Exif FNumber", vig_files[i]); lc_frame_free(&f); return 1; }
            double ap = floor(rw.fnumber * 10.0 + 0.5) / 10.0;
            uint32_t gi = 0;
            while (gi < ng && apertures[gi] != ap) ++gi;
            if (gi == ng) { apertures[ng] = ap; ++ng; }
            if (f.clipped > (uint64_t)f.w * f.h / 1000u)
                printf("  warning: %u clipped samples (clipped blocks are left out)\n", f.clipped);
            /* single-frame fit for the printout (frame-to-frame scatter) */
            lc_vig_blocks one;
            memset(&one, 0, sizeof one);
            lc_vignetting v1;
            int rc = lc_vig_add_frame(&one, &f, LC_G, 16, vig_mode, smooth_tol, err, sizeof err);
            if (!rc) rc = lc_fit_vignetting_blocks(&one, illum, &v1, err, sizeof err);
            lc_vig_blocks_free(&one);
            if (!rc) rc = lc_vig_add_frame(&groups[gi], &f, LC_G, 16, vig_mode, smooth_tol, err, sizeof err);
            lc_frame_free(&f);
            if (rc) { die_msg("%s: %s", vig_files[i], err); return 1; }
            printf("  vignetting f/%g (this frame): k1 %.5f k2 %.5f k3 %.5f, corner %+.2f EV (+-%.2f formal), "
                   "light field %.4f %.4f, rms %.2f %%, %u/%u blocks\n", ap, v1.k[0], v1.k[1], v1.k[2],
                   -v1.corner_ev, v1.corner_ev_sigma, v1.gx, v1.gy, 100.0 * v1.rms_rel, v1.used, v1.blocks);
            if (vig_mode == LC_VIG_FLAT && v1.rms_rel > 0.05) {
                die_msg("%s: not a flat field (rms %.1f %% around the fit); shoot an evenly lit, defocused, "
                        "texture-free surface, or use --vignetting-mode smooth for real photos", vig_files[i],
                        100.0 * v1.rms_rel);
                return 1;
            }
            if (v1.rms_rel > 0.02)
                printf("  warning: rms %.1f %% around the fit: texture, dust or uneven light\n", 100.0 * v1.rms_rel);
        }
        for (uint32_t gi = 0; gi < ng; ++gi) {
            lc_vignetting *v = &vig[gi];
            int rc = lc_fit_vignetting_blocks(&groups[gi], illum, v, err, sizeof err);
            uint32_t frames = groups[gi].frames;
            if (rc) { die_msg("f/%g: %s", apertures[gi], err); for (uint32_t k = 0; k < ng; ++k) lc_vig_blocks_free(&groups[k]); return 1; }
            printf("  vignetting f/%g (%u frame%s): k1 %.5f k2 %.5f k3 %.5f, corner %+.2f EV (+-%.2f formal), "
                   "rms %.2f %%, %zu blocks\n", apertures[gi], frames, frames == 1 ? "" : "s", v->k[0], v->k[1],
                   v->k[2], -v->corner_ev, v->corner_ev_sigma, 100.0 * v->rms_rel, groups[gi].n);
        }
        for (uint32_t k = 0; k < ng; ++k) lc_vig_blocks_free(&groups[k]);
        x.vignetting_count = ng;
    }
    /* sort by aperture */
    for (uint32_t i = 1; i < x.vignetting_count; ++i)
        for (uint32_t k = i; k > 0 && apertures[k - 1] > apertures[k]; --k) {
            double t = apertures[k]; apertures[k] = apertures[k - 1]; apertures[k - 1] = t;
            lc_vignetting tv = vig[k]; vig[k] = vig[k - 1]; vig[k - 1] = tv;
        }
    x.aperture = apertures;
    x.vignetting = vig;

    if (ntca) {
        double wsum = 0;
        lc_tca acc;
        memset(&acc, 0, sizeof acc);
        for (int i = 0; i < ntca; ++i) {
            lc_raw rw;
            lc_frame f;
            if (lenscal_load(tca_files[i], &rw, &f, 0)) return 1;
            if (!body[0]) snprintf(body, sizeof body, "%s %s", rw.make, rw.model);
            lc_tca t;
            int rc = lc_fit_tca(&f, 24, &t, err, sizeof err);
            lc_frame_free(&f);
            if (rc) { die_msg("%s: %s", tca_files[i], err); return 1; }
            printf("  TCA: kr %.7f kb %.7f (corner shift red %+.3f px, blue %+.3f px, %u/%u tiles, rms %.3f/%.3f px); "
                   "poly3 vr %.7f cr %.8f br %.8f vb %.7f cb %.8f bb %.8f\n", t.kr, t.kb, t.corner_px_r,
                   t.corner_px_b, t.tiles_r, t.tiles_b, t.rms_px_r, t.rms_px_b, t.vr, t.cr, t.br, t.vb, t.cb, t.bb);
            double w = (double)(t.tiles_r < t.tiles_b ? t.tiles_r : t.tiles_b);
            acc.kr += w * t.kr; acc.kb += w * t.kb;
            acc.vr += w * t.vr; acc.cr += w * t.cr; acc.br += w * t.br;
            acc.vb += w * t.vb; acc.cb += w * t.cb; acc.bb += w * t.bb;
            wsum += w;
        }
        x.tca.kr = acc.kr / wsum; x.tca.kb = acc.kb / wsum;
        x.tca.vr = acc.vr / wsum; x.tca.cr = acc.cr / wsum; x.tca.br = acc.br / wsum;
        x.tca.vb = acc.vb / wsum; x.tca.cb = acc.cb / wsum; x.tca.bb = acc.bb / wsum;
        x.has_tca = 1;
        x.tca_poly3 = poly3;
        if (ntca > 1) printf("  TCA over %d frames: kr %.7f kb %.7f\n", ntca, x.tca.kr, x.tca.kb);
    }

    if (points) {
        lc_lines guides, refined, *use = &guides;
        if (lc_read_points(points, &guides, err, sizeof err)) { die_msg("%s", err); return 1; }
        memset(&refined, 0, sizeof refined);
        if (dist_nef || dist_pgm) {
            const char *src = dist_nef ? dist_nef : dist_pgm;
            lc_frame f;
            if (dist_nef) {
                lc_raw rw;
                if (lenscal_load(dist_nef, &rw, &f, 1)) { lc_lines_free(&guides); return 1; }
                if (!body[0]) snprintf(body, sizeof body, "%s %s", rw.make, rw.model);
            } else {
                if (lc_frame_from_pgm(dist_pgm, &f, err, sizeof err)) { die_msg("%s", err); lc_lines_free(&guides); return 1; }
                printf("%s: %ux%u image (refinement only; the pixel grid must be the raw image area)\n", dist_pgm, f.w, f.h);
            }
            frame_w = f.w; frame_h = f.h;
            int rc = lc_refine_lines(&f, &guides, feature, search, step, &refined, err, sizeof err);
            lc_frame_free(&f);
            if (rc) { die_msg("%s: %s", src, err); lc_lines_free(&guides); return 1; }
            use = &refined;
            uint32_t np = 0;
            for (uint32_t i = 0; i < refined.count; ++i) np += refined.line[i].n;
            printf("  %u guide lines -> %u lines, %u %s points\n", guides.count, refined.count, np,
                   feature == LC_FEATURE_EDGE ? "edge" : "line");
            if (write_points) {
                safe_out pts;
                FILE *pf = safe_out_open(&pts, write_points, "w") ? 0 : pts.f;
                if (!pf) { die_msg("%s: cannot write", write_points); status = 1; }
                else {
                    fprintf(pf, "# feature points found by z7ii-pixelshift lenscal in %s (image-area pixels)\n", src);
                    for (uint32_t l = 0; l < refined.count; ++l) {
                        for (uint32_t i = 0; i < refined.line[l].n; ++i)
                            fprintf(pf, "%.3f %.3f\n", refined.line[l].x[i], refined.line[l].y[i]);
                        fprintf(pf, "\n");
                    }
                    if (safe_out_close(&pts, 1)) { die_msg("%s: cannot write", write_points); status = 1; }
                }
            }
        }
        lc_distortion d;
        int rc = lc_fit_distortion(use, frame_w, frame_h, &d, err, sizeof err);
        lc_lines_free(&guides);
        lc_lines_free(&refined);
        if (rc) { die_msg("%s: %s", points, err); return 1; }
        printf("  distortion ptlens (%ux%u frame): a %.6f b %.6f c %.6f; %u lines, %u points, %u rejected; "
               "straightness rms %.3f px (max %.3f, %.2f px before); corner %+.2f px (%+.3f %%)\n", frame_w, frame_h,
               d.a, d.b, d.c, d.lines, d.points, d.rejected, d.rms_px, d.max_px, d.rms0_px, d.corner_px,
               100.0 * d.corner_px / (0.5 * hypot(frame_w, frame_h)));
        x.has_distortion = 1;
        x.distortion = d;
    }

    char cbuf[256];
    if (!comment) {
        snprintf(cbuf, sizeof cbuf, "Taken with %s", body[0] ? body : "Nikon Z 7II");
        comment = cbuf;
    }
    x.comment = comment;
    if (xml) {
        safe_out out;
        if (safe_out_open(&out, xml, "w") || safe_out_close(&out, !lc_write_xml(out.f, &x))) { die_msg("%s: cannot write", xml); return 1; }
        printf("wrote %s\n", xml);
    } else {
        lc_write_xml(stdout, &x);
    }
    lc_write_json_hint(stdout, &x, xml);
    return status;
}

/* ---------------------------------------------------------------- licences */

static const char LICENSE_TEXT[] =
"z7ii-pixelshift for the Nikon Z 7II. Code: MIT licence.\n"
"This product includes DNG technology under license by Adobe.\n"
"\n"
"The lens table compiled into this program and into the camera module\n"
"(extensions/plugins/pixel_merge/core/ps_lens_db.h) contains data derived from the\n"
"Lensfun lens database, licensed under Creative Commons Attribution-ShareAlike 3.0\n"
"Unported (CC BY-SA 3.0, https://creativecommons.org/licenses/by-sa/3.0/).\n"
"Attribution: the Lensfun project and its contributors, https://github.com/lensfun/lensfun\n"
"Used: the distortion calibration of the Viltrox AF 14mm f/4.0 Z/FE (data/db/misc.xml),\n"
"converted to a DNG WarpRectilinear2 opcode. The vignetting data of the Viltrox AF 35mm\n"
"f/1.2 LAB Z and AF 14mm f/4.0 (tools/z7ii_pixelshift/data/lensfun) are contributed under\n"
"the same licence. The table is distributed under CC BY-SA 3.0; see NOTICE in the source\n"
"tree.\n"
"\n"
"The noise profile in the core (ps_align.c) holds read-noise measurements of the Nikon\n"
"Z 7II published by PhotonsToPhotos (William J. Claff, https://www.photonstophotos.net),\n"
"cited as measured facts; see NOTICE.\n";

static void print_licenses(FILE *f, int detail)
{
    fputs(LICENSE_TEXT, f);
    if (!detail) return;
    fprintf(f, "\nLenses in the table (Z 7II DNG corrections):\n");
    for (uint32_t i = 0; i < ps_lens_count(); ++i) {
        const ps_lens_entry *e = ps_lens_at(i);
        fprintf(f, "  %s: %s%s%s\n", e->model,
                e->warp_planes == 3 ? "distortion + lateral CA (WarpRectilinear2, 3 planes)" :
                e->warp_planes == 1 ? "distortion (WarpRectilinear2)" : "names only",
                e->vig_count ? ", vignetting (FixVignetteRadial)" : "",
                (e->warp_planes || e->vig_count) ? ", Lensfun-format data, CC BY-SA 3.0" : "");
    }
}

/* --------------------------------------------------------------------- main */

int main(int argc, char **argv)
{
    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) {
        usage(argc < 2 ? stderr : stdout);
        return argc < 2 ? 2 : 0;
    }
    /* merge, eval and bench replace the SIGINT handler once their merge loop runs */
    static const int ends[] = {SIGINT, SIGTERM,
#ifdef SIGHUP
                               SIGHUP,
#endif
    };
    for (unsigned i = 0; i < sizeof ends / sizeof ends[0]; ++i)
        if (signal(ends[i], on_abort) == SIG_IGN) signal(ends[i], SIG_IGN);   /* nohup */
    const char *cmd = argv[1];
    if (!strcmp(cmd, "--version") || !strcmp(cmd, "version")) { print_licenses(stdout, 0); return 0; }
    if (!strcmp(cmd, "licenses") || !strcmp(cmd, "--licenses")) { print_licenses(stdout, 1); return 0; }
    if (!strcmp(cmd, "lenscal")) return cmd_lenscal(argc - 1, argv + 1);
    if (!strcmp(cmd, "merge")) return cmd_merge(argc - 1, argv + 1);
    if (!strcmp(cmd, "synth")) return cmd_synth(argc - 1, argv + 1);
    if (!strcmp(cmd, "wrap")) return cmd_wrap(argc - 1, argv + 1);
    if (!strcmp(cmd, "eval")) return cmd_eval(argc - 1, argv + 1);
    if (!strcmp(cmd, "bench")) return cmd_bench(argc - 1, argv + 1);
    die_msg("unknown command '%s'", cmd);
    usage(stderr);
    return 2;
}
