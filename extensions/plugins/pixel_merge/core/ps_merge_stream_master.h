/* SPDX-License-Identifier: MIT */
/* Included by the master part of ps_merge_peer.h. The existing merge task
 * services I/O for both engines and is the only DNG stream writer. */
static void *mg_stream_address(const struct merge_stream_peer *peer,uint32_t address,uint32_t bytes)
{
    if ((address&31u) || bytes>peer->bytes || address-peer->local>peer->bytes-bytes) return 0;
    /* ps_field's X array follows its 32-byte private header. */
    uint32_t offset=address&63u;
    unsigned char *alias=z72_slave_peer_alias(address-offset,bytes+offset);
    return alias ? alias+offset : 0;
}

int merge_stream_available(void) { return mg_peer_find()!=0; }

int merge_stream_open(struct merge_stream_peer *peer,uint32_t arena_bytes,const ps_job *job,
                      uint32_t packed_frames,const struct merge_lossless *initial)
{
    if (arena_bytes>MG_STREAM_MAX_ARENA || !arena_bytes) return 0;
    peer->control=mg_peer_find();
    if (!peer->control) return 0;
    peer->control->argument=arena_bytes;
    mg_peer_send(peer->control,MG_STREAM_OPEN);
    if (mg_peer_wait_command(peer->control,&job->hal,0)) {
        peer->local=peer->control->reply.buffer;
        peer->bytes=sizeof(struct mg_stream_buffer)+arena_bytes;
        peer->buffer=mg_stream_address(peer,peer->local,peer->bytes);
    }
    if (!peer->buffer) {
        if (peer->control->reply.command==mg_peer_command && !peer->control->reply.buffer)
            peer->control=0;
        else merge_stream_close(peer);
        return 0;
    }
    struct mg_stream_buffer *buffer=peer->buffer;
    ps_zero((void *)buffer,offsetof(struct mg_stream_buffer,packed));
    buffer->params=*job->params;
    ps_copy(buffer->info,job->info,job->frames*sizeof(*job->info));
    ps_copy(buffer->init_dx,job->init_dx_q8,sizeof(buffer->init_dx));
    ps_copy(buffer->init_dy,job->init_dy_q8,sizeof(buffer->init_dy));
    ps_copy(buffer->initial,initial,job->frames*sizeof(*initial));
    buffer->frames=job->frames;
    buffer->align_mask=~job->align_mask;
    buffer->packed_frames=packed_frames;
    buffer->arena_bytes=arena_bytes;
    buffer->out_width=job->out_width;
    buffer->out_height=job->out_height;
    unsigned band=job->params->band_rows ? job->params->band_rows : MG_AUTO_BAND;
    peer->band_rows=band&~(2u*job->params->scale-1u);
    peer->sequence=0;
    z72_slave_peer_clean(buffer,offsetof(struct mg_stream_buffer,packed));
    MG_PEER_STORE(open,2);
    MG_PEER_STORE(pipeline,2);
    MG_PEER_STORE(band_rows,peer->band_rows);
    return 1;
}

void merge_stream_close(struct merge_stream_peer *peer)
{
    if (peer->control) {
        if (peer->buffer) {
            peer->buffer->response.abort=1;
            z72_slave_peer_clean(&peer->buffer->response,sizeof(peer->buffer->response));
        }
        mg_peer_send(peer->control,MG_PEER_CLOSE);
    }
    peer->control=0;
    peer->buffer=0;
}

void merge_stream_align(struct merge_stream_peer *peer)
{
    peer->last_activity=merge_tick();
    mg_peer_send(peer->control,MG_STREAM_ALIGN);
}

