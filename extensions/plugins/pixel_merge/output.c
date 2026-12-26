/* SPDX-License-Identifier: MIT */
#include "pixel_merge.h"
#include "nef_file.h"
#include "card_read.h"
#include "pixel_grid.h"
#include "pixels.h"
#include "placement.h"
#include "peer.h"
#include "post_peer.h"
#include "lossless.h"
#ifdef Z72_PIXEL_MERGE_PEER
#include "diagnostics.h"
#endif

static _Alignas(64) unsigned char nx_scan[NX_SCAN_BYTES];

#include "metadata.h"
#include "lens_correction.h"

enum { MERGE_KEEP_OPEN=4, MERGE_POST_RETRY=MERGE_SERIES_ERROR+3 };
static const char *const merge_extensions[]={"TIF","NEFX","JPG","DNG","DNG","DNG"};
_Static_assert(sizeof(merge_extensions)/sizeof(*merge_extensions)==MERGE_FORMAT_END-MERGE_TIFF,
               "One extension per output format");
_Static_assert((unsigned)MERGE_INPUT_BYTES>=MERGE_READ_CHUNK,"Merge input fits a compressed read");

static struct merge_codes merge_codes;

/* Where the time of the last standard merge went, in ms. Written by the merge worker only. */
enum { MERGE_SHARE_NONE, MERGE_SHARE_HALF, MERGE_SHARE_ALL, MERGE_SHARE_END };
static struct {
    unsigned align,read,write,accumulate,upload,download,trial[MERGE_SHARE_END],share,cache_rows,received,wait;
    unsigned helper_rows,helper_wait;
    ps_trial cpu;
} merge_times;
#define MERGE_TIME(field,start) (merge_times.field+=merge_tick()-(start))

struct merge_source {
    char path[96];
    z72_u32 strip, size;
    struct merge_lossless compressed;
    unsigned packed, open;
    struct merge_offset position;
    unsigned position_valid;
    struct merge_alignment alignment;
    z72_u32 file[10];
    struct merge_reader reader;
};
struct merge_color {
    unsigned black[3], gain[3], wb[3], orientation;
    unsigned black4[4];  /* RGGB MakerNote black levels, for ps_core (advanced.h) */
};
static struct merge_source merge_sources[PIXEL_MAX_SHOTS+1];

static unsigned merge_ratio(unsigned numerator,unsigned denominator)
{
    /* These ratios are computed once for file metadata. Keep the module
     * freestanding on the Cortex-A9, which has no integer divide instruction. */
    unsigned quotient=0;
    for (unsigned bit=1u<<16;bit;bit>>=1) {
        unsigned trial=quotient|bit;
        if (trial*denominator<=numerator) quotient=trial;
    }
    return quotient;
}

static int merge_position_axis(const unsigned char *data,int *position)
{
    int value=(int)nx_u32(data);
    unsigned units=nx_u32(data+4);
    if (!units || units>16384 || value<-(int)(8*units) || value>(int)(8*units)) return 0;
    unsigned pixels=merge_ratio(merge_abs(value)*MERGE_SHIFT_ONE+units/2,units);
    *position=value<0 ? -(int)pixels : (int)pixels;
    return 1;
}

static int merge_read_note(z72_u32 *file,z72_u32 note,z72_u32 size,struct merge_source *source,
                           struct merge_color *color)
{
    if (size<NX_SCAN_BYTES || !nx_read(file,note,nx_scan,NX_SCAN_BYTES) ||
        !nx_equal(nx_scan,(const unsigned char *)"Nikon\0\2\x11\0\0II*\0\10\0\0",18) ||
        nx_u16(nx_scan+18)>(NX_SCAN_BYTES-24)/NX_ENTRY) return 0;
    const unsigned char *ifd=nx_scan+18;
    const unsigned char *crop=nx_entry((unsigned char *)ifd,0x45);
    const unsigned char *black=nx_entry((unsigned char *)ifd,0x3d);
    const unsigned char *wb=nx_entry((unsigned char *)ifd,0x0c);
    const unsigned char *position=nx_entry((unsigned char *)ifd,0x54);
    if (!nx_match(crop,3,4) || !nx_match(black,3,4) || !nx_match(wb,5,4)) return 0;
    unsigned crop_at=nx_u32(crop+8),black_at=nx_u32(black+8),wb_at=nx_u32(wb+8);
    unsigned pos_at=nx_match(position,7,20) ? nx_u32(position+8) : size;
    if (!source->packed) {
        const unsigned char *format=nx_entry((unsigned char *)ifd,0x93);
        const unsigned char *predictor=nx_entry((unsigned char *)ifd,0x96);
        if (!nx_match(format,3,1) || nx_u16(format+8)!=NX_RAW_LOSSLESS ||
            !predictor || nx_u16(predictor+2)!=7) return 0;
        unsigned at=nx_u32(predictor+8),bytes=nx_u32(predictor+4);
        if (bytes<10 || at>size-10 || bytes>size-10-at ||
            !nx_read(file,note+10+at,nx_scan,10) || nx_u16(nx_scan)!=0x3046u)
            return 0;
        struct merge_lossless *state=&source->compressed;
        state->next=source->strip;
        state->row=state->bits=state->available=0;
        for (unsigned y=0;y<2;++y) {
            for (unsigned x=0;x<2;++x) {
                unsigned first=nx_u16(nx_scan+2+4*y+2*x);
                if (first>=16384) return 0;
                state->previous[y][x]=(int)first;
            }
        }
    }
    if (crop_at>size-18 || black_at>size-18 || wb_at>size-42 ||
        !nx_read(file,note+10+crop_at,nx_scan,8) ||
        nx_u16(nx_scan)!=MERGE_LEFT || nx_u16(nx_scan+2)!=MERGE_TOP ||
        nx_u16(nx_scan+4)!=MERGE_WIDTH || nx_u16(nx_scan+6)!=MERGE_HEIGHT ||
        !nx_read(file,note+10+black_at,nx_scan,8)) return 0;

    /* MakerNote black levels are in RGGB order. WB rationals are R,B,G1,G2. */
    color->black[0]=nx_u16(nx_scan);
    color->black[1]=(nx_u16(nx_scan+2)+nx_u16(nx_scan+4))/2;
    color->black[2]=nx_u16(nx_scan+6);
    for (unsigned i=0;i<4;++i) color->black4[i]=nx_u16(nx_scan+2*i);
    if (!nx_read(file,note+10+wb_at,nx_scan,32)) return 0;
    unsigned gains[4];
    for (unsigned i=0;i<4;++i) {
        unsigned n=nx_u32(nx_scan+8*i),d=nx_u32(nx_scan+8*i+4);
        if (!n || !d || n>4096 || d>4096 || n*8<d || n>d*8) return 0;
        gains[i]=merge_ratio(n*1024,d);
    }
    unsigned green=(gains[2]+gains[3])/2;
    const unsigned wb_rgb[]={gains[0],green,gains[1]};
    for (unsigned i=0;i<3;++i) {
        if (color->black[i]>2048 || wb_rgb[i]>green*4) return 0;
        color->wb[i]=wb_rgb[i];
        unsigned wb_q10=merge_ratio(wb_rgb[i]*1024,green);
        unsigned white_q10=merge_ratio(16383u*1024,16383u-color->black[i]);
        color->gain[i]=(wb_q10*white_q10+512)/1024;
    }
    source->position_valid=pos_at<=size-30 && nx_read(file,note+10+pos_at,nx_scan,20) &&
        nx_equal(nx_scan,(const unsigned char *)"0100",4) &&
        merge_position_axis(nx_scan+4,&source->position.x) &&
        merge_position_axis(nx_scan+12,&source->position.y);
    return 1;
}

/* metadata/profile: first frame only (all fields, lens shot, CA profile). series: the other
 * frames, only the fields that must match the first frame (metadata.h merge_read_series). */
