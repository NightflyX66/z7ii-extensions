/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_DISCOVERY_H
#define Z72_ANDROID_MTA_DISCOVERY_H

typedef unsigned int u32;

enum { MTA_IDLE, MTA_ARMED, MTA_STOP };
enum { MTA_WAIT_RADIO, MTA_APPLY, MTA_ON_AIR, MTA_RESTORE, MTA_RECEIVE, MTA_FINISHED };
enum { MTA_NET_NONE, MTA_NET_JOIN, MTA_NET_DHCP, MTA_NET_CONTROL, MTA_NET_OFFER,
       MTA_NET_DOWNLOAD, MTA_NET_SAVE, MTA_NET_SUCCESS };
enum { MTA_CHUNK_BYTES=4096 };
enum { ADV_DATA, SCAN_RESPONSE, PACKET_COUNT };
#define MTA_PENDING 0xffffffffu

struct mta_request {
    u32 command;
    u32 nonce;
    u32 pull, pull_bytes, save_result;
};

struct mta_result {
    u32 stage;
    u32 enable_count;
    u32 disable_count;
    u32 enable_status;
    u32 advertising_type;
    u32 filter_policy;
    u32 connected;
    u32 disconnected;
    int task_id;
    u32 changed_mask;
    u32 apply_queue[PACKET_COUNT];
    u32 apply_status[PACKET_COUNT];
    u32 restore_queue[PACKET_COUNT];
    u32 restore_status[PACKET_COUNT];
    u32 gatt_start_status;
    u32 gatt_stop_status;
    u32 gatt_status_reads;
    u32 gatt_write_fragments;
    u32 gatt_write_bytes;
    u32 gatt_write_complete;
    u32 gatt_reply_status;
    u32 receive_stage, receive_bytes, wifi_state, tls_error;
};

struct mta_pipe {
    u32 sequence;
    int bytes;
    _Alignas(64) unsigned char payload[MTA_CHUNK_BYTES];
};

extern volatile struct mta_request mta_request;
extern volatile struct mta_result mta_result;
extern volatile struct mta_pipe mta_pipe;

#endif
