/* SPDX-License-Identifier: MIT */
#include "send_tls.h"
#include "send_check.h"
#include <string.h>

struct mta_tls_pipeline {
    volatile struct mta_tls_mailbox *mailboxes;
    br_ssl_engine_context *engine;
    const volatile u32 *parallel;
    void *socket;
    int (*read)(void *,unsigned char *,size_t);
    int (*write)(void *,const unsigned char *,size_t);
    unsigned char *original_buffer;
    const unsigned char *pending;
    size_t record_bytes,pending_bytes;
    u32 next_slot,pair_tail_slot,failed,photo_bytes;
};
static struct mta_tls_pipeline pipeline;
enum { PARALLEL_NO_CHUNK, PARALLEL_NO_PEER, PARALLEL_ENGINE, PARALLEL_ACTIVE, PARALLEL_TIMEOUT };
static u32 main_records,pipelined_records,reply_wait_ms,parallel_pairs,parallel_state;
static u32 integrity_error,integrity_offset;
static const br_sslrec_out_gcm_class main_gcm;

static int drain_download(void)
{
    while (!pipeline.failed && pipeline.pending_bytes) {
        const int n=pipeline.write(pipeline.socket,pipeline.pending,pipeline.pending_bytes);
        if (n<=0 || (size_t)n>pipeline.pending_bytes) {
            pipeline.failed=1;
            break;
        }
        pipeline.pending+=n;
        pipeline.pending_bytes-=(size_t)n;
    }
    if (!pipeline.failed && pipeline.pair_tail_slot) {
        ++parallel_pairs;
        pipeline.pair_tail_slot=0;
    }
    return !pipeline.failed;
}

static int download_read(void *socket,unsigned char *buffer,size_t bytes)
{
    return drain_download() ? pipeline.read(socket,buffer,bytes) : -1;
}

static int download_write(void *socket,const unsigned char *buffer,size_t bytes)
{
    if (!drain_download()) return -1;
    if (!pipeline.original_buffer) return pipeline.write(socket,buffer,bytes);
    if (buffer!=pipeline.engine->obuf || bytes!=pipeline.record_bytes) return -1;
    /* The I/O layer acknowledges the complete record after this callback. */
    pipeline.engine->obuf=pipeline.original_buffer;
    pipeline.original_buffer=0;
    pipeline.pending=buffer;
    pipeline.pending_bytes=bytes;
    return (int)bytes;
}

int mta_sender_tls_finish_download(int complete)
{
    const int sent=complete && !pipeline.original_buffer && drain_download();
    if (pipeline.original_buffer) pipeline.engine->obuf=pipeline.original_buffer;
    pipeline=(struct mta_tls_pipeline){0};
    return sent;
}

static void main_gcm_init(const br_sslrec_out_gcm_class **ctx,const br_block_ctr_class *cipher,
                          const void *key,size_t key_bytes,br_ghash ghash,const void *iv)
{
    br_sslrec_out_gcm_vtable.init(ctx,cipher,key,key_bytes,ghash,iv);
    if (!pipeline.mailboxes || key_bytes!=MTA_TLS_KEY_BYTES) return;
    for (u32 i=0;i<MTA_TLS_SLOTS;++i) {
        memcpy((void *)pipeline.mailboxes[i].request.key,key,key_bytes);
        memcpy((void *)pipeline.mailboxes[i].request.iv,iv,MTA_TLS_IV_BYTES);
    }
    *ctx=&main_gcm;
}

static void main_gcm_max_plaintext(const br_sslrec_out_class *const *ctx,size_t *start,size_t *end)
{
    br_sslrec_out_gcm_vtable.inner.max_plaintext(ctx,start,end);
}

static u32 submit_record(volatile struct mta_tls_mailbox *mailbox,uint64_t sequence,int type,
                         unsigned version,const void *data,u32 bytes,u32 use_slave,const u32 *check)
{
    void (*copy)(void *,const void *,size_t)=(void *)0xb10ce558u;
    u32 generation=mailbox->request.generation+1u;
    if (!generation) generation=1;
    copy((void *)(mailbox->data+MTA_TLS_HEADROOM),data,bytes);
    mailbox->request.type=(unsigned int)type;
    mailbox->request.version=version;
    mailbox->request.bytes=bytes;
    mailbox->request.sequence_lo=(u32)sequence;
    mailbox->request.sequence_hi=(u32)(sequence>>32);
    mailbox->request.use_slave=use_slave;
    mailbox->request.check_crc=check!=0;
    if (check) mailbox->request.crc=*check;
    /* This memory is uncached and unbuffered on the wireless core. */
    __asm__ volatile("" ::: "memory");
    mailbox->request.generation=generation;
    return generation;
}

