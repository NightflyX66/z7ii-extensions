/* SPDX-License-Identifier: MIT */
/* This product includes DNG technology under license by Adobe. */
/*
 * Camera glue for ps_core (core/ps_core.h): the "DNG advanced" output formats.
 *
 * Included by output.c after the legacy writers, like nefx.h/dng.h/jpeg.h, so it can use
 * the static NEF reader (merge_read_lossless, merge_sources, merge_codes) and the static
 * output helpers (merge_write, merge_output_paths) without changing them.
 *
 *   ps_source  NEF rows through the same nx/card calls as merge_read_band (output.c).
 *              Packed 14-bit: random access by row. Lossless: the sequential decoder plus a
 *              checkpoint of its state every ADV_CHECKPOINT_ROWS rows, so the core's
 *              overlapping band reads restart from the nearest checkpoint instead of the
 *              strip start.
 *   ps_sink    core/ps_dng.c streaming writer -> merge_write (same file calls as the legacy
 *              writers: create 0x105beb2b, write 0x105bea79, close 0x105be9dd, rename
 *              0x105beb5b, delete 0x105beb81).
 *   ps_hal     merge_tick (ms) for ticks, stop_requested for cancel, the worker's progress
 *              callback, merge_sleep(1) to yield.
 *   arena      0x1034fe31(bytes, pool): pool 0, else pool 1, as movie_slow_shutter_frames.h
 *              and movie_raw/record.c allocate their large buffers. The module's own image
 *              and BSS (about 6.6 MB of the full build) live in the 16 MiB pool 0, which
 *              leaves less than the smallest adaptive arena there (EMULATION_Z7II.md, boot
 *              test). The band height is chosen from a ladder so that ps_job_memory fits
 *              what the pool reports, leaving headroom.
 *
 * No float, no runtime '/' or '%': ratios use merge_ratio (shift-subtract, output.c).
 */
#include "core/ps_core.h"
#include "core/ps_dng.h"
#include "core/ps_lens.h"

enum {
    ADV_CHECKPOINTS=MERGE_CHECKPOINTS,
    ADV_READ_ROWS=MERGE_ROWS+MERGE_HALO,     /* packed rows per read: fits MERGE_INPUT_BYTES */
    ADV_SLEEP_ROWS=128,                      /* decoded rows between merge_sleep(1)          */
    ADV_POOL_RESERVE=0x200000u,              /* headroom left in pool 0, as movie_slow_shutter */
    ADV_WHITE=PS_Z7II_WHITE                  /* measured clip level, core/ps_core.h          */
};
_Static_assert(ADV_READ_ROWS*MERGE_ROW_BYTES<=MERGE_INPUT_BYTES,"Packed rows fit the input buffer");

/* Output band heights tried in order (0 = ps_core default, 64 rows). Smaller bands need
 * less memory but re-read more halo rows per band (see CAMERA_INTEGRATION.md). */
static const unsigned short adv_band_ladder[]={0,32,16,8};

/* Keep a cursor per reader across the short reads of alignment and
 * packed peer requests. Only the master worker touches the actual files. */
struct adv_stream {
    struct merge_source *source;
    z72_u32 file[10];
    unsigned next;
};

struct adv_context {
    unsigned count,status,decoded;
    unsigned aligning;
    struct adv_stream local;
    unsigned char *input;                     /* MERGE_INPUT_BYTES, 64-byte aligned         */
    struct merge_lossless *checkpoints;       /* count * ADV_CHECKPOINTS (lossless only)    */
    unsigned short valid[PIXEL_MAX_SHOTS];    /* checkpoints recorded per frame            */
    struct merge_reader reader;
    int (*stop_requested)(void);
    void (*progress)(unsigned);
    ps_dng_writer dng;
    int file;
#ifdef Z72_PIXEL_MERGE_PEER
    struct merge_stream_peer peer;
    struct adv_stream remote;
    uint16_t *peer_scratch;
    unsigned next_y,peer_failed;
    struct merge_lossless initial[PIXEL_MAX_SHOTS];
#endif
};

/* One merge worker (job.c): keep the large structures off the native task stack. */
static struct adv_context adv;
static ps_dng_meta adv_meta;
static ps_job adv_job;
static ps_frame_info adv_info[PIXEL_MAX_SHOTS];
static ps_params adv_params;

static int adv_close_stream(struct adv_stream *stream)
{
    if (!stream->source) return 1;
    int shared=stream->source->open;
    stream->source=0;
    return shared || nx_close(stream->file);
}

static z72_u32 *adv_file(struct adv_stream *stream,struct merge_source *source)
{
    if (stream->source!=source) {
        if (!adv_close_stream(stream)) return 0;
        if (!source->open && !card_open(stream->file,source->path)) return 0;
        stream->source=source;
    }
    return source->open ? source->file : stream->file;
}

