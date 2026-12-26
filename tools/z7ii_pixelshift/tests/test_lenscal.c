/* SPDX-License-Identifier: MIT */
/* Tests for src/lenscal.c on synthetic Nikon Z 7II raw frames with known lens defects.
 *
 * Every frame has the Z 7II NEF geometry (raw 8288 x 5520, active 8256 x 5504 at left 16 /
 * top 8, RGGB, black 1008, white 16383) and shot + read noise. Truth values:
 *   vignetting  Lensfun pa k = -0.7180 0.2649 -0.1015 (about 1.2 EV at the corner) times a
 *               3 % illumination gradient;
 *   TCA         linear kr = 1.00030, kb = 0.99960, and poly3 vr 1.0002 cr 0.0002 br -0.0001;
 *   distortion  ptlens a = 0.03431 b = -0.11264 c = 0.09647 (the Lensfun Viltrox 14 mm).
 * The vignetting frame is also written into a real Z 7II NEF container (copy of the CC0
 * sample ~/z7ii-refs/samples-rpu/Z72_0031.NEF with the raw strip replaced, deleted after
 * use) and read back through nef_io. The Lensfun XML written by lc_write_xml is fed to
 * scripts/gen_lens_table.py. */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "lenscal.h"
#include "nef_io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

enum { RW = 8288, RH = 5520, LEFT = 16, TOP = 8, W = 8256, H = 5504, BLACK = 1008, WHITE = 16383 };

static ps_frame_info z7ii_info(void)
{
    ps_frame_info fi;
    memset(&fi, 0, sizeof fi);
    fi.raw_width = RW; fi.raw_height = RH;
    fi.left = LEFT; fi.top = TOP; fi.width = W; fi.height = H;
    for (int i = 0; i < 4; ++i) fi.black[i] = BLACK;
    fi.white = WHITE;
    return fi;
}

/* Deterministic Gaussian noise (xorshift + Box-Muller). */
static uint64_t g_rng = 0x9e3779b97f4a7c15ull;
static double urand(void)
{
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return ((g_rng >> 11) + 0.5) * (1.0 / 9007199254740992.0);
}
static double grand(void)
{
    return sqrt(-2.0 * log(urand())) * cos(6.283185307179586 * urand());
}

/* scene(colour 0/1/2, active x, active y) -> linear DN above black */
typedef double (*scene_fn)(int c, double x, double y, const void *ctx);

static uint16_t *render(scene_fn fn, const void *ctx)
{
    uint16_t *raw = malloc((size_t)RW * RH * 2);
    if (!raw) return 0;
    for (size_t i = 0; i < (size_t)RW * RH; ++i) raw[i] = BLACK;
    for (int y = 0; y < H; ++y) {
        uint16_t *row = raw + (size_t)(y + TOP) * RW + LEFT;
        for (int x = 0; x < W; ++x) {
            int c = (y & 1) ? ((x & 1) ? 2 : 1) : ((x & 1) ? 1 : 0);
            double s = fn(c, x, y, ctx);
            s += grand() * sqrt(4.0 + 0.4 * (s > 0 ? s : 0));
            double v = BLACK + s + 0.5;
            row[x] = (uint16_t)(v < 0 ? 0 : v > WHITE ? WHITE : v);
        }
    }
    return raw;
}

static const double CX = (W - 1) * 0.5, CY = (H - 1) * 0.5;
static double hd(void) { return 0.5 * hypot(W, H); }
static double hs(void) { return hypot(W, H) / sqrt(13.0); }

/* ------------------------------------------------------------------ vignetting */

typedef struct vig_truth { double k[3], level, gx, gy; } vig_truth;

static double vig_V(const double k[3], double r2) { return 1 + r2 * (k[0] + r2 * (k[1] + r2 * k[2])); }

static double vig_scene(int c, double x, double y, const void *ctx)
{
    const vig_truth *t = ctx;
    static const double gain[3] = {0.55, 1.0, 0.7};
    double X = (x - CX) / hd(), Y = (y - CY) / hd();
    return gain[c] * t->level * (1 + t->gx * X + t->gy * Y) * vig_V(t->k, X * X + Y * Y);
}

