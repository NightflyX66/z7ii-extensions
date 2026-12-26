/* SPDX-License-Identifier: MIT */
#include "nef_file.h"
#include "nef_unpack.h"

#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { NX_OK=0x043a0080u };

void *nx_alloc(z72_u32 bytes,void **owner)
{
    /* The native aligned allocator writes its header even on exhaustion. */
    *owner=CALL(0x1034fe31u,void *,z72_u32,z72_u32)(bytes+63u,0);
    if (!*owner) return 0;
    return (void *)(((__UINTPTR_TYPE__)*owner+63u)&~(__UINTPTR_TYPE__)63u);
}

int pixel_nef_path(z72_u32 id,char path[96])
{
    /* The same reference, path and release calls used by native playback. */
    void *image=CALL(0x1063ea8bu,void *,z72_u32)(id);
    if (!image) return 0;
    const char *source=CALL(0x10567f61u,const char *,void *)(image);
    unsigned i=0;
    if (source) for (;i<95 && source[i];++i) path[i]=source[i];
    path[i]=0;
    CALL(0x1056788bu,void,void *)(image);
    return i>=16 && i<95 && (path[0]=='A' || path[0]=='B') && path[1]==':' &&
        nx_equal((const unsigned char *)path+2,(const unsigned char *)"\\DCIM\\",6) &&
        nx_equal((const unsigned char *)path+i-4,(const unsigned char *)".NEF",4);
}

int nx_open(z72_u32 *file,const char *path)
{
    CALL(0x104d3c01u,void,z72_u32 *,const char *)(file,path);
    /* Mode 2 opens an existing file for read/write without creating it. */
    return CALL(0x104d3c05u,z72_u32,z72_u32 *,z72_u32,z72_u32)(file,2,0x20)==NX_OK;
}

int nx_close(z72_u32 *file)
{
    return CALL(0x104d3c91u,z72_u32,z72_u32 *)(file)==NX_OK;
}

int nx_seek(z72_u32 *file,z72_u32 offset)
{
    z72_u32 position=~0u;
    return CALL(0x104d3d91u,int,z72_u32 *,z72_u32,z72_u32,z72_u32 *)(file,offset,0,&position) &&
        position==offset;
}

static int nx_io(z72_u32 *file,z72_u32 entry,void *data,z72_u32 bytes)
{
    z72_u32 actual=0;
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } request={1,data,(bytes+7u)&~7u};
    return CALL(entry,z72_u32,z72_u32 *,const void *,z72_u32,z72_u32 *)(file,&request,bytes,&actual)==NX_OK &&
        actual==bytes;
}

int nx_read_current(z72_u32 *file,void *data,z72_u32 bytes)
{
    z72_u32 cache=(bytes+63u)&~63u;
    CALL(0x1034fa29u,void,void *,z72_u32)(data,cache);
    int ok=nx_io(file,0x104d3d83u,data,bytes);
    CALL(0x1034fa29u,void,void *,z72_u32)(data,cache);
    return ok;
}

int nx_read(z72_u32 *file,z72_u32 offset,void *data,z72_u32 bytes)
{
    return nx_seek(file,offset) && nx_read_current(file,data,bytes);
}

int nx_write(z72_u32 *file,z72_u32 offset,void *data,z72_u32 bytes)
{
    if (!nx_seek(file,offset)) return 0;
    CALL(0x1034f9edu,void,void *,z72_u32)(data,(bytes+63u)&~63u);
    return nx_io(file,0x104d3d43u,data,bytes);
}

int nx_directory(unsigned char *nx_scan,z72_u32 *file,z72_u32 offset)
{
    if (offset<8 || offset>file[6] || file[6]-offset<6) return 0;
    z72_u32 bytes=file[6]-offset;
    if (bytes>NX_SCAN_BYTES) bytes=NX_SCAN_BYTES;
    /* The compatibility IFD can end exactly at EOF. */
    return nx_read(file,offset,nx_scan,bytes) && nx_u16(nx_scan)<=(bytes-6)/NX_ENTRY;
}

z72_u32 nx_tag_value(unsigned char *nx_scan,unsigned tag,unsigned kind)
{
    unsigned char *entry=nx_entry(nx_scan,tag);
    return nx_match(entry,kind,1) ? nx_u32(entry+8) : 0;
}

