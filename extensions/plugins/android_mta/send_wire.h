/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_WIRE_H
#define Z72_ANDROID_MTA_SEND_WIRE_H

#include "bearssl.h"
#include "session.h"
#include "send_photo.h"

enum { MTA_SEND_TASK_BYTES=24 };
struct mta_send_batch {
    struct mta_send_file files[MTA_SEND_FILES];
    u32 count;
    char task[MTA_SEND_TASK_BYTES+1];
    char sender[MTA_SENDER_ID_BYTES+1];
};

typedef const void *(*mta_photo_read)(void *context,const u32 **checks);
typedef void (*mta_photo_consumed)(void *context,u32 bytes);

int mta_send_invite(br_sslio_context *control,const struct mta_send_batch *batch);
int mta_send_download(br_sslio_context *socket,const struct mta_send_batch *batch,
                      mta_photo_read read,mta_photo_consumed consumed,void *context);
int mta_send_confirmed(br_sslio_context *control,const struct mta_send_batch *batch);

#endif
