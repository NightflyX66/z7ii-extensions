/* SPDX-License-Identifier: MIT */
#include "card_read.h"
#include "lens_exif.h"
#include "nef_file.h"

enum {
    JX_MAKE=0xa433, JX_MODEL=0xa434, JX_ASCII=2,
    JX_MAX_PATCH=32, JX_MAX_TEXT=96, JX_SECTOR=512
};

static _Alignas(64) unsigned char jx_io[64];

struct jx_patch {
    z72_u32 offset,bytes;
    unsigned char before[JX_MAX_PATCH],after[JX_MAX_PATCH];
};

struct jx_plan {
    struct jx_patch brand,entries;
    z72_u32 size;
};

/* Find the Exif APP1 before the compressed image data. Offsets in the TIFF
 * directories are relative to the first byte after "Exif\0\0". */
static int jx_find_exif(z72_u32 *file,z72_u32 *base,z72_u32 *length)
{
    if (file[7] || file[6]<8 || !nx_read(file,0,jx_io,2) || nx_u16(jx_io)!=0xd8ff) return 0;
    z72_u32 at=2;
    for (unsigned i=0;i<32 && at<=file[6]-4;++i) {
        if (!nx_read(file,at,jx_io,4) || jx_io[0]!=0xff) return 0;
        unsigned marker=jx_io[1],bytes=(unsigned)jx_io[2]*256u+jx_io[3];
        if (marker==0xda || marker==0xd9 || bytes<2 || bytes>file[6]-at-2u) return 0;
        if (marker==0xe1 && bytes>=16 && nx_read(file,at+4u,jx_io,6) &&
            nx_equal(jx_io,(const unsigned char *)"Exif\0\0",6)) {
            *base=at+10u;
            *length=bytes-8u;
            return 1;
        }
        at+=bytes+2u;
    }
    return 0;
}

static unsigned char *jx_directory(unsigned char *tiff,z72_u32 at,z72_u32 bytes)
{
    if (at<8 || at>bytes || bytes-at<6) return 0;
    unsigned char *ifd=tiff+at;
    return nx_u16(ifd)<=(bytes-at-6u)/NX_ENTRY ? ifd : 0;
}

static const unsigned char *jx_text(const unsigned char *tiff,const unsigned char *entry,z72_u32 bytes)
{
    if (!entry || nx_u16(entry+2)!=JX_ASCII) return 0;
    z72_u32 count=nx_u32(entry+4),at=nx_u32(entry+8);
    if (!count || count>JX_MAX_TEXT) return 0;
    if (count<=4) return entry+8;
    return at>=8 && at<=bytes && count<=bytes-at ? tiff+at : 0;
}

static void jx_patch_init(struct jx_patch *patch,z72_u32 offset,const unsigned char *before,z72_u32 bytes)
{
    patch->offset=offset;
    patch->bytes=bytes;
    for (z72_u32 i=0;i<bytes;++i) patch->before[i]=patch->after[i]=before[i];
}

static int jx_same_sector(z72_u32 offset,z72_u32 bytes)
{
    return bytes<=JX_SECTOR-(offset&(JX_SECTOR-1u));
}

/* Check for overlap with other values in the directory, including the MakerNote. */
static int jx_owns_value(const unsigned char *tiff,const unsigned char *ifd,const unsigned char *owner,
                         z72_u32 first,z72_u32 count,z72_u32 bytes)
{
    static const unsigned char widths[]={0,1,1,2,4,8,1,1,2,4,8,4,8};
    z72_u32 directory=(z72_u32)(ifd-tiff);
    unsigned entries=nx_u16(ifd);
    if (first<directory+6u+entries*NX_ENTRY && directory<first+count) return 0;
    for (unsigned i=0;i<entries;++i) {
        const unsigned char *e=ifd+2u+i*NX_ENTRY;
        if (e==owner) continue;
        unsigned type=nx_u16(e+2);
        if (!type || type>=sizeof(widths)) return 0;
        z72_u32 n=nx_u32(e+4),width=widths[type];
        if (n>bytes) return 0;
        if (n*width<=4) continue;
        z72_u32 at=nx_u32(e+8),end=at+n*width;
        if (end<at || (at<first+count && end>first)) return 0;
    }
    return 1;
}

