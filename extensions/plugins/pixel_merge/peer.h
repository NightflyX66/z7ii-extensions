/* SPDX-License-Identifier: MIT */
#ifndef Z72_PIXEL_MERGE_PEER_H
#define Z72_PIXEL_MERGE_PEER_H

#include <stdint.h>

enum { Z72_PIXEL_MERGE_PEER_PROTOCOL=0x504d4734u };
/* Published immediately after the existing 64-byte R5 peer directory. */
struct z72_pixel_merge_peer_extension {
    uint32_t protocol, check;
    const void *control;
};

#ifdef Z72_SUBJECT_AF_SLAVE
const void *z72_pixel_merge_peer_start(void);
#else
struct z72_diagnostic_log;
struct merge_alignment;
struct mg_peer_control;
struct merge_legacy_buffer;
struct mg_stream_buffer;
struct ps_job;
struct merge_lossless;

struct merge_stream_peer {
    struct mg_peer_control *control;
    struct mg_stream_buffer *buffer;
    uint32_t local,bytes,sequence,last_activity;
    unsigned band_rows;
};

int merge_stream_open(struct merge_stream_peer *peer,uint32_t arena_bytes,const struct ps_job *job,
                      uint32_t packed_frames,const struct merge_lossless *initial);
int merge_stream_available(void);
void merge_stream_close(struct merge_stream_peer *peer);
void merge_stream_align(struct merge_stream_peer *peer);
int merge_stream_join_alignment(struct merge_stream_peer *peer,struct ps_job *job);
void merge_stream_start(struct merge_stream_peer *peer);
int merge_stream_done(struct merge_stream_peer *peer);
int merge_stream_service(struct merge_stream_peer *peer,struct ps_job *job,
                         int (*write_rows)(void *,uint32_t,uint32_t,const uint16_t *),
                         int (*read_packed)(void *,unsigned,unsigned,unsigned,void *),
                         int (*read_bytes)(void *,unsigned,unsigned,void *,unsigned),
                         uint16_t *scratch,unsigned scratch_bytes,uint32_t *next_y);

struct merge_legacy_peer {
    struct mg_peer_control *control;
    struct merge_legacy_buffer *buffer;
    int (*cancelled)(void);
    unsigned bank,in_flight;
};

int merge_legacy_peer_open(struct merge_legacy_peer *peer,int (*cancelled)(void));
void merge_legacy_peer_close(struct merge_legacy_peer *peer);
int merge_legacy_peer_stage(struct merge_legacy_peer *peer,const void *lower,int packed,
                            const struct merge_alignment *alignment,unsigned scale,unsigned frame,unsigned count);
int merge_legacy_peer_finish(struct merge_legacy_peer *peer,unsigned short *lower,unsigned scale);
void merge_legacy_peer_fallback(void);
void z72_pixel_merge_peer_reset(void);
void z72_pixel_merge_peer_retry(void);
void z72_pixel_merge_peer_log(struct z72_diagnostic_log *log);
#endif

#endif