static void check_vignetting(const char *tag, const lc_vignetting *v, const vig_truth *t)
{
    double worst = 0;
    for (int i = 0; i <= 1000; ++i) {
        double r2 = (i / 1000.0) * (i / 1000.0);
        double e = fabs(vig_V(v->k, r2) / vig_V(t->k, r2) - 1);
        if (e > worst) worst = e;
    }
    double ev_true = -log2(vig_V(t->k, 1.0));
    printf("%s: pa k1 %.5f k2 %.5f k3 %.5f (truth %.4f %.4f %.4f), corner %.4f EV (truth %.4f), "
           "max |V/Vtrue - 1| %.2e, gradient %.4f %.4f (truth %.3f %.3f), %u/%u blocks, rms %.2e\n",
           tag, v->k[0], v->k[1], v->k[2], t->k[0], t->k[1], t->k[2], v->corner_ev, ev_true, worst,
           v->gx, v->gy, t->gx, t->gy, v->used, v->blocks, v->rms_rel);
    CHECK(worst < 1.5e-3, "%s: vignetting function off by %.2e", tag, worst);
    CHECK(fabs(v->corner_ev - ev_true) < 0.003, "%s: corner EV %.4f vs %.4f", tag, v->corner_ev, ev_true);
    CHECK(fabs(v->gx - t->gx) < 2e-3 && fabs(v->gy - t->gy) < 2e-3, "%s: gradient", tag);
}

static const char *env_or_home(const char *env, const char *sub, char *buf, size_t cap)
{
    const char *e = getenv(env), *home = getenv("HOME");
    if (e) snprintf(buf, cap, "%s", e);
    else if (home) snprintf(buf, cap, "%s/%s", home, sub);
    else buf[0] = 0;
    return buf;
}

static void test_vignetting(void)
{
    vig_truth t = {{-0.7180, 0.2649, -0.1015}, 9000.0, 0.03, -0.015};
    uint16_t *raw = render(vig_scene, &t);
    CHECK(raw != 0, "render");
    if (!raw) return;
    ps_frame_info fi = z7ii_info();
    lc_frame f;
    char err[256];
    CHECK(lc_frame_from_raw(raw, &fi, &f, err, sizeof err) == 0, "frame: %s", err);
    lc_vignetting v;
    CHECK(lc_fit_vignetting(&f, LC_G, 16, &v, err, sizeof err) == 0, "fit: %s", err);
    check_vignetting("vignetting (memory)", &v, &t);
    lc_frame_free(&f);

    /* Through a real Z 7II NEF container (packed 14-bit template). */
    char samples[400], work[400], tmpl[512], path[512];
    env_or_home("Z7PS_SAMPLES", "z7ii-refs/samples-rpu", samples, sizeof samples);
    env_or_home("Z7PS_WORK", "z7ii-refs/work", work, sizeof work);
    snprintf(tmpl, sizeof tmpl, "%s/Z72_0031.NEF", samples);
    struct stat st;
    if (stat(tmpl, &st) != 0) {
        printf("vignetting (NEF): template %s not found, skipped\n", tmpl);
        free(raw);
        return;
    }
    if (stat(work, &st) != 0) {
        const char *tmp = getenv("TMPDIR");
        snprintf(work, sizeof work, "%s", tmp ? tmp : "/tmp");
    }
    snprintf(path, sizeof path, "%s/lenscal_flat_test.NEF", work);
    int rc = nef_write_synthetic(tmpl, path, raw, 0, 0, 0, err, sizeof err);
    free(raw);
    CHECK(rc == 0, "nef_write_synthetic: %s", err);
    if (rc) return;
    nef_meta m;
    uint16_t *back = nef_load_full(path, &m, err, sizeof err);
    CHECK(back != 0, "nef_load_full: %s", err);
    if (back) {
        CHECK(!strcmp(m.model, "NIKON Z 7_2") && m.info.width == W && m.info.height == H &&
              m.info.left == LEFT && m.info.top == TOP && m.info.black[1] == BLACK && m.info.white == WHITE,
              "Z 7II geometry from the NEF: %s %ux%u @%u,%u black %u white %u", m.model, m.info.width,
              m.info.height, m.info.left, m.info.top, m.info.black[1], m.info.white);
        CHECK(lc_frame_from_raw(back, &m.info, &f, err, sizeof err) == 0, "frame: %s", err);
        CHECK(lc_fit_vignetting(&f, LC_G, 16, &v, err, sizeof err) == 0, "fit: %s", err);
        check_vignetting("vignetting (NEF)", &v, &t);
        lc_frame_free(&f);
        free(back);
    }
    remove(path);
}

