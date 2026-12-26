/* SPDX-License-Identifier: MIT */
#include "pixel_shift.h"
#include "nef.h"
#include "card_read.h"
#include "photo_capture_state.h"

#define CALL PIXEL_CALL

#include "pixel_shift_nef_note.h"

enum { NX_PATH = 1, NX_OPEN, NX_LAYOUT, NX_MEMORY, NX_APPEND, NX_REOPEN, NX_COMMIT, NX_STOPPED };
static _Alignas(64) unsigned char nx_scan[NX_SCAN_BYTES];

struct nx_reference {
    z72_u32 offset, size, original[2], replacement[2];
};

int pixel_nef_open(struct pixel_nef_source *source)
{
    if (!card_open(source->file,source->path)) return 0;
    if (!source->file[7] && source->file[6]==source->size) return 1;
    nx_close(source->file);
    return 0;
}

int pixel_nef_close(struct pixel_nef_source *source)
{
    return nx_close(source->file);
}

int pixel_nef_read(struct pixel_nef_source *source,unsigned row,unsigned rows,
                   unsigned char *input,unsigned short *pixels)
{
    if (row>=PIXEL_RAW_HEIGHT || rows>PIXEL_RAW_HEIGHT-row ||
        !nx_read(source->file,source->strip+row*PIXEL_ROW_BYTES,input,rows*PIXEL_ROW_BYTES)) return 0;
    nx_unpack_packed(pixels,input,rows);
    return 1;
}

static unsigned white_balance_ratio(unsigned numerator,unsigned denominator)
{
    unsigned quotient=0;
    for (unsigned bit=8192;bit;bit>>=1)
        if ((quotient|bit)*denominator<=numerator) quotient|=bit;
    return quotient;
}

static int calibration_maker_note(z72_u32 *file,z72_u32 note,z72_u32 size,struct pixel_nef_source *source)
{
    if (size<NX_SCAN_BYTES || !nx_read(file,note,nx_scan,NX_SCAN_BYTES) ||
        !nx_equal(nx_scan,(const unsigned char *)"Nikon\0\2\x11\0\0II*\0\10\0\0",18) ||
        nx_u16(nx_scan+18)>(NX_SCAN_BYTES-24)/NX_ENTRY) return 0;
    unsigned char *ifd=nx_scan+18;
    const unsigned char *crop=nx_entry(ifd,0x45),*black=nx_entry(ifd,0x3d),*wb=nx_entry(ifd,0x0c);
    if (!nx_match(crop,3,4) || !nx_match(black,3,4) || !nx_match(wb,5,4)) return 0;
    unsigned crop_at=nx_u32(crop+8),black_at=nx_u32(black+8),wb_at=nx_u32(wb+8);
    if (crop_at>size-18 || black_at>size-18 || wb_at>size-42 ||
        !nx_read(file,note+10+crop_at,nx_scan,8) ||
        nx_u16(nx_scan)!=PIXEL_LEFT || nx_u16(nx_scan+2)!=PIXEL_TOP ||
        nx_u16(nx_scan+4)!=PIXEL_WIDTH || nx_u16(nx_scan+6)!=PIXEL_HEIGHT ||
        !nx_read(file,note+10+black_at,nx_scan,8)) return 0;
    source->black[0]=nx_u16(nx_scan);
    source->black[1]=(nx_u16(nx_scan+2)+nx_u16(nx_scan+4))/2;
    source->black[2]=nx_u16(nx_scan+6);
    if (!nx_read(file,note+10+wb_at,nx_scan,32)) return 0;
    unsigned gains[4];
    for (unsigned i=0;i<4;++i) {
        unsigned numerator=nx_u32(nx_scan+8*i),denominator=nx_u32(nx_scan+8*i+4);
        if (!numerator || !denominator || numerator>4096 || denominator>4096 ||
            numerator*8<denominator || numerator>denominator*8) return 0;
        gains[i]=white_balance_ratio(numerator*1024,denominator);
    }
    unsigned green=(gains[2]+gains[3])/2;
    return source->black[0]<=2048 && source->black[1]<=2048 && source->black[2]<=2048 &&
        gains[0]<=green*4 && gains[1]<=green*4;
}

static int calibration_layout(z72_u32 *file,struct pixel_nef_source *source)
{
    z72_u32 note,size,root;
    int packed=0;
    if (!nx_find_note(nx_scan,file,&note,&size,&root,&packed) || !packed || !nx_directory(nx_scan,file,root)) return 0;
    z72_u32 sub=nx_u32(nx_entry(nx_scan,0x14a)+8);
    source->orientation=nx_tag_value(nx_scan,0x112,3);
    if (source->orientation<1 || source->orientation>8 || !nx_read(file,sub,nx_scan,8) ||
        !nx_directory(nx_scan,file,nx_u32(nx_scan+4)) || !nx_match(nx_entry(nx_scan,0x828e),1,4) ||
        nx_tag_value(nx_scan,0x11c,3)!=1 ||
        !nx_equal(nx_entry(nx_scan,0x828e)+8,(const unsigned char *)"\0\1\1\2",4)) return 0;
    source->strip=nx_tag_value(nx_scan,0x111,4);
    source->size=file[6];
    return calibration_maker_note(file,note,size,source);
}

unsigned pixel_nef_inspect(z72_u32 id,struct pixel_nef_source *source)
{
    z72_u32 file[10];
    if (!pixel_nef_path(id,source->path) || !card_open(file,source->path)) return PIXEL_FILE_ERROR;
    int valid=calibration_layout(file,source);
    if (!nx_close(file)) return PIXEL_FILE_ERROR;
    return valid ? 0 : PIXEL_LAYOUT_ERROR;
}

