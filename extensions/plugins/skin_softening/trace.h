/* SPDX-License-Identifier: MIT */
#ifndef Z72_SKIN_TRACE_H
#define Z72_SKIN_TRACE_H

#include "peer.h"
#include "slave_peer.h"

static inline void z72_skin_record(struct z72_skin_stats *stats,int shared,uint32_t frame,uint32_t level,
                                   uint32_t faces,enum z72_skin_result result,uint32_t elapsed_us)
{
    __atomic_add_fetch(&stats->counts[result],1u,__ATOMIC_RELAXED);
    const uint32_t serial=__atomic_add_fetch(&stats->serial,1u,__ATOMIC_RELAXED);
    struct z72_skin_sample *sample=&stats->samples[(serial-1u)%Z72_SKIN_SAMPLES];
    /* Retire the previous entry before publishing a replacement. */
    __atomic_store_n(&sample->serial,0u,__ATOMIC_RELAXED);
    if (shared) z72_slave_peer_clean(sample,sizeof(*sample));
    __asm__ volatile("dmb sy" ::: "memory");
    __atomic_store_n(&sample->frame,frame,__ATOMIC_RELAXED);
    __atomic_store_n(&sample->level,level,__ATOMIC_RELAXED);
    __atomic_store_n(&sample->faces,faces,__ATOMIC_RELAXED);
    __atomic_store_n(&sample->result,result,__ATOMIC_RELAXED);
    __atomic_store_n(&sample->elapsed_us,elapsed_us,__ATOMIC_RELAXED);
    __atomic_store_n(&sample->serial,serial,__ATOMIC_RELEASE);
    if (shared) {
        z72_slave_peer_clean(sample,sizeof(*sample));
        z72_slave_peer_clean(stats,64u);
    }
}

#endif
