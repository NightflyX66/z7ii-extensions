/* SPDX-License-Identifier: MIT */
#ifndef Z72_NEF_FILE_H
#define Z72_NEF_FILE_H

#include "z72.h"

enum { NX_ENTRY=12, NX_SCAN_BYTES=2048, NX_NOTE_LIMIT=512*1024 };
enum { NX_RAW_LOSSLESS=3, NX_RAW_PACKED_14=10 };
enum { NX_RAW_WIDTH=8288, NX_RAW_HEIGHT=5520, NX_IMAGE_WIDTH=8256, NX_IMAGE_HEIGHT=5504,
       NX_IMAGE_LEFT=16, NX_IMAGE_TOP=8, NX_ROW_BYTES=(NX_RAW_WIDTH*14/8+15)&~15 };

/* Each caller owns its aligned NX_SCAN_BYTES directory buffer. */
void *nx_alloc(z72_u32 bytes,void **owner);
int pixel_nef_path(z72_u32 id,char path[96]);
int nx_open(z72_u32 *file,const char *path);
int nx_close(z72_u32 *file);
int nx_seek(z72_u32 *file,z72_u32 offset);
int nx_read_current(z72_u32 *file,void *data,z72_u32 bytes);
int nx_read(z72_u32 *file,z72_u32 offset,void *data,z72_u32 bytes);
int nx_write(z72_u32 *file,z72_u32 offset,void *data,z72_u32 bytes);
int nx_directory(unsigned char *nx_scan,z72_u32 *file,z72_u32 offset);
z72_u32 nx_tag_value(unsigned char *nx_scan,unsigned tag,unsigned kind);
z72_u32 nx_find_note(unsigned char *nx_scan,z72_u32 *file,z72_u32 *where,z72_u32 *bytes,z72_u32 *root_ifd,
                           int *packed_raw);
void nx_insert(unsigned char *ifd,unsigned tag,z72_u32 size,z72_u32 offset);
void nx_insert_typed(unsigned char *ifd,unsigned tag,unsigned kind,z72_u32 count_or_size,z72_u32 value);
int nx_relocate(unsigned char *ifd,z72_u32 first,z72_u32 size,unsigned pointer_tag,
                       unsigned growth);
void nx_unpack_packed(unsigned short *pixels,const unsigned char *input,unsigned rows);

static inline unsigned nx_u16(const unsigned char *p)
{
    return p[0] | (unsigned)p[1]<<8;
}

static inline z72_u32 nx_u32(const unsigned char *p)
{
    return nx_u16(p) | (z72_u32)nx_u16(p+2)<<16;
}

static inline void nx_put(unsigned char *p,z72_u32 value,unsigned size)
{
    for (unsigned i=0;i<size;++i) p[i]=(unsigned char)(value>>(8*i));
}

static inline int nx_equal(const unsigned char *p,const unsigned char *value,unsigned size)
{
    for (unsigned i=0;i<size;++i) if (p[i]!=value[i]) return 0;
    return 1;
}

static inline unsigned char *nx_entry(unsigned char *ifd,unsigned tag)
{
    for (unsigned i=0;i<nx_u16(ifd);++i) {
        unsigned char *entry=ifd+2+i*NX_ENTRY;
        if (nx_u16(entry)==tag) return entry;
    }
    return 0;
}

static inline int nx_match(const unsigned char *entry,unsigned kind,z72_u32 count)
{
    return entry && nx_u16(entry+2)==kind && nx_u32(entry+4)==count;
}

#endif
