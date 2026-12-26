/* SPDX-License-Identifier: MIT */
/* One producer, one optional CPU helper. A slot belongs to the producer
 * until READY and to the first task that claims it. The helper only runs
 * bounded computation on disjoint memory. No card, menu or HAL calls.
 * Before reusing any buffer the producer must withdraw an unclaimed
 * assignment or observe the helper's release. */
#ifndef PS_ASSIST_H
#define PS_ASSIST_H

/* Compare equal amounts of real work in four short windows. Pair the
 * middle two to limit startup bias. A tie favours the single core. */
typedef struct ps_trial {
    unsigned samples, solo, paired;
} ps_trial;

enum { PS_TRIAL_WINDOW = 8, PS_TRIAL_END = 4 * PS_TRIAL_WINDOW };

static inline int ps_trial_pair(const ps_trial *t)
{
    if (!t) return 1;
    if (t->samples >= PS_TRIAL_END) return t->paired < t->solo;
    return t->samples >= PS_TRIAL_WINDOW && t->samples < 3 * PS_TRIAL_WINDOW;
}

/* Returns true once, when the calibration finishes. */
static inline int ps_trial_add(ps_trial *t, unsigned elapsed)
{
    if (!t || t->samples >= PS_TRIAL_END) return 0;
    if (ps_trial_pair(t)) t->paired += elapsed;
    else t->solo += elapsed;
    return ++t->samples == PS_TRIAL_END;
}

typedef struct ps_assist {
    unsigned state;
    void (*run)(void *, unsigned, unsigned);
    void *ctx;
    unsigned a, b;
    ps_trial *trial;             /* optional, only accessed by the producer */
} ps_assist;

enum { PS_ASLEEP, PS_IDLE, PS_READY, PS_RUNNING };

static inline unsigned ps_assist_state(const ps_assist *q)
{
    return __atomic_load_n(&q->state, __ATOMIC_ACQUIRE);
}

static inline void ps_assist_offer(ps_assist *q, void (*run)(void *, unsigned, unsigned),
                                   void *ctx, unsigned a, unsigned b)
{
    q->run = run;
    q->ctx = ctx;
    q->a = a;
    q->b = b;
    __atomic_store_n(&q->state, PS_READY, __ATOMIC_RELEASE);
}

/* The producer can always reclaim a pending offer without waiting. */
static inline int ps_assist_withdraw(ps_assist *q)
{
    unsigned ready = PS_READY;
    return __atomic_compare_exchange_n(&q->state, &ready, PS_IDLE, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static inline int ps_assist_try(ps_assist *q)
{
    unsigned ready = PS_READY;
    if (ps_assist_state(q) != PS_READY ||
        !__atomic_compare_exchange_n(&q->state, &ready, PS_RUNNING, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;
    q->run(q->ctx, q->a, q->b);
    __atomic_store_n(&q->state, PS_IDLE, __ATOMIC_RELEASE);
    return 1;
}
#endif