/* ------------------------------------------------------------------ TCA */

typedef struct tca_truth { int poly3; double kr, kb, vr, cr, br, vb, cb, bb; } tca_truth;

static double checker(double x, double y)
{
    const double P = 72.0, k = 3.0;
    return 300.0 + 6000.0 * (0.5 + 0.5 * tanh(k * sin(6.283185307179586 * x / P) * sin(6.283185307179586 * y / P)));
}

/* Green radius whose red/blue image lands at radius r (Hugin units). */
static double tca_green_radius(const tca_truth *t, int c, double r)
{
    if (!t->poly3) return r / (c == 0 ? t->kr : t->kb);
    double v = c == 0 ? t->vr : t->vb, cc = c == 0 ? t->cr : t->cb, b = c == 0 ? t->br : t->bb, g = r;
    for (int i = 0; i < 30; ++i) {
        double f = g * (v + g * (cc + g * b)) - r, df = v + g * (2 * cc + 3 * g * b);
        g -= f / df;
    }
    return g;
}

static double tca_scene(int c, double x, double y, const void *ctx)
{
    const tca_truth *t = ctx;
    double dx = x - CX, dy = y - CY;
    if (c == 1) return checker(dx, dy);
    double r = hypot(dx, dy) / hs();
    double s = r > 0 ? tca_green_radius(t, c == 0 ? 0 : 1, r) / r : 1.0;
    return (c == 0 ? 0.6 : 0.8) * checker(dx * s, dy * s);
}

static void test_tca(int poly3)
{
    tca_truth t = {poly3, 1.00030, 0.99960, 1.0002, 0.0002, -0.0001, 0.9997, -0.0001, 0.00005};
    uint16_t *raw = render(tca_scene, &t);
    CHECK(raw != 0, "render");
    if (!raw) return;
    ps_frame_info fi = z7ii_info();
    lc_frame f;
    char err[256];
    CHECK(lc_frame_from_raw(raw, &fi, &f, err, sizeof err) == 0, "frame: %s", err);
    free(raw);
    lc_tca r;
    CHECK(lc_fit_tca(&f, 24, &r, err, sizeof err) == 0, "fit: %s", err);
    lc_frame_free(&f);
    /* Compare red/blue radius of the fitted model with the truth over the frame, in px. */
    double worst_lin[2] = {0, 0}, worst_poly[2] = {0, 0};
    for (int i = 1; i <= 1000; ++i) {
        double rg = hd() / hs() * i / 1000;   /* green radius, Hugin units, up to the corner */
        for (int c = 0; c < 2; ++c) {
            double v = c == 0 ? t.vr : t.vb, cc = c == 0 ? t.cr : t.cb, b = c == 0 ? t.br : t.bb;
            double truth = poly3 ? rg * (v + rg * (cc + rg * b)) : rg * (c == 0 ? t.kr : t.kb);
            double lin = rg * (c == 0 ? r.kr : r.kb);
            double pv = c == 0 ? r.vr : r.vb, pc = c == 0 ? r.cr : r.cb, pb = c == 0 ? r.br : r.bb;
            double pol = rg * (pv + rg * (pc + rg * pb));
            if (fabs(lin - truth) * hs() > worst_lin[c]) worst_lin[c] = fabs(lin - truth) * hs();
            if (fabs(pol - truth) * hs() > worst_poly[c]) worst_poly[c] = fabs(pol - truth) * hs();
        }
    }
    printf("TCA %s truth: kr %.7f kb %.7f | vr %.7f cr %.7f br %.7f vb %.7f cb %.7f bb %.7f "
           "(%u/%u tiles, rms %.3f/%.3f px, corner %.3f/%.3f px); max error: linear %.4f/%.4f px, "
           "poly3 %.4f/%.4f px\n", poly3 ? "poly3" : "linear", r.kr, r.kb, r.vr, r.cr, r.br, r.vb, r.cb, r.bb,
           r.tiles_r, r.tiles_b, r.rms_px_r, r.rms_px_b, r.corner_px_r, r.corner_px_b,
           worst_lin[0], worst_lin[1], worst_poly[0], worst_poly[1]);
    if (!poly3) {
        CHECK(fabs(r.kr - t.kr) < 5e-6 && fabs(r.kb - t.kb) < 5e-6, "linear kr %.7f kb %.7f", r.kr, r.kb);
        CHECK(worst_lin[0] < 0.03 && worst_lin[1] < 0.03, "linear model within 0.03 px");
        CHECK(worst_poly[0] < 0.05 && worst_poly[1] < 0.05, "poly3 on linear truth within 0.05 px");
    } else {
        CHECK(worst_poly[0] < 0.05 && worst_poly[1] < 0.05, "poly3 within 0.05 px");
    }
}

