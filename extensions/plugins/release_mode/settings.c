/* SPDX-License-Identifier: MIT */
#include "display_state.h"
#include "extension_settings.h"
#include "features.h"
#include "inline_call.h"
#include "photo_capture_state.h"
#include "../live_lut/full_master.h"

typedef z72_u32 u32;

enum { UNSAVED, SINGLE, CONTINUOUS_L, CONTINUOUS_H, CONTINUOUS_EXTENDED, SELF_TIMER };
enum { NATIVE_SINGLE, NATIVE_CONTINUOUS, NATIVE_TIMER=4, TIMER_DELAY=0x111b };

/* Untagged words are U presets or old return values. Only new regular
 * records are current at power-on. The four timer codes follow H+. */
enum { REGULAR=0x100, TIMER_2S=REGULAR+SELF_TIMER, TIMER_20S=TIMER_2S+3 };

static int resume_on_boot(u32 value)
{
    return value>=REGULAR+SINGLE && value<=TIMER_20S;
}

static int valid(u32 mode)
{
    return mode<=SELF_TIMER || resume_on_boot(mode);
}

static struct extension_settings_file settings=Z72_EXTENSION_SETTINGS("RELEASE",0x314c4552u,valid);

/* C 1.70 keeps S/CL/CH/H+ underneath the timer. Only a release menu
 * confirmation or a dial selection can distinguish cancelling the timer
 * from the body clearing property 8 during a power transition. */
static enum z72_inline_result release_menu_hook,release_dial_hook;
static u32 selected_release;
static int recheck_timer;

static u32 current_mode(void)
{
    u32 timer=z72_photo_property(Z72_PHOTO_SELF_TIMER);
    if (timer==1) return SELF_TIMER;
    if (timer!=0) return UNSAVED;
    u32 mode=z72_photo_property(Z72_PHOTO_RELEASE_MODE);
    if (mode==NATIVE_SINGLE) return SINGLE;
    if (mode==NATIVE_TIMER) return SELF_TIMER;
    if (mode!=NATIVE_CONTINUOUS) return UNSAVED;

    u32 speed=z72_photo_property(Z72_PHOTO_CONTINUOUS_MODE);
    return speed<=2 ? CONTINUOUS_L+speed : UNSAVED;
}

static int snapshot(u32 *words,u32 count)
{
    (void)count;
    /* Save confirmation runs in the setup menu, outside live capture idle. */
    if (z72_photo_powering_off()) return 0;
    words[0]=current_mode();
    return words[0]!=UNSAVED;
}

static int shutter_held(void)
{
    u32 (*pressed)(u32)=(u32 (*)(u32))0x1022cfa7u;
    return pressed(0x58) || pressed(0x59);
}

static u32 encode_mode(u32 mode)
{
    if (mode==UNSAVED) return UNSAVED;
    if (mode!=SELF_TIMER) return REGULAR+mode;
    u32 delay=z72_photo_property(TIMER_DELAY);
    return delay<=TIMER_20S-TIMER_2S ? TIMER_2S+delay : UNSAVED;
}

static void remember_selection(void)
{
    if (Z72_DISPLAY_WORD(0xb25519b8u) || z72_photo_powering_off() ||
        ((u32 (*)(u32))0x1063c7d5u)(0)>=7 || z72_photo_capture_owned(0)) return;
    u32 mode=current_mode();
    selected_release=encode_mode(mode);
}

static u32 confirm_release(void)
{
    u32 result=((u32 (*)(void))0x10603c7fu)();
    remember_selection();
    return result;
}

static u32 dial_release(u32 property,u32 value)
{
    u32 result=((u32 (*)(u32,u32))0x1063c7e1u)(property,value);
    if (result) remember_selection();
    return result;
}

static void install_release_hooks(void)
{
    /* The menu commits all three timer properties before returning.
     * The dial converges on its final write before rereading the mode. */
    static const struct z72_inline_site menu={
        .site=0x10603eb0u,.original=0xfee5f7ffu,.continuation=0xb132e7e8u,.island=0x100ffbc8u
    };
    static const struct z72_inline_site dial={
        .site=0x10604ee2u,.original=0xfc7df037u,.continuation=0x9600ab06u,.island=0x100ffbd0u
    };
    if (release_menu_hook==Z72_INLINE_BUSY)
        release_menu_hook=z72_inline_call_install(&menu,(u32)confirm_release);
    if (release_dial_hook==Z72_INLINE_BUSY)
        release_dial_hook=z72_inline_call_install(&dial,(u32)dial_release);
}

