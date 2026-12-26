/* SPDX-License-Identifier: MIT */
#ifndef Z72_NEF_UNPACK_H
#define Z72_NEF_UNPACK_H

#include "nef_file.h"

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
_Static_assert(NX_RAW_WIDTH%16==0 && NX_ROW_BYTES%4==0,
               "Packed RAW rows have whole, aligned 16-sample groups");

static inline z72_u32 nx_packed_word(const unsigned char *input)
{
    z72_u32 word;
    __builtin_memcpy(&word,__builtin_assume_aligned(input,4),sizeof(word));
    return word;
}

static inline void nx_unpack_four(unsigned short *pixels,z72_u32 low,z72_u32 high)
{
    const z72_u32 pair01=(low&0x3fffu)|((low&0x0fffc000u)<<2);
    const z72_u32 pair23=(((low>>28)|(high<<4))&0x3fffu)|((high&0x00fffc00u)<<6);
    __builtin_memcpy(__builtin_assume_aligned(pixels,4),&pair01,sizeof(pair01));
    __builtin_memcpy(__builtin_assume_aligned(pixels+2,4),&pair23,sizeof(pair23));
}
#endif

static inline void nx_unpack_packed_rows(unsigned short *pixels,const unsigned char *input,unsigned rows)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!(((__UINTPTR_TYPE__)pixels|(__UINTPTR_TYPE__)input)&3u)) {
        for (unsigned y=0;y<rows;++y) {
            const unsigned char *packed=input+y*NX_ROW_BYTES;
            /* Four seven-byte groups span seven aligned words. Read each
             * word once and assemble the group windows in registers. */
            for (unsigned x=0;x<NX_RAW_WIDTH;x+=16,packed+=28,pixels+=16) {
                z72_u32 w0=nx_packed_word(packed),w1=nx_packed_word(packed+4);
                z72_u32 w2=nx_packed_word(packed+8),w3=nx_packed_word(packed+12);
                z72_u32 w4=nx_packed_word(packed+16),w5=nx_packed_word(packed+20);
                z72_u32 w6=nx_packed_word(packed+24);
                nx_unpack_four(pixels,w0,w1);
                nx_unpack_four(pixels+4,(w1>>24)|(w2<<8),(w2>>24)|(w3<<8));
                nx_unpack_four(pixels+8,(w3>>16)|(w4<<16),(w4>>16)|(w5<<16));
                nx_unpack_four(pixels+12,(w5>>8)|(w6<<24),w6>>8);
            }
        }
        return;
    }
#endif
    for (unsigned y=0;y<rows;++y) {
        const unsigned char *packed=input+y*NX_ROW_BYTES;
        for (unsigned x=0;x<NX_RAW_WIDTH;x+=4,packed+=7,pixels+=4) {
            pixels[0]=(packed[0]|(unsigned)packed[1]<<8)&0x3fffu;
            pixels[1]=((packed[1]>>6)|(unsigned)packed[2]<<2|(unsigned)packed[3]<<10)&0x3fffu;
            pixels[2]=((packed[3]>>4)|(unsigned)packed[4]<<4|(unsigned)packed[5]<<12)&0x3fffu;
            pixels[3]=(packed[5]>>2)|(unsigned)packed[6]<<6;
        }
    }
}

#endif
