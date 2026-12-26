/* SPDX-License-Identifier: MIT */
/* Queue closed JPEG and NEF files from the image notice and fill missing Exif lens brands
 * on the plugin's own task.
 *
 * - Notice: Z72_PHOTO_IMAGE_NOTICE with event 0x041f0002 and a pointer to the
 *   DCIM id, filtered and queued exactly as ftp_upload/service.c does
 *   (ftp_image_before/ftp_image_after). The callbacks only copy the id.
 * - Task: z72_native_task_start (sdk/core/native_task.h), as pixel_merge/job.c.
 * - Path: dcim_file_path resolves the physical file from its complete DCF id.
 * - Files taken while another feature owns photo capture (pixel shift series,
 *   pre-capture, trap focus, a running merge) are not queued; pixel shift
 *   rewrites its own frames. */
#include "features.h"
#include "photo_capture_hooks.h"
#include "photo_capture_state.h"
#include "native_task.h"
#include "dcim_index.h"
#include "lens_exif.h"

typedef z72_u32 u32;
#define LX_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { LX_CAPACITY=64, LX_NOTICES=8, LX_IMAGE_CLOSED=0x041f0002u, LX_IDLE_WAITS=8 };

static u32 lx_queue[LX_CAPACITY],lx_read,lx_write,lx_guard,lx_dropped;
static struct { u32 busy,id; } lx_notices[LX_NOTICES];
static u32 lx_results[LENS_EXIF_RESULTS];
static int lx_started;

static u32 lx_load(const u32 *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static void lx_store(u32 *p,u32 value) { __atomic_store_n(p,value,__ATOMIC_RELEASE); }
static void lx_sleep(u32 ms) { LX_CALL(0x103dc539u,void,u32)(ms); }

static u32 lx_image_before(u32 event,u32 argument)
{
    if (!lens_exif_enabled() || event!=LX_IMAGE_CLOSED || (argument&3u) ||
        argument<0xb1800000u || argument>0xb5f00000u-20u) return 0;
    u32 id=*(const u32 *)argument;
    if ((id&15u)>1u || !dcim_card_id(id) || !__atomic_load_n(&lx_started,__ATOMIC_ACQUIRE) ||
        z72_photo_capture_owned(0)) return 0;
    for (u32 i=0;i<LX_NOTICES;++i) {
        u32 free=0;
        if (!__atomic_compare_exchange_n(&lx_notices[i].busy,&free,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))
            continue;
        lx_notices[i].id=id;
        return i+1;
    }
    __atomic_add_fetch(&lx_dropped,1,__ATOMIC_RELAXED);
    return 0;
}

static void lx_image_after(u32 token)
{
    u32 i=token-1,id=lx_notices[i].id;
    lx_store(&lx_notices[i].busy,0);
    u32 free=0;
    if (!__atomic_compare_exchange_n(&lx_guard,&free,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
        __atomic_add_fetch(&lx_dropped,1,__ATOMIC_RELAXED);
        return;
    }
    u32 write=lx_load(&lx_write),read=lx_load(&lx_read);
    if (write-read==LX_CAPACITY) __atomic_add_fetch(&lx_dropped,1,__ATOMIC_RELAXED);
    else {
        lx_queue[write%LX_CAPACITY]=id;
        lx_store(&lx_write,write+1u);
    }
    lx_store(&lx_guard,0);
}

static const struct z72_photo_capture_events lx_photo_events={
    .notices={[Z72_PHOTO_IMAGE_NOTICE]={lx_image_before,lx_image_after}}
};

/* Disabling the option also stops work already dequeued by the worker. */
static int lx_stop(void)
{
    return !lens_exif_enabled() || z72_photo_powering_off() || z72_photo_capture_owned(0);
}

static void lx_process(u32 id)
{
    char path[DCIM_PATH_BYTES];
    int format=(id&15u)==1u ? DCIM_MEDIA_NEF : DCIM_MEDIA_JPEG;
    u32 tries=0;
    while (dcim_file_path(id,path)!=format) {
        if (++tries==15) {
            __atomic_add_fetch(&lx_results[LENS_EXIF_OPEN],1,__ATOMIC_RELAXED);
            return;
        }
        lx_sleep(40);
    }
    enum lens_exif_result result=format==DCIM_MEDIA_NEF ? lens_exif_rewrite(path,lx_stop) :
        lens_exif_rewrite_jpeg(path,lx_stop);
    __atomic_add_fetch(&lx_results[result],1,__ATOMIC_RELAXED);
}

static void lx_worker(void *arg)
{
    (void)arg;
    u32 waits=0;
    for (;;) {
        u32 read=lx_load(&lx_read);
        if (read==lx_load(&lx_write)) {
            lx_sleep(250);
            continue;
        }
        if (!lens_exif_enabled()) {
            lx_store(&lx_read,lx_load(&lx_write));
            continue;
        }
        /* No card writes while powering off or while another feature owns capture. */
        if (z72_photo_powering_off() || z72_photo_capture_owned(0)) {
            lx_sleep(250);
            continue;
        }
        /* Prefer the gap after a burst, but never stall the queue for long. */
        if (!z72_photo_capture_idle() && waits<LX_IDLE_WAITS) {
            ++waits;
            lx_sleep(250);
            continue;
        }
        waits=0;
        lx_process(lx_queue[read%LX_CAPACITY]);
        lx_store(&lx_read,read+1u);
    }
}

int lens_exif_start(void)
{
    static _Alignas(4) unsigned char descriptor[28];
    static u32 control[8];
    if (__atomic_load_n(&lx_started,__ATOMIC_ACQUIRE)) return 1;
    if (!z72_photo_capture_hooks_active()) return 0;
    const unsigned char *original=z72_native_task_template();
    if (!original || (int)control[0]) return 0;
    int started=z72_native_task_start(original,descriptor,control,lx_worker,1);
    __atomic_store_n(&lx_started,started,__ATOMIC_RELEASE);
    return started;
}

static void lx_install(void)
{
    if (lens_exif_enabled()) lens_exif_start();
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_lens_exif={
    .load_settings=lens_exif_load,.install_hooks=lx_install,.setup=&lens_exif_menu,
    .photo_events=&lx_photo_events
};
