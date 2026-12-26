/* SPDX-License-Identifier: MIT */
/* Compare translated fast bands with the general kernel, and cached with
 * uncached reads. Include clipped sites, per-site gains, mask output, a
 * nonzero reference, a dropped frame and a short last band. */
#include "ps_internal.h"
#include "ps_assist.h"
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 82, H = 54, AW = W - 20, AH = H - 20, MAX_PIXELS = 4 * W * H };

typedef struct result {
    uint16_t rgb[3 * MAX_PIXELS];
    uint8_t mask[MAX_PIXELS];
    uint8_t seen_rgb[2 * H], seen_mask[2 * H];
    unsigned width, height, rgb_rows, mask_rows;
    ps_profile prof;
} result;

static result general, plain, cached;
static ps_assist queue;
static int finished;

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "test_merge_reuse:%d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static int read_rows(void *ctx, unsigned frame, int y0, unsigned rows, uint16_t *dst)
{
    int clip = *(int *)ctx;
    for (unsigned i = 0; i < rows; ++i) {
        int y = y0 + (int)i;
        if (y < 0) y &= 1;
        if (y >= H) y = H - 2 + (y & 1);
        for (unsigned x = 0; x < W; ++x) {
            unsigned v = 73 * x * x + 389 * (unsigned)y + 2171 * frame;
            *dst++ = (uint16_t)(clip && v % 107 == 0 ? PS_Z7II_WHITE : v % 12800);
        }
    }
    return 0;
}

static int emit_rows(void *ctx, uint32_t y, uint32_t rows, const uint16_t *src)
{
    result *r = ctx;
    CHECK(y + rows <= r->height);
    for (unsigned i = y; i < y + rows; ++i) CHECK(!r->seen_rgb[i]++);
    memcpy(r->rgb + 3 * y * r->width, src, rows * r->width * 6u);
    r->rgb_rows += rows;
    return 0;
}

static int emit_mask(void *ctx, uint32_t y, uint32_t rows, const uint8_t *src)
{
    result *r = ctx;
    CHECK(y + rows <= r->height);
    for (unsigned i = y; i < y + rows; ++i) CHECK(!r->seen_mask[i]++);
    memcpy(r->mask + y * r->width, src, rows * r->width);
    r->mask_rows += rows;
    return 0;
}

static void render(ps_job *job, result *r)
{
    memset(r, 0, sizeof(*r));
    r->width = job->out_width;
    r->height = job->out_height;
    job->profile = &r->prof;
    job->sink = (ps_sink){r, emit_rows, emit_mask};
    size_t mark = ps_arena_mark(job->arena);
    job->arena->peak = mark;
    for (unsigned i = 0; i < (job->band_step ? job->band_step : 1); ++i) {
        job->band_first = i;
        CHECK(ps_merge(job) == PS_OK);
        CHECK(ps_arena_mark(job->arena) == mark);
    }
    job->band_first = 0;
    CHECK(r->rgb_rows == r->height && r->mask_rows == r->height);
}

static void equal(const result *a, const result *b)
{
    CHECK(!memcmp(a->rgb, b->rgb, sizeof(a->rgb)));
    CHECK(!memcmp(a->mask, b->mask, sizeof(a->mask)));
}

static void yield_cpu(void *ctx)
{
    (void)ctx;
    sched_yield();
}

static void *helper(void *arg)
{
    ps_assist *q = arg;
    while (!__atomic_load_n(&finished, __ATOMIC_ACQUIRE))
        if (!ps_assist_try(q)) sched_yield();
    return NULL;
}


