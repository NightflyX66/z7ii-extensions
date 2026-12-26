/* SPDX-License-Identifier: MIT */
#include "legacy_accumulate.h"
enum {
    MERGE_SHIFT_ONE=16, MERGE_SHIFT_LIMIT=8,
    MERGE_PROBE_BANDS=64, MERGE_PROBE_TILES=8, MERGE_PROBE_POINTS=32
};

struct merge_offset { int x,y; };

static inline struct merge_alignment merge_nominal(unsigned frame,unsigned scale)
{
    static const unsigned char x[]={0,1,1,0}, y[]={0,0,1,1};
    unsigned phase=scale==2 ? (frame>>2)&3u : 0;
    /* In the RAW, the image moves left for a positive X command and down
     * for a positive Y command. A half-Y step uses the next source row
     * to land on the positive half-row of the output grid. */
    return (struct merge_alignment){-(int)x[frame&3u],(int)(y[frame&3u]+y[phase]),
                                    x[phase],y[phase]};
}

static inline struct merge_offset merge_nominal_offset(const struct merge_alignment *plan)
{
    return (struct merge_offset){plan->x*MERGE_SHIFT_ONE-(int)plan->subx*8,
                                 plan->y*MERGE_SHIFT_ONE-(int)plan->suby*8};
}

static unsigned merge_abs(int value)
{
    return (unsigned)(value<0 ? -value : value);
}

static inline int merge_near(struct merge_offset a,struct merge_offset b,unsigned limit)
{
    return merge_abs(a.x-b.x)<=limit && merge_abs(a.y-b.y)<=limit;
}
