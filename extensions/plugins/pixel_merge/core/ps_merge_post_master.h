/* SPDX-License-Identifier: MIT */
#include "../post_window.h"

static int mg_post_read(struct merge_post_peer *peer)
{
    struct merge_post_buffer *buffer=peer->buffer;
    if (!buffer) return 1;
    z72_slave_peer_invalidate(&buffer->read,sizeof(buffer->read));
    unsigned seq=buffer->read.sequence;
    if (seq==peer->read_sequence) return 1;
    unsigned n=buffer->read.bytes;
    if (seq!=peer->read_sequence+1u || !peer->read || !n || n>MERGE_READ_CHUNK) return 0;
    int ok=peer->read(buffer->read.frame,buffer->read.offset,peer->read_scratch,n);
    if (ok) mg_peer_copy(buffer->compressed,peer->read_scratch,n);
    buffer->read_ack.ok=ok;
    buffer->read_ack.sequence=seq;
    z72_slave_peer_clean(&buffer->read_ack,sizeof(buffer->read_ack));
    peer->read_sequence=seq;
    return ok;
}

int merge_post_service(struct merge_post_peer *peer)
{
    return !peer->action || mg_post_read(peer);
}

int merge_post_wait(struct merge_post_peer *peer)
{
    if (!peer->action) return 1;
    uint32_t start=merge_tick();
    do {
        if (!mg_post_read(peer)) return 0;
        z72_slave_peer_invalidate(&peer->control->reply,sizeof(peer->control->reply));
        if (peer->control->reply.command==mg_peer_command) {
            if (!peer->control->reply.ok) return 0;
            if (peer->buffer) {
                z72_slave_peer_invalidate(&peer->buffer->reply,sizeof(peer->buffer->reply));
                if (peer->action==MERGE_POST_PROBE) MG_PEER_ADD(probe_bands,1);
                if (peer->action==MERGE_POST_BAND || peer->action==MERGE_POST_INPUT) {
                    if (peer->action==MERGE_POST_INPUT) {
                        const struct merge_post_batch *batch=&peer->buffer->batch[peer->buffer->request.bank];
                        z72_slave_peer_invalidate(batch,offsetof(struct merge_post_batch,frame));
                        if (!peer->accept(batch,peer->buffer->request.count)) return 0;
                        MG_PEER_ADD(accum_rows,peer->buffer->reply.rows);
                    }
                    if (peer->buffer->reply.rows) MG_PEER_ADD(bands,1);
                    MG_PEER_ADD(rows,peer->buffer->reply.rows);
                    MG_PEER_ADD(helper_steps,peer->buffer->reply.helped);
                    MG_PEER_ADD(post_rows,peer->buffer->reply.rows);
                    MG_PEER_ADD(post_us,peer->control->reply.elapsed_us);
                }
            }
            MG_PEER_ADD(wait_us,(merge_tick()-start)*1000u);
            peer->action=0;
            return 1;
        }
        if (peer->cancelled()) return 0;
        merge_sleep(1);
    } while (merge_tick()-start<3000u);
    return 0;
}

int merge_post_close(struct merge_post_peer *peer)
{
    int linked=peer->inbox_address[0]!=0,quiet=1;
    if (peer->buffer) {
        peer->buffer->read_ack.abort=1;
        z72_slave_peer_clean(&peer->buffer->read_ack,sizeof(peer->buffer->read_ack));
    }
    if (peer->control) {
        mg_peer_send(peer->control,MG_PEER_CLOSE);
        /* The slave handles one command at a time: once it answers this one, no earlier
         * request can still be writing into this processor's memory. */
        if (linked) {
            uint32_t start=merge_tick();
            do {
                z72_slave_peer_invalidate(&peer->control->reply,sizeof(peer->control->reply));
                quiet=peer->control->reply.command==mg_peer_command;
                if (!quiet) merge_sleep(1);
            } while (!quiet && merge_tick()-start<5000u);
        }
    }
    peer->control=0;
    peer->buffer=0;
    peer->action=0;
    peer->inbox_address[0]=peer->inbox_address[1]=0;
    peer->inbox_bytes=0;
    return quiet;
}

static uint32_t mg_post_nonce;

static uint32_t mg_post_next_nonce(void)
{
    mg_post_nonce+=2u;
    return mg_post_nonce|1u;
}