static int restore(const u32 *words,u32 count);

static int regular_snapshot(u32 *value,int entering_user)
{
    if (z72_photo_powering_off() || Z72_DISPLAY_WORD(0xb25519b8u)) return 0;
    if (!entering_user && (!z72_photo_capture_idle() || (!selected_release && !z72_active_live_output()))) return 0;
    if (z72_photo_capture_owned(0) || shutter_held()) return 0;

    if (selected_release) {
        u32 choice=selected_release;
        selected_release=0;
        if (choice==REGULAR+SINGLE && *value<TIMER_2S && full_burst_suspended()) return 0;
        *value=choice;
        recheck_timer=*value>=TIMER_2S;
        return 1;
    }
    u32 mode=current_mode();
    if (mode==UNSAVED) return 0;
    if (*value>=TIMER_2S && mode!=SELF_TIMER &&
        release_menu_hook==Z72_INLINE_READY && release_dial_hook==Z72_INLINE_READY) {
        /* A late native reset can also happen after a successful restore.
         * Retry once when idle, never on the way into a U slot. */
        if (!entering_user && recheck_timer) {
            restore(value,1);
            recheck_timer=0;
        }
        return 1; /* Keep the saved timer, including a pending card retry. */
    }
    /* Effects temporarily force bursts to S. The user can still cancel a timer. */
    if (mode==SINGLE && *value<TIMER_2S && full_burst_suspended()) return 0;
    /* Nikon may already have loaded the destination slot's c2 setting. */
    if (mode==SELF_TIMER && entering_user && *value>=TIMER_2S) return 0;
    *value=encode_mode(mode);
    return *value!=UNSAVED;
}

static int set_property(u32 property,u32 value)
{
    return z72_photo_property(property)==value || z72_photo_set_property(property,value);
}

static int restore(const u32 *words,u32 count)
{
    (void)count;
    u32 value=words[0];
    /* A choice made while waiting for an idle boot frame takes precedence. */
    if (selected_release && value>=REGULAR) return 1;
    selected_release=0;
    recheck_timer=value>=TIMER_2S;
    if (value==UNSAVED) return 1;
    if (!z72_active_photo_output() || z72_photo_powering_off()) return 0;
    if (!z72_photo_capture_idle() || z72_photo_capture_owned(0) || shutter_held()) return 0;
    int with_delay=value>=TIMER_2S;
    u32 mode=with_delay ? SELF_TIMER : (value & ~REGULAR);
    u32 delay=with_delay ? value-TIMER_2S : 0;
    if (current_mode()==mode && (!with_delay || z72_photo_property(TIMER_DELAY)==delay)) return 1;
    /* The photo effects module restores its backed-up burst when the limit ends. */
    if (value>=REGULAR+CONTINUOUS_L && value<=REGULAR+CONTINUOUS_EXTENDED && full_burst_suspended()) return 1;

    /* Match the stock release menu at 0x10603c7e. The delay follows the
     * timer switch. Shot count and interval remain native c2 settings. */
    if (!set_property(Z72_PHOTO_SELF_TIMER,mode==SELF_TIMER)) return 0;
    if (with_delay && !set_property(TIMER_DELAY,delay)) return 0;
    if (mode==SELF_TIMER) return current_mode()==mode;
    if (!set_property(Z72_PHOTO_RELEASE_MODE,mode==SINGLE ? NATIVE_SINGLE : NATIVE_CONTINUOUS)) return 0;
    if (mode!=SINGLE && !set_property(Z72_PHOTO_CONTINUOUS_MODE,mode-CONTINUOUS_L)) return 0;
    return current_mode()==mode;
}

static const u32 defaults[]={UNSAVED};
static const struct extension_settings_profile profiles[]={
    {.file=&settings,.defaults=defaults,.count=1,.restore=restore,.snapshot=snapshot,
     .regular_snapshot=regular_snapshot,.resume_on_boot=resume_on_boot,
     .user_slot_selection_mask=~0u}, /* Unsaved U slots leave the native mode alone. */
    {0},
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_release_mode={
    .settings_profiles=profiles,.install_hooks=install_release_hooks,.update_live=install_release_hooks,
};