static unsigned adv_packed_rows(struct merge_source *source,z72_u32 *file,unsigned char *input,
                                unsigned short *pixels,unsigned row,unsigned rows,int sequential)
{
    if (!sequential && !nx_seek(file,source->strip+row*MERGE_ROW_BYTES)) return MERGE_FILE_ERROR;
    while (rows) {
        unsigned n=rows>ADV_READ_ROWS ? ADV_READ_ROWS : rows;
        if (!nx_read_current(file,input,n*MERGE_ROW_BYTES)) return MERGE_FILE_ERROR;
        nx_unpack_packed(pixels,input,n);
        pixels+=n*MERGE_RAW_WIDTH;
        rows-=n;
    }
    return 0;
}

static unsigned adv_lossless_rows(struct adv_context *adv,unsigned frame,z72_u32 *file,
                                  unsigned short *pixels,unsigned row,unsigned rows)
{
    struct merge_source *source=&merge_sources[frame];
    struct merge_lossless *state=&source->compressed;
    struct merge_lossless *checkpoints=adv->checkpoints+frame*ADV_CHECKPOINTS;
    struct merge_card_bytes card={file,0};
    struct merge_byte_source bytes={&card,merge_card_read_bytes};
    return merge_decode_at(&adv->reader,state,checkpoints,&adv->valid[frame],&merge_codes,pixels,row,rows,bytes);
}

static unsigned adv_decode(struct adv_context *adv,unsigned frame,unsigned row,unsigned rows,
                           unsigned short *pixels)
{
    struct merge_source *source=&merge_sources[frame];
    struct adv_stream *stream=&adv->local;
#ifdef Z72_PIXEL_MERGE_PEER
    /* During the merge only one extra source handle is needed, even for
     * 32 shots. The two streams never hold the same NEF: it would be open
     * twice, or its single pre-opened cursor would move under the other. */
    if ((adv->remote.source==source || (!adv->aligning && !source->open)) &&
        !adv_close_stream(&adv->remote)) return MERGE_FILE_ERROR;
#endif
    int sequential=stream->source==source && stream->next==row;
    z72_u32 *file=adv_file(stream,source);
    if (!file) return MERGE_FILE_ERROR;
    unsigned status=MERGE_FILE_ERROR;
    if (!file[7] && file[6]==source->size) {
        /* Lossless refills use absolute offsets. Discard the unread bytes
         * when switching files or restarting from a checkpoint. */
        if (!sequential) adv->reader=(struct merge_reader){adv->input,0,0};
        status=source->packed ? adv_packed_rows(source,file,adv->input,pixels,row,rows,sequential) :
            adv_lossless_rows(adv,frame,file,pixels,row,rows);
        stream->next=row+rows;
    }
    if (!adv->aligning && !adv_close_stream(stream) && !status) status=MERGE_FILE_ERROR;
    adv->decoded+=rows;
    if (adv->decoded>=ADV_SLEEP_ROWS) {
        adv->decoded=0;
        merge_sleep(1);
    }
    return status;
}

/* ps_source.read_rows: rows outside the strip replicate the edge row of the same parity. */
static int adv_read_rows(void *ctx,unsigned frame,int y0,unsigned rows,uint16_t *dst)
{
    struct adv_context *adv=ctx;
    if (frame>=adv->count || !dst || rows>(unsigned)MERGE_RAW_HEIGHT*4u) return -1;
    const int height=MERGE_RAW_HEIGHT;
    int lo=y0<0 ? 0 : y0,hi=y0+(int)rows;
    if (hi>height) hi=height;
    unsigned status=0;
    if (lo<hi)
        status=adv_decode(adv,frame,(unsigned)lo,(unsigned)(hi-lo),
                          dst+(unsigned)(lo-y0)*MERGE_RAW_WIDTH);
    for (unsigned i=0;!status && i<rows;++i) {
        int y=y0+(int)i;
        if (y>=0 && y<height) continue;
        int source=y<0 ? (y&1) : ((height-1)&1)==(y&1) ? height-1 : height-2;
        unsigned short *row=dst+i*MERGE_RAW_WIDTH;
        if (source>=lo && source<hi)
            __aeabi_memcpy4(row,dst+(unsigned)(source-y0)*MERGE_RAW_WIDTH,MERGE_RAW_WIDTH*2);
        else status=adv_decode(adv,frame,(unsigned)source,1,row);
    }
    if (status) {
        if (!adv->status) adv->status=status;
        return -1;
    }
    return 0;
}

static int adv_write(void *ctx,const void *data,uint32_t bytes)
{
    struct adv_context *adv=ctx;
    return merge_write(adv->file,data,bytes) ? 0 : -1;
}

#ifdef Z72_PIXEL_MERGE_PEER
enum { ADV_PEER_SCRATCH=8*MERGE_RAW_WIDTH*2, ADV_RETRY_LOCAL=MERGE_SERIES_ERROR+2 };

