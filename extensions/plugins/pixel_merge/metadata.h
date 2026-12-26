/* SPDX-License-Identifier: MIT */
#include "core/ps_lens.h"
enum { MERGE_HEADER_BYTES=1024, MERGE_TIFF_EXIF=224, MERGE_TIFF_VALUES=480 };
enum {
    META_MAKE,META_MODEL,META_EXPOSURE,META_APERTURE,META_PROGRAM,
    META_ISO,META_ISO_TYPE,META_ISO_SPEED,META_DATE,META_TIME_ZONE,
    META_COMPENSATION,META_FOCAL,META_SUBSECOND,META_EXPOSURE_MODE,
    META_WHITE_BALANCE,META_LENS_MAKE,META_LENS_MODEL,META_FIELDS
};

static const struct merge_metadata_tag {
    unsigned short tag;
    unsigned char type,size;
} merge_metadata_tags[META_FIELDS]={
    [META_MAKE]={0x010f,2,32}, [META_MODEL]={0x0110,2,32},
    [META_EXPOSURE]={0x829a,5,8}, [META_APERTURE]={0x829d,5,8},
    [META_PROGRAM]={0x8822,3,2}, [META_ISO]={0x8827,3,2},
    [META_ISO_TYPE]={0x8830,3,2}, [META_ISO_SPEED]={0x8833,4,4},
    [META_DATE]={0x9003,2,20}, [META_TIME_ZONE]={0x9011,2,7},
    [META_COMPENSATION]={0x9204,10,8}, [META_FOCAL]={0x920a,5,8},
    [META_SUBSECOND]={0x9291,2,16}, [META_EXPOSURE_MODE]={0xa402,3,2},
    [META_WHITE_BALANCE]={0xa403,3,2}, [META_LENS_MAKE]={0xa433,2,64},
    [META_LENS_MODEL]={0xa434,2,64}
};

struct merge_metadata_value { unsigned char size,data[64]; };
struct merge_metadata { struct merge_metadata_value fields[META_FIELDS]; unsigned count; };

/* Tags copied only into the advanced DNG (advanced.h, core/ps_dng.h), so the legacy TIFF,
 * JPEG and DNG headers keep their layout. Read with the first frame's metadata into the
 * module-static merge_extra (the first frame's struct merge_metadata is also a module static, merge_first_metadata in output.c). */
enum {
    META_X_DESCRIPTION,META_X_ARTIST,META_X_COPYRIGHT,          /* IFD0 */
    META_X_BODY_SERIAL,META_X_LENS_SPEC,META_X_LENS_SERIAL,      /* Exif */
    META_X_FIELDS
};
static const struct merge_metadata_tag merge_extra_tags[META_X_FIELDS]={
    [META_X_DESCRIPTION]={0x010e,2,64}, [META_X_ARTIST]={0x013b,2,64},
    [META_X_COPYRIGHT]={0x8298,2,64}, [META_X_BODY_SERIAL]={0xa431,2,32},
    [META_X_LENS_SPEC]={0xa432,5,32}, [META_X_LENS_SERIAL]={0xa435,2,32}
};
static struct merge_metadata_value merge_extra[META_X_FIELDS];

/* The lens's own vignetting and distortion coefficients of the first frame (raw SubIFD tag
 * 0xc7d5 NikonNEFInfo), parsed by the core (core/ps_lens.h) exactly as the desktop reader
 * does; used for the advanced DNG's OpcodeList3. */
static ps_lens_shot merge_lens_shot;

/* `offset`/`bytes`: the 0xc7d5 entry of the raw SubIFD, taken before nx_scan was reused.
 * The value is read into nx_scan (aligned, NX_SCAN_BYTES), so nx_scan is clobbered. */
static void merge_read_lens_shot(z72_u32 *file,unsigned offset,unsigned bytes)
{
    ps_lens_shot_parse(0,0,&merge_lens_shot);
    if (bytes<20 || bytes>NX_SCAN_BYTES || offset<8 || offset>file[6] || bytes>file[6]-offset ||
        !nx_read(file,offset,nx_scan,bytes)) return;
    ps_lens_shot_parse(nx_scan,bytes,&merge_lens_shot);
}

