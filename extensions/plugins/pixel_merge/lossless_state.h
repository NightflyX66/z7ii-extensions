/* SPDX-License-Identifier: MIT */
#ifndef Z72_MERGE_LOSSLESS_STATE_H
#define Z72_MERGE_LOSSLESS_STATE_H

#include "nef_file.h"

enum { MERGE_READ_CHUNK=0x10000, MERGE_CHECKPOINT_SHIFT=4,
       MERGE_CHECKPOINT_ROWS=1u<<MERGE_CHECKPOINT_SHIFT,
       MERGE_CHECKPOINTS=(NX_RAW_HEIGHT+MERGE_CHECKPOINT_ROWS-1)>>MERGE_CHECKPOINT_SHIFT };

struct merge_lossless {
    z72_u32 next, end, bits;
    unsigned available, row;
    int previous[2][2];
};

struct merge_reader {
    unsigned char *buffer;
    unsigned used, count;
};

enum { MERGE_CODE_BITS=12 };
struct merge_codes {
    unsigned char prefix[256];
    short delta[1u<<MERGE_CODE_BITS];
};
struct merge_byte_source {
    void *ctx;
    int (*read)(void *,unsigned,void *,unsigned);
};

#endif
