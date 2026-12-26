/* SPDX-License-Identifier: MIT */
#include "skin.h"
#include "diagnostics.h"
#include "inline_call.h"
#include "trace.h"

typedef z72_u32 u32;
#define WORD(a) (*(const volatile u32 *)(a))
#define HALF(a) (*(const volatile unsigned short *)(a))
#define BYTE(a) (*(const volatile unsigned char *)(a))
#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_ACQUIRE)
#define INC(v) __atomic_add_fetch(&(v),1u,__ATOMIC_RELAXED)

enum { RECORDS=64 };
enum { FACE_1E94=0x1e94, FACE_1FC4=0x1fc4 };
enum { TAKE_BUSY=-1, TAKE_DUPLICATE=-2 };
struct exposure {
    u32 owner,sequence,settings,level,source;
    struct z72_skin_faces faces;
};

static struct exposure pending[RECORDS];
static u32 level,records_busy,ticket_busy,tickets_published;
static struct z72_skin_peer *skin_connected;
static struct z72_skin_stats master_trace;
static u32 completed,timeouts,matched,last_sequence,last_width,last_height,last_faces;
static u32 alternate_completed,alternate_timeouts,alternate_matched,alternate_applied,last_source;
static u32 snapshot_busy,snapshot_full,master_no_match_with_1fc4_faces;
static enum z72_inline_result primary_hook=Z72_INLINE_BUSY,alternate_hook=Z72_INLINE_BUSY;

u32 z72_skin_level(void) { return LOAD(level); }

static int work_ram(u32 address,u32 size)
{
    return !(address&3u) && address>=0xb1800000u && address<=0xb5f00000u-size;
}

static int record_current(const struct exposure *record)
{
    /* A native photo keeps its frame and settings together until it is
     * released or the owner storage is reused for a different photo. */
    return WORD(record->owner)==record->sequence && WORD(record->owner+0x4f4u)==record->settings;
}

static void publish(const struct exposure *shot)
{
    if (!shot->faces.count) return;
    if (__atomic_exchange_n(&records_busy,1u,__ATOMIC_ACQUIRE)) {
        INC(snapshot_busy);
        return;
    }
    struct exposure *record=0,*empty=0,*consumed=0;
    for (unsigned i=0;i<RECORDS;++i) {
        struct exposure *entry=&pending[i];
        if (entry->owner==shot->owner) {
            record=entry;
            break;
        }
        if (!entry->owner && !empty) empty=entry;
        if (entry->owner && !entry->source && !consumed) consumed=entry;
    }
    if (!record) record=empty ? empty : consumed;
    if (!record) {
        for (unsigned i=0;i<RECORDS;++i) {
            if (!record_current(&pending[i])) {
                record=&pending[i];
                break;
            }
        }
    }
    if (record) {
        /* A second producer for a consumed photo must not arm it again. */
        if (record->owner!=shot->owner || record->sequence!=shot->sequence ||
            record->settings!=shot->settings || record->source)
            *record=*shot;
    } else INC(snapshot_full);
    __atomic_store_n(&records_busy,0u,__ATOMIC_RELEASE);
}

static struct z72_skin_peer *connect_slave(void)
{
    struct z72_skin_peer *peer=LOAD(skin_connected);
    if (!peer) {
        peer=full_skin_jpeg_peer();
        if (peer) {
            __atomic_store_n(&skin_connected,peer,__ATOMIC_RELEASE);
            __atomic_store_n(&peer->level,z72_skin_level(),__ATOMIC_RELEASE);
            z72_slave_peer_clean(&peer->level,sizeof(peer->level));
        }
    }
    return peer;
}

void z72_skin_set_level(u32 value)
{
    __atomic_store_n(&level,value,__ATOMIC_RELEASE);
    struct z72_skin_peer *peer=connect_slave();
    if (peer) {
        __atomic_store_n(&peer->level,value,__ATOMIC_RELEASE);
        z72_slave_peer_clean(&peer->level,sizeof(peer->level));
    }
}

