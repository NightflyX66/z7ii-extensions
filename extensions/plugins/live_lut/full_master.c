/* SPDX-License-Identifier: MIT */
#include "full_master.h"
#include "jpeg_preview.h"
#include "photo_capture_state.h"
#include "full_copy.h"
#include "card_read.h"
#include "../flexible_color/flexible.h"
#include "features.h"
#include "isp_peer.h"
#include "extension_settings.h"
#include "host_version.h"
#include "full_pixels.h"
#include "glow_settings.h"
#include "direct64.h"
#include "slave_peer.h"
#include "shutter_input.h"
#include "subject_af.h"
#include "full_domain0.h"
#include "full_unpack.h"

static struct lut_peer *remote;
/* One full-capacity master allocation for the life of the module.
 * The idle slave retains the last committed payload until settings save. */
static u32 *table,*remote_table;
static u32 candidate_bytes;
static u32 enabled,worker_mask,loaded,requested,changing,selected;
static u32 base_paused,lookup_wanted;
static u32 grain_enabled,glow_mode,glow_strength=GLOW_MEDIUM;
static u32 grain_level=FILM_GRAIN_MEDIUM;
static u32 grain_size=FILM_GRAIN_FINE,grain_bias=FILM_GRAIN_BIAS_DEFAULT;
static u32 lut_selected,blocked_full_press;
static enum z72_inline_result release_hook=Z72_INLINE_BUSY;
enum { RELEASE_SINGLE=0, RELEASE_CONTINUOUS=1, RELEASE_TIMER=4, TIMER_SHOT_COUNT=0x111c };
enum { SAVED_TIMER_COUNT, SAVED_BURST, SAVED_RELEASE_WORDS };
static u32 saved_release[SAVED_RELEASE_WORDS],release_retry_after;

/* R3 stored only the timer count. Zero in the second word means there is
 * no burst to restore; 1 through 3 encode the three stock speeds. */
static int valid_saved_release(const u32 *words,u32 count)
{
    if (count!=1 && count!=SAVED_RELEASE_WORDS) return 0;
    u32 timer=words[SAVED_TIMER_COUNT];
    return (timer==0 || (timer>=2 && timer<=9)) && (count==1 || words[SAVED_BURST]<=3);
}

static struct extension_settings_file release_settings=
    Z72_EXTENSION_SETTINGS("LUTTIMER",0x31544c52u,0);

void full_load_release(void)
{
    extension_settings_load_record(&release_settings,saved_release,SAVED_RELEASE_WORDS,valid_saved_release);
}

int full_burst_suspended(void)
{
    return saved_release[SAVED_BURST]!=0;
}

u32 full_grain_enabled(void)
{
    return __atomic_load_n(&grain_enabled,__ATOMIC_ACQUIRE);
}

void full_set_grain(u32 value)
{
    __atomic_store_n(&grain_enabled,value,__ATOMIC_RELEASE);
}

u32 full_glow_mode(void) { return __atomic_load_n(&glow_mode,__ATOMIC_ACQUIRE); }
void full_set_glow_mode(u32 value) { __atomic_store_n(&glow_mode,value,__ATOMIC_RELEASE); }
u32 full_glow_strength(void) { return __atomic_load_n(&glow_strength,__ATOMIC_ACQUIRE); }
void full_set_glow_strength(u32 value) { __atomic_store_n(&glow_strength,value,__ATOMIC_RELEASE); }

static u32 active_glow(void)
{
    u32 mode=full_glow_mode();
    return mode ? (mode<<GLOW_MODE_SHIFT) | (full_glow_strength()<<GLOW_STRENGTH_SHIFT) : 0;
}

u32 full_grain_level(void)
{
    return __atomic_load_n(&grain_level,__ATOMIC_ACQUIRE);
}

void full_set_grain_level(u32 level)
{
    __atomic_store_n(&grain_level,level,__ATOMIC_RELEASE);
}

u32 full_grain_size(void) { return __atomic_load_n(&grain_size,__ATOMIC_ACQUIRE); }
void full_set_grain_size(u32 size) { __atomic_store_n(&grain_size,size,__ATOMIC_RELEASE); }
u32 full_grain_bias(void) { return __atomic_load_n(&grain_bias,__ATOMIC_ACQUIRE); }
void full_set_grain_bias(u32 bias) { __atomic_store_n(&grain_bias,bias,__ATOMIC_RELEASE); }

static u32 active_grain_level(void)
{
    return full_grain_enabled() ? full_grain_level() : FILM_GRAIN_OFF;
}

/* The stock release and c2 menus and the SDK setter share this entry. */
static const struct z72_inline_site release_write_site={
    .site=0x103e37dcu,.original=0x41f0e92du,.continuation=0x46052700u,.island=0x100ffd80u
};

__attribute__((naked,noinline)) static u32 native_release_write(u32 property,u32 value)
{
    __asm__ volatile("push.w {r4-r8,lr}\n ldr.w pc,1f\n .p2align 2\n1: .word 0x103e37e1");
}

static int full_lut_selected(void)
{
    return __atomic_load_n(&lut_selected,__ATOMIC_ACQUIRE);
}

static int full_requires_single(void)
{
    return (full_lut_selected() || full_grain_enabled() || full_glow_mode()) && cloud_photo_mode();
}

