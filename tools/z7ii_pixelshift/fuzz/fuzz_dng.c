/* SPDX-License-Identifier: MIT */
/* libFuzzer target: streaming DNG writer (core/ps_dng.c) with extreme parameters.
 *
 * The input drives every ps_dng_meta field: size (the Z 7II output at 1x/2x, or any 32-bit
 * value), strip rows, crop, orientation, rationals (zero denominators, INT32_MIN), strings
 * up to past DNG_MAX_STRING with and without content, NoiseProfile bit patterns (NaN, inf),
 * OpcodeList3 sizes around PS_DNG_OPCODE_LIST3_MAX, and the frame count (2..32, BaselineNoise
 * as advanced.h). Checks:
 *   - ps_dng_header_bytes and ps_dng_begin agree (both refuse or both give the same size);
 *   - the header is a valid little-endian TIFF: IFD0 and Exif entries strictly ascending,
 *     every out-of-line value inside the header, strip offsets contiguous from the header
 *     end, strip byte counts summing to width * height * 6;
 *   - ps_dng_rows accepts exactly `height` rows in any split and refuses more;
 *     ps_dng_end succeeds only then.
 * Headers above 64 MiB are only sized, not written (the test machine's memory). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps_core.h"
#include "ps_dng.h"

typedef struct { const uint8_t *p; size_t n; } fz_in;
static uint32_t take(fz_in *in, unsigned bytes)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < bytes; ++i) {
        v = v << 8 | (in->n ? *in->p : 0u);
        if (in->n) { ++in->p; --in->n; }
    }
    return v;
}

static char strings[8][5000];
static const char *take_string(fz_in *in, int k)
{
    uint32_t sel = take(in, 1);
    if (sel < 64) return 0;
    uint32_t len = sel < 224 ? (sel & 31u) : sel < 248 ? take(in, 2) % 5000u : 4999u;
    for (uint32_t i = 0; i < len; ++i) strings[k][i] = (char)(' ' + (i + sel) % 95u);
    strings[k][len] = 0;
    return strings[k];
}

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }

static void check_ifd(const uint8_t *h, uint32_t hb, uint32_t at, const ps_dng_meta *m,
                      uint32_t *exif)
{
    if (at < 8 || at > hb || hb - at < 6) abort();
    uint32_t count = rd16(h + at), last = 0;
    if ((uint64_t)at + 6u + 12u * (uint64_t)count > hb) abort();
    static const uint8_t ts[13] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8};
    uint32_t strips = 0, so = 0, sc = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *e = h + at + 2 + 12 * i;
        uint32_t tag = rd16(e), type = rd16(e + 2), n = rd32(e + 4), v = rd32(e + 8);
        if (tag <= last || !type || type > 12 || !n) abort();
        last = tag;
        uint64_t bytes = (uint64_t)ts[type] * n;
        if (bytes > 4 && (v < 8 || v > hb || bytes > hb - v)) abort();
        if (tag == 34665 && exif) *exif = v;
        if (tag == 273) { strips = n; so = bytes > 4 ? v : (uint32_t)(e + 8 - h); }
        if (tag == 279) { if (n != strips) abort(); sc = bytes > 4 ? v : (uint32_t)(e + 8 - h); }
    }
    if (rd32(h + at + 2 + 12 * count)) abort();          /* no next IFD */
    if (exif) {                                          /* IFD0: strip layout */
        if (!strips || !so || !sc) abort();
        uint64_t pos = hb, total = 0;
        for (uint32_t i = 0; i < strips; ++i) {
            uint32_t off = rd32(h + so + 4 * i), len = rd32(h + sc + 4 * i);
            if (off != pos || !len) abort();
            pos += len;
            total += len;
        }
        if (total != (uint64_t)m->width * m->height * 6u) abort();
    }
}