static void publish_slave(u32 job,const struct exposure *shot,u32 count)
{
    if (!work_ram(job,0x4bdcu)) return;
    const u32 token=WORD(job+0x4bd8u),sequence=WORD(job+0x4bc8u);
    if (!work_ram(token,4u) || WORD(token)!=job || __atomic_exchange_n(&ticket_busy,1u,__ATOMIC_ACQUIRE)) return;
    struct z72_skin_peer *peer=connect_slave();
    if (peer) {
        volatile struct z72_skin_ticket *ticket=&peer->ticket[sequence%Z72_SKIN_TICKETS];
        const u32 next=ticket->revision+2u,revision=next ? next : 2u;
        ticket->revision=revision-1u;
        z72_slave_peer_clean(ticket,sizeof(*ticket));
        ticket->token=token;
        ticket->sequence=sequence;
        ticket->frame=shot->sequence;
        ticket->geometry=shot->faces.width|(shot->faces.height<<16);
        ticket->native_faces=count;
        ticket->level=shot->level;
        __asm__ volatile("dmb sy" ::: "memory");
        ticket->revision=revision;
        z72_slave_peer_clean(ticket,sizeof(*ticket));
        INC(tickets_published);
    }
    __atomic_store_n(&ticket_busy,0u,__ATOMIC_RELEASE);
}

/* The caller has submitted mode 0 using this owner's grayscale descriptor.
 * Record only successful waits. Nikon sets owner+0x2c8 even after a timeout. */
static u32 face_wait(u32 event,u32 bits,u32 job,u32 timeout,u32 source)
{
    const u32 result=((u32 (*)(u32,u32,u32,u32))0x10361193u)(event,bits,0,timeout);
    const u32 active=z72_skin_level();
    if (!active || !work_ram(job,0x10u)) return result;
    const u32 owner=WORD(job+0xcu),sequence=WORD(job);
    if (!work_ram(owner,0x4f8u) || WORD(owner)!=sequence) return result;
    const u32 settings=WORD(owner+0x4f4u),gray=WORD(owner+0x3b0u);
    struct exposure shot={.owner=owner,.sequence=sequence,.settings=settings,.level=active,.source=source};
    if (!result) {
        INC(timeouts);
        if (source==FACE_1FC4) INC(alternate_timeouts);
        return result;
    }
    if (work_ram(settings,0x2856u) && work_ram(gray,0x48u) && !BYTE(settings+0x2855u)) {
        const u32 block=settings+source;
        const int valid=z72_skin_read_faces(block,&shot.faces) &&
            shot.faces.width==HALF(gray+0x22u) && shot.faces.height==HALF(gray+0x24u);
        if (!valid) shot.faces.count=0;
        __atomic_store_n(&last_width,shot.faces.width,__ATOMIC_RELAXED);
        __atomic_store_n(&last_height,shot.faces.height,__ATOMIC_RELAXED);
        __atomic_store_n(&last_faces,shot.faces.count,__ATOMIC_RELAXED);
        INC(completed);
        if (source==FACE_1FC4) INC(alternate_completed);
        publish(&shot);
        if (source==FACE_1FC4 && shot.faces.count)
            publish_slave(job,&shot,WORD(block+0xcu));
    }
    return result;
}

static __attribute__((used)) u32 primary_wait(u32 event,u32 bits,u32 job,u32 timeout)
{
    return face_wait(event,bits,job,timeout,FACE_1E94);
}

static __attribute__((used)) u32 alternate_wait(u32 event,u32 bits,u32 job,u32 timeout)
{
    return face_wait(event,bits,job,timeout,FACE_1FC4);
}

static __attribute__((naked)) void primary_wait_entry(void)
{
    __asm__ volatile("mov r2,r8\n b primary_wait");
}

static __attribute__((naked)) void alternate_wait_entry(void)
{
    __asm__ volatile("mov r2,r11\n b alternate_wait");
}

int z72_skin_install(void)
{
    static const struct z72_inline_site primary={
        .site=0x102c4196u,.original=0xfffcf09cu,.continuation=0x21804879u,.island=0x100ffbb8u
    };
    static const struct z72_inline_site alternate={
        .site=0x102c2e02u,.original=0xf9c6f09eu,.continuation=0x218048a7u,.island=0x100ffbc0u
    };
    if (primary_hook==Z72_INLINE_BUSY) primary_hook=z72_inline_call_install(&primary,(u32)primary_wait_entry);
    if (alternate_hook==Z72_INLINE_BUSY) alternate_hook=z72_inline_call_install(&alternate,(u32)alternate_wait_entry);
    connect_slave();
    return primary_hook==Z72_INLINE_READY && alternate_hook==Z72_INLINE_READY;
}

