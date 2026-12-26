/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_SEND_CHECK_H
#define Z72_ANDROID_MTA_SEND_CHECK_H
#include "send_check_table.h"

/* CRC-32 detects accidental corruption at the shared-memory handoffs. TLS
 * still authenticates all bytes sent on the network. */
static inline unsigned int mta_photo_crc(const unsigned char *data,unsigned int bytes)
{
    unsigned int crc=~0u;
    while (bytes && ((__UINTPTR_TYPE__)data&3u)) {
        crc=mta_crc_table[0][(crc^*data++)&255u]^(crc>>8);
        --bytes;
    }
    /* Both firmware CPUs are little-endian. Read an aligned word and apply
     * the four byte positions in parallel. Handle partial words bytewise. */
    while (bytes>=4u) {
        unsigned int word;
        __builtin_memcpy(&word,__builtin_assume_aligned(data,4),sizeof(word));
        word^=crc;
        crc=mta_crc_table[3][word&255u]^mta_crc_table[2][(word>>8)&255u]^
            mta_crc_table[1][(word>>16)&255u]^mta_crc_table[0][word>>24];
        data+=4;
        bytes-=4;
    }
    while (bytes--) crc=mta_crc_table[0][(crc^*data++)&255u]^(crc>>8);
    return ~crc;
}

#endif
