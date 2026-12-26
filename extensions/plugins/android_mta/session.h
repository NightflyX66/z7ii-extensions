/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SESSION_H
#define Z72_ANDROID_MTA_SESSION_H

#include "probe.h"

enum { MTA_ENTROPY_BYTES=48, MTA_STATUS_BYTES=192, MTA_SECRET_BYTES=32 };
enum { MTA_SENDER_ID_BYTES=8, MTA_OFFER_BYTES=512 };

struct mta_identity {
    unsigned char secret[MTA_SECRET_BYTES];
    char status[MTA_STATUS_BYTES];
    u32 status_bytes;
};

struct mta_group {
    char ssid[33], passphrase[64];
    u32 port;
};

int mta_identity_create(struct mta_identity *identity,const unsigned char seed[MTA_ENTROPY_BYTES]);
void mta_identity_clear(struct mta_identity *identity);
int mta_group_open(const struct mta_identity *identity,const unsigned char *data,u32 length,
                   struct mta_group *group);
u32 mta_group_seal(const struct mta_identity *identity,const unsigned char *status,u32 status_length,
                  const struct mta_group *group,const unsigned char mac[6],u32 frequency,
                  const char id[MTA_SENDER_ID_BYTES],char output[MTA_OFFER_BYTES]);
void mta_wipe(void *data,u32 bytes);

#endif