static int take(u32 owner,u32 frame,u32 active,struct exposure *shot)
{
    if (__atomic_exchange_n(&records_busy,1u,__ATOMIC_ACQUIRE)) return TAKE_BUSY;
    const u32 settings=WORD(owner+0x4f4u);
    int result=0;
    for (unsigned i=0;i<RECORDS;++i) {
        struct exposure *record=&pending[i];
        if (record->owner!=owner || record->sequence!=frame || record->settings!=settings) continue;
        if (record->source) {
            *shot=*record;
            record->source=0;
            result=shot->level==active;
        } else result=TAKE_DUPLICATE;
        break;
    }
    __atomic_store_n(&records_busy,0u,__ATOMIC_RELEASE);
    return result;
}

static void inspect_unmatched(u32 owner)
{
    const u32 settings=WORD(owner+0x4f4u);
    struct z72_skin_faces faces;
    if (WORD(owner+0x2c8u) && work_ram(settings,0x2856u) && !BYTE(settings+0x2855u) &&
        z72_skin_read_faces(settings+FACE_1FC4,&faces) && faces.count)
        INC(master_no_match_with_1fc4_faces);
}

void z72_skin_jpeg(u32 owner,const struct z72_skin_surface *image)
{
    const u32 active=z72_skin_level();
    if (!active || !work_ram(owner,0x4f8u)) return;
    const u32 frame=WORD(owner);
    if (!image) {
        z72_skin_record(&master_trace,0,frame,active,0,SKIN_UNSUPPORTED,0);
        return;
    }
    struct exposure shot;
    const int match=take(owner,frame,active,&shot);
    if (match==TAKE_DUPLICATE) return;
    if (match<=0) {
        if (!match) inspect_unmatched(owner);
        z72_skin_record(&master_trace,0,frame,active,0,match<0 ? SKIN_BUSY : SKIN_NO_MATCH,0);
        return;
    }
    INC(matched);
    const int alternate=shot.source==FACE_1FC4;
    if (alternate) INC(alternate_matched);
    __atomic_store_n(&last_sequence,shot.sequence,__ATOMIC_RELAXED);
    __atomic_store_n(&last_source,shot.source,__ATOMIC_RELAXED);
    const u32 faces=shot.faces.count;
    u32 elapsed;
    const enum z72_skin_result result=z72_skin_filter(image,&shot.faces,shot.level,shot.settings,
                                                     alternate ? 0x102cf0efu : 0u,&elapsed);
    if (result==SKIN_APPLIED && alternate) INC(alternate_applied);
    z72_skin_record(&master_trace,0,frame,shot.level,faces,result,elapsed);
}

static void collect_samples(struct z72_diagnostic_log *log,const char *key,
                            const struct z72_skin_stats *stats,int shared,u32 end)
{
    const u32 count=end<Z72_SKIN_SAMPLES ? end : Z72_SKIN_SAMPLES;
    for (u32 i=0;i<count;++i) {
        const u32 serial=end-(count-1u-i);
        const struct z72_skin_sample *sample=&stats->samples[(serial-1u)%Z72_SKIN_SAMPLES];
        if (shared) z72_slave_peer_invalidate(sample,sizeof(*sample));
        if (LOAD(sample->serial)!=serial) continue;
        const u32 fields[]={serial,LOAD(sample->frame),LOAD(sample->level),LOAD(sample->faces),
                           LOAD(sample->result),LOAD(sample->elapsed_us)};
        if (shared) z72_slave_peer_invalidate(sample,sizeof(*sample));
        else __atomic_thread_fence(__ATOMIC_ACQ_REL);
        if (LOAD(sample->serial)!=serial) continue;
        char line[6*11],*out=line;
        for (u32 column=0;column<6;++column) {
            char digits[10],*digit=digits+sizeof(digits);
            u32 value=fields[column];
            do {
                *--digit=(char)('0'+value%10u);
                value/=10u;
            } while (value);
            while (digit<digits+sizeof(digits)) *out++=*digit++;
            *out++=column==5 ? 0 : ',';
        }
        z72_diagnostics_text(log,key,line);
    }
}