static uint64_t sunk;
static const uint8_t *header_seen;
static uint32_t header_len;
static int sink(void *ctx, const void *data, uint32_t bytes)
{
    (void)ctx;
    if (!sunk) { header_seen = data; header_len = bytes; }
    sunk += bytes;
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fz_in in = {data, size};
    static ps_dng_meta m;
    memset(&m, 0, sizeof m);
    uint32_t geo = take(&in, 1);
    if (geo < 160) {
        uint32_t scale = (geo & 1u) + 1u;
        m.width = 8256u * scale;
        m.height = 5504u * scale;
    } else if (geo < 224) {
        m.width = take(&in, 2) + 1u;
        m.height = take(&in, 2) + 1u;
    } else {
        m.width = take(&in, 4);
        m.height = take(&in, 4);
    }
    uint32_t sr = take(&in, 1);
    m.strip_rows = sr < 128 ? 0 : sr < 240 ? sr - 127u : take(&in, 4);
    m.orientation = (uint8_t)take(&in, 1);
    if (take(&in, 1) & 1u) {
        m.crop_left = take(&in, 4); m.crop_top = take(&in, 4);
        m.crop_width = take(&in, 4); m.crop_height = take(&in, 4);
    }
    m.make = take_string(&in, 0);
    m.model = take_string(&in, 1);
    m.unique_model = take_string(&in, 2);
    m.software = take_string(&in, 3);
    m.datetime = take_string(&in, 4);
    m.subsec = take_string(&in, 5);
    m.offset_time = take_string(&in, 6);
    m.lens_make = take_string(&in, 7);
    m.lens_model = m.image_description = m.artist = m.copyright = 0;
    if (take(&in, 1) & 1u) { m.lens_model = m.make; m.artist = m.model; m.copyright = m.software; }
    if (take(&in, 1) & 1u) { m.body_serial = m.subsec; m.lens_serial = m.offset_time; m.image_description = m.datetime; }
    m.profile_name = (take(&in, 1) & 1u) ? m.lens_make : 0;
    m.exposure_time = (ps_urational){take(&in, 4), take(&in, 4)};
    m.fnumber = (ps_urational){take(&in, 4), take(&in, 4)};
    m.focal_length = (ps_urational){take(&in, 4), take(&in, 4)};
    m.iso = (uint16_t)take(&in, 2);
    m.exposure_program = (uint16_t)take(&in, 2);
    m.exposure_bias = (ps_srational){(int32_t)take(&in, 4), (int32_t)take(&in, 4)};
    for (int i = 0; i < 9; ++i) {
        m.color_matrix1[i] = (ps_srational){(int32_t)take(&in, 4), (int32_t)take(&in, 4)};
        m.color_matrix2[i] = (ps_srational){(int32_t)take(&in, 4), (int32_t)take(&in, 4)};
    }
    m.has_matrix2 = (uint8_t)take(&in, 1);
    m.illuminant1 = (uint16_t)take(&in, 2);
    m.illuminant2 = (uint16_t)take(&in, 2);
    for (int i = 0; i < 3; ++i) m.as_shot_neutral[i] = (ps_urational){take(&in, 4), take(&in, 4)};
    m.baseline_exposure = (ps_srational){(int32_t)take(&in, 4), (int32_t)take(&in, 4)};
    /* BaselineNoise from the frame count, as advanced.h adv_dng_meta. */
    static const unsigned short noise[] = {5000, 3536, 2500, 1768};
    unsigned frames = 2u + take(&in, 1) % 31u, scale = m.width == 16512u ? 2u : 1u;
    unsigned per = scale == 2 ? frames >> 2 : frames;
    m.baseline_noise = (ps_urational){noise[per >= 32 ? 3 : per >= 16 ? 2 : per >= 8 ? 1 : 0], 10000};
    if (take(&in, 1) & 1u) m.baseline_noise = (ps_urational){take(&in, 4), take(&in, 4)};
    m.baseline_sharpness = (ps_urational){take(&in, 4), take(&in, 4)};
    static const uint64_t specials[] = {0x7ff0000000000000ull, 0xfff0000000000000ull,
        0x7ff8000000000000ull, 0x7ff0000000000001ull, 0, 0x8000000000000000ull, ~0ull,
        0x3ff0000000000000ull};
    m.has_noise_profile = (uint8_t)take(&in, 1);
    for (int i = 0; i < 6; ++i) {
        uint32_t s = take(&in, 1);
        m.noise_profile_bits[i] = s < 64 ? specials[s & 7u] : (uint64_t)take(&in, 4) << 32 | take(&in, 4);
    }
    m.has_lens_spec = (uint8_t)take(&in, 1);
    for (int i = 0; i < 4; ++i) m.lens_spec[i] = (ps_urational){take(&in, 4), take(&in, 4)};
    uint32_t ob = take(&in, 1);
    m.opcode_list3_bytes = ob < 128 ? 0 : ob < 250 ? take(&in, 2) % 700u : ob == 250 ? 0xffffffffu : PS_DNG_OPCODE_LIST3_MAX + (ob - 250u);
    for (uint32_t i = 0; i < PS_DNG_OPCODE_LIST3_MAX; ++i) m.opcode_list3[i] = (uint8_t)take(&in, 1);

    uint32_t hb = ps_dng_header_bytes(&m);
    uint8_t *h = hb && hb <= (64u << 20) ? malloc(hb) : 0;
    ps_dng_writer w;
    memset(&w, 0, sizeof w);
    w.write = sink;
    sunk = 0;
    if (!hb) {
        static uint8_t dummy[64];
        if (ps_dng_begin(&w, &m, dummy) == PS_OK) abort();     /* must refuse as well */
        return 0;
    }
    if (!h) return 0;
    if (ps_dng_begin(&w, &m, h) != PS_OK) abort();
    if (header_len != hb || header_seen != h) abort();
    uint32_t exif = 0;
    check_ifd(h, hb, 8, &m, &exif);
    check_ifd(h, hb, exif, &m, 0);
    free(h);

    /* Rows: the sink only counts, so a dummy row pointer stands for the pixels. */
    static const uint16_t row[3] = {0};
    uint32_t left = m.height;
    while (left && in.n) {
        uint32_t k = take(&in, 2) % (left + 2u);
        int st = ps_dng_rows(&w, row, k);
        if (k > left) { if (st == PS_OK) abort(); continue; }
        if (st != PS_OK) abort();
        left -= k;
    }
    if (left && ps_dng_rows(&w, row, left) != PS_OK) abort();
    if (ps_dng_rows(&w, row, 1) == PS_OK) abort();
    if (ps_dng_end(&w) != PS_OK) abort();
    if (sunk != hb + (uint64_t)m.width * m.height * 6u) abort();
    return 0;
}
