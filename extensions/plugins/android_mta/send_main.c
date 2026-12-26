/* SPDX-License-Identifier: MIT */
#include "diagnostics.h"
#include "native_task.h"
#include "wireless.h"
#include "wireless_offsets.h"
#include "send_main.h"
#include "send_outcome.h"
#include "send_peer.h"
#include "send_check.h"

#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(const volatile unsigned char *)(a))
enum { SCAN_ROUTE=0xb10d651cu, SCAN_STOCK=0xb1070b81u, IPC_QUEUED=2u, BLE_STOP_INACTIVE=0x80000000u };
enum { WIRELESS_MODE=0xb297ad58u, WIRELESS_USERS=0xb297ad6cu, WIRELESS_OPERATION=0xb297ad71u,
       PAIRING_READY=2u, PAIRING_STOPPING=5u, PAIRING_USER=0x20u, PAIRING_OPERATION=4u };
enum { PAIRING_DRIVER=0xb2aa2504u, PAIRING_IDLE=0u, PAIRING_CLOSE_PENDING=8u };
enum { STANDBY_REFRESH_MS=500u, TLS_POLL_MS=1u };

static u32 job_ids[MTA_SEND_FILES],job_count,phase=SEND_DONE,outcome,request_start,request_stop,chosen=MTA_SEND_PEERS;
static u32 worker_started,task[8],restore_failed;
static u32 standby_refreshed_at;
static u32 ble_start=MTA_PENDING,ble_stop=MTA_PENDING;
static u32 start_submit=MTA_PENDING,scan_submit=MTA_PENDING,scan_reply=MTA_PENDING,scan_reports;
static u32 ble_wait_ms,scan_attempted,scan_params;
static struct mta_send_gatt_report gatt;
static struct mta_send_job_report job;
static u32 auxiliary_outcome,streamed_bytes,stream_ms,main_tls_crypto_ms;
static u32 slave_tls_records,slave_tls_fallbacks,slave_tls_integrity_fallbacks,slave_tls_state;
static _Alignas(4) unsigned char task_args[28];
static struct mta_send_peer peers[MTA_SEND_PEERS];
static u32 peer_count;

static u32 load(const u32 *word) { return __atomic_load_n(word,__ATOMIC_ACQUIRE); }
static void store(u32 *word,u32 value) { __atomic_store_n(word,value,__ATOMIC_RELEASE); }
static u32 now(void) { return CALL(0x1062e59du,u32,void)(); }
static void pause(u32 delay) { CALL(0x103dc539u,void,u32)(delay); }
static void clean(volatile void *p,u32 bytes) { CALL(0x1034f9edu,void,volatile void *,u32)(p,bytes); }
static void invalidate(const volatile void *p,u32 bytes) { CALL(0x1034fa29u,void,const volatile void *,u32)(p,bytes); }

static void set_phase(u32 value) { store(&phase,value); }

static void refresh_standby(u32 time)
{
    if (time-standby_refreshed_at<STANDBY_REFRESH_MS) return;
    CALL(0x103db2c1u,void,void)();
    standby_refreshed_at=time;
}

static void wait_during_send(u32 delay)
{
    refresh_standby(now());
    pause(delay);
}

static void publish_request(volatile struct mta_send_request *request,u32 command)
{
    request->command=command;
    clean(request,sizeof(*request));
}

static int sync_route(void)
{
    u32 args[4]={SCAN_ROUTE&~31u,32u,0,0};
    __asm__ volatile("dsb sy" ::: "memory");
    return !CALL(0x104ba045u,u32,u32,u32,void *,u32)(1,0,args,1);
}

