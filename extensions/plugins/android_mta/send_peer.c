/* SPDX-License-Identifier: MIT */
#include "send_peer.h"
#include "host_version.h"
#include "slave_peer.h"

typedef uint32_t u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { MTA_TLS_PEER_TIMEOUT_MS=80u, MTA_TLS_PEER_OPEN_MS=180u, MTA_TLS_PEER_WAKE_MS=30u };
static u32 next_session;

void mta_tls_peer_close(struct mta_tls_peer *peer)
{
    if (!peer->remote) return;
    peer->remote->session=0;
    z72_slave_peer_clean(&peer->remote->session,64);
    peer->remote=0;
    peer->pending_slot=0;
}

void mta_tls_peer_open(struct mta_tls_peer *peer,u32 now)
{
    peer->state=MTA_PEER_HOST;
    if (z72_host_detect()!=Z72_HOST_R5) return;
    peer->state=MTA_PEER_IMAGE;
    const volatile struct z72_slave_peer_header *image=z72_slave_peer_image();
    if (!image) return;
    const volatile struct z72_slave_peer_header *header=(const volatile void *)
        ((const volatile unsigned char *)image+MTA_TLS_PEER_OFFSET);
    peer->state=MTA_PEER_HEADER;
    z72_slave_peer_invalidate(header,sizeof(*header));
    if (header->protocol!=MTA_TLS_PEER_MAGIC || header->version!=MTA_TLS_PEER_VERSION ||
        header->bytes!=sizeof(*peer->remote)) return;
    peer->state=MTA_PEER_MAILBOX;
    struct mta_tls_peer_mailbox *remote=z72_slave_peer_alias((u32)header->mailbox,sizeof(*remote));
    const u32 offset=(u32)remote-(u32)image;
    if (!remote || offset<MTA_TLS_PEER_OFFSET+sizeof(*header) ||
        offset>Z72_SLAVE_MAX_IMAGE-sizeof(*remote)) return;
    z72_slave_peer_invalidate(&remote->acknowledged,64);
    do { ++next_session; } while (!next_session || next_session==remote->acknowledged);
    peer->remote=remote;
    peer->session=next_session;
    peer->opened=now;
    peer->wake_at=now-MTA_TLS_PEER_WAKE_MS;
    peer->wake_supported=z72_slave_peer_wake_supported(image);
    peer->state=MTA_PEER_WAIT;
    remote->session=peer->session;
    z72_slave_peer_clean(&remote->session,64);
}

void mta_tls_peer_poll(struct mta_tls_peer *peer,u32 now)
{
    if (peer->state!=MTA_PEER_WAIT) return;
    struct mta_tls_peer_mailbox *remote=peer->remote;
    z72_slave_peer_invalidate(&remote->acknowledged,64);
    if (remote->acknowledged==peer->session) {
        z72_slave_peer_invalidate(&remote->record.reply,64);
        peer->token=remote->record.reply.generation;
        peer->state=MTA_PEER_READY;
    } else if (now-peer->opened>=MTA_TLS_PEER_OPEN_MS) {
        peer->state=MTA_PEER_NO_ACK;
        mta_tls_peer_close(peer);
    } else if (peer->wake_supported && now-peer->wake_at>=MTA_TLS_PEER_WAKE_MS) {
        peer->wake_at=now;
        /* Enqueue success does not imply the slave worker has run. */
        z72_slave_peer_notify();
    }
}

static int dispatch_slave(struct mta_tls_peer *peer,struct mta_tls_mailbox *slot,u32 last,u32 now)
{
    CALL(0x1034fa29u,void,const void *,u32)(&slot->request,64);
    const struct mta_tls_record_request *request=&slot->request;
    if (!request->generation || request->generation==last) return 0;
    if (!request->use_slave || !request->bytes || request->bytes>MTA_TLS_RECORD_BYTES) return -1;
    const u32 source=(u32)slot->data;
    if (source<MTA_TLS_MASTER_SHARED || source>MTA_TLS_MASTER_LIMIT-sizeof(slot->data)) return -1;
    struct mta_tls_mailbox *remote=&peer->remote->record;
    /* The wireless core wrote the slot uncached. The slave pulls that input
     * through the master alias and writes ciphertext only to its private slot. */
    remote->request=*request;
    remote->request.source_alias=MTA_TLS_MASTER_ALIAS+(source-MTA_TLS_MASTER_RAM);
    if (!++peer->token) ++peer->token;
    remote->request.generation=peer->token;
    z72_slave_peer_clean(&remote->request,64);
    peer->started=now;
    return 1;
}

static void collect_slave(struct mta_tls_peer *peer,struct mta_tls_mailbox *slots,u32 *last,u32 now)
{
    const u32 index=peer->pending_slot;
    struct mta_tls_mailbox *slot=&slots[index];
    struct mta_tls_mailbox *remote=&peer->remote->record;
    z72_slave_peer_invalidate(&remote->reply,64);
    const u32 expected=slot->request.bytes+MTA_TLS_HEADER_BYTES+MTA_TLS_TAG_BYTES;
    if (remote->reply.generation==peer->token && remote->reply.bytes==expected && !remote->reply.integrity) {
        const u32 size=expected+MTA_TLS_HEADROOM-MTA_TLS_HEADER_BYTES;
        const u32 span=(size+63u)&~63u;
        z72_slave_peer_invalidate(remote->data,span);
        CALL(0x10360facu,void,void *,const void *,u32)(slot->data,remote->data,size);
        CALL(0x1034f9edu,void,void *,u32)(slot->data,span);
        last[index]=slot->request.generation;
        mta_tls_reply(slot,last[index],expected,MTA_INTEGRITY_OK);
        peer->pending_slot=0;
        ++peer->records;
    } else if (remote->reply.generation==peer->token || now-peer->started>=MTA_TLS_PEER_TIMEOUT_MS) {
        /* The original plaintext remains in the wireless slot. A late reply
         * only writes to the separate slave mailbox. */
        ++peer->fallbacks;
        if (remote->reply.generation==peer->token && remote->reply.integrity) ++peer->integrity_fallbacks;
        peer->state=MTA_PEER_RECORD_FAILED;
        mta_tls_peer_close(peer);
    }
}

void mta_tls_dispatch(struct mta_tls_peer *peer,struct mta_tls_mailbox *slots,
                      u32 last[MTA_TLS_SLOTS],u32 now)
{
    if (peer->pending_slot) collect_slave(peer,slots,last,now);
    if (peer->state==MTA_PEER_READY && !peer->pending_slot) {
        for (u32 i=1;i<MTA_TLS_SLOTS;++i) {
            const int result=dispatch_slave(peer,&slots[i],last[i],now);
            if (result>0) {
                peer->pending_slot=i;
                break;
            }
            if (result<0) mta_tls_process_record(&slots[i],&last[i]);
        }
    }
    mta_tls_process_record(&slots[0],&last[0]);
    if (peer->pending_slot) collect_slave(peer,slots,last,now);
    if (peer->state!=MTA_PEER_READY) mta_tls_process_record(&slots[1],&last[1]);
    if (peer->state==MTA_PEER_RECORD_FAILED) mta_tls_process_record(&slots[2],&last[2]);
}