/* ------------------------------------------------------------------ distortion */

static const double PT_A = 0.03431, PT_B = -0.11264, PT_C = 0.09647;
enum { GRID = 400 };

/* distorted (recorded) position of an undistorted one, active pixels */
static void distort_pt(double ux, double uy, double *dx, double *dy)
{
    double x = ux - CX, y = uy - CY, r = hypot(x, y);
    double s = r > 0 ? lc_ptlens_distort_px(PT_A, PT_B, PT_C, r, W, H) / r : 1.0;
    *dx = CX + x * s;
    *dy = CY + y * s;
}

typedef struct dist_scene_ctx { int edges; } dist_scene_ctx;

static double dist_scene(int c, double x, double y, const void *ctx)
{
    const dist_scene_ctx *s = ctx;
    (void)c;
    double dx = x - CX, dy = y - CY, rd = hypot(dx, dy);
    double k = rd > 0 ? lc_ptlens_undistort_px(PT_A, PT_B, PT_C, rd, W, H) / rd : 1.0;
    double ux = dx * k + GRID / 2.0, uy = dy * k + GRID / 2.0;   /* grid lines at +-200 + 400 n */
    if (s->edges) {
        double ex = tanh(40.0 * sin(3.141592653589793 * ux / GRID)), ey = tanh(40.0 * sin(3.141592653589793 * uy / GRID));
        return 800.0 + 2500.0 * (2.0 + ex + ey);
    }
    double fx = ux - GRID * floor(ux / GRID + 0.5), fy = uy - GRID * floor(uy / GRID + 0.5);
    double line = fmax(exp(-fx * fx / (2 * 1.6 * 1.6)), exp(-fy * fy / (2 * 1.6 * 1.6)));
    return 8000.0 - 6500.0 * line;
}

/* Guide polylines: every grid line, 9 points along it, pushed off by up to 2.5 px. */
static void make_guides(lc_lines *g, int exact_points)
{
    memset(g, 0, sizeof *g);
    uint32_t line = 0;
    for (int dir = 0; dir < 2; ++dir) {
        for (int k = -11; k <= 11; ++k) {
            double off = GRID / 2.0 + GRID * k;          /* undistorted coordinate of the line */
            if (dir == 0 && fabs(off) > CX + 400) continue;
            if (dir == 1 && fabs(off) > CY + 400) continue;
            if (fabs(off) < 300) continue;               /* lines near the centre carry little */
            int any = 0;
            int npts = exact_points ? 40 : 9;
            for (int i = 0; i < npts; ++i) {
                double t = -1.0 + 2.0 * i / (npts - 1);
                double ux = dir == 0 ? CX + off : CX + t * (CX + 600);
                double uy = dir == 0 ? CY + t * (CY + 600) : CY + off;
                double px, py;
                distort_pt(ux, uy, &px, &py);
                if (px < 20 || py < 20 || px > W - 21 || py > H - 21) continue;
                if (!exact_points) {
                    double j = 2.5 * (urand() * 2 - 1);
                    if (dir == 0) px += j; else py += j;
                }
                lc_lines_add(g, line, px, py);
                any = 1;
            }
            if (any) ++line;
        }
    }
}

