/* SPDX-License-Identifier: MIT */
/*
 * ICA near the green-quad Nyquist limit (finding F11 of docs/advanced-pixel-shift/PRIOR_ART.md).
 *
 * The inverse-compositional Lucas-Kanade refinement of ps_align stops when a step is below
 * 1/256 quad px or after ica_iterations steps; unlike OpenCV's LK it has no rule for a step
 * that reverses the previous one. On a texture whose period is close to two quad px (four raw
 * px) the linearised step can overshoot and alternate, and the node then ends wherever the last
 * iteration left it. This test renders such textures and checks the outcome that matters: no
 * frame is accepted with a centre displacement far from the truth.
 *
 * Scenes: the synthetic chart burst of synth.c (4 frames, pixel-shift pattern with a sub-pixel
 * IBIS error of 0.03 px per axis, ISO 100), with the central half of the scene (512 x 352 px,
 * fixed in scene coordinates) replaced by two crossed gratings,
 * cos(2 pi (x cos t + y sin t) / P) and the same at t + 90 degrees with period 1.05 P,
 * P = 4.2, 4.4, 4.8 and 5.6 raw px (2.1 to 2.8 quad px; the green-quad Nyquist period is
 * 4 raw px) at 0, 30 and 60 degrees, rendered here at each frame's true displacement through a 1 px
 * box aperture with Poisson-Gaussian noise of ISO 100 (alpha 0.44, read noise 1.8 DN).
 * Checks per case and mode (fast, adaptive, handheld): every frame other than the reference
 * aligns, or is rejected, with its centre displacement within 0.15 px of the truth; in
 * handheld (local field) the accepted nodes on the grating are within 0.5 px of the truth.
 * Returns 0 on success.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "burst.h"
#include "ps_core.h"
#include "ps_internal.h"
#include "synth.h"

static int failures = 0;
#define CHECK(cond, ...)                                                                   \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            ++failures;                                                                    \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                    \
            printf(__VA_ARGS__);                                                           \
            printf("\n");                                                                  \
        }                                                                                  \
    } while (0)

static uint64_t rng = 0x5851f42d4c957f2dull;
static double uni(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return ((double)(rng >> 11) + 0.5) * (1.0 / 9007199254740992.0);
}
static double gauss(void) { return sqrt(-2.0 * log(uni())) * cos(6.283185307179586 * uni()); }

/* Mean of cos(2 pi (k . q) + ph) over the unit pixel centred on q: cos(...) sinc(kx) sinc(ky). */
static double sinc1(double a) { return fabs(a) < 1e-12 ? 1.0 : sin(M_PI * a) / (M_PI * a); }

typedef struct scene_t { double kx, ky, ph; } scene_t;

/* the grating area, scene coordinates (raw px) */
enum { GX0 = 16 + 256, GY0 = 16 + 176, GX1 = GX0 + 512, GY1 = GY0 + 352 };

/* Two crossed gratings (a single one has no texture across its lines and gives no node): the
 * second one at +90 degrees with a 5 % longer period. */
static double scene_px(const scene_t *s, double x, double y)
{
    double ux = -s->ky / 1.05, uy = s->kx / 1.05;
    double g1 = cos(6.283185307179586 * (s->kx * x + s->ky * y) + s->ph) * sinc1(s->kx) * sinc1(s->ky);
    double g2 = cos(6.283185307179586 * (ux * x + uy * y) + 0.3) * sinc1(ux) * sinc1(uy);
    return 4500.0 + 1500.0 * (g1 + g2);
}

/* Replace the grating area of every frame (frame n pixel (u, v) shows scene (u, v) - d_n). */
static void render(burst *b, const scene_t *s)
{
    const ps_frame_info *in = &b->info[0];
    for (unsigned n = 0; n < b->frames; ++n) {
        double dx = b->truth_dx_q8[n] / 256.0, dy = b->truth_dy_q8[n] / 256.0;
        uint16_t *f = b->memory[n];
        for (uint32_t v = 0; v < in->raw_height; ++v)
            for (uint32_t u = 0; u < in->raw_width; ++u) {
                double sx = u - dx, sy = v - dy;
                if (sx < GX0 || sx >= GX1 || sy < GY0 || sy >= GY1) continue;
                double x = scene_px(s, sx, sy);
                double o = in->black[0] + x + gauss() * sqrt(0.44 * x + 3.2);
                f[(size_t)v * in->raw_width + u] = (uint16_t)(o < 0 ? 0 : o > 16383 ? 16383 : o + 0.5);
            }
    }
}