static int install_route(void)
{
    const u32 target=(u32)z72_wireless_shared(Z72_AUX_MTA_SENDER_SCAN_START);
    if (target<0xb1600000u || !(target&1u)) return 0;
    if (WORD(SCAN_ROUTE)==target) return 1;
    if (WORD(SCAN_ROUTE-4u)!=5u || WORD(SCAN_ROUTE)!=SCAN_STOCK) return 0;
    WORD(SCAN_ROUTE)=target;
    if (sync_route()) return 1;
    WORD(SCAN_ROUTE)=SCAN_STOCK;
    sync_route();
    return 0;
}

static void stock_started(u32 result) { store(&ble_start,result); }
static void stock_stopped(u32 result) { store(&ble_stop,result); }

static int finish_empty_pairing_stop(void)
{
    if (BYTE(WIRELESS_MODE)!=PAIRING_STOPPING || WORD(WIRELESS_USERS)!=PAIRING_USER ||
        BYTE(WIRELESS_OPERATION)!=PAIRING_OPERATION || BYTE(PAIRING_DRIVER+0x5dc)!=1u ||
        BYTE(PAIRING_DRIVER+0x5dd)!=PAIRING_CLOSE_PENDING ||
        WORD(PAIRING_DRIVER+0x5e8) || WORD(PAIRING_DRIVER+0x5ec)) return 0;
    /* The native stop waits for one of its two own link handles. The MTA
     * worker already closed its separate GATT link, so no handle can reply. */
    const u32 status=0;
    CALL(0x1047aee3u,void,u32,const u32 *)(0x040b0007u,&status);
    return 1;
}

static void stock_scan_replied(u32 event,u32 status,u32 app)
{
    (void)app;
    if (event==0x2004u) store(&scan_reply,status);
}

static int matches_file(const volatile struct mta_send_file *entry,const char *name,u32 bytes)
{
    if (entry->bytes!=bytes) return 0;
    for (u32 i=0;i<sizeof(entry->name);++i) {
        if (entry->name[i]!=name[i]) return 0;
        if (!name[i]) return 1;
    }
    return 0;
}

static int produce_jpeg(volatile struct mta_send_request *request,struct mta_send_data *data,
                        struct mta_photo_file *photo,u32 *index)
{
    if (!photo->remaining) {
        char name[MTA_SEND_NAME_BYTES+1]={0};
        if (!mta_photo_open(photo,job_ids[*index],name) ||
            !matches_file(&request->files[*index],name,photo->remaining)) return 0;
    }
    const u32 bytes=photo->remaining<MTA_SEND_CHUNK ? photo->remaining : MTA_SEND_CHUNK;
    const u32 sequence=request->produced;
    unsigned char *slot=data->jpeg[sequence%MTA_SEND_SLOTS];
    if (mta_photo_read_chunk(photo,slot,MTA_SEND_SLOT_BYTES,bytes)!=(int)bytes) return 0;
    u32 *checks=data->jpeg_crc[sequence%MTA_SEND_SLOTS];
    for (u32 offset=0;offset<bytes;offset+=MTA_TLS_RECORD_BYTES) {
        const u32 left=bytes-offset;
        checks[offset/MTA_TLS_RECORD_BYTES]=mta_photo_crc(slot+offset,left<MTA_TLS_RECORD_BYTES ? left : MTA_TLS_RECORD_BYTES);
    }
    if (!photo->remaining) {
        if (!mta_photo_close(photo)) return 0;
        ++*index;
    }
    clean(slot,(bytes+63u)&~63u);
    clean(checks,sizeof(data->jpeg_crc[0]));
    request->produced=sequence+1u;
    clean(request,sizeof(*request));
    return 1;
}