static double dist_worst_px(const lc_distortion *d)
{
    double worst = 0;
    for (int i = 0; i <= 1000; ++i) {
        double r = hd() * i / 1000;
        double e = fabs(lc_ptlens_distort_px(d->a, d->b, d->c, r, W, H) - lc_ptlens_distort_px(PT_A, PT_B, PT_C, r, W, H));
        if (e > worst) worst = e;
    }
    return worst;
}

static void test_distortion_points(void)
{
    lc_lines g;
    make_guides(&g, 1);
    lc_distortion d;
    char err[256];
    CHECK(lc_fit_distortion(&g, W, H, &d, err, sizeof err) == 0, "fit: %s", err);
    double worst = dist_worst_px(&d);
    printf("distortion (exact point lists): a %.7f b %.7f c %.7f (truth %.5f %.5f %.5f), %u lines %u points, "
           "rms %.2e px (before %.2f px), max radius error %.2e px, corner %.2f px\n", d.a, d.b, d.c,
           PT_A, PT_B, PT_C, d.lines, d.points, d.rms_px, d.rms0_px, worst, d.corner_px);
    CHECK(fabs(d.a - PT_A) < 1e-6 && fabs(d.b - PT_B) < 1e-6 && fabs(d.c - PT_C) < 1e-6, "coefficients");
    CHECK(worst < 1e-3, "radius error %.2e px", worst);
    lc_lines_free(&g);

    /* The text format: blank lines separate lines, '#' comments, "x y" or "x, y". */
    char work[400], path[512];
    const char *tmp = getenv("TMPDIR");
    snprintf(work, sizeof work, "%s", tmp ? tmp : "/tmp");
    snprintf(path, sizeof path, "%s/lenscal_points_test.txt", work);
    FILE *f = fopen(path, "w");
    CHECK(f != 0, "write %s", path);
    if (!f) return;
    fprintf(f, "# test\n10 20\n30, 40\n  # comment inside a line\n50\t60\n\n\n70 80\n90 100 # tail\n");
    fclose(f);
    lc_lines r;
    CHECK(lc_read_points(path, &r, err, sizeof err) == 0, "read: %s", err);
    CHECK(r.count == 2 && r.line[0].n == 3 && r.line[1].n == 2 && r.line[0].x[1] == 30 && r.line[0].y[2] == 60 &&
          r.line[1].y[1] == 100, "parsed %u lines", r.count);
    lc_lines_free(&r);
    remove(path);
}

static void test_distortion_image(int edges)
{
    dist_scene_ctx ctx = {edges};
    uint16_t *raw = render(dist_scene, &ctx);
    CHECK(raw != 0, "render");
    if (!raw) return;
    ps_frame_info fi = z7ii_info();
    lc_frame f;
    char err[256];
    CHECK(lc_frame_from_raw(raw, &fi, &f, err, sizeof err) == 0, "frame: %s", err);
    CHECK(lc_frame_add_green(&f, raw, &fi, err, sizeof err) == 0, "green: %s", err);
    free(raw);
    lc_lines g, pts;
    make_guides(&g, 0);
    CHECK(lc_refine_lines(&f, &g, edges ? LC_FEATURE_EDGE : LC_FEATURE_LINE, 8.0, 24.0, &pts, err, sizeof err) == 0,
          "refine: %s", err);
    lc_frame_free(&f);
    lc_distortion d;
    CHECK(lc_fit_distortion(&pts, W, H, &d, err, sizeof err) == 0, "fit: %s", err);
    double worst = dist_worst_px(&d);
    uint32_t npts = 0;
    for (uint32_t i = 0; i < pts.count; ++i) npts += pts.line[i].n;
    printf("distortion (image, %s, guides off by up to 2.5 px): a %.6f b %.6f c %.6f, %u lines %u/%u points "
           "(%u rejected), rms %.3f px (before %.2f px), max radius error %.3f px\n", edges ? "edges" : "thin lines",
           d.a, d.b, d.c, d.lines, d.points, npts, d.rejected, d.rms_px, d.rms0_px, worst);
    /* thin lines localise better than edges whose plateaus are crossed by the other grid edges */
    CHECK(worst < (edges ? 0.1 : 0.02), "radius error %.3f px", worst);
    CHECK(d.rms_px < (edges ? 0.2 : 0.1), "straightness rms %.3f px", d.rms_px);
    lc_lines_free(&g);
    lc_lines_free(&pts);
}

