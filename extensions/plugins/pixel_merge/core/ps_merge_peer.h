/* SPDX-License-Identifier: MIT */
/* The slave owns its staging and accumulator. A job can abandon a request
 * without keeping any of the master's arena, files or stack alive. */
#include "../peer.h"
#include "../post_peer.h"
#include "../pixel_merge.h"
#include "slave_peer.h"
#include "ps_merge_legacy_peer.h"

enum {
    MG_PEER_OPEN = 1, MG_PEER_ACCUM, MG_PEER_CLOSE, MG_PEER_FAILED = -100,
    MG_PEER_LEGACY_OPEN = 4, MG_PEER_LEGACY_FIRST, MG_PEER_LEGACY_SECOND,
    MG_STREAM_OPEN, MG_STREAM_ALIGN, MG_STREAM_MERGE,
    MG_POST_OPEN, MG_POST_WORK, MG_PEER_OP_MASK=15,
    MG_PEER_RAW_W = 8288, MG_PEER_OUT_W = 16512, MG_PEER_MAX_OUT_ROWS = 12,
    MG_PEER_RAW_ROWS = 164, MG_PEER_QUADS = 33 * 4128,
    MG_PEER_CORNERS = 519, MG_PEER_GRID = 8 * MG_PEER_CORNERS
};

struct mg_peer_control {
    _Alignas(64) volatile uint32_t command;
    volatile uint32_t argument;
    _Alignas(64) struct {
        volatile uint32_t command, buffer, ok, elapsed_us;
    } reply;
};

#include "ps_merge_stream.h"

struct mg_peer_band {
    mg_plan plan;
    uint32_t first, end, oy0, threshold;
    uint32_t scale_q16[3];
    int64_t clip_q8[3];
    int32_t qy0, nqrb, refy0, m0, ngr_b;
};

struct mg_peer_frame {
    int32_t fy0, lo, hi;
    uint16_t black[4], white;
    uint8_t ref, clip, band_clip, new_band, new_lut;
};

struct mg_peer_buffer {
    _Alignas(64) struct mg_peer_band band;
    _Alignas(64) struct mg_peer_frame frame;
    _Alignas(64) uint16_t raw[MG_PEER_RAW_ROWS * MG_PEER_RAW_W];
    _Alignas(64) uint16_t lut[MG_CLASSES_ADAPTIVE * MG_LUT_SIZE];
    _Alignas(64) uint32_t rcp[256];
    _Alignas(64) uint8_t cls[MG_PEER_QUADS], rfin[MG_PEER_QUADS];
    _Alignas(64) uint16_t accr[MG_PEER_QUADS];
    _Alignas(64) int32_t dx[MG_PEER_GRID], dy[MG_PEER_GRID];
    _Alignas(64) uint16_t rgb[MG_PEER_MAX_OUT_ROWS * MG_PEER_OUT_W * 3];
    _Alignas(64) uint32_t acc[MG_PEER_MAX_OUT_ROWS * MG_PEER_OUT_W * 6];
};

#ifdef Z72_SUBJECT_AF_SLAVE

#define MG_PEER_CALL(addr, ret, ...) ((ret (*)(__VA_ARGS__))(addr))
static struct mg_peer_control mg_peer_control;

static void mg_peer_sleep(unsigned ticks)
{
    MG_PEER_CALL(0x10036009u, int, unsigned)(ticks);
}

static void mg_peer_yield(void *unused)
{
    (void)unused;
    mg_peer_sleep(1);
}

static uint32_t mg_peer_counter(void)
{
    uint32_t lo, hi;
    __asm__ volatile("isb\n\tmrrc p15,0,%0,%1,c14" : "=&r"(lo), "=&r"(hi) :: "memory");
    return lo;
}

