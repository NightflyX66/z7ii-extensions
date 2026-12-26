/* SPDX-License-Identifier: MIT */
/* One slave-owned arena, with a request line and a response line. Card I/O
 * stays in the master merge worker. Neither side dereferences master DDR
 * from the slave, and abandoning a command cannot free live slave data. */
#include "../lossless_state.h"

enum { MG_STREAM_READ=1, MG_STREAM_WRITE, MG_STREAM_PACKED, MG_STREAM_BYTES,
       MG_STREAM_PACKED_ROWS=32, MG_STREAM_MAX_ARENA=48u<<20 };

struct mg_stream_buffer {
    _Alignas(64) volatile struct {
        uint32_t sequence,kind,address,frame,rows;
        int32_t y;
    } request;
    _Alignas(64) volatile struct {
        uint32_t sequence,abort;
        int32_t status;
    } response;
    _Alignas(64) ps_params params;
    ps_frame_info info[PS_MAX_FRAMES];
    int32_t init_dx[PS_MAX_FRAMES],init_dy[PS_MAX_FRAMES];
    struct merge_lossless initial[PS_MAX_FRAMES];
    uint32_t frames,align_mask,packed_frames,arena_bytes,out_width,out_height;
    _Alignas(64) ps_field field[PS_MAX_FRAMES];
    ps_align_stats stats[PS_MAX_FRAMES];
    ps_state state;
    unsigned result,arena_used,frames_aligned;
    _Alignas(64) unsigned char packed[(MG_STREAM_PACKED_ROWS*NX_ROW_BYTES+63u)&~63u];
    _Alignas(64) struct merge_lossless decoder[PS_MAX_FRAMES];
    struct merge_lossless checkpoint[PS_MAX_FRAMES][MERGE_CHECKPOINTS];
    unsigned short recorded[PS_MAX_FRAMES];
    struct merge_codes codes;
    _Alignas(64) unsigned char arena[];
};

#ifdef Z72_SUBJECT_AF_SLAVE
#include "../lossless.h"

static void mg_peer_sleep(unsigned ticks);

static int mg_stream_cancelled(void *ctx)
{
    struct mg_stream_buffer *buffer=ctx;
    z72_slave_peer_invalidate(&buffer->response,sizeof(buffer->response));
    return buffer->response.abort!=0;
}

static void mg_stream_yield(void *ctx)
{
    (void)ctx;
    mg_peer_sleep(1);
}

static int mg_stream_request(struct mg_stream_buffer *buffer,unsigned kind,unsigned frame,
                             int32_t y,unsigned rows,const uint16_t *data)
{
    if (mg_stream_cancelled(buffer)) return -1;
    uint32_t sequence=buffer->request.sequence+1u;
    buffer->request.kind=kind;
    buffer->request.address=(uint32_t)data;
    buffer->request.frame=frame;
    buffer->request.y=y;
    buffer->request.rows=rows;
    buffer->request.sequence=sequence;
    unsigned row_bytes=kind==MG_STREAM_PACKED ? NX_ROW_BYTES :
                       (kind==MG_STREAM_READ ? buffer->info[frame].raw_width : 3u*buffer->out_width)*2u;
    size_t bytes=kind==MG_STREAM_BYTES ? rows : (size_t)row_bytes*rows;
    if (kind==MG_STREAM_WRITE) z72_slave_peer_clean(data,bytes);
    z72_slave_peer_clean(&buffer->request,sizeof(buffer->request));
    for (unsigned poll=0;poll<30000;++poll) {
        if (mg_stream_cancelled(buffer)) return -1;
        if (buffer->response.sequence==sequence) {
            if (kind!=MG_STREAM_WRITE && !buffer->response.status)
                z72_slave_peer_invalidate(data,bytes);
            return buffer->response.status;
        }
        mg_peer_sleep(1);
    }
    return -1;
}

struct mg_stream_file { struct mg_stream_buffer *buffer; unsigned frame; };

static int mg_stream_bytes(void *opaque,unsigned offset,void *dst,unsigned bytes)
{
    struct mg_stream_file *file=opaque;
    return !mg_stream_request(file->buffer,MG_STREAM_BYTES,file->frame,(int32_t)offset,bytes,dst);
}

