/* SPDX-License-Identifier: MIT */
/*
 * Noise profile and noise caps of ps_align, without network or raw files (DESIGN.md "Noise
 * profile", "Cap of the alignment line", "Cap of the merge slope"; RESULTS.md "Alignment noise
 * cap", "Merge noise cap"). The real-data regression covers the same caps on downloaded raws
 * (scripts/realdata_regression.sh); this test keeps them covered in every build.
 *
 *   1. Profile: ps_noise_profile against the published values it cites (alpha = max(ISO, 64)
 *      / 228, read noise 1.77 DN at ISO 100, 4.69 at 320, 2.41 at 400 after the dual-gain step,
 *      8.22 at 1600), the larger variance between two settings, and the limits.
 *   2. Consistent burst (synthetic chart, 4 frames, noise of ISO 100, declared ISO 100): neither
 *      cap is used, the merge model is the fit.
 *   3. Inflated model (the same chart rendered with the noise of ISO 3200 but declared ISO 100,
 *      so the fitted model runs far above the profile, as texture made it on the K-3 III
 *      frames): the merge slope is capped at exactly 4 x the profile, beta is not, the fit
 *      before the cap is kept for diagnostics; the chart has enough texture that more than a
 *      quarter of the nodes pass with the line, so the alignment line is not capped, and every
 *      frame aligns within 0.1 px of the generator's displacement.
 *   4. Starved texture test (the chart blurred, PSF sigma 5 px, at 1/10 exposure, ISO 3200
 *      noise): declared ISO 3200, the line is the real noise and stays under 4 x the profile,
 *      too few nodes pass and no frame aligns (PS_ERR_ALIGN); declared ISO 100, the line is
 *      above 4 x the profile, the cap is used and every frame aligns. This is the K-3 III
 *      mechanism (0/3 -> 3/3) with a known cause; the accuracy bound is loose (0.6 px) because
 *      these samples really carry ISO 3200 noise, which the capped line understates.
 *   5. Model given in params: no profile, no cap.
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

typedef struct run_out {
    ps_state st;
    unsigned aligned;
    double worst_px;      /* largest centre displacement error against the truth, raw px */
} run_out;

static int null_rows(void *ctx, uint32_t y0, uint32_t rows, const uint16_t *rgb)
{
    (void)ctx; (void)y0; (void)rows; (void)rgb;
    return 0;
}

static void synth_small(synth_params *p, unsigned iso, double psf, double exposure)
{
    synth_default(p);
    p->raw_width = 1056;
    p->raw_height = 736;
    p->left = 16;
    p->top = 16;
    p->width = 1024;
    p->height = 704;
    p->frames = 4;
    p->iso = iso;
    p->seed = 3;
    if (psf > 0) p->psf_sigma_px = psf;
    if (exposure > 0) p->exposure = exposure;
}

/* Align (and merge, to run the whole job) with the given declared ISO and params tweak. */
static int run_core(burst *b, unsigned declared_iso, int given_model, run_out *r)
{
    ps_params p;
    ps_params_default(&p, PS_ALG_ADAPTIVE, 1);
    p.grid_step = 128;
    if (given_model) { p.noise_alpha_q16 = 40000; p.noise_beta_q8 = 2000; }
    static ps_job job;
    static ps_frame_info info[PS_MAX_FRAMES];
    memset(&job, 0, sizeof job);
    memcpy(info, b->info, sizeof info);
    for (unsigned n = 0; n < b->frames; ++n) info[n].iso = declared_iso;
    job.params = &p;
    job.frames = b->frames;
    job.info = info;
    burst_initial_guess(b, job.init_dx_q8, job.init_dy_q8);
    job.source = burst_source(b);
    job.sink.emit_rows = null_rows;
    size_t need = ps_job_memory(&p, b->frames, info);
    void *mem = malloc(need);
    if (!mem) return PS_ERR_MEMORY;
    ps_arena arena;
    ps_arena_init(&arena, mem, need);
    job.arena = &arena;
    int rc = ps_job_prepare(&job);
    if (rc == PS_OK) rc = ps_align(&job);
    if (rc == PS_OK) {
        r->st = *ps_job_state(&job);
        r->aligned = 0;
        r->worst_px = 0;
        const int32_t cx = (int32_t)(info[0].left + info[0].width / 2), cy = (int32_t)(info[0].top + info[0].height / 2);
        for (unsigned n = 1; n < b->frames; ++n) {
            if (!job.field[n].valid) continue;
            ++r->aligned;
            int32_t dx, dy;
            ps_field_eval(&job.field[n], cx, cy, &dx, &dy);
            double e = hypot((dx - b->truth_dx_q8[n]) / 256.0, (dy - b->truth_dy_q8[n]) / 256.0);
            if (e > r->worst_px) r->worst_px = e;
        }
        rc = ps_merge(&job);
    }
    free(mem);
    return rc;
}

