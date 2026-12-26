/* SPDX-License-Identifier: MIT */
#ifndef Z72_DCIM_INDEX_H
#define Z72_DCIM_INDEX_H

#include "card_read.h"
#include "dcim_catalog.h"

enum { DCIM_PATH_BYTES=32 };
enum { DCIM_MEDIA_UNKNOWN, DCIM_MEDIA_JPEG, DCIM_MEDIA_NEF, DCIM_MEDIA_MOV, DCIM_MEDIA_MP4 };

static int dcim_media_format(const char *ext)
{
    if (ext[0]!='.') return DCIM_MEDIA_UNKNOWN;
    if (ext[1]=='J' && ext[2]=='P' && ext[3]=='G') return DCIM_MEDIA_JPEG;
    if (ext[1]=='N' && ext[2]=='E' && ext[3]=='F') return DCIM_MEDIA_NEF;
    if (ext[1]=='M' && ext[2]=='O' && ext[3]=='V') return DCIM_MEDIA_MOV;
    if (ext[1]=='M' && ext[2]=='P' && ext[3]=='4') return DCIM_MEDIA_MP4;
    return DCIM_MEDIA_UNKNOWN;
}

static int dcim_resolve_path(z72_u32 id,char path[DCIM_PATH_BYTES],z72_u32 protection,z72_u32 dates,
                             void *(*acquire)(z72_u32))
{
    if (!dcim_card_id(id)) return 0;
    void *image=acquire(id);
    if (!image) return 0;
    int matches=!protection || Z72_CARD_CALL(0x10567e19u,z72_u32,void *)(image)==(protection==1);
    if (matches && dates) {
        const unsigned short *date=Z72_CARD_CALL(0x10567f05u,const unsigned short *,void *)(image);
        z72_u32 captured=date ? *date : 0, end=dates>>16;
        matches=captured && captured>=(dates&0xffffu) && (!end || captured<=end);
    }
    const char *name=matches ? Z72_CARD_CALL(0x10567f61u,const char *,void *)(image) : 0;
    z72_u32 length=0;
    if (name) {
        length=Z72_CARD_CALL(0x10509831u,z72_u32,const char *)(name);
        if (length>=DCIM_PATH_BYTES) length=0;
        for (z72_u32 i=0;i<length;++i) path[i]=name[i];
    }
    Z72_CARD_CALL(0x1056788bu,void,void *)(image);
    path[length]=0;
    if (length<13 || path[0]!='A'+dcim_id_card(id) || path[1]!=':' || path[2]!='\\' ||
        path[3]!='D' || path[4]!='C' || path[5]!='I' || path[6]!='M' || path[7]!='\\' ||
        !valid_path(path+3,1)) return 0;
    return dcim_media_format(path+length-4);
}

static int dcim_media_path(z72_u32 id,char path[DCIM_PATH_BYTES],z72_u32 protection,z72_u32 dates)
{
    /* Playback resolves the representative of the JPEG/NEF group. */
    return dcim_resolve_path(id,path,protection,dates,Z72_CARD_CALL(0x1063ea8bu,void *,z72_u32));
}

static inline int dcim_file_path(z72_u32 id,char path[DCIM_PATH_BYTES])
{
    /* The writer resolves the physical file using the full DCF ID. */
    return dcim_resolve_path(id,path,0,0,Z72_CARD_CALL(0x10567c09u,void *,z72_u32));
}

static inline int dcim_photo_path(z72_u32 id,char path[DCIM_PATH_BYTES])
{
    return dcim_media_path(id,path,0,0);
}

static inline z72_u32 dcim_media_key(z72_u32 id)
{
    return (id&15u)<=1u ? id&~15u : id; /* Only JPEG and NEF share one selection. */
}

#endif
