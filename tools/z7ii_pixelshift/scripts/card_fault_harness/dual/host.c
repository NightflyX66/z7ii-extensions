/* SPDX-License-Identifier: MIT */
/* Two CPU images, each with a private view of the peer buffer. Use the
 * production strip and streaming protocols. Only the RTOS, mapping, timer
 * and cache maintenance are replaced. Run one merge per process. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pixel_merge.h"
#include "post_peer.h"
#include "post_task.h"
#include "post_window.h"
#include "peer.h"
#include "ps_internal.h"
#include "slave_peer.h"
#include "ps_merge_stream.h"

enum { MG_AUTO_BAND=64, WINDOW_BASE=0x10000 };
struct mg_peer_control {
    _Atomic uint32_t command;
    uint32_t argument;
    struct { _Atomic uint32_t command; uint32_t buffer,ok,elapsed_us; } reply;
};
static struct mg_peer_control control;
static uint32_t mg_peer_command;
static pthread_t worker;
static int started,cores,evict_dirty;
static _Atomic int done;
static unsigned retries,closes,commands,aligns,merges,post_steps,fail_at,dirty;
static const char *fault;
static unsigned char *window;
static uint32_t window_size;
static int inject(const char *which) { return fault && !strcmp(which,fault); }

/* Model one RTOS wake token per lane. A late worker can miss an offer. */
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake=PTHREAD_COND_INITIALIZER;
static struct task { void (*entry)(void); pthread_t thread; int pending; } tasks[2];
static _Thread_local int lane=-1;
unsigned post_core(void)
{
    static unsigned calls;
    if (lane>=0) return (unsigned)lane;
    return cores==3 ? (calls++/97u)&1u : 0;
}
static void *helper(void *arg)
{
    struct task *t=arg;
    lane=(int)(t-tasks);
    t->entry();
    return 0;
}
int post_task_start(void (*entry)(void),unsigned core)
{
    if (!cores) return 0;
    struct task *t=&tasks[core];
    t->entry=entry;
    if (pthread_create(&t->thread,0,helper,t)) { t->entry=0; return 0; }
    return (int)core+1;
}
int post_task_wait(void)
{
    pthread_mutex_lock(&lock);
    while (!tasks[lane].pending && !done) pthread_cond_wait(&wake,&lock);
    tasks[lane].pending=0;
    pthread_mutex_unlock(&lock);
    if (done) pthread_exit(0);
    if (cores==2) usleep(1000);
    return 0;
}
void post_task_wake(int id)
{
    pthread_mutex_lock(&lock);
    tasks[id-1].pending=1;
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
}

uint32_t merge_window_address(const void *dst,uint32_t bytes)
{
    if (((uintptr_t)dst&63u) || inject("no-window")) return 0;
    window=(unsigned char *)dst;
    window_size=bytes;
    return WINDOW_BASE;
}
unsigned char *merge_window_map(uint32_t address,uint32_t bytes)
{
    unsigned offset=address-WINDOW_BASE;
    if (inject("no-link") || bytes>window_size || offset>window_size-bytes) return 0;
    return window+offset;
}

/* Only a clean publishes changes. An invalidate imports a complete cache
 * line. In eviction mode a dirty slave line can overwrite the next input
 * just before the following command. This exercises short JPEG/NEFX output. */
static unsigned char *view[2],*dram,*last;
static size_t capacity;
static pthread_mutex_t bus=PTHREAD_MUTEX_INITIALIZER;
static void reserve(size_t bytes,int strip)
{
    capacity=(bytes+63u)&~(size_t)63u;
    view[0]=aligned_alloc(64,capacity);
    view[1]=aligned_alloc(64,capacity);
    dram=malloc(capacity);
    last=evict_dirty && strip ? malloc(capacity) : 0;
    if (!view[0] || !view[1] || !dram || (evict_dirty && strip && !last)) abort();
    memset(view[0],0,capacity);
    memset(view[1],0,capacity);
    memset(dram,0,capacity);
    if (last) memset(last,0,capacity);
}
static void release(void)
{
    free(view[0]); free(view[1]); free(dram); free(last);
    view[0]=view[1]=dram=last=0;
    capacity=0;
}
void *z72_slave_peer_alias(uint32_t address,uint32_t bytes)
{
    /* Wire addresses are the low word of the slave's host pointers. */
    uint32_t offset=address-(uint32_t)(uintptr_t)view[1];
    if (bytes>capacity || offset>capacity-bytes) return 0;
    return view[0]+offset;
}
void dual_transfer(const volatile void *p,size_t bytes,int slave,int clean)
{
    if (!bytes || p==&control.reply) return;
    pthread_mutex_lock(&bus);
    uintptr_t at=(uintptr_t)p-(uintptr_t)view[slave];
    if (at<capacity) {
        if (bytes>capacity-at) abort();
        size_t end=(at+bytes+63u)&~(size_t)63u;
        at&=~(uintptr_t)63u;
        if (clean) memcpy(dram+at,view[slave]+at,end-at);
        else memcpy(view[slave]+at,dram+at,end-at);
        if (last && slave) memcpy(last+at,view[1]+at,end-at);
    }
    pthread_mutex_unlock(&bus);
}
static void evict(void)
{
    if (!last) return;
    pthread_mutex_lock(&bus);
    for (size_t i=0;i<capacity;i+=64) if (memcmp(view[1]+i,last+i,64)) {
        memcpy(dram+i,view[1]+i,64);
        memcpy(last+i,view[1]+i,64);
        ++dirty;
    }
    pthread_mutex_unlock(&bus);
}

