/* SPDX-License-Identifier: MIT */
#ifndef Z72_MERGE_POST_WINDOW_H
#define Z72_MERGE_POST_WINDOW_H

#include <stdint.h>

/* The slave maps the master's 0xb0000000..0xbfffffff at 0x40000000, uncached (boot table of
 * the slave firmware). Only buffers of the master's own memory pools are ever addressed. */
enum { MERGE_WINDOW_PEER=0xb0000000u, MERGE_WINDOW_VA=0x40000000u,
       MERGE_POOL_FIRST=0xb2c00000u, MERGE_POOL_LAST=0xb5f00000u };

static inline int merge_window_range(uint32_t address,uint32_t bytes)
{
    return !(address&63u) && bytes && address>=MERGE_POOL_FIRST && address<MERGE_POOL_LAST &&
           bytes<=MERGE_POOL_LAST-address;
}

/* Every section must still be the stock identity mapping, uncached or cached. */
static inline int merge_window_sections(uint32_t table,uint32_t address,uint32_t bytes,uint32_t attributes)
{
    for (uint32_t page=address>>20;page<=(address+bytes-1u)>>20;++page)
        if (((const volatile uint32_t *)table)[page]!=((page<<20)|attributes)) return 0;
    return 1;
}

#ifdef Z72_SUBJECT_AF_SLAVE
static inline unsigned char *merge_window_map(uint32_t address,uint32_t bytes)
{
    if (!merge_window_range(address,bytes)) return 0;
    uint32_t local=address-MERGE_WINDOW_PEER+MERGE_WINDOW_VA;
    return merge_window_sections(0xc18e4000u,local,bytes,0x14422u) ? (unsigned char *)local : 0;
}
#else
static inline uint32_t merge_window_address(const void *data,uint32_t bytes)
{
    uint32_t address=(uint32_t)data;
    return merge_window_range(address,bytes) &&
           merge_window_sections(0xb2b74000u,address,bytes,0x14426u) ? address : 0;
}
#endif
#endif
