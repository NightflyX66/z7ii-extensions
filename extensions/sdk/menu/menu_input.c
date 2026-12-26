/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "menu_input.h"
#include "menu_scroll_trace.h"
#include "user_settings.h"

enum { INPUT_SLOT=0xb1824f14u, INPUT_NATIVE=0x1044f6e1u };
static int installed_clients;

static z72_u32 dispatch(z72_u32 event,z72_u32 message,z72_u32 c,z72_u32 d)
{
#if Z72_MENU_SCROLL_TRACE
    /* Observe the menu from its first event, even before a list is touched. */
    if (event==3) SCROLL_TRACE("INPUT",event);
    else z72_scroll_trace_record(0,0);
#endif
    z72_user_settings_update();
    const struct z72_menu_input_client *client=0;
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_menu_input_client *candidate=z72_feature_registry[i]->menu_input;
        if (candidate && candidate->active()) {
            client=candidate;
            break;
        }
    }
    z72_u32 result=0;
    z72_menu_input_fn native=(z72_menu_input_fn)INPUT_NATIVE;
    if (client && client->route) result=client->route(event,message,c,d,native);
    else if (!client || !client->consume || !client->consume(event,message))
        result=native(event,message,c,d);
    if (client && client->after) client->after();
    z72_user_settings_finish_resets();
    return result;
}

int z72_menu_input_prepare(void)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        installed_clients|=feature->menu_input!=0 || feature->settings_profiles!=0;
    }
    return !installed_clients || (*(const volatile z72_u32 *)INPUT_SLOT==INPUT_NATIVE &&
        *(const volatile unsigned short *)(INPUT_NATIVE-1u)==0xb538u);
}

void z72_menu_input_install(void)
{
    if (installed_clients)
        __atomic_store_n((volatile z72_u32 *)INPUT_SLOT,(z72_u32)dispatch,__ATOMIC_RELEASE);
}

void z72_menu_input_wake(void)
{
    if (*(const volatile unsigned char *)0xb1824f0cu!=1 ||
        *(const volatile z72_u32 *)INPUT_SLOT!=(z72_u32)dispatch) return;
    /* Post the native GuiMnu input event without queuing a key. */
    z72_u32 event=((z72_u32 (*)(void))0x10634031u)();
    ((void (*)(z72_u32,z72_u32))0x10634089u)(event,2);
}

enum { MENU_TIMER_SLOT=0x0fu, MENU_TIMER_TABLE=0xb201b80cu, MENU_TIMER_WORDS=6 };

static const volatile z72_u32 *menu_timer(void)
{
    return (const volatile z72_u32 *)MENU_TIMER_TABLE+MENU_TIMER_SLOT*MENU_TIMER_WORDS;
}

int z72_menu_timer_schedule(z72_u32 delay,void (*callback)(void))
{
    const volatile z72_u32 *timer=menu_timer();
    if (timer[0]) return timer[4]==(z72_u32)callback;
    if (!((int (*)(z72_u32,z72_u32,void (*)(void)))0x10633e05u)(MENU_TIMER_SLOT,delay,callback)) return 0;
    ((void (*)(z72_u32,z72_u32))0x10633f77u)(MENU_TIMER_SLOT,1);
    return 1;
}

void z72_menu_timer_cancel(void (*callback)(void))
{
    const volatile z72_u32 *timer=menu_timer();
    if (timer[0] && timer[4]==(z72_u32)callback)
        ((void (*)(z72_u32))0x10633e3fu)(MENU_TIMER_SLOT);
}
