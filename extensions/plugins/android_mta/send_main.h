/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_MAIN_H
#define Z72_ANDROID_MTA_SEND_MAIN_H

#include "send_ipc.h"

int mta_sender_start(u32 photo_id);
int mta_sender_start_batch(const u32 *ids,u32 count);
void mta_sender_cancel(void);
void mta_sender_select(u32 peer);
u32 mta_sender_phase(void);
u32 mta_sender_outcome(void);
u32 mta_sender_peers(struct mta_send_peer out[MTA_SEND_PEERS]);
int mta_sender_holds_wifi(void);
struct z72_diagnostic_log;
void mta_sender_diagnostics(struct z72_diagnostic_log *log);

#endif