/* ------------------------------------------------------------------ XML -> gen_lens_table */

static void test_xml(void)
{
    lc_xml x;
    memset(&x, 0, sizeof x);
    x.maker = "Viltrox"; x.model = "Test & lenscal 20mm f/1.8 Z"; x.focal = 20;
    x.has_distortion = 1;
    x.distortion.a = PT_A; x.distortion.b = PT_B; x.distortion.c = PT_C;
    x.has_tca = 1;
    x.tca.kr = 1.0003; x.tca.kb = 0.9996;
    double ap[2] = {1.8, 5.6}, dist[2] = {10, 1000};
    lc_vignetting v[2];
    memset(v, 0, sizeof v);
    v[0].k[0] = -1.2; v[0].k[1] = 0.6; v[0].k[2] = -0.15;
    v[1].k[0] = -0.7; v[1].k[1] = 0.2; v[1].k[2] = -0.02;
    x.vignetting_count = 2; x.aperture = ap; x.vignetting = v;
    x.distance = dist; x.distance_count = 2;

    const char *tmp = getenv("TMPDIR");
    char xml[512], json[512], hdr[512], cmd[2048], out[4096];
    snprintf(xml, sizeof xml, "%s/lenscal_test.xml", tmp ? tmp : "/tmp");
    snprintf(json, sizeof json, "%s/lenscal_test.json", tmp ? tmp : "/tmp");
    snprintf(hdr, sizeof hdr, "%s/lenscal_test_db.h", tmp ? tmp : "/tmp");
    FILE *f = fopen(xml, "w");
    CHECK(f && lc_write_xml(f, &x) == 0, "xml");
    if (f) fclose(f);
    f = fopen(json, "w");
    if (f) {
        fprintf(f, "{\"lenses\": [{\"make\": \"Viltrox\", \"model\": \"Test lenscal 20mm\", \"match\": [\"Test lenscal 20mm\"],"
                   " \"lens_id\": 0, \"spec\": [\"20/1\", \"20/1\", \"18/10\", \"18/10\"],"
                   " \"lensfun_model\": \"Test & lenscal 20mm f/1.8 Z\"}]}\n");
        fclose(f);
    }
    snprintf(cmd, sizeof cmd, "python3 -I scripts/gen_lens_table.py --lenses '%s' --lensfun '%s' --output '%s' "
             "--symbol lenscal_test_db 2>&1", json, xml, hdr);
    FILE *p = popen(cmd, "r");
    size_t n = p ? fread(out, 1, sizeof out - 1, p) : 0;
    out[n] = 0;
    int rc = p ? pclose(p) : -1;
    printf("gen_lens_table on the lenscal XML (exit %d):\n%s", rc, out);
    if (rc == -1 || strstr(out, "not found") || strstr(out, "No such file")) {
        printf("python3 not available, skipped\n");
    } else {
        CHECK(rc == 0 && strstr(out, "WarpRectilinear2 (3 planes)") && strstr(out, "FixVignetteRadial at"),
              "generator accepts the lenscal XML");
    }
    FILE *h = fopen(xml, "r");
    if (h) {
        n = fread(out, 1, sizeof out - 1, h);
        out[n] = 0;
        fclose(h);
        CHECK(strstr(out, "<model>Test &amp; lenscal 20mm f/1.8 Z</model>") && strstr(out, "<mount>Nikon Z</mount>") &&
              strstr(out, "<cropfactor>1</cropfactor>") && strstr(out, "Nikon Z 7II") &&
              strstr(out, "aperture=\"5.6\" distance=\"1000\""), "XML content");
    }
    remove(xml); remove(json); remove(hdr);
}