static enum lens_exif_result jx_prepare(z72_u32 *file,struct jx_plan *plan,
                                       unsigned char *tiff,z72_u32 base,z72_u32 bytes)
{
    if (!nx_read(file,base,tiff,bytes) || nx_u32(tiff)!=0x002a4949u) return LENS_EXIF_LAYOUT;
    unsigned char *root=jx_directory(tiff,nx_u32(tiff+4),bytes);
    if (!root) return LENS_EXIF_LAYOUT;
    const unsigned char *body=nx_entry(root,0x110),*pointer=nx_entry(root,0x8769);
    const unsigned char *body_text=jx_text(tiff,body,bytes);
    if (!nx_match(body,JX_ASCII,12) || !body_text ||
        !nx_equal(body_text,(const unsigned char *)"NIKON Z 7_2",12) ||
        !nx_match(pointer,4,1)) return LENS_EXIF_LAYOUT;
    unsigned char *exif=jx_directory(tiff,nx_u32(pointer+8),bytes);
    if (!exif) return LENS_EXIF_LAYOUT;

    const unsigned char *make=nx_entry(exif,JX_MAKE),*model=nx_entry(exif,JX_MODEL);
    const unsigned char *make_text=jx_text(tiff,make,bytes),*model_text=jx_text(tiff,model,bytes);
    if (!make_text) return LENS_EXIF_LAYOUT;
    z72_u32 make_count=nx_u32(make+4);
    for (z72_u32 i=0;i<make_count && make_text[i];++i)
        if (make_text[i]!=' ' && make_text[i]!='\t') return LENS_EXIF_CURRENT;
    if (!model_text) return LENS_EXIF_OTHER;
    z72_u32 model_count=nx_u32(model+4),model_length=0;
    while (model_length<model_count && model_text[model_length]) ++model_length;
    if (model_length==model_count) return LENS_EXIF_LAYOUT;
    const char *brand=lens_exif_brand(model_text);
    if (!brand) return LENS_EXIF_OTHER;
    unsigned brand_bytes=1;
    while (brand[brand_bytes-1]) ++brand_bytes;
    if (brand_bytes>JX_MAX_PATCH) return LENS_EXIF_LAYOUT;
    plan->size=file[6];
    plan->entries.bytes=0;
    z72_u32 make_at=(z72_u32)(make_text-tiff);
    if (make_count>=brand_bytes) {
        if (!jx_same_sector(base+make_at,brand_bytes) ||
            !jx_owns_value(tiff,root,0,make_at,make_count,bytes) ||
            !jx_owns_value(tiff,exif,make,make_at,make_count,bytes)) return LENS_EXIF_LAYOUT;
        jx_patch_init(&plan->brand,base+make_at,make_text,brand_bytes);
    } else {
        /* The camera reserves 65 bytes for LensModel. Store a new string in its
         * zero padding, then publish both counts/pointers in one sector. */
        z72_u32 model_at=(z72_u32)(model_text-tiff);
        z72_u32 tail=(model_at+model_length+2u)&~1u;
        z72_u32 entries_at=base+(z72_u32)(make+4-tiff);
        if (make_count!=6 || model_count!=65 || model!=make+NX_ENTRY ||
            model_at<make_at+make_count || model_at>make_at+make_count+2u ||
            tail>model_at+model_count || brand_bytes>model_at+model_count-tail ||
            !jx_same_sector(entries_at,16) || !jx_same_sector(base+tail,brand_bytes) ||
            !jx_owns_value(tiff,root,0,model_at,model_count,bytes) ||
            !jx_owns_value(tiff,exif,model,model_at,model_count,bytes)) return LENS_EXIF_LAYOUT;
        for (z72_u32 at=model_at+model_length+1u;at<model_at+model_count;++at) {
            /* A retry may find some or all of the string staged by the previous attempt. */
            if (tiff[at] && (at<tail || at-tail>=brand_bytes ||
                            tiff[at]!=(unsigned char)brand[at-tail])) return LENS_EXIF_LAYOUT;
        }
        jx_patch_init(&plan->brand,base+tail,tiff+tail,brand_bytes);
        jx_patch_init(&plan->entries,entries_at,make+4,16);
        nx_put(plan->entries.after,brand_bytes,4);
        nx_put(plan->entries.after+4,tail,4);
        nx_put(plan->entries.after+12,model_length+1u,4);
    }
    for (unsigned i=0;i<brand_bytes;++i) plan->brand.after[i]=(unsigned char)brand[i];
    return LENS_EXIF_WRITTEN;
}

