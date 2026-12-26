/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_RECORD_H
#define Z72_ANDROID_MTA_SEND_RECORD_H

enum { MTA_TLS_SINGLE_SLOTS=2, MTA_TLS_SLOTS=3, MTA_TLS_KEY_BYTES=16, MTA_TLS_IV_BYTES=4, MTA_TLS_RECORD_BYTES=16384,
       MTA_TLS_HEADROOM=16, MTA_TLS_HEADER_BYTES=13, MTA_TLS_TAG_BYTES=16 };
enum { MTA_INTEGRITY_OK, MTA_INTEGRITY_JPEG_SLOT, MTA_INTEGRITY_MAIN, MTA_INTEGRITY_SLAVE };

struct mta_tls_record_request {
    unsigned int generation, type, version, bytes, sequence_lo, sequence_hi;
    unsigned char key[MTA_TLS_KEY_BYTES], iv[MTA_TLS_IV_BYTES];
    unsigned int use_slave,check_crc,crc,source_alias;
};

/* Request is written by the wireless core. The main core owns the reply.
 * The payload changes owners at publication and completion of a record. */
struct mta_tls_mailbox {
    _Alignas(64) struct mta_tls_record_request request;
    _Alignas(64) struct { unsigned int generation, bytes, integrity; } reply;
    _Alignas(64) unsigned char data[MTA_TLS_HEADROOM+MTA_TLS_RECORD_BYTES+MTA_TLS_TAG_BYTES];
};

int mta_tls_process_record(struct mta_tls_mailbox *mailbox,unsigned int *last);
void mta_tls_reply(struct mta_tls_mailbox *mailbox,unsigned int generation,unsigned int bytes,unsigned int integrity);
unsigned int mta_tls_crypto_ms(void);
void mta_tls_clear_records(void);

#endif