static u32 transfer(volatile struct mta_send_request *request,
                    const volatile struct mta_send_report *report,struct mta_send_data *data,
                    struct mta_photo_file *photo)
{
    const u32 start=now();
    u32 last_consumed=0,stopping=0,stop_at=0,activity=start,file_index=0;
    u32 tls_generation[MTA_TLS_SLOTS]={0};
    struct mta_tls_peer peer={0};
    u32 result;
    for (;;) {
        invalidate(report,sizeof(*report));
        const u32 current=report->phase;
        store(&scan_reports,report->scan_reports);
        store(&scan_params,report->scan_params);
        store(&streamed_bytes,report->streamed_bytes);
        store(&stream_ms,report->stream_ms);
        if (current==SEND_DONE) {
            store(&gatt.step,report->gatt.step);
            store(&gatt.submitted,report->gatt.submitted);
            store(&gatt.completed,report->gatt.completed);
            store(&gatt.blocked,report->gatt.blocked);
            store(&gatt.close_submit,report->gatt.close_submit);
            store(&gatt.close_flags,report->gatt.close_flags);
            store(&job.stage,report->job.stage);
            store(&job.status_bytes,report->job.status_bytes);
            store(&job.ap_entry_state,report->job.ap_entry_state);
            store(&job.ap_init_state,report->job.ap_init_state);
            store(&job.ap_group_state,report->job.ap_group_state);
            store(&job.frequency_mhz,report->job.frequency_mhz);
            store(&job.tcp_buffer_bytes,report->job.tcp_buffer_bytes);
            store(&job.download_ms,report->job.download_ms);
            store(&job.tcp_write_ms,report->job.tcp_write_ms);
            store(&job.source_wait_ms,report->job.source_wait_ms);
            const u32 encrypted=report->job.main_tls_records;
            store(&job.main_tls_records,encrypted>=peer.records ? encrypted-peer.records : 0);
            store(&job.pipelined_records,report->job.pipelined_records);
            store(&job.tls_reply_wait_ms,report->job.tls_reply_wait_ms);
            store(&job.parallel_pairs,report->job.parallel_pairs);
            store(&job.parallel_tls_state,report->job.parallel_tls_state);
            store(&job.integrity,report->job.integrity);
            store(&job.integrity_offset,report->job.integrity_offset);
            store(&main_tls_crypto_ms,mta_tls_crypto_ms());
            store(&slave_tls_records,peer.records);
            store(&slave_tls_fallbacks,peer.fallbacks);
            store(&slave_tls_integrity_fallbacks,peer.integrity_fallbacks);
            result=report->outcome;
            store(&auxiliary_outcome,result);
            volatile unsigned char *tls=(volatile unsigned char *)&data->tls;
            for (u32 i=0;i<sizeof(data->tls);++i) tls[i]=0;
            clean(data->tls,sizeof(data->tls));
            break;
        }
        if (current==SEND_STREAMING) {
            const u32 time=now();
            if (peer.state==MTA_PEER_UNCHECKED) mta_tls_peer_open(&peer,time);
            mta_tls_peer_poll(&peer,time);
            mta_tls_dispatch(&peer,data->tls,tls_generation,time);
            const u32 parallel=peer.state==MTA_PEER_READY;
            if (request->parallel_tls!=parallel) {
                request->parallel_tls=parallel;
                clean(request,sizeof(*request));
            }
            store(&slave_tls_state,peer.state);
        }
        const u32 reply=load(&scan_reply);
        const u32 time=now();
        refresh_standby(time);
        const u32 consumed=report->consumed;
        if (current!=SEND_STREAMING || consumed!=last_consumed) activity=time;
        last_consumed=consumed;
        if (!stopping && (load(&request_stop) || (reply!=0 && reply!=MTA_PENDING) ||
            (current==SEND_STARTING && time-start>=12000u) ||
            (current==SEND_STREAMING ? time-activity>=30000u : time-start>=240000u))) {
            publish_request(request,SEND_STOP);
            stop_at=now();
            stopping=1;
            set_phase(SEND_RESTORING);
        }
        if (stopping) {
            if (current==SEND_STARTING || now()-stop_at>=18000u) {
                result=load(&request_stop) ? MTA_SEND_CANCELLED : SEND_ERR_RADIO;
                break;
            }
        } else {
            if (current==SEND_PICK && load(&phase)!=SEND_PICK && request->command==SEND_SCAN) {
                const u32 count=report->peer_count;
                if (count>MTA_SEND_PEERS) {
                    result=SEND_ERR_BLE;
                    break;
                }
                unsigned char *out=(unsigned char *)peers;
                const volatile unsigned char *in=(const volatile unsigned char *)report->peers;
                for (u32 i=0;i<count*sizeof(*peers);++i) out[i]=in[i];
                store(&peer_count,count);
            }
            if (current==SEND_PICK && request->command==SEND_SCAN) {
                const u32 index=load(&chosen);
                if (index<load(&peer_count)) {
                    /* This request started pairing from idle. Reuse only the
                     * AP prepared by that session while it is the sole user. */
                    request->pairing_ap=BYTE(WIRELESS_MODE)==PAIRING_READY &&
                        BYTE(WIRELESS_OPERATION)==PAIRING_OPERATION && WORD(WIRELESS_USERS)==PAIRING_USER;
                    for (u32 i=0;i<sizeof(request->address);++i) request->address[i]=peers[index].address[i];
                    publish_request(request,SEND_SELECTED);
                }
            }
            set_phase(current==SEND_PICK && request->command==SEND_SELECTED ? SEND_LINKING : current);
            if (current==SEND_STREAMING && file_index<job_count && !request->read_failed &&
                request->produced-consumed<MTA_SEND_SLOTS) {
                if (!produce_jpeg(request,data,photo,&file_index)) {
                    request->read_failed=1;
                    clean(request,sizeof(*request));
                }
                activity=time;
                continue;
            }
        }
        pause(current==SEND_STREAMING && !stopping ? TLS_POLL_MS : 10u);
    }
    mta_tls_peer_close(&peer);
    mta_tls_clear_records();
    return result;
}