static void test_profile(void)
{
    static const struct { uint32_t iso; double rn; } pts[] = {
        {64, 1.15}, {100, 1.77}, {320, 4.69}, {400, 2.41}, {1600, 8.22}, {6400, 25.99}, {102400, 401.71}};
    for (unsigned i = 0; i < sizeof pts / sizeof pts[0]; ++i) {
        uint32_t a, b;
        ps_noise_profile(pts[i].iso, &a, &b);
        double alpha = a / 65536.0, rn = sqrt(b / 256.0);
        double ae = fabs(alpha / ((pts[i].iso < 64 ? 64 : pts[i].iso) / 228.25) - 1.0);
        printf("profile ISO %6u: alpha %.4f, read noise %.2f DN (cited %.2f)\n", pts[i].iso, alpha, rn, pts[i].rn);
        CHECK(ae < 0.002, "ISO %u alpha %.5f", pts[i].iso, alpha);
        CHECK(fabs(rn / pts[i].rn - 1.0) < 0.01, "ISO %u read noise %.3f, cited %.2f", pts[i].iso, rn, pts[i].rn);
    }
    uint32_t a1, b1, a2, b2, a3, b3;
    ps_noise_profile(320, &a1, &b1);
    ps_noise_profile(360, &a2, &b2);   /* between 320 and 400: the larger variance (320) */
    ps_noise_profile(400, &a3, &b3);
    CHECK(b2 == b1 && b3 < b1, "dual-gain step: beta %u (320) %u (360) %u (400)", b1, b2, b3);
    ps_noise_profile(0, &a1, &b1);
    ps_noise_profile(100, &a2, &b2);
    CHECK(a1 == a2 && b1 == b2, "ISO 0 = ISO 100");
    ps_noise_profile(32, &a1, &b1);
    ps_noise_profile(64, &a2, &b2);
    CHECK(a1 == a2, "alpha flat below ISO 64");
    ps_noise_profile(1000000, &a1, &b1);
    ps_noise_profile(102400, &a2, &b2);
    CHECK(a1 == a2 && b1 == b2, "clamped at ISO 102400");
}