static u32 release_write(u32 property,u32 value)
{
    if (!value || (property!=Z72_PHOTO_RELEASE_MODE && property!=Z72_PHOTO_SELF_TIMER &&
                   property!=TIMER_SHOT_COUNT) || !full_requires_single())
        return native_release_write(property,value);
    if (property==TIMER_SHOT_COUNT) return z72_photo_property(TIMER_SHOT_COUNT)==1;
    if (property==Z72_PHOTO_RELEASE_MODE && value!=RELEASE_TIMER) value=RELEASE_SINGLE;
    else if (z72_photo_property(TIMER_SHOT_COUNT)!=1) return 0;
    return native_release_write(property,value);
}

static int install_release_hook(void)
{
    if (release_hook==Z72_INLINE_BUSY) {
        if (!z72_shutter_input_ready() || !z72_shutter_input_install()) return 0;
        release_hook=z72_inline_entry_install(&release_write_site,(u32)release_write);
    }
    return release_hook==Z72_INLINE_READY;
}

static int full_single_release(void)
{
    u32 mode=z72_photo_property(Z72_PHOTO_RELEASE_MODE);
    return (mode==RELEASE_SINGLE || mode==RELEASE_TIMER) &&
           ((mode==RELEASE_SINGLE && !z72_photo_property(Z72_PHOTO_SELF_TIMER)) ||
            z72_photo_property(TIMER_SHOT_COUNT)==1);
}

int full_guard_shutter(u32 callback)
{
    enum { FULL_UP=0x1022aa25u, FULL_DOWN=0x1022aa5du };
    /* Pair a blocked press with its release across changes to the photo effects. */
    if (callback==FULL_UP) {
        int blocked=blocked_full_press;
        blocked_full_press=0;
        return blocked;
    }
    if (callback==FULL_DOWN && (blocked_full_press || (full_requires_single() &&
        (__atomic_load_n(&base_paused,__ATOMIC_ACQUIRE) || !full_single_release())))) {
        blocked_full_press=1;
        return 1;
    }
    return 0;
}

static struct z72_subject_af_task workers[2];
static u32 worker_starting;
static _Alignas(64) unsigned char tiles[2][2*FULL_ROWS*FULL_WIDTH];

static u32 servicing,master_shot,heartbeat_ms;
static void assist0(void *unused);
static void assist1(void *unused);

static void start_workers(void)
{
    if(__atomic_load_n(&worker_mask,__ATOMIC_ACQUIRE)==3u ||
       __atomic_exchange_n(&worker_starting,1,__ATOMIC_ACQUIRE)) return;
    u32 mask=__atomic_load_n(&worker_mask,__ATOMIC_RELAXED);
    if(!(mask&2u) && z72_subject_af_start_task(&workers[1],2,assist1)) mask|=2u;
    if(!(mask&1u) && z72_subject_af_start_task(&workers[0],1,assist0)) mask|=1u;
    __atomic_store_n(&worker_mask,mask,__ATOMIC_RELEASE);
    __atomic_store_n(&worker_starting,0,__ATOMIC_RELEASE);
}

/* The menu owns the initial transaction. Worker zero can reload the
 * committed file after returning from another mode. Both use service_gate. */
struct raw_source {
    char path[7+CLOUD_FILENAME];
    u32 seed,checksum;
};
static struct raw_source raw_saved,raw_candidate;
static u32 service_gate,stream_id,preparing,raw_error;
static u32 *stream_file;
static unsigned char *stream_buffer;
enum { STREAM_STRIDE=RAW_CHUNK+256, STREAM_COPY_FAILED=RAW_CHUNKS+1 };
/* One outstanding job. A nonzero block number owns its input until the
 * transfer worker publishes a result. The caller owns card I/O and hash. */
static u32 stream_copy_job;

static void stream_stop(void)
{
    if(!remote->stream.ticket) return;
    remote->stream.ticket=0;
    z72_slave_peer_clean(&remote->stream,sizeof(remote->stream));
}

static int stream_keep(void)
{
    return !z72_photo_powering_off() && (preparing || __atomic_load_n(&lookup_wanted,__ATOMIC_ACQUIRE));
}

static int stream_wait(u32 count,int ready)
{
    for(u32 i=0;i<3000 && stream_keep();++i) {
        z72_slave_peer_invalidate(&remote->ack,sizeof(remote->ack));
        if(remote->ack.ticket==stream_id) {
            if(remote->ack.ready>=2) return 0;
            if(remote->ack.received>=count && (!ready || remote->ack.ready==1)) return 1;
        }
        FN(0x103dc539u,void,u32)(1);
    }
    return 0;
}

static unsigned char *stream_input(u32 i)
{
    return stream_buffer+(i&1u)*STREAM_STRIDE;
}

static int stream_read(u32 i)
{
    unsigned char *input=stream_input(i);
    for(u32 offset=0;offset<RAW_CHUNK;offset+=65536) {
        int last=i+1==RAW_CHUNKS && offset+65536==RAW_CHUNK;
        if(!stream_keep() || !card_read(stream_file,input+offset,65536+64,65536,last))
            return 0;
    }
    return 1;
}