static int jx_matches(z72_u32 *file,const struct jx_patch *patch,const unsigned char *expected)
{
    return nx_read(file,patch->offset,jx_io,patch->bytes) && nx_equal(jx_io,expected,patch->bytes);
}

static int jx_write(z72_u32 *file,const struct jx_patch *patch,const unsigned char *data)
{
    for (z72_u32 i=0;i<patch->bytes;++i) jx_io[i]=data[i];
    return nx_write(file,patch->offset,jx_io,patch->bytes);
}

enum lens_exif_result lens_exif_rewrite_jpeg(const char *path,int (*stop)(void))
{
    z72_u32 file[10];
    struct jx_plan plan;
    if (!card_open(file,path)) return LENS_EXIF_OPEN;
    enum lens_exif_result result=LENS_EXIF_LAYOUT;
    z72_u32 base,bytes;
    if (jx_find_exif(file,&base,&bytes)) {
        void *owner;
        /* nx_read owns whole cache lines around the APP1 payload. */
        unsigned char *tiff=nx_alloc((bytes+63u)&~63u,&owner);
        if (tiff) {
            result=jx_prepare(file,&plan,tiff,base,bytes);
            Z72_CARD_CALL(0x1034fe7fu,void,void *)(owner);
        } else result=LENS_EXIF_MEMORY;
    }
    if (!card_close(file) && result==LENS_EXIF_WRITTEN) return LENS_EXIF_OPEN;
    if (result!=LENS_EXIF_WRITTEN) return result;
    for (unsigned i=0;i<10;++i) file[i]=0;
    if (!nx_open(file,path)) return LENS_EXIF_OPEN;
    result=LENS_EXIF_CHANGED;
    if (file[6]==plan.size && jx_matches(file,&plan.brand,plan.brand.before) &&
        (!plan.entries.bytes || jx_matches(file,&plan.entries,plan.entries.before))) {
        if (stop && stop()) result=LENS_EXIF_STOPPED;
        else if (jx_write(file,&plan.brand,plan.brand.after) && jx_matches(file,&plan.brand,plan.brand.after))
            result=LENS_EXIF_WRITTEN;
        else {
            if (!plan.entries.bytes) jx_write(file,&plan.brand,plan.brand.before);
            result=LENS_EXIF_APPEND;
        }
    }
    if (!nx_close(file) && result==LENS_EXIF_WRITTEN) result=LENS_EXIF_APPEND;
    if (result!=LENS_EXIF_WRITTEN || !plan.entries.bytes) return result;
    for (unsigned i=0;i<10;++i) file[i]=0;
    if (!nx_open(file,path)) return LENS_EXIF_REOPEN;
    result=LENS_EXIF_CHANGED;
    if (file[6]==plan.size && jx_matches(file,&plan.brand,plan.brand.after) &&
        jx_matches(file,&plan.entries,plan.entries.before)) {
        if (stop && stop()) result=LENS_EXIF_STOPPED;
        else if (jx_write(file,&plan.entries,plan.entries.after) &&
                 jx_matches(file,&plan.entries,plan.entries.after)) result=LENS_EXIF_WRITTEN;
        else {
            jx_write(file,&plan.entries,plan.entries.before);
            result=LENS_EXIF_COMMIT;
        }
    }
    if (!nx_close(file) && result==LENS_EXIF_WRITTEN) result=LENS_EXIF_COMMIT;
    return result;
}
