/* SPDX-License-Identifier: MIT */
#include "send_job.h"
#include "send_tls.h"
#include "group_owner.h"
#include "send_ipc.h"

#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))
#define CALL NATIVE
#include "tcp_send_ring.h"

enum { PREPARE=1, READ_STATUS, START_GROUP, OPEN_LISTENER, WRITE_GROUP, INVITE_PHONE, DOWNLOAD_FILES };

struct send_connection {
    const struct mta_send_job *job;
    int fd;
    unsigned char peer[4];
    volatile struct mta_send_job_report *report;
};

static struct mta_sender_tls_identity tls_identity;
extern struct mta_send_data mta_sender_data;
static struct mta_sender_tls_channel control,download;
static struct mta_group_owner group_owner;
static struct tcp_send_ring download_ring;
static _Alignas(64) unsigned char download_send_buffer[65536];

static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }

static void close_socket(int fd)
{
    if (fd>0) NATIVE(0xb10937d9u,int,int)(fd);
}

static int listen_on(u32 port)
{
    const _Alignas(4) unsigned char address[16]={16,2,port>>8,port&255u,192,168,49,1};
    const int fd=NATIVE(0xb10930cfu,int,int,int,int)(2,1,0);
    if (fd<1) return -1;
    if (fd<=32 && !NATIVE(0xb10931c7u,int,int,const void *,u32)(fd,address,sizeof(address)) &&
        !NATIVE(0xb1093245u,int,int,int)(fd,2)) return fd;
    close_socket(fd);
    return -1;
}

static int accept_peer(int listener,struct send_connection *connection,const unsigned char *peer,u32 wait_ms)
{
    const u32 mask=1u<<((u32)listener-1u),start=tick();
    const u32 receive_wait[4]={8,0,0,0}, poll[4]={1,0,0,0};
    while (connection->job->active(connection->job->context) && tick()-start<wait_ms) {
        u32 ready=mask;
        const int selected=NATIVE(0xb1094c6fu,int,int,u32 *,void *,void *,const u32 *)(listener,&ready,0,0,poll);
        if (selected<0) break;
        if (!selected || !(ready&mask)) continue;
        /* `select` also reports readable when a socket is no longer a live listener. */
        const volatile u32 *entry=(const volatile u32 *)(0xb140e750u+(u32)listener*12u);
        if (entry[0]!=1u || entry[1]!=0xb1201604u || !entry[2] ||
            *(const volatile unsigned char *)(entry[2]+0xe4u)!=2u) break;
        _Alignas(4) unsigned char address[16];
        u32 address_bytes=sizeof(address);
        const int fd=NATIVE(0xb109328fu,int,int,void *,u32 *)(listener,address,&address_bytes);
        if (fd<1) continue;
        int match=address_bytes==sizeof(address) && address[1]==2u && address[4]==192u &&
            address[5]==168u && address[6]==49u && address[7]>=2u && address[7]<=102u;
        for (u32 i=0;match && peer && i<4u;++i) if (peer[i]!=address[4u+i]) match=0;
        int (*opt)(int,u32,u32,const void *,u32)=(void *)0xb1093d35u;
        if (match && !opt(fd,0xffffu,0x1005u,receive_wait,sizeof(receive_wait)) &&
            !opt(fd,0xffffu,0x1006u,receive_wait,sizeof(receive_wait))) {
            connection->fd=fd;
            for (u32 i=0;i<4u;++i) connection->peer[i]=address[4u+i];
            return 1;
        }
        close_socket(fd);
    }
    return 0;
}

static int socket_read(void *context,unsigned char *buffer,size_t bytes)
{
    const struct send_connection *connection=context;
    if (!connection->job->active(connection->job->context)) return -1;
    const int n=NATIVE(0xb109366bu,int,int,void *,u32,u32)(connection->fd,buffer,bytes,0);
    return n>0 ? n : -1;
}

static int socket_write(void *context,const unsigned char *buffer,size_t bytes)
{
    const struct send_connection *connection=context;
    if (!connection->job->active(connection->job->context)) return -1;
    const u32 started=connection->report ? tick() : 0;
    const int n=NATIVE(0xb1093495u,int,int,const void *,u32,u32)(connection->fd,buffer,bytes,0);
    if (connection->report) connection->report->tcp_write_ms+=tick()-started;
    return n>0 ? n : -1;
}

static void prepare_download_socket(int fd,volatile struct mta_send_job_report *report)
{
    tcp_reclaim_send_ring(&download_ring);
    tcp_attach_send_ring_sized(&download_ring,fd,(u32)download_send_buffer,sizeof(download_send_buffer));
    u32 bytes=0,length=sizeof(bytes);
    if (!NATIVE(0xb1093947u,int,int,u32,u32,u32 *,u32 *)(fd,0xffffu,0x1001u,&bytes,&length) &&
        length==sizeof(bytes)) report->tcp_buffer_bytes=bytes;
}

static int serve_tls(struct mta_sender_tls_channel *channel,struct send_connection *connection)
{
    unsigned char seed[MTA_ENTROPY_BYTES];
    const struct mta_send_job *job=connection->job;
    const int ready=job->entropy(job->context,seed,sizeof(seed)) &&
        mta_sender_tls_accept(channel,&tls_identity,seed,connection,socket_read,socket_write,
                              channel==&download ? mta_sender_data.tls : 0,job->parallel_tls);
    mta_wipe(seed,sizeof(seed));
    return ready;
}

