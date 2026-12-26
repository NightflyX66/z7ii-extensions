/* SPDX-License-Identifier: MIT */
#include "lossless_state.h"

/* Nikon 14-bit lossless NEF stores signed differences from the preceding
 * sample of the same Bayer phase. These are the canonical code counts and
 * symbols of the format, corroborated against the C 1.70 encoding tables.
 * https://github.com/LibRaw/LibRaw/blob/master/src/decoders/decoders_dcraw.cpp#L849 */
static int merge_delta(unsigned value,unsigned length)
{
    unsigned limit=1u<<length;
    int delta=(int)(value&(limit-1u));
    if (length && (unsigned)delta<(limit>>1)) delta-=(int)(limit-1u);
    return delta;
}

static void merge_huffman(struct merge_codes *codes)
{
    static const unsigned char counts[]={0,1,4,2,2,3,1,2};
    static const unsigned char differences[]={7,6,8,5,9,4,10,3,11,12,2,0,1,13,14};
    unsigned index=0;
    unsigned char *lookup=codes->prefix;
    for (unsigned length=1;length<=8;++length) {
        for (unsigned i=0;i<counts[length-1];++i) {
            unsigned char entry=(unsigned char)((length<<4)|differences[index++]);
            unsigned span=1u<<(8-length);
            while (span--) *lookup++=entry;
        }
    }
    for (unsigned i=0;i<(1u<<MERGE_CODE_BITS);++i) {
        unsigned symbol=codes->prefix[i>>(MERGE_CODE_BITS-8)];
        unsigned length=symbol&15u,total=(symbol>>4)+length;
        /* A zero entry leaves longer codes for the general decoder. */
        codes->delta[i]=total<=MERGE_CODE_BITS ?
            (short)(16*merge_delta(i>>(MERGE_CODE_BITS-total),length)+(int)total) : 0;
    }
}

struct merge_bits {
    const unsigned char *cursor,*limit;
    /* Bits occupy the high end of the word. Next is the offset after limit. */
    z72_u32 bits,next;
    unsigned available;
};

static int merge_refill(struct merge_bits *stream,unsigned char *buffer,z72_u32 end,
                        struct merge_byte_source source)
{
    if (stream->next>end) return MERGE_DECODE_ERROR;
    unsigned left=end-stream->next;
    unsigned size=left>MERGE_READ_CHUNK ? MERGE_READ_CHUNK : left;
    if (!size) return MERGE_DECODE_ERROR;
    if (!source.read(source.ctx,stream->next,buffer,size))
        return MERGE_FILE_ERROR;
    stream->cursor=buffer;
    stream->limit=buffer+size;
    stream->next+=size;
    return 0;
}

static inline __attribute__((always_inline)) int merge_fill(
    struct merge_bits *stream,unsigned char *buffer,z72_u32 end,unsigned need,
    struct merge_byte_source source)
{
    while (stream->available<need) {
        if (stream->cursor==stream->limit) {
            int status=merge_refill(stream,buffer,end,source);
            if (status) return status;
        }
        if (stream->available<=16 && stream->limit-stream->cursor>=2) {
            unsigned word=((unsigned)stream->cursor[0]<<8)|stream->cursor[1];
            stream->bits|=word<<(16-stream->available);
            stream->cursor+=2;
            stream->available+=16;
        } else {
            stream->bits|=(unsigned)*stream->cursor++<<(24-stream->available);
            stream->available+=8;
        }
    }
    return 0;
}

static inline unsigned merge_decode_lossless(struct merge_reader *reader,struct merge_lossless *state,
                                    const struct merge_codes *codes,unsigned short *pixels,unsigned row,
                                    unsigned rows,struct merge_byte_source source)
{
    if (state->row>row) return MERGE_DECODE_ERROR;
    unsigned char *buffer=reader->buffer;
    struct merge_bits stream={buffer+reader->used,buffer+reader->count,state->bits,
        state->next+reader->count-reader->used,state->available};
    z72_u32 end=state->end;
    unsigned stop=row+rows;
    for (unsigned y=state->row;y<stop;++y) {
        int *previous=state->previous[y&1u];
        int predict=previous[0],other=previous[1];
        unsigned short *dest=pixels;
        for (unsigned x=0;x<NX_RAW_WIDTH;++x) {
            if (stream.available<MERGE_CODE_BITS) {
                unsigned status=merge_fill(&stream,buffer,end,MERGE_CODE_BITS,source);
                /* Up to four lookahead bits may be absent at the end of the strip. */
                if (status && (status!=MERGE_DECODE_ERROR || stream.available<8)) return status;
            }
            int entry=codes->delta[stream.bits>>(32-MERGE_CODE_BITS)];
            unsigned used=(unsigned)entry&15u;
            int difference=entry>>4;
            if (!used) {
                unsigned symbol=codes->prefix[stream.bits>>24];
                unsigned length=symbol&15u;
                used=(symbol>>4)+length;
                unsigned status=merge_fill(&stream,buffer,end,used,source);
                if (status) return status;
                difference=merge_delta(stream.bits>>(32-used),length);
            }
            if (used>stream.available) return MERGE_DECODE_ERROR;
            stream.bits<<=used;
            stream.available-=used;
            int value=predict+difference;
            if ((unsigned)value>=16384u) return MERGE_DECODE_ERROR;
            predict=other;
            other=value;
            *dest++=(unsigned short)value;
        }
        previous[0]=pixels[0];
        previous[1]=pixels[1];
        if (y>=row) pixels=dest;
    }
    state->row=stop;
    state->next=stream.next-(unsigned)(stream.limit-stream.cursor);
    state->bits=stream.bits;
    state->available=stream.available;
    reader->used=(unsigned)(stream.cursor-buffer);
    reader->count=(unsigned)(stream.limit-buffer);
    return 0;
}

static inline unsigned merge_decode_at(struct merge_reader *reader,struct merge_lossless *state,
                                       struct merge_lossless *checkpoints,unsigned short *recorded,
                                       const struct merge_codes *codes,unsigned short *pixels,
                                       unsigned row,unsigned rows,struct merge_byte_source source)
{
    unsigned end=row+rows,valid=*recorded;
    if (!valid) return MERGE_DECODE_ERROR;
    unsigned k=row>>MERGE_CHECKPOINT_SHIFT;
    if (k>=valid) k=valid-1u;
    if (state->row>row || checkpoints[k].row>state->row) {
        *state=checkpoints[k];
        reader->used=reader->count=0;
    }
    while (state->row<end) {
        unsigned at=state->row;
        if (!(at&(MERGE_CHECKPOINT_ROWS-1u)) && (at>>MERGE_CHECKPOINT_SHIFT)==valid &&
            valid<MERGE_CHECKPOINTS) {
            checkpoints[valid++]=*state;
            *recorded=(unsigned short)valid;
        }
        unsigned stop=((at>>MERGE_CHECKPOINT_SHIFT)+1u)<<MERGE_CHECKPOINT_SHIFT;
        if (stop>end) stop=end;
        unsigned first=row>at ? row : at;
        if (first>stop) first=stop;
        unsigned short *dest=first<stop ? pixels+(first-row)*NX_RAW_WIDTH : pixels;
        unsigned status=merge_decode_lossless(reader,state,codes,dest,first,stop-first,source);
        if (status) return status;
    }
    return 0;
}