static int adv_write_rows(void *ctx,uint32_t y0,uint32_t rows,const uint16_t *rgb)
{
    struct adv_context *adv=ctx;
    (void)y0;
    return ps_dng_rows(&adv->dng,rgb,rows);
}

static int adv_peer_bytes(void *ctx,unsigned frame,unsigned offset,void *dst,unsigned bytes)
{
    struct adv_context *adv=ctx;
    struct merge_source *source=&merge_sources[frame];
    struct adv_stream *stream=&adv->remote;
    if (adv->local.source==source && !adv_close_stream(&adv->local)) {
        adv->status=MERGE_FILE_ERROR;
        return -1;
    }
    int sequential=stream->source==source && stream->next==offset;
    z72_u32 *file=adv_file(stream,source);
    int ok=file && !file[7] && file[6]==source->size &&
        offset<=source->size && bytes<=source->size-offset &&
        merge_read_input(file,sequential,offset,dst,bytes);
    stream->next=offset+bytes;
    /* The next chunk of a single request is usually contiguous. The
     * cursor is closed on a source change, a local read or final cleanup. */
    if (!ok) adv->status=MERGE_FILE_ERROR;
    return ok ? 0 : -1;
}

static int adv_peer_packed(void *ctx,unsigned frame,unsigned y,unsigned rows,void *dst)
{
    return adv_peer_bytes(ctx,frame,merge_sources[frame].strip+y*MERGE_ROW_BYTES,dst,rows*MERGE_ROW_BYTES);
}

static int adv_pump_peer(struct adv_context *adv)
{
    if (adv->peer_failed || adv->stop_requested()) return -1;
    if (merge_stream_service(&adv->peer,&adv_job,adv_write_rows,adv_peer_packed,adv_peer_bytes,adv->peer_scratch,
                             ADV_PEER_SCRATCH,&adv->next_y)) {
        adv->peer_failed=1;
        return -1;
    }
    int done=merge_stream_done(&adv->peer);
    if (done<0) adv->peer_failed=1;
    return done;
}

static int adv_wait_peer(struct adv_context *adv)
{
    int done;
    while (!(done=adv_pump_peer(adv))) merge_sleep(1);
    return done<0;
}
#endif

static int adv_emit_rows(void *ctx,uint32_t y0,uint32_t rows,const uint16_t *rgb)
{
    struct adv_context *adv=ctx;
#ifdef Z72_PIXEL_MERGE_PEER
    if (adv->peer.buffer) {
        while (adv->next_y<y0) {
            if (adv_pump_peer(adv) && adv->next_y<y0) {
                adv->peer_failed=1;
                return -1;
            }
            if (adv->next_y<y0) merge_sleep(1);
        }
        if (adv->next_y!=y0 || ps_dng_rows(&adv->dng,rgb,rows)) return -1;
        adv->next_y+=rows;
        return 0;
    }
#endif
    (void)y0;
    return ps_dng_rows(&adv->dng,rgb,rows);
}

static uint32_t adv_ticks_us(void *ctx) { (void)ctx; return merge_tick()*1000u; }
static int adv_cancelled(void *ctx)
{
    struct adv_context *adv=ctx;
#ifdef Z72_PIXEL_MERGE_PEER
    if (adv->peer_failed) return 1;
#endif
    return adv->stop_requested();
}

static void adv_yield(void *ctx)
{
#ifdef Z72_PIXEL_MERGE_PEER
    struct adv_context *adv=ctx;
    if (adv->peer.buffer) adv_pump_peer(adv);
#else
    (void)ctx;
#endif
    merge_sleep(1);
}

/* Core permille: alignment 0..400, merge 400..1000. The menu shows "Aligning frames"
 * below 25 % and "Merging and writing" from 25 % to 97 %, as for the legacy merge. */
static void adv_progress(void *ctx,unsigned permille)
{
    struct adv_context *adv=ctx;
    if (permille>1000) permille=1000;
    unsigned percent=permille<400 ? 5+merge_ratio(permille,20) : 25+merge_ratio((permille-400)*72,600);
    adv->progress(percent);
}

/* Pool room, using the same query as movie_slow_shutter_frames.h and movie_raw/record.c:
 * WORD(0xb1f7cbac + 20 * pool) is the pool id, 0x10104788(id,info) returns 0 on success with
 * info[1] nonzero when unusable, info[2] free bytes and info[3] the largest block. `block`
 * must fit the largest block and `total` (block plus other buffers) the free bytes, with
 * ADV_POOL_RESERVE left over. When the query is unavailable, pool 0 returns 1 (the
 * allocation decides, as before) and pool 1 returns 0 (not tried). */
