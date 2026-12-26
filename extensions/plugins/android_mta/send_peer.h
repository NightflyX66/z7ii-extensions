/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_PEER_H
#define Z72_ANDROID_MTA_SEND_PEER_H

#include "send_record.h"

enum { MTA_TLS_PEER_MAGIC=0x4d544154u, MTA_TLS_PEER_VERSION=4u, MTA_TLS_PEER_OFFSET=76u,
       MTA_TLS_MASTER_RAM=0xb0000000u, MTA_TLS_MASTER_SHARED=0xb1600000u,
       MTA_TLS_MASTER_LIMIT=0xc0000000u, MTA_TLS_MASTER_ALIAS=0x40000000u };
enum mta_tls_peer_state {
    MTA_PEER_UNCHECKED, MTA_PEER_HOST, MTA_PEER_IMAGE, MTA_PEER_HEADER, MTA_PEER_MAILBOX,
    MTA_PEER_WAIT, MTA_PEER_READY, MTA_PEER_NO_ACK, MTA_PEER_RECORD_FAILED
};

struct mta_tls_peer_mailbox {
    _Alignas(64) unsigned int session;
    _Alignas(64) unsigned int acknowledged;
    struct mta_tls_mailbox record;
};

#ifdef Z72_MTA_TLS_SLAVE
extern struct mta_tls_peer_mailbox mta_tls_slave_mailbox;
void mta_tls_slave_init(void);
int mta_tls_slave_service(void);
#else
struct mta_tls_peer {
    struct mta_tls_peer_mailbox *remote;
    unsigned int session,opened,wake_at,token,started,records,fallbacks,integrity_fallbacks;
    enum mta_tls_peer_state state;
    int wake_supported;
    unsigned int pending_slot;
};

void mta_tls_peer_open(struct mta_tls_peer *peer,unsigned int now);
void mta_tls_peer_poll(struct mta_tls_peer *peer,unsigned int now);
void mta_tls_peer_close(struct mta_tls_peer *peer);
void mta_tls_dispatch(struct mta_tls_peer *peer,struct mta_tls_mailbox *slots,
                      unsigned int last[MTA_TLS_SLOTS],unsigned int now);
#endif
#endif