static u32 run_send(void)
{
    store(&start_submit,MTA_PENDING);
    store(&ble_start,MTA_PENDING);
    store(&ble_stop,MTA_PENDING);
    store(&scan_submit,MTA_PENDING);
    store(&scan_reply,MTA_PENDING);
    store(&scan_reports,0);
    store(&scan_params,0);
    store(&streamed_bytes,0);
    store(&stream_ms,0);
    store(&ble_wait_ms,0);
    store(&scan_attempted,0);
    store(&gatt.step,0);
    store(&gatt.submitted,MTA_PENDING);
    store(&gatt.completed,MTA_PENDING);
    store(&gatt.blocked,0);
    store(&gatt.close_submit,MTA_PENDING);
    store(&gatt.close_flags,0);
    store(&job.stage,0);
    store(&job.status_bytes,0);
    store(&job.ap_entry_state,MTA_PENDING);
    store(&job.ap_init_state,MTA_PENDING);
    store(&job.ap_group_state,MTA_PENDING);
    store(&job.frequency_mhz,0);
    store(&job.tcp_buffer_bytes,0);
    store(&job.download_ms,0);
    store(&job.tcp_write_ms,0);
    store(&job.source_wait_ms,0);
    store(&job.main_tls_records,0);
    store(&job.pipelined_records,0);
    store(&job.tls_reply_wait_ms,0);
    store(&job.parallel_pairs,0);
    store(&job.parallel_tls_state,0);
    store(&job.integrity,0);
    store(&job.integrity_offset,0);
    store(&main_tls_crypto_ms,0);
    store(&slave_tls_records,0);
    store(&slave_tls_fallbacks,0);
    store(&slave_tls_integrity_fallbacks,0);
    store(&slave_tls_state,MTA_PEER_UNCHECKED);
    store(&auxiliary_outcome,MTA_PENDING);
    volatile struct mta_send_request *request=z72_wireless_shared(Z72_AUX_MTA_SENDER_REQUEST);
    volatile struct mta_send_report *report=z72_wireless_shared(Z72_AUX_MTA_SENDER_REPORT);
    struct mta_send_data *data=z72_wireless_shared(Z72_AUX_MTA_SENDER_DATA);
    if (!request || !report || !data || restore_failed ||
        CALL(0x1063c7d5u,u32,u32)(0x4601u) || CALL(0x1062d77du,u32,void)()==3u) return SEND_ERR_RADIO;
    if (load(&request_stop)) return MTA_SEND_CANCELLED;
    standby_refreshed_at=now()-STANDBY_REFRESH_MS;
    struct mta_photo_file photo={0};
    for (u32 i=0;i<job_count;++i) {
        if (load(&request_stop)) return MTA_SEND_CANCELLED;
        refresh_standby(now());
        struct mta_send_file entry={0};
        if (!mta_photo_open(&photo,job_ids[i],entry.name)) return SEND_ERR_PHOTO;
        entry.bytes=photo.remaining;
        if (!mta_photo_close(&photo)) return SEND_ERR_PHOTO;
        for (u32 j=0;j<sizeof(entry.name);++j) request->files[i].name[j]=entry.name[j];
        request->files[i].bytes=entry.bytes;
    }
    u32 result=SEND_ERR_RADIO;
    if (BYTE(WIRELESS_MODE)==PAIRING_IDLE && !WORD(WIRELESS_USERS) && install_route() && !load(&request_stop)) {
        report->phase=SEND_STARTING;
        report->outcome=SEND_ERR_RADIO;
        report->consumed=report->streamed_bytes=report->peer_count=report->scan_reports=0;
        report->scan_params=report->stream_ms=0;
        report->gatt=(struct mta_send_gatt_report){
            .submitted=MTA_PENDING,.completed=MTA_PENDING,.close_submit=MTA_PENDING
        };
        report->job=(struct mta_send_job_report){
            .ap_entry_state=MTA_PENDING,.ap_init_state=MTA_PENDING,.ap_group_state=MTA_PENDING
        };
        clean(report,sizeof(*report));
        request->file_count=job_count;
        request->produced=request->read_failed=request->pairing_ap=request->parallel_tls=0;
        for (u32 i=0;i<MTA_TLS_SLOTS;++i) {
            data->tls[i].request.generation=0;
            data->tls[i].reply.generation=0;
            clean(&data->tls[i],128);
        }
        store(&start_submit,CALL(0x1062d875u,u32,void (*)(u32))(stock_started));
        if (!load(&start_submit)) {
            const u32 start=now();
            while (load(&ble_start)==MTA_PENDING && now()-start<12000u) wait_during_send(25);
            store(&ble_wait_ms,now()-start);
            const u32 entered=load(&ble_start);
            if (load(&request_stop)) result=MTA_SEND_CANCELLED;
            else if (!entered) {
                publish_request(request,SEND_SCAN);
                store(&scan_attempted,1);
                const u32 submitted=CALL(0x104a3b19u,u32,void (*)(u32,u32,u32))(stock_scan_replied);
                store(&scan_submit,submitted);
                if (submitted==IPC_QUEUED) result=transfer(request,report,data,&photo);
            }
            set_phase(SEND_RESTORING);
            publish_request(request,SEND_STOP);
            u32 stopped=0;
            if (!entered || entered==MTA_PENDING) {
                invalidate(report,sizeof(*report));
                const int worker_released=load(&scan_submit)!=IPC_QUEUED ||
                    (report->phase==SEND_DONE && report->outcome!=MTA_SEND_STOP_FAILED);
                CALL(0x1062d8a9u,void,void (*)(u32))(stock_stopped);
                const u32 start=now();
                int completed_empty_stop=0;
                while (load(&ble_stop)==MTA_PENDING && now()-start<6000u) {
                    if (!entered && worker_released && !completed_empty_stop)
                        completed_empty_stop=finish_empty_pairing_stop();
                    wait_during_send(25);
                }
                stopped=load(&ble_stop);
                if (completed_empty_stop && stopped==BLE_STOP_INACTIVE && BYTE(WIRELESS_MODE)==PAIRING_STOPPING &&
                    !WORD(WIRELESS_USERS) && !BYTE(WIRELESS_OPERATION) && !BYTE(PAIRING_DRIVER+0x5dc) &&
                    !WORD(PAIRING_DRIVER+0x5e8) && !WORD(PAIRING_DRIVER+0x5ec)) {
                    /* With no native link the callback clears the pairing user
                     * but leaves WLAN prepared. Send the native release event. */
                    CALL(0x1043f87du,void,u32,u32)(0x04000000u,0);
                }
                if (!stopped || completed_empty_stop) {
                    while (BYTE(WIRELESS_MODE)!=PAIRING_IDLE && now()-start<6000u) wait_during_send(25);
                    if (BYTE(WIRELESS_MODE)!=PAIRING_IDLE || WORD(WIRELESS_USERS)) stopped=MTA_PENDING;
                }
            }
            invalidate(report,sizeof(*report));
            const u32 auxiliary_phase=report->phase;
            if (stopped && (stopped!=BLE_STOP_INACTIVE || entered==MTA_PENDING ||
                (load(&scan_submit)==IPC_QUEUED && auxiliary_phase!=SEND_DONE))) {
                restore_failed=1;
                if (result==MTA_SEND_OK) result=MTA_SEND_STOP_FAILED;
            }
            if (auxiliary_phase!=SEND_DONE && auxiliary_phase!=SEND_STARTING) result=MTA_SEND_STOP_FAILED;
            if (result==MTA_SEND_STOP_FAILED) restore_failed=1;
        }
        publish_request(request,SEND_IDLE);
    } else if (load(&request_stop)) result=MTA_SEND_CANCELLED;
    if (photo.remaining) mta_photo_close(&photo);
    return result;
}