int main(void)
{
    char err[256];
    test_profile();

    synth_params p100, p3200, pweak;
    synth_small(&p100, 100, 0, 0);
    synth_small(&p3200, 3200, 0, 0);
    synth_small(&pweak, 3200, 5.0, 0.1);
    burst b100, b3200, bweak;
    synth_truth t100, t3200, tweak;
    if (synth_generate(&p100, 1, &b100, &t100, err, sizeof err) ||
        synth_generate(&p3200, 1, &b3200, &t3200, err, sizeof err) ||
        synth_generate(&pweak, 1, &bweak, &tweak, err, sizeof err)) {
        printf("FAIL synth_generate: %s\n", err);
        return 1;
    }
    uint32_t pa, pb;
    ps_noise_profile(100, &pa, &pb);

    run_out r;
    /* 2. consistent */
    int rc = run_core(&b100, 100, 0, &r);
    CHECK(rc == PS_OK, "consistent: status %d", rc);
    if (rc == PS_OK) {
        printf("consistent: fit alpha %.3f beta %.2f, merge alpha %.3f, profile alpha %.3f, align_capped %u "
               "noise_capped %u, aligned %u/3, worst %.3f px\n",
               r.st.noise_fit.alpha_q16 / 65536.0, r.st.noise_fit.beta_q8 / 256.0, r.st.noise.alpha_q16 / 65536.0,
               r.st.phys.alpha_q16 / 65536.0, r.st.align_capped, r.st.noise_capped, r.aligned, r.worst_px);
        CHECK(r.st.phys.alpha_q16 == pa && r.st.phys.beta_q8 == pb, "profile of the declared ISO");
        CHECK(!r.st.noise_capped && r.st.noise.alpha_q16 == r.st.noise_fit.alpha_q16, "consistent: merge cap unused");
        CHECK(!r.st.align_capped, "consistent: alignment cap unused");
        CHECK(r.aligned == 3 && r.worst_px < 0.1, "consistent: aligned %u, worst %.3f px", r.aligned, r.worst_px);
    }
    /* 3. inflated */
    rc = run_core(&b3200, 100, 0, &r);
    CHECK(rc == PS_OK, "inflated: status %d", rc);
    if (rc == PS_OK) {
        printf("inflated:   fit alpha %.3f beta %.2f, merge alpha %.3f, profile alpha %.3f, align_capped %u "
               "noise_capped %u, aligned %u/3, worst %.3f px\n",
               r.st.noise_fit.alpha_q16 / 65536.0, r.st.noise_fit.beta_q8 / 256.0, r.st.noise.alpha_q16 / 65536.0,
               r.st.phys.alpha_q16 / 65536.0, r.st.align_capped, r.st.noise_capped, r.aligned, r.worst_px);
        CHECK(r.st.noise_fit.alpha_q16 > 4u * pa, "inflated: fit alpha above 4 x profile");
        CHECK(r.st.noise_capped && r.st.noise.alpha_q16 == 4u * pa, "inflated: merge alpha capped at 4 x profile");
        CHECK(r.st.noise.beta_q8 == r.st.noise_fit.beta_q8, "inflated: beta not capped");
        CHECK(!r.st.align_capped, "inflated: alignment line not capped (enough nodes pass)");
        CHECK(r.aligned == 3 && r.worst_px < 0.1, "inflated: aligned %u, worst %.3f px", r.aligned, r.worst_px);
    }
    /* 4. starved texture test */
    rc = run_core(&bweak, 3200, 0, &r);
    printf("starved, declared ISO 3200: status %d\n", rc);
    CHECK(rc == PS_ERR_ALIGN, "starved, declared ISO 3200: status %d, expected no frame aligned", rc);
    rc = run_core(&bweak, 100, 0, &r);
    CHECK(rc == PS_OK, "starved, declared ISO 100: status %d", rc);
    if (rc == PS_OK) {
        printf("starved, declared ISO 100: align line alpha %.3f beta %.2f, profile alpha %.3f, align_capped %u "
               "noise_capped %u, aligned %u/3, worst %.3f px\n",
               r.st.align_noise.alpha_q16 / 65536.0, r.st.align_noise.beta_q8 / 256.0,
               r.st.phys.alpha_q16 / 65536.0, r.st.align_capped, r.st.noise_capped, r.aligned, r.worst_px);
        CHECK(r.st.align_capped && r.st.noise_capped, "starved: both caps used");
        CHECK(r.aligned == 3 && r.worst_px < 0.6, "starved: aligned %u, worst %.3f px", r.aligned, r.worst_px);
    }
    /* 5. model given */
    rc = run_core(&b3200, 100, 1, &r);
    CHECK(rc == PS_OK, "given: status %d", rc);
    if (rc == PS_OK) {
        CHECK(!r.st.phys.alpha_q16 && !r.st.phys.beta_q8 && !r.st.noise_capped && !r.st.align_capped,
              "given model: no profile, no cap");
        CHECK(r.st.noise.alpha_q16 == 40000u && r.st.noise.beta_q8 == 2000u, "given model used");
    }

    synth_truth_free(&t100);
    synth_truth_free(&t3200);
    synth_truth_free(&tweak);
    burst_free(&b100);
    burst_free(&b3200);
    burst_free(&bweak);
    if (failures) printf("%d failure(s)\n", failures);
    else printf("test_noise_cap: all checks passed\n");
    return failures ? 1 : 0;
}
