/* SPDX-License-Identifier: MIT */
#ifndef Z72_LUT_PEER_H
#define Z72_LUT_PEER_H

#include <stdint.h>
#include "film_grain.h"
#ifdef Z72_DATE_STAMP
#include "../date_stamp/stamp.h"
#endif
#ifdef Z72_SKIN_SOFTENING
#include "../skin_softening/peer.h"
#endif
enum {
    FULL_EDGE=256, COLUMN_WORDS=16, DIRECTORY_WORDS=65536*COLUMN_WORDS,
    Y_PATTERNS=4096, C_PATTERNS=16384,
    FULL_BYTES=DIRECTORY_WORDS*4+(Y_PATTERNS+2*C_PATTERNS)*32,
    WIDE_DIRECTORY=16+65536*80, WIDE_LIMIT=8*1024*1024+640*1024,
    RAW_BYTES=3*256*256*256, RAW_CHUNK=3*256*1024, RAW_CHUNKS=RAW_BYTES/RAW_CHUNK,
    CACHE_EDGE=32
};

enum { LUT_PEER_PROTOCOL=0x4c32375au,
#ifdef Z72_SKIN_SOFTENING
       LUT_PEER_VERSION=50, /* Skin softening channel. */
#elif defined(Z72_DATE_STAMP)
       LUT_PEER_VERSION=49, /* Production date stamp channel without trial counters. */
#else
       LUT_PEER_VERSION=47,
#endif
       FULL_ROWS=16, FULL_WIDTH=8256, LUT_STRENGTH_MAX=10, LUT_WEIGHT_FULL=256 };

static inline unsigned lut_strength_weight(unsigned step)
{
    return (step*LUT_WEIGHT_FULL+LUT_STRENGTH_MAX/2)/LUT_STRENGTH_MAX;
}
/* Every nonzero state keeps the master from replacing the table. */
enum { LUT_IDLE, LUT_CHECKING, LUT_GRADING, LUT_FILM_GRADING, LUT_COMBINED_GRADING,
       LUT_GLOW_GRADING, LUT_GLOW_COMBINED_GRADING };
enum lut_jpeg_gate {
    LUT_JPEG_UNSEEN, LUT_JPEG_CONTEXT, LUT_JPEG_OUTPUT, LUT_JPEG_ALREADY_SUBMITTED,
    LUT_JPEG_MODE, LUT_JPEG_SURFACE, LUT_JPEG_GRADED
};

struct lut_lane {
    _Alignas(64) struct { uint32_t serial,width,rows,weight; struct film_grain grain; } job;
    _Alignas(64) uint32_t completed;
    uint32_t rejected;
    _Alignas(64) unsigned char tile[2*FULL_ROWS*FULL_WIDTH];
};

/* The cross-E6 copy loop requires both planes together to span whole
 * 32-byte groups. Sixteen-row increments also align each DMA plane. */
static inline int lut_job_valid(uint32_t width,uint32_t rows,int chroma)
{
    return width && width<=FULL_WIDTH && !(width&3u) && rows && rows<=128 &&
           !(rows&15u) && width*rows<=(chroma ? 1u : 2u)*FULL_WIDTH*FULL_ROWS;
}

struct lut_worker_state { _Alignas(64) uint32_t value; };


enum { LUT_XPAN_JPEG_READY=1, LUT_XPAN_PREVIEWS_READY=2 };

struct lut_peer {
    /* The main E6 writes the header and table, only while consumers are idle. */
    _Alignas(64) struct {
        uint32_t enabled;
        uint32_t workers,generation,bytes,ticket,weight;
    } control;
    /* Grain strength, size and bias in bytes 0–2. Byte 3 holds the worker mask and glow settings. */
    _Alignas(64) uint32_t grain;
    _Alignas(64) uint32_t ready;
    _Alignas(64) uint32_t busy;
    uint32_t direct_request;
    struct lut_worker_state helper[2];
    struct lut_lane lanes[2];
    /* One writer per cache line. The allocation lives until power-off. */
    _Alignas(64) uint32_t reserve;
    _Alignas(64) struct { uint32_t sequence,address; } allocation;
    _Alignas(64) uint32_t heartbeat;
    _Alignas(64) struct { uint32_t held,release_cause; } resident;
    /* Sender and receiver own separate cache lines. Zero ticket cancels. */
    _Alignas(64) struct { uint32_t ticket,sent,seed,checksum; } stream;
    _Alignas(64) struct { uint32_t ticket,received,ready; } ack;
    _Alignas(64) unsigned char packed[2*RAW_CHUNK+255];
#ifdef Z72_PHOTO_XPAN
    _Alignas(64) uint32_t xpan_area;
    _Alignas(64) uint32_t xpan_ready;
#endif
#ifdef Z72_DATE_STAMP
    struct stamp_channel stamp;
#endif
#ifdef Z72_SKIN_SOFTENING
    struct z72_skin_peer skin;
#endif
};

/* The relocated mailbox only requires 64-byte alignment. Both address
 * views have the same low bits, so align the DMA slots within it. */
static inline unsigned char *lut_packed_slot(struct lut_peer *peer,uint32_t index)
{
    uintptr_t start=((uintptr_t)peer->packed+255u)&~(uintptr_t)255u;
    return (unsigned char *)start+(index&1u)*RAW_CHUNK;
}

extern struct lut_peer z72_jpeg_mailbox;
void z72_jpeg_start(void);
void z72_jpeg_reserve(void);

#endif