/* Validate the FX/L layout and inspect the strip descriptor. */
z72_u32 nx_find_note(unsigned char *nx_scan,z72_u32 *file,z72_u32 *where,z72_u32 *bytes,z72_u32 *root_ifd,
                           int *packed_raw)
{
    if (file[7] || file[6]<NX_SCAN_BYTES || file[6]>0x7ff00000u ||
        !nx_read(file,0,nx_scan,8) || nx_u32(nx_scan)!=0x002a4949u) return 0;
    z72_u32 root=nx_u32(nx_scan+4);
    if (root<8 || !nx_directory(nx_scan,file,root)) return 0;
    *root_ifd=root;
    unsigned char *model=nx_entry(nx_scan,0x110),*sub=nx_entry(nx_scan,0x14a);
    z72_u32 exif=nx_tag_value(nx_scan,0x8769,4);
    if (!nx_match(model,2,12) || !sub || nx_u16(sub+2)!=4 || nx_u32(sub+4)<2 ||
        !exif) return 0;
    z72_u32 model_offset=nx_u32(model+8),sub_offset=nx_u32(sub+8);
    if (model_offset>file[6]-12 || sub_offset>file[6]-8 ||
        !nx_read(file,model_offset,nx_scan,12) ||
        !nx_equal(nx_scan,(const unsigned char *)"NIKON Z 7_2",12) ||
        !nx_read(file,sub_offset,nx_scan,8)) return 0;
    z72_u32 raw=nx_u32(nx_scan+4);
    if (!raw || !nx_directory(nx_scan,file,raw) || !nx_match(nx_entry(nx_scan,0xfe),4,1) ||
        nx_tag_value(nx_scan,0xfe,4) || nx_tag_value(nx_scan,0x100,4)!=NX_RAW_WIDTH || nx_tag_value(nx_scan,0x101,4)!=NX_RAW_HEIGHT ||
        nx_tag_value(nx_scan,0x102,3)!=14 || nx_tag_value(nx_scan,0x103,3)!=34713) return 0;
    /* The native uncompressed 14-bit strip has 16-byte aligned rows. */
    enum { PACKED_RAW_BYTES = NX_ROW_BYTES*NX_RAW_HEIGHT };
    z72_u32 strip=nx_tag_value(nx_scan,0x111,4);
    *packed_raw=nx_tag_value(nx_scan,0x106,3)==32803 && nx_tag_value(nx_scan,0x115,3)==1 &&
        nx_tag_value(nx_scan,0x116,4)==NX_RAW_HEIGHT && nx_tag_value(nx_scan,0x117,4)==PACKED_RAW_BYTES &&
        strip>=8 && strip<=file[6] && PACKED_RAW_BYTES<=file[6]-strip;
    if (!nx_directory(nx_scan,file,exif)) return 0;
    unsigned char *desc=nx_entry(nx_scan,0x927c);
    if (!desc || nx_u16(desc+2)!=7) return 0;
    *bytes=nx_u32(desc+4);
    *where=nx_u32(desc+8);
    if (*bytes<24 || *bytes>NX_NOTE_LIMIT || *where<8 || *where>file[6] ||
        *bytes>file[6]-*where) return 0;
    /* When tagging 8/32-frame series, EXIF is appended after its MakerNote. */
    z72_u32 exif_end=exif+6+NX_ENTRY*nx_u16(nx_scan);
    if (*where<exif_end && exif<*where+*bytes) return 0;
    return exif+(z72_u32)(desc-nx_scan)+4;
}

void nx_insert(unsigned char *ifd,unsigned tag,z72_u32 size,z72_u32 offset)
{
    nx_insert_typed(ifd,tag,7,size,offset);
}

/* Insert a sorted entry of any TIFF type. The caller owns the space for one
 * more entry and rewrites the next-IFD word after its last insertion. */
void nx_insert_typed(unsigned char *ifd,unsigned tag,unsigned kind,z72_u32 count_or_size,z72_u32 value)
{
    unsigned count=nx_u16(ifd),i=count;
    unsigned char *e=ifd+2+NX_ENTRY*count;
    while (i && nx_u16(e-NX_ENTRY)>tag) {
        for (unsigned j=0;j<NX_ENTRY;++j) e[j]=e[(int)j-NX_ENTRY];
        e-=NX_ENTRY;
        --i;
    }
    nx_put(e,tag,2);
    nx_put(e+2,kind,2);
    nx_put(e+4,count_or_size,4);
    nx_put(e+8,value,4);
    nx_put(ifd,count+1,2);
}

/* Relocate TIFF data references. Nikon preview tag 0x11 and its JPEG offset
 * 0x201 are pointers even though they are represented as an inline LONG. */
int nx_relocate(unsigned char *ifd,z72_u32 first,z72_u32 size,unsigned pointer_tag,
                       unsigned growth)
{
    static const unsigned char widths[]={0,1,1,2,4,8,1,1,2,4,8,4,8};
    unsigned count=nx_u16(ifd),last=0;
    for (unsigned i=0;i<count;++i) {
        unsigned char *entry=ifd+2+i*NX_ENTRY;
        unsigned tag=nx_u16(entry),kind=nx_u16(entry+2);
        z72_u32 n=nx_u32(entry+4),value=nx_u32(entry+8);
        if (tag<=last || !kind || kind>=sizeof(widths) || n>size) return 0;
        last=tag;
        z72_u32 bytes=n*widths[kind];
        if (bytes>4 || tag==pointer_tag) {
            if (value<first-10 || value>size-10 || bytes>size-10-value) return 0;
            nx_put(entry+8,value+growth,4);
        }
    }
    return 1;
}

void nx_unpack_packed(unsigned short *pixels,const unsigned char *input,unsigned rows)
{
    nx_unpack_packed_rows(pixels,input,rows);
}