static unsigned char *await_record(volatile struct mta_tls_mailbox *mailbox,u32 generation,u32 bytes)
{
    const volatile u32 *tick=(const volatile u32 *)0xb1201de0u;
    const u32 started=*tick;
    while (mailbox->reply.generation!=generation && *tick-started<1000u)
        ((void (*)(u32))0xb10a5f68u)(1);
    reply_wait_ms+=*tick-started;
    if (mailbox->reply.generation!=generation) return 0;
    if (mailbox->reply.integrity) integrity_error=mailbox->reply.integrity;
    if (integrity_error || mailbox->reply.bytes!=bytes) return 0;
    __asm__ volatile("" ::: "memory");
    return (unsigned char *)(mailbox->data+MTA_TLS_HEADROOM-MTA_TLS_HEADER_BYTES);
}

static unsigned char *main_gcm_encrypt(const br_sslrec_out_class **ctx,int type,unsigned version,
                                        void *data,size_t *bytes)
{
    br_sslrec_gcm_context *context=(br_sslrec_gcm_context *)ctx;
    /* The ordinary writer can reuse either of its slots. Release any tail first. */
    if (pipeline.pair_tail_slot) drain_download();
    /* Keep the TLS handshake on the wireless core. */
    if (type==23 && pipeline.mailboxes && !pipeline.failed && *bytes && *bytes<=MTA_TLS_RECORD_BYTES) {
        volatile struct mta_tls_mailbox *mailbox=&pipeline.mailboxes[pipeline.next_slot];
        pipeline.next_slot=(pipeline.next_slot+1u)%MTA_TLS_SINGLE_SLOTS;
        const unsigned int count=(unsigned int)*bytes;
        const unsigned int output=count+MTA_TLS_HEADER_BYTES+MTA_TLS_TAG_BYTES;
        const unsigned int generation=submit_record(mailbox,context->seq,type,version,data,count,0,0);
        if (pipeline.pending_bytes) {
            ++pipelined_records;
            /* The main E6 encrypts in the other slot during this TCP write. */
            drain_download();
        }
        unsigned char *encoded=await_record(mailbox,generation,output);
        if (encoded) {
            /* BearSSL derives the send-record offset from obuf after encrypt
             * returns. Lend it this slot until download_write acknowledges it. */
            pipeline.original_buffer=pipeline.engine->obuf;
            pipeline.engine->obuf=encoded;
            pipeline.record_bytes=output;
            ++context->seq;
            ++main_records;
            *bytes=output;
            return encoded;
        }
        /* A late reply cannot alter the TLS buffer. Use the original
         * sequence once through the native engine, then keep using it. */
        context->vtable.out=&br_sslrec_out_gcm_vtable;
    }
    return br_sslrec_out_gcm_vtable.inner.encrypt(ctx,type,version,data,bytes);
}

static const br_sslrec_out_gcm_class main_gcm={
    {sizeof(br_sslrec_gcm_context),main_gcm_max_plaintext,main_gcm_encrypt},main_gcm_init
};

static int write_checked_photo(br_sslio_context *io,const unsigned char *photo,size_t bytes,const u32 *checks,u32 start)
{
    for (size_t offset=0;offset<bytes;offset+=MTA_TLS_RECORD_BYTES) {
        const size_t left=bytes-offset;
        const size_t chunk=left<MTA_TLS_RECORD_BYTES ? left : MTA_TLS_RECORD_BYTES;
        if (mta_photo_crc(photo+offset,chunk)!=*checks++) {
            integrity_error=MTA_INTEGRITY_JPEG_SLOT;
            integrity_offset=start+offset;
            return 0;
        }
    }
    return !bytes || !br_sslio_write_all(io,photo,bytes);
}

