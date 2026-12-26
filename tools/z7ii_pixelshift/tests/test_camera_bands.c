/* SPDX-License-Identifier: MIT */
/* Standard camera merge. Compare the packed shortcut with separate Bayer
 * accumulations and the grouped lens correction with scalar interpolation. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nef_file.h"
#include "../../../extensions/plugins/pixel_merge/pixel_merge.h"

static void *test_alloc(z72_u32 bytes, void **owner) { return *owner = malloc(bytes); }
void __aeabi_memcpy4(void *dst, const void *src, z72_u32 size) { memcpy(dst, src, size); }
static unsigned char nx_scan[NX_SCAN_BYTES];
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../../extensions/plugins/pixel_merge/pixels.h"
#define nx_alloc test_alloc
#include "../../../extensions/plugins/pixel_merge/lens_correction.h"
#undef nx_alloc
#pragma GCC diagnostic pop

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "test_camera_bands:%d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

enum { PITCH = MERGE_ROWS * MERGE_ROW_BYTES, BAND = 4 * MERGE_ROWS * MERGE_WIDTH * 3 };
static _Alignas(64) unsigned char packed[32 * PITCH];
static unsigned short raw[MERGE_RAW_WIDTH * MERGE_ROWS], expected[BAND], got[BAND];

static void fill(unsigned char *data, size_t bytes)
{
    unsigned v = 41;
    for (size_t i = 0; i < bytes; ++i) {
        v = v * 1664525u + 1013904223u;
        data[i] = (unsigned char)(v >> 24);
    }
}

static void check_unpack(void)
{
    for (unsigned offset = 0; offset < 4; ++offset) {
        nx_unpack_packed_rows(raw, packed + offset, MERGE_ROWS);
        for (unsigned y = 0; y < MERGE_ROWS; ++y) {
            const unsigned char *row = packed + offset + y * MERGE_ROW_BYTES;
            for (unsigned x = 0; x < MERGE_RAW_WIDTH; ++x) {
                unsigned sample = 0;
                for (unsigned i = 0; i < 14; ++i) {
                    unsigned bit = 14*x + i;
                    sample |= ((row[bit/8] >> (bit%8)) & 1u) << i;
                }
                CHECK(raw[y * MERGE_RAW_WIDTH + x] == sample);
            }
        }
    }
}

static void check_merge(unsigned frames)
{
    unsigned scale = frames >= 16 ? 2 : 1;
    memset(expected, 0, sizeof(expected));
    memset(got, 0xff, sizeof(got));  /* every channel must be initialised */
    for (unsigned n = 0; n < frames; ++n) {
        struct merge_alignment a = merge_nominal(n, scale);
        nx_unpack_packed_rows(raw, packed + n * PITCH, MERGE_ROWS);
        merge_accumulate_rows(expected, raw, &a, scale, MERGE_ROWS);
        if (n & 3) continue;
        for (unsigned y = 0; y < MERGE_ROWS; ++y) {
            const unsigned char *p = packed + n * PITCH + y * MERGE_ROW_BYTES;
            unsigned short *out = got + ((y * scale + a.suby) * MERGE_WIDTH * scale + a.subx) * 3;
            merge_quad_row(out, p, p + PITCH, p + 2 * PITCH, p + 3 * PITCH, scale,
                           (y + a.suby) & 1, n >= 4 * scale * scale);
        }
    }
    CHECK(!memcmp(expected, got, MERGE_WIDTH * MERGE_ROWS * scale * scale * 6));
}

static unsigned sample(const struct merge_ca *s, unsigned x, unsigned y, unsigned c, int factor)
{
    int dx = (int)(16*x) - s->center_x, dy = (int)(16*y) - s->center_y;
    unsigned u = merge_ca_coordinate(x*256, dx, factor, (s->width-1)*256);
    unsigned v = merge_ca_coordinate(y*256, dy, factor, (s->height-1)*256);
    const unsigned short *top = merge_ca_source(s, v>>8);
    const unsigned short *bottom = merge_ca_source(s, (v+255)>>8);
    unsigned l = 3*(u>>8)+c, r = 3*((u+255)>>8)+c, wx = u&255, wy = v&255;
    unsigned a = (256-wx)*top[l] + wx*top[r];
    unsigned b = (256-wx)*bottom[l] + wx*bottom[r];
    return ((256-wy)*a + wy*b + 32768u) >> 16;
}

static void check_lens(const struct merge_ca_profile *p, unsigned scale)
{
    struct merge_ca s;
    void *owner;
    CHECK(merge_ca_init(&s, p, (struct merge_offset){2, -1}, scale, &owner) == MERGE_CA_APPLIED);
    fill((unsigned char *)s.rows, s.capacity * s.stride * sizeof(*s.rows));
    unsigned lines[] = {0, 1, s.margin, 1501, s.height/2, s.height-2, s.height-1};
    for (size_t i = 0; i < sizeof(lines)/sizeof(*lines); ++i) {
        unsigned y = lines[i], end = y + s.margin + 1;
        s.input_rows = end < s.height ? end : s.height;
        s.head = s.input_rows % s.capacity;
        s.output_rows = y;
        merge_ca_row(&s, y, got);
        for (unsigned x = 0; x < s.width; ++x) {
            unsigned radius = s.radius_x[x] + merge_ca_radius((int)(16*y)-s.center_y, scale);
            if (radius >= MERGE_CA_RADIUS_SIZE) radius = MERGE_CA_RADIUS_SIZE - 1;
            CHECK(got[3*x+1] == merge_ca_source(&s, y)[3*x+1]);
            for (unsigned c = 0; c < 2; ++c) {
                int factor = merge_ca_factor(p->coefficients[c], radius);
                CHECK(got[3*x+2*c] == sample(&s, x, y, 2*c, factor));
            }
        }
    }
    free(owner);
}

int main(void)
{
    const struct merge_ca_profile profiles[] = {
        {{{65, -16, -3}, {-125, 188, -80}}, 1},
        {{{0, 0, 0}, {-256, 0, 0}}, 1},
        {{{100, -5000, 1200}, {2300, -16000, 16000}}, 1}
    };
    fill(packed, sizeof(packed));
    check_unpack();
    for (unsigned n = 4; n <= 32; n *= 2) check_merge(n);
    /* Exercise carry and saturation boundaries in both repeated cycles. */
    memset(packed, 255, sizeof(packed));
    for (unsigned n = 4; n <= 32; n *= 2) check_merge(n);
    memset(packed, 0, sizeof(packed));
    check_merge(32);
    for (unsigned scale = 1; scale <= 2; ++scale)
        for (size_t i = 0; i < sizeof(profiles)/sizeof(*profiles); ++i)
            check_lens(&profiles[i], scale);
    return 0;
}
