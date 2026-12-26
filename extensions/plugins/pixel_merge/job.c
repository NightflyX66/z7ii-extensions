/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "gallery.h"
#include "native_task.h"
#include "photo_capture_state.h"
#include "pixel_merge.h"
#include "shutter_input.h"
#include "../pixel_shift/pixel_shift.h"
#ifdef Z72_PIXEL_MERGE_PEER
#include "diagnostics.h"
#include "peer.h"
#endif

#define LOAD(value) __atomic_load_n(&(value),__ATOMIC_ACQUIRE)
#define STORE(value,next) __atomic_store_n(&(value),(next),__ATOMIC_RELEASE)

enum {
    REFRESH_DISPLAY_TIMER=0x106533d5u, REFRESH_STANDBY_TIMER=0x103db2c1u,
    DISPLAY_REFRESH_MS=500
};
static struct merge_status job;
static struct merge_gallery *scan_gallery;
static struct merge_group selected_group;
static unsigned output_format;
static _Alignas(64) ps_assist assist;
static int helper_started;
#ifdef Z72_PIXEL_MERGE_PEER
static unsigned last_format,last_frames,last_elapsed_ms;

static void merge_diagnostics(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"format",LOAD(last_format));
    z72_diagnostics_u32(log,"frames",LOAD(last_frames));
    z72_diagnostics_u32(log,"elapsed_ms",LOAD(last_elapsed_ms));
    z72_diagnostics_u32(log,"state",LOAD(job.state));
    z72_diagnostics_u32(log,"result",LOAD(job.result));
    merge_output_log(log);
    z72_pixel_merge_peer_log(log);
}

static const struct z72_diagnostics_source merge_diagnostic_source={"pixel_merge",merge_diagnostics};
#endif

static void progress(unsigned percent)
{
    if (percent!=LOAD(job.percent)) STORE(job.percent,percent);
}

/* Leaving the progress screen (any other menu page, playback or shooting) cancels the
 * merge like the Cancel button: the worker stops and deletes the temporary file. */
int merge_stop_requested(void)
{
    return LOAD(job.cancel) || z72_photo_powering_off() || !merge_menu_current();
}

static void merge_worker(void *arg)
{
    (void)arg;
    for (;;) {
        unsigned state=LOAD(job.state);
        if (state==MERGE_SCANNING) {
            merge_gallery_scan(scan_gallery,merge_stop_requested);
        } else if (state==MERGE_WRITING) {
            unsigned ca=0,used=0;
#ifdef Z72_PIXEL_MERGE_PEER
            z72_u32 start=merge_tick();
            STORE(last_format,output_format);
            STORE(last_frames,selected_group.count);
            STORE(last_elapsed_ms,0);
            z72_pixel_merge_peer_reset();
#endif
            unsigned result=merge_write_image(selected_group.ids,selected_group.count,merge_stop_requested,
                                              &ca,&used,output_format,progress,helper_started ? &assist : 0);
            STORE(assist.state,PS_ASLEEP);
            STORE(job.ca,ca);
            STORE(job.used,used);
            STORE(job.frames,selected_group.count);
            STORE(job.result,result);
#ifdef Z72_PIXEL_MERGE_PEER
            STORE(last_elapsed_ms,merge_tick()-start);
#endif
        } else {
            merge_sleep(50);
            continue;
        }
        STORE(job.state,MERGE_IDLE);
    }
}

void merge_refresh_timers(void)
{
    /* Native display and menu activity have separate standby timestamps. */
    CALL(REFRESH_DISPLAY_TIMER,void,z72_u32)(3);
    CALL(REFRESH_STANDBY_TIMER,void,void)();
}

static void menu_watcher(void *arg)
{
    (void)arg;
    z72_u32 last_refresh=0;
    for (;;) {
        unsigned state=LOAD(job.state);
        if ((state==MERGE_SCANNING || state==MERGE_WRITING) && !merge_stop_requested()) {
            z72_u32 now=merge_tick();
            if (now-last_refresh>=DISPLAY_REFRESH_MS) {
                merge_refresh_timers();
                last_refresh=now;
            }
        }
        merge_menu_wake();
        merge_sleep(100);
    }
}

