/* SPDX-License-Identifier: MIT */
/*
 * test_placement: the check for displaced frames of the standard camera formats
 * (extensions/plugins/pixel_merge/placement.h, compiled from there) on analytic scenes.
 *
 *  1. Every frame of a 4 and 16-shot series at its nominal position, on scenes with detail in
 *     every direction, straight edges and stripes at several angles, plain noise and a
 *     brightness change: no frame may be reported.
 *  2. The same with the right 3/8 of the picture moved, as by a curtain: none reported.
 *  3. The same frames one to three raw pixels away: all reported on a textured scene, and on
 *     straight edges when the shift crosses them.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MERGE_RAW_WIDTH = 8288, MERGE_LEFT = 16, MERGE_TOP = 8 };
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wconversion"
#include "../../../extensions/plugins/pixel_merge/alignment.h"
#include "../../../extensions/plugins/pixel_merge/placement.h"
#pragma GCC diagnostic pop

enum scene { TEXTURE, SOFT, EDGES, STRIPES, FLAT, ROOFLINE };
struct view { enum scene scene; double angle, noise, gain; };
static double curtain;   /* how far the right 3/8 of the picture moved, raw px */

static uint64_t rng = 88172645463325252ull;
static double uniform(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (double)(rng >> 11) / 9007199254740992.0;
}
static double gaussian(void)
{
    double s = 0;
    for (int i = 0; i < 6; ++i) s += uniform();
    return (s - 3.0) * 1.41421356;
}

/* Smooth random field, about `size` px per feature. */
static double hash2(int x, int y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (double)((h ^ (h >> 16)) & 0xffffu) / 65535.0;
}
static double field(double x, double y, double size)
{
    x /= size; y /= size;
    int ix = (int)floor(x), iy = (int)floor(y);
    double fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    return (hash2(ix, iy) * (1 - fx) + hash2(ix + 1, iy) * fx) * (1 - fy) +
           (hash2(ix, iy + 1) * (1 - fx) + hash2(ix + 1, iy + 1) * fx) * fy;
}
static double radiance(const struct view *v, double x, double y)
{
    double u = x * cos(v->angle) + y * sin(v->angle);
    switch (v->scene) {
    case TEXTURE: return 1500 + 2500 * field(x, y, 3) + 1500 * field(x, y, 11);
    case SOFT: return 1500 + 3000 * field(x, y, 9);
    case EDGES: {   /* a step every 20 px, blurred by about 0.6 px */
        double d = u - 20 * floor(u / 20);
        double rise = 0.5 * (1 + erf((d - 5) / 0.85)), fall = 0.5 * (1 + erf((d - 15) / 0.85));
        return 1500 + 3000 * (rise - fall);
    }
    case STRIPES: return 2500 + 1000 * sin(u * 2 * 3.14159265358979 / 3);
    case ROOFLINE:  /* one sharp horizontal edge just beside a probe row, little else to see */
        return (y < MERGE_TOP + 20 * MERGE_ROWS + 3.6 ? 6000 : 1500) + 60 * field(x, y, 9);
    default: return 2500;
    }
}

static unsigned short raw[MERGE_ROWS * MERGE_RAW_WIDTH];
static int reference[MERGE_PROBE_BANDS * MERGE_PLACE_BAND];

