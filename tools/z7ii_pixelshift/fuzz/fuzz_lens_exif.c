/* SPDX-License-Identifier: MIT */
/* libFuzzer target: in-camera Exif lens-name rewrite (plugins/lens_exif/rewrite.c) on an
 * in-memory file, with the firmware file calls of scripts/lens_exif_harness/harness.c.
 *
 * The input is the file (fuzz/make_seeds.py makes NEF heads with Viltrox lens names). The
 * last input byte, when it is below 16, also selects an injected failure: open number
 * (b & 3) or write number (b >> 2) fails, the write storing half its bytes; 16 or 17 makes
 * the power-off poll (the stop callback) answer yes at its first or second call.
 * Invariants checked after lens_exif_rewrite:
 *   - the original bytes are unchanged except the 4-byte ExifIFD pointer, and only on
 *     LENS_EXIF_WRITTEN (any other result: pointer and every original byte unchanged);
 *   - on LENS_EXIF_WRITTEN the pointer addresses the appended IFD, the file grew by the
 *     appended block only, and a second rewrite returns LENS_EXIF_CURRENT (idempotence);
 *   - every handle is closed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nef_file.h"
#include "lens_exif.h"

typedef unsigned u32;
struct request { u32 kind; void *buffer; u32 capacity; };
#define FS_OK 0x043a0080u
enum { FZ_MAX = 1u << 20, FZ_GROW = 8192 };

static uint8_t *buf;
static size_t len, cap;
static int open_handle;
static uint64_t at;
static unsigned opens, writes, fail_open, fail_write, stop_at, stop_polls;

static int fz_stop(void) { return stop_at && ++stop_polls >= stop_at; }

static void st_cache(void *p, u32 n) { (void)p; (void)n; }
static void st_init(u32 *file, const char *path) { (void)path; file[8] = 1; }
static u32 st_open(u32 *file, u32 mode, u32 flags)
{
    (void)mode; (void)flags;
    if (++opens == fail_open || open_handle) return 1;
    open_handle = 1; at = 0;
    file[0] = 1; file[6] = (u32)len; file[7] = 0;
    return FS_OK;
}
static u32 st_close(u32 *file) { (void)file; if (!open_handle) abort(); open_handle = 0; return FS_OK; }
static int st_seek(u32 *file, u32 offset, u32 whence, u32 *position)
{
    (void)file; (void)whence;
    if (!open_handle) abort();
    if (offset > len) return 0;
    at = offset; *position = offset; return 1;
}
static u32 st_read(u32 *file, const struct request *r, u32 bytes, u32 *actual)
{
    (void)file;
    if (!open_handle || bytes > r->capacity) abort();
    u32 n = at < len ? (u32)(len - at < bytes ? len - at : bytes) : 0;
    memcpy(r->buffer, buf + at, n);
    at += n; *actual = n;
    return FS_OK;
}
static u32 st_write(u32 *file, const struct request *r, u32 bytes, u32 *actual)
{
    (void)file;
    if (!open_handle || bytes > r->capacity) abort();
    u32 n = ++writes == fail_write ? bytes / 2 : bytes;
    if (at + n > cap) abort();                           /* appended block too large */
    memcpy(buf + at, r->buffer, n);
    at += n;
    if (at > len) len = (size_t)at;
    *actual = n;
    return n == bytes ? FS_OK : 1;
}

void *harness_call(unsigned long a)
{
    switch (a) {
    case 0x1034f9edu: case 0x1034fa29u: return (void *)st_cache;
    case 0x104d3c01u: return (void *)st_init;
    case 0x104d3c05u: return (void *)st_open;
    case 0x104d3c91u: return (void *)st_close;
    case 0x104d3d91u: return (void *)st_seek;
    case 0x104d3d83u: return (void *)st_read;
    case 0x104d3d43u: return (void *)st_write;
    }
    fprintf(stderr, "unexpected firmware call 0x%lx\n", a);
    abort();
}
unsigned harness_word(unsigned long a) { (void)a; abort(); }

static u32 le32(const uint8_t *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

/* File offset of IFD0's ExifIFD value, as lx_prepare finds it (0 when absent). */
static size_t exif_pointer(const uint8_t *d, size_t n)
{
    if (n < 8) return 0;
    u32 root = le32(d + 4);
    if (root < 8 || root > n || n - root < 2) return 0;
    u32 count = (u32)d[root] | (u32)d[root + 1] << 8;
    for (u32 i = 0; i < count && (size_t)root + 2 + 12 * (i + 1) <= n; ++i) {
        const uint8_t *e = d + root + 2 + 12 * i;
        if (((u32)e[0] | (u32)e[1] << 8) == 0x8769) return (size_t)(e + 8 - d);
    }
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 8 || size > FZ_MAX) return 0;
    fail_open = fail_write = stop_at = stop_polls = 0;
    if (data[size - 1] == 16 || data[size - 1] == 17) stop_at = data[size - 1] - 15u;
    if (data[size - 1] < 16) {
        fail_open = data[size - 1] & 3u;
        fail_write = data[size - 1] >> 2;
    }
    cap = size + FZ_GROW;
    buf = malloc(cap);
    uint8_t *orig = malloc(size);
    if (!buf || !orig) abort();
    memcpy(buf, data, size);
    memcpy(orig, data, size);
    len = size;
    open_handle = 0; opens = writes = 0;

    const char *path = "B:\\DCIM\\100NZ7_2\\DSC_0001.NEF";
    enum lens_exif_result r = lens_exif_rewrite(path, fz_stop);
    if (open_handle || (unsigned)r >= LENS_EXIF_RESULTS) abort();
    size_t ptr = exif_pointer(orig, size);
    for (size_t i = 0; i < size; ++i) {
        int in_pointer = ptr && i >= ptr && i < ptr + 4;
        if (buf[i] != orig[i] && !(in_pointer && r == LENS_EXIF_WRITTEN)) {
            fprintf(stderr, "byte %zu changed, result %d\n", i, (int)r);
            abort();
        }
    }
    if (r == LENS_EXIF_WRITTEN) {
        if (!ptr || len <= size) abort();
        u32 exif = le32(buf + ptr);
        if (exif < size || exif >= len) abort();
        /* idempotence: a second pass, without failures, finds the tags current */
        fail_open = fail_write = stop_at = 0;
        enum lens_exif_result again = lens_exif_rewrite(path, fz_stop);
        if (again != LENS_EXIF_CURRENT) {
            fprintf(stderr, "second pass result %d\n", (int)again);
            abort();
        }
    } else if (len != size && r != LENS_EXIF_APPEND && r != LENS_EXIF_REOPEN && r != LENS_EXIF_COMMIT &&
               r != LENS_EXIF_STOPPED) {
        abort();                                         /* grew without an append result */
    }
    free(orig);
    free(buf);
    return 0;
}
