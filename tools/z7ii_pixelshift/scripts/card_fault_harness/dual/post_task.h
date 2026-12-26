/* SPDX-License-Identifier: MIT */
/* The slave RTOS calls used by post_parallel.h, backed by host threads. */
#pragma once
#include <stdint.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

unsigned post_core(void);
int post_task_start(void (*entry)(void),unsigned core);
int post_task_wait(void);
void post_task_wake(int id);

static inline uint32_t post_clock(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint32_t)(t.tv_sec*48000000ull+t.tv_nsec*48ull/1000ull);
}
static inline void post_sleep(void) { usleep(25); }
static inline void post_barrier(void) { atomic_thread_fence(memory_order_seq_cst); }
