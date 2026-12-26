/* SPDX-License-Identifier: MIT */
#ifndef Z72_SKIN_PEER_H
#define Z72_SKIN_PEER_H

#include <stddef.h>
#include "skin.h"

enum { Z72_SKIN_TICKETS=8, Z72_SKIN_SAMPLES=32 };

/* Main writer only. The slave owns counters on their own cache line. */
struct z72_skin_ticket {
    _Alignas(64) uint32_t revision;
    uint32_t token,sequence,frame,geometry,native_faces,level;
};
struct z72_skin_sample {
    _Alignas(64) uint32_t serial;
    uint32_t frame,level,faces,result,elapsed_us;
};
struct z72_skin_stats {
    _Alignas(64) uint32_t serial;
    uint32_t counts[SKIN_RESULTS];
    struct z72_skin_sample samples[Z72_SKIN_SAMPLES];
};
_Static_assert(offsetof(struct z72_skin_stats,samples)==64,"Skin trace counters share one cache line");
struct z72_skin_peer {
    struct z72_skin_ticket ticket[Z72_SKIN_TICKETS];
    _Alignas(64) uint32_t level;
    _Alignas(64) struct { uint32_t matched,last_sequence,last_faces; } stats;
    struct z72_skin_stats trace;
};

struct z72_skin_peer *full_skin_jpeg_peer(void);

#endif
