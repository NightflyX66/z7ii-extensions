/* SPDX-License-Identifier: MIT */
#include "send_photo.h"
#include "dcim_index.h"

u32 mta_playback_id(void)
{
    return Z72_CARD_CALL(0x1063c7d5u,u32,u32)(0x3b10u);
}

static int jpeg_path(u32 id,char path[DCIM_PATH_BYTES])
{
    const int format=dcim_photo_path(id,path);
    return format==DCIM_MEDIA_JPEG ||
        (format==DCIM_MEDIA_NEF && (id&15u)<=1u && dcim_file_path(dcim_media_key(id),path)==DCIM_MEDIA_JPEG);
}

int mta_photo_selectable(u32 id)
{
    char path[DCIM_PATH_BYTES];
    return jpeg_path(id,path);
}

int mta_photo_open(struct mta_photo_file *photo,u32 id,char name[MTA_SEND_NAME_BYTES+1])
{
    char path[DCIM_PATH_BYTES];
    if (!jpeg_path(id,path)) return 0;

    const char *base=path;
    for (const char *p=path;*p;++p) if (*p=='\\') base=p+1;
    u32 length=0;
    while (length<MTA_SEND_NAME_BYTES && base[length]) ++length;
    if (length<5u || base[length] || !card_open(photo->file,path)) return 0;

    const u32 bytes=photo->file[6];
    if (photo->file[7] || bytes<4u || bytes>MTA_SEND_MAX_BYTES) {
        card_close(photo->file);
        return 0;
    }
    for (u32 i=0;i<=length;++i) name[i]=base[i];
    photo->remaining=bytes;
    return 1;
}

int mta_photo_read_chunk(struct mta_photo_file *photo,void *buffer,u32 capacity,u32 bytes)
{
    if (!bytes || bytes>photo->remaining || bytes>MTA_SEND_CHUNK || ((u32)buffer&63u) ||
        capacity<((bytes+64u)&~63u)) return -1;
    const int last=bytes==photo->remaining;
    if (!card_read(photo->file,buffer,capacity,bytes,last)) return -1;
    photo->remaining-=bytes;
    return (int)bytes;
}

int mta_photo_close(struct mta_photo_file *photo)
{
    photo->remaining=0;
    return card_close(photo->file);
}