static unsigned mg_peer_work(struct mg_peer_buffer *buf)
{
    static ps_job job = {.hal.yield = mg_peer_yield};
    int32_t cdx[MG_PEER_CORNERS], cdy[MG_PEER_CORNERS];
    z72_slave_peer_invalidate(&buf->band, sizeof(buf->band));
    z72_slave_peer_invalidate(&buf->frame, sizeof(buf->frame));
    const struct mg_peer_band *band = &buf->band;
    const struct mg_peer_frame *frame = &buf->frame;
    const mg_plan *pl = &band->plan;
    if (pl->W > MG_PEER_RAW_W || pl->out_w > MG_PEER_OUT_W || pl->classes > MG_CLASSES_ADAPTIVE ||
        pl->ncorner > MG_PEER_CORNERS || band->nqrb < 1 || band->nqrb > 33 ||
        band->ngr_b < 2 || band->ngr_b > 8 ||
        band->first >= band->end || band->end - band->first > MG_PEER_MAX_OUT_ROWS) return 0;
    size_t quads = (size_t)band->nqrb * pl->nqc;
    size_t grid = (size_t)band->ngr_b * pl->ncorner;
    size_t raw_rows = frame->ref ? (size_t)(2 * (band->nqrb + 4)) :
        frame->hi > frame->lo ? (size_t)(frame->hi - frame->fy0) : 0;
    if (quads > MG_PEER_QUADS || raw_rows > MG_PEER_RAW_ROWS) return 0;

    const size_t samples = (size_t)(band->end - band->first) * pl->out_w;
    if (frame->new_lut) {
        z72_slave_peer_invalidate(buf->lut, pl->classes * MG_LUT_SIZE * sizeof(*buf->lut));
        z72_slave_peer_invalidate(buf->rcp, sizeof(buf->rcp));
    }
    if (frame->new_band) {
        z72_slave_peer_invalidate(buf->cls, quads);
        ps_zero(buf->acc, samples * 6u * sizeof(*buf->acc));
    }
    z72_slave_peer_invalidate(buf->raw, raw_rows * pl->W * sizeof(*buf->raw));
    if (frame->ref) {
        z72_slave_peer_invalidate(buf->accr, quads * sizeof(*buf->accr));
    } else {
        z72_slave_peer_invalidate(buf->rfin, quads);
        z72_slave_peer_invalidate(buf->dx, grid * sizeof(*buf->dx));
        z72_slave_peer_invalidate(buf->dy, grid * sizeof(*buf->dy));
    }

    mg_ctx c = {
        .job = &job, .pl = *pl, .oy0 = band->oy0, .qy0 = band->qy0, .nqrb = band->nqrb,
        .refy0 = band->refy0, .m0 = band->m0, .ngr_b = band->ngr_b, .thr = band->threshold,
        .fy0 = frame->fy0, .lo = frame->lo, .hi = frame->hi, .ref_clip = frame->clip,
        .frm_clip = frame->clip, .refbuf = buf->raw, .frmbuf = buf->raw, .lut = buf->lut,
        .rcp = buf->rcp, .cls = buf->cls, .rfin = buf->rfin, .accr = buf->accr,
        .grid_dx = buf->dx, .grid_dy = buf->dy, .cdx = cdx, .cdy = cdy
    };
    ps_frame_info info = {.white = frame->white};
    for (unsigned i = 0; i < 4; ++i) info.black[i] = frame->black[i];
    mg_accum_rows(&c, &info, band->first, band->end, buf->acc, frame->ref);
    if (frame->ref) {
        for (unsigned i = 0; i < 3; ++i) {
            c.scale_q16[i] = band->scale_q16[i];
            c.clip_q8[i] = band->clip_q8[i];
        }
        for (uint32_t row = 0; row < band->end - band->first; ++row) {
            size_t i = (size_t)row * pl->out_w;
            if (frame->band_clip) mg_emit_row(&c, buf->acc + i * 6u, buf->rgb + i * 3u, pl->out_w, 1);
            else mg_emit_row(&c, buf->acc + i * 6u, buf->rgb + i * 3u, pl->out_w, 0);
        }
        z72_slave_peer_clean(buf->rgb, samples * 3u * sizeof(*buf->rgb));
    }
    return 1;
}