static unsigned merge_read_tags(z72_u32 *file,const struct merge_metadata_tag *tags,
                                struct merge_metadata_value *values,unsigned first,unsigned end)
{
    /* The native reader performs cache maintenance on the whole buffer line. */
    _Alignas(64) unsigned char value[64];
    unsigned read=0;
    for (unsigned i=first;i<end;++i) {
        const struct merge_metadata_tag *tag=&tags[i];
        const unsigned char *entry=nx_entry(nx_scan,tag->tag);
        if (!entry || nx_u16(entry+2)!=tag->type) continue;
        unsigned count=nx_u32(entry+4),size=tag->size;
        if (tag->type==2) {
            if (!count) continue;
            if (count<size) size=count;
        } else if (count>8u || count*(tag->type==3 ? 2u : tag->type==4 ? 4u : 8u)!=size) continue;

        const unsigned char *data=entry+8;
        if (size>4) {
            unsigned offset=nx_u32(data);
            unsigned length=tag->type==2 ? count : size;
            if (offset<8 || offset>file[6] || length>file[6]-offset ||
                !nx_read(file,offset,value,size)) continue;
            data=value;
        }
        if (tag->type==2) {
            unsigned end=0;
            while (end<size && data[end]) ++end;
            if (!end || end==size) continue;
            size=end+1; /* NEF ASCII fields can have multiple trailing NUL bytes. */
        } else if ((tag->type==5 || tag->type==10) && !nx_u32(data+4)) continue;
        struct merge_metadata_value *field=values+i;
        for (unsigned n=0;n<size;++n) field->data[n]=data[n];
        field->size=(unsigned char)size;
        ++read;
    }
    return read;
}

static void merge_read_metadata_fields(z72_u32 *file,struct merge_metadata *metadata,
                                        unsigned first,unsigned end)
{
    metadata->count+=merge_read_tags(file,merge_metadata_tags,metadata->fields,first,end);
}

/* Extra ASCII fields: leading and trailing spaces removed (Nikon pads unset Artist and
 * Copyright with spaces); an empty result is dropped. */
static void merge_trim_extra(void)
{
    for (unsigned i=0;i<META_X_FIELDS;++i) {
        struct merge_metadata_value *field=&merge_extra[i];
        if (merge_extra_tags[i].type!=2 || !field->size) continue;
        unsigned start=0,end=field->size-1u;      /* data[end] is the NUL */
        while (start<end && field->data[start]==' ') ++start;
        while (end>start && field->data[end-1u]==' ') --end;
        for (unsigned n=start;n<end;++n) field->data[n-start]=field->data[n];
        field->data[end-start]=0;
        field->size=end>start ? (unsigned char)(end-start+1u) : 0;
    }
}

static void merge_read_metadata(z72_u32 *file,z72_u32 root,struct merge_metadata *metadata)
{
    metadata->count=0;
    for (unsigned i=0;i<META_FIELDS;++i) metadata->fields[i].size=0;
    for (unsigned i=0;i<META_X_FIELDS;++i) merge_extra[i].size=0;
    if (!nx_directory(nx_scan,file,root)) return;
    unsigned exif=nx_tag_value(nx_scan,0x8769,4);
    merge_read_metadata_fields(file,metadata,META_MAKE,META_EXPOSURE);
    merge_read_tags(file,merge_extra_tags,merge_extra,META_X_DESCRIPTION,META_X_BODY_SERIAL);
    if (exif && nx_directory(nx_scan,file,exif)) {
        merge_read_metadata_fields(file,metadata,META_EXPOSURE,META_FIELDS);
        merge_read_tags(file,merge_extra_tags,merge_extra,META_X_BODY_SERIAL,META_X_FIELDS);
    }
    merge_trim_extra();
}

/* Exif fields that must be identical in every frame of a series (merge_prepare): ISO,
 * exposure time, aperture, focal length and lens. The merge and the core's per-frame noise
 * model use the first frame's values for all frames. */
static const unsigned char merge_series_fields[]={
    META_EXPOSURE,META_APERTURE,META_ISO,META_FOCAL,META_LENS_MODEL
};
/* Frames 1.. are read into this module-static scratch (one merge worker, job.c), not the
 * native task stack. */
static struct merge_metadata merge_series_scratch;

static void merge_read_series(z72_u32 *file,z72_u32 root,struct merge_metadata *series)
{
    for (unsigned i=0;i<META_FIELDS;++i) series->fields[i].size=0;
    if (!nx_directory(nx_scan,file,root)) return;
    unsigned exif=nx_tag_value(nx_scan,0x8769,4);
    if (!exif || !nx_directory(nx_scan,file,exif)) return;
    for (unsigned i=0;i<sizeof(merge_series_fields);++i)
        merge_read_tags(file,merge_metadata_tags,series->fields,merge_series_fields[i],
                        merge_series_fields[i]+1u);
}

/* Same bytes (or absent in both) for every series field. */
static int merge_same_series(const struct merge_metadata *first,const struct merge_metadata *frame)
{
    for (unsigned i=0;i<sizeof(merge_series_fields);++i) {
        const struct merge_metadata_value *a=&first->fields[merge_series_fields[i]];
        const struct merge_metadata_value *b=&frame->fields[merge_series_fields[i]];
        if (a->size!=b->size) return 0;
        for (unsigned n=0;n<a->size;++n) if (a->data[n]!=b->data[n]) return 0;
    }
    return 1;
}

#include "exif_ifd.h"