/* Real photos: two frames of the same lens and aperture, each with its own non-radial light
 * field (linear + X Y + X^2 - Y^2) and a band of fine texture that the smooth mask must drop;
 * the joint fit shares k1..k3. */
typedef struct vig2_truth { vig_truth v; double qxy, qd; int texture; } vig2_truth;

static double vig2_scene(int c, double x, double y, const void *ctx)
{
    const vig2_truth *t = ctx;
    double X = (x - CX) / hd(), Y = (y - CY) / hd();
    double s = vig_scene(c, x, y, &t->v) * (1 + t->qxy * X * Y + t->qd * (X * X - Y * Y));
    if (t->texture && X < -0.35) {
        /* 40 % texture on a 24-pixel scale (a hash of the 24 x 24 cell) */
        unsigned h = (unsigned)((int)(x / 24) * 73856093u ^ (int)(y / 24) * 19349663u);
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
        s *= 0.8 + 0.4 * (double)(h & 1023u) / 1023.0;
    }
    return s;
}

static void test_vignetting_joint(void)
{
    vig2_truth t[2] = {{{{-0.7180, 0.2649, -0.1015}, 9000.0, 0.03, -0.20}, 0.06, -0.04, 1},
                       {{{-0.7180, 0.2649, -0.1015}, 6000.0, -0.10, 0.05}, -0.03, 0.05, 0}};
    lc_vig_blocks b;
    memset(&b, 0, sizeof b);
    char err[256];
    ps_frame_info fi = z7ii_info();
    for (int i = 0; i < 2; ++i) {
        uint16_t *raw = render(vig2_scene, &t[i]);
        CHECK(raw != 0, "render");
        if (!raw) return;
        lc_frame f;
        CHECK(lc_frame_from_raw(raw, &fi, &f, err, sizeof err) == 0, "frame: %s", err);
        free(raw);
        CHECK(lc_vig_add_frame(&b, &f, LC_G, 16, LC_VIG_SMOOTH, 0.005, err, sizeof err) == 0, "add: %s", err);
        lc_frame_free(&f);
    }
    lc_vignetting v;
    CHECK(lc_fit_vignetting_blocks(&b, 2, &v, err, sizeof err) == 0, "joint fit: %s", err);
    printf("joint smooth fit: %zu of %u blocks kept (textured band dropped)\n", b.n, b.measured);
    /* the band is 29 % of frame 0 (14.5 % of all blocks); frame edges are not used by the mask */
    CHECK(b.n < (size_t)(0.87 * b.measured) && b.n > (size_t)(0.8 * b.measured),
          "texture mask dropped the textured band (%zu of %u)", b.n, b.measured);
    vig_truth tv = t[0].v;
    tv.gx = v.gx; tv.gy = v.gy;   /* gradients checked below, per frame 0 */
    check_vignetting("vignetting (2 frames, smooth mask, quadratic light field)", &v, &tv);
    CHECK(fabs(v.gx - t[0].v.gx) < 3e-3 && fabs(v.gy - t[0].v.gy) < 3e-3, "frame 0 gradient %.4f %.4f", v.gx, v.gy);
    CHECK(v.corner_ev_sigma > 0 && v.corner_ev_sigma < 0.01, "formal corner sigma %.4f", v.corner_ev_sigma);
    lc_vig_blocks_free(&b);
}