static int stream_copy(u32 i)
{
    /* When sending i, the peer must have finished reading i-2. */
    if(!stream_wait(i ? i-1 : 0,0)) return 0;
    unsigned char *dst=lut_packed_slot(remote,i),*src=stream_input(i);
    int copied=lut_domain0_copy(dst,src);
    if(copied==LUT_DMA_UNCONFIRMED) return 0;
    if(copied==LUT_DMA_CPU) {
        full_copy_aligned(dst,src,RAW_CHUNK);
        full_tile_sync(dst,RAW_CHUNK,1);
    }
    remote->stream.sent=i+1;
    z72_slave_peer_clean(&remote->stream,sizeof(remote->stream));
    return 1;
}

static int service_stream_copy(void)
{
    u32 job=__atomic_load_n(&stream_copy_job,__ATOMIC_ACQUIRE);
    if(!job || job==STREAM_COPY_FAILED) return 0;
    int ok=stream_copy(job-1);
    __atomic_store_n(&stream_copy_job,ok ? 0 : STREAM_COPY_FAILED,__ATOMIC_RELEASE);
    return 1;
}

static int raw_expand(u32 *out)
{
    u32 hash=remote->stream.seed;
    int async=__atomic_load_n(&worker_mask,__ATOMIC_ACQUIRE)&2u;
    if(!stream_read(0)) return 0;
    for(u32 i=0;i<RAW_CHUNKS;++i) {
        if(async) __atomic_store_n(&stream_copy_job,i+1,__ATOMIC_RELEASE);
        else if(!stream_copy(i)) return 0;
        int ok=i+1==RAW_CHUNKS || stream_read(i+1);
        if(ok) hash=unpack_raw_main(out+i*(RAW_CHUNK/3),stream_input(i),hash);
        if(async) {
            /* Drain on card errors too, before closing the ticket or
             * letting another load touch either pair of buffers. */
            u32 job;
            while((job=__atomic_load_n(&stream_copy_job,__ATOMIC_ACQUIRE)) &&
                  job!=STREAM_COPY_FAILED)
                FN(0x103dc539u,void,u32)(1);
            if(job==STREAM_COPY_FAILED) ok=0;
            __atomic_store_n(&stream_copy_job,0,__ATOMIC_RELEASE);
        }
        if(!ok) return 0;
    }
    return hash==remote->stream.checksum && stream_wait(RAW_CHUNKS,1);
}

static int stream_load(const struct raw_source *source)
{
    u32 file[10];
    _Alignas(64) u32 header[16];
    if(loan.lease || !lut_dma_drained()) return 0;
    if(!stream_buffer) {
        void *buf=Z72_CARD_CALL(0x1034fe31u,void *,u32,u32)(2*STREAM_STRIDE+255u,1u);
        if(!buf) return 0;
        stream_buffer=(void *)(((u32)buf+255u)&~255u);
    }
    if(!card_open(file,source->path)) return 0;
    int ok=!file[7] && file[6]==RAW_BYTES+16 && card_read(file,header,64,16,0) &&
           header[0]==0x34443359u && header[1]==source->checksum &&
           header[2]==FULL_EDGE && header[3]==RAW_BYTES;
    if(ok) {
        if(!++stream_id) ++stream_id;
        remote->stream.seed=source->seed;
        remote->stream.checksum=source->checksum;
        remote->stream.sent=0;
        remote->stream.ticket=stream_id;
        remote->heartbeat=stream_id;
        z72_slave_peer_clean(&remote->heartbeat,4);
        z72_slave_peer_clean(&remote->stream,sizeof(remote->stream));
        __atomic_store_n(&stream_file,file,__ATOMIC_RELEASE);
        direct_begin(0,RAW_BYTES,stream_keep);
        __atomic_store_n(&stream_file,0,__ATOMIC_RELEASE);
        ok=direct_state==9;
    }
    if(!card_close(file) || !ok) {
        stream_stop();
        direct_close();
        return 0;
    }
    return 1;
}

static int renew_owner(void)
{
    u32 now=FN(0x1062e59du,u32,void)();
    int live=__atomic_load_n(&lookup_wanted,__ATOMIC_ACQUIRE) && cloud_photo_mode() &&
             !z72_photo_powering_off();
    /* The native UI clock can pause. Keep the liveness signal moving
     * while the worker continues to run, even with a frozen UI clock. */
    static u32 polls;
    if((live && (!remote->heartbeat || now-heartbeat_ms>=50 || ++polls>=16)) ||
       (!live && remote->heartbeat)) {
        polls=0;
        heartbeat_ms=now;
        u32 next=remote->heartbeat+1u;
        remote->heartbeat=live ? (next ? next : 1u) : 0;
        z72_slave_peer_clean(&remote->heartbeat,4);
    }
    return live;
}

/* Worker zero pins the selected generation before starting a build.
 * Selection changes cancel it outside the color publication lock. */