static int nx_reference_matches(z72_u32 *file,const struct nx_reference *ref,const z72_u32 *values)
{
    if (!nx_read(file,ref->offset,nx_scan,ref->size)) return 0;
    for (unsigned i=0;i<ref->size/4;++i) if (nx_u32(nx_scan+4*i)!=values[i]) return 0;
    return 1;
}

static int nx_write_reference(z72_u32 *file,const struct nx_reference *ref,const z72_u32 *values)
{
    for (unsigned i=0;i<ref->size/4;++i) nx_put(nx_scan+4*i,values[i],4);
    return nx_write(file,ref->offset,nx_scan,ref->size);
}

/* NX Studio 1.10.1 derives XMP noise reduction for 8/32 frames with a separate
 * camera table. Z7 II is absent. Point such files at a copy of IFD0 without
 * tag 700. The old IFD0, EXIF and XMP packet stay intact in the file. */
static int nx_compat_directories(z72_u32 *file,z72_u32 root,unsigned char *payload,
                                 z72_u32 offset,z72_u32 *total,struct nx_reference *ref)
{
    if (!nx_directory(nx_scan,file,root)) return 0;
    if (!nx_entry(nx_scan,700)) return 1;
    z72_u32 exif=nx_tag_value(nx_scan,0x8769,4);
    if (!exif || ref->offset<exif || !nx_directory(nx_scan,file,exif)) return 0;
    unsigned exif_bytes=6+NX_ENTRY*nx_u16(nx_scan);
    unsigned desc=ref->offset-exif;
    if (desc>exif_bytes-8) return 0;
    if (*total&1u) payload[(*total)++]=0;
    z72_u32 exif_copy=offset+*total;
    nx_put(nx_scan+desc,ref->replacement[0],4);
    nx_put(nx_scan+desc+4,offset,4);
    for (unsigned i=0;i<exif_bytes;++i) payload[(*total)++]=nx_scan[i];

    if (!nx_directory(nx_scan,file,root)) return 0;
    unsigned char *exif_entry=nx_entry(nx_scan,0x8769),*xmp=nx_entry(nx_scan,700);
    if (!exif_entry || !xmp) return 0;
    nx_put(exif_entry+8,exif_copy,4);
    unsigned count=nx_u16(nx_scan),root_bytes=6+NX_ENTRY*count;
    nx_put(nx_scan,count-1,2);
    z72_u32 root_copy=offset+*total;
    unsigned omit=xmp-nx_scan;
    for (unsigned i=0;i<root_bytes;++i)
        if (i<omit || i>=omit+NX_ENTRY) payload[(*total)++]=nx_scan[i];
    ref->offset=4;
    ref->size=4;
    ref->original[0]=root;
    ref->replacement[0]=root_copy;
    return 1;
}

unsigned pixel_nef_tag(z72_u32 id,z72_u32 group,unsigned frame,unsigned shots)
{
    char path[96];
    for (unsigned i=0;!pixel_nef_path(id,path);++i) {
        if (i==15) return NX_PATH;
        pixel_sleep(40);
    }
    z72_u32 file[10];
    if (!nx_open(file,path)) return NX_OPEN;
    int packed_raw=0;
    z72_u32 where=0,bytes=0,root=0,patch=nx_find_note(nx_scan,file,&where,&bytes,&root,&packed_raw),end=file[6];
    z72_u32 total=bytes+NX_EXTRA,offset=end+(end&1u);
    int compat=shots==8 || shots==32;
    struct nx_reference ref={patch,8,{bytes,where},{total,offset}};
    void *owner;
    unsigned char *note=patch ? nx_alloc(total+64+(compat ? 2*NX_SCAN_BYTES : 0),&owner) : 0;
    unsigned result=patch ? NX_MEMORY : NX_LAYOUT;
    if (note) {
        result=NX_LAYOUT;
        if (nx_read(file,where,note,bytes) && nx_expand_note(note,bytes,group,frame,shots,packed_raw) &&
            (!compat || nx_compat_directories(file,root,note,offset,&total,&ref))) {
            /* No write starts once power-off has begun: the append also rewrites the file's
             * last partial sector, which holds the end of the raw strip. */
            result=z72_photo_powering_off() ? NX_STOPPED : NX_APPEND;
            nx_scan[0]=0;
            if (result==NX_APPEND && (end==offset || nx_write(file,end,nx_scan,1)) && nx_write(file,offset,note,total)) result=0;
        }
        CALL(0x1034fe7fu,void,void *)(owner);
    }
    /* Close before changing the EXIF reference so an interrupted append
     * leaves the original MakerNote usable. Confirm the physical extent. */
    if (!nx_close(file) && !result) result=NX_APPEND;
    if (result) return result;
    if (!nx_open(file,path)) return NX_REOPEN;
    unsigned ok=file[7]==0 && file[6]==offset+total && nx_reference_matches(file,&ref,ref.original);
    result=NX_REOPEN;
    /* The commit rewrites a sector of the original directories (sector 0 for 8 and 32
     * frames): one lost there makes the NEF unreadable. Untagged, it stays a normal photo. */
    if (ok && z72_photo_powering_off()) result=NX_STOPPED;
    else if (ok) {
        result=NX_COMMIT;
        if (nx_write_reference(file,&ref,ref.replacement) && nx_reference_matches(file,&ref,ref.replacement)) result=0;
        else nx_write_reference(file,&ref,ref.original);
    }
    if (!nx_close(file) && !result) result=NX_COMMIT;
    return result;
}
