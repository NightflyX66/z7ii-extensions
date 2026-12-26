/* SPDX-License-Identifier: MIT */
#include "ftp.h"
#include "dcim_index.h"
#include "photo_capture_hooks.h"
#include "tcp_send_storage.h"
#include "wireless.h"
#include "wireless_offsets.h"

#define FTP_CALL Z72_CARD_CALL
static struct ftp_request *FTP_REQ;
static const struct ftp_result *FTP_RES;
static unsigned char *FTP_DATA;

enum { FTP_AUTO_CAPACITY=128, FTP_NOTICE_CAPACITY=8, FTP_IMAGE_CLOSED=0x041f0002u };
struct ftp_photo { u32 id; char path[DCIM_PATH_BYTES]; };
static struct ftp_photo ftp_batch[FTP_BATCH];
static struct dcim_folder ftp_folder_send;
static struct ftp_config ftp_queued_config;
static u32 ftp_queued_profile,ftp_edit_state;
static u32 ftp_task_control[8],ftp_job,ftp_cancel,ftp_local,ftp_generation,ftp_total;
static u32 ftp_first,ftp_last,ftp_completed,ftp_queue_full,ftp_discard;
static struct { u32 id,profile; } ftp_auto[FTP_AUTO_CAPACITY];
static u32 ftp_auto_read,ftp_auto_write,ftp_auto_epoch,ftp_auto_dropped,ftp_auto_guard,ftp_auto_retry;
static u32 ftp_auto_error,ftp_auto_profile,ftp_auto_lookup_tries;
static struct { u32 busy,id,epoch,profile; } ftp_notices[FTP_NOTICE_CAPACITY];
static _Alignas(4) unsigned char ftp_descriptor[28];
static int ftp_worker_alive,ftp_worker_supported;