int merge_post_link(struct merge_post_peer *peer,unsigned char *inbox,unsigned bytes)
{
    const unsigned stride=bytes+MERGE_POST_TAIL_BYTES;
    uint32_t address=bytes&63u ? 0 : merge_window_address(inbox,2u*stride);
    if (!address) return 1;
    for (unsigned i=0;i<2;++i) {
        unsigned char *data=inbox+i*stride;
        volatile struct merge_post_tail *tail=(void *)(data+bytes);
        uint32_t nonce=mg_post_next_nonce();
        *(volatile uint32_t *)data=nonce;
        tail->nonce=~nonce;
        tail->bytes=bytes;
        tail->check=0;
        /* No dirty line of the buffer may be written back over the slave's data later. */
        z72_slave_peer_clean(data,stride);
        z72_slave_peer_invalidate(data,stride);
        peer->inbox[i]=data;
        peer->inbox_address[i]=address+i*stride;
        peer->buffer->request.inbox=address+i*stride;
        peer->buffer->request.nonce=nonce;
        merge_post_submit(peer,MERGE_POST_LINK,0);
        if (!merge_post_wait(peer)) return 0;
        z72_slave_peer_invalidate(tail,MERGE_POST_TAIL_BYTES);
        if (!peer->buffer->reply.pushed || tail->nonce!=nonce || tail->bytes ||
            tail->check!=(nonce^MERGE_POST_CHECK)) return 1;
    }
    peer->inbox_bytes=bytes;
    peer->inbox_next=0;
    return 1;
}

const unsigned char *merge_post_received(struct merge_post_peer *peer,unsigned bytes)
{
    if (!peer->inbox_bytes || !peer->buffer->reply.pushed || !bytes || bytes>peer->inbox_bytes) return 0;
    const unsigned char *data=peer->inbox[peer->inbox_next^1u];
    const volatile struct merge_post_tail *tail=(const void *)(data+peer->inbox_bytes);
    z72_slave_peer_invalidate(tail,MERGE_POST_TAIL_BYTES);
    uint32_t nonce=peer->buffer->request.nonce;
    if (tail->nonce!=nonce || tail->bytes!=bytes || tail->check!=(nonce^bytes^MERGE_POST_CHECK)) return 0;
    z72_slave_peer_invalidate(data,bytes);
    return data;
}

int merge_post_open(struct merge_post_peer *peer,const struct merge_post_config *config,int (*cancelled)(void))
{
    peer->control=mg_peer_find();
    if (!peer->control) return 0;
    unsigned bytes=merge_post_size(config);
    peer->cancelled=cancelled;
    peer->control->argument=bytes;
    peer->action=MG_POST_OPEN;
    mg_peer_send(peer->control,MG_POST_OPEN);
    if (merge_post_wait(peer))
        peer->buffer=z72_slave_peer_alias(peer->control->reply.buffer,bytes);
    if (!peer->buffer) {
        merge_post_close(peer);
        return 0;
    }
    mg_peer_copy(&peer->buffer->config,config,sizeof(*config));
    ps_zero((void *)&peer->buffer->read,sizeof(peer->buffer->read));
    ps_zero((void *)&peer->buffer->read_ack,sizeof(peer->buffer->read_ack));
    z72_slave_peer_clean(&peer->buffer->read,sizeof(peer->buffer->read));
    z72_slave_peer_clean(&peer->buffer->read_ack,sizeof(peer->buffer->read_ack));
    MG_PEER_STORE(open,2);
    MG_PEER_STORE(pipeline,1);
    MG_PEER_STORE(band_rows,MERGE_ROWS*config->scale);
    return 1;
}

void merge_post_publish(const struct merge_post_batch *batch)
{
    z72_slave_peer_clean(batch,offsetof(struct merge_post_batch,frame));
}

/* The caller has already published the batch of a MERGE_POST_INPUT. */
void merge_post_submit(struct merge_post_peer *peer,unsigned action,unsigned rows)
{
    peer->buffer->request.action=action;
    peer->buffer->request.rows=rows;
    if (peer->inbox_bytes) {
        /* Alternate the inboxes: the caller may still be writing the last one to the card. */
        peer->buffer->request.inbox=peer->inbox_address[peer->inbox_next];
        peer->buffer->request.nonce=mg_post_next_nonce();
        peer->inbox_next^=1u;
    } else if (action!=MERGE_POST_LINK) peer->buffer->request.inbox=0;
    peer->action=action;
    z72_slave_peer_clean(&peer->buffer->request,sizeof(peer->buffer->request));
    mg_peer_send(peer->control,MG_POST_WORK);
}

void merge_post_upload(void *to,const void *from,unsigned bytes)
{
    uint32_t start=merge_tick();
    mg_peer_copy(to,from,bytes);
    MG_PEER_ADD(copy_us,(merge_tick()-start)*1000u);
}

void merge_post_download(void *to,const void *from,unsigned bytes)
{
    uint32_t start=merge_tick();
    z72_slave_peer_invalidate(from,bytes);
    __aeabi_memcpy4(to,from,bytes);
    MG_PEER_ADD(copy_us,(merge_tick()-start)*1000u);
}
