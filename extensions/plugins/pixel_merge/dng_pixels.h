/* SPDX-License-Identifier: MIT */
static void merge_dng_band(unsigned short *band,unsigned pixels,unsigned repeated)
{
    /* Preserve fractional averages in the 16-bit sample range. */
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (repeated<=1 && !((__UINTPTR_TYPE__)band&3u)) {
        /* Two pixels are three words: R G, B R and G B. A sample has 14 bits and a sum of two
         * has 15, so no shift can reach the neighbouring sample. */
        const unsigned shift=1u-repeated;
        unsigned *word=__builtin_assume_aligned(band,4);
        for (;pixels>=2;pixels-=2,word+=3) {
            unsigned rg=word[0],br=word[1],gb=word[2];
            word[0]=(rg+(rg&0xffffu))<<shift;
            word[1]=br<<(1u+shift);
            word[2]=(gb+(gb&0xffff0000u))<<shift;
        }
        band=(unsigned short *)word;
    }
#endif
    for (unsigned i=0;i<pixels;++i,band+=3) {
        band[0]<<=2-repeated;
        band[1]<<=1-repeated;
        band[2]<<=2-repeated;
    }
}