static void hex(char *out,const unsigned char *seed,u32 bytes)
{
    static const char digits[]="0123456789abcdef";
    for (u32 i=0;i<bytes;++i) {
        *out++=digits[seed[i]>>4];
        *out++=digits[seed[i]&15u];
    }
}

enum mta_send_outcome mta_send_run(struct mta_send_job *job,volatile struct mta_send_job_report *report)
{
    struct mta_identity identity;
    struct mta_group group={.ssid="DIRECT-00-Nikon-Z7II"};
    struct send_connection ctrl={.job=job,.fd=-1},file={.job=job,.fd=-1};
    unsigned char secret[MTA_ENTROPY_BYTES],config[30];
    unsigned char status[MTA_OFFER_BYTES];
    char envelope[MTA_OFFER_BYTES];
    enum mta_send_outcome result=MTA_SEND_ENTROPY_FAILED;
    int listener=-1;
    report->stage=PREPARE;
    if (!job->entropy(job->context,config,sizeof(config)) ||
        !job->entropy(job->context,secret,sizeof(secret)) || !mta_identity_create(&identity,secret) ||
        !job->entropy(job->context,secret,sizeof(secret)) || !mta_sender_certificate(&tls_identity,secret)) goto stop;
    mta_wipe(secret,sizeof(secret));
    hex(group.ssid+7,config,1);
    hex(group.passphrase,config+1,12);
    hex(job->batch.sender,config+13,4);
    hex(job->batch.task,config+17,12);
    job->batch.sender[MTA_SENDER_ID_BYTES]=job->batch.task[MTA_SEND_TASK_BYTES]=0;
    group.port=56000u+(u32)config[29]*4u;
    mta_wipe(config,sizeof(config));
    result=MTA_SEND_HANDSHAKE_FAILED;
    report->stage=READ_STATUS;
    const int got=job->read_status(job->context,status,sizeof(status));
    if (got<=0 || (u32)got>sizeof(status) || !job->active(job->context)) goto stop;
    report->status_bytes=(u32)got;
    result=MTA_SEND_GROUP_FAILED;
    report->stage=START_GROUP;
    if (!mta_go_start(&group_owner,&group,job->pairing_ap,report)) goto stop;
    result=MTA_SEND_LISTEN_FAILED;
    report->stage=OPEN_LISTENER;
    listener=listen_on(group.port);
    if (listener<1) goto stop;
    result=MTA_SEND_HANDSHAKE_FAILED;
    const u32 bytes=mta_group_seal(&identity,status,(u32)got,&group,group_owner.address,
                                  group_owner.frequency,job->batch.sender,envelope);
    mta_identity_clear(&identity);
    mta_wipe(group.passphrase,sizeof(group.passphrase));
    report->stage=WRITE_GROUP;
    if (!bytes || !job->write_group(job->context,envelope,bytes)) goto stop;
    mta_wipe(envelope,sizeof(envelope));
    if (!job->close_link(job->context)) {
        result=MTA_SEND_STOP_FAILED;
        goto stop;
    }
    result=MTA_SEND_INVITE_FAILED;
    report->stage=INVITE_PHONE;
    if (!accept_peer(listener,&ctrl,0,16000u) || !serve_tls(&control,&ctrl) ||
        !mta_send_invite(&control.io,&job->batch)) goto stop;
    job->progress(SEND_WAIT_PHONE);
    result=MTA_SEND_DOWNLOAD_FAILED;
    report->stage=DOWNLOAD_FILES;
    if (!accept_peer(listener,&file,ctrl.peer,45000u)) goto stop;
    prepare_download_socket(file.fd,report);
    if (!serve_tls(&download,&file)) goto stop;
    job->progress(SEND_STREAMING);
    file.report=report;
    const u32 started=tick();
    const int generated=mta_send_download(&download.io,&job->batch,job->read_photo,job->consume_photo,job->context);
    const int sent=mta_sender_tls_finish_download(generated);
    report->download_ms=tick()-started;
    report->main_tls_records=mta_tls_main_records();
    report->pipelined_records=mta_tls_pipelined_records();
    report->tls_reply_wait_ms=mta_tls_reply_wait_ms();
    report->parallel_pairs=mta_tls_parallel_pairs();
    report->parallel_tls_state=mta_tls_parallel_state();
    u32 integrity_offset;
    const u32 integrity=mta_tls_integrity(&integrity_offset);
    if (integrity) {
        report->integrity=integrity;
        report->integrity_offset=integrity_offset;
    }
    if (!sent) goto stop;
    close_socket(file.fd);
    file.fd=-1;
    result=mta_send_confirmed(&control.io,&job->batch) ? MTA_SEND_OK : MTA_SEND_NO_CONFIRMATION;
stop:
    mta_sender_tls_finish_download(0);
    close_socket(file.fd);
    tcp_reclaim_send_ring(&download_ring);
    close_socket(ctrl.fd);
    close_socket(listener);
    if (!job->close_link(job->context)) result=MTA_SEND_STOP_FAILED;
    mta_identity_clear(&identity);
    mta_wipe(&group,sizeof(group));
    mta_wipe(secret,sizeof(secret));
    mta_wipe(config,sizeof(config));
    mta_wipe(status,sizeof(status));
    mta_wipe(envelope,sizeof(envelope));
    mta_wipe(&tls_identity,sizeof(tls_identity));
    mta_wipe(&control,sizeof(control));
    mta_wipe(&download,sizeof(download));
    if (!mta_go_stop(&group_owner) || result==MTA_SEND_STOP_FAILED) return MTA_SEND_STOP_FAILED;
    return job->active(job->context) ? result : MTA_SEND_CANCELLED;
}