int mta_sender_tls_write_photo(br_sslio_context *io,const void *data,size_t bytes,const u32 *checks)
{
    const unsigned char *photo=data;
    const u32 start=pipeline.photo_bytes;
    pipeline.photo_bytes+=bytes;
    br_ssl_engine_context *engine=io->engine;
    if (bytes<2u*MTA_TLS_RECORD_BYTES) return write_checked_photo(io,photo,bytes,checks,start);
    if (!pipeline.parallel || !*pipeline.parallel) {
        if (parallel_state==PARALLEL_NO_CHUNK) parallel_state=PARALLEL_NO_PEER;
        return write_checked_photo(io,photo,bytes,checks,start);
    }
    if (engine!=pipeline.engine || engine->out.vtable!=&main_gcm.inner ||
        engine->record_type_out!=23u || engine->version_out!=BR_TLS12 ||
        engine->max_frag_len<MTA_TLS_RECORD_BYTES) {
        if (parallel_state<PARALLEL_ENGINE) parallel_state=PARALLEL_ENGINE;
        return write_checked_photo(io,photo,bytes,checks,start);
    }

    /* Keep BearSSL's regular output buffer empty while sending bulk records. */
    if (br_sslio_flush(io) || (!pipeline.pair_tail_slot && !drain_download())) return 0;
    if (engine->out.vtable!=&main_gcm.inner) return write_checked_photo(io,photo,bytes,checks,start);
    br_sslrec_gcm_context *context=&engine->out.gcm;
    const u32 output=MTA_TLS_RECORD_BYTES+MTA_TLS_HEADER_BYTES+MTA_TLS_TAG_BYTES;
    while (bytes>=2u*MTA_TLS_RECORD_BYTES && *pipeline.parallel) {
        parallel_state=PARALLEL_ACTIVE;
        const u32 slave_slot=pipeline.pair_tail_slot==1u ? 2u : 1u;
        const u32 slave_generation=submit_record(&pipeline.mailboxes[slave_slot],context->seq+1u,23,BR_TLS12,
                                                photo+MTA_TLS_RECORD_BYTES,MTA_TLS_RECORD_BYTES,1,checks+1);
        const u32 main_generation=submit_record(&pipeline.mailboxes[0],context->seq,23,BR_TLS12,
                                               photo,MTA_TLS_RECORD_BYTES,0,checks);
        /* The previous tail owns the other slave slot until TCP accepts it. */
        if (pipeline.pair_tail_slot) {
            ++pipelined_records;
            if (!drain_download()) return 0;
        }
        const u32 slots[]={0,slave_slot};
        const u32 generations[]={main_generation,slave_generation};
        for (u32 i=0;i<MTA_TLS_SINGLE_SLOTS;++i) {
            unsigned char *encoded=await_record(&pipeline.mailboxes[slots[i]],generations[i],output);
            if (!encoded) {
                if (integrity_error) {
                    integrity_offset=start+(u32)(photo-(const unsigned char *)data);
                    return 0;
                }
                /* Unsent plaintext still belongs to the current JPEG slot. Stop
                 * reusing the mailboxes until the wireless worker exits. */
                context->vtable.out=&br_sslrec_out_gcm_vtable;
                parallel_state=PARALLEL_TIMEOUT;
                return write_checked_photo(io,photo,bytes,checks,start+(u32)(photo-(const unsigned char *)data));
            }
            pipeline.pending=encoded;
            pipeline.pending_bytes=output;
            if (i==0) {
                if (!drain_download()) return 0;
            } else pipeline.pair_tail_slot=slave_slot;
            ++context->seq;
            ++main_records;
            ++checks;
            photo+=MTA_TLS_RECORD_BYTES;
            bytes-=MTA_TLS_RECORD_BYTES;
        }
    }
    return write_checked_photo(io,photo,bytes,checks,start+(u32)(photo-(const unsigned char *)data));
}

u32 mta_tls_main_records(void) { return main_records; }
u32 mta_tls_pipelined_records(void) { return pipelined_records; }
u32 mta_tls_reply_wait_ms(void) { return reply_wait_ms; }
u32 mta_tls_parallel_pairs(void) { return parallel_pairs; }
u32 mta_tls_parallel_state(void) { return parallel_state; }
u32 mta_tls_integrity(u32 *offset) { *offset=integrity_offset; return integrity_error; }

static const unsigned char signature_algorithm[]={0x30,0x0a,0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x02};
static const unsigned char public_key_algorithm[]={
    0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
    0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07
};
static const unsigned char name[]={0x30,0x15,0x31,0x13,0x30,0x11,0x06,0x03,0x55,0x04,0x03,0x0c,0x0a,
                                  'N','i','k','o','n',' ','Z','7','I','I'};
/* The peer receives a one-session leaf certificate on the private group. */
static const unsigned char validity[]={0x30,0x1e,0x17,0x0d,'2','0','0','1','0','1','0','0','0','0','0','0','Z',
                                       0x17,0x0d,'4','9','1','2','3','1','2','3','5','9','5','9','Z'};

static unsigned char *put(unsigned char *out,const void *data,u32 bytes)
{
    memcpy(out,data,bytes);
    return out+bytes;
}

static unsigned char *tag(unsigned char *out,unsigned char kind,u32 content)
{
    *out++=kind;
    if (content>=256u) { *out++=0x82; *out++=(unsigned char)(content>>8); }
    else if (content>=128u) *out++=0x81;
    *out++=(unsigned char)content;
    return out;
}