/* The other core of the master does bounded arithmetic only. The producer
 * reclaims unstarted work and joins any claimed slice before reusing it. */
static void merge_helper(void *arg)
{
    (void)arg;
    for (;;) {
        ps_assist_try(&assist);
        merge_sleep(ps_assist_state(&assist)==PS_ASLEEP ? 100 : 1);
    }
}

static int start_tasks(void)
{
    static int attempted,started;
    static _Alignas(4) unsigned char descriptors[3][28];
    static z72_u32 controls[3][8];
    if (!attempted) {
        attempted=1;
        const unsigned char *original=z72_native_task_template();
        started=original && z72_native_task_start(original,descriptors[0],controls[0],menu_watcher,1) &&
            z72_native_task_start(original,descriptors[1],controls[1],merge_worker,2);
        if (started) {
            /* Same background priority as the RAW preview tasks (movie_raw/record.c),
             * below the native GUI. Failing to start the helper is harmless. */
            z72_u32 low[7];
            for (unsigned i=0;i<sizeof(low);++i) ((unsigned char *)low)[i]=original[i];
            low[1]=30;
            helper_started=z72_native_task_start((const unsigned char *)low,descriptors[2],controls[2],
                                                  merge_helper,1);
        }
    }
    return started;
}

int merge_reserve(void)
{
    if (pixel_running() || z72_photo_powering_off() || !z72_shutter_input_active() || !start_tasks()) return 0;
    unsigned idle=MERGE_IDLE;
    if (!__atomic_compare_exchange_n(&job.state,&idle,MERGE_STARTING,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
    STORE(job.cancel,0);
    STORE(job.percent,0);
    return 1;
}

void merge_unreserve(void) { STORE(job.state,MERGE_IDLE); }

void merge_scan(struct merge_gallery *gallery)
{
    scan_gallery=gallery;
    STORE(job.state,MERGE_SCANNING);
}

void merge_output(const struct merge_group *group,unsigned format)
{
    selected_group=*group;
    output_format=format;
    STORE(job.percent,0);
    STORE(job.result,0);
    STORE(job.used,0);
    STORE(job.frames,0);
    STORE(job.state,MERGE_WRITING);
}

void merge_set_cancel(int cancel) { STORE(job.cancel,(unsigned)cancel); }

struct merge_status merge_get_status(void)
{
    unsigned state=LOAD(job.state);
    return (struct merge_status){state,LOAD(job.cancel),LOAD(job.percent),LOAD(job.result),LOAD(job.ca),
                                 LOAD(job.used),LOAD(job.frames)};
}

static int owns_photo(void)
{
    return LOAD(job.state)!=MERGE_IDLE || merge_menu_holds_shutter();
}

static int merge_shutter(z72_u32 event)
{
    /* Hold matching release edges even if the user leaves the progress page. */
    static unsigned held;
    unsigned bit;
    switch (event) {
    case 0x1022aa83u: bit=1; break;
    case 0x1022aa5du: bit=2; break;
    case 0x1022a9edu:
        bit=held&1; held&=~1u; return bit!=0;
    case 0x1022aa25u:
        bit=held&2; held&=~2u; return bit!=0;
    default: return 0;
    }
    if (!(held&bit) && !owns_photo()) return 0;
    held|=bit;
    return 1;
}

static int prepare(void)
{
    return WORD(REFRESH_DISPLAY_TIMER&~1u)==0x4604b510u &&
        WORD(REFRESH_STANDBY_TIMER&~1u)==0x22004931u && merge_menu_prepare();
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_pixel_merge={
    .prepare_hooks=prepare,.resources=&pixel_merge_resources,.menu_input=&pixel_merge_input,
#ifdef Z72_PIXEL_MERGE_PEER
    .diagnostics=&merge_diagnostic_source,
#endif
    .consume_shutter=merge_shutter,.owns_photo_capture=owns_photo
};