static int merge_read_layout(z72_u32 file[10],struct merge_source *source,struct merge_color *color,
                             struct merge_metadata *metadata,struct merge_ca_profile *profile,
                             struct merge_metadata *series)
{
    z72_u32 note,size,root;
    int packed=0;
    if (!nx_find_note(nx_scan,file,&note,&size,&root,&packed) || !nx_directory(nx_scan,file,root))
        return 0;
    unsigned sub_offset=nx_u32(nx_entry(nx_scan,0x14a)+8);
    color->orientation=nx_tag_value(nx_scan,0x112,3);
    if (color->orientation<1 || color->orientation>8 || !nx_read(file,sub_offset,nx_scan,8) ||
        !nx_directory(nx_scan,file,nx_u32(nx_scan+4)) ||
        !nx_match(nx_entry(nx_scan,0x828e),1,4) || nx_tag_value(nx_scan,0x11c,3)!=1 ||
        nx_tag_value(nx_scan,0x106,3)!=32803 || nx_tag_value(nx_scan,0x115,3)!=1 ||
        nx_tag_value(nx_scan,0x116,4)!=MERGE_RAW_HEIGHT ||
        !nx_equal(nx_entry(nx_scan,0x828e)+8,(const unsigned char *)"\0\1\1\2",4))
        return 0;
    source->strip=nx_tag_value(nx_scan,0x111,4);
    source->size=file[6];
    source->packed=(unsigned)packed;
    unsigned bytes=nx_tag_value(nx_scan,0x117,4);
    if (source->strip<8 || source->strip>source->size || !bytes || bytes>source->size-source->strip)
        return 0;
    source->compressed.end=source->strip+bytes;
    /* NikonNEFInfo of the raw SubIFD: located now, read after the CA profile (both use
     * nx_scan). Type UNDEFINED, value always out of line. */
    const unsigned char *nefinfo=metadata ? nx_entry(nx_scan,0xc7d5) : 0;
    unsigned nefinfo_offset=0,nefinfo_bytes=0;
    if (nefinfo && nx_u16(nefinfo+2)==7) {
        nefinfo_bytes=nx_u32(nefinfo+4);
        nefinfo_offset=nx_u32(nefinfo+8);
    }
    if (profile) merge_ca_read(file,profile);
    if (metadata) merge_read_lens_shot(file,nefinfo_offset,nefinfo_bytes);
    if (!merge_read_note(file,note,size,source,color)) return 0;
    if (metadata) merge_read_metadata(file,root,metadata);
    if (series) merge_read_series(file,root,series);
    return 1;
}

static unsigned merge_prepare(const z72_u32 *ids,unsigned count,struct merge_color *color,
                              struct merge_metadata *metadata,struct merge_ca_profile *profile,
                              int (*stop_requested)(void),void (*progress)(unsigned))
{
    for (unsigned i=0;i<count;++i) {
        if (stop_requested()) return MERGE_CANCELLED;
        struct merge_source *source=&merge_sources[i];
        z72_u32 file[10];
        if (!pixel_nef_path(ids[i],source->path) || !card_open(file,source->path)) return MERGE_FILE_ERROR;
        struct merge_color current;
        int layout=merge_read_layout(file,source,&current,i ? 0 : metadata,i ? 0 : profile,
                                     i ? &merge_series_scratch : 0);
        if (!nx_close(file)) return MERGE_FILE_ERROR;
        if (!layout) return MERGE_LAYOUT_ERROR;
        if (!i) {
            for (unsigned c=0;c<3;++c) {
                color->gain[c]=current.gain[c];
                color->black[c]=current.black[c];
                color->wb[c]=current.wb[c];
            }
            for (unsigned c=0;c<4;++c) color->black4[c]=current.black4[c];
            color->orientation=current.orientation;
        } else {
            if (current.orientation!=color->orientation || source->path[0]!=merge_sources[0].path[0])
                return MERGE_LAYOUT_ERROR;
            for (unsigned c=0;c<3;++c)
                if (current.black[c]!=color->black[c]) return MERGE_LAYOUT_ERROR;
            /* One series = one exposure through one lens: the merge would otherwise mix
             * frames of different brightness, noise or geometry under frame 0's tags. */
            if (!merge_same_series(metadata,&merge_series_scratch)) return MERGE_SERIES_ERROR;
        }
        progress(merge_ratio(5*(i+1),count));
    }
    return 0;
}

static void merge_close_sources(unsigned count)
{
    for (unsigned i=0;i<count;++i) {
        struct merge_source *source=&merge_sources[i];
        if (source->open) {
            nx_close(source->file);
            source->open=0;
        }
    }
}

static int merge_open_source(struct merge_source *source,unsigned row,unsigned char *buffer)
{
    if (!card_open(source->file,source->path)) return 0;
    source->open=1;
    z72_u32 offset=source->strip+(source->packed ? row*MERGE_ROW_BYTES : 0);
    if (source->file[7] || source->file[6]!=source->size || !nx_seek(source->file,offset)) return 0;
    source->reader=(struct merge_reader){buffer,0,0};
    return 1;
}

static unsigned merge_first_row(const struct merge_alignment *plan)
{
    return (unsigned)(MERGE_TOP+plan->y);
}

static void merge_keep_sources_open(unsigned count,unsigned char *buffer)
{
    for (unsigned i=0;i<count;++i) {
        struct merge_source *source=&merge_sources[i];
        if (!merge_open_source(source,merge_first_row(&source->alignment),buffer)) {
            /* The per-band reader also works with a single available handle. */
            merge_close_sources(i+1);
            return;
        }
        if (!source->packed) buffer+=MERGE_READ_CHUNK;
    }
}

static int merge_read_input(z72_u32 *file,int sequential,z72_u32 offset,void *data,
                            unsigned bytes)
{

    return sequential ? nx_read_current(file,data,bytes) : nx_read(file,offset,data,bytes);
}

struct merge_card_bytes { z72_u32 *file; int sequential; };

static int merge_card_read_bytes(void *opaque,unsigned offset,void *data,unsigned bytes)
{
    const struct merge_card_bytes *source=opaque;
    return merge_read_input(source->file,source->sequential,offset,data,bytes);
}

static unsigned merge_read_lossless(struct merge_reader *reader,struct merge_lossless *state,
                                    const struct merge_codes *codes,unsigned short *pixels,unsigned row,
                                    unsigned rows,z72_u32 *file,int sequential)
{
    struct merge_card_bytes card={file,sequential};
    struct merge_byte_source bytes={&card,merge_card_read_bytes};
    return merge_decode_lossless(reader,state,codes,pixels,row,rows,bytes);
}

static unsigned merge_read_band_rows(struct merge_source *source,unsigned char *input,unsigned short *pixels,
                                     unsigned row,unsigned rows,unsigned unpack_rows)
{
    z72_u32 local[10],*file=source->open ? source->file : local;
    if (!source->open && !card_open(file,source->path)) return MERGE_FILE_ERROR;
    unsigned status=MERGE_FILE_ERROR;
    if (!file[7] && file[6]==source->size) {
        if (source->packed) {
            if (merge_read_input(file,source->open,source->strip+row*MERGE_ROW_BYTES,
                                 input,rows*MERGE_ROW_BYTES)) {
                nx_unpack_packed(pixels,input,unpack_rows);
                status=0;
            }
        } else {
            struct merge_reader local_reader={input,0,0};
            struct merge_reader *reader=source->open ? &source->reader : &local_reader;
            status=merge_read_lossless(reader,&source->compressed,&merge_codes,pixels,row,rows,
                                       file,source->open);
        }
    }
    if (!source->open && !nx_close(file) && !status) status=MERGE_FILE_ERROR;
    return status;
}

static unsigned merge_read_band(struct merge_source *source,unsigned char *input,unsigned short *pixels,
                                unsigned row,unsigned rows)
{
    return merge_read_band_rows(source,input,pixels,row,rows,rows);
}

/* Consecutive packed rows, in the request size this path already uses. */
static int merge_read_packed(struct merge_source *source,unsigned char *input,unsigned row,unsigned rows,
                             unsigned slot,unsigned slots)
{
    z72_u32 local[10],*file=source->open ? source->file : local,start=merge_tick();
    if (!source->open && !card_open(file,source->path)) return 0;
    int ok=!file[7] && file[6]==source->size &&
        (source->open || nx_seek(file,source->strip+row*MERGE_ROW_BYTES));
    for (unsigned done=0;ok && done<rows;done+=MERGE_ROWS) {
        ok=nx_read_current(file,input+slot*MERGE_ROWS*MERGE_ROW_BYTES,MERGE_ROWS*MERGE_ROW_BYTES);
        if (++slot==slots) slot=0;
    }
    if (!source->open && !nx_close(file)) ok=0;
    MERGE_TIME(read,start);
    return ok;
}

