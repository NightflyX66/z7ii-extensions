/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_SCAN_H
#define Z72_ANDROID_MTA_SEND_SCAN_H

#include "probe.h"

enum { MTA_PEER_NAME_BYTES=16, MTA_SEND_PEERS=8 };
struct mta_send_peer {
    unsigned char address[7];
    signed char rssi;
    char name[MTA_PEER_NAME_BYTES+1];
};

/* The caller owns the native BLE session until stop succeeds. */
int mta_send_scan_start(void);
u32 mta_send_scan_peers(struct mta_send_peer out[MTA_SEND_PEERS]);
u32 mta_send_scan_reports(void);
u32 mta_send_scan_params(void);
int mta_send_scan_stop(void);

#endif
