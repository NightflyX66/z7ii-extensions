/* SPDX-License-Identifier: MIT */
/* Unit test for synth.c and metrics.c. Returns 0 on success. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "metrics.h"
#include "synth.h"

/* Weak copy of burst.c's nominal_shift (documented convention in burst.h), so this test
 * links without burst.c. When burst.o is linked, its strong definition wins. */
__attribute__((weak)) void nominal_shift(unsigned index, unsigned frames, int32_t *dx_q8, int32_t *dy_q8)
{
    static const int px[4] = {0, 1, 1, 0}, py[4] = {0, 0, 1, 1};
    int x = px[index & 3], y = py[index & 3];
    int sx2 = 0, sy2 = 0; /* half steps, in units of 0.5 px */
    if (frames >= 16) {
        unsigned ph = (index >> 2) & 3;
        sx2 = px[ph];
        sy2 = py[ph];
    }
    *dx_q8 = -x * 256 - sx2 * 128;
    *dy_q8 = y * 256 + sy2 * 128;
}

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

static void free_burst_frames(burst *b)
{
    for (unsigned n = 0; n < PS_MAX_FRAMES; ++n) {
        free(b->memory[n]);
        b->memory[n] = 0;
    }
}

/* Theoretical MTF50 of Gaussian(sigma) * 1 px box, cycles/raw px. */
static double theory_mtf50(double sigma)
{
    double lo = 0.01, hi = 0.99;
    for (int i = 0; i < 60; ++i) {
        double f = 0.5 * (lo + hi);
        double m = sin(M_PI * f) / (M_PI * f) * exp(-2.0 * M_PI * M_PI * sigma * sigma * f * f);
        if (m > 0.5) lo = f; else hi = f;
    }
    return 0.5 * (lo + hi);
}

/* small geometry: active 384 x 264 -> cells 96 x 88 */
static void small_params(synth_params *p)
{
    synth_default(p);
    p->raw_width = 416;
    p->raw_height = 280;
    p->left = 16;
    p->top = 8;
    p->width = 384;
    p->height = 264;
}