static void direct_service(void)
{
    static u32 attempted,retry_at;
    z72_slave_peer_invalidate(&remote->busy,8);
    u32 request=*(volatile u32 *)&remote->direct_request;
    if(!renew_owner()) {
        stream_stop();
        if(servicing) direct_close();
        __atomic_store_n(&servicing,0,__ATOMIC_RELEASE);
        attempted=0;
        return;
    }
    if(remote->control.bytes==RAW_BYTES) {
        z72_slave_peer_invalidate(&remote->resident,sizeof(remote->resident));
        if(servicing && remote->resident.held && (!request || request==master_shot || direct_valid())) {
            if(request) master_shot=request;
            return;
        }
        if(servicing) {
            stream_stop();
            direct_close();
            __atomic_store_n(&servicing,0,__ATOMIC_RELEASE);
            return;
        }
        /* Browsing may temporarily reselect the last committed slot.
         * Only explicit confirmation or returning to live view needs I/O. */
        if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE) || cloud_picker_is_active() ||
           request || remote->resident.held || attempted>=4 ||
           (attempted && (int32_t)(heartbeat_ms-retry_at)<0)) return;
        __atomic_store_n(&servicing,1,__ATOMIC_RELEASE);
        if(stream_load(&raw_saved)) {
            __atomic_store_n(&raw_error,0,__ATOMIC_RELEASE);
            FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
            remote->control.ticket=stream_id;
            z72_slave_peer_clean(&remote->control,sizeof(remote->control));
            FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
            attempted=0;
        } else {
            __atomic_store_n(&servicing,0,__ATOMIC_RELEASE);
            if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE) || cloud_picker_is_active()) {
                attempted=0;
                return;
            }
            retry_at=heartbeat_ms+250*++attempted;
            if(attempted==4) __atomic_store_n(&raw_error,1,__ATOMIC_RELEASE);
        }
        return;
    }
    if(servicing) {
        if(!request || request==master_shot) return;
        if(direct_valid()) {
            master_shot=request;
            return;
        }
        direct_close();
        __atomic_store_n(&servicing,0,__ATOMIC_RELEASE);
    }
    if(request || attempted>=4 || (attempted && (int32_t)(heartbeat_ms-retry_at)<0)) return;
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if(enabled && !changing)
        __atomic_store_n(&servicing,1,__ATOMIC_RELEASE);
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    if(!servicing) return;
    master_shot=request;
    direct_begin(table,remote->control.bytes,renew_owner);
    if(direct_state==9) attempted=0;
    else {
        ++attempted;
        retry_at=FN(0x1062e59du,u32,void)()+250*attempted;
    }
    if(direct_state!=9) __atomic_store_n(&servicing,0,__ATOMIC_RELEASE);
}

/* Each worker owns its lane even when it interrupts a warm-up. A job
 * arriving before publication uses the existing lossless decoder. */
static int run_tile(unsigned index)
{
    struct lut_lane *lane=&remote->lanes[index];
    unsigned char *tile=tiles[index];
    z72_slave_peer_invalidate(&lane->job,sizeof(lane->job));
    u32 next=*(volatile u32 *)&lane->job.serial;
    u32 width=lane->job.width,rows=lane->job.rows;
    u32 weight=lane->job.weight;
    if(next==lane->completed || !lut_job_valid(width,rows,weight!=0)) return 0;
    u32 bytes=(weight ? 2u : 1u)*rows*width;
    int raw=weight && remote->control.bytes==RAW_BYTES;
    u32 pinned=raw ? pin_lookup() : 0;
    lane->rejected=raw && !pinned;
    if(!lane->rejected) {
        full_tile_sync(lane->tile,bytes,0);
        full_copy_aligned(tile,lane->tile,bytes);
        if(weight) {
            full_strip_pinned(tile,width,rows,table,pinned,weight,lane->job.grain);
            unpin_lookup(pinned);
        } else {
            film_grain_tile(tile,width,rows,lane->job.grain);
        }
        full_copy_aligned(lane->tile,tile,bytes);
        full_tile_sync(lane->tile,bytes,1);
    }
    lane->completed=next;
    z72_slave_peer_clean(&lane->completed,8);
    return 1;
}

/* Worker zero owns the lease. The low bits assign disjoint 32 KiB
 * batches; the high bit pins the mapping while worker one writes. */
enum { WARM_BATCH=32, WARM_END=65536, WARM_PIN=1u<<17 };
static u32 warm_next=WARM_END;
static u32 *warm_out;
static const u32 *warm_source;
static unsigned warm_bytes;

