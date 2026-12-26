/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_PHOTO_H
#define Z72_ANDROID_MTA_SEND_PHOTO_H

#include "probe.h"

enum { MTA_SEND_NAME_BYTES=12, MTA_SEND_MAX_BYTES=128u*1024u*1024u, MTA_SEND_FILES=16,
       MTA_SEND_CHUNK=65536u, MTA_SEND_SLOTS=2u, MTA_SEND_SLOT_BYTES=MTA_SEND_CHUNK+64u };

struct mta_send_file {
    char name[MTA_SEND_NAME_BYTES+1];
    u32 bytes;
};

struct mta_photo_file {
    u32 file[10];
    u32 remaining;
};

/* Capture the ID in the playback callback. Open and read on the card worker. */
u32 mta_playback_id(void);
int mta_photo_selectable(u32 id);
int mta_photo_open(struct mta_photo_file *photo,u32 id,char name[MTA_SEND_NAME_BYTES+1]);
int mta_photo_read_chunk(struct mta_photo_file *photo,void *buffer,u32 capacity,u32 bytes);
int mta_photo_close(struct mta_photo_file *photo);

#endif