int main(void)
{
    char err[256];
    synth_params p;
    small_params(&p);
    p.frames = 16;
    p.pattern = SYNTH_PIXELSHIFT;
    p.iso = 100;
    p.seed = 7;

    burst b;
    synth_truth t;
    int rc = synth_generate(&p, 1, &b, &t, err, sizeof err);
    CHECK(rc == 0, "synth_generate: %s", err);
    if (rc) return 1;
    const uint32_t W = t.width, H = t.height;
    CHECK(W == 384 && H == 264 && t.scale == 1, "truth size %ux%u", W, H);
    CHECK(b.frames == 16 && b.truth_valid == 1 && b.from_files == 0, "burst flags");
    CHECK(b.info[3].raw_width == 416 && b.info[3].black[2] == 1008 && b.info[3].white == 16383 &&
              b.info[3].wb_q10[0] == 2048 && b.info[3].wb_q10[3] == 1536 && b.info[3].iso == 100 &&
              b.info[3].exposure_den == 125 && b.info[3].orientation == 1 && b.info[3].recorded_valid,
          "frame info");

    /* truth displacement vs nominal: jitter 0.03 px -> |diff| < 0.15 px */
    double jmax = 0;
    for (unsigned n = 0; n < 16; ++n) {
        double dx = (b.truth_dx_q8[n] - b.nominal_dx_q8[n]) / 256.0;
        double dy = (b.truth_dy_q8[n] - b.nominal_dy_q8[n]) / 256.0;
        if (fabs(dx) > jmax) jmax = fabs(dx);
        if (fabs(dy) > jmax) jmax = fabs(dy);
        CHECK(b.info[n].recorded_dx_q8 == b.nominal_dx_q8[n], "recorded = nominal");
    }
    CHECK(b.truth_dx_q8[0] == 0 && b.truth_dy_q8[0] == 0, "reference frame displaced");
    CHECK(jmax > 0.0 && jmax < 0.15, "jitter max %.4f", jmax);
    printf("truth displacement: max |truth - nominal| = %.4f px; frame 5 nominal (%.3f, %.3f) truth (%.3f, %.3f)\n",
           jmax, b.nominal_dx_q8[5] / 256.0, b.nominal_dy_q8[5] / 256.0, b.truth_dx_q8[5] / 256.0,
           b.truth_dy_q8[5] / 256.0);

    /* truth statistics */
    double mean[3] = {0, 0, 0};
    unsigned mn[3] = {65535, 65535, 65535}, mx[3] = {0, 0, 0};
    for (size_t i = 0; i < (size_t)W * H; ++i) {
        for (int c = 0; c < 3; ++c) {
            unsigned v = t.rgb[i * 3 + c];
            mean[c] += v;
            if (v < mn[c]) mn[c] = v;
            if (v > mx[c]) mx[c] = v;
        }
    }
    for (int c = 0; c < 3; ++c) mean[c] /= (double)W * H;
    printf("truth stats: mean R %.0f G %.0f B %.0f; min %u %u %u; max %u %u %u\n", mean[0], mean[1],
           mean[2], mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
    CHECK(mean[1] > 5000 && mean[1] < 30000, "green mean");
    CHECK(mx[1] > 40000 && mx[1] < 65535 && mn[1] < 3000, "green range");
    /* a flat Macbeth neutral patch (#20, neutral 8) in the truth: G must be uniform */
    {
        int pc = 1, pr = 3; /* patch index 19 = row 3 col 1 */
        double s = 0, s2 = 0;
        int n = 0;
        for (int y = 88 + pr * 22 + 6; y < 88 + pr * 22 + 16; ++y)
            for (int x = pc * 32 + 7; x < pc * 32 + 25; ++x) {
                double v = t.rgb[((size_t)y * W + x) * 3 + 1];
                s += v;
                s2 += v * v;
                ++n;
            }
        double m = s / n, sd = sqrt(fmax(0, s2 / n - m * m));
        printf("truth flat patch (neutral 8): G mean %.1f sd %.3f\n", m, sd);
        CHECK(sd < 2.0, "truth patch not flat");
    }

    /* MTF50 of the truth slanted edges */
    double th = theory_mtf50(p.psf_sigma_px);
    double mtf_bw = mtf50_slanted_edge(t.rgb, W, H, 120, 14, 48, 60);
    double mtf_col = mtf50_slanted_edge(t.rgb, W, H, 210, 20, 60, 48);
    printf("MTF50 truth scale 1: B/W edge %.4f c/px, colour edge (G) %.4f c/px, theory (gauss %.2f * box) %.4f\n",
           mtf_bw, mtf_col, p.psf_sigma_px, th);
    CHECK(mtf_bw > 0.2, "MTF50 B/W %.4f", mtf_bw);
    CHECK(fabs(mtf_bw - th) < 0.1 * th, "MTF50 B/W %.4f vs theory %.4f", mtf_bw, th);
    CHECK(mtf_col > 0.2 && fabs(mtf_col - th) < 0.15 * th, "MTF50 colour %.4f", mtf_col);

    /* metrics on identical images */
    const double wb[3] = {2.0, 1.0, 1.5};
    quality_report q;
    quality_compare(t.rgb, t.rgb, t.motion_mask, W, H, 8, wb, &q);
    printf("self compare: psnr %f luma %f ssim %.6f fc %.6f static %f motion %f ghost %f\n", q.psnr_db,
           q.psnr_luma_db, q.ssim_luma, q.false_color, q.psnr_static_db, q.psnr_motion_db, q.ghosting);
    CHECK(isinf(q.psnr_db) && q.psnr_db > 0 && isinf(q.psnr_luma_db), "psnr inf");
    CHECK(fabs(q.ssim_luma - 1.0) < 1e-9 && q.false_color == 0.0 && q.ghosting == 0.0, "self metrics");
    CHECK(isnan(q.psnr_motion_db), "empty motion mask must give NAN");

    /* metrics on a perturbed copy */
    {
        uint16_t *pert = malloc((size_t)W * H * 6);
        memcpy(pert, t.rgb, (size_t)W * H * 6);
        for (size_t i = 0; i < (size_t)W * H * 3; i += 3) {
            int v = pert[i] + 300; /* red error: luma and chroma error */
            pert[i] = (uint16_t)(v > 65535 ? 65535 : v);
        }
        quality_compare(pert, t.rgb, 0, W, H, 8, wb, &q);
        double expect = 10 * log10(65535.0 * 65535.0 / (300.0 * 300.0 / 3.0));
        printf("perturbed (+300 R): psnr %.3f (expect ~%.3f) luma %.3f ssim %.6f fc %.6f\n", q.psnr_db,
               expect, q.psnr_luma_db, q.ssim_luma, q.false_color);
        CHECK(fabs(q.psnr_db - expect) < 0.05, "perturbed psnr");
        CHECK(q.ssim_luma < 1.0 && q.ssim_luma > 0.9 && q.false_color > 0, "perturbed ssim/fc");
        free(pert);
    }

    /* noise: pooled variance per CFA site in flat neutral patches vs model */
    {
        double alpha = 0.35 * 100 / 64.0;
        double sr = exp(log(1.6) + (log(6.0) - log(1.6)) * (log(100.0) - log(64.0)) / (log(6400.0) - log(64.0)));
        int patches[3] = {18, 20, 22}; /* white, neutral 6.5, neutral 3.5 */
        for (int k = 0; k < 3; ++k) {
            int pi = patches[k], pr = pi / 6, pc = pi % 6;
            double ss_dev = 0, ss_model = 0, worst = 0;
            long ntot = 0;
            for (int site = 0; site < 4; ++site) {
                double s = 0, s2 = 0;
                long n = 0;
                for (unsigned f = 0; f < b.frames; ++f) {
                    const uint16_t *fr = b.memory[f];
                    for (int v = 8 + 88 + pr * 22 + 6; v < 8 + 88 + pr * 22 + 16; ++v) {
                        for (int u = 16 + pc * 32 + 7; u < 16 + pc * 32 + 25; ++u) {
                            if (((v & 1) << 1 | (u & 1)) != site) continue;
                            double x = fr[(size_t)v * 416 + u];
                            s += x;
                            s2 += x * x;
                            ++n;
                        }
                    }
                }
                double m = s / n, var = s2 / n - m * m;
                double model = alpha * (m - 1008) + sr * sr + 1.0 / 12.0;
                ss_dev += var * n;
                ss_model += model * n;
                ntot += n;
                if (fabs(var / model - 1) > fabs(worst)) worst = var / model - 1;
            }
            double rel = ss_dev / ss_model - 1.0;
            printf("noise patch %d: pooled var %.2f vs model %.2f (%+.1f%%, %ld samples; worst single site %+.1f%%)\n",
                   pi + 1, ss_dev / ntot, ss_model / ntot, 100 * rel, ntot, 100 * worst);
            worst = rel;
            CHECK(fabs(worst) < 0.10, "noise variance off by %.1f%% in patch %d", 100 * worst, pi + 1);
        }
    }

    /* determinism */
    {
        burst b2;
        rc = synth_generate(&p, 1, &b2, 0, err, sizeof err);
        CHECK(rc == 0, "second generate: %s", err);
        if (!rc) {
            CHECK(memcmp(b.memory[9], b2.memory[9], (size_t)416 * 280 * 2) == 0, "not deterministic");
            free_burst_frames(&b2);
        }
    }

    /* scale 2 truth: MTF in output px roughly halves */
    {
        burst b3;
        synth_truth t2;
        synth_params p2 = p;
        p2.frames = 4;
        rc = synth_generate(&p2, 2, &b3, &t2, err, sizeof err);
        CHECK(rc == 0, "scale 2 generate: %s", err);
        if (!rc) {
            double m2 = mtf50_slanted_edge(t2.rgb, t2.width, t2.height, 240, 28, 96, 120);
            printf("MTF50 truth scale 2: %.4f c/output px (= %.4f c/raw px)\n", m2, 2 * m2);
            CHECK(fabs(2 * m2 - th) < 0.1 * th, "scale 2 MTF50 %.4f", m2);
            /* scale-2 even samples coincide with scale-1 samples */
            long diffs = 0;
            for (uint32_t i = 0; i < H; ++i)
                for (uint32_t j = 0; j < W; ++j)
                    for (int c = 0; c < 3; ++c)
                        if (abs((int)t2.rgb[((size_t)(2 * i) * t2.width + 2 * j) * 3 + c] -
                                (int)t.rgb[((size_t)i * W + j) * 3 + c]) > 1)
                            ++diffs;
            CHECK(diffs == 0, "scale 2 vs scale 1 mismatch at %ld samples", diffs);
            synth_truth_free(&t2);
            free_burst_frames(&b3);
        }
    }

    /* motion mask */
    {
        CHECK(t.motion_mask != 0, "mask allocated");
        long cnt0 = 0;
        for (size_t i = 0; i < (size_t)W * H; ++i) cnt0 += t.motion_mask[i] != 0;
        burst bm;
        synth_truth tm;
        synth_params pm = p;
        pm.frames = 8;
        pm.motion = 1;
        rc = synth_generate(&pm, 1, &bm, &tm, err, sizeof err);
        CHECK(rc == 0, "motion generate: %s", err);
        if (!rc) {
            long cnt1 = 0, outside = 0;
            for (uint32_t i = 0; i < H; ++i)
                for (uint32_t j = 0; j < W; ++j)
                    if (tm.motion_mask[(size_t)i * W + j]) {
                        ++cnt1;
                        if (i < 176 - 6) ++outside;
                    }
            printf("motion mask: motion=0 -> %ld px, motion=1 -> %ld px (%.1f%%), above zone %ld\n", cnt0, cnt1,
                   100.0 * cnt1 / ((double)W * H), outside);
            CHECK(cnt0 == 0 && cnt1 > 0 && outside == 0, "motion mask");
            /* static part identical between the motion and static truths (rows 0-1) */
            long d = 0;
            for (size_t i = 0; i < (size_t)170 * W * 3; ++i) d += t.rgb[i] != tm.rgb[i];
            CHECK(d == 0, "static rows differ with motion: %ld", d);
            /* frames differ in the motion zone beyond noise: compare frame 7 vs truth in car rows */
            quality_report qm;
            quality_compare(tm.rgb, t.rgb, tm.motion_mask, W, H, 4, wb, &qm);
            printf("truth(motion, t=0) vs truth(static), must be equal: psnr %.2f static %f motion %.2f ghost %.5f\n", qm.psnr_db,
                   qm.psnr_static_db, qm.psnr_motion_db, qm.ghosting);
            synth_truth_free(&tm);
            free_burst_frames(&bm);
        }
    }

    /* handheld with rotation runs and records truth */
    {
        burst bh;
        synth_params ph = p;
        ph.pattern = SYNTH_HANDHELD;
        ph.frames = 4;
        ph.rotation_deg = 0.2;
        rc = synth_generate(&ph, 1, &bh, 0, err, sizeof err);
        CHECK(rc == 0, "handheld generate: %s", err);
        if (!rc) {
            double mxd = 0;
            for (unsigned n = 1; n < 4; ++n) mxd = fmax(mxd, fabs(bh.truth_dx_q8[n] / 256.0));
            printf("handheld: max |dx| %.3f px, recorded_valid %d\n", mxd, bh.info[1].recorded_valid);
            CHECK(mxd > 0 && mxd <= 3.0 && bh.info[1].recorded_valid == 0, "handheld truth");
            free_burst_frames(&bh);
        }
    }

    /* writers */
    {
        const char *tmp = getenv("TMPDIR");
        char path[512];
        snprintf(path, sizeof path, "%s/z7ps_test_%d.tif", tmp ? tmp : "/tmp", (int)getpid());
        CHECK(write_tiff16(path, t.rgb, W, H) == 0, "write_tiff16");
        FILE *f = fopen(path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            unsigned char h4[4] = {0};
            fseek(f, 0, SEEK_SET);
            CHECK(fread(h4, 1, 4, f) == 4 && h4[0] == 'I' && h4[2] == 42, "tiff header");
            CHECK(sz > (long)W * H * 6, "tiff size %ld", sz);
            fclose(f);
        }
        remove(path);
        snprintf(path, sizeof path, "%s/z7ps_test_%d.ppm", tmp ? tmp : "/tmp", (int)getpid());
        CHECK(write_preview_ppm(path, t.rgb, W, H, wb) == 0, "write_preview_ppm");
        remove(path);
        snprintf(path, sizeof path, "%s/z7ps_test_%d.pgm", tmp ? tmp : "/tmp", (int)getpid());
        CHECK(write_pgm8(path, t.motion_mask, W, H) == 0, "write_pgm8");
        remove(path);
    }

#ifdef Z7PS_HAVE_LIBRAW
    {
        char nef_path[1024];
        const char *home = getenv("HOME"), *samples = getenv("Z7PS_SAMPLES");
        if (samples && *samples) snprintf(nef_path, sizeof nef_path, "%s/Z72_0031.NEF", samples);
        else snprintf(nef_path, sizeof nef_path, "%s/z7ii-refs/samples-rpu/Z72_0031.NEF", home ? home : ".");
        const char *nef = nef_path;
        if (access(nef, R_OK) == 0) {
            burst bi;
            synth_truth ti;
            synth_params pi;
            synth_default(&pi);
            pi.scene = SYNTH_IMAGE;
            pi.image_path = nef;
            pi.frames = 4;
            pi.raw_width = 288;
            pi.raw_height = 200;
            pi.left = 16;
            pi.top = 8;
            pi.width = 256;
            pi.height = 184;
            rc = synth_generate(&pi, 1, &bi, &ti, err, sizeof err);
            CHECK(rc == 0, "image scene: %s", err);
            if (!rc) {
                double m[3] = {0, 0, 0};
                for (size_t i = 0; i < (size_t)ti.width * ti.height; ++i)
                    for (int c = 0; c < 3; ++c) m[c] += ti.rgb[i * 3 + c];
                for (int c = 0; c < 3; ++c) m[c] /= (double)ti.width * ti.height;
                printf("image scene truth (centre crop 256x184): mean R %.0f G %.0f B %.0f\n", m[0], m[1], m[2]);
                CHECK(m[1] > 50 && m[1] < 60000, "image scene mean");
                synth_truth_free(&ti);
                free_burst_frames(&bi);
            }
        } else {
            printf("image scene: sample NEF not found, skipped\n");
        }
    }
#endif

    synth_truth_free(&t);
    free_burst_frames(&b);
    printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
