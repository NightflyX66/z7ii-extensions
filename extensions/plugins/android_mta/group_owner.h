/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_GROUP_OWNER_H
#define Z72_ANDROID_MTA_GROUP_OWNER_H

#include "session.h"

enum { MTA_GO_CHANNEL=6 };

struct mta_group_owner {
    unsigned char address[6];
    u32 country, revision, frequency;
    unsigned char country_flag, owned, ap_requested, attributes, initialized_here;
};

struct mta_send_job_report;
int mta_go_start(struct mta_group_owner *owner,const struct mta_group *group,int pairing_ap,
                 volatile struct mta_send_job_report *report);
int mta_go_stop(struct mta_group_owner *owner);

#endif