static u32 ftp_main_tick(void) { return FTP_CALL(0x1062e59du,u32,void)(); }
static u32 ftp_load(const u32 *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static void ftp_store(u32 *p,u32 value) { __atomic_store_n(p,value,__ATOMIC_RELEASE); }
static void ftp_delay(u32 ms) { FTP_CALL(0x103dc539u,void,u32)(ms); }
u32 ftp_current_job(void) { return ftp_load(&ftp_job); }

_Static_assert((u32)FTP_PHOTO_PATH_BYTES==(u32)DCIM_PATH_BYTES,"Native DCIM path length");
static int photo_format(u32 id) { return (id&15u)==1u ? DCIM_MEDIA_NEF : DCIM_MEDIA_JPEG; }

static int type_selected(int format,u32 types)
{
    return format!=DCIM_MEDIA_UNKNOWN && (types&(1u<<(format-1)));
}

static int path_format(const char *path)
{
    const char *end=path;
    while (*end) ++end;
    return end-path>=4 ? dcim_media_format(end-4) : DCIM_MEDIA_UNKNOWN;
}

int ftp_selectable(u32 id)
{
    char path[FTP_PHOTO_PATH_BYTES];
    return ftp_photo_path(id,path)!=0;
}

static int ftp_claim_job(void)
{
    u32 idle=FTP_JOB_NONE;
    return __atomic_compare_exchange_n(&ftp_job,&idle,FTP_JOB_CLAIM,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

static u32 ftp_image_before(u32 event,u32 argument)
{
    u32 epoch=ftp_load(&ftp_auto_epoch);
    if (!(epoch&1u) || event!=FTP_IMAGE_CLOSED || (argument&3u) ||
        argument<0xb1800000u || argument>0xb5f00000u-20u) return 0;
    u32 id=*(const u32 *)argument;
    if (!dcim_card_id(id) || (id&15u)>1u || !type_selected(photo_format(id),ftp_types())) return 0;
    for (u32 i=0;i<FTP_NOTICE_CAPACITY;++i) {
        u32 free=0;
        if (!__atomic_compare_exchange_n(&ftp_notices[i].busy,&free,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))
            continue;
        ftp_notices[i].id=id;
        ftp_notices[i].epoch=epoch;
        ftp_notices[i].profile=ftp_load(&ftp_auto_profile);
        return i+1;
    }
    __atomic_add_fetch(&ftp_auto_dropped,1,__ATOMIC_RELAXED);
    return 0;
}

static void ftp_image_after(u32 token)
{
    u32 i=token-1;
    u32 id=ftp_notices[i].id,epoch=ftp_notices[i].epoch,profile=ftp_notices[i].profile;
    ftp_store(&ftp_notices[i].busy,0);
    if (epoch!=ftp_load(&ftp_auto_epoch)) return;
    u32 free=0;
    if (!__atomic_compare_exchange_n(&ftp_auto_guard,&free,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
        __atomic_add_fetch(&ftp_auto_dropped,1,__ATOMIC_RELAXED);
        return;
    }
    u32 write=ftp_load(&ftp_auto_write),read=ftp_load(&ftp_auto_read);
    if (write-read==FTP_AUTO_CAPACITY) __atomic_add_fetch(&ftp_auto_dropped,1,__ATOMIC_RELAXED);
    else {
        ftp_auto[write%FTP_AUTO_CAPACITY].id=id;
        ftp_auto[write%FTP_AUTO_CAPACITY].profile=profile;
        ftp_store(&ftp_auto_write,write+1u);
    }
    ftp_store(&ftp_auto_guard,0);
}

const struct z72_photo_capture_events ftp_photo_events={
    .notices={[Z72_PHOTO_IMAGE_NOTICE]={ftp_image_before,ftp_image_after}}
};

static void copy_field(char *out,const char *in)
{
    while ((*out++=*in++)) {}
}

static z72_u32 ftp_large_send_address;
static void *ftp_large_raw;
static u32 ftp_large_state,ftp_large_link,ftp_large_attempt;

static z72_u32 ftp_prepare_large_send(z72_u32 total)
{
    if (total<FTP_LARGE_SEND_BYTES || ftp_large_send_address) return ftp_large_send_address;
    ftp_large_send_address=tcp_allocate_send_buffer(2,&ftp_large_raw);
    return ftp_large_send_address;
}

static z72_u32 ftp_wifi_link(void)
{
    z72_u32 mode=FTP_RES->network;
    return mode ? (FTP_RES->wifi_stop<<2)|mode : 0;
}

/* The main FTP worker owns the allocation. It calls this only between
 * requests, after the auxiliary task has acknowledged the previous one. */
static void ftp_large_update(z72_u32 retry_now)
{
    int enabled=(ftp_options()&FTP_LARGE)!=0;
    if (!FTP_RES || (!ftp_large_raw && !enabled && !ftp_large_link)) return;
    invalidate(FTP_RES,sizeof(*FTP_RES));
    z72_u32 link=enabled ? ftp_wifi_link() : 0;
    if (link==ftp_large_link && ftp_load(&ftp_large_state)!=FTP_BUFFER_RELEASING) {
        if (!link || ftp_large_raw) return;
        if (!retry_now && ftp_main_tick()-ftp_large_attempt<2000u) return;
    }
    if (ftp_large_raw) {
        if (FTP_RES->large_in_use) {
            ftp_store(&ftp_large_state,FTP_BUFFER_RELEASING);
            return;
        }
        tcp_free_send_buffer(ftp_large_raw,ftp_large_send_address);
        ftp_large_raw=0;
        ftp_large_send_address=0;
    }
    ftp_large_link=link;
    z72_u32 state=FTP_BUFFER_OFF;
    if (link) {
        ftp_large_attempt=ftp_main_tick();
        state=ftp_prepare_large_send(FTP_LARGE_SEND_BYTES) ? FTP_BUFFER_READY : FTP_BUFFER_NO_MEMORY;
    }
    ftp_store(&ftp_large_state,state);
}

static const char *ftp_basename(const char *path)
{
    const char *name=path;
    for (;*path;++path) if (*path=='\\' || *path=='/') name=path+1;
    return name;
}

u32 ftp_pending(void)
{
    z72_u32 first=ftp_load(&ftp_first),last=ftp_load(&ftp_last);
    return first<last ? last-first : 0;
}

static void ftp_compact_batch(void)
{
    z72_u32 first=ftp_load(&ftp_first),last=ftp_load(&ftp_last);
    u32 types=ftp_types(),count=0;
    for (u32 i=first;i<last;++i)
        if (type_selected(path_format(ftp_batch[i].path),types)) ftp_batch[count++]=ftp_batch[i];
    ftp_store(&ftp_first,0);
    ftp_store(&ftp_last,count);
}

u32 ftp_marked(z72_u32 id)
{
    z72_u32 first=ftp_load(&ftp_first),last=ftp_load(&ftp_last);
    for (z72_u32 i=first;i<last;++i)
        if (dcim_media_key(ftp_batch[i].id)==dcim_media_key(id)) return 1;
    return 0;
}

static int ftp_companion(const char *path,char other[DCIM_PATH_BYTES],u32 types)
{
    int format=path_format(path);
    if (format!=DCIM_MEDIA_NEF && format!=DCIM_MEDIA_JPEG) return 0;
    int paired=format==DCIM_MEDIA_NEF ? DCIM_MEDIA_JPEG : DCIM_MEDIA_NEF;
    if (!type_selected(paired,types)) return 0;
    z72_u32 length=0;
    while (path[length]) {
        other[length]=path[length];
        ++length;
    }
    copy_field(other+length-3,paired==DCIM_MEDIA_JPEG ? "JPG" : "NEF");
    z72_u32 file[10];
    if (!card_open(file,other)) return 0;
    int valid=file[6] && !file[7];
    return card_close(file) && valid;
}

int ftp_photo_path(u32 id,char path[FTP_PHOTO_PATH_BYTES])
{
    int format=dcim_photo_path(id,path);
    u32 types=ftp_types();
    if (type_selected(format,types)) return format;
    if (!format) return 0;
    /* The native thumbnail can represent a pair with either member. */
    char companion[DCIM_PATH_BYTES];
    if (!ftp_companion(path,companion,types)) return 0;
    copy_field(path,companion);
    return path_format(path);
}

static int ftp_mark(const struct ftp_photo *photo)
{
    if (ftp_marked(photo->id)) return 1;
    struct ftp_photo other;
    other.id=photo->id^1u;
    z72_u32 pair=ftp_companion(photo->path,other.path,ftp_types());
    z72_u32 last=ftp_load(&ftp_last);
    if (last+1u+pair>FTP_BATCH) { ftp_store(&ftp_queue_full,1); return 0; }
    ftp_batch[last]=*photo;
    if (pair) ftp_batch[last+1]=other;
    ftp_store(&ftp_last,last+1u+pair);
    return 1;
}

static void ftp_unmark(z72_u32 id)
{
    z72_u32 last=ftp_load(&ftp_last),count=0;
    for (z72_u32 i=0;i<last;++i)
        if (dcim_media_key(ftp_batch[i].id)!=dcim_media_key(id)) ftp_batch[count++]=ftp_batch[i];
    ftp_store(&ftp_last,count);
}

static void ftp_send_file(z72_u32 *file,z72_u32 generation)
{
    z72_u32 offset=0,idle=0;
    z72_u32 outcome=FTP_LOCAL_BUSY;
    for (;;) {
        invalidate(FTP_RES,sizeof(*FTP_RES));
        z72_u32 ours=FTP_RES->generation==generation;
        if (ours && FTP_RES->done) {
            if (outcome==FTP_LOCAL_BUSY)
                outcome=FTP_RES->stage==FTP_DONE ? FTP_LOCAL_COMPLETE : FTP_LOCAL_NETWORK;
            break;
        }
        z72_u32 cancel=ftp_load(&ftp_cancel),disconnected=0;
        disconnected=FTP_REQ->large_send_address && ftp_wifi_link()!=ftp_large_link;
        if (outcome==FTP_LOCAL_BUSY && (cancel || disconnected || idle>=150000u)) {
            outcome=cancel ? FTP_LOCAL_CANCELLED : disconnected ? FTP_LOCAL_NETWORK : FTP_LOCAL_TIMEOUT;
            FTP_REQ->state=(cancel || disconnected) ? FTP_FILE_CANCELLED : FTP_FILE_TIMEOUT;
            publish(FTP_REQ,sizeof(*FTP_REQ));
        }
        /* The pending request stays owned until the auxiliary task has
         * acknowledged it and closed both sockets. */
        z72_u32 produced=FTP_REQ->sequence;
        z72_u32 consumed=ours ? FTP_RES->consumed : 0;
        z72_u32 stage=ours ? FTP_RES->stage : FTP_WAIT_AP;
        z72_u32 streaming=stage==FTP_READ_CARD || stage==FTP_SEND;
        if (outcome==FTP_LOCAL_BUSY && streaming && consumed<=produced &&
            produced-consumed<FTP_SLOTS && offset<FTP_REQ->total) {
            z72_u32 size=FTP_REQ->total-offset;
            if (size>FTP_CHUNK) size=FTP_CHUNK;
            unsigned char *slot=FTP_DATA+(produced%FTP_SLOTS)*FTP_SLOT_BYTES;
            int read_ok=card_read(file,slot,FTP_SLOT_BYTES,size,offset+size==FTP_REQ->total);
            if (!read_ok) {
                FTP_REQ->state=FTP_FILE_ERROR;
                publish(FTP_REQ,sizeof(*FTP_REQ));
                outcome=FTP_LOCAL_READ;
                continue;
            }
            FTP_REQ->sequence=produced+1u;
            publish(FTP_REQ,sizeof(*FTP_REQ));
            offset+=size;
            idle=0;
        } else {
            z72_u32 wait=outcome==FTP_LOCAL_BUSY && streaming ? FTP_POLL_MS : 10u;
            ftp_delay(wait);
            idle+=wait;
        }
    }
    ftp_store(&ftp_local,outcome);
}

static void ftp_begin_transfer(void)
{
    ftp_store(&ftp_generation,0);
    ftp_store(&ftp_total,0);
    ftp_store(&ftp_local,FTP_LOCAL_BUSY);
}

static void ftp_upload_file(const char *path,z72_u32 profile,z72_u32 wait_for_network)
{
    ftp_begin_transfer();
    struct ftp_config config;
    /* FTP_IDLE prevents the auxiliary worker from claiming a partial request. */
    FTP_REQ->state=FTP_IDLE;
    FTP_REQ->sequence=FTP_REQ->size=0;
    if (!ftp_read_profile(&config,profile) || !ftp_config_request(FTP_REQ,&config)) {
        ftp_store(&ftp_local,FTP_LOCAL_CONFIG);
        return;
    }
    copy_field(FTP_REQ->remote,ftp_basename(path));
    FTP_REQ->overwrite=!!(ftp_options()&FTP_OVERWRITE);
    z72_u32 file[10];
    if (!card_open(file,path)) {
        ftp_store(&ftp_local,FTP_LOCAL_OPEN);
        return;
    }
    if (file[7]) ftp_store(&ftp_local,FTP_LOCAL_TOO_LARGE);
    else if (!file[6]) ftp_store(&ftp_local,FTP_LOCAL_OPEN);
    else {
        ftp_store(&ftp_total,file[6]);
        z72_u32 wait=0;
        for (;;) {
            invalidate(FTP_RES,sizeof(*FTP_RES));
            if (ftp_load(&ftp_cancel) || (FTP_RES->network && FTP_RES->worker_ready) ||
                !wait_for_network || wait++>=600u) break;
            ftp_store(&ftp_local,FTP_LOCAL_WAIT_WIFI);
            ftp_delay(250);
        }
        if (ftp_load(&ftp_cancel)) ftp_store(&ftp_local,FTP_LOCAL_CANCELLED);
        else if (!FTP_RES->network || !FTP_RES->worker_ready)
            ftp_store(&ftp_local,FTP_RES->network ? FTP_LOCAL_TASK : FTP_LOCAL_TIMEOUT);
        else {
            ftp_large_update(1);
            FTP_REQ->large_send_address=(ftp_options()&FTP_LARGE) &&
                ftp_load(&ftp_large_state)==FTP_BUFFER_READY && ftp_wifi_link()==ftp_large_link ?
                ftp_large_send_address : 0;
            static z72_u32 generation;
            if (!++generation) ++generation;
            ftp_store(&ftp_local,FTP_LOCAL_BUSY);
            FTP_REQ->generation=generation;
            FTP_REQ->total=file[6];
            publish(FTP_REQ,sizeof(*FTP_REQ));
            FTP_REQ->state=FTP_READY;
            publish(FTP_REQ,64);
            ftp_store(&ftp_generation,generation);
            ftp_send_file(file,generation);
        }
    }
    if (!card_close(file) && ftp_load(&ftp_local)==FTP_LOCAL_COMPLETE)
        ftp_store(&ftp_local,FTP_LOCAL_READ);
}

static void ftp_wipe_transfer_password(void)
{
    for (z72_u32 i=0;i<sizeof(FTP_REQ->password);++i) ((volatile char *)FTP_REQ->password)[i]=0;
    publish(FTP_REQ,sizeof(*FTP_REQ));
}

static void ftp_batch_upload(void)
{
    z72_u32 end=ftp_load(&ftp_last),profile=ftp_options()&FTP_PROFILE_MASK,types=ftp_types();
    for (z72_u32 i=ftp_load(&ftp_first);i<end;++i) {
        if (ftp_load(&ftp_cancel)) { ftp_store(&ftp_local,FTP_LOCAL_CANCELLED); return; }
        const struct ftp_photo *photo=&ftp_batch[i];
        if (type_selected(path_format(photo->path),types)) {
            ftp_upload_file(photo->path,profile,1);
            ftp_wipe_transfer_password();
            if (ftp_load(&ftp_local)!=FTP_LOCAL_COMPLETE) return;
            ftp_store(&ftp_completed,ftp_load(&ftp_completed)+1u);
        }
        ftp_store(&ftp_first,i+1u);
    }
    ftp_store(&ftp_local,FTP_LOCAL_COMPLETE);
}

static void ftp_send_folder(void)
{
    struct ftp_photo photo;
    photo.id=0;
    ftp_compact_batch();
    ftp_store(&ftp_queue_full,0);
    u32 formats=ftp_catalog_formats();
    for (u32 visited=0;formats && visited<20000u && !ftp_load(&ftp_cancel);++visited) {
        photo.id=dcim_find_media(ftp_folder_send.card,ftp_folder_send.number,photo.id,0,0,formats);
        if (!photo.id) break;
        if (ftp_photo_path(photo.id,photo.path) && !ftp_mark(&photo)) break;
    }
    if (ftp_load(&ftp_cancel)) ftp_store(&ftp_local,FTP_LOCAL_CANCELLED);
    else if (!ftp_pending()) ftp_store(&ftp_local,FTP_LOCAL_OPEN);
    else ftp_batch_upload();
}

static void ftp_discard_pending(void)
{
    ftp_store(&ftp_first,0);
    ftp_store(&ftp_last,0);
    ftp_store(&ftp_auto_read,ftp_load(&ftp_auto_write));
    ftp_store(&ftp_queue_full,0);
    ftp_store(&ftp_auto_dropped,0);
    ftp_auto_lookup_tries=ftp_auto_retry=0;
    ftp_store(&ftp_discard,0);
}

static int ftp_try_auto(void)
{
    z72_u32 read=ftp_load(&ftp_auto_read);
    if (!FTP_RES || read==ftp_load(&ftp_auto_write)) return 0;
    invalidate(FTP_RES,sizeof(*FTP_RES));
    if (!FTP_RES->network || !FTP_RES->worker_ready || ftp_auto_retry) return 0;
    if (!ftp_claim_job()) return 0;
    ftp_store(&ftp_cancel,0);
    if (ftp_load(&ftp_discard)) {
        ftp_store(&ftp_job,FTP_JOB_NONE);
        return 1;
    }
    z72_u32 id=ftp_auto[read%FTP_AUTO_CAPACITY].id;
    z72_u32 profile=ftp_auto[read%FTP_AUTO_CAPACITY].profile;
    char path[DCIM_PATH_BYTES];
    ftp_begin_transfer();
    ftp_store(&ftp_job,FTP_JOB_AUTO);
    int expected=photo_format(id);
    int selected=type_selected(expected,ftp_types());
    int found=selected && dcim_file_path(id,path)==expected;
    if (selected && !found && !ftp_load(&ftp_cancel) && ++ftp_auto_lookup_tries<4) {
        ftp_auto_retry=2;
        ftp_store(&ftp_job,FTP_JOB_NONE);
        return 0;
    }
    if (found) {
        ftp_upload_file(path,profile,0);
        ftp_wipe_transfer_password();
        z72_u32 state=ftp_load(&ftp_local);
        if (state==FTP_LOCAL_COMPLETE) ftp_store(&ftp_completed,ftp_load(&ftp_completed)+1u);
        else if (state==FTP_LOCAL_NETWORK || state==FTP_LOCAL_TIMEOUT || state==FTP_LOCAL_CONFIG) {
            ftp_auto_retry=20;
            ftp_store(&ftp_job,FTP_JOB_NONE);
            return 0;
        }
    } else ftp_store(&ftp_local,selected ? FTP_LOCAL_OPEN : FTP_LOCAL_IDLE);
    ftp_auto_lookup_tries=0;
    ftp_store(&ftp_auto_read,read+1u);
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return 1;
}

static void ftp_worker(void *ignored)
{
    (void)ignored;
    for (;;) {
        z72_u32 job=ftp_load(&ftp_job);
        if (job==FTP_JOB_CONFIG_SAVE) {
            ftp_store(&ftp_edit_state,ftp_write_profile(&ftp_queued_config,ftp_queued_profile) ?
                      FTP_EDIT_SAVED : FTP_EDIT_SAVE_FAILED);
            for (u32 i=0;i<sizeof(ftp_queued_config.password);++i)
                ((volatile char *)ftp_queued_config.password)[i]=0;
        } else if (job==FTP_JOB_UPLOAD) ftp_batch_upload();
        else if (job==FTP_JOB_FOLDER_SEND) ftp_send_folder();
        else {
            if (job==FTP_JOB_NONE) {
                ftp_large_update(0);
                if (ftp_load(&ftp_discard) && ftp_claim_job()) {
                    ftp_discard_pending();
                    ftp_store(&ftp_job,FTP_JOB_NONE);
                    continue;
                }
                if (ftp_try_auto()) continue;
            }
            if (ftp_auto_retry) --ftp_auto_retry;
            ftp_delay(250);
            continue;
        }
        ftp_store(&ftp_job,FTP_JOB_NONE);
    }
}

static int prepare_worker(void)
{
    const unsigned char *original=FTP_CALL(0x103d3dffu,const unsigned char *,z72_u32)(0x10005);
    z72_u32 addr=(z72_u32)original;
    if ((addr&3u) || !((addr>=0x10020000u && addr<=0x12497b78u-sizeof(ftp_descriptor)) ||
        (addr>=0xb1800000u && addr<=0xb5f00000u-sizeof(ftp_descriptor)))) return 0;
    for (z72_u32 i=0;i<sizeof(ftp_descriptor);++i) ftp_descriptor[i]=original[i];
    ftp_descriptor[0]=1;
    *(z72_u32 *)(ftp_descriptor+8)=8192;
    *(unsigned short *)(ftp_descriptor+26)=0;
    return 1;
}

int ftp_service_prepare(void)
{
    ftp_worker_supported=prepare_worker();
    return 1;
}

static int start_worker(void)
{
    if (ftp_worker_alive) return 1;
    if (!ftp_worker_supported) return 0;
    if (!(int)ftp_task_control[0])
        FTP_CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(ftp_task_control,ftp_worker,ftp_descriptor);
    if ((int)ftp_task_control[0]<=0 || FTP_CALL(0x103606dfu,int,void *)(ftp_task_control)) return 0;
    ftp_worker_alive=1;
    return 1;
}

static int reserve_job(void)
{
    if (!ftp_claim_job()) return 0;
    if (start_worker()) return 1;
    ftp_store(&ftp_local,FTP_LOCAL_TASK);
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return 0;
}

static int submit_upload(u32 job,const struct dcim_folder *folder)
{
    if (!FTP_REQ) { ftp_store(&ftp_local,FTP_LOCAL_TASK); return 0; }
    if (!reserve_job()) return 0;
    if (folder) ftp_folder_send=*folder;
    ftp_store(&ftp_cancel,0);
    ftp_begin_transfer();
    ftp_store(&ftp_job,job);
    return 1;
}

int ftp_start_job(u32 job)
{
    if (job==FTP_JOB_UPLOAD) return submit_upload(job,0);
    if (job!=FTP_JOB_NONE || !reserve_job()) return 0;
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return 1;
}

int ftp_send_folder_request(struct dcim_folder folder)
{
    return submit_upload(FTP_JOB_FOLDER_SEND,&folder);
}

int ftp_save_draft(const struct ftp_config *config)
{
    if (!reserve_job()) return 0;
    FTP_CALL(0x10360facu,void *,void *,const void *,u32)(&ftp_queued_config,config,sizeof(ftp_queued_config));
    ftp_queued_profile=ftp_options()&FTP_PROFILE_MASK;
    ftp_store(&ftp_edit_state,FTP_EDIT_SAVING);
    ftp_store(&ftp_job,FTP_JOB_CONFIG_SAVE);
    return 1;
}

int ftp_read_draft(struct ftp_config *config)
{
    if (!ftp_claim_job()) return -1;
    int loaded=ftp_read_profile(config,ftp_options()&FTP_PROFILE_MASK);
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return loaded;
}

static int set_flags(u32 bit,int enabled)
{
    return ftp_save_options((ftp_options()&~bit)|(enabled ? bit : 0));
}

int ftp_set_large(int enabled)
{
    if (enabled && !ftp_worker_alive && !ftp_start_job(FTP_JOB_NONE)) return 0;
    return set_flags(FTP_LARGE,enabled);
}

int ftp_set_types(u32 types)
{
    if (types==ftp_types()) return 1;
    if ((types&~(u32)FTP_TYPES_ALL) || !ftp_claim_job()) return 0;
    u32 excluded=(FTP_TYPES_ALL^types)<<FTP_FORMAT_SHIFT;
    int saved=ftp_save_options((ftp_options()&~(u32)FTP_FORMAT_MASK)|excluded);
    if (saved) {
        ftp_compact_batch();
        ftp_store(&ftp_queue_full,0);
    }
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return saved;
}

int ftp_set_auto(int enabled)
{
    u32 epoch=ftp_load(&ftp_auto_epoch);
    if (!enabled) {
        if (epoch&1u) ftp_store(&ftp_auto_epoch,epoch+1u);
        ftp_store(&ftp_auto_error,0);
        return 1;
    }
    if (epoch&1u) return 1;
    if (!FTP_REQ || !z72_photo_capture_hooks_active() || !ftp_start_job(FTP_JOB_NONE)) {
        ftp_store(&ftp_auto_error,1);
        return 0;
    }
    ftp_store(&ftp_auto_profile,ftp_options()&FTP_PROFILE_MASK);
    ftp_store(&ftp_auto_error,0);
    ftp_store(&ftp_auto_epoch,epoch+1u);
    return 1;
}

int ftp_auto_enabled(void) { return ftp_load(&ftp_auto_epoch)&1u; }

int ftp_toggle_photo(u32 id)
{
    if (!ftp_claim_job()) return 0;
    ftp_compact_batch();
    ftp_store(&ftp_queue_full,0);
    struct ftp_photo photo={.id=id};
    int accepted=ftp_photo_path(id,photo.path)!=0;
    if (accepted) {
        if (ftp_marked(id)) ftp_unmark(id);
        else accepted=ftp_mark(&photo);
    }
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return accepted;
}

int ftp_apply_marks(const struct z72_photo_grid_edit *marks,u32 count)
{
    if (!ftp_claim_job()) return -1;
    ftp_compact_batch();
    ftp_store(&ftp_queue_full,0);
    for (u32 i=0;i<count;++i)
        if (!marks[i].selected && ftp_marked(marks[i].id)) ftp_unmark(marks[i].id);
    for (u32 i=0;i<count;++i) {
        if (!marks[i].selected || ftp_marked(marks[i].id)) continue;
        struct ftp_photo photo={.id=marks[i].id};
        if (ftp_photo_path(photo.id,photo.path) && !ftp_mark(&photo)) break;
    }
    ftp_store(&ftp_job,FTP_JOB_NONE);
    return !ftp_load(&ftp_queue_full);
}

void ftp_cancel_upload(void) { ftp_store(&ftp_cancel,1); }

void ftp_clear_uploads(void)
{
    if (ftp_current_job()!=FTP_JOB_NONE || ftp_start_job(FTP_JOB_NONE)) {
        ftp_store(&ftp_discard,1);
        ftp_cancel_upload();
    }
}

void ftp_service_install(void)
{
    FTP_REQ=z72_wireless_shared(Z72_AUX_FTP_REQUEST);
    FTP_RES=z72_wireless_shared(Z72_AUX_FTP_RESULT);
    FTP_DATA=z72_wireless_shared(Z72_AUX_FTP_PAYLOAD);
    if (FTP_REQ && (ftp_options()&FTP_LARGE)) ftp_start_job(FTP_JOB_NONE);
}

static int ftp_snapshot(struct ftp_result *out)
{
    if (!FTP_RES) return 0;
    invalidate(FTP_RES,sizeof(*FTP_RES));
    z72_u32 generation=ftp_load(&ftp_generation);
    if (!generation || generation!=FTP_RES->generation) return 0;
    out->stage=FTP_RES->stage;
    out->sent=FTP_RES->sent;
    out->reply=FTP_RES->reply;
    out->error=FTP_RES->error;
    out->done=FTP_RES->done;
    out->send_buffer=FTP_RES->send_buffer;
    return generation==FTP_RES->generation;
}

void ftp_get_status(struct ftp_status *status)
{
    status->job=ftp_current_job();
    status->local=ftp_load(&ftp_local);
    status->total=ftp_load(&ftp_total);
    status->completed=ftp_load(&ftp_completed);
    status->pending=ftp_pending();
    status->queue_full=ftp_load(&ftp_queue_full);
    status->cancel=ftp_load(&ftp_cancel);
    status->discard=ftp_load(&ftp_discard);
    status->auto_enabled=ftp_auto_enabled();
    status->auto_profile=ftp_load(&ftp_auto_profile);
    status->auto_error=ftp_load(&ftp_auto_error);
    u32 read=ftp_load(&ftp_auto_read);
    status->auto_count=ftp_load(&ftp_auto_write)-read;
    status->auto_dropped=ftp_load(&ftp_auto_dropped);
    status->buffer_state=ftp_load(&ftp_large_state);
    status->edit_state=ftp_load(&ftp_edit_state);
    status->has_result=ftp_snapshot(&status->result);
}