static int mg_stream_read(void *ctx,unsigned frame,int y,unsigned rows,uint16_t *pixels)
{
    struct mg_stream_buffer *buffer=ctx;
    if (((buffer->packed_frames>>frame)&1u) && y>=0 &&
        (unsigned)y+rows<=buffer->info[frame].raw_height) {
        while (rows) {
            unsigned n=rows<MG_STREAM_PACKED_ROWS ? rows : MG_STREAM_PACKED_ROWS;
            if (mg_stream_request(buffer,MG_STREAM_PACKED,frame,y,n,(const void *)buffer->packed)) return -1;
            nx_unpack_packed_rows(pixels,buffer->packed,n);
            pixels+=n*NX_RAW_WIDTH;
            y+=(int)n;
            rows-=n;
        }
        return 0;
    }
    if (!((buffer->packed_frames>>frame)&1u) && y>=0 &&
        (unsigned)y+rows<=buffer->info[frame].raw_height) {
        struct merge_reader reader={buffer->packed,0,0};
        struct mg_stream_file file={buffer,frame};
        struct merge_byte_source source={&file,mg_stream_bytes};
        return merge_decode_at(&reader,&buffer->decoder[frame],buffer->checkpoint[frame],
                               &buffer->recorded[frame],&buffer->codes,pixels,(unsigned)y,rows,source) ? -1 : 0;
    }
    return mg_stream_request(buffer,MG_STREAM_READ,frame,y,rows,pixels);
}

static int mg_stream_write(void *ctx,uint32_t y,uint32_t rows,const uint16_t *pixels)
{
    return mg_stream_request(ctx,MG_STREAM_WRITE,0,(int32_t)y,rows,pixels);
}

static unsigned mg_stream_work(struct mg_stream_buffer *buffer,unsigned op)
{
    z72_slave_peer_invalidate(&buffer->params,offsetof(struct mg_stream_buffer,packed)-
                                            offsetof(struct mg_stream_buffer,params));
    if (buffer->frames<2 || buffer->frames>PS_MAX_FRAMES ||
        !buffer->arena_bytes || buffer->arena_bytes>MG_STREAM_MAX_ARENA ||
        buffer->arena_used>buffer->arena_bytes) return 0;
    ps_arena arena;
    ps_arena_init(&arena,buffer->arena,buffer->arena_bytes);
    ps_job job={0};
    job.params=&buffer->params;
    job.frames=buffer->frames;
    job.info=buffer->info;
    job.source=(ps_source){buffer,mg_stream_read};
    job.sink=(ps_sink){buffer,mg_stream_write,0};
    job.hal=(ps_hal){buffer,0,mg_stream_cancelled,0,mg_stream_yield};
    job.arena=&arena;
    unsigned result;
    if (op==MG_STREAM_ALIGN) {
        merge_huffman(&buffer->codes);
        for (unsigned f=0;f<buffer->frames;++f) {
            buffer->decoder[f]=buffer->initial[f];
            buffer->checkpoint[f][0]=buffer->initial[f];
            buffer->recorded[f]=1;
        }
        job.align_mask=buffer->align_mask;
        ps_copy(job.init_dx_q8,buffer->init_dx,sizeof(job.init_dx_q8));
        ps_copy(job.init_dy_q8,buffer->init_dy,sizeof(job.init_dy_q8));
        result=ps_job_prepare(&job);
        if (!result) result=ps_align(&job);
        if (result==PS_OK || result==PS_ERR_ALIGN) {
            buffer->arena_used=arena.used;
            ps_copy(buffer->field,job.field,sizeof(buffer->field));
            ps_copy(buffer->stats,job.align_stats,sizeof(buffer->stats));
            buffer->state=*ps_job_state(&job);
            z72_slave_peer_clean(buffer->arena,arena.used);
        }
    } else {
        if (!buffer->arena_used) return 0;
        z72_slave_peer_invalidate(buffer->arena,buffer->arena_used);
        arena.used=buffer->arena_used;
        arena.peak=arena.used;
        job.out_width=buffer->out_width;
        job.out_height=buffer->out_height;
        job.band_first=1;
        job.band_step=2;
        job.reuse_rows=1;
        job.frames_aligned=buffer->frames_aligned;
        job.state=&buffer->state;
        ps_copy(job.field,buffer->field,sizeof(job.field));
        result=ps_merge(&job);
    }
    buffer->result=result;
    z72_slave_peer_clean(buffer->field,offsetof(struct mg_stream_buffer,packed)-
                                       offsetof(struct mg_stream_buffer,field));
    return 1;
}
#endif
