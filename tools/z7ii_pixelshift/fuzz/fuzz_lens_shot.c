/* SPDX-License-Identifier: MIT */
/* libFuzzer target: ps_lens_shot_parse (raw SubIFD 0xc7d5 NikonNEFInfo, core/ps_lens.c) and
 * everything built from its result: OpcodeList3 for the shot alone and with a table lens,
 * at 1x and 2x, checked against the DNG SDK conditions (lens_opcheck below). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps_lens.h"

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static double bed(const uint8_t *p)
{
    uint64_t v = (uint64_t)be32(p) << 32 | be32(p + 4);
    double d;
    memcpy(&d, &v, 8);
    return d;
}

/* OpcodeList3 framing (big-endian: count, then id, version, flags, size, payload) and the
 * value checks of dng_opcodes.cpp that make an optional opcode reject the whole file. */
static void lens_opcheck(const uint8_t *b, uint32_t n)
{
    if (!n) return;
    if (n < 4 || n > PS_LENS_OPCODES_MAX) abort();
    uint32_t count = be32(b), at = 4;
    for (uint32_t i = 0; i < count; ++i) {
        if (n - at < 16) abort();
        uint32_t id = be32(b + at), size = be32(b + at + 12);
        at += 16;
        if (size > n - at) abort();
        const uint8_t *p = b + at;
        if (id == 3) {                       /* FixVignetteRadial: 5 k, cx, cy */
            if (size != 56) abort();
            for (int k = 0; k < 7; ++k) if (!isfinite(bed(p + 8 * k))) abort();
            double cx = bed(p + 40), cy = bed(p + 48);
            if (cx < 0 || cx > 1 || cy < 0 || cy > 1) abort();
        } else if (id == 1 || id == 14) {    /* WarpRectilinear(2): planes, terms, cx, cy */
            uint32_t planes = be32(p);
            if (planes != 1 && planes != 3) abort();
            for (uint32_t k = 4; k + 8 <= size; k += 8) if (!isfinite(bed(p + k))) abort();
        } else abort();
        at += size;
    }
    if (at != n) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    ps_lens_shot shot;
    uint32_t got = ps_lens_shot_parse(data, (uint32_t)size, &shot);
    (void)got;
    static uint8_t out[PS_LENS_OPCODES_MAX];
    ps_urational f = {28, 10};
    for (int scale = 1; scale <= 2; ++scale) {
        uint32_t w = 8256u * (uint32_t)scale, h = 5504u * (uint32_t)scale;
        lens_opcheck(out, ps_lens_opcode_list3_shot(0, &shot, w, h, f, out, sizeof out));
        const ps_lens_entry *lens = ps_lens_count() ? ps_lens_at((uint32_t)(size % ps_lens_count())) : 0;
        lens_opcheck(out, ps_lens_opcode_list3_shot(lens, &shot, w, h, f, out, sizeof out));
    }
    ps_dng_meta m;
    memset(&m, 0, sizeof m);
    m.width = 8256; m.height = 5504; m.fnumber = f;
    ps_lens_apply_shot(0, &shot, &m);
    lens_opcheck(m.opcode_list3, m.opcode_list3_bytes);
    return 0;
}
