/* SPDX-License-Identifier: MIT */
/* Regression cases found by the sanitizer builds and the fuzz targets (fuzz/README in the
 * tool README, "Sanitizers and fuzzing"). Each input is built here, no file is read. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps_core.h"
#include "ps_dng.h"
#include "ps_lens.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ps_dng: 1 x 2^29 pixels, one row per strip. The two strip arrays (2 x 2 GiB of LONGs)
 * wrapped the 32-bit data cursor to the size of a small header, so ps_dng_header_bytes
 * returned about 1 KiB and ps_dng_begin then wrote the arrays far past the scratch buffer.
 * The header must be refused (it cannot fit a classic TIFF). */
static void test_dng_strip_cursor_wrap(void)
{
    static ps_dng_meta m;
    memset(&m, 0, sizeof m);
    m.width = 1;
    m.height = 1u << 29;
    m.strip_rows = 1;
    m.orientation = 1;
    CHECK(ps_dng_header_bytes(&m) == 0, "tall image header %u bytes, expected refusal",
          ps_dng_header_bytes(&m));
    uint8_t small[4096];
    ps_dng_writer w = {0};
    w.write = 0;
    CHECK(ps_dng_begin(&w, &m, small) != PS_OK, "begin accepted the tall image");
    /* The largest strip count that still fits is unchanged: 6 bytes x 2^28 rows, 2^20 rows
     * per strip. */
    m.height = 1u << 28;
    m.strip_rows = 1u << 20;
    CHECK(ps_dng_header_bytes(&m) > 0, "a valid tall image was refused");
}

int main(void)
{
    test_dng_strip_cursor_wrap();
    if (failures) { printf("test_fuzz_regress: %d failure(s)\n", failures); return 1; }
    printf("test_fuzz_regress: all tests passed\n");
    return 0;
}
