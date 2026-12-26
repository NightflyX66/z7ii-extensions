/* SPDX-License-Identifier: MIT */
#ifndef Z72_CARD_SLAVE_H
#define Z72_CARD_SLAVE_H

#include "dual_host.h"

#define Z72_SLAVE_PRIVATE_BASE 0xc0100000u
#define Z72_SLAVE_PRIVATE_END 0xc1000000u
#define Z72_SLAVE_PRIVATE_TABLE 0xc18e4000u
#define Z72_SLAVE_SECTION_BYTES (1u<<20)
#define Z72_SLAVE_SECTION_UNCACHED 0x14422u
#define Z72_SLAVE_SECTION_CACHED 0x14426u
#define Z72_SLAVE_ALIASED(address) (Z72_PEER_BASE+((address)-0xc0000000u))
#define Z72_MASTER_ALIASED(address) (Z72_PEER_BASE+((address)-0xb0000000u))
#define Z72_MASTER_R5_ANCHOR 0xb18aedb8u
#define Z72_CARD_SLAVE_MAGIC 0x39574c53u

/* First in the card-loaded main entry. R5 publishes that entry's address. */
struct z72_card_slave_file {
    unsigned int magic, address, bytes, slot;
};

static inline unsigned int z72_card_stage_address(unsigned int bytes)
{
    return (Z72_SLAVE_PRIVATE_END-bytes)&~63u;
}

static inline unsigned int z72_card_ttbr(void)
{
    unsigned int value;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0" : "=r"(value));
    return value&0xffffc000u;
}

static inline int z72_card_slave_sections(const volatile unsigned int *table,unsigned int first)
{
    for (unsigned int i=0;i<((Z72_SLAVE_PRIVATE_END-Z72_SLAVE_PRIVATE_BASE)>>20);++i) {
        unsigned int section=first+(i<<20);
        if (table[section>>20]!=(section|Z72_SLAVE_SECTION_UNCACHED)) return 0;
    }
    return 1;
}

#endif