static void *mg_peer_allocate(void **owner,uint32_t bytes)
{
    enum { POOLS = 0xc167b6b8u };
    for (unsigned n = 0; n < 2; ++n) {
        unsigned pool = 1u - n;
        if (*(const volatile int *)(POOLS + 20u * pool) <= 0) continue;
        void *allocation = MG_PEER_CALL(0x10069db9u, void *, unsigned, unsigned)(
            bytes + 63u, pool);
        if (!allocation) continue;
        uint32_t address = ((uint32_t)allocation + 63u) & ~63u;
        uint32_t end = address + bytes - 1u;
        if (z72_slave_peer_alias(address, bytes) &&
            MG_PEER_CALL(0x10065a7bu, uint32_t, uint32_t)(address) == address &&
            MG_PEER_CALL(0x10065a7bu, uint32_t, uint32_t)(end) == end) {
            void *buffer = (void *)address;
            /* Clear any dirty lines left by the previous allocator owner. */
            z72_slave_peer_clean(buffer, bytes);
            z72_slave_peer_invalidate(buffer, bytes);
            *owner = allocation;
            return buffer;
        }
        MG_PEER_CALL(0x10069e07u, void, void *)(allocation);
    }
    return 0;
}

static void mg_peer_worker(void)
{
    struct mg_peer_control *control = &mg_peer_control;
    void *buffer = 0;
    void *owner = 0;
    unsigned mode=0,bytes=0;
    for (;;) {
        z72_slave_peer_invalidate(&control->command, sizeof(control->command));
        uint32_t command = control->command;
        if (command == control->reply.command) {
            mg_peer_sleep(buffer ? 1u : 50u);
            continue;
        }
        uint32_t start = mg_peer_counter(), ok = 0;
        unsigned op=command & MG_PEER_OP_MASK;
        switch (op) {
        case MG_PEER_OPEN:
        case MG_PEER_LEGACY_OPEN:
        case MG_STREAM_OPEN:
        case MG_POST_OPEN:
            if (!buffer) {
                mode=op;
                bytes=sizeof(struct merge_legacy_buffer);
                if (op==MG_PEER_OPEN) bytes=sizeof(struct mg_peer_buffer);
                if (op==MG_STREAM_OPEN) {
                    unsigned arena=control->argument;
                    if (!arena || arena>MG_STREAM_MAX_ARENA) break;
                    bytes=sizeof(struct mg_stream_buffer)+arena;
                }
                if (op==MG_POST_OPEN) {
                    bytes=control->argument;
                    if (bytes<sizeof(struct merge_post_buffer) || bytes>MERGE_POST_MAX_BYTES) break;
                }
                buffer=mg_peer_allocate(&owner,bytes);
            }
            ok = buffer && mode==op;
            break;
        case MG_PEER_ACCUM:
            if (buffer && mode==MG_PEER_OPEN) ok = mg_peer_work(buffer);
            break;
        case MG_PEER_LEGACY_FIRST:
        case MG_PEER_LEGACY_SECOND:
            if (buffer && mode==MG_PEER_LEGACY_OPEN)
                ok=merge_legacy_peer_work(buffer,op-MG_PEER_LEGACY_FIRST);
            break;
        case MG_STREAM_ALIGN:
        case MG_STREAM_MERGE:
            if (buffer && mode==MG_STREAM_OPEN) ok=mg_stream_work(buffer,op);
            break;
        case MG_POST_WORK:
            if (buffer && mode==MG_POST_OPEN) ok=merge_post_slave_work(buffer,bytes);
            break;
        case MG_PEER_CLOSE:
            if (buffer) MG_PEER_CALL(0x10069e07u, void, void *)(owner);
            buffer = 0;
            owner = 0;
            ok = 1;
            break;
        }
        control->reply.buffer = (uint32_t)buffer;
        control->reply.ok = ok;
        control->reply.elapsed_us = ps_udiv32(mg_peer_counter() - start, 48u);
        control->reply.command = command;
        z72_slave_peer_clean(&control->reply, sizeof(control->reply));
    }
}