enum { ADV_POOLS=2 };
static int adv_pool_fits(unsigned pool,z72_u32 block,z72_u32 total)
{
    const z72_u32 id=WORD(0xb1f7cbacu+20u*pool);
    z72_u32 info[4];
    if ((int)id<=0 || CALL(0x10104788u,int,z72_u32,z72_u32 *)(id,info)) return !pool;
    return !info[1] && info[3]>=block && info[2]>=total && info[2]-total>=ADV_POOL_RESERVE;
}

/* nx_alloc for a given pool: 64-byte aligned, the owner is freed with 0x1034fe7f. */
static unsigned char *adv_alloc(z72_u32 bytes,unsigned pool,void **owner)
{
    *owner=CALL(0x1034fe31u,void *,z72_u32,z72_u32)(bytes+63u,pool);
    if (!*owner) return 0;
    return (unsigned char *)(((__UINTPTR_TYPE__)*owner+63u)&~(__UINTPTR_TYPE__)63u);
}

/* Frame geometry only: all that ps_job_memory reads (the reference frame's raw size and
 * active area), so the arena size is known before any NEF is opened. */
static void adv_geometry_info(unsigned count)
{
    for (unsigned i=0;i<count;++i) {
        ps_frame_info *info=&adv_info[i];
        CALL(0x10361035u,void,void *,z72_u32)(info,sizeof(*info));
        info->raw_width=MERGE_RAW_WIDTH;
        info->raw_height=MERGE_RAW_HEIGHT;
        info->left=MERGE_LEFT;
        info->top=MERGE_TOP;
        info->width=MERGE_WIDTH;
        info->height=MERGE_HEIGHT;
        info->white=ADV_WHITE;
    }
}

/* Memory pre-flight, run before any card access (merge_write_image): the smallest arena
 * merge_write_advanced can try (every ladder band, without motion pairs) and the glue
 * buffers for an all-lossless series (input buffer and decoder checkpoints; the DNG header,
 * a few KiB, is left to the later checks) must fit, both in pool 0 or the glue in pool 0
 * and the arena in pool 1, each pool with ADV_POOL_RESERVE to spare. Returns nonzero when
 * the merge cannot run; merge_write_advanced still checks every allocation. */
static int adv_preflight(unsigned count,unsigned format)
{
    const unsigned scale=count>=16 ? 2u : 1u;
    ps_params_default(&adv_params,format==MERGE_DNG_FAST ? PS_ALG_FAST : PS_ALG_ADAPTIVE,scale);
    adv_params.motion_pairs=0;
    adv_geometry_info(count);
    size_t least=0;
    for (unsigned i=0;i<sizeof(adv_band_ladder)/sizeof(*adv_band_ladder);++i) {
        adv_params.band_rows=adv_band_ladder[i];
        size_t need=ps_job_memory(&adv_params,count,adv_info);
        if (need && (!least || need<least)) least=need;
    }
    if (!least || least>0x7fffffffu) return 1;
    const z72_u32 glue=MERGE_INPUT_BYTES+count*ADV_CHECKPOINTS*(z72_u32)sizeof(struct merge_lossless);
    const z72_u32 block=(z72_u32)least+63u;
    return !(adv_pool_fits(0,block,block+glue) || (adv_pool_fits(0,glue,glue) && adv_pool_fits(1,block,block)));
}

static const char *adv_value_text(const struct merge_metadata_value *value)
{
    return value->size>1 && !value->data[value->size-1] ? (const char *)value->data : 0;
}

static const char *adv_text(const struct merge_metadata *metadata,unsigned field)
{
    return adv_value_text(&metadata->fields[field]);
}

static ps_urational adv_urational(const struct merge_metadata *metadata,unsigned field)
{
    const struct merge_metadata_value *value=&metadata->fields[field];
    if (value->size!=8) return (ps_urational){0,1};
    return (ps_urational){nx_u32(value->data),nx_u32(value->data+4)};
}

static unsigned adv_short(const struct merge_metadata *metadata,unsigned field)
{
    const struct merge_metadata_value *value=&metadata->fields[field];
    return value->size==2 ? nx_u16(value->data) : 0;
}

