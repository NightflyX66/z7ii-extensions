/* SPDX-License-Identifier: MIT */
#include "focus_assist.h"
#include "extension_settings.h"
#include "f2_menu.h"
#include "photo_capture_state.h"
#include "value_images.h"

typedef z72_u32 u32;
enum {
    BUTTONS=(1u<<Z72_F2_BUTTONS)-1u,
    BUTTON_SHIFT=2, HOLD_MS=600, BADGE_MS=2000, PRESS_HANDLED=2
};
static u32 settings,started[Z72_F2_BUTTONS];
static u32 badge_started;
static int badge_pending,badge_visible;

static int valid(u32 value)
{
    return !(value&~(MF_RING_REVERSED|MF_RING_PERSISTENT|(BUTTONS<<BUTTON_SHIFT)));
}

static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("MFRING",0x3147524du,valid);

static u32 current(void) { return __atomic_load_n(&settings,__ATOMIC_ACQUIRE); }

void mf_ring_load(void)
{
    int value=extension_settings_select(&config);
    __atomic_store_n(&settings,value<0 ? 0 : (u32)value,__ATOMIC_RELEASE);
}

static int save(u32 value)
{
    u32 prior=current();
    if (prior==value) return 1;
    if (!extension_settings_save(&config,value)) return 0;
    __atomic_store_n(&settings,value,__ATOMIC_RELEASE);
    if ((prior^value)&MF_RING_REVERSED) badge_pending=1;
    return 1;
}

int mf_ring_option_enabled(enum mf_ring_option option) { return (current()&option)!=0; }

int mf_ring_save_option(enum mf_ring_option option,int enabled)
{
    return save((current()&~(u32)option)|(enabled ? option : 0));
}

u32 mf_ring_badge(u32 time)
{
    if (badge_pending) {
        badge_started=time;
        badge_visible=1;
        badge_pending=0;
    }
    if (badge_visible && time-badge_started>=BADGE_MS) badge_visible=0;
    if (!badge_visible && !mf_ring_option_enabled(MF_RING_PERSISTENT)) return 0;
    return 1u+mf_ring_option_enabled(MF_RING_REVERSED);
}

static u32 target(u32 button)
{
    return button<Z72_F2_BUTTONS && (current()&(1u<<(button+BUTTON_SHIFT)));
}

static int assign(u32 button,u32 assigned)
{
    if (button>=Z72_F2_BUTTONS || !(BUTTONS&(1u<<button))) return 0;
    u32 bit=1u<<(button+BUTTON_SHIFT);
    if (!save((current()&~bit)|(assigned ? bit : 0))) return 0;
    __atomic_store_n(&started[button],0,__ATOMIC_RELEASE);
    return 1;
}

static u32 icon(u32 value) { (void)value;return Z72_VALUE_ON; }
static u32 name(u32 value) { (void)value;return mf_ring_action.title; }

struct z72_f2_action mf_ring_action={
    .target=target,.save=assign,.icon=icon,.name=name,.buttons=BUTTONS
};

/* Observe physical edges before the f2 dispatcher consumes assigned keys. */
void mf_ring_input(u32 packet)
{
    u32 bits=current()>>BUTTON_SHIFT;
    if (!bits || !packet) return;
    int live=mf_session() && z72_f2_photo_context();
    for (;bits;bits&=bits-1u) {
        u32 button=__builtin_ctz(bits);
        if (!live || !z72_f2_held(packet,button))
            __atomic_store_n(&started[button],0,__ATOMIC_RELEASE);
        else if (z72_f2_pressed(packet,button) && !z72_f2_was_held(packet,button)) {
            u32 empty=0,time=((u32 (*)(void))0x1062e59du)();
            __atomic_compare_exchange_n(&started[button],&empty,time|1u,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
        }
    }
}

/* Only the GUI task writes settings. Claim each hold once, even on write failure. */
void mf_update_shortcut(u32 time,int live)
{
    for (u32 bits=current()>>BUTTON_SHIFT;bits;bits&=bits-1u) {
        u32 button=__builtin_ctz(bits);
        u32 stamp=__atomic_load_n(&started[button],__ATOMIC_ACQUIRE);
        if (!stamp) continue;
        if (!live || !z72_f2_photo_context()) {
            __atomic_store_n(&started[button],0,__ATOMIC_RELEASE);
            continue;
        }
        if (stamp==PRESS_HANDLED || (int)(time-stamp)<HOLD_MS || !z72_photo_capture_idle() ||
            !z72_f2_active_target(&mf_ring_action,button)) continue;
        if (__atomic_compare_exchange_n(&started[button],&stamp,PRESS_HANDLED,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
            mf_ring_save_option(MF_RING_REVERSED,!mf_ring_option_enabled(MF_RING_REVERSED));
    }
}