const void *z72_pixel_merge_peer_start(void)
{
    static const struct {
        uint32_t exinf, attributes;
        void (*entry)(void);
        uint32_t priority, stack_size, rest[7];
    } task = {.attributes = 0x41, .entry = mg_peer_worker, .priority = 85, .stack_size = 12288};
    z72_slave_peer_clean(&mg_peer_control, sizeof(mg_peer_control));
    int id = MG_PEER_CALL(0x1003bc3cu, int, const void *)(&task);
    if (id <= 0 || MG_PEER_CALL(0x1003c2f0u, int, int, uint32_t)(id, 0) < 0) return 0;
    return &mg_peer_control;
}

#else

#include "diagnostics.h"
#include "host_version.h"
#include "../pixel_merge.h"

static struct {
    uint32_t open, bands, rows, fallback_bands, copy_us, slave_us, wait_us;
    uint32_t align_frames, probe_bands, post_rows, post_us, helper_steps, accum_rows, pipeline, pipeline_retries, band_rows;
} mg_peer_stats;
static uint32_t mg_peer_command;

#define MG_PEER_STORE(field, x) __atomic_store_n(&mg_peer_stats.field, (x), __ATOMIC_RELAXED)
#define MG_PEER_ADD(field, x) __atomic_add_fetch(&mg_peer_stats.field, (x), __ATOMIC_RELAXED)

void z72_pixel_merge_peer_reset(void)
{
    MG_PEER_STORE(open, 0);
    MG_PEER_STORE(bands, 0);
    MG_PEER_STORE(rows, 0);
    MG_PEER_STORE(fallback_bands, 0);
    MG_PEER_STORE(copy_us, 0);
    MG_PEER_STORE(slave_us, 0);
    MG_PEER_STORE(wait_us, 0);
    MG_PEER_STORE(align_frames, 0);
    MG_PEER_STORE(post_rows, 0);
    MG_PEER_STORE(post_us, 0);
    MG_PEER_STORE(probe_bands,0);
    MG_PEER_STORE(helper_steps,0);
    MG_PEER_STORE(accum_rows,0);
    MG_PEER_STORE(pipeline,0);
    MG_PEER_STORE(pipeline_retries,0);
    MG_PEER_STORE(band_rows,0);
}

void z72_pixel_merge_peer_retry(void)
{
    MG_PEER_ADD(pipeline_retries,1);
}