static void adv_dng_meta(ps_dng_meta *meta,unsigned format,unsigned count,unsigned scale,
                         const struct merge_color *color,const struct merge_metadata *metadata)
{
    /* Same matrix as the legacy dng.h: D65, XYZ -> camera, /10000, from LibRaw's adobe_coeff
     * Nikon "Z 7" prefix entry, which LibRaw uses for the Z 7II ("NIKON Z 7_2"). */
    static const short matrix[]={13705,-6004,-1400,-5464,13568,2062,-940,1706,7618};
    /* 10000/sqrt(frames per output sample), for frames/scale^2 = 4, 8 (and 16, 32 at x1). */
    static const unsigned short noise[]={5000,3536,2500,1768};
    CALL(0x10361035u,void,void *,z72_u32)(meta,sizeof(*meta));
    meta->width=MERGE_WIDTH*scale;
    meta->height=MERGE_HEIGHT*scale;
    meta->orientation=(uint8_t)color->orientation;
    meta->make=adv_text(metadata,META_MAKE);
    if (!meta->make) meta->make="NIKON CORPORATION";
    meta->model=adv_text(metadata,META_MODEL);
    if (!meta->model) meta->model="NIKON Z 7_2";
    meta->unique_model="Nikon Z 7II";
    meta->software=format==MERGE_DNG_FAST ? (scale==2 ? "z7ii-extensions ps_core fast x2" :
                                                         "z7ii-extensions ps_core fast x1") :
                                            (scale==2 ? "z7ii-extensions ps_core adaptive x2" :
                                                         "z7ii-extensions ps_core adaptive x1");
    meta->datetime=adv_text(metadata,META_DATE);
    meta->subsec=adv_text(metadata,META_SUBSECOND);
    meta->offset_time=adv_text(metadata,META_TIME_ZONE);
    meta->lens_make=adv_text(metadata,META_LENS_MAKE);
    meta->lens_model=adv_text(metadata,META_LENS_MODEL);
    meta->profile_name="z7ii-pixelshift linear";
    meta->exposure_time=adv_urational(metadata,META_EXPOSURE);
    meta->fnumber=adv_urational(metadata,META_APERTURE);
    meta->focal_length=adv_urational(metadata,META_FOCAL);
    meta->iso=(uint16_t)adv_short(metadata,META_ISO);
    meta->exposure_program=(uint16_t)adv_short(metadata,META_PROGRAM);
    ps_urational bias=adv_urational(metadata,META_COMPENSATION);
    meta->exposure_bias=bias.d ? (ps_srational){(int32_t)bias.n,(int32_t)bias.d} : (ps_srational){0,1};
    for (unsigned i=0;i<9;++i) meta->color_matrix1[i]=(ps_srational){matrix[i],10000};
    meta->illuminant1=21;
    /* AsShotNeutral = green multiplier / channel multiplier, as the legacy dng.h. */
    for (unsigned c=0;c<3;++c) meta->as_shot_neutral[c]=(ps_urational){color->wb[1],color->wb[c]};
    meta->baseline_exposure=(ps_srational){0,1};
    unsigned per_sample=scale==2 ? count>>2 : count;
    unsigned index=per_sample>=32 ? 3 : per_sample>=16 ? 2 : per_sample>=8 ? 1 : 0;
    meta->baseline_noise=(ps_urational){noise[index],10000};
    meta->baseline_sharpness=(ps_urational){1,1};
    /* Extra NEF tags (metadata.h merge_extra, read with the first frame). */
    meta->image_description=adv_value_text(&merge_extra[META_X_DESCRIPTION]);
    meta->artist=adv_value_text(&merge_extra[META_X_ARTIST]);
    meta->copyright=adv_value_text(&merge_extra[META_X_COPYRIGHT]);
    meta->body_serial=adv_value_text(&merge_extra[META_X_BODY_SERIAL]);
    meta->lens_serial=adv_value_text(&merge_extra[META_X_LENS_SERIAL]);
    const struct merge_metadata_value *spec=&merge_extra[META_X_LENS_SPEC];
    if (spec->size==32) {
        for (unsigned i=0;i<4;++i)
            meta->lens_spec[i]=(ps_urational){nx_u32(spec->data+8*i),nx_u32(spec->data+8*i+4)};
        meta->has_lens_spec=1;
    }
    /* Lens table (core/ps_lens.h): matched by the Exif LensModel, checked against the Exif
     * FocalLength and ExifIFD FNumber. The MakerNote LensData LensID is not read in camera
     * (encrypted block, LENS_METADATA.md), so 0 is passed. Sets the normalised names,
     * LensSpecification, drops a constant lens serial and adds OpcodeList3: vignetting and
     * distortion from the first frame's own NEFInfo coefficients (metadata.h
     * merge_lens_shot) when present, from the table otherwise. */
    ps_lens_apply_shot(ps_lens_find(meta->lens_model,0,meta->focal_length,meta->fnumber),
                       &merge_lens_shot,meta);
}

/* Legacy DNG (dng.h): only the normalised LensMake/LensModel of a lens in the table. */
static void adv_lens_names(struct merge_metadata *metadata)
{
    const ps_lens_entry *lens=ps_lens_find(adv_text(metadata,META_LENS_MODEL),0,
                                           adv_urational(metadata,META_FOCAL),
                                           adv_urational(metadata,META_APERTURE));
    if (!lens) return;
    const char *names[2]={lens->make,lens->model};
    for (unsigned k=0;k<2;++k) {
        struct merge_metadata_value *field=&metadata->fields[k ? META_LENS_MODEL : META_LENS_MAKE];
        unsigned n=0;
        while (n<sizeof(field->data)-1u && names[k][n]) { field->data[n]=(unsigned char)names[k][n]; ++n; }
        field->data[n]=0;
        field->size=(unsigned char)(n+1u);
    }
}

