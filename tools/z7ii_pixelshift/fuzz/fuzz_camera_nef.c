/* SPDX-License-Identifier: MIT */
/* libFuzzer target: camera glue NEF reader and metadata parser (pixel_merge output.c,
 * metadata.h, lens_correction.h, advanced.h; sdk/core/nef_file.c), host build with every
 * firmware call routed to the stubs below (the same addresses as
 * scripts/camera_glue_harness/harness.c). Every frame reads the virtual file (fz_vfile.h).
 *
 * Per input: merge_prepare on a 2-frame series (nx_find_note, IFDs, MakerNote, white
 * balance, black, recorded position, Exif fields, NikonNEFInfo, CA profile), then the
 * advanced DNG metadata and header (adv_dng_meta for 2..32 frames, ps_dng), then
 * adv_read_rows as ps_core calls it (rows from the top, an overlapping band, rows above the
 * strip, and for packed files the last rows), then the NEFX directory checks
 * (nefx_expand_note on a copy of the MakerNote, nefx_remove_lateral_ca on the NikonNEFInfo). With FZ_DIFF=1 in the environment the rows are compared with the desktop
 * reader (nef_io.c) on the same bytes when both accept the file; a difference aborts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pm/output.c"
#include "nef_io.h"
#include "fz_vfile.h"

typedef unsigned u32;
struct request { u32 kind; void *buffer; u32 capacity; };
static uint64_t pos[64];
static int used[64];

static void st_zero(void *p, u32 n) { memset(p, 0, n); }
static void st_noop2(void *p, u32 n) { (void)p; (void)n; }
static void *st_alloc(u32 n, u32 pool) { (void)pool; return malloc(n); }
static void st_free(void *p) { free(p); }
static void st_sleep(u32 n) { (void)n; }
static u32 st_tick(void) { return 0; }
static int st_pool(u32 id, u32 *info) { (void)id; (void)info; return 1; }
static void st_init(u32 *file, const char *path) { file[8] = strncmp(path + 2, "\\DCIM\\", 6) == 0; }
static u32 st_open(u32 *file, u32 mode, u32 flags)
{
    (void)mode; (void)flags;
    if (!file[8]) return 1;
    for (u32 i = 1; i < 64; ++i) if (!used[i]) {
        used[i] = 1; pos[i] = 0;
        file[0] = i; file[6] = FZ_VSIZE; file[7] = 0;
        return FS_OK;
    }
    return 1;
}
static u32 st_close(u32 *file) { if (file[0] < 64) used[file[0]] = 0; return FS_OK; }
static int st_seek(u32 *file, u32 off, u32 whence, u32 *p)
{
    (void)whence;
    if (file[0] >= 64 || !used[file[0]]) abort();     /* use of a closed handle */
    pos[file[0]] = off; *p = off; return 1;
}
static u32 st_read(u32 *file, const struct request *r, u32 bytes, u32 *actual)
{
    if (file[0] >= 64 || !used[file[0]]) abort();
    if (bytes > r->capacity) abort();                 /* request larger than its buffer */
    *actual = (u32)fz_read_at(pos[file[0]], r->buffer, bytes);
    pos[file[0]] += *actual;
    return FS_OK;
}
static u32 st_fwrite(u32 *file, const struct request *r, u32 bytes, u32 *actual)
{ (void)file; (void)r; (void)bytes; *actual = 0; return 1; }
static void *st_image(u32 id) { return (void *)(uintptr_t)(id + 1); }
static const char *st_path(void *image)
{ static char p[64]; snprintf(p, sizeof p, "B:\\DCIM\\100NZ7_2\\DSC_%04u.NEF", (unsigned)(uintptr_t)image); return p; }
static void st_release(void *image) { (void)image; }

void *harness_call(unsigned long a)
{
    switch (a) {
    case 0x10361035u: return (void *)st_zero;
    case 0x1034f9edu: case 0x1034fa29u: return (void *)st_noop2;
    case 0x1034fe31u: return (void *)st_alloc;
    case 0x1034fe7fu: return (void *)st_free;
    case 0x103dc539u: return (void *)st_sleep;
    case 0x1062e59du: return (void *)st_tick;
    case 0x10104788u: return (void *)st_pool;
    case 0x104d3c01u: return (void *)st_init;
    case 0x104d3c05u: return (void *)st_open;
    case 0x104d3c91u: return (void *)st_close;
    case 0x104d3d91u: return (void *)st_seek;
    case 0x104d3d83u: return (void *)st_read;
    case 0x104d3d43u: return (void *)st_fwrite;
    case 0x1063ea8bu: return (void *)st_image;
    case 0x10567f61u: return (void *)st_path;
    case 0x1056788bu: return (void *)st_release;
    }
    fprintf(stderr, "unstubbed firmware call %#lx\n", a);
    abort();
}
unsigned harness_word(unsigned long a) { (void)a; return 0; }
void __aeabi_memcpy4(void *d, const void *s, unsigned n) { memcpy(d, s, n); }

static int null_sink(void *c, const void *d, uint32_t n) { (void)c; (void)d; (void)n; return 0; }
static int no_stop(void) { return 0; }
static void no_progress(unsigned p) { (void)p; }

static int diff_mode = -1;
static unsigned char *input_buffer;
static struct merge_lossless *checkpoints;
static uint16_t *rows_a, *rows_b;
enum { FZ_FRAMES = 2, FZ_ROWS = 24 };

