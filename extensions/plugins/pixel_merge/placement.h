/* SPDX-License-Identifier: MIT */
/* Was each frame taken at its nominal position? The reference greens are compared with the frame
 * at that position and one raw pixel around it. A frame that matches clearly better elsewhere
 * was not where the merge puts it. */
enum {
    MERGE_PLACES=9, MERGE_PLACE_NOMINAL=4, MERGE_PLACE_SAMPLES_LOG2=11, MERGE_PLACE_TILES=5,
    MERGE_PLACE_POINTS=MERGE_PROBE_TILES*MERGE_PROBE_POINTS, MERGE_PLACE_ROWS=2,
    MERGE_PLACE_BAND=MERGE_PLACE_ROWS*MERGE_PLACE_POINTS
};
_Static_assert(1u<<MERGE_PLACE_SAMPLES_LOG2==MERGE_PROBE_POINTS*MERGE_PROBE_BANDS,"One probe row per band");

struct merge_place { long long square; int sum; };
static struct merge_place merge_places[MERGE_PROBE_TILES][MERGE_PLACES];

/* Green at any raw site, x128: the green half of a 5x5 binomial filter. Both halves weigh every
 * row and column alike, so a straight edge gives the same value on a green site and beside it,
 * and their noise differs by under 2 percent. Neither may favour one position. */
static int merge_place_green(const unsigned short *p,int green)
{
    const int w=MERGE_RAW_WIDTH;
    if (green)
        return 36*p[0]+6*(p[-2*w]+p[2*w]+p[-2]+p[2])+(p[-2*w-2]+p[-2*w+2]+p[2*w-2]+p[2*w+2])+
            16*(p[-w-1]+p[-w+1]+p[w-1]+p[w+1]);
    return 24*(p[-w]+p[w]+p[-1]+p[1])+4*(p[-2*w-1]+p[-2*w+1]+p[2*w-1]+p[2*w+1]+
                                         p[-w-2]+p[-w+2]+p[w-2]+p[w+2]);
}

/* Without a nominal shift it stores the reference, smoothed like the frames: a sharp reference
 * would match a strong edge better one pixel off. The reference at p is the frame at p+nominal,
 * a multiple of half a pixel, x -1.5..0 and y 0..1.5. The filter and the positions one pixel
 * around need rows that the 8-row band only has from its row 3 for a shift under one row, and
 * from its row 2 for the others. Both rows of the reference are kept. */
static void merge_place_band(const unsigned short *raw,int *reference,const struct merge_offset *shift)
{
    const unsigned short *rows[MERGE_PLACE_ROWS]={raw+2*MERGE_RAW_WIDTH+MERGE_LEFT+17,
                                                 raw+3*MERGE_RAW_WIDTH+MERGE_LEFT+16};
    if (!shift) {
        for (unsigned row=0;row<MERGE_PLACE_ROWS;++row)
            for (unsigned n=0;n<MERGE_PLACE_POINTS;++n) *reference++=merge_place_green(rows[row]+32*n,1);
        return;
    }
    int x=shift->x>>4,y=shift->y>>4,half_x=(shift->x>>3)&1,half_y=(shift->y>>3)&1;
    const unsigned short *p=rows[!y];
    if (!y) reference+=MERGE_PLACE_POINTS;
    for (unsigned tile=0;tile<MERGE_PROBE_TILES;++tile) {
        for (unsigned n=0;n<MERGE_PROBE_POINTS;++n,p+=32,++reference) {
            int green[4][4];
            for (int j=0;j<3+half_y;++j)
                for (int i=0;i<3+half_x;++i) {
                    int dx=x+i-1,dy=y+j-1;
                    green[j][i]=merge_place_green(p+dy*MERGE_RAW_WIDTH+dx,!((dx+dy)&1));
                }
            struct merge_place *place=merge_places[tile];
            for (int j=0;j<3;++j)
                for (int i=0;i<3;++i,++place) {
                    int value=green[j][i]+green[j][i+half_x]+green[j+half_y][i]+green[j+half_y][i+half_x];
                    int d=(*reference*4-value)>>6;
                    place->square+=(long long)d*d;
                    place->sum+=d;
                }
        }
    }
}

static inline int merge_place_displaced(void)
{
    unsigned displaced=0,placed=0;
    for (unsigned tile=0;tile<MERGE_PROBE_TILES;++tile) {
        long long nominal=0,other=0;
        for (unsigned i=0;i<MERGE_PLACES;++i) {
            /* Centered, so that a brightness change does not count. */
            const struct merge_place *place=&merge_places[tile][i];
            long long energy=place->square-(((long long)place->sum*place->sum)>>MERGE_PLACE_SAMPLES_LOG2);
            if (i==MERGE_PLACE_NOMINAL) nominal=energy;
            else if (!i || energy<other) other=energy;
        }
        displaced+=nominal>other+(other>>3);
        placed+=other>nominal+(nominal>>3);
    }
    /* A displaced frame moves everywhere. A curtain or a tree that moves can fill a third of
     * the picture, so more than half of its width must agree. */
    return displaced>=MERGE_PLACE_TILES && displaced>placed;
}