/* Bodies accepted for calibration input, and the PGM reader. */
static void test_input(void)
{
    CHECK(lc_body_full_frame("NIKON CORPORATION", "NIKON Z 7_2") && lc_body_full_frame("Nikon", "Z 8") &&
          lc_body_full_frame("NIKON CORPORATION", "NIKON Z 6_3") && lc_body_full_frame("Nikon", "Z f") &&
          lc_body_full_frame("Sony", "ILCE-7") && lc_body_full_frame("SONY", "ILCE-7RM5") &&
          lc_body_full_frame("Sony", "ILCE-1"), "full-frame bodies accepted");
    CHECK(!lc_body_full_frame("NIKON CORPORATION", "NIKON Z 50") && !lc_body_full_frame("Nikon", "Z fc") &&
          !lc_body_full_frame("SONY", "ILCE-6400") && !lc_body_full_frame("Canon", "EOS R5") &&
          !lc_body_full_frame("Nikon", "Z 30"), "APS-C and other bodies refused");
    const char *tmp = getenv("TMPDIR");
    char path[512];
    snprintf(path, sizeof path, "%s/lenscal_test.pgm", tmp ? tmp : "/tmp");
    FILE *f = fopen(path, "wb");
    CHECK(f != 0, "pgm write");
    if (!f) return;
    fprintf(f, "P5\n# comment\n130 96\n65535\n");
    for (int y = 0; y < 96; ++y)
        for (int x = 0; x < 130; ++x) {
            unsigned v = (unsigned)(x * 400 + y);
            fputc((int)(v >> 8), f);
            fputc((int)(v & 255), f);
        }
    fclose(f);
    lc_frame fr;
    char err[256];
    CHECK(lc_frame_from_pgm(path, &fr, err, sizeof err) == 0, "pgm read: %s", err);
    CHECK(fr.w == 130 && fr.h == 96 && fr.pw == 65 && fr.white == 65535 && fr.gfull[95 * 130 + 129] == 129 * 400 + 95 &&
          fabs(fr.p[LC_G][0] - 0.25 * (0 + 400 + 1 + 401)) < 1e-3, "pgm content");
    lc_frame_free(&fr);
    remove(path);
}


/* PRIOR_ART.md F15: the normal-equation solver tests pivots relative to the matrix scale. A
 * well-posed fit whose last two unknowns are scaled by 1e-152 (normal matrix entries near
 * 1e-304, which the former absolute 1e-300 test refused) must solve; a fit whose third basis
 * function equals the second within 1e-9 (the absolute test passed it and returned noise)
 * must be refused. */
static void test_solver(void)
{
    enum { N = 41 };
    for (int pass = 0; pass < 2; ++pass) {
        double A[9] = {0}, b[3] = {0}, x[3] = {0}, rel = 0;
        for (int i = 0; i < N; ++i) {
            double t = -1.0 + i / 20.0, y = 0.5 - 0.25 * t + 2.0 * t * t;
            double bas[3] = {1.0, 1e-152 * t, 1e-152 * t * t};
            if (pass) { bas[1] = t; bas[2] = t * (1.0 + 1e-9 * ((i * 7) % 5 - 2)); }
            for (int r = 0; r < 3; ++r) {
                b[r] += bas[r] * y;
                for (int c = 0; c < 3; ++c) A[r * 3 + c] += bas[r] * bas[c];
            }
        }
        int rc = lc_solve_normal(3, A, b, x, &rel);
        if (!pass) {
            double c1 = x[1] * 1e-152, c2 = x[2] * 1e-152;
            CHECK(rc == 0 && fabs(x[0] - 0.5) < 1e-9 && fabs(c1 + 0.25) < 1e-9 && fabs(c2 - 2.0) < 1e-9,
                  "scaled fit: rc %d, %g %g %g", rc, x[0], c1, c2);
            printf("solver: fit scaled by 1e-152 solved, min relative pivot %.3g\n", rel);
        } else {
            CHECK(rc != 0, "nearly collinear fit refused (rc %d, min relative pivot %.3g)", rc, rel);
        }
    }
}

int main(void)
{
    test_solver();
    test_distortion_points();
    test_xml();
    test_vignetting();
    test_vignetting_joint();
    test_input();
    test_tca(0);
    test_tca(1);
    test_distortion_image(0);
    test_distortion_image(1);
    if (g_fail) { printf("test_lenscal: %d FAILURES\n", g_fail); return 1; }
    printf("test_lenscal: all passed\n");
    return 0;
}