/* Rows as ps_core asks for them; optionally compared with the desktop reader. */
static void read_rows(nef_reader *desk)
{
    memset(&adv, 0, sizeof adv);
    adv.count = FZ_FRAMES;
    adv.input = input_buffer;
    adv.checkpoints = checkpoints;
    for (unsigned i = 0; i < FZ_FRAMES; ++i) {
        adv.checkpoints[i * ADV_CHECKPOINTS] = merge_sources[i].compressed;
        adv.valid[i] = 1;
    }
    static const struct { int y0; unsigned rows, frame; } req[] = {
        {0, 8, 0}, {-4, 12, 1}, {4, 16, 0}, {2, 4, 0}, {-2, 2, 1}, {16, 8, 1},
        {MERGE_RAW_HEIGHT - 6, 8, 0}, {MERGE_RAW_HEIGHT + 1, 3, 1}
    };
    for (unsigned k = 0; k < sizeof req / sizeof *req; ++k) {
        if (req[k].y0 > 64 && !merge_sources[0].packed) break;   /* lossless: top only */
        int st = adv_read_rows(&adv, req[k].frame, req[k].y0, req[k].rows, rows_a);
        if (st) break;
        if (desk) {
            if (nef_read_rows(desk, req[k].y0, req[k].rows, rows_b)) break;
            if (memcmp(rows_a, rows_b, (size_t)req[k].rows * MERGE_RAW_WIDTH * 2)) {
                fprintf(stderr, "camera and desktop rows differ: y0=%d rows=%u\n", req[k].y0, req[k].rows);
                abort();
            }
        }
    }
}

/* NEFX: MakerNote expansion on a private copy, as nefx_write_header does after its checks. */
static void nefx_note(void)
{
    z72_u32 file[10] = {0}, note_at, note_bytes, root;
    int packed;
    if (!card_open(file, merge_sources[0].path)) return;
    if (nx_find_note(nx_scan, file, &note_at, &note_bytes, &root, &packed) && packed) {
        unsigned bytes = ((note_bytes + NEFX_NOTE_GROWTH + 1u) & ~1u) + NEFX_RESULT_BYTES;
        unsigned char *note = malloc(bytes);
        if (note && nx_read(file, note_at, note, note_bytes))
            (void)nefx_expand_note(note, note_bytes, MERGE_WIDTH, MERGE_HEIGHT, 4);
        free(note);
        /* The raw SubIFD's NikonNEFInfo, as nefx_write_header reads it for the CA removal. */
        static _Alignas(64) unsigned char profile[NX_SCAN_BYTES], values[64];
        unsigned char *subs;
        if (nx_directory(nx_scan, file, root) && (subs = nx_entry(nx_scan, 0x14a)) &&
            nx_u32(subs + 4) >= 2 && nx_read(file, nx_u32(subs + 8), values, 8) &&
            nx_directory(nx_scan, file, nx_u32(values + 4))) {
            unsigned char *e = nx_entry(nx_scan, 0xc7d5);
            unsigned n = e ? nx_u32(e + 4) : 0, at = e ? nx_u32(e + 8) : 0;
            if (e && n <= NX_SCAN_BYTES && nx_read(file, at, profile, n))
                (void)nefx_remove_lateral_ca(profile, n);
        }
    }
    nx_close(file);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 64) return 0;
    if (diff_mode < 0) {
        diff_mode = getenv("FZ_DIFF") && atoi(getenv("FZ_DIFF"));
        input_buffer = aligned_alloc(64, MERGE_INPUT_BYTES);
        checkpoints = calloc(FZ_FRAMES * ADV_CHECKPOINTS, sizeof *checkpoints);
        rows_a = malloc((size_t)FZ_ROWS * MERGE_RAW_WIDTH * 2);
        rows_b = malloc((size_t)FZ_ROWS * MERGE_RAW_WIDTH * 2);
        merge_huffman(&merge_codes);
    }
    fz_data = data;
    fz_len = size;
    memset(used, 0, sizeof used);
    memset(merge_sources, 0, sizeof merge_sources);
    memset(&merge_lens_shot, 0, sizeof merge_lens_shot);

    z72_u32 ids[FZ_FRAMES] = {1, 2};
    static struct merge_color color;
    static struct merge_metadata metadata;
    static struct merge_ca_profile profile;
    unsigned st = merge_prepare(ids, FZ_FRAMES, &color, &metadata, &profile, no_stop, no_progress);
    for (u32 i = 1; i < 64; ++i) if (used[i]) abort();   /* every handle closed */
    if (getenv("FZ_VERBOSE")) fprintf(stderr, "merge_prepare %#x packed=%u\n", st, merge_sources[0].packed);
    if (st) return 0;

    /* DNG metadata for any series length the menu offers (2..32 frames, x2 from 16). */
    unsigned frames = 2u + (unsigned)(data[size - 1] % 31u), scale = frames >= 16 ? 2u : 1u;
    adv_dng_meta(&adv_meta, (data[size - 2] & 1u) ? MERGE_DNG_FAST : MERGE_DNG_ADAPTIVE, frames,
                 scale, &color, &metadata);
    uint32_t hb = ps_dng_header_bytes(&adv_meta);
    if (!hb || hb > 0x100000u) abort();                   /* camera header always fits */
    uint8_t *h = malloc(hb);
    ps_dng_writer w = {0};
    w.write = null_sink;
    if (!h || ps_dng_begin(&w, &adv_meta, h) != PS_OK) abort();
    free(h);

    nef_reader *desk = 0;
    if (diff_mode) {
        nef_meta m;
        char err[256];
        if (!nef_read_meta("fuzz:", &m, err, sizeof err)) desk = nef_open("fuzz:", &m, err, sizeof err);
    }
    read_rows(desk);
    if (desk) nef_close(desk);
    merge_close_sources(FZ_FRAMES);
    for (u32 i = 1; i < 64; ++i) if (used[i]) abort();
    nefx_note();
    return 0;
}
