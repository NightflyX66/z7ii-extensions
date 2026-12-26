/* SPDX-License-Identifier: MIT */
#include "send_record.h"
#include "send_check.h"
#pragma GCC visibility push(hidden)
#include "bearssl.h"
#include <string.h>

#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#ifdef Z72_MTA_TLS_SLAVE
#include "send_peer.h"
#include "slave_peer.h"
#define RECORD_CLEAN z72_slave_peer_clean
#define RECORD_INVALIDATE z72_slave_peer_invalidate
#else
#define RECORD_CLEAN CALL(0x1034f9edu,void,void *,size_t)
#define RECORD_INVALIDATE CALL(0x1034fa29u,void,const void *,size_t)
#endif

static struct {
    br_sslrec_gcm_context context;
    unsigned char key[MTA_TLS_KEY_BYTES],iv[MTA_TLS_IV_BYTES];
    unsigned int initialized;
} record_cipher;
#ifndef Z72_MTA_TLS_SLAVE
static unsigned int crypto_ms;

static unsigned int now(void)
{
    return CALL(0x1062e59du,unsigned int,void)();
}

unsigned int mta_tls_crypto_ms(void) { return crypto_ms; }
#endif

void mta_tls_clear_records(void)
{
    volatile unsigned char *secret=(volatile unsigned char *)&record_cipher;
    for (size_t i=0;i<sizeof(record_cipher);++i) secret[i]=0;
#ifndef Z72_MTA_TLS_SLAVE
    crypto_ms=0;
#endif
}

void *memcpy(void *destination,const void *source,size_t bytes)
{
#ifdef Z72_MTA_TLS_SLAVE
    unsigned char *out=destination;
    const unsigned char *in=source;
    for (size_t i=0;i<bytes;++i) out[i]=in[i];
#else
    CALL(0x10360facu,void,void *,const void *,size_t)(destination,source,bytes);
#endif
    return destination;
}

void __aeabi_memcpy(void *destination,const void *source,size_t bytes)
{
    (void)memcpy(destination,source,bytes);
}

void *memset(void *destination,int value,size_t bytes)
{
    unsigned char *out=destination;
    for (size_t i=0;i<bytes;++i) out[i]=(unsigned char)value;
    return destination;
}

void mta_tls_reply(struct mta_tls_mailbox *mailbox,unsigned int generation,unsigned int bytes,unsigned int integrity)
{
    mailbox->reply.bytes=bytes;
    mailbox->reply.integrity=integrity;
    mailbox->reply.generation=generation;
    RECORD_CLEAN(&mailbox->reply,64);
}

#ifdef Z72_MTA_TLS_SLAVE
static int pull_plaintext(struct mta_tls_mailbox *mailbox,size_t bytes,size_t span)
{
    typedef unsigned int __attribute__((may_alias)) word;
    const unsigned int source=mailbox->request.source_alias;
    if (!mailbox->request.check_crc || bytes!=MTA_TLS_RECORD_BYTES || (source&63u) ||
        source<MTA_TLS_MASTER_ALIAS+(MTA_TLS_MASTER_SHARED-MTA_TLS_MASTER_RAM) ||
        source>MTA_TLS_MASTER_ALIAS+(MTA_TLS_MASTER_LIMIT-MTA_TLS_MASTER_RAM)-span) return 0;
    RECORD_INVALIDATE((const void *)source,span);
    const word *in=(const void *)(source+MTA_TLS_HEADROOM);
    word *out=(void *)(mailbox->data+MTA_TLS_HEADROOM);
    for (size_t i=0;i<MTA_TLS_RECORD_BYTES/sizeof(word);++i) out[i]=in[i];
    return 1;
}
#endif

int mta_tls_process_record(struct mta_tls_mailbox *mailbox,unsigned int *last)
{
    RECORD_INVALIDATE(&mailbox->request,64);
    const struct mta_tls_record_request *request=&mailbox->request;
    const unsigned int generation=request->generation;
    if (!generation || generation==*last) return 0;
    *last=generation;
    size_t bytes=request->bytes;
    unsigned int integrity=MTA_INTEGRITY_OK;
    if (!bytes || bytes>MTA_TLS_RECORD_BYTES || request->type<20u ||
        request->type>23u || request->version!=0x0303u) bytes=0;
    const size_t span=(MTA_TLS_HEADROOM+bytes+MTA_TLS_TAG_BYTES+63u)&~63u;
    if (bytes) {
#ifdef Z72_MTA_TLS_SLAVE
        if (!pull_plaintext(mailbox,bytes,span)) {
            integrity=MTA_INTEGRITY_SLAVE;
            bytes=0;
        }
#else
        RECORD_INVALIDATE(mailbox->data,span);
#endif
        if (bytes && request->check_crc && mta_photo_crc(mailbox->data+MTA_TLS_HEADROOM,bytes)!=request->crc) {
#ifdef Z72_MTA_TLS_SLAVE
            integrity=MTA_INTEGRITY_SLAVE;
#else
            integrity=MTA_INTEGRITY_MAIN;
#endif
            bytes=0;
        }
    }
    if (bytes) {
#ifndef Z72_MTA_TLS_SLAVE
        const unsigned int started=now();
#endif
        unsigned int changed=!record_cipher.initialized;
        for (size_t i=0;i<sizeof(request->key);++i) changed|=request->key[i]^record_cipher.key[i];
        for (size_t i=0;i<sizeof(request->iv);++i) changed|=request->iv[i]^record_cipher.iv[i];
        br_sslrec_gcm_context *context=&record_cipher.context;
        if (changed) {
            br_sslrec_out_gcm_vtable.init(&context->vtable.out,&br_aes_ct_ctr_vtable,
                                         request->key,sizeof(request->key),br_ghash_ctmul,request->iv);
            __builtin_memcpy(record_cipher.key,request->key,sizeof(record_cipher.key));
            __builtin_memcpy(record_cipher.iv,request->iv,sizeof(record_cipher.iv));
            record_cipher.initialized=1;
        }
        context->seq=((uint64_t)request->sequence_hi<<32)|request->sequence_lo;
        br_sslrec_out_gcm_vtable.inner.encrypt((const br_sslrec_out_class **)&context->vtable.out,
            (int)request->type,request->version,mailbox->data+MTA_TLS_HEADROOM,&bytes);
#ifndef Z72_MTA_TLS_SLAVE
        crypto_ms+=now()-started;
#endif
        RECORD_CLEAN(mailbox->data,span);
    }
#ifdef Z72_MTA_TLS_SLAVE
    /* The master cannot reuse the request line before this acknowledgement. */
    volatile struct mta_tls_record_request *owned=&mailbox->request;
    for (size_t i=0;i<sizeof(owned->key);++i) owned->key[i]=0;
    for (size_t i=0;i<sizeof(owned->iv);++i) owned->iv[i]=0;
    mta_tls_clear_records();
    RECORD_CLEAN(&mailbox->request,64);
#endif
    mta_tls_reply(mailbox,generation,(unsigned int)bytes,integrity);
    return 1;
}

/* Inline fixed-size BearSSL copies, keeping variable sizes on the native path. */
#define memcpy __builtin_memcpy
#include "ssl/ssl_rec_gcm.c"
#include "symcipher/aes_ct.c"
#include "symcipher/aes_ct_enc.c"
#include "symcipher/aes_ct_ctr.c"
#include "hash/ghash_ctmul.c"
#undef memcpy
#pragma GCC visibility pop
