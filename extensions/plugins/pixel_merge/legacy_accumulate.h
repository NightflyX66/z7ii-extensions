/* SPDX-License-Identifier: MIT */
#ifndef Z72_PIXEL_MERGE_LEGACY_ACCUMULATE_H
#define Z72_PIXEL_MERGE_LEGACY_ACCUMULATE_H

#include "nef_file.h"

enum { MERGE_ROWS=8, MERGE_PEER_HALF_ROWS=MERGE_ROWS/2 };
struct merge_alignment {
    int x,y;
    unsigned subx,suby;
};

/* A split starts at an even raw row so Bayer phase is the same on both sides. */
_Static_assert(!(MERGE_PEER_HALF_ROWS&1),"Split must preserve Bayer parity");
static inline void merge_accumulate_rows(unsigned short *band,const unsigned short *pixels,
                                         const struct merge_alignment *plan,unsigned scale,unsigned rows)
{
    static const unsigned char channels[2][2]={{0,1},{1,2}};
    unsigned xphase=(unsigned)plan->x&1u, yphase=(unsigned)plan->y&1u;
    unsigned step=3*scale,stride=NX_IMAGE_WIDTH*step;
    for (unsigned y=0;y<rows;++y) {
        const unsigned short *row=pixels+y*NX_RAW_WIDTH+NX_IMAGE_LEFT+plan->x;
        unsigned short *pixel=band+(y*scale+plan->suby)*stride+3*plan->subx;
        const unsigned char *cfa=channels[(y+yphase)&1u];
        unsigned first=cfa[xphase],second=step+cfa[xphase^1u];
        for (unsigned x=0;x<NX_IMAGE_WIDTH;x+=2,pixel+=2*step) {
            pixel[first]+=row[x];
            pixel[second]+=row[x+1];
        }
    }
}

#endif
