/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_JOB_H
#define Z72_ANDROID_MTA_SEND_JOB_H

#include "send_wire.h"
#include "send_outcome.h"

struct mta_send_job_report;

struct mta_send_job {
    struct mta_send_batch batch;
    int pairing_ap;
    const volatile u32 *parallel_tls;
    void *context;
    mta_photo_read read_photo;
    mta_photo_consumed consume_photo;
    int (*active)(void *context);
    int (*entropy)(void *context,unsigned char *buffer,u32 bytes);
    int (*read_status)(void *context,unsigned char *buffer,u32 capacity);
    int (*write_group)(void *context,const char *data,u32 bytes);
    int (*close_link)(void *context);
    void (*progress)(u32 stage);
};

/* Caller owns the auxiliary Wi-Fi worker and the selected BLE connection. */
enum mta_send_outcome mta_send_run(struct mta_send_job *job,volatile struct mta_send_job_report *report);

#endif