static unsigned merge_probe_source(struct merge_source *source,unsigned char *input,
                                   unsigned short *raw,int *places,
                                   const struct merge_offset *nominal,int (*stop_requested)(void),
                                   struct merge_post_peer *post)
{
#ifdef Z72_PIXEL_MERGE_PEER
    int shared=nominal && post && post->buffer;
#else
    (void)post;
#endif
    struct merge_lossless initial=source->compressed;
    unsigned status=MERGE_FILE_ERROR;
    if (merge_open_source(source,MERGE_TOP,input)) {
        status=0;
        for (unsigned band=0;band<MERGE_PROBE_BANDS;++band) {
            if (stop_requested()) {
                status=MERGE_CANCELLED;
                break;
            }
            status=merge_read_band(source,input,raw,MERGE_TOP+band*MERGE_ROWS,MERGE_ROWS);
            if (status) break;
#ifdef Z72_PIXEL_MERGE_PEER
            if (shared && (band&1u)) {
                if (!merge_post_wait(post)) { status=MERGE_POST_RETRY; break; }
                merge_post_upload(post->buffer->data,raw,MERGE_ROWS*MERGE_RAW_WIDTH*2u);
                merge_post_upload(post->buffer->reference,places,MERGE_PLACE_BAND*sizeof(*places));
                post->buffer->request.x=nominal->x;
                post->buffer->request.y=nominal->y;
                post->buffer->request.reset=band==1u;
                merge_post_submit(post,MERGE_POST_PROBE,0);
            } else
#endif
            merge_place_band(raw,places,nominal);
            places+=MERGE_PLACE_BAND;
            if ((band&7u)==7) merge_sleep(1);
        }
    }
#ifdef Z72_PIXEL_MERGE_PEER
    if (!status && shared) {
        static _Alignas(64) struct merge_place partial[MERGE_PROBE_TILES][MERGE_PLACES];
        _Static_assert(sizeof(partial)==sizeof(post->buffer->places),"Placement result size");
        if (!merge_post_wait(post)) status=MERGE_POST_RETRY;
        else {
            merge_post_download(partial,post->buffer->places,sizeof(partial));
            for (unsigned t=0;t<MERGE_PROBE_TILES;++t)
                for (unsigned p=0;p<MERGE_PLACES;++p) {
                    merge_places[t][p].square+=partial[t][p].square;
                    merge_places[t][p].sum+=partial[t][p].sum;
                }
        }
    }
#endif
    if (source->open && !nx_close(source->file) && !status) status=MERGE_FILE_ERROR;
    source->open=0;
    source->compressed=initial;
    return status;
}

/* Every frame is merged at its nominal position, where the sensor lands to about a tenth of a
 * pixel. *placed: the frames of the set less those that were clearly taken somewhere else. */
static unsigned merge_align(unsigned count,unsigned scale,unsigned char *input,unsigned short *raw,
                            int *places,unsigned *placed,
                            int (*stop_requested)(void),void (*progress)(unsigned),
                            struct merge_post_peer *post)
{
    _Static_assert(MERGE_PROBE_BANDS*MERGE_PLACE_BAND*sizeof(*places)<=MERGE_WIDTH*MERGE_ROWS*6,
                   "Registration references fit in the minimum TIFF band");
    unsigned status=merge_probe_source(&merge_sources[0],input,raw,places,0,stop_requested,post);
    *placed=count;
    for (unsigned frame=0;frame<count && !status;++frame) {
        struct merge_source *source=&merge_sources[frame];
        source->alignment=merge_nominal(frame,scale);
        if (frame) {
            struct merge_offset nominal=merge_nominal_offset(&source->alignment);
            CALL(0x10361035u,void,void *,z72_u32)(merge_places,sizeof(merge_places));
            status=merge_probe_source(source,input,raw,places,&nominal,stop_requested,post);
            if (!status && merge_place_displaced()) --*placed;
        }
        if (!status) progress(5+merge_ratio(20*(frame+1),count));
    }
    return status;
}

static int merge_write(int file,const void *data,unsigned size)
{
    const unsigned char *cursor=data;
    unsigned start=merge_tick();
    while (size) {
        unsigned chunk=size>0x20000u ? 0x20000u : size;
        z72_u32 actual=0;
        const struct { z72_u32 kind; const void *buffer; z72_u32 capacity; } request={1,cursor,chunk};
        CALL(0x1034f9edu,void,const void *,z72_u32)(cursor,chunk);
        if (CALL(0x105bea79u,z72_u32,int,const void *,z72_u32,z72_u32 *)(
                file,&request,chunk,&actual) || actual!=chunk) return 0;
        cursor+=chunk;
        size-=chunk;
    }
    MERGE_TIME(write,start);
    return 1;
}

#include "nefx.h"
#include "dng.h"
#include "jpeg.h"

#ifdef Z72_PIXEL_MERGE_PEER
static int merge_post_read_bytes(unsigned frame,unsigned offset,void *dst,unsigned bytes)
{
    if (frame>=PIXEL_MAX_SHOTS) return 0;
    struct merge_source *source=&merge_sources[frame];
    z72_u32 local[10],*file=source->open ? source->file : local;
    if (offset>source->size || bytes>source->size-offset) return 0;
    int opened=source->open || card_open(file,source->path);
    int ok=opened && !file[7] && file[6]==source->size && nx_read(file,offset,dst,bytes);
    if (opened && !source->open && !nx_close(file)) ok=0;
    return ok;
}

static int merge_post_accept(const struct merge_post_batch *batch,unsigned count)
{
    if (!count || count>MERGE_POST_INPUTS) return 0;
    for (unsigned i=0;i<count;++i) {
        if (batch->packed[i]) continue;
        unsigned frame=batch->index[i];
        if (frame>=PIXEL_MAX_SHOTS) return 0;
        struct merge_source *source=&merge_sources[frame];
        const struct merge_lossless *state=&batch->state[i];
        if (state->end!=source->compressed.end || state->row!=batch->row[i]+MERGE_ROWS ||
            state->next<source->compressed.next || state->next>state->end) return 0;
        source->compressed=*state;
        source->reader.used=source->reader.count=0;
        if (source->open && !nx_seek(source->file,state->next)) return 0;
    }
    return 1;
}

/* A finished strip that is already in this processor's memory. It is written to the card only
 * after the next request is on its way, so that the slave never waits for the card. */
struct merge_post_pending { const unsigned char *data; unsigned bytes,rows; };

static unsigned merge_post_flush(struct merge_post_peer *post,int file,struct merge_post_pending *pending,
                                 unsigned *rows)
{
    for (unsigned i=0;i<pending->bytes;) {
        if (post->cancelled()) return MERGE_CANCELLED;
        unsigned chunk=pending->bytes-i<0x20000u ? pending->bytes-i : 0x20000u;
        if (!merge_post_service(post)) return MERGE_POST_RETRY;
        if (!merge_write(file,pending->data+i,chunk)) return MERGE_OUTPUT_ERROR;
        i+=chunk;
    }
    *rows+=pending->rows;
    pending->bytes=pending->rows=0;
    return 0;
}