static int mg_stream_field(struct merge_stream_peer *peer,ps_field *local,ps_field *remote,int to_remote)
{
    size_t nodes=(size_t)local->nodes_x*local->nodes_y;
    if (!nodes || remote->nodes_x!=local->nodes_x || remote->nodes_y!=local->nodes_y) return 0;
    void *dx=mg_stream_address(peer,(uint32_t)remote->dx_q8,nodes*sizeof(*remote->dx_q8));
    void *dy=mg_stream_address(peer,(uint32_t)remote->dy_q8,nodes*sizeof(*remote->dy_q8));
    void *confidence=mg_stream_address(peer,(uint32_t)remote->confidence,nodes*sizeof(*remote->confidence));
    if (!dx || !dy || !confidence) return 0;
    if (to_remote) {
        /* dx follows the 32-byte origin header written by the slave. On
         * a 64-byte cache line, publishing dx could also publish a stale
         * origin. Import that line before the partial overwrite. The
         * other two arrays start at separate 64-byte arena boundaries. */
        z72_slave_peer_invalidate(dx,sizeof(*local->dx_q8));
        mg_peer_copy(dx,local->dx_q8,nodes*sizeof(*local->dx_q8));
        mg_peer_copy(dy,local->dy_q8,nodes*sizeof(*local->dy_q8));
        mg_peer_copy(confidence,local->confidence,nodes*sizeof(*local->confidence));
    } else {
        z72_slave_peer_invalidate(dx,nodes*sizeof(*local->dx_q8));
        z72_slave_peer_invalidate(dy,nodes*sizeof(*local->dy_q8));
        z72_slave_peer_invalidate(confidence,nodes*sizeof(*local->confidence));
        ps_copy(local->dx_q8,dx,nodes*sizeof(*local->dx_q8));
        ps_copy(local->dy_q8,dy,nodes*sizeof(*local->dy_q8));
        ps_copy(local->confidence,confidence,nodes*sizeof(*local->confidence));
    }
    ps_field *dst=to_remote ? remote : local;
    const ps_field *src=to_remote ? local : remote;
    ps_copy(dst->affine_q16,src->affine_q16,sizeof(dst->affine_q16));
    dst->spread_q8=src->spread_q8;
    dst->residual_q8=src->residual_q8;
    dst->valid=src->valid;
    return 1;
}

int merge_stream_join_alignment(struct merge_stream_peer *peer,ps_job *job)
{
    struct mg_stream_buffer *buffer=peer->buffer;
    ps_state *state=ps_job_state(job);
    unsigned aligned=0,remote_aligned=0;
    if (!state || (buffer->result!=PS_OK && buffer->result!=PS_ERR_ALIGN)) return 0;
    for (unsigned f=0;f<job->frames;++f) {
        if (f!=job->params->reference_frame) {
            int local=(job->align_mask>>f)&1u;
            if (!mg_stream_field(peer,&job->field[f],&buffer->field[f],local)) return 0;
            if (local) {
                buffer->stats[f]=job->align_stats[f];
                ps_copy(buffer->state.gain_q16[f],state->gain_q16[f],sizeof(state->gain_q16[f]));
            } else {
                job->align_stats[f]=buffer->stats[f];
                ps_copy(state->gain_q16[f],buffer->state.gain_q16[f],sizeof(state->gain_q16[f]));
                remote_aligned+=job->field[f].valid!=0;
            }
        }
        aligned+=job->field[f].valid!=0;
    }
    state->gain_mask|=buffer->state.gain_mask;
    buffer->state.gain_mask=state->gain_mask;
    job->frames_aligned=buffer->frames_aligned=aligned;
    z72_slave_peer_clean(buffer->field,offsetof(struct mg_stream_buffer,packed)-
                                       offsetof(struct mg_stream_buffer,field));
    MG_PEER_STORE(align_frames,remote_aligned);
    return 1;
}

void merge_stream_start(struct merge_stream_peer *peer)
{
    peer->last_activity=merge_tick();
    mg_peer_send(peer->control,MG_STREAM_MERGE);
}

int merge_stream_done(struct merge_stream_peer *peer)
{
    z72_slave_peer_invalidate(&peer->control->reply,sizeof(peer->control->reply));
    if (peer->control->reply.command==mg_peer_command) {
        if (!peer->control->reply.ok) return -1;
        z72_slave_peer_invalidate(peer->buffer->field,offsetof(struct mg_stream_buffer,packed)-
                                                     offsetof(struct mg_stream_buffer,field));
        return 1;
    }
    return merge_tick()-peer->last_activity<30000u ? 0 : -1;
}

