/* SPDX-License-Identifier: MIT */
#ifndef Z72_SELF_TIMER_LAMP_H
#define Z72_SELF_TIMER_LAMP_H

/* C 1.70 light service queue entry, built by 0x103d355a and 0x103d3610. */
struct lamp_command {
    unsigned char source,channel,stop,brightness;
    unsigned blink,period,on_time,duration,deadline,token,callback;
};
_Static_assert(sizeof(struct lamp_command)==32,"C 1.70 light command size");

/* Capture presets 0 (blink) and 1 (steady) both use source 1. AF assist
 * uses source 0 and red-eye reduction uses 2 on the same front lamp. */
static inline int self_timer_lamp_suppress(
    unsigned enabled,const struct lamp_command *request,struct lamp_command *result)
{
    if (enabled || request->source!=1 || request->channel!=0 || request->stop ||
        request->callback!=0x10228745u) return 0;

    /* Report a steady start without driving the lamp. 0x103d328e keeps
     * the completion callback but schedules no blink timer. Reporting
     * STOP here would drop the callback that releases the shutter when
     * the real stop arrives (0x1022a530). */
    *result=*request;
    result->blink=0;
    return 1;
}

#endif