/* Finish the last request. A received strip is left in *pending, any other is written here. */
static unsigned merge_post_take(struct merge_post_peer *post,int file,unsigned short *scratch,unsigned *rows,
                                struct merge_post_pending *pending)
{
    if (!post->action) return 0;
    unsigned waited=merge_tick();
    if (!merge_post_wait(post)) return MERGE_POST_RETRY;
    MERGE_TIME(wait,waited);
    struct merge_post_buffer *buffer=post->buffer;
    int jpeg=buffer->config.format==MERGE_JPEG;
    unsigned n=buffer->reply.bytes;
    if (n>(jpeg ? buffer->config.encoded_bytes : buffer->config.band_bytes) ||
        buffer->reply.rows>MERGE_ROWS*buffer->config.scale) return MERGE_POST_RETRY;
    const unsigned char *received=jpeg ? 0 : merge_post_received(post,n);
    /* A NEFX strip that was sent row by row is not in one piece in the slave's memory. */
    if (!received && buffer->reply.pushed && buffer->config.format==MERGE_NEFX) return MERGE_POST_RETRY;
    if (received) {
        *pending=(struct merge_post_pending){received,n,buffer->reply.rows};
        ++merge_times.received;
        return 0;
    }
    const unsigned char *source=jpeg ? merge_post_encoded(buffer) : buffer->data;
    for (unsigned i=0;i<n;) {
        if (post->cancelled()) return MERGE_CANCELLED;
        unsigned chunk=n-i<0x20000u ? n-i : 0x20000u;
        unsigned start=merge_tick();
        merge_post_download(scratch,source+i,chunk);
        MERGE_TIME(download,start);
        if (!merge_write(file,scratch,chunk)) return MERGE_OUTPUT_ERROR;
        i+=chunk;
    }
    *rows+=buffer->reply.rows;
    return 0;
}

static unsigned merge_post_write(struct merge_post_peer *post,int file,unsigned short *scratch,unsigned *rows)
{
    struct merge_post_pending pending={0};
    unsigned status=merge_post_take(post,file,scratch,rows,&pending);
    return status ? status : merge_post_flush(post,file,&pending,rows);
}

static const unsigned char *merge_cache_rows(unsigned frame,unsigned y);

static unsigned merge_post_inputs(struct merge_post_peer *post,int file,unsigned y,unsigned count,unsigned inputs,
                                  unsigned short *raw,unsigned char *input,unsigned *written_rows)
{
    struct merge_post_buffer *buffer=post->buffer;
    struct merge_post_pending pending={0};
    for (unsigned f=0;f<count;) {
        /* The slave may still be reading the other bank, even across strips. */
        unsigned bank=post->bank;
        struct merge_post_batch *batch=&buffer->batch[bank];
        unsigned first=f,status=0;
        for (unsigned slot=0;slot<inputs && f<count;++slot,++f) {
            if (post->cancelled()) {
                status=MERGE_CANCELLED;
                break;
            }
            struct merge_source *source=&merge_sources[f];
            unsigned row=merge_first_row(&source->alignment)+y;
            if (source->packed) {
                const unsigned char *cached=merge_cache_rows(f,y);
                if (!cached) status=merge_read_band_rows(source,input,raw,row,MERGE_ROWS,0);
                if (status) break;
                unsigned start=merge_tick();
                merge_post_upload(batch->frame[slot],cached ? cached : input,MERGE_ROWS*MERGE_ROW_BYTES);
                MERGE_TIME(upload,start);
            } else batch->state[slot]=source->compressed;
            /* The inactive bank is ours until submit. Its whole header is
             * cleaned once below instead of field by field for every NEF. */
            batch->alignment[slot]=source->alignment;
            batch->packed[slot]=source->packed;
            batch->row[slot]=row;
            batch->index[slot]=f;
        }
        /* Also when leaving early: no dirty line may reach the slave's
         * memory after it has released this buffer. */
        merge_post_publish(batch);
        if (status) return status;
        if (!first) {
            status=merge_post_take(post,file,raw,written_rows,&pending);
            if (status) return status;
        } else if (!merge_post_wait(post)) return MERGE_POST_RETRY;
        buffer->request.bank=bank;
        buffer->request.count=f-first;
        buffer->request.reset=first==0;
        buffer->request.last=f==count;
        merge_post_submit(post,MERGE_POST_INPUT,0);
        if (!first) {
            status=merge_post_flush(post,file,&pending,written_rows);
            if (status) return status;
        }
        post->bank^=1u;
    }
    return 0;
}
#endif

#define MERGE_OUTPUT_DIRECTORY "B:\\Synthesis"
enum {
    MERGE_OUTPUT_NAME_OFFSET=sizeof(MERGE_OUTPUT_DIRECTORY),
    MERGE_OUTPUT_PATH_SIZE=MERGE_OUTPUT_NAME_OFFSET+sizeof("PS000000.NEFX")
};

static int merge_output_paths(char final[MERGE_OUTPUT_PATH_SIZE],char temp[MERGE_OUTPUT_PATH_SIZE])
{
    const char *source=merge_sources[0].path;
    unsigned len=0;
    while (source[len]) ++len;
    if (len<12) return 0;
    char *final_name=final+MERGE_OUTPUT_NAME_OFFSET,*temp_name=temp+MERGE_OUTPUT_NAME_OFFSET;
    for (unsigned i=0;i<4;++i) {
        char digit=source[len-8+i];
        if (digit<'0' || digit>'9') return 0;
        final_name[4+i]=temp_name[4+i]=digit;
    }
    char directory[]=MERGE_OUTPUT_DIRECTORY;
    directory[0]=final[0]=temp[0]=source[0];
    /* Use the same directory lookup and creation calls as the native card UI. */
    if (CALL(0x105bedc5u,int,const char *)(directory) &&
        CALL(0x105bec39u,int,const char *,z72_u32)(directory,0) &&
        CALL(0x105bedc5u,int,const char *)(directory)) return 0;

    for (unsigned n=0;n<100;++n) {
        final_name[2]=temp_name[2]=(char)('0'+n/10);
        final_name[3]=temp_name[3]=(char)('0'+n%10);
        z72_u32 file[10];
        if (card_open(file,final)) {
            if (!nx_close(file)) return 0;
        } else if (card_open(file,temp)) {
            if (!nx_close(file)) return 0;
            /* A .TMP without its final name was left by a power loss or a card removal
             * during an earlier merge: only this worker writes these names and only one merge
             * runs at a time. Delete it and reuse the name, so stale files neither fill the
             * card nor use up the 100 names. The name is used only if the file is gone. */
            CALL(0x105beb81u,z72_u32,const char *)(temp);
            if (!card_open(file,temp)) return 1;
            if (!nx_close(file)) return 0;
        } else return 1;
    }
    return 0;
}

static unsigned merge_workspace_pool,merge_format_pool;

#ifdef Z72_PIXEL_MERGE_PEER
/* Six decimal digits fit in 20 bits. Publish the name and card in one word. */
enum { MERGE_OUTPUT_NUMBER_BITS=20, MERGE_OUTPUT_CARD_BIT=1u<<23 };
static unsigned merge_output_name,merge_output_bytes;

static void merge_record_output_path(const char *final,unsigned format)
{
    unsigned number=0;
    const char *digits=final+MERGE_OUTPUT_NAME_OFFSET+2;
    for (unsigned i=0;i<6;++i) number=number*10u+(unsigned)(digits[i]-'0');
    unsigned name=number|(format<<MERGE_OUTPUT_NUMBER_BITS)|(final[0]=='A' ? MERGE_OUTPUT_CARD_BIT : 0);
    __atomic_store_n(&merge_output_name,name,__ATOMIC_RELAXED);
}

