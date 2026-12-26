/* SPDX-License-Identifier: MIT */
enum {
    NEFX_PREVIEW_W=640, NEFX_PREVIEW_H=424, NEFX_PREVIEW_HEADER=16,
    NEFX_PREVIEW_BYTES=NEFX_PREVIEW_HEADER+NEFX_PREVIEW_W*NEFX_PREVIEW_H*6,
    NEFX_RESULT_BYTES=16, NEFX_NOTE_GROWTH=2*NX_ENTRY
};
struct merge_nefx {
    unsigned char *preview;
    unsigned preview_offset,raw_offset,rows,next_preview_row;
};

static unsigned nefx_linear_sample(const unsigned short *samples,unsigned i,unsigned repeated)
{
    return samples[i]>>(repeated+(i==1));
}

/* Sample the corrected linear image at the center of each preview cell. */
static inline unsigned nefx_preview_source(unsigned index,unsigned scale)
{
    return (2*index+1)*MERGE_HEIGHT*scale/(2*NEFX_PREVIEW_H);
}

static void nefx_preview_row(unsigned char *preview,unsigned index,const unsigned short *row,
                             unsigned scale,unsigned repeated)
{
    unsigned width=MERGE_WIDTH*scale;
    unsigned char *dest=preview+NEFX_PREVIEW_HEADER+6*NEFX_PREVIEW_W*index;
    for (unsigned x=0;x<NEFX_PREVIEW_W;++x) {
        const unsigned short *pixel=row+3*((2*x+1)*width/(2*NEFX_PREVIEW_W));
        for (unsigned c=0;c<3;++c) nx_put(dest+6*x+2*c,nefx_linear_sample(pixel,c,repeated),2);
    }
}

#ifndef Z72_SUBJECT_AF_SLAVE
static void nefx_preview_band(struct merge_nefx *nefx,const unsigned short *band,unsigned rows,
                              unsigned scale,unsigned repeated)
{
    while (nefx->next_preview_row<NEFX_PREVIEW_H) {
        unsigned y=nefx_preview_source(nefx->next_preview_row,scale);
        if (y>=nefx->rows+rows) break;
        nefx_preview_row(nefx->preview,nefx->next_preview_row++,band+(y-nefx->rows)*MERGE_WIDTH*scale*3,
                         scale,repeated);
    }
    nefx->rows+=rows;
}
#endif

static unsigned nefx_pack_band(unsigned short *band,unsigned pixels,unsigned repeated)
{
    /* Preserve the RAW black level and white balance stored in the MakerNote. */
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!((__UINTPTR_TYPE__)band&3u) && !(pixels&15u)) {
        /* Sixteen pixels are 24 words of two samples: R G, B R and G B. Each gives 28 bits, so
         * eight of them pack into seven words. The output never passes the next input. */
        const unsigned *in=__builtin_assume_aligned(band,4);
        unsigned *out=__builtin_assume_aligned(band,4);
        const unsigned one=repeated,two=repeated+1u;
#define NEFX_RG(w) ((((w)&0xffffu)>>one)|((w)>>(16u+two)<<14))
#define NEFX_BR(w) ((((w)&0xffffu)>>one)|((w)>>(16u+one)<<14))
#define NEFX_GB(w) ((((w)&0xffffu)>>two)|((w)>>(16u+one)<<14))
#define NEFX_NEXT(k,pair) next=in[k]; next=pair(next); out[(k)-1]=held>>(4*((k)-1))|next<<(32-4*(k)); held=next;
#define NEFX_EIGHT(a,b,c) { \
            unsigned held=in[0],next; held=a(held); \
            NEFX_NEXT(1,b) NEFX_NEXT(2,c) NEFX_NEXT(3,a) NEFX_NEXT(4,b) NEFX_NEXT(5,c) NEFX_NEXT(6,a) \
            NEFX_NEXT(7,b) in+=8; out+=7; }
        for (unsigned i=0;i<pixels;i+=16) {
            NEFX_EIGHT(NEFX_RG,NEFX_BR,NEFX_GB)
            NEFX_EIGHT(NEFX_GB,NEFX_RG,NEFX_BR)
            NEFX_EIGHT(NEFX_BR,NEFX_GB,NEFX_RG)
        }
#undef NEFX_EIGHT
#undef NEFX_NEXT
#undef NEFX_GB
#undef NEFX_BR
#undef NEFX_RG
        return pixels*21/4;
    }
#endif
    for (unsigned i=0;i<pixels;++i)
        for (unsigned c=0;c<3;++c) band[3*i+c]=(unsigned short)nefx_linear_sample(band+3*i,c,repeated);
    unsigned char *dest=(unsigned char *)band;
    /* Compact forward in the same buffer after loading all four input samples. */
    for (unsigned i=0;i<pixels*3;i+=4,dest+=7) {
        unsigned a=band[i],b=band[i+1],c=band[i+2],d=band[i+3];
        nx_put(dest,a|(b<<14)|(c<<28),4);
        nx_put(dest+4,(c>>4)|(d<<10),3);
    }
    return pixels*21/4;
}