static void run(enum ps_algorithm alg, unsigned frames, unsigned scale, int clip, int edge)
{
    static const int32_t offsets[] = {
        0, -256, -128, 128, 256, -512, -511, 511, -1, 1, -129, 127, 129, 255,
        257, -257, 8, -8, 119, 136, 248, -249, -2048, 2047, -333, 736, -17, 61,
        384, -384, 7, -7
    };
    ps_params p;
    ps_params_default(&p, alg, scale);
    p.band_rows = 12;
    p.reference_frame = 1;
    ps_frame_info info[PS_MAX_FRAMES];
    for (unsigned n = 0; n < frames; ++n)
        info[n] = (ps_frame_info){.raw_width=W, .raw_height=H, .left=10, .top=10,
            .width=AW, .height=AH, .white=PS_Z7II_WHITE, .black={973, 1001, 1013, 1034}};
    size_t bytes = ps_job_memory(&p, frames, info);
    void *mem = malloc(bytes);
    CHECK(mem && bytes);
    ps_arena arena;
    ps_arena_init(&arena, mem, bytes);
    ps_state st = {0};
    ps_job job = {.params=&p, .frames=frames, .info=info, .arena=&arena, .state=&st,
                  .source={&clip, read_rows}};
    CHECK(ps_job_prepare(&job) == PS_OK);
    for (unsigned n = 0; n < frames; ++n) {
        ps_field *f = &job.field[n];
        CHECK(ps_field_alloc(f, &arena, 2, 2, 32, 10, 10, W/2, H/2) == PS_OK);
        f->valid = n != 5;
        int32_t dx = offsets[n], dy = offsets[(n * 7 + 2) % 32];
        if (edge) { dx = (n & 1) ? 2048 : -2049; dy = -dx; }
        for (unsigned i = 0; i < 4; ++i) {
            f->dx_q8[i] = dx;
            f->dy_q8[i] = dy;
            f->confidence[i] = 65535;
            st.gain_q16[n][i] = 59000 + i * 4801;
        }
        if (!(n & 1)) st.gain_mask |= 1u << n;
    }
    /* The translation path off for every frame, the reference included. */
    job.general = 1;
    render(&job, &general);
    job.general = 0;
    render(&job, &plain);
    equal(&general, &plain);
    if (alg == PS_ALG_FAST) CHECK(plain.prof.rows_read < general.prof.rows_read);
    else CHECK(plain.prof.rows_read == general.prof.rows_read);

    job.reuse_rows = 1;
    CHECK(ps_job_memory(&p, frames, info) == bytes);
    render(&job, &cached);
    equal(&plain, &cached);
    CHECK(cached.prof.rows_read < plain.prof.rows_read);

    /* The two EXPEEDs have independent arenas and emit alternate bands.
     * The odd bands start at a nonzero y and advance by twice the height. */
    job.band_step = 2;
    render(&job, &cached);
    equal(&plain, &cached);
    job.band_step = 0;

    /* An absent helper must never stall the producer. Then use a real
     * concurrent reader of the same slot and check every RGB/mask row. */
    job.hal.yield = yield_cpu;
    job.assist = &queue;
    queue.state = PS_ASLEEP;
    render(&job, &cached);
    CHECK(ps_assist_state(&queue) == PS_IDLE);
    equal(&plain, &cached);
    pthread_t thread;
    finished = 0;
    CHECK(!pthread_create(&thread, NULL, helper, &queue));
    job.band_step = 2;
    render(&job, &cached);
    job.band_step = 0;
    CHECK(ps_assist_state(&queue) == PS_IDLE);
    __atomic_store_n(&finished, 1, __ATOMIC_RELEASE);
    CHECK(!pthread_join(thread, NULL));
    equal(&plain, &cached);

    /* Only the required buffers fit. No room for even the cache directory. */
    queue.state = PS_ASLEEP;
    arena.size = plain.prof.arena_peak;
    render(&job, &cached);
    equal(&plain, &cached);
    CHECK(cached.prof.rows_read == plain.prof.rows_read);
    CHECK(ps_assist_state(&queue) == PS_ASLEEP);
    free(mem);
}

int main(void)
{
    for (unsigned cost = 1; cost <= 3; ++cost) {
        ps_trial trial = {0};
        for (unsigned i = 0; i < PS_TRIAL_END; ++i) {
            int paired = ps_trial_pair(&trial);
            CHECK(ps_trial_add(&trial, paired ? cost : 2) == (i + 1 == PS_TRIAL_END));
        }
        CHECK(trial.solo == PS_TRIAL_END && trial.paired == PS_TRIAL_END / 2 * cost);
        CHECK(ps_trial_pair(&trial) == (cost < 2));
        CHECK(!ps_trial_add(&trial, 1000));
        CHECK(trial.solo == PS_TRIAL_END && trial.paired == PS_TRIAL_END / 2 * cost);
    }
    for (unsigned scale = 1; scale <= 2; ++scale) {
        run(PS_ALG_FAST, 4, scale, 0, 0);
        run(PS_ALG_FAST, 32, scale, 1, 0);
        run(PS_ALG_FAST, 16, scale, 1, 1);
        run(PS_ALG_ADAPTIVE, 8, scale, 1, 0);
    }
    return 0;
}