void merge_output_log(struct z72_diagnostic_log *log)
{
    const unsigned times[]={merge_times.align,merge_times.read,merge_times.write,merge_times.accumulate,
        merge_times.upload,merge_times.download,merge_times.trial[MERGE_SHARE_ALL],
        merge_times.trial[MERGE_SHARE_HALF],merge_times.trial[MERGE_SHARE_NONE],merge_times.share,merge_times.cache_rows,
        merge_times.received,merge_times.wait,merge_times.helper_rows,merge_times.helper_wait,
        merge_times.cpu.solo,merge_times.cpu.paired,
        merge_times.cpu.samples==PS_TRIAL_END && ps_trial_pair(&merge_times.cpu)};
    static const char names[][16]={"align_ms","read_ms","write_ms","accumulate_ms","upload_ms","download_ms",
        "trial_all_ms","trial_shared_ms","trial_own_ms","share_bands","cache_rows","received_bands","post_wait_ms",
        "helper_rows","helper_wait_ms","cpu_solo_us","cpu_pair_us","cpu_help"};
    for (unsigned i=0;i<sizeof(times)/sizeof(*times);++i) z72_diagnostics_u32(log,names[i],times[i]);
    z72_diagnostics_u32(log,"workspace_pool",__atomic_load_n(&merge_workspace_pool,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"format_pool",__atomic_load_n(&merge_format_pool,__ATOMIC_RELAXED));
    unsigned name=__atomic_load_n(&merge_output_name,__ATOMIC_RELAXED);
    if (!name) return;
    unsigned format=(name>>MERGE_OUTPUT_NUMBER_BITS)&7u;
    unsigned number=name&((1u<<MERGE_OUTPUT_NUMBER_BITS)-1u);
    char path[MERGE_OUTPUT_PATH_SIZE]=MERGE_OUTPUT_DIRECTORY "\\PS000000.";
    path[0]=name&MERGE_OUTPUT_CARD_BIT ? 'A' : 'B';
    for (unsigned i=0;i<6;++i) {
        path[MERGE_OUTPUT_NAME_OFFSET+7-i]=(char)('0'+number%10u);
        number/=10u;
    }
    const char *extension=merge_extensions[format-MERGE_TIFF];
    for (unsigned i=0;extension[i];++i) path[MERGE_OUTPUT_NAME_OFFSET+9+i]=extension[i];
    z72_diagnostics_text(log,"output_path",path);
    z72_diagnostics_u32(log,"output_bytes",__atomic_load_n(&merge_output_bytes,__ATOMIC_RELAXED));
}
#endif

static unsigned merge_commit_output(const char *temp,const char *final)
{
    if (CALL(0x105beb5bu,z72_u32,const char *,const char *)(temp,final)) return MERGE_OUTPUT_ERROR;
    z72_u32 file[10];
    if (!card_open(file,final)) return MERGE_OUTPUT_ERROR;
    unsigned bytes=file[7] ? 0 : file[6];
    if (!nx_close(file) || !bytes) return MERGE_OUTPUT_ERROR;
#ifdef Z72_PIXEL_MERGE_PEER
    __atomic_store_n(&merge_output_bytes,bytes,__ATOMIC_RELAXED);
#endif
    return 0;
}

#include "advanced.h"

enum { MERGE_POOL_NONE, MERGE_POOL0, MERGE_POOL1, MERGE_POOL_FAILED };

static void *merge_legacy_alloc(unsigned bytes,unsigned preferred,void **owner,unsigned *pool_status)
{
    const unsigned request=bytes+63u;
    for (unsigned attempt=0;attempt<2;++attempt) {
        unsigned pool=preferred^attempt;
        if (pool && !adv_pool_fits(pool,request,request)) continue;
        void *region=adv_alloc(bytes,pool,owner);
        if (region) {
            __atomic_store_n(pool_status,pool ? MERGE_POOL1 : MERGE_POOL0,__ATOMIC_RELAXED);
            return region;
        }
    }
    __atomic_store_n(pool_status,MERGE_POOL_FAILED,__ATOMIC_RELAXED);
    return 0;
}

enum { MERGE_PEER_RETRY=MERGE_SERIES_ERROR+1 };

/* Read several consecutive bands per NEF without keeping more files open: a 16-shot set
 * would otherwise open every file again for each band. Refills are staggered over the
 * frames, so that no single band waits for all of them. Uses only spare space in pool 1,
 * subject to the same reserve as the advanced formats. Packed sets only. */
enum { MERGE_CACHE_BANDS=8, MERGE_CACHE_BYTES=MERGE_ROWS*MERGE_ROW_BYTES };
static struct {
    unsigned char *data;
    void *owner;
    unsigned slots,slot,bands,y,next[PIXEL_MAX_SHOTS];
} merge_cache;

static void merge_cache_open(unsigned count,int overlap)
{
    _Static_assert(MERGE_CACHE_BYTES%64==0,"Cache-aligned read targets");
    merge_cache.data=0;
    merge_cache.owner=0;
    for (unsigned i=0;i<count;++i) if (!merge_sources[i].packed) return;
    for (unsigned bands=MERGE_CACHE_BANDS;bands>1;bands>>=1) {
        /* Reserve the current slot while the other core consumes it. If
         * the extra slot does not fit, shorten the refill by one band.
         * A two-slot cache keeps the original synchronous reader. */
        for (unsigned slots=bands+overlap;slots>=bands;--slots) {
            unsigned bytes=count*slots*MERGE_CACHE_BYTES;
            if (!adv_pool_fits(1,bytes+63u,bytes+63u)) continue;
            merge_cache.data=adv_alloc(bytes,1,&merge_cache.owner);
            if (!merge_cache.data) continue;
            merge_cache.slots=slots;
            merge_cache.bands=slots-(overlap && slots>2);
            merge_times.cache_rows=merge_cache.bands*MERGE_ROWS;
            return;
        }
    }
}

static void merge_cache_close(void)
{
    if (merge_cache.owner) CALL(0x1034fe7fu,void,void *)(merge_cache.owner);
    merge_cache.data=0;
    merge_cache.owner=0;
}

static unsigned merge_cache_fill(unsigned y,unsigned count,int (*stop_requested)(void))
{
    if (y && y==merge_cache.y) return 0;  /* already prefetched */
    merge_cache.y=y;
    if (!y || ++merge_cache.slot==merge_cache.slots) merge_cache.slot=0;
    unsigned phase=0;
    for (unsigned f=0;f<count;++f) {
        if (y && y<merge_cache.next[f]) continue;
        if (stop_requested()) return MERGE_CANCELLED;
        unsigned rows=(merge_cache.bands-phase)*MERGE_ROWS;
        if (!y && ++phase==merge_cache.bands) phase=0;
        if (rows>MERGE_HEIGHT-y) rows=MERGE_HEIGHT-y;
        struct merge_source *source=&merge_sources[f];
        unsigned char *base=merge_cache.data+f*merge_cache.slots*MERGE_CACHE_BYTES;
        if (!merge_read_packed(source,base,merge_first_row(&source->alignment)+y,rows,
                               merge_cache.slot,merge_cache.slots)) return MERGE_FILE_ERROR;
        merge_cache.next[f]=y+rows;
    }
    return 0;
}

static const unsigned char *merge_cache_rows(unsigned frame,unsigned y)
{
    if (!merge_cache.data || y!=merge_cache.y) return 0;
    return merge_cache.data+(frame*merge_cache.slots+merge_cache.slot)*MERGE_CACHE_BYTES;
}

/* Both cycles of an 8/32-shot set stay on the same core. The faster
 * core takes more rows, as in post_parallel on the other processor. */
struct merge_cached_job {
    unsigned short *band;
    const unsigned char *input;
    unsigned pitch,count,scale,next,helped;
};

static void merge_cached_rows(void *ctx,unsigned lane,unsigned rows)
{
    _Static_assert(!(MERGE_ROWS&1),"Even Bayer band origin");
    struct merge_cached_job *job=ctx;
    unsigned scale=job->scale,stride=MERGE_WIDTH*3*scale;
    for (;;) {
        unsigned row=__atomic_fetch_add(&job->next,1u,__ATOMIC_RELAXED);
        if (row>=rows) return;
        if (lane) ++job->helped;
        for (unsigned f=0;f<job->count;f+=4) {
            const struct merge_alignment *plan=&merge_sources[f].alignment;
            unsigned short *out=job->band+(row*scale+plan->suby)*stride+3*plan->subx;
            const unsigned char *a=job->input+f*job->pitch+row*MERGE_ROW_BYTES;
            merge_quad_row(out,a,a+job->pitch,a+2*job->pitch,a+3*job->pitch,
                           scale,(row+plan->suby)&1u,f>=4*scale*scale);
        }
    }
}

static unsigned merge_cached_band(unsigned short *band,unsigned y,unsigned count,unsigned scale,
                                  ps_assist *assist,int (*stop_requested)(void))
{
    /* Snapshot the current slot. A refill writes at most slots-1 bands
     * starting at the next slot, even when it wraps around the ring. */
    struct merge_cached_job job={band,merge_cache_rows(0,y),merge_cache.slots*MERGE_CACHE_BYTES,
                                 count,scale,0,0};
    ps_trial *trial=assist ? assist->trial : 0;
    int help=assist && ps_trial_pair(trial);
    unsigned start=merge_tick(),status=0;
    if (help) ps_assist_offer(assist,merge_cached_rows,&job,1,MERGE_ROWS);
    if (merge_cache.slots>merge_cache.bands && y+MERGE_ROWS<MERGE_HEIGHT)
        status=merge_cache_fill(y+MERGE_ROWS,count,stop_requested);
    unsigned ready=merge_tick();
    if (!status) merge_cached_rows(&job,0,MERGE_ROWS);
    /* Even a failed read cannot return the cache to the pool while the
     * helper is still using the previous slot. */
    if (help && !ps_assist_withdraw(assist)) {
        if (ps_assist_state(assist)==PS_RUNNING) {
            unsigned wait=merge_tick();
            do merge_sleep(1); while (ps_assist_state(assist)==PS_RUNNING);
            MERGE_TIME(helper_wait,wait);
        }
        merge_times.helper_rows+=job.helped;
    }
    unsigned end=merge_tick();
    merge_times.accumulate+=end-ready;   /* work not overlapped with I/O */
    if (ps_trial_add(trial,(end-start)*1000u) && !ps_trial_pair(trial))
        __atomic_store_n(&assist->state,PS_ASLEEP,__ATOMIC_RELEASE);
    return status;
}

/* The second processor accumulates all bands, every other band or none. The picture is the
 * same. Which is fastest depends on the format, the number of frames and the card, so time
 * four cache windows of each and keep the best. */
static int merge_share_band(unsigned y)
{
    enum { WINDOW=4*MERGE_CACHE_BANDS*MERGE_ROWS, SETTLE=MERGE_CACHE_BANDS*MERGE_ROWS };
    static unsigned mark,trial;
    unsigned now=merge_tick();
    if (y==0) {
        trial=MERGE_SHARE_ALL;
        merge_times.share=trial;
    }
    unsigned at=y%(SETTLE+WINDOW);
    if (y && !at && trial!=MERGE_SHARE_END) {
        merge_times.trial[trial]=now-mark;
        if (trial) merge_times.share=--trial;
        else {
            trial=MERGE_SHARE_END;
            for (unsigned i=0;i<MERGE_SHARE_END;++i)
                if (merge_times.trial[i]<=merge_times.trial[merge_times.share]) merge_times.share=i;
        }
    }
    if (at==SETTLE) mark=now;
    return merge_times.share==MERGE_SHARE_ALL || (merge_times.share && ((y/MERGE_ROWS)&1u));
}

static unsigned merge_accumulate_band(unsigned short *band,unsigned short *raw,unsigned char *input,
                                     unsigned y,unsigned count,unsigned scale,int (*stop_requested)(void),
                                     struct merge_legacy_peer *peer)
{
    unsigned pixels=MERGE_WIDTH*MERGE_ROWS*scale*scale;
    for (unsigned i=0;i<pixels*3;++i) band[i]=0;
    unsigned rows=MERGE_ROWS;
#ifdef Z72_PIXEL_MERGE_PEER
    if (peer && peer->buffer) rows=MERGE_PEER_HALF_ROWS;
#else
    (void)peer;
#endif
    for (unsigned frame=0;frame<count;++frame) {
        if (stop_requested()) return MERGE_CANCELLED;
        struct merge_source *source=&merge_sources[frame];
        unsigned status=merge_read_band_rows(source,input,raw,merge_first_row(&source->alignment)+y,
                                             MERGE_ROWS,rows);
        if (status) return status;
#ifdef Z72_PIXEL_MERGE_PEER
        if (rows!=MERGE_ROWS) {
            const void *lower=source->packed ? (const void *)(input+rows*MERGE_ROW_BYTES) :
                (const void *)(raw+rows*MERGE_RAW_WIDTH);
            if (!merge_legacy_peer_stage(peer,lower,source->packed,&source->alignment,scale,frame,count))
                return stop_requested() ? MERGE_CANCELLED : MERGE_PEER_RETRY;
        }
#endif
        merge_accumulate_rows(band,raw,&source->alignment,scale,rows);
    }
#ifdef Z72_PIXEL_MERGE_PEER
    if (rows!=MERGE_ROWS && !merge_legacy_peer_finish(peer,band+pixels*3/2,scale))
        return stop_requested() ? MERGE_CANCELLED : MERGE_PEER_RETRY;
#endif
    return 0;
}

#ifdef Z72_PIXEL_MERGE_PEER
/* The merge worker owns these checkpoints. A retry discards read-ahead and
 * resumes each decoder at its saved next-byte position, with bits preserved. */
static struct merge_lossless merge_band_start[PIXEL_MAX_SHOTS];

static unsigned merge_accumulate_with_peer(unsigned short *band,unsigned short *raw,unsigned char *input,
                                          unsigned y,unsigned count,unsigned scale,int (*stop_requested)(void),
                                          struct merge_legacy_peer *peer)
{
    if (peer->buffer)
        for (unsigned i=0;i<count;++i) merge_band_start[i]=merge_sources[i].compressed;
    unsigned status=merge_accumulate_band(band,raw,input,y,count,scale,stop_requested,peer);
    if (status!=MERGE_PEER_RETRY) return status;

    merge_legacy_peer_close(peer);
    merge_legacy_peer_fallback();
    for (unsigned i=0;i<count;++i) {
        struct merge_source *source=&merge_sources[i];
        source->compressed=merge_band_start[i];
        source->reader.used=source->reader.count=0;
        unsigned at=source->packed ?
            source->strip+(merge_first_row(&source->alignment)+y)*MERGE_ROW_BYTES : source->compressed.next;
        if (source->open && !nx_seek(source->file,at)) return MERGE_FILE_ERROR;
    }
    return merge_accumulate_band(band,raw,input,y,count,scale,stop_requested,peer);
}
#endif

#ifdef Z72_PIXEL_MERGE_PEER
/* Reading a strip back from the slave takes several times longer than the slave needs to send
 * it, because each load waits for the link. Give the slave two buffers of this processor's
 * pool. Returns 0 if the peer stopped answering. */
static int merge_inbox_lost;

static int merge_inbox_open(struct merge_post_peer *post,unsigned format,unsigned bytes)
{
    const unsigned total=2u*(bytes+MERGE_POST_TAIL_BYTES);
    if (format==MERGE_JPEG || merge_inbox_lost || !adv_pool_fits(1,total+63u,total+63u)) return 1;
    unsigned char *inbox=adv_alloc(total,1,&post->inbox_owner);
    return !inbox || merge_post_link(post,inbox,bytes);
}

static void merge_inbox_close(struct merge_post_peer *post)
{
    /* If the slave does not confirm that it has stopped, the buffers stay reserved until the
     * camera is switched off: freeing them could let it overwrite somebody else's memory. */
    if (!merge_post_close(post)) merge_inbox_lost=1;
    else if (post->inbox_owner) CALL(0x1034fe7fu,void,void *)(post->inbox_owner);
    post->inbox_owner=0;
}
#endif

/* merge_write_image runs only on the merge worker (job.c), one call at a time. The first
 * frame's metadata (1,112 bytes) and the TIFF header (1 KiB, 64-byte aligned, which also made
 * the frame realign the stack) are module statics, not locals: the advanced path calls ps_core
 * from this frame, and on the 8 KiB native task stack that saves about 2.2 KB under every
 * card read of the merge (scripts/check_stack.sh). */
static struct merge_metadata merge_first_metadata;
static _Alignas(64) unsigned char merge_tiff_header_buffer[MERGE_HEADER_BYTES];

static unsigned merge_write_image_mode(const z72_u32 *ids,unsigned count,int (*stop_requested)(void),
                                       unsigned *ca_status,unsigned *used,unsigned format,
                                       void (*progress)(unsigned),int allow_post,ps_assist *assist)
{
    __atomic_store_n(&merge_workspace_pool,MERGE_POOL_NONE,__ATOMIC_RELAXED);
    __atomic_store_n(&merge_format_pool,MERGE_POOL_NONE,__ATOMIC_RELAXED);
#ifdef Z72_PIXEL_MERGE_PEER
    __atomic_store_n(&merge_output_name,0,__ATOMIC_RELAXED);
    __atomic_store_n(&merge_output_bytes,0,__ATOMIC_RELAXED);
#endif
    *used=0;
    CALL(0x10361035u,void,void *,z72_u32)(&merge_times,sizeof(merge_times));
    if (assist) assist->trial=&merge_times.cpu;
    if (count<4 || count>PIXEL_MAX_SHOTS || (count&(count-1u)) ||
        format<MERGE_TIFF || format>=MERGE_FORMAT_END) return MERGE_LAYOUT_ERROR;
    if (stop_requested()) return MERGE_CANCELLED;
    const int advanced=format==MERGE_DNG_FAST || format==MERGE_DNG_ADAPTIVE;
    /* Before any card access: refuse at once when pool 0 cannot hold even the smallest
     * advanced arena (advanced.h adv_preflight). */
    if (advanced && adv_preflight(count,format)) return MERGE_MEMORY_ERROR;

    struct merge_color color;
    struct merge_metadata *const metadata=&merge_first_metadata;
    struct merge_ca_profile profile;
    unsigned status=merge_prepare(ids,count,&color,metadata,&profile,stop_requested,progress);

    if (status) return status;
    if (format==MERGE_NEFX) {
        for (unsigned i=0;i<count;++i) if (!merge_sources[i].packed) return MERGE_LAYOUT_ERROR;
    }

    char final[MERGE_OUTPUT_PATH_SIZE]=MERGE_OUTPUT_DIRECTORY "\\PS000000.";
    char temp[MERGE_OUTPUT_PATH_SIZE]=MERGE_OUTPUT_DIRECTORY "\\PS000000.TMP";
    const char *extension=merge_extensions[format-MERGE_TIFF];
    for (unsigned i=0;extension[i];++i) final[MERGE_OUTPUT_NAME_OFFSET+9+i]=extension[i];
    if (!merge_output_paths(final,temp)) return MERGE_OUTPUT_ERROR;
#ifdef Z72_PIXEL_MERGE_PEER
    merge_record_output_path(final,format);
#endif
    if (advanced) {
        /* ps_core does not use the lateral CA profile: not reported as a missing correction. */
        *ca_status=MERGE_CA_NOT_USED;
        return merge_write_advanced(count,format,&color,metadata,temp,final,stop_requested,progress,
                                    used,assist);
    }
    const unsigned scale=count>=16 ? 2u : 1u,repeated=(count==8 || count==32);
    const unsigned pixels=MERGE_WIDTH*MERGE_ROWS*scale*scale;
    const unsigned band_bytes=pixels*6,raw_bytes=MERGE_ROWS*MERGE_RAW_WIDTH*2;
    const unsigned workspace=band_bytes+raw_bytes+MERGE_INPUT_BYTES;
    int keep=count<=MERGE_KEEP_OPEN;
    unsigned readahead=0;
    if (keep)
        for (unsigned i=0;i<count;++i)
            if (!merge_sources[i].packed) readahead+=MERGE_READ_CHUNK;
    void *owner;
    unsigned short *band=merge_legacy_alloc(workspace+readahead,0,&owner,&merge_workspace_pool);
    if (!band && readahead) {
        keep=0;
        band=merge_legacy_alloc(workspace,0,&owner,&merge_workspace_pool);
    }
    if (!band) return MERGE_MEMORY_ERROR;
    unsigned short *raw=(unsigned short *)((unsigned char *)band+band_bytes);
    unsigned char *input=(unsigned char *)raw+raw_bytes;
    merge_huffman(&merge_codes);
    merge_render_prepare();

    enum { NEFX_PREVIEW_ALLOCATION=(NEFX_PREVIEW_BYTES+63u)&~63u };
    struct merge_nefx nefx={0};
    struct merge_jpeg *jpeg=0;
    void *format_owner=0;
    /* Reserve output buffers before the optional CA buffer. Prefer the
     * second pool for these buffers to leave the main pool available for CA. */
    unsigned format_bytes=0;
    if (format==MERGE_NEFX) format_bytes=NEFX_PREVIEW_ALLOCATION;
    if (format==MERGE_JPEG) format_bytes=sizeof(*jpeg)+MERGE_JPEG_ROWS*MERGE_WIDTH*scale*3;
    if (format_bytes) {
        void *buffer=merge_legacy_alloc(format_bytes,1,&format_owner,&merge_format_pool);
        if (!buffer) {
            CALL(0x1034fe7fu,void,void *)(owner);
            return MERGE_MEMORY_ERROR;
        }
        if (format==MERGE_NEFX) nefx.preview=buffer;
        else jpeg=buffer;
    }

    struct merge_ca ca={0};
    void *ca_owner=0;
    struct merge_offset position={0,0};
    if (merge_sources[0].position_valid) position=merge_sources[0].position;
    *ca_status=merge_ca_init(&ca,&profile,position,scale,&ca_owner);
    struct merge_post_peer post={0};
#ifdef Z72_PIXEL_MERGE_PEER
    if (allow_post && !stop_requested()) {
        unsigned width=MERGE_WIDTH*scale;
        struct merge_post_config config={.scale=scale,.format=format,.repeated=repeated,
            .correct=ca.rows!=0,.margin=ca.margin,.center_x=ca.center_x,.center_y=ca.center_y,
            .band_bytes=band_bytes,.format_bytes=format_bytes,
            .encoded_bytes=jpeg ? (width>>4)*MERGE_JPEG_MCU_MAX+MERGE_JPEG_BUFFER : 0};
        for (unsigned i=0;i<3;++i) {
            config.black[i]=color.black[i];
            config.gain[i]=color.gain[i];
        }
        if (ca.rows) {
            config.lookup_bytes=MERGE_CA_RADIUS_SIZE*sizeof(*ca.factors)+width*sizeof(*ca.radius_x);
            /* The slave keeps a whole strip before it corrects its rows on both cores. */
            config.ring_bytes=(2*ca.margin+MERGE_ROWS*scale)*ca.stride*sizeof(*ca.rows);
        }
        merge_post_open(&post,&config,stop_requested);
        post.read=merge_post_read_bytes;
        post.accept=merge_post_accept;
        post.read_scratch=raw;
    }
#else
    (void)allow_post;
#endif
    unsigned aligned=merge_tick();
    status=merge_align(count,scale,input,raw,(int *)band,used,stop_requested,progress,&post);
    MERGE_TIME(align,aligned);
    if (!status) status=stop_requested() ? MERGE_CANCELLED : MERGE_OUTPUT_ERROR;
    int file=status==MERGE_OUTPUT_ERROR ? CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0) : -1;

    if (file>=0) {
        if (format==MERGE_NEFX) {
            /* Registration is done. Reuse the band and decoded RAW area for
             * the MakerNote, and the input tail for the temporary directories. */
            _Static_assert(MERGE_WIDTH*MERGE_ROWS*6+MERGE_ROWS*MERGE_RAW_WIDTH*2>=
                           ((NX_NOTE_LIMIT+NEFX_NOTE_GROWTH+1u)&~1u)+NEFX_RESULT_BYTES,
                           "Maximum NEFX MakerNote fits the band and decoded RAW workspace");
            _Static_assert(MERGE_INPUT_BYTES>=MERGE_READ_CHUNK+sizeof(struct nefx_directories),
                           "NEFX directories fit beyond the header copy scratch");
            struct nefx_directories *dirs=(void *)(input+MERGE_READ_CHUNK);
            status=nefx_write_header(file,&merge_sources[0],dirs,&nefx,input,(unsigned char *)band,count,scale,
                                     *ca_status==MERGE_CA_APPLIED,stop_requested);
        } else if (format==MERGE_DNG) {
            adv_lens_names(metadata);
            merge_dng_header(input,scale,&color,metadata);
            status=merge_write(file,input,MERGE_DNG_HEADER) ? 0 : MERGE_OUTPUT_ERROR;
        } else if (jpeg) {
            merge_jpeg_header(jpeg,MERGE_WIDTH*scale,MERGE_HEIGHT*scale,color.orientation,metadata);
            status=merge_jpeg_flush(file,jpeg) ? 0 : MERGE_OUTPUT_ERROR;
        } else {
            unsigned char *const header=merge_tiff_header_buffer;
            merge_tiff_header(header,scale,color.orientation,metadata);
            status=merge_write(file,header,MERGE_HEADER_BYTES) ? 0 : MERGE_OUTPUT_ERROR;
        }

        if (!status) {
            if (keep && !stop_requested()) merge_keep_sources_open(count,input+MERGE_INPUT_BYTES);
            unsigned drain=0;
#ifdef Z72_PIXEL_MERGE_PEER
            struct merge_legacy_peer peer={0};
            if (post.buffer) {
                if (ca.rows) merge_post_upload(merge_post_lookup(post.buffer),ca.factors,
                                               post.buffer->config.lookup_bytes);
                if (jpeg) merge_post_upload(merge_post_format(post.buffer),jpeg,sizeof(*jpeg));
                merge_post_submit(&post,MERGE_POST_INIT,0);
                if (!merge_post_wait(&post)) status=MERGE_POST_RETRY;
                else {
                    if (ca_owner) {
                        drain=ca.margin;
                        CALL(0x1034fe7fu,void,void *)(ca_owner);
                        ca_owner=0;
                        ca.rows=0;
                    }
                    if (jpeg) {
                        CALL(0x1034fe7fu,void,void *)(format_owner);
                        format_owner=0;
                        jpeg=0;
                    }
                }
                if (!status && !merge_inbox_open(&post,format,band_bytes)) status=MERGE_POST_RETRY;
            }
#endif
            unsigned written_rows=0;
            /* The cached path also works during a local retry. Keep the
             * legacy split for lossless images and small pools. */
            if (!status) merge_cache_open(count,assist!=0);
            if (!status && merge_cache.data && assist)
                __atomic_store_n(&assist->state,PS_IDLE,__ATOMIC_RELEASE);
#ifdef Z72_PIXEL_MERGE_PEER
            if (!status && !post.buffer && !merge_cache.data && !stop_requested())
                merge_legacy_peer_open(&peer,stop_requested);
            unsigned lossless=0;
            for (unsigned f=0;f<count;++f) lossless+=!merge_sources[f].packed;
#endif
            for (unsigned y=0;!status &&
                 (y<MERGE_HEIGHT || (post.buffer ? drain>0 : ca.rows && ca.output_rows<ca.height));
                 y+=MERGE_ROWS) {
                if (stop_requested()) {
                    status=MERGE_CANCELLED;
                    break;
                }
                if (merge_cache.data && y<MERGE_HEIGHT) {
                    status=merge_cache_fill(y,count,stop_requested);
                    if (status) break;
                }
#ifdef Z72_PIXEL_MERGE_PEER
                if (post.buffer && y<MERGE_HEIGHT && merge_share_band(y)) {
                    /* Packed input has no decoder state to await. All four
                     * positions can use one bank even without read-ahead.
                     * A compressed strip needs at least two batches. */
                    unsigned inputs=lossless ? MERGE_POST_STREAMS : MERGE_POST_INPUTS;
                    status=merge_post_inputs(&post,file,y,count,inputs,raw,input,&written_rows);
                    if (!status) progress(25+merge_ratio(72*written_rows,MERGE_HEIGHT*scale));
                    continue;
                }
                if (post.buffer && lossless && post.action==MERGE_POST_INPUT) {
                    status=merge_post_write(&post,file,raw,&written_rows);
                    if (status) break;
                }
#endif
                unsigned rows=0;
                if (y<MERGE_HEIGHT) {
                    if (merge_cache.data)
                        status=merge_cached_band(band,y,count,scale,assist,stop_requested);
                    else
#ifdef Z72_PIXEL_MERGE_PEER
                    status=merge_accumulate_with_peer(band,raw,input,y,count,scale,stop_requested,&peer);
#else
                    status=merge_accumulate_band(band,raw,input,y,count,scale,stop_requested,0);
#endif
                    rows=MERGE_ROWS*scale;
                }
                if (status) break;

#ifdef Z72_PIXEL_MERGE_PEER
                if (post.buffer) {
                    _Static_assert(MERGE_ROWS*MERGE_RAW_WIDTH*2>=0x20000u,"Card write bounce fits RAW scratch");
                    /* While the slave renders the previous strip, the master reads,
                     * decodes and accumulates this one in its own buffers. */
                    struct merge_post_pending pending={0};
                    status=merge_post_take(&post,file,raw,&written_rows,&pending);
                    if (status) break;
                    unsigned start=merge_tick();
                    if (rows) merge_post_upload(post.buffer->data,band,band_bytes);
                    else drain=drain>MERGE_ROWS*scale ? drain-MERGE_ROWS*scale : 0;
                    MERGE_TIME(upload,start);
                    merge_post_submit(&post,MERGE_POST_BAND,rows);
                    status=merge_post_flush(&post,file,&pending,&written_rows);
                    if (status) break;
                    progress(25+merge_ratio(72*written_rows,MERGE_HEIGHT*scale));
                    continue;
                }
#endif

                if (ca.rows) rows=merge_ca_band(&ca,band,rows);
                unsigned samples=rows*MERGE_WIDTH*scale;
                unsigned bytes=samples*6;
                if (format==MERGE_NEFX) {
                    nefx_preview_band(&nefx,band,rows,scale,repeated);
                    bytes=nefx_pack_band(band,samples,repeated);
                } else if (format==MERGE_DNG) merge_dng_band(band,samples,repeated);
                else merge_render(band,samples,repeated,color.black,color.gain);

                if (jpeg) status=merge_jpeg_band(file,jpeg,band,rows,stop_requested,0);
                else if (!merge_write(file,band,bytes)) status=MERGE_OUTPUT_ERROR;
                if (!status) {
                    written_rows+=rows;
                    progress(25+merge_ratio(72*written_rows,MERGE_HEIGHT*scale));
                }

                merge_sleep(1);
            }
            merge_cache_close();
#ifdef Z72_PIXEL_MERGE_PEER
            merge_legacy_peer_close(&peer);
            if (!status && post.buffer) {
                status=merge_post_write(&post,file,raw,&written_rows);
                if (!status && written_rows!=MERGE_HEIGHT*scale) status=MERGE_POST_RETRY;
                if (!status) {
                    merge_post_submit(&post,MERGE_POST_FINISH,0);
                    status=merge_post_write(&post,file,raw,&written_rows);
                }
                if (!status && format==MERGE_NEFX) {
                    merge_post_download(nefx.preview,merge_post_format(post.buffer),NEFX_PREVIEW_BYTES);
                    nefx.next_preview_row=post.buffer->reply.preview_rows;
                    nefx.rows=written_rows;
                }
            }
#endif
        }
    }

    merge_close_sources(count);

    if (file>=0) {
        if (!status) progress(98);
        if (!status && jpeg && !post.buffer) {
            if (stop_requested()) status=MERGE_CANCELLED;
            else if (!merge_jpeg_finish(file,jpeg)) status=MERGE_OUTPUT_ERROR;
        }

        if (CALL(0x105be9ddu,z72_u32,int)(file) && !status) status=MERGE_OUTPUT_ERROR;
        if (!status && format==MERGE_NEFX && !nefx_finish_preview(temp,&nefx,scale,stop_requested))
            status=stop_requested() ? MERGE_CANCELLED : MERGE_OUTPUT_ERROR;
        if (!status && stop_requested()) status=MERGE_CANCELLED;
        if (!status) status=merge_commit_output(temp,final);
        if (status) CALL(0x105beb81u,z72_u32,const char *)(temp);

        if (!status) progress(100);
    }
#ifdef Z72_PIXEL_MERGE_PEER
    merge_inbox_close(&post);
#endif
    if (format_owner) CALL(0x1034fe7fu,void,void *)(format_owner);
    if (ca_owner) CALL(0x1034fe7fu,void,void *)(ca_owner);
    CALL(0x1034fe7fu,void,void *)(owner);
    return status;
}

unsigned merge_write_image(const z72_u32 *ids,unsigned count,int (*stop_requested)(void),
                           unsigned *ca_status,unsigned *used,unsigned format,void (*progress)(unsigned),
                           ps_assist *assist)
{
    unsigned status=merge_write_image_mode(ids,count,stop_requested,ca_status,used,format,progress,1,assist);
    if (status==MERGE_POST_RETRY) {
        if (stop_requested()) return MERGE_CANCELLED;
#ifdef Z72_PIXEL_MERGE_PEER
        z72_pixel_merge_peer_retry();
#endif
        return merge_write_image_mode(ids,count,stop_requested,ca_status,used,format,progress,0,assist);
    }
    return status;
}