static void collect_trace(struct z72_diagnostic_log *log,const struct z72_skin_stats *stats,int shared)
{
    static const char *const keys[2][7]={
        {"master_jpegs","master_applied","master_skip_busy","master_skip_no_match",
         "master_skip_unsupported","master_no_change","master_skipped"},
        {"slave_jpegs","slave_applied","slave_skip_busy","slave_skip_no_match",
         "slave_skip_unsupported","slave_no_change","slave_skipped"}
    };
    if (shared) z72_slave_peer_invalidate(stats,64u);
    const u32 end=LOAD(stats->serial);
    u32 counts[SKIN_RESULTS],total=0;
    for (unsigned result=0;result<SKIN_RESULTS;++result) {
        counts[result]=LOAD(stats->counts[result]);
        total+=counts[result];
    }
    z72_diagnostics_u32(log,keys[shared][0],total);
    for (unsigned result=0;result<SKIN_RESULTS;++result)
        z72_diagnostics_u32(log,keys[shared][1+result],counts[result]);
    z72_diagnostics_u32(log,keys[shared][6],total-counts[SKIN_APPLIED]-counts[SKIN_NO_CHANGE]);
    collect_samples(log,shared ? "slave_shot" : "master_shot",stats,shared,end);
}

static void collect(struct z72_diagnostic_log *log)
{
    struct z72_skin_peer *peer=LOAD(skin_connected);
    if (peer) z72_slave_peer_invalidate(&peer->stats,sizeof(peer->stats));
    z72_diagnostics_u32(log,"level",z72_skin_level());
    z72_diagnostics_u32(log,"native_completed",LOAD(completed));
    z72_diagnostics_u32(log,"native_timeouts",LOAD(timeouts));
    z72_diagnostics_u32(log,"completed_1fc4",LOAD(alternate_completed));
    z72_diagnostics_u32(log,"timeouts_1fc4",LOAD(alternate_timeouts));
    z72_diagnostics_u32(log,"matched",LOAD(matched));
    z72_diagnostics_u32(log,"matched_1fc4",LOAD(alternate_matched));
    z72_diagnostics_u32(log,"applied_1fc4",LOAD(alternate_applied));
    z72_diagnostics_u32(log,"last_source",LOAD(last_source));
    z72_diagnostics_u32(log,"last_sequence",LOAD(last_sequence));
    z72_diagnostics_u32(log,"last_width",LOAD(last_width));
    z72_diagnostics_u32(log,"last_height",LOAD(last_height));
    z72_diagnostics_u32(log,"last_faces",LOAD(last_faces));
    z72_diagnostics_u32(log,"slave_peer",peer!=0);
    z72_diagnostics_u32(log,"slave_tickets",LOAD(tickets_published));
    z72_diagnostics_u32(log,"master_snapshot_busy",LOAD(snapshot_busy));
    z72_diagnostics_u32(log,"master_snapshot_full",LOAD(snapshot_full));
    z72_diagnostics_u32(log,"master_no_match_with_1fc4_faces",LOAD(master_no_match_with_1fc4_faces));
    z72_diagnostics_text(log,"shot_columns","serial,frame,level,faces,result,filter_us");
    z72_diagnostics_text(log,"shot_results","0=applied,1=busy,2=no_match,3=unsupported,4=no_change");
    collect_trace(log,&master_trace,0);
    if (peer) {
        z72_diagnostics_u32(log,"slave_matched",LOAD(peer->stats.matched));
        z72_diagnostics_u32(log,"slave_last_sequence",LOAD(peer->stats.last_sequence));
        z72_diagnostics_u32(log,"slave_last_faces",LOAD(peer->stats.last_faces));
        collect_trace(log,&peer->trace,1);
    }
}

const struct z72_diagnostics_source z72_skin_diagnostics={"skin_softening",collect};
