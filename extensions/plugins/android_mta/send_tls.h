/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_TLS_H
#define Z72_ANDROID_MTA_SEND_TLS_H

#include "session.h"
#include "bearssl.h"
#include "send_record.h"

struct mta_sender_tls_identity {
    br_ec_private_key key;
    br_x509_certificate certificate;
    unsigned char secret[32], encoded[512];
};

enum { MTA_TLS_BUFFER_OFFSET=MTA_TLS_HEADROOM-MTA_TLS_HEADER_BYTES };

struct mta_sender_tls_channel {
    br_ssl_server_context server;
    br_sslio_context io;
    _Alignas(4) unsigned char buffer[BR_SSL_BUFSIZE_MONO+MTA_TLS_BUFFER_OFFSET];
};

/* Both sockets share one identity generated for the current transfer. */
int mta_sender_certificate(struct mta_sender_tls_identity *identity,const unsigned char entropy[MTA_ENTROPY_BYTES]);
int mta_sender_tls_accept(struct mta_sender_tls_channel *channel,const struct mta_sender_tls_identity *identity,
                          const unsigned char entropy[MTA_ENTROPY_BYTES],void *socket,
                          int (*read)(void *,unsigned char *,size_t),int (*write)(void *,const unsigned char *,size_t),
                          struct mta_tls_mailbox *mailboxes,const volatile u32 *parallel);
int mta_sender_tls_write_photo(br_sslio_context *io,const void *data,size_t bytes,const u32 *checks);
int mta_sender_tls_finish_download(int complete);
u32 mta_tls_main_records(void);
u32 mta_tls_pipelined_records(void);
u32 mta_tls_reply_wait_ms(void);
u32 mta_tls_parallel_pairs(void);
u32 mta_tls_parallel_state(void);
u32 mta_tls_integrity(u32 *offset);

#endif