static void control(void *argument)
{
    (void)argument;
    for (;;) {
        if (load(&request_start)) {
            store(&outcome,run_send());
            store(&request_start,0);
            set_phase(SEND_DONE);
        }
        pause(100);
    }
}

int mta_sender_start_batch(const u32 *ids,u32 count)
{
    if (!count || count>MTA_SEND_FILES || load(&phase)!=SEND_DONE) return 0;
    if (!worker_started) {
        const unsigned char *template=z72_native_task_template();
        if (!template || !z72_native_task_start(template,task_args,task,control,1)) {
            store(&outcome,SEND_ERR_RADIO);
            return 0;
        }
        worker_started=1;
    }
    for (u32 i=0;i<count;++i) job_ids[i]=ids[i];
    job_count=count;
    store(&peer_count,0);
    store(&chosen,MTA_SEND_PEERS);
    store(&request_stop,0);
    set_phase(SEND_STARTING);
    store(&request_start,1);
    return 1;
}

int mta_sender_start(u32 photo_id) { return mta_sender_start_batch(&photo_id,1); }

void mta_sender_cancel(void)
{
    if (load(&phase)!=SEND_DONE) store(&request_stop,1);
}
void mta_sender_select(u32 peer)
{
    u32 unset=MTA_SEND_PEERS;
    if (load(&phase)==SEND_PICK && !load(&request_stop) && peer<load(&peer_count))
        __atomic_compare_exchange_n(&chosen,&unset,peer,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}
u32 mta_sender_phase(void) { return load(&phase); }
u32 mta_sender_outcome(void) { return load(&outcome); }
u32 mta_sender_peers(struct mta_send_peer out[MTA_SEND_PEERS])
{
    const u32 count=load(&peer_count);
    CALL(0x10360facu,void *,void *,const void *,u32)(out,peers,count*sizeof(*peers));
    return count;
}
int mta_sender_holds_wifi(void) { return load(&phase)!=SEND_DONE; }

void mta_sender_diagnostics(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"phase",load(&phase));
    z72_diagnostics_u32(log,"outcome",load(&outcome));
    z72_diagnostics_u32(log,"peers",load(&peer_count));
    z72_diagnostics_u32(log,"start_submit",load(&start_submit));
    z72_diagnostics_u32(log,"ble_start",load(&ble_start));
    z72_diagnostics_u32(log,"ble_wait_ms",load(&ble_wait_ms));
    z72_diagnostics_u32(log,"scan_attempted",load(&scan_attempted));
    z72_diagnostics_u32(log,"scan_submit",load(&scan_submit));
    z72_diagnostics_u32(log,"scan_reply",load(&scan_reply));
    z72_diagnostics_u32(log,"scan_reports",load(&scan_reports));
    const u32 params=load(&scan_params);
    z72_diagnostics_u32(log,"scan_interval",params>>16);
    z72_diagnostics_u32(log,"scan_window",params&0xffffu);
    z72_diagnostics_u32(log,"gatt_step",load(&gatt.step));
    z72_diagnostics_u32(log,"gatt_submit",load(&gatt.submitted));
    z72_diagnostics_u32(log,"gatt_result",load(&gatt.completed));
    z72_diagnostics_u32(log,"gatt_blocked",load(&gatt.blocked));
    z72_diagnostics_u32(log,"gatt_close_submit",load(&gatt.close_submit));
    z72_diagnostics_u32(log,"gatt_close_flags",load(&gatt.close_flags));
    z72_diagnostics_u32(log,"job_stage",load(&job.stage));
    z72_diagnostics_u32(log,"status_bytes",load(&job.status_bytes));
    z72_diagnostics_u32(log,"ap_entry_state",load(&job.ap_entry_state));
    z72_diagnostics_u32(log,"ap_init_state",load(&job.ap_init_state));
    z72_diagnostics_u32(log,"ap_group_state",load(&job.ap_group_state));
    z72_diagnostics_u32(log,"aux_outcome",load(&auxiliary_outcome));
    z72_diagnostics_u32(log,"streamed_bytes",load(&streamed_bytes));
    z72_diagnostics_u32(log,"stream_ms",load(&stream_ms));
    z72_diagnostics_u32(log,"frequency_mhz",load(&job.frequency_mhz));
    z72_diagnostics_u32(log,"tcp_buffer_bytes",load(&job.tcp_buffer_bytes));
    z72_diagnostics_u32(log,"download_ms",load(&job.download_ms));
    z72_diagnostics_u32(log,"tcp_write_ms",load(&job.tcp_write_ms));
    z72_diagnostics_u32(log,"source_wait_ms",load(&job.source_wait_ms));
    z72_diagnostics_u32(log,"main_tls_records",load(&job.main_tls_records));
    z72_diagnostics_u32(log,"pipelined_records",load(&job.pipelined_records));
    z72_diagnostics_u32(log,"main_tls_crypto_ms",load(&main_tls_crypto_ms));
    z72_diagnostics_u32(log,"tls_reply_wait_ms",load(&job.tls_reply_wait_ms));
    z72_diagnostics_u32(log,"slave_tls_records",load(&slave_tls_records));
    z72_diagnostics_u32(log,"slave_tls_fallbacks",load(&slave_tls_fallbacks));
    z72_diagnostics_u32(log,"slave_tls_integrity_fallbacks",load(&slave_tls_integrity_fallbacks));
    z72_diagnostics_u32(log,"slave_tls_state",load(&slave_tls_state));
    z72_diagnostics_u32(log,"parallel_pairs",load(&job.parallel_pairs));
    z72_diagnostics_u32(log,"parallel_tls_state",load(&job.parallel_tls_state));
    z72_diagnostics_u32(log,"integrity_stage",load(&job.integrity));
    z72_diagnostics_u32(log,"integrity_record_offset",load(&job.integrity_offset));
    z72_diagnostics_u32(log,"ble_stop",load(&ble_stop));
    z72_diagnostics_u32(log,"cancel_requested",load(&request_stop));
}