void z72_pixel_merge_peer_log(struct z72_diagnostic_log *log)
{
#define MG_PEER_REPORT(field) \
    z72_diagnostics_u32(log, "peer_" #field, __atomic_load_n(&mg_peer_stats.field, __ATOMIC_RELAXED))
    MG_PEER_REPORT(open);
    MG_PEER_REPORT(bands);
    MG_PEER_REPORT(rows);
    MG_PEER_REPORT(fallback_bands);
    MG_PEER_REPORT(copy_us);
    MG_PEER_REPORT(slave_us);
    MG_PEER_REPORT(wait_us);
    MG_PEER_REPORT(align_frames);
    MG_PEER_REPORT(post_rows);
    MG_PEER_REPORT(post_us);
    MG_PEER_REPORT(probe_bands);
    MG_PEER_REPORT(helper_steps);
    MG_PEER_REPORT(accum_rows);
    MG_PEER_REPORT(pipeline);
    MG_PEER_REPORT(pipeline_retries);
    MG_PEER_REPORT(band_rows);
#undef MG_PEER_REPORT
}

static void mg_peer_send(struct mg_peer_control *peer, unsigned op)
{
    mg_peer_command = ((mg_peer_command & ~MG_PEER_OP_MASK) + MG_PEER_OP_MASK + 1u) | op;
    peer->command = mg_peer_command;
    z72_slave_peer_clean(&peer->command, sizeof(peer->command));
}

static uint32_t mg_peer_time(const mg_ctx *c) { return c->job->hal.ticks_us(c->job->hal.ctx); }

static int mg_peer_wait_command(struct mg_peer_control *peer,const ps_hal *hal,int *stopped)
{
    uint32_t start = hal->ticks_us(hal->ctx);
    do {
        z72_slave_peer_invalidate(&peer->reply, sizeof(peer->reply));
        if (peer->reply.command == mg_peer_command) return peer->reply.ok != 0;
        if (hal->cancelled(hal->ctx)) {
            if (stopped) *stopped=1;
            return 0;
        }
        hal->yield(hal->ctx);
    } while (hal->ticks_us(hal->ctx) - start < 750000u);
    return 0;
}

static int mg_peer_wait(mg_ctx *c)
{
    return mg_peer_wait_command(c->peer,&c->job->hal,&c->stop);
}

static void mg_peer_close(mg_ctx *c)
{
    if (!c->peer) return;
    /* The command is one word. A late kernel can finish using slave-owned
     * buffers, then pick up CLOSE, even after this job frees its arena. */
    mg_peer_send(c->peer, MG_PEER_CLOSE);
    c->peer = 0;
    c->peer_buffer = 0;
}

static struct mg_peer_control *mg_peer_find(void)
{
    if (z72_host_detect()!=Z72_HOST_R5) return 0;
    const volatile struct z72_isp_peer_directory *directory =
        (const volatile void *)z72_slave_peer_image();
    if (!directory || (uint32_t)directory - Z72_SLAVE_ALIAS >
        Z72_SLAVE_RAM_BYTES - sizeof(*directory) - sizeof(struct z72_pixel_merge_peer_extension)) return 0;
    z72_slave_peer_invalidate(directory, sizeof(*directory));
    if (directory->marker != ISP_PEER_DIRECTORY_MAGIC) return 0;
    const volatile struct z72_pixel_merge_peer_extension *extension = (const volatile void *)(directory + 1);
    z72_slave_peer_invalidate(extension, sizeof(*extension));
    if (extension->protocol != Z72_PIXEL_MERGE_PEER_PROTOCOL ||
        extension->check != ~(uint32_t)Z72_PIXEL_MERGE_PEER_PROTOCOL) return 0;
    struct mg_peer_control *peer =
        z72_slave_peer_alias((uint32_t)extension->control, sizeof(*peer));
    uint32_t offset = (uint32_t)peer - (uint32_t)directory;
    if (!peer || offset < 64u || offset > Z72_SLAVE_MAX_IMAGE - sizeof(*peer)) return 0;
    z72_slave_peer_invalidate(&peer->reply, sizeof(peer->reply));
    return peer->reply.command==mg_peer_command ? peer : 0;
}

static void mg_peer_open(mg_ctx *c)
{
    const mg_plan *p=&c->pl;
    if (p->W>MG_PEER_RAW_W || p->out_w>MG_PEER_OUT_W || p->frm_rows>MG_PEER_RAW_ROWS ||
        p->ncorner>MG_PEER_CORNERS || p->ngr>8 || p->local ||
        !c->job->hal.ticks_us || !c->job->hal.cancelled || !c->job->hal.yield) return;
    struct mg_peer_control *peer=mg_peer_find();
    if (!peer) return;
    c->peer = peer;
    mg_peer_send(peer, MG_PEER_OPEN);
    if (mg_peer_wait(c))
        c->peer_buffer = z72_slave_peer_alias(peer->reply.buffer, sizeof(*c->peer_buffer));
    if (!c->peer_buffer) {
        MG_PEER_STORE(open, 1);
        mg_peer_close(c);
        return;
    }
    MG_PEER_STORE(open, 2);
    c->peer_new_lut = 1;
}

static void mg_peer_begin_band(mg_ctx *c)
{
    uint32_t rows = c->bh >> 1;
    if (rows > MG_PEER_MAX_OUT_ROWS) rows = MG_PEER_MAX_OUT_ROWS;
    c->peer_first = c->bh - rows;
    c->peer_new_band = 1;
}

static void mg_peer_copy(void *to, const void *from, size_t bytes)
{
    /* Some quad rows have an odd byte count. Both ends are word-aligned. */
    __aeabi_memcpy4(to, from, (uint32_t)bytes);
    z72_slave_peer_clean(to, bytes);
}

#include "ps_merge_stream_master.h"
#include "ps_merge_post_master.h"

static uint32_t legacy_clock(void *context) { (void)context; return merge_tick()*1000u; }
static void legacy_yield(void *context) { (void)context; merge_sleep(1); }
static int legacy_cancelled(void *context)
{
    const struct merge_legacy_peer *peer=context;
    return peer->cancelled();
}

static int legacy_wait(struct merge_legacy_peer *peer)
{
    const ps_hal hal={peer,legacy_clock,legacy_cancelled,0,legacy_yield};
    return mg_peer_wait_command(peer->control,&hal,0);
}

void merge_legacy_peer_close(struct merge_legacy_peer *peer)
{
    if (peer->control) mg_peer_send(peer->control,MG_PEER_CLOSE);
    peer->control=0;
    peer->buffer=0;
    peer->in_flight=0;
    peer->bank=0;
}

int merge_legacy_peer_open(struct merge_legacy_peer *peer,int (*cancelled)(void))
{
    peer->control=mg_peer_find();
    if (!peer->control) return 0;
    peer->cancelled=cancelled;
    mg_peer_send(peer->control,MG_PEER_LEGACY_OPEN);
    if (legacy_wait(peer))
        peer->buffer=z72_slave_peer_alias(peer->control->reply.buffer,sizeof(*peer->buffer));
    if (!peer->buffer) {
        MG_PEER_STORE(open,1);
        merge_legacy_peer_close(peer);
        return 0;
    }
    MG_PEER_STORE(open,2);
    return 1;
}

static int legacy_collect(struct merge_legacy_peer *peer)
{
    if (!peer->in_flight) return 1;
    uint32_t start=legacy_clock(0);
    int ok=legacy_wait(peer);
    MG_PEER_ADD(wait_us,legacy_clock(0)-start);
    if (!ok) return 0;
    MG_PEER_ADD(slave_us,peer->control->reply.elapsed_us);
    peer->in_flight=0;
    return 1;
}

int merge_legacy_peer_stage(struct merge_legacy_peer *peer,const void *lower,int packed,
                            const struct merge_alignment *alignment,unsigned scale,unsigned frame,unsigned count)
{
    uint32_t start=legacy_clock(0);
    unsigned batch_count=count==4 ? 2u : LEGACY_PEER_FRAMES;
    unsigned bank=peer->bank,slot=frame%batch_count;
    struct merge_legacy_batch *batch=&peer->buffer->batch[bank];
    batch->align[slot]=*alignment;
    batch->packed[slot]=packed;
    mg_peer_copy(peer->buffer->input[bank][slot],lower,merge_legacy_input_bytes(packed));
    MG_PEER_ADD(copy_us,legacy_clock(0)-start);
    if (slot+1u<batch_count) return 1;

    /* The other bank has been consumed before it can become writable again. */
    if (!legacy_collect(peer)) return 0;
    batch->first=frame+1u==batch_count;
    batch->last=frame+1u==count;
    batch->scale=scale;
    batch->count=batch_count;
    z72_slave_peer_clean(batch,sizeof(*batch));
    mg_peer_send(peer->control,MG_PEER_LEGACY_FIRST+bank);
    peer->bank^=1;
    peer->in_flight=1;
    return 1;
}

int merge_legacy_peer_finish(struct merge_legacy_peer *peer,unsigned short *lower,unsigned scale)
{
    if (!legacy_collect(peer)) return 0;
    uint32_t start=legacy_clock(0),bytes=merge_legacy_output_bytes(scale);
    z72_slave_peer_invalidate(peer->buffer->result,bytes);
    __aeabi_memcpy4(lower,peer->buffer->result,bytes);
    MG_PEER_ADD(copy_us,legacy_clock(0)-start);
    MG_PEER_ADD(bands,1);
    MG_PEER_ADD(rows,MERGE_PEER_HALF_ROWS*scale);
    return 1;
}

void merge_legacy_peer_fallback(void)
{
    MG_PEER_ADD(fallback_bands,1);
}

static int mg_peer_accum(mg_ctx *c, const ps_frame_info *info, int is_ref)
{
    struct mg_peer_buffer *buf = c->peer_buffer;
    const mg_plan *p = &c->pl;
    uint32_t start = mg_peer_time(c);
    const size_t quads = (size_t)c->nqrb * p->nqc;
    if (c->peer_new_band) {
        struct mg_peer_band band = {
            .plan = *p, .first = c->peer_first, .end = c->bh, .oy0 = c->oy0, .threshold = c->thr,
            .qy0 = c->qy0, .nqrb = c->nqrb, .refy0 = c->refy0, .m0 = c->m0, .ngr_b = c->ngr_b
        };
        for (unsigned i = 0; i < 3; ++i) {
            band.scale_q16[i] = c->scale_q16[i];
            band.clip_q8[i] = c->clip_q8[i];
        }
        mg_peer_copy(&buf->band, &band, sizeof(band));
        mg_peer_copy(buf->cls, c->cls, quads);
    }
    if (c->peer_new_lut) {
        mg_peer_copy(buf->lut, c->lut, p->classes * MG_LUT_SIZE * sizeof(*buf->lut));
        mg_peer_copy(buf->rcp, c->rcp, sizeof(buf->rcp));
    }
    struct mg_peer_frame frame = {
        .fy0 = c->lo, .lo = c->lo, .hi = c->hi, .white = info->white, .ref = is_ref,
        .clip = is_ref ? c->ref_clip : c->frm_clip, .band_clip = c->band_clip,
        .new_band = c->peer_new_band, .new_lut = c->peer_new_lut
    };
    for (unsigned i = 0; i < 4; ++i) frame.black[i] = info->black[i];
    size_t rows = is_ref ? (size_t)(2 * (c->nqrb + 4)) :
        c->hi > c->lo ? (size_t)(c->hi - c->lo) : 0;
    if (is_ref) {
        mg_peer_copy(buf->raw, c->refbuf, rows * p->W * sizeof(*buf->raw));
        mg_peer_copy(buf->accr, c->accr, quads * sizeof(*buf->accr));
    } else {
        size_t grid = (size_t)c->ngr_b * p->ncorner * sizeof(*buf->dx);
        if (rows) mg_peer_copy(buf->raw, c->frmbuf + (size_t)(c->lo - c->fy0) * p->W,
                               rows * p->W * sizeof(*buf->raw));
        mg_peer_copy(buf->rfin, c->rfin, quads);
        mg_peer_copy(buf->dx, c->grid_dx, grid);
        mg_peer_copy(buf->dy, c->grid_dy, grid);
    }
    mg_peer_copy(&buf->frame, &frame, sizeof(frame));
    c->peer_new_band = 0;
    c->peer_new_lut = 0;
    MG_PEER_ADD(copy_us, mg_peer_time(c) - start);
    mg_peer_send(c->peer, MG_PEER_ACCUM);

    mg_accum_rows(c, info, 0, c->peer_first, c->acc, is_ref);
    if (c->stop) return PS_ERR_CANCELLED;
    start = mg_peer_time(c);
    int ready = mg_peer_wait(c);
    MG_PEER_ADD(wait_us, mg_peer_time(c) - start);
    if (c->stop) return PS_ERR_CANCELLED;
    if (!ready) {
        MG_PEER_ADD(fallback_bands, 1);
        return MG_PEER_FAILED;
    }
    MG_PEER_ADD(slave_us, c->peer->reply.elapsed_us);
    if (is_ref) {
        z72_slave_peer_invalidate(buf->rgb, (c->bh - c->peer_first) * p->out_w * 6u);
        MG_PEER_ADD(bands, 1);
        MG_PEER_ADD(rows, c->bh - c->peer_first);
    }
    return PS_OK;
}

static void mg_peer_emit_row(mg_ctx *c, uint32_t row, uint16_t *out)
{
    size_t samples = (size_t)c->pl.out_w * 3u;
    __aeabi_memcpy4(out, c->peer_buffer->rgb + (row - c->peer_first) * samples,
                     (uint32_t)(samples * sizeof(*out)));
}
#endif