int mta_sender_certificate(struct mta_sender_tls_identity *identity,const unsigned char entropy[MTA_ENTROPY_BYTES])
{
    enum { SERIAL_BYTES=16, PUBLIC_BYTES=65, MAX_SIGNATURE=72 };
    unsigned char public[PUBLIC_BYTES],serial[SERIAL_BYTES],digest[32],signature[MAX_SIGNATURE],encoded_tbs[256];
    br_hmac_drbg_context rng;
    const br_ec_impl *ec=&br_ec_p256_m31;
    mta_wipe(identity,sizeof(*identity));
    br_hmac_drbg_init(&rng,&br_sha256_vtable,entropy,MTA_ENTROPY_BYTES);
    const size_t n=br_ec_keygen(&rng.vtable,ec,&identity->key,identity->secret,BR_EC_secp256r1);
    br_hmac_drbg_generate(&rng,serial,sizeof(serial));
    mta_wipe(&rng,sizeof(rng));
    if (n!=sizeof(identity->secret) || br_ec_compute_pub(ec,0,public,&identity->key)!=sizeof(public)) {
        mta_wipe(identity,sizeof(*identity));
        return 0;
    }
    serial[0]=(unsigned char)((serial[0]&0x3fu)|0x40u);
    const u32 key_content=sizeof(public_key_algorithm)+3u+sizeof(public);
    const u32 tbs_content=2u+sizeof(serial)+sizeof(signature_algorithm)+2u*sizeof(name)+sizeof(validity)+2u+key_content;
    unsigned char *p=tag(encoded_tbs,0x30,tbs_content);
    p=put(tag(p,0x02,sizeof(serial)),serial,sizeof(serial));
    p=put(p,signature_algorithm,sizeof(signature_algorithm));
    p=put(p,name,sizeof(name));
    p=put(p,validity,sizeof(validity));
    p=put(p,name,sizeof(name));
    p=put(tag(p,0x30,key_content),public_key_algorithm,sizeof(public_key_algorithm));
    p=tag(p,0x03,1u+sizeof(public));
    *p++=0;
    p=put(p,public,sizeof(public));
    const u32 tbs_bytes=(u32)(p-encoded_tbs);
    br_sha256_context hash;
    br_sha256_init(&hash);
    br_sha256_update(&hash,encoded_tbs,tbs_bytes);
    br_sha256_out(&hash,digest);
    const size_t signature_bytes=br_ecdsa_i31_sign_asn1(ec,&br_sha256_vtable,digest,&identity->key,signature);
    if (!signature_bytes || signature_bytes>sizeof(signature)) {
        mta_wipe(identity,sizeof(*identity));
        return 0;
    }
    p=tag(identity->encoded,0x30,tbs_bytes+sizeof(signature_algorithm)+3u+(u32)signature_bytes);
    p=put(p,encoded_tbs,tbs_bytes);
    p=put(p,signature_algorithm,sizeof(signature_algorithm));
    p=tag(p,0x03,1u+(u32)signature_bytes);
    *p++=0;
    p=put(p,signature,(u32)signature_bytes);
    identity->certificate=(br_x509_certificate){identity->encoded,(size_t)(p-identity->encoded)};
    return 1;
}

int mta_sender_tls_accept(struct mta_sender_tls_channel *channel,const struct mta_sender_tls_identity *identity,
                          const unsigned char entropy[MTA_ENTROPY_BYTES],void *socket,
                          int (*read)(void *,unsigned char *,size_t),int (*write)(void *,const unsigned char *,size_t),
                          struct mta_tls_mailbox *mailboxes,const volatile u32 *parallel)
{
    if (!identity->certificate.data_len) return 0;
    br_ssl_server_init_minf2g(&channel->server,&identity->certificate,1,&identity->key);
    br_ssl_engine_context *engine=&channel->server.eng;
    main_records=pipelined_records=reply_wait_ms=parallel_pairs=parallel_state=0;
    integrity_error=integrity_offset=0;
    if (mailboxes) {
        pipeline=(struct mta_tls_pipeline){.mailboxes=mailboxes,.engine=engine,.parallel=parallel,
                                          .socket=socket,.read=read,.write=write};
        br_ssl_engine_set_gcm(engine,&br_sslrec_in_gcm_vtable,&main_gcm);
        read=download_read;
        write=download_write;
    }
    br_ssl_engine_set_ec(engine,&br_ec_p256_m31);
    br_ssl_engine_set_versions(engine,BR_TLS12,BR_TLS12);
    br_ssl_engine_add_flags(engine,BR_OPT_NO_RENEGOTIATION);
    /* Match the mailbox alignment for both the GCM plaintext and the encoded record. */
    const u32 offset=mailboxes ? MTA_TLS_BUFFER_OFFSET : 0;
    br_ssl_engine_set_buffer(engine,channel->buffer+offset,BR_SSL_BUFSIZE_MONO,0);
    br_ssl_engine_inject_entropy(engine,entropy,MTA_ENTROPY_BYTES);
    if (!br_ssl_server_reset(&channel->server)) return 0;
    br_sslio_init(&channel->io,engine,read,socket,write,socket);
    return !br_sslio_flush(&channel->io) && !(br_ssl_engine_current_state(engine)&BR_SSL_CLOSED);
}
