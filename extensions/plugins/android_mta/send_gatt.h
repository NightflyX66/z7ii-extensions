/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_GATT_H
#define Z72_ANDROID_MTA_SEND_GATT_H

#include "probe.h"

struct mta_send_gatt_report { u32 step,submitted,completed,blocked,close_submit,close_flags; };

int mta_send_gatt_open(const unsigned char address[7],int (*active)(void *),void *context,
                      volatile struct mta_send_gatt_report *report);
int mta_send_gatt_status(void *context,unsigned char *data,u32 capacity);
int mta_send_gatt_group(void *context,const char *data,u32 bytes);
int mta_send_gatt_close(volatile struct mta_send_gatt_report *report);

#endif