static int run(burst *b, enum ps_algorithm alg, unsigned *aligned, double *worst, unsigned nodes[PS_MAX_FRAMES],
               double *node_worst, unsigned *grating_nodes)
{
    ps_params p;
    ps_params_default(&p, alg, 1);
    p.grid_step = 128;
    static ps_job job;
    memset(&job, 0, sizeof job);
    job.params = &p;
    job.frames = b->frames;
    job.info = b->info;
    burst_initial_guess(b, job.init_dx_q8, job.init_dy_q8);
    job.source = burst_source(b);
    size_t need = ps_job_memory(&p, b->frames, b->info);
    void *mem = malloc(need);
    if (!mem) return PS_ERR_MEMORY;
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    int rc = ps_job_prepare(&job);
    if (rc == PS_OK) rc = ps_align(&job);
    *aligned = 0;
    *worst = 0;
    *node_worst = 0;
    *grating_nodes = 0;
    const ps_frame_info *in = &b->info[0];
    const int32_t cx = (int32_t)(in->left + in->width / 2), cy = (int32_t)(in->top + in->height / 2);
    for (unsigned n = 1; rc == PS_OK && n < b->frames; ++n) {
        nodes[n] = job.align_stats[n].nodes_accepted;
        if (!job.field[n].valid) continue;
        ++*aligned;
        int32_t dx, dy;
        ps_field_eval(&job.field[n], cx, cy, &dx, &dy);
        double e = hypot((dx - b->truth_dx_q8[n]) / 256.0, (dy - b->truth_dy_q8[n]) / 256.0);
        if (e > *worst) *worst = e;
        const ps_field *fl = &job.field[n];
        for (uint32_t j = 0; j < fl->nodes_y; ++j)
            for (uint32_t i = 0; i < fl->nodes_x; ++i) {
                uint32_t k = j * fl->nodes_x + i, x = in->left + i * fl->step, y = in->top + j * fl->step;
                if (!fl->confidence[k] || x < GX0 + 64 || x >= GX1 - 64 || y < GY0 + 64 || y >= GY1 - 64) continue;
                double en = hypot((fl->dx_q8[k] - b->truth_dx_q8[n]) / 256.0, (fl->dy_q8[k] - b->truth_dy_q8[n]) / 256.0);
                ++*grating_nodes;
                if (en > *node_worst) *node_worst = en;
            }
    }
    free(mem);
    return rc;
}

int main(void)
{
    char err[256];
    synth_params sp;
    synth_default(&sp);  /* chart scene, pixel-shift pattern */
    sp.raw_width = 1056; sp.raw_height = 736; sp.left = 16; sp.top = 16; sp.width = 1024; sp.height = 704;
    sp.frames = 4;
    sp.iso = 100;
    sp.seed = 5;
    burst b;
    if (synth_generate(&sp, 1, &b, 0, err, sizeof err)) { printf("FAIL synth_generate: %s\n", err); return 1; }

    static const double periods[] = {4.2, 4.4, 4.8, 5.6}, angles[] = {0.0, 30.0, 60.0};
    static const enum ps_algorithm algs[3] = {PS_ALG_FAST, PS_ALG_ADAPTIVE, PS_ALG_HANDHELD};
    static const char *names[3] = {"fast", "adaptive", "handheld"};
    unsigned total = 0, accepted = 0;
    double worst_all = 0;
    for (unsigned pi = 0; pi < sizeof periods / sizeof *periods; ++pi)
        for (unsigned ai = 0; ai < sizeof angles / sizeof *angles; ++ai) {
            double t = angles[ai] * M_PI / 180.0;
            scene_t s = {cos(t) / periods[pi], sin(t) / periods[pi], 0.7};
            render(&b, &s);
            for (int a = 0; a < 3; ++a) {
                unsigned aligned = 0, nodes[PS_MAX_FRAMES] = {0}, gn = 0;
                double worst = 0, nworst = 0;
                int rc = run(&b, algs[a], &aligned, &worst, nodes, &nworst, &gn);
                CHECK(rc == PS_OK || rc == PS_ERR_ALIGN, "P %.1f, %g deg, %s: status %d", periods[pi], angles[ai],
                      names[a], rc);
                printf("P %.1f px %2.0f deg %-8s: aligned %u/3, worst %.3f px, nodes %u %u %u; grating nodes kept %u, "
                       "worst %.3f px\n", periods[pi], angles[ai], names[a], aligned, worst, nodes[1], nodes[2], nodes[3],
                       gn, nworst);
                if (algs[a] == PS_ALG_HANDHELD)
                    CHECK(nworst < 0.5, "P %.1f, %g deg: a grating node kept %.3f px from the truth", periods[pi],
                          angles[ai], nworst);
                CHECK(worst < 0.15, "P %.1f, %g deg, %s: a frame aligned %.3f px from the truth", periods[pi],
                      angles[ai], names[a], worst);
                total += 3;
                (void)gn;
                accepted += aligned;
                if (worst > worst_all) worst_all = worst;
            }
        }
    printf("ICA near Nyquist: %u of %u frames aligned, worst accepted %.3f px\n", accepted, total, worst_all);
    burst_free(&b);
    if (failures) printf("%d failure(s)\n", failures);
    else printf("test_ica_oscillation: all checks passed\n");
    return failures ? 1 : 0;
}