/* Only the columns around the probe points are filled; the rest would read as 0. */
static void band(const struct view *v, unsigned b, double ox, double oy, int is_reference)
{
    memset(raw, 0, sizeof raw);
    for (int r = 0; r < MERGE_ROWS; ++r)
        for (int n = 0; n < MERGE_PLACE_POINTS; ++n)
            for (int k = -6; k <= 6; ++k) {
                int c = MERGE_LEFT + 17 + 32 * n + k;
                double cx = !is_reference && n >= MERGE_PLACE_POINTS * 5 / 8 ? curtain : 0;
                double s = radiance(v, c - ox - cx, MERGE_TOP + (int)b * MERGE_ROWS + r - oy);
                if (!((r + c) & 1)) s *= r & 1 ? 0.7 : 0.5;   /* RGGB, a warm grey */
                s = s * (is_reference ? 1 : v->gain) + v->noise * gaussian();
                raw[r * MERGE_RAW_WIDTH + c] = (unsigned short)(s < 0 ? 0 : s > 16383 ? 16383 : s);
            }
}
static void take_reference(const struct view *v)
{
    for (unsigned b = 0; b < MERGE_PROBE_BANDS; ++b) {
        band(v, b, 0, 0, 1);
        merge_place_band(raw, reference + b * MERGE_PLACE_BAND, 0);
    }
}
/* The frame at `nominal` taken (ex, ey) raw px away from it. */
static int displaced(const struct view *v, struct merge_offset nominal, double ex, double ey)
{
    memset(merge_places, 0, sizeof merge_places);
    for (unsigned b = 0; b < MERGE_PROBE_BANDS; ++b) {
        band(v, b, nominal.x / 16.0 + ex, nominal.y / 16.0 + ey, 0);
        merge_place_band(raw, reference + b * MERGE_PLACE_BAND, &nominal);
    }
    return merge_place_displaced();
}

int main(void)
{
    static const struct { const char *name; struct view v; } scenes[] = {
        {"texture", {TEXTURE, 0, 15, 1}},          {"texture, 5% brighter", {TEXTURE, 0, 15, 1.05}},
        {"texture, heavy noise", {TEXTURE, 0, 300, 1}}, {"soft detail", {SOFT, 0, 15, 1}},
        {"vertical edges", {EDGES, 0, 10, 1}},     {"edges at 3 degrees", {EDGES, 0.0524, 10, 1}},
        {"edges at 10 degrees", {EDGES, 0.1745, 10, 1}}, {"edges at 45 degrees", {EDGES, 0.7854, 10, 1}},
        {"horizontal edges", {EDGES, 1.5708, 10, 1}}, {"vertical stripes", {STRIPES, 0, 10, 1}},
        {"horizontal stripes", {STRIPES, 1.5708, 10, 1}}, {"stripes at 45 degrees", {STRIPES, 0.7854, 10, 1}},
        {"one sharp edge", {ROOFLINE, 0, 4, 1}},
        {"flat, noise only", {FLAT, 0, 30, 1}},
    };
    static const double errors[][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {2, 0}, {0, -2}, {3, 3}};
    unsigned bad = 0;
    for (unsigned s = 0; s < sizeof scenes / sizeof *scenes; ++s) {
        const struct view *v = &scenes[s].v;
        unsigned alarms = 0, moving = 0, frames = 0, missed = 0, moved = 0;
        take_reference(v);
        for (unsigned scale = 1; scale <= 2; ++scale)
            for (unsigned f = 1; f < (scale == 2 ? 16u : 4u); ++f) {
                struct merge_alignment plan = merge_nominal(f, scale);
                struct merge_offset nominal = merge_nominal_offset(&plan);
                ++frames;
                alarms += (unsigned)displaced(v, nominal, 0, 0);
                curtain = f & 1 ? 1 : -1.5;
                moving += (unsigned)displaced(v, nominal, 0, 0);
                curtain = 0;
                const int vertical = v->scene == EDGES && v->angle == 0, horizontal = v->scene == EDGES && v->angle > 1.5;
                if (scale == 1 || (s && !vertical && !horizontal)) continue;
                for (unsigned e = 0; e < sizeof errors / sizeof *errors; ++e) {
                    if ((vertical && !errors[e][0]) || (horizontal && !errors[e][1])) continue;
                    ++moved;
                    missed += !displaced(v, nominal, errors[e][0], errors[e][1]);
                }
            }
        printf("%-24s in place: %u, with a curtain: %u of %u reported; displaced: %u of %u missed\n", scenes[s].name, alarms,
               moving, frames, missed, moved);
        bad += alarms + moving + missed;
    }
    printf(bad ? "FAILED\n" : "OK\n");
    return bad != 0;
}