static void adv_frame_info(unsigned count,const struct merge_color *color,
                           const struct merge_metadata *metadata)
{
    ps_urational exposure=adv_urational(metadata,META_EXPOSURE);
    for (unsigned i=0;i<count;++i) {
        ps_frame_info *info=&adv_info[i];
        const struct merge_source *source=&merge_sources[i];
        CALL(0x10361035u,void,void *,z72_u32)(info,sizeof(*info));
        info->raw_width=MERGE_RAW_WIDTH;
        info->raw_height=MERGE_RAW_HEIGHT;
        info->left=MERGE_LEFT;
        info->top=MERGE_TOP;
        info->width=MERGE_WIDTH;
        info->height=MERGE_HEIGHT;
        /* merge_prepare checked that every frame has the first frame's R, mean G and B black
         * levels, ISO and exposure time; the first frame's values are used for all frames. */
        for (unsigned c=0;c<4;++c) info->black[c]=(uint16_t)color->black4[c];
        info->white=ADV_WHITE;
        /* Multipliers relative to green, Q10 (merge_read_note checked wb <= 4 * green). */
        info->wb_q10[0]=merge_ratio(color->wb[0]*1024u,color->wb[1]);
        info->wb_q10[1]=info->wb_q10[2]=1024;
        info->wb_q10[3]=merge_ratio(color->wb[2]*1024u,color->wb[1]);
        info->iso=adv_short(metadata,META_ISO);
        info->exposure_num=exposure.n;
        info->exposure_den=exposure.d;
        /* Sixteenths of a raw pixel (merge_position_axis) to Q8. */
        info->recorded_dx_q8=source->position.x*16;
        info->recorded_dy_q8=source->position.y*16;
        info->recorded_valid=(uint8_t)source->position_valid;
        info->orientation=(uint8_t)color->orientation;
    }
}

/* Nominal displacement from the legacy plan (merge_nominal), replaced by the recorded IBIS
 * position when both are valid and within 1 raw px of nominal, as merge_align does. */
static void adv_initial_guess(unsigned count,unsigned scale)
{
    const struct merge_source *first=&merge_sources[0];
    for (unsigned i=0;i<count;++i) {
        struct merge_alignment plan=merge_nominal(i,scale);
        struct merge_offset nominal=merge_nominal_offset(&plan),initial=nominal;
        if (i && first->position_valid && merge_sources[i].position_valid) {
            struct merge_offset recorded={merge_sources[i].position.x-first->position.x,
                                          merge_sources[i].position.y-first->position.y};
            if (merge_near(recorded,nominal,2*MERGE_SHIFT_LIMIT)) initial=recorded;
        }
        if (!i) initial=(struct merge_offset){0,0};
        adv_job.init_dx_q8[i]=initial.x*16;
        adv_job.init_dy_q8[i]=initial.y*16;
    }
}

static unsigned adv_status(int rc,const struct adv_context *adv)
{
    switch (rc) {
    case PS_OK: return 0;
    case PS_ERR_MEMORY: return MERGE_MEMORY_ERROR;
    case PS_ERR_CANCELLED: return MERGE_CANCELLED;
    case PS_ERR_READ: return adv->status ? adv->status : MERGE_FILE_ERROR;
    case PS_ERR_WRITE: return MERGE_OUTPUT_ERROR;
    case PS_ERR_ALIGN: return MERGE_ALIGN_ERROR;
    default: return MERGE_LAYOUT_ERROR;
    }
}

