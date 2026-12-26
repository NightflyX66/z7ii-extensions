/* SPDX-License-Identifier: MIT */
/* libFuzzer target: desktop NEF reader (src/nef_io.c) on a virtual file (fz_vfile.h).
 * nef_read_meta, then nef_fill_dng_meta + ps_dng header, then nef_open and row reads:
 * the first rows, rows above the strip (edge replication), a backward seek (restart) and,
 * for packed files, the last rows. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fz_vfile.h"
#include "nef_io.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 64) return 0;
    fz_data = data;
    fz_len = size;
    nef_meta m;
    char err[256];
    static int verbose = -1;
    if (verbose < 0) verbose = getenv("FZ_VERBOSE") != 0;
    if (nef_read_meta("fuzz:", &m, err, sizeof err)) {
        if (verbose) fprintf(stderr, "nef_read_meta: %s\n", err);
        return 0;
    }

    static ps_dng_meta dng;
    nef_fill_dng_meta(&m, m.info.width, m.info.height, "fuzz", &dng);
    uint32_t hb = ps_dng_header_bytes(&dng);
    if (hb) {
        uint8_t *h = malloc(hb);
        ps_dng_writer w = {0};
        w.write = 0;
        if (h) { (void)ps_dng_begin(&w, &dng, h); free(h); }  /* no sink: argument check */
    }

    nef_reader *r = nef_open("fuzz:", &m, err, sizeof err);
    if (!r) return 0;
    uint32_t W = m.info.raw_width, H = m.info.raw_height;
    if (!W || W > 16384 || !H || H > 16384) { nef_close(r); return 0; }
    uint16_t *rows = malloc((size_t)W * 4 * sizeof *rows);
    if (rows) {
        static const int y0s[] = {0, 2, -3, 1};
        for (unsigned i = 0; i < sizeof y0s / sizeof *y0s; ++i)
            if (nef_read_rows(r, y0s[i], 4, rows)) break;
        if (m.compression == NEF_PACKED14) (void)nef_read_rows(r, (int)H - 2, 4, rows);
        free(rows);
    }
    nef_close(r);
    return 0;
}