int merge_stream_service(struct merge_stream_peer *peer,ps_job *job,
                         int (*write_rows)(void *,uint32_t,uint32_t,const uint16_t *),
                         int (*read_packed)(void *,unsigned,unsigned,unsigned,void *),
                         int (*read_bytes)(void *,unsigned,unsigned,void *,unsigned),
                         uint16_t *scratch,unsigned scratch_bytes,uint32_t *next_y)
{
    struct mg_stream_buffer *buffer=peer->buffer;
    z72_slave_peer_invalidate(&buffer->request,sizeof(buffer->request));
    uint32_t sequence=buffer->request.sequence;
    if (sequence==peer->sequence) return 0;
    if (sequence!=peer->sequence+1u) return -1;
    unsigned kind=buffer->request.kind,rows=buffer->request.rows;
    unsigned frame=buffer->request.frame;
    int32_t y=buffer->request.y;
    if (kind==MG_STREAM_BYTES) {
        if (frame>=job->frames || ((buffer->packed_frames>>frame)&1u) || y<0 ||
            !rows || rows>MERGE_READ_CHUNK || rows>scratch_bytes ||
            buffer->request.address!=peer->local+offsetof(struct mg_stream_buffer,packed) ||
            read_bytes(job->source.ctx,frame,(unsigned)y,scratch,rows)) return -1;
        merge_post_upload(buffer->packed,scratch,rows);
        goto acknowledge;
    }
    if (!rows || rows>256u) return -1;
    if (kind==MG_STREAM_PACKED) {
        if (frame>=job->frames || !((buffer->packed_frames>>frame)&1u) ||
            y<0 || (unsigned)y+rows>job->info[frame].raw_height ||
            rows>MG_STREAM_PACKED_ROWS || scratch_bytes<8u*NX_ROW_BYTES ||
            buffer->request.address!=peer->local+offsetof(struct mg_stream_buffer,packed)) return -1;
        _Static_assert((8u*NX_ROW_BYTES)%64u==0,"Packed chunk boundaries are cache-aligned");
        for (unsigned i=0;i<rows;i+=8u) {
            unsigned n=rows-i<8u ? rows-i : 8u;
            if (read_packed(job->source.ctx,frame,(unsigned)y+i,n,scratch)) return -1;
            merge_post_upload(buffer->packed+i*NX_ROW_BYTES,scratch,n*NX_ROW_BYTES);
        }
        goto acknowledge;
    }
    unsigned width;
    if (kind==MG_STREAM_READ && frame<job->frames) width=job->info[frame].raw_width;
    else if (kind==MG_STREAM_WRITE && y>=0 && (uint32_t)y<=job->out_height &&
             rows<=job->out_height-(uint32_t)y) {
        if ((uint32_t)y>*next_y) return 0;
        if ((uint32_t)y!=*next_y) return -1;
        width=3u*job->out_width;
    } else return -1;
    unsigned row_bytes=width*sizeof(uint16_t),bytes=row_bytes*rows;
    if (buffer->request.address<peer->local+sizeof(struct mg_stream_buffer)) return -1;
    unsigned char *remote=mg_stream_address(peer,buffer->request.address,bytes);
    if (!remote || scratch_bytes<row_bytes) return -1;
    unsigned limit=ps_udiv32(scratch_bytes,row_bytes);
    unsigned copy_us=0;
    for (unsigned i=0;i<rows;) {
        unsigned n=rows-i<limit ? rows-i : limit;
        unsigned chunk=n*row_bytes;
        uint32_t t;
        if (kind==MG_STREAM_READ) {
            if (job->source.read_rows(job->source.ctx,frame,y+(int32_t)i,n,scratch)) return -1;
            t=merge_tick();
            mg_peer_copy(remote+i*row_bytes,scratch,chunk);
            copy_us+=(merge_tick()-t)*1000u;
        } else {
            t=merge_tick();
            z72_slave_peer_invalidate(remote+i*row_bytes,chunk);
            __aeabi_memcpy4(scratch,remote+i*row_bytes,chunk);
            copy_us+=(merge_tick()-t)*1000u;
            if (write_rows(job->sink.ctx,(uint32_t)y+i,n,scratch)) return -1;
        }
        i+=n;
    }
    if (kind==MG_STREAM_WRITE) {
        if (ps_udiv32((uint32_t)y,peer->band_rows)*peer->band_rows==(uint32_t)y) MG_PEER_ADD(bands,1);
        MG_PEER_ADD(rows,rows);
        *next_y+=rows;
    }
    MG_PEER_ADD(copy_us,copy_us);
acknowledge:
    buffer->response.status=0;
    buffer->response.sequence=sequence;
    z72_slave_peer_clean(&buffer->response,sizeof(buffer->response));
    peer->sequence=sequence;
    peer->last_activity=merge_tick();
    return 0;
}
