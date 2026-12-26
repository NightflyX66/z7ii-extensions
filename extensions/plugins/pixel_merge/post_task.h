/* SPDX-License-Identifier: MIT */
#ifndef Z72_MERGE_POST_TASK_H
#define Z72_MERGE_POST_TASK_H

#include <stdint.h>
#include "../../sdk/core/subject_af_slave_task.h"

/* Slave RTOS calls for the second core, as in the JPEG and Bird AF helpers. */
#define POST_NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))

static inline unsigned post_core(void)
{
    uint32_t mpidr;
    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(mpidr));
    return mpidr&255u;
}

/* Both cores share the 48 MHz physical counter. */
static inline uint32_t post_clock(void)
{
    uint32_t low,high;
    __asm__ volatile("isb\n\tmrrc p15,0,%0,%1,c14" : "=&r"(low),"=&r"(high) :: "memory");
    return low;
}

static inline void post_sleep(void) { POST_NATIVE(0x10036009u,int,unsigned)(1u); }
static inline void post_barrier(void) { __asm__ volatile("dsb sy" ::: "memory"); }
/* A wake sent before the task sleeps is kept by the RTOS. */
static inline int post_task_wait(void) { return POST_NATIVE(0x1003edd0u,int,int)(-1); }
static inline void post_task_wake(int id) { POST_NATIVE(0x1003f000u,int,int)(id); }

static inline int post_task_start(void (*entry)(void),unsigned core)
{
    const struct z72_af_slave_task task={.attributes=0x20001u,.entry=entry,.priority=85,
                                         .stack_size=8192,.affinity=1u<<core};
    int id=POST_NATIVE(0x1003bc3cu,int,const void *)(&task);
    return id>0 && POST_NATIVE(0x1003c2f0u,int,int,uint32_t)(id,0)>=0 ? id : 0;
}
#endif
