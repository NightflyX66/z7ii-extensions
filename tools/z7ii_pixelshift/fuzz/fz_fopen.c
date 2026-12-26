/* SPDX-License-Identifier: MIT */
/* Read-only stdio stream over the virtual NEF file (fz_vfile.h), for nef_io.c. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fz_vfile.h"

const uint8_t *fz_data;
size_t fz_len;

typedef struct { uint64_t pos; } fz_cookie;

static int fz_readfn(void *c, char *buf, int n)
{
    fz_cookie *k = c;
    if (n <= 0) return 0;
    size_t got = fz_read_at(k->pos, buf, (size_t)n);
    k->pos += got;
    return (int)got;
}

static fpos_t fz_seekfn(void *c, fpos_t off, int whence)
{
    fz_cookie *k = c;
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)k->pos : (int64_t)FZ_VSIZE;
    int64_t to = base + (int64_t)off;
    if (to < 0) { errno = EINVAL; return -1; }
    k->pos = (uint64_t)to;
    return (fpos_t)to;
}

static int fz_closefn(void *c) { free(c); return 0; }

FILE *fz_fopen(const char *path, const char *mode)
{
    if (strncmp(path, "fuzz:", 5)) return fopen(path, mode);
    if (strchr(mode, 'w') || strchr(mode, '+') || strchr(mode, 'a')) { errno = EACCES; return 0; }
    fz_cookie *k = calloc(1, sizeof *k);
    if (!k) return 0;
    FILE *f = funopen(k, fz_readfn, 0, fz_seekfn, fz_closefn);
    if (!f) free(k);
    return f;
}
