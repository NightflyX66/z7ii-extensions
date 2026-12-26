/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <string.h>
#include "../plugins/self_timer_lamp/lamp.h"

static void check(struct lamp_command request,int suppress)
{
    struct lamp_command original=request,result={0},untouched={0};
    assert(!self_timer_lamp_suppress(1,&request,&result));
    assert(!memcmp(&result,&untouched,sizeof(result)));
    assert(self_timer_lamp_suppress(0,&request,&result)==suppress);
    assert(!memcmp(&request,&original,sizeof(request)));
    if (suppress) {
        assert(!result.stop && !result.blink && result.callback==request.callback);
        original.blink=0;
        assert(!memcmp(&result,&original,sizeof(result)));
    } else {
        assert(!memcmp(&result,&untouched,sizeof(result)));
    }
}

int main(void)
{
    struct lamp_command request={
        .source=1,.brightness=80,.blink=1,.period=500,.on_time=250,
        .token=~0u,.callback=0x10228745u
    };
    check(request,1); /* Long countdown, flashing. */
    request.blink=request.period=request.on_time=0;
    check(request,1); /* Final two seconds and short inter-shot delays. */
    request.stop=1;
    check(request,0); /* Completion and cancellation must pass through. */
    request.stop=0;
    request.source=0;
    check(request,0); /* AF assist. */
    request.source=2;
    check(request,0); /* Red-eye reduction. */
    request.source=1;
    request.channel=1;
    check(request,0);
    request.channel=0;
    request.callback=0;
    check(request,0);
    return 0;
}
