/* SPDX-License-Identifier: MIT */
#ifndef Z72_MERGE_POST_PEER_H
#define Z72_MERGE_POST_PEER_H

#include <stdint.h>
#include "legacy_accumulate.h"
#include "lossless_state.h"

enum { MERGE_POST_INIT=1, MERGE_POST_PROBE, MERGE_POST_BAND, MERGE_POST_FINISH,
       MERGE_POST_INPUT, MERGE_POST_LINK, MERGE_POST_MAX_BYTES=16u<<20,
       MERGE_POST_INPUTS=4, MERGE_POST_STREAMS=2, MERGE_POST_RAW_BYTES=MERGE_ROWS*NX_RAW_WIDTH*2u };

struct merge_post_batch {
    _Alignas(64) struct merge_alignment alignment[MERGE_POST_INPUTS];
    unsigned packed[MERGE_POST_INPUTS];
    unsigned index[MERGE_POST_INPUTS],row[MERGE_POST_INPUTS];
    struct merge_lossless state[MERGE_POST_INPUTS];
    _Alignas(64) unsigned char frame[MERGE_POST_INPUTS][MERGE_POST_RAW_BYTES];
};

struct merge_post_config {
    unsigned scale,format,repeated,margin,correct;
    int center_x,center_y;
    unsigned black[3],gain[3];
    unsigned band_bytes,lookup_bytes,ring_bytes,format_bytes,encoded_bytes;
};

struct merge_post_buffer {
    _Alignas(64) struct merge_post_config config;
    _Alignas(64) struct {
        unsigned action,rows,reset,bank,count,last;
        int x,y;
        uint32_t inbox,nonce;  /* master address for the result, or 0; see merge_post_tail */
    } request;
    _Alignas(64) struct {
        unsigned bytes,rows,preview_rows,pushed,helped;
    } reply;
    _Alignas(64) volatile struct {
        uint32_t sequence,frame,offset,bytes;
    } read;
    _Alignas(64) volatile struct {
        uint32_t sequence,abort,ok;
    } read_ack;
    _Alignas(64) unsigned char compressed[MERGE_READ_CHUNK];
    _Alignas(64) int reference[512];
    _Alignas(64) unsigned char places[1152];
    _Alignas(64) struct merge_post_batch batch[2];
    _Alignas(64) uint16_t decoded[MERGE_ROWS*NX_RAW_WIDTH];
    _Alignas(64) unsigned char data[];
};

/* Last cache line of an inbox. The slave writes it after the data and reads it back, so that
 * the reply is not sent before the data is in the master's memory. */
struct merge_post_tail { uint32_t nonce,bytes,check; };
enum { MERGE_POST_TAIL_BYTES=64, MERGE_POST_CHECK=0x504f5354u };

static inline unsigned merge_post_size(const struct merge_post_config *c)
{
    return sizeof(struct merge_post_buffer)+c->band_bytes+c->lookup_bytes+
           c->ring_bytes+c->format_bytes+c->encoded_bytes;
}

static inline unsigned char *merge_post_lookup(struct merge_post_buffer *buffer)
{
    return buffer->data+buffer->config.band_bytes;
}

static inline unsigned char *merge_post_format(struct merge_post_buffer *buffer)
{
    return merge_post_lookup(buffer)+buffer->config.lookup_bytes+buffer->config.ring_bytes;
}

static inline unsigned char *merge_post_encoded(struct merge_post_buffer *buffer)
{
    return merge_post_format(buffer)+buffer->config.format_bytes;
}

#ifdef Z72_SUBJECT_AF_SLAVE
unsigned merge_post_slave_work(struct merge_post_buffer *buffer,unsigned bytes);
/* Local calls in the slave image. All pointers stay on this processor. */
int merge_post_has_helper(void);
void merge_post_parallel_rows(void (*run)(void *,unsigned,unsigned),void *ctx,unsigned frame);
#else
struct mg_peer_control;
struct merge_post_peer {
    struct mg_peer_control *control;
    struct merge_post_buffer *buffer;
    int (*cancelled)(void);
    unsigned action;
    unsigned read_sequence;
    void *read_scratch;
    int (*read)(unsigned,unsigned,void *,unsigned);
    int (*accept)(const struct merge_post_batch *,unsigned);
    unsigned char *inbox[2];
    void *inbox_owner;
    uint32_t inbox_address[2];
    unsigned inbox_bytes,inbox_next,bank;
};

int merge_post_open(struct merge_post_peer *peer,const struct merge_post_config *config,int (*cancelled)(void));
/* Returns 0 if the slave may still be writing to an inbox, which then must not be freed. */
int merge_post_close(struct merge_post_peer *peer);
/* Offer the slave two receive buffers of `bytes` plus a tail line each. Returns 0 only when the
 * peer stopped answering. Without a usable window inbox_bytes stays 0 and results are read. */
int merge_post_link(struct merge_post_peer *peer,unsigned char *inbox,unsigned bytes);
/* The result of the last request, already in this processor's memory, or 0 to read it. */
const unsigned char *merge_post_received(struct merge_post_peer *peer,unsigned bytes);
void merge_post_publish(const struct merge_post_batch *batch);
void merge_post_submit(struct merge_post_peer *peer,unsigned action,unsigned rows);
int merge_post_wait(struct merge_post_peer *peer);
/* Answer a pending file read of the slave. Call it during long work between submit and wait. */
int merge_post_service(struct merge_post_peer *peer);
void merge_post_upload(void *to,const void *from,unsigned bytes);
void merge_post_download(void *to,const void *from,unsigned bytes);
#endif
#endif