static void merge_tiff_metadata_fields(struct merge_tiff_ifd *ifd,const struct merge_metadata *metadata,
                                       unsigned first,unsigned end)
{
    for (unsigned i=first;i<end;++i) {
        const struct merge_metadata_value *field=metadata->fields+i;
        unsigned size=field->size;
        if (!size) continue;
        const struct merge_metadata_tag *tag=&merge_metadata_tags[i];
        unsigned value=0;
        if (size>4) value=merge_tiff_data(ifd,field->data,size);
        else for (unsigned j=0;j<size;++j) value|=(unsigned)field->data[j]<<(8*j);
        merge_tiff_tag(ifd,tag->tag,tag->type,tag->type==2 ? size : 1,value);
    }
}

static void merge_exif(struct merge_tiff_ifd *exif,const struct merge_metadata *metadata,
                       int srgb,unsigned width,unsigned height)
{
    merge_tiff_metadata_fields(exif,metadata,META_EXPOSURE,META_DATE);
    merge_tiff_tag(exif,0x9000,7,4,0x31333230u); /* 0231 */
    merge_tiff_metadata_fields(exif,metadata,META_DATE,META_EXPOSURE_MODE);
    if (srgb) merge_tiff_tag(exif,0xa001,3,1,1);
    if (width) {
        merge_tiff_tag(exif,0xa002,4,1,width);
        merge_tiff_tag(exif,0xa003,4,1,height);
    }
    merge_tiff_metadata_fields(exif,metadata,META_EXPOSURE_MODE,META_FIELDS);
    merge_tiff_finish(exif);
}

static void merge_tiff_header(unsigned char *header,unsigned scale,unsigned orientation,
                              const struct merge_metadata *metadata)
{
    _Static_assert(14+16*12<=MERGE_TIFF_EXIF && MERGE_TIFF_EXIF+6+META_FIELDS*12<=MERGE_TIFF_VALUES,
                   "The TIFF directories and value area do not overlap");
    _Static_assert(MERGE_TIFF_VALUES+12+2*32+4*8+20+8+16+2*64<=MERGE_HEADER_BYTES,
                   "The TIFF header fits the selected metadata values");
    static const unsigned char bits[]={16,0,16,0,16,0},format[]={1,0,1,0,1,0};
    const unsigned width=MERGE_WIDTH*scale,height=MERGE_HEIGHT*scale;
    unsigned values=MERGE_TIFF_VALUES;
    struct merge_tiff_ifd image={header,8,10,&values};
    struct merge_tiff_ifd exif={header,MERGE_TIFF_EXIF,MERGE_TIFF_EXIF+2,&values};
    for (unsigned i=0;i<MERGE_HEADER_BYTES;++i) header[i]=0;
    nx_put(header,0x002a4949u,4);
    nx_put(header+4,image.start,4);
    merge_tiff_tag(&image,254,4,1,0);
    merge_tiff_tag(&image,256,4,1,width);
    merge_tiff_tag(&image,257,4,1,height);
    merge_tiff_tag(&image,258,3,3,merge_tiff_data(&image,bits,sizeof(bits)));
    merge_tiff_tag(&image,259,3,1,1);
    merge_tiff_tag(&image,262,3,1,2);
    merge_tiff_metadata_fields(&image,metadata,META_MAKE,META_EXPOSURE);
    merge_tiff_tag(&image,273,4,1,MERGE_HEADER_BYTES);
    merge_tiff_tag(&image,274,3,1,orientation);
    merge_tiff_tag(&image,277,3,1,3);
    merge_tiff_tag(&image,278,4,1,height);
    merge_tiff_tag(&image,279,4,1,width*height*6);
    merge_tiff_tag(&image,284,3,1,1);
    merge_tiff_tag(&image,339,3,3,merge_tiff_data(&image,format,sizeof(format)));
    merge_tiff_tag(&image,0x8769,4,1,exif.start);
    merge_tiff_finish(&image);

    merge_exif(&exif,metadata,1,0,0);
}

static void merge_jpeg_exif(unsigned char header[MERGE_HEADER_BYTES],unsigned width,
                            unsigned height,unsigned orientation,const struct merge_metadata *metadata)
{
    unsigned values=MERGE_TIFF_VALUES;
    struct merge_tiff_ifd image={header,8,10,&values};
    struct merge_tiff_ifd exif={header,MERGE_TIFF_EXIF,MERGE_TIFF_EXIF+2,&values};
    for (unsigned i=0;i<MERGE_HEADER_BYTES;++i) header[i]=0;
    nx_put(header,0x002a4949u,4);
    nx_put(header+4,image.start,4);
    merge_tiff_metadata_fields(&image,metadata,META_MAKE,META_EXPOSURE);
    merge_tiff_tag(&image,274,3,1,orientation);
    merge_tiff_tag(&image,0x8769,4,1,exif.start);
    merge_tiff_finish(&image);
    merge_exif(&exif,metadata,1,width,height);
}
