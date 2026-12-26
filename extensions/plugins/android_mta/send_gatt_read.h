/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_GATT_READ_H
#define Z72_ANDROID_MTA_SEND_GATT_READ_H

#include "probe.h"

/* Read a characteristic on the module-owned GATT client. After failure the
 * caller closes the link before starting another ATT operation. */
int mta_send_read_characteristic(unsigned short handle,unsigned char *out,u32 capacity,
                                 int (*active)(void *),void *context);

#endif
