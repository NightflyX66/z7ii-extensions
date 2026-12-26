/* SPDX-License-Identifier: MIT */
/* Split the work on a strip between the two cores of the slave. The caller always takes part,
 * so a helper that is late or missing costs time but never blocks a merge. */
#include "post_task.h"

enum { POST_JOB_IDLE, POST_JOB_READY, POST_JOB_JOINED, POST_CORES=2,
       POST_SPIN_TICKS=48u*300u };  /* 300 us: a sleeping task takes longer to come back */

static struct {
    _Alignas(64) unsigned state,next,core;
    void (*run)(unsigned item,unsigned lane);
    unsigned count,helped;
} post_job;
static int post_helper[POST_CORES],post_helpers_started;

static void post_run_items(unsigned lane)
{
    for (;;) {
        unsigned item=__atomic_fetch_add(&post_job.next,1u,__ATOMIC_RELAXED);
        if (item>=post_job.count) return;
        post_job.run(item,lane);
        if (lane) ++post_job.helped;
    }
}

static int post_help(void)
{
    if (__atomic_load_n(&post_job.state,__ATOMIC_ACQUIRE)!=POST_JOB_READY ||
        __atomic_load_n(&post_job.core,__ATOMIC_RELAXED)!=post_core()) return 0;
    unsigned state=POST_JOB_READY;
    if (!__atomic_compare_exchange_n(&post_job.state,&state,POST_JOB_JOINED,0,
                                     __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) return 0;
    post_run_items(1);
    __atomic_store_n(&post_job.state,POST_JOB_IDLE,__ATOMIC_RELEASE);
    return 1;
}

static void post_helper_task(void)
{
    for (;;) {
        if (post_task_wait()<0) {
            post_sleep();
            continue;
        }
        /* The next step of the same strip usually follows at once. */
        uint32_t start=post_clock();
        while (post_clock()-start<POST_SPIN_TICKS) if (post_help()) start=post_clock();
    }
}

/* Called once per merge. The tasks stay asleep between merges. */
static void post_helpers_start(void)
{
    if (post_helpers_started) return;
    post_helpers_started=1;
    for (unsigned core=0;core<POST_CORES;++core) post_helper[core]=post_task_start(post_helper_task,core);
}

/* Run the items 0..count-1 in any order. Lane 0 is the caller and lane 1 the helper. */
static void post_parallel(void (*run)(unsigned,unsigned),unsigned count)
{
    unsigned other=post_core()^1u;
    post_job.run=run;
    post_job.count=count;
    __atomic_store_n(&post_job.next,0,__ATOMIC_RELAXED);
    int help=count>1 && other<POST_CORES && post_helper[other];
    if (help) {
        __atomic_store_n(&post_job.core,other,__ATOMIC_RELAXED);
        __atomic_store_n(&post_job.state,POST_JOB_READY,__ATOMIC_RELEASE);
        post_task_wake(post_helper[other]);
    }
    post_run_items(0);
    if (!help) return;
    unsigned state=POST_JOB_READY;
    if (__atomic_compare_exchange_n(&post_job.state,&state,POST_JOB_IDLE,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return;
    /* A helper that took an item must finish it before the buffers are used again. */
    uint32_t start=post_clock();
    while (__atomic_load_n(&post_job.state,__ATOMIC_ACQUIRE)!=POST_JOB_IDLE)
        if (post_clock()-start>=8u*POST_SPIN_TICKS) post_sleep();
}
