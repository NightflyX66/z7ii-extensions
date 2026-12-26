/* SPDX-License-Identifier: MIT */
#include "../legacy_accumulate.h"

enum {
    LEGACY_PEER_FRAMES=4,
    LEGACY_PEER_FRAME_BYTES=MERGE_PEER_HALF_ROWS*NX_RAW_WIDTH*2,
    LEGACY_PEER_MAX_PIXELS=NX_IMAGE_WIDTH*MERGE_PEER_HALF_ROWS*4
};

struct merge_legacy_batch {
    _Alignas(64) unsigned first;
    unsigned last,scale,count;
    struct merge_alignment align[LEGACY_PEER_FRAMES];
    unsigned packed[LEGACY_PEER_FRAMES];
};

struct merge_legacy_buffer {
    _Alignas(64) struct merge_legacy_batch batch[2];
    _Alignas(64) unsigned char input[2][LEGACY_PEER_FRAMES][LEGACY_PEER_FRAME_BYTES];
    _Alignas(64) unsigned short decoded[MERGE_PEER_HALF_ROWS*NX_RAW_WIDTH];
    _Alignas(64) unsigned short result[LEGACY_PEER_MAX_PIXELS*3];
};

static inline uint32_t merge_legacy_output_bytes(unsigned scale)
{
    return NX_IMAGE_WIDTH*MERGE_PEER_HALF_ROWS*scale*scale*6u;
}

static inline uint32_t merge_legacy_input_bytes(int packed)
{
    return packed ? MERGE_PEER_HALF_ROWS*NX_ROW_BYTES : LEGACY_PEER_FRAME_BYTES;
}

_Static_assert(!(LEGACY_PEER_FRAME_BYTES&63u),"Peer input slots must not share cache lines");

#ifdef Z72_SUBJECT_AF_SLAVE
#include "nef_unpack.h"

static unsigned merge_legacy_peer_work(struct merge_legacy_buffer *buffer,unsigned bank)
{
    struct merge_legacy_batch *batch=&buffer->batch[bank];
    z72_slave_peer_invalidate(batch,sizeof(*batch));
    unsigned scale=batch->scale;
    if ((scale!=1 && scale!=2) || (batch->count!=2 && batch->count!=LEGACY_PEER_FRAMES)) return 0;
    uint32_t bytes=merge_legacy_output_bytes(scale);
    if (batch->first) ps_zero(buffer->result,bytes);
    for (unsigned i=0;i<batch->count;++i) {
        const struct merge_alignment *plan=&batch->align[i];
        int packed=batch->packed[i]!=0;
        if (plan->x< -NX_IMAGE_LEFT || plan->x>NX_RAW_WIDTH-NX_IMAGE_WIDTH-NX_IMAGE_LEFT ||
            plan->subx>=scale || plan->suby>=scale) return 0;
        const unsigned char *input=buffer->input[bank][i];
        z72_slave_peer_invalidate(input,merge_legacy_input_bytes(packed));
        const unsigned short *raw=(const void *)input;
        if (packed) {
            nx_unpack_packed_rows(buffer->decoded,input,MERGE_PEER_HALF_ROWS);
            raw=buffer->decoded;
        }
        merge_accumulate_rows(buffer->result,raw,plan,scale,MERGE_PEER_HALF_ROWS);
    }
    if (batch->last) z72_slave_peer_clean(buffer->result,bytes);
    return 1;
}
#endif
