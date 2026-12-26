/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_IPC_H
#define Z72_ANDROID_MTA_SEND_IPC_H

#include "send_gatt.h"
#include "send_photo.h"
#include "send_scan.h"
#include "send_record.h"

enum { SEND_IDLE, SEND_SCAN, SEND_SELECTED, SEND_STOP };
enum { SEND_STARTING, SEND_SCANNING, SEND_PICK, SEND_LINKING, SEND_WAIT_PHONE,
       SEND_STREAMING, SEND_RESTORING, SEND_DONE };
enum { SEND_ERR_RADIO=20, SEND_ERR_PHOTO, SEND_ERR_EMPTY, SEND_ERR_BLE, SEND_ERR_EXPIRED };
enum { SEND_STREAM_POLL_MS=2u };
enum { MTA_CHUNK_RECORDS=MTA_SEND_CHUNK/MTA_TLS_RECORD_BYTES };

struct mta_send_job_report {
    u32 stage,status_bytes,ap_entry_state,ap_init_state,ap_group_state;
    u32 frequency_mhz,tcp_buffer_bytes,download_ms,tcp_write_ms,source_wait_ms;
    u32 main_tls_records,pipelined_records,tls_reply_wait_ms,parallel_pairs,parallel_tls_state;
    u32 integrity,integrity_offset;
};

/* Each structure starts on its own cache line. The main CPU owns request
 * and data; the auxiliary CPU owns report. Main publishes each slot after
 * reading the JPEG, and reuses it only after TLS has consumed it. */
struct mta_send_request {
    u32 command,file_count,produced,pairing_ap,read_failed,parallel_tls;
    unsigned char address[7];
    struct mta_send_file files[MTA_SEND_FILES];
};

struct mta_send_report {
    u32 phase,outcome,consumed,streamed_bytes,peer_count,scan_reports;
    struct mta_send_peer peers[MTA_SEND_PEERS];
    u32 scan_params,stream_ms;
    struct mta_send_gatt_report gatt;
    struct mta_send_job_report job;
};

struct mta_send_data {
    _Alignas(64) unsigned char jpeg[MTA_SEND_SLOTS][MTA_SEND_SLOT_BYTES];
    struct mta_tls_mailbox tls[MTA_TLS_SLOTS];
    _Alignas(64) u32 jpeg_crc[MTA_SEND_SLOTS][MTA_CHUNK_RECORDS];
};

#endif