unsigned merge_post_slave_work(struct merge_post_buffer *,unsigned);
static int dispatch(unsigned op)
{
    if (op==MG_STREAM_OPEN || op==MG_POST_OPEN) {
        if (capacity || inject("no-memory")) return 0;
        unsigned bytes=control.argument;
        if (op==MG_STREAM_OPEN) bytes+=sizeof(struct mg_stream_buffer);
        reserve(bytes,op==MG_POST_OPEN);
        return 1;
    }
    if (op==MG_PEER_CLOSE) { release(); ++closes; return 1; }
    if (!capacity) return 0;
    if (op==MG_STREAM_ALIGN || op==MG_STREAM_MERGE) {
        if (op==MG_STREAM_ALIGN) ++aligns;
        else ++merges;
        if (inject(op==MG_STREAM_ALIGN ? "align" : "stream")) return 0;
        return host_stream_work((void *)view[1],op);
    }
    if (op!=MG_POST_WORK) abort();
    ++commands;
    if (commands==fail_at && inject("post")) return 0;
    if (commands==fail_at && inject("delay")) usleep(3500000);
    evict();
    struct merge_post_buffer *b=(void *)view[1];
    int ok=merge_post_slave_work(b,(unsigned)capacity);
    if (ok && b->reply.pushed && commands>=fail_at && inject("seal")) {
        unsigned char *addr=merge_window_map(b->request.inbox,b->config.band_bytes+MERGE_POST_TAIL_BYTES);
        if (addr) addr[b->config.band_bytes]^=1;
    }
    return ok;
}
static void *serve(void *unused)
{
    (void)unused;
    while (!done) {
        uint32_t cmd=control.command;
        if (cmd==control.reply.command) { usleep(10); continue; }
        control.reply.ok=dispatch(cmd&MG_PEER_OP_MASK);
        control.reply.buffer=(uint32_t)(uintptr_t)view[1];
        control.reply.command=cmd;
    }
    return 0;
}
static struct mg_peer_control *mg_peer_find(void)
{
    if (!started) {
        fault=getenv("DUAL_FAULT");
        fail_at=getenv("DUAL_AFTER") ? (unsigned)atoi(getenv("DUAL_AFTER")) : 80u;
        cores=getenv("DUAL_CORE") ? atoi(getenv("DUAL_CORE")) : 1;
        evict_dirty=getenv("DUAL_EVICT")!=0;
        if (pthread_create(&worker,0,serve,0)) abort();
        started=1;
    }
    return &control;
}
static void mg_peer_send(struct mg_peer_control *p,unsigned op)
{
    mg_peer_command=((mg_peer_command&~MG_PEER_OP_MASK)+16u)|op;
    p->command=mg_peer_command;
}
static void mg_peer_copy(void *to,const void *from,size_t bytes)
{
    memcpy(to,from,bytes);
    z72_slave_peer_clean(to,bytes);
}
static int mg_peer_wait_command(struct mg_peer_control *p,const ps_hal *hal,int *stop)
{
    (void)stop;
    unsigned start=merge_tick();
    while (p->reply.command!=mg_peer_command) {
        if (merge_tick()-start>4000u || hal->cancelled(hal->ctx)) return 0;
        post_sleep();
    }
    return p->reply.ok;
}
#define MG_PEER_ADD(key,value) do { if (!strcmp(#key,"helper_steps")) post_steps+=(value); } while (0)
#define MG_PEER_STORE(key,value) ((void)0)
#define merge_sleep(n) post_sleep()
#include "ps_merge_post_master.h"
#include "ps_merge_stream_master.h"

/* Old single-band peer transport is deliberately unavailable in this simulator. */
int merge_legacy_peer_open(struct merge_legacy_peer *p,int (*stop)(void)) { return 0; }
void merge_legacy_peer_close(struct merge_legacy_peer *p) {}
int merge_legacy_peer_stage(struct merge_legacy_peer *p,const void *l,int k,const struct merge_alignment *a,
                            unsigned s,unsigned f,unsigned c) { abort(); }
int merge_legacy_peer_finish(struct merge_legacy_peer *p,unsigned short *l,unsigned s) { abort(); }
void merge_legacy_peer_fallback(void) {}
void z72_pixel_merge_peer_retry(void) { ++retries; }
void z72_diagnostics_text(struct z72_diagnostic_log *l,const char *key,const char *value)
{
    fprintf(stderr,"%s=%s ",key,value);
}
void z72_diagnostics_u32(struct z72_diagnostic_log *l,const char *key,z72_u32 value)
{
    fprintf(stderr,"%s=%u ",key,value);
}
void dual_finish(void)
{
    if (!started) return;
    while (control.reply.command!=control.command) post_sleep();
    pthread_mutex_lock(&lock);
    done=1;
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
    pthread_join(worker,0);
    for (unsigned i=0;i<2;++i) if (tasks[i].entry) pthread_join(tasks[i].thread,0);
    merge_output_log(0);
    fprintf(stderr,"alignments=%u streams=%u commands=%u steps=%u closes=%u retries=%u evictions=%u\n",
            aligns,merges,commands,post_steps,closes,retries,dirty);
    if (capacity) abort();
}