static unsigned merge_write_advanced_mode(unsigned count,unsigned format,const struct merge_color *color,
                                     const struct merge_metadata *metadata,const char *temp,
                                     const char *final,int (*stop_requested)(void),
                                     void (*progress)(unsigned),unsigned *used,int allow_stream,ps_assist *assist)
{
    const unsigned scale=count>=16 ? 2u : 1u;
    const enum ps_algorithm algorithm=format==MERGE_DNG_FAST ? PS_ALG_FAST : PS_ALG_ADAPTIVE;
    CALL(0x10361035u,void,void *,z72_u32)(&adv,sizeof(adv));
    adv.count=count;
    adv.stop_requested=stop_requested;
    adv.progress=progress;
    adv.file=-1;

    unsigned lossless=0;
    for (unsigned i=0;i<count;++i) lossless+=!merge_sources[i].packed;
    adv_frame_info(count,color,metadata);
    ps_dng_meta *meta=&adv_meta;
    adv_dng_meta(meta,format,count,scale,color,metadata);
    const z72_u32 header_bytes=ps_dng_header_bytes(meta);
    if (!header_bytes) return MERGE_LAYOUT_ERROR;

    /* Glue buffers: NEF input, lossless checkpoints, DNG header scratch. */
    const z72_u32 checkpoint_bytes=lossless ? count*ADV_CHECKPOINTS*sizeof(struct merge_lossless) : 0;
    const z72_u32 input_offset=0,checkpoint_offset=MERGE_INPUT_BYTES;
    const z72_u32 header_offset=(checkpoint_offset+checkpoint_bytes+63u)&~63u;
    void *glue_owner;
    unsigned char *glue=nx_alloc(header_offset+header_bytes,&glue_owner);
    if (!glue) return MERGE_MEMORY_ERROR;
    adv.input=glue+input_offset;
    adv.checkpoints=lossless ? (struct merge_lossless *)(glue+checkpoint_offset) : 0;
    for (unsigned i=0;i<count;++i) {
        if (merge_sources[i].packed) continue;
        adv.checkpoints[i*ADV_CHECKPOINTS]=merge_sources[i].compressed;  /* row 0 */
        adv.valid[i]=1;
    }
    merge_huffman(&merge_codes);

    void *arena_owner=0,*peer_owner=0;
    unsigned char *arena_base=0;
    size_t arena_bytes=0;
    ps_arena arena;
    ps_params_default(&adv_params,algorithm,scale);
    CALL(0x10361035u,void,void *,z72_u32)(&adv_job,sizeof(adv_job));
    adv_job.params=&adv_params;
    adv_job.frames=count;
    adv_job.info=adv_info;
    adv_initial_guess(count,scale);
    adv_job.source=(ps_source){&adv,adv_read_rows};
    adv_job.sink=(ps_sink){&adv,adv_emit_rows,0};
    adv_job.hal=(ps_hal){&adv,adv_ticks_us,adv_cancelled,adv_progress,adv_yield};
    adv_job.arena=&arena;
    adv_job.reuse_rows=1;
    adv_job.assist=assist;

    unsigned status=stop_requested() ? MERGE_CANCELLED : adv_status(ps_job_prepare(&adv_job),&adv);
    if (!status && (adv_job.out_width!=meta->width || adv_job.out_height!=meta->height))
        status=MERGE_LAYOUT_ERROR;

    unsigned dual=0;
#ifdef Z72_PIXEL_MERGE_PEER
    uint32_t packed_frames=0;
    if (!status && allow_stream && merge_stream_available()) {
        if (adv_pool_fits(1,ADV_PEER_SCRATCH+63u,ADV_PEER_SCRATCH+63u))
            adv.peer_scratch=(void *)adv_alloc(ADV_PEER_SCRATCH,1,&peer_owner);
        if (!adv.peer_scratch) adv.peer_scratch=nx_alloc(ADV_PEER_SCRATCH,&peer_owner);
        dual=adv.peer_scratch!=0;
        for (unsigned i=0;i<count;++i) {
            if (merge_sources[i].packed) packed_frames|=1u<<i;
            adv.initial[i]=merge_sources[i].compressed;
        }
    }
#else
    (void)allow_stream;
#endif
    /* Find a band size and motion plan that fit both arenas. If the peer
     * cannot reserve one, retry the existing master arena ladder. */
    for (int stream=(int)dual;stream>=0 && !arena_base && !status;--stream) {
        for (unsigned pass=0;pass<2 && !arena_base && !status;++pass) {
            adv_params.motion_pairs=(unsigned char)!pass;
            for (unsigned i=0;i<sizeof(adv_band_ladder)/sizeof(*adv_band_ladder) && !arena_base && !status;++i) {
                if (stop_requested()) { status=MERGE_CANCELLED; break; }
                adv_params.band_rows=adv_band_ladder[i];
                size_t need=ps_job_memory(&adv_params,count,adv_info);
                if (!need || need>0x7fffffffu) continue;
                for (unsigned pool=0;pool<ADV_POOLS && !arena_base;++pool) {
                    if (!adv_pool_fits(pool,(z72_u32)need+63u,(z72_u32)need+63u)) continue;
                    arena_base=adv_alloc((z72_u32)need,pool,&arena_owner);
                }
                if (!arena_base) continue;
#ifdef Z72_PIXEL_MERGE_PEER
                if (stream) {
                    adv_job.align_mask=0x55555555u;
                    if (merge_stream_open(&adv.peer,(uint32_t)need,&adv_job,packed_frames,adv.initial))
                        adv_job.band_step=2;
                    else {
                        adv_job.align_mask=0;
                        CALL(0x1034fe7fu,void,void *)(arena_owner);
                        arena_base=0;
                        continue;
                    }
                }
#endif
                arena_bytes=need;
            }
        }
    }
    if (!arena_base) {
        if (peer_owner) CALL(0x1034fe7fu,void,void *)(peer_owner);
        CALL(0x1034fe7fu,void,void *)(glue_owner);
        return status ? status : MERGE_MEMORY_ERROR;
    }
    ps_arena_init(&arena,arena_base,arena_bytes);

    /* Keep up to MERGE_KEEP_OPEN handles open, as the legacy band reader does. */
    if (!status && count<=MERGE_KEEP_OPEN) {
        for (unsigned i=0;i<count;++i) {
            struct merge_source *source=&merge_sources[i];
            if (!card_open(source->file,source->path)) {
                merge_close_sources(i+1);
                break;
            }
            source->open=1;
        }
    }
    /* Pass 1 before the output file exists: a failed alignment leaves nothing on the card.
     * PS_ERR_ALIGN (no frame aligned) fails with MERGE_ALIGN_ERROR instead of saving the
     * reference frame alone as a merge. With some frames aligned the merge is saved and
     * *used < count makes the menu show a distinct warning. */
    if (!status) {
        adv.aligning=1;
#ifdef Z72_PIXEL_MERGE_PEER
        if (adv.peer.buffer) {
            merge_stream_align(&adv.peer);
            int result=ps_align(&adv_job);
            if (result!=PS_OK && result!=PS_ERR_ALIGN) status=adv_status(result,&adv);
            else if (adv_wait_peer(&adv) || !merge_stream_join_alignment(&adv.peer,&adv_job)) {
                adv.peer_failed=1;
                status=MERGE_OUTPUT_ERROR;
            } else if (adv_job.frames_aligned<2) status=MERGE_ALIGN_ERROR;
        } else
#endif
        status=adv_status(ps_align(&adv_job),&adv);
        adv.aligning=0;
        if (!adv_close_stream(&adv.local) && !status) status=MERGE_FILE_ERROR;
#ifdef Z72_PIXEL_MERGE_PEER
        if (!adv_close_stream(&adv.remote) && !status) status=MERGE_FILE_ERROR;
#endif
        *used=adv_job.frames_aligned;
    }

    if (!status) {
        adv.file=CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0);
        if (adv.file<0) status=MERGE_OUTPUT_ERROR;
    }
    if (!status) {
        adv.dng=(ps_dng_writer){adv_write,&adv,0,0,0,0};
        status=ps_dng_begin(&adv.dng,meta,glue+header_offset) ? MERGE_OUTPUT_ERROR : 0;
    }
    if (!status) {
#ifdef Z72_PIXEL_MERGE_PEER
        if (adv.peer.buffer) merge_stream_start(&adv.peer);
#endif
        status=adv_status(ps_merge(&adv_job),&adv);
#ifdef Z72_PIXEL_MERGE_PEER
        if (!status && adv.peer.buffer && (adv_wait_peer(&adv) || adv.next_y!=meta->height)) {
            adv.peer_failed=1;
            status=MERGE_OUTPUT_ERROR;
        }
#endif
    }
    if (!status && ps_dng_end(&adv.dng)) status=MERGE_OUTPUT_ERROR;