static int help_expand(void)
{
    u32 first=__atomic_load_n(&warm_next,__ATOMIC_ACQUIRE);
    if(first>=WARM_END || !direct_context()) return 0;
    if(!__atomic_compare_exchange_n(&warm_next,&first,(first+WARM_BATCH)|WARM_PIN,
                                    0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return first<WARM_END;
    direct_columns(warm_out+256*first,warm_source,warm_bytes,first,first+WARM_BATCH);
    __atomic_fetch_and(&warm_next,~WARM_PIN,__ATOMIC_RELEASE);
    return 1;
}

static int master_expand(u32 *out,const u32 *source,unsigned bytes,int (*keep)(void))
{
    warm_out=out;
    warm_source=source;
    warm_bytes=bytes;
    __atomic_store_n(&warm_next,0,__ATOMIC_RELEASE);
    int live=1;
    for(;;) {
        u32 first=__atomic_fetch_add(&warm_next,WARM_BATCH,__ATOMIC_ACQ_REL)&~WARM_PIN;
        if(first>=WARM_END) break;
        if(!keep()) { live=0; break; }
        run_tile(0);
        direct_columns(out+256*first,source,bytes,first,first+WARM_BATCH);
    }
    /* Close admission before draining the last batch, even on cancellation.
     * Only this background worker waits; the JPEG task never joins it. */
    __atomic_fetch_or(&warm_next,WARM_END,__ATOMIC_ACQ_REL);
    while(__atomic_load_n(&warm_next,__ATOMIC_ACQUIRE)&WARM_PIN)
        Z72_CARD_CALL(0x103dc539u,void,u32)(1);
    return live;
}

static void assist(unsigned index)
{
    u32 active_polls=0;
    for(;;) {
        if(index && service_stream_copy()) {
            active_polls=12;
            continue;
        }
        if(!index && !__atomic_exchange_n(&service_gate,1,__ATOMIC_ACQUIRE)) {
            direct_service();
            __atomic_store_n(&service_gate,0,__ATOMIC_RELEASE);
        }
        if(run_tile(index)) {
            active_polls=12;
            continue;
        }
        if(full_master_grain_worker(index)) {
            active_polls=12;
            continue;
        }
        if(index && help_expand()) continue;
        u32 delay=__atomic_load_n(&enabled,__ATOMIC_ACQUIRE) ? 3 : 50;
        if(active_polls) { --active_polls; delay=1; }
        if(index && __atomic_load_n(&stream_file,__ATOMIC_ACQUIRE)) delay=1;
        Z72_CARD_CALL(0x103dc539u,void,u32)(delay);
    }
}

static void assist0(void *unused) { (void)unused; assist(0); }
static void assist1(void *unused) { (void)unused; assist(1); }

static int remote_wake_supported;

static int connect_jpeg(void)
{
    if(remote) return 1;
    if(z72_host_detect()!=Z72_HOST_R5) return 0;
    const volatile struct z72_isp_peer_directory *directory=(const void *)z72_slave_peer_image();
    if(!directory) return 0;
    z72_slave_peer_invalidate(directory,sizeof(*directory));
    if(directory->marker!=ISP_PEER_DIRECTORY_MAGIC) return 0;
    const volatile struct z72_slave_peer_header *header=&directory->jpeg;
    if(header->protocol!=LUT_PEER_PROTOCOL || header->version!=LUT_PEER_VERSION ||
       header->bytes!=sizeof(struct lut_peer)) return 0;
    struct lut_peer *peer=z72_slave_peer_alias((u32)header->mailbox,sizeof(*peer));
    u32 offset=(u32)peer-(u32)directory;
    if(!peer || offset<64 || offset>Z72_SLAVE_MAX_IMAGE-sizeof(*peer)) return 0;
    z72_slave_peer_invalidate(&peer->ready,4);
    if(!peer->ready) return 0;
    remote_wake_supported=directory->wake_command==Z72_SLAVE_WAKE_COMMAND;
    remote=peer;
    return 1;
}

#ifdef Z72_SKIN_SOFTENING
struct z72_skin_peer *full_skin_jpeg_peer(void)
{
    return connect_jpeg() ? &remote->skin : 0;
}
#endif

#ifdef Z72_PHOTO_XPAN
int full_xpan_jpeg_set(uint32_t area)
{
    if (!connect_jpeg()) return 0;
    z72_slave_peer_invalidate(&remote->xpan_ready,sizeof(remote->xpan_ready));
    if (remote->xpan_ready!=(LUT_XPAN_JPEG_READY|LUT_XPAN_PREVIEWS_READY)) return 0;
    __atomic_store_n(&remote->xpan_area,area,__ATOMIC_RELEASE);
    z72_slave_peer_clean(&remote->xpan_area,sizeof(remote->xpan_area));
    return 1;
}
#endif

#ifdef Z72_DATE_STAMP
int z72_stamp_remote_ready(void)
{
    if (!connect_jpeg()) return 0;
    z72_slave_peer_invalidate(&remote->xpan_ready,sizeof(remote->xpan_ready));
    return (remote->xpan_ready&LUT_XPAN_JPEG_READY)!=0;
}

void z72_stamp_remote_publish(const struct stamp_style *style)
{
    if (remote) z72_stamp_publish(&remote->stamp,style,1);
}
#endif

int full_grain_ready(void)
{
    return connect_jpeg() && install_release_hook();
}

/* Only the photo GUI writes these settings after startup, on their own cache line. */
void full_update_grain(void)
{
    static int attempted;
    u32 level=active_grain_level();
    u32 glow=active_glow();
    if(!remote && (!(level || glow) || !connect_jpeg())) return;
    if((level || glow) && release_hook!=Z72_INLINE_READY) return;
    if(level && !attempted) {
        start_workers();
        attempted=1;
    }
    if(level || glow) {
        full_master_grain_install();
        z72_film_master_preview_install();
    }
    u32 workers=__atomic_load_n(&worker_mask,__ATOMIC_ACQUIRE);
    u32 packed=level | (full_grain_size()<<8) | (full_grain_bias()<<16) | (workers<<24) | glow;
    if(remote->grain==packed) return;
    __atomic_store_n(&remote->grain,packed,__ATOMIC_RELEASE);
    z72_slave_peer_clean(&remote->grain,sizeof(remote->grain));
}

uint32_t full_master_grain_settings(void)
{
    /* The alternate master encoder gets its own luma effects path.
     * The existing LUT transaction still owns L-slot color processing. */
    if(full_lut_selected() && cloud_photo_mode() && cloud_lut_strength()) return 0;
    u32 level=active_grain_level();
    u32 glow=active_glow();
    if(!level && !glow) return 0;
    return level | (full_grain_size()<<8) | (full_grain_bias()<<16) |
           (__atomic_load_n(&worker_mask,__ATOMIC_ACQUIRE)<<24) | glow;
}

/* Validate every variable-length reference before either E6 uses the
 * hot lookup path. The pair checksum alone does not bound indices. */
static int valid_wide(const u32 *data,u32 bytes)
{
    u32 count=data[0],parts=data[1];
    if(!count || count>(1u<<19) || !parts || parts>(1u<<18) || data[2] || data[3] ||
       WIDE_DIRECTORY+count*9+parts*8>bytes) return 0;
    const full_pair *block=(const full_pair *)(data+4);
    for(u32 i=0;i<65536*8;++i,block+=5)
        for(u32 c=0;c<3;++c)
            if(wide_id(block,c)>=count) return 0;
    const full_pair *refs=(const full_pair *)(data+WIDE_DIRECTORY/4);
    const unsigned char *high=(const unsigned char *)(refs+count*4);
    for(u32 id=0;id<count;++id)
        for(u32 k=0;k<4;++k)
            if(wide_part(refs,high,id,k)>=parts) return 0;
    return 1;
}

static int read_table(const char *filename,int load,u32 preview_hash)
{
    char path[7+CLOUD_FILENAME]="?:\\LUT\\";
    path[0]=extension_settings_module_drive();
    u32 n=7;
    while(*filename && n<sizeof(path)-1) path[n++]=*filename++;
    if(*filename || n<12 || !path[0]) return 0;
    path[n-3]='Y';
    path[n-2]='3';
    path[n-1]='D';
    u32 file[10];
    if(!card_open(file,path)) return 0;
    _Alignas(64) u32 info[16];
    int ok=!file[7] && file[6]>=16 && card_read(file,info,sizeof(info),16,0)
        && info[2]==FULL_EDGE && info[3]==file[6]-16 &&
        ((info[0]==0x34443359u && info[3]==RAW_BYTES) ||
         (info[0]==0x32443359u && info[3]==FULL_BYTES) ||
         (info[0]==0x33443359u && info[3]>FULL_BYTES && info[3]<=WIDE_LIMIT && !(info[3]&63u)));
    if(!load || !ok) return card_close(file) && ok;
    if(info[3]==RAW_BYTES) {
        if(!card_close(file)) return 0;
        candidate_bytes=RAW_BYTES;
        start_workers();
        if(!(__atomic_load_n(&worker_mask,__ATOMIC_ACQUIRE)&1u)) return 0;
        for(u32 i=0;i<=n;++i) raw_candidate.path[i]=path[i];
        raw_candidate.seed=preview_hash;
        raw_candidate.checksum=info[1];
        return stream_load(&raw_candidate);
    }
    if(!table) {
        void *buffer=Z72_CARD_CALL(0x1034fe31u,void *,u32,u32)(WIDE_LIMIT+127u,1u);
        if(!buffer) { card_close(file); return 0; }
        table=(void *)(((u32)buffer+63u)&~63u);
    }
    candidate_bytes=info[3];
    unsigned char *data=(void *)table;
    for(u32 pos=0;ok && pos<candidate_bytes;) {
        u32 left=candidate_bytes-pos;
        u32 bytes=left<65536 ? left : 65536;
        ok=card_read(file,data+pos,(bytes+64u)&~63u,bytes,bytes==left);
        pos+=bytes;
    }
    if(!card_close(file) || !ok) return 0;
    for(u32 i=0;i<candidate_bytes;++i) preview_hash=(preview_hash^data[i])*16777619u;
    return preview_hash==info[1] && (candidate_bytes==FULL_BYTES || valid_wide(table,candidate_bytes));
}

int full_available(const char *filename)
{
    return connect_jpeg() && z72_isp_peer_connect() && read_table(filename,0,0);
}

/* The color publisher serializes control changes. Do not hold its mutex
 * across file I/O or rebuilding the fast columns. */
static void update_enabled(u32 paused)
{
    int want=selected && selected==loaded;
    __atomic_store_n(&lut_selected,want,__ATOMIC_RELEASE);
    int photo=want && !changing && cloud_photo_mode();
    u32 active=photo && !paused && full_single_release();
    /* The worker and its peer lease can stay live while JPEG dispatch is paused. */
    __atomic_store_n(&lookup_wanted,active || (photo && paused),__ATOMIC_RELEASE);
    u32 weight=lut_strength_weight(cloud_lut_strength());
    if(!remote || (active==enabled && weight==remote->control.weight)) return;
    remote->control.enabled=active;
    remote->control.weight=weight;
    z72_slave_peer_clean(&remote->control,sizeof(remote->control));
    __atomic_store_n(&enabled,active,__ATOMIC_RELEASE);
}

void full_enable(u32 slot)
{
    selected=slot;
    update_enabled(0);
    __atomic_store_n(&base_paused,0,__ATOMIC_RELEASE);
}

int full_pause_base(u32 slot)
{
    if(!slot || slot!=selected || slot!=loaded || changing || !remote ||
       remote->control.bytes!=RAW_BYTES) return 0;
    __atomic_store_n(&base_paused,1,__ATOMIC_RELEASE);
    update_enabled(1);
    return 1;
}

static int save_release_backup(u32 timer,u32 burst)
{
    u32 now=FN(0x1062e59du,u32,void)();
    if (release_retry_after && (int)(now-release_retry_after)<0) return 0;
    const u32 words[SAVED_RELEASE_WORDS]={timer,burst};
    if (!extension_settings_save_record(&release_settings,words,SAVED_RELEASE_WORDS,valid_saved_release)) {
        release_retry_after=now+1000u;
        return 0;
    }
    release_retry_after=0;
    saved_release[SAVED_TIMER_COUNT]=timer;
    saved_release[SAVED_BURST]=burst;
    return 1;
}

/* Save both values before changing either native property. */
static int limit_release(u32 count)
{
    u32 mode=z72_photo_property(Z72_PHOTO_RELEASE_MODE);
    u32 burst=saved_release[SAVED_BURST];
    if (!burst && mode==RELEASE_CONTINUOUS && !z72_photo_property(Z72_PHOTO_SELF_TIMER)) {
        u32 speed=z72_photo_property(Z72_PHOTO_CONTINUOUS_MODE);
        if (speed>2) return 0;
        burst=speed+1;
    }
    u32 timer=saved_release[SAVED_TIMER_COUNT];
    if (!timer && count>1 && count<=9) timer=count;
    if ((timer!=saved_release[SAVED_TIMER_COUNT] || burst!=saved_release[SAVED_BURST]) &&
        !save_release_backup(timer,burst)) return 0;
    if (!full_requires_single() || z72_photo_powering_off()) return 0;
    if (mode!=RELEASE_SINGLE && mode!=RELEASE_TIMER &&
        !z72_photo_set_property(Z72_PHOTO_RELEASE_MODE,RELEASE_SINGLE)) return 0;
    if (count>1 && count<=9) native_release_write(TIMER_SHOT_COUNT,1);
    return 1;
}

static int restore_release_property(u32 property,u32 value)
{
    return z72_photo_property(property)==value || z72_photo_set_property(property,value);
}

static void restore_release(u32 count)
{
    if (full_requires_single() || __atomic_load_n(&enabled,__ATOMIC_ACQUIRE) || full_master_grain_busy()) return;
    if (remote) {
        z72_slave_peer_invalidate(&remote->busy,4);
        if (remote->busy!=LUT_IDLE) return;
    }
    u32 timer=saved_release[SAVED_TIMER_COUNT];
    if (timer && (!count || count>9 || (count==1 && !z72_photo_set_property(TIMER_SHOT_COUNT,timer)))) return;
    u32 burst=saved_release[SAVED_BURST];
    /* Clear any timer chosen while limited, following the stock release menu order. */
    if (burst && (!restore_release_property(Z72_PHOTO_SELF_TIMER,0) ||
                  !restore_release_property(Z72_PHOTO_RELEASE_MODE,RELEASE_CONTINUOUS) ||
                  !restore_release_property(Z72_PHOTO_CONTINUOUS_MODE,burst-1))) return;
    save_release_backup(0,0);
}

/* GUI task, outside the color mutex and native publisher. */
void full_update_release(void)
{
    int want=full_requires_single();
    if ((!want && !saved_release[SAVED_TIMER_COUNT] && !saved_release[SAVED_BURST]) || z72_photo_powering_off()) return;
    if (want && !install_release_hook()) return;
    u32 count=z72_photo_property(TIMER_SHOT_COUNT);
    if (!want || count!=1 || !full_single_release()) {
        u32 (*pressed)(u32)=FN(0x1022cfa7u,u32,u32);
        if (!z72_photo_capture_idle() || z72_photo_capture_owned(0) || pressed(0x58) || pressed(0x59)) return;
        if (!want) {
            restore_release(count);
            return;
        }
        if (!limit_release(count)) return;
    }
    if (!full_lut_selected() || __atomic_load_n(&enabled,__ATOMIC_ACQUIRE)) return;
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if (full_lut_selected() && cloud_photo_mode()) update_enabled(__atomic_load_n(&base_paused,__ATOMIC_ACQUIRE));
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
}

enum full_jpeg_activity full_jpeg_activity(void)
{
    if(full_master_glow_only()) return FULL_JPEG_GLOW;
    if(full_master_grain_busy()) return FULL_JPEG_FILM;
    int lut=__atomic_load_n(&enabled,__ATOMIC_ACQUIRE);
    if(!remote || (!lut && !full_grain_enabled() && !full_glow_mode())) return FULL_JPEG_IDLE;
    z72_slave_peer_invalidate(&remote->busy,4);
    u32 busy=*(volatile u32 *)&remote->busy;
    if(busy==LUT_COMBINED_GRADING) return FULL_JPEG_COMBINED;
    if(busy==LUT_FILM_GRADING) return FULL_JPEG_FILM;
    if(busy==LUT_GLOW_COMBINED_GRADING) return FULL_JPEG_GLOW_COMBINED;
    if(busy==LUT_GLOW_GRADING) return FULL_JPEG_GLOW;
    return lut && busy==LUT_GRADING ? FULL_JPEG_LUT : FULL_JPEG_IDLE;
}

/* Wait outside the color mutex. A timeout leaves the previous selection
 * untouched. If a reply arrives late, reuse its permanent allocation. */
static int reserve_table(void)
{
    if(remote_table) return 1;
    u32 sequence=remote->reserve+1;
    if(!sequence) sequence=1;
    remote->reserve=sequence;
    z72_slave_peer_clean(&remote->reserve,4);
    unsigned wake_attempts=remote_wake_supported ? 3u : 0;
    for(u32 i=0;i<100;++i) {
        z72_slave_peer_invalidate(&remote->allocation,sizeof(remote->allocation));
        u32 address=remote->allocation.address;
        if(address) {
            remote_table=z72_slave_peer_alias(address,WIDE_LIMIT);
            return remote_table!=0;
        }
        if(remote->allocation.sequence==sequence) return 0;
        if(wake_attempts) {
            --wake_attempts;
            if(z72_slave_peer_notify()) wake_attempts=0;
        }
        FN(0x103dc539u,void,u32)(5);
    }
    return 0;
}

static int consumers_idle(void)
{
    z72_slave_peer_invalidate(&remote->busy,4);
    z72_slave_peer_invalidate(&remote->resident,sizeof(remote->resident));
    if(remote->busy || remote->resident.held || __atomic_load_n(&servicing,__ATOMIC_ACQUIRE)) return 0;
    z72_slave_peer_invalidate(remote->helper,sizeof(remote->helper));
    for(u32 i=0;i<2;++i) {
        struct lut_lane *lane=&remote->lanes[i];
        z72_slave_peer_invalidate(&lane->job,sizeof(lane->job));
        if(remote->helper[i].value || lane->job.serial!=*(volatile u32 *)&lane->completed) return 0;
    }
    return 1;
}

int full_prepare(const char *filename,u32 hash,u32 slot)
{
    u32 empty=0;
    if(!remote || z72_photo_capture_owned(0) || !__atomic_compare_exchange_n(&requested,&empty,slot,0,
                                               __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
    if(!install_release_hook()) {
        __atomic_store_n(&requested,0,__ATOMIC_RELEASE);
        return 0;
    }
    if(loaded==slot && remote->control.bytes!=RAW_BYTES) return 1;
    if(reserve_table()) {
        FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
        changing=1;
        update_enabled(0);
        __atomic_store_n(&base_paused,0,__ATOMIC_RELEASE);
        FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
        /* Stop all consumers before even the first card read can replace
         * bytes in the active table. Never hold the UI lock across I/O. */
        for(u32 retry=0;retry<80;++retry) {
            if(consumers_idle() && !__atomic_exchange_n(&service_gate,1,__ATOMIC_ACQUIRE)) {
                preparing=1;
                if(!consumers_idle()) break;
                if(!read_table(filename,1,hash)) break;
                return 1;
            }
            FN(0x103dc539u,void,u32)(5);
        }
    }
    full_finish(0);
    return 0;
}

void full_finish(int saved)
{
    if(saved && candidate_bytes) {
        if(!loaded) {
            reserve_columns();
        }
        if(candidate_bytes==RAW_BYTES) {
            z72_style_copy(&raw_saved,&raw_candidate,sizeof(raw_saved));
            remote->control.ticket=stream_id;
            __atomic_store_n(&servicing,1,__ATOMIC_RELEASE);
        } else {
            remote->control.ticket=0;
            full_expand(table,candidate_bytes);
            Z72_CARD_CALL(0x10360facu,void,void *,const void *,u32)(remote_table,table,candidate_bytes);
            z72_slave_peer_clean(remote_table,candidate_bytes);
        }
        if(!loaded) start_workers();
        remote->control.bytes=candidate_bytes;
        remote->control.workers=__atomic_load_n(&worker_mask,__ATOMIC_ACQUIRE);
        ++remote->control.generation;
        z72_slave_peer_clean(&remote->control,sizeof(remote->control));
    } else if(candidate_bytes==RAW_BYTES) {
        stream_stop();
        direct_close();
    } else if(candidate_bytes && loaded && remote->control.bytes!=RAW_BYTES) {
        /* Failed read, hash or CFG write. No directory or generation was
         * changed. Restore the bytes at the same addresses before enabling. */
        u32 bytes=remote->control.bytes;
        z72_slave_peer_invalidate(remote_table,bytes);
        full_copy_aligned((void *)table,(const void *)remote_table,bytes);
    }
    if(saved || candidate_bytes==RAW_BYTES)
        __atomic_store_n(&raw_error,!saved,__ATOMIC_RELEASE);
    candidate_bytes=0;
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if(saved) loaded=requested;
    changing=0;
    update_enabled(__atomic_load_n(&base_paused,__ATOMIC_ACQUIRE));
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    if(preparing) {
        preparing=0;
        __atomic_store_n(&service_gate,0,__ATOMIC_RELEASE);
    }
    __atomic_store_n(&requested,0,__ATOMIC_RELEASE);
}

unsigned full_raw_status(void)
{
    if(__atomic_load_n(&raw_error,__ATOMIC_ACQUIRE)) return 2;
    if(!remote || !__atomic_load_n(&enabled,__ATOMIC_ACQUIRE) ||
       remote->control.bytes!=RAW_BYTES) return 0;
    return __atomic_load_n(&direct_ready,__ATOMIC_ACQUIRE) ? 0 : 1;
}