#ifdef Z72_PIXEL_MERGE_PEER
    if (!adv_close_stream(&adv.remote)) {
        adv.status=MERGE_FILE_ERROR;
        if (!status) status=adv.status;
    }
    int retry=adv.peer_failed && !stop_requested() && !adv.status;
    merge_stream_close(&adv.peer);
    if (retry) {
        for (unsigned i=0;i<count;++i)
            if (!merge_sources[i].packed) merge_sources[i].compressed=adv.checkpoints[i*ADV_CHECKPOINTS];
        status=ADV_RETRY_LOCAL;
    }
#endif
    merge_close_sources(count);
    if (peer_owner) CALL(0x1034fe7fu,void,void *)(peer_owner);
    CALL(0x1034fe7fu,void,void *)(arena_owner);
    CALL(0x1034fe7fu,void,void *)(glue_owner);

    if (adv.file>=0) {
        if (!status) progress(98);
        if (CALL(0x105be9ddu,z72_u32,int)(adv.file) && !status) status=MERGE_OUTPUT_ERROR;
        if (!status && stop_requested()) status=MERGE_CANCELLED;
        if (!status) status=merge_commit_output(temp,final);
        if (status) CALL(0x105beb81u,z72_u32,const char *)(temp);
        if (!status) progress(100);
    }
    return status;
}

static unsigned merge_write_advanced(unsigned count,unsigned format,const struct merge_color *color,
                                    const struct merge_metadata *metadata,const char *temp,const char *final,
                                    int (*stop_requested)(void),void (*progress)(unsigned),unsigned *used,
                                    ps_assist *assist)
{
    unsigned status=merge_write_advanced_mode(count,format,color,metadata,temp,final,stop_requested,progress,used,1,assist);
#ifdef Z72_PIXEL_MERGE_PEER
    if (status==ADV_RETRY_LOCAL) {
        z72_pixel_merge_peer_retry();
        status=merge_write_advanced_mode(count,format,color,metadata,temp,final,stop_requested,progress,used,0,assist);
    }
#endif
    return status;
}
