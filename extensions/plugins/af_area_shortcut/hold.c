/* SPDX-License-Identifier: MIT */
#include "shortcut.h"
#include "photo_capture_state.h"
#include "diagnostics.h"
#include "shutter_input.h"
#include "../auto_capture/auto_capture.h"
#include "../pre_capture/pre_capture.h"
#include "../trap_focus/trap.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_ACQUIRE)
#define STORE(v,x) __atomic_store_n(&(v),(x),__ATOMIC_RELEASE)

/* A new press of the same button must not revive an old queued AF-ON.
 * The observer publishes a press, the GUI grants it only after changing
 * area, and the maintenance task acknowledges release by clearing grant. */
static u32 generation,key,grant;
static u32 owned; /* Maintenance task only. */
static u32 previous,revision,slot,changed; /* GUI only. */
_Static_assert(Z72_F2_BUTTONS<16,"f2 press token");

/* C 1.70 f2 AF-ON (role 9, 0x1029d8b6) uses source 2. Source 1 is
 * the rear AF-ON switch. Its GPIO notification alone depends on the
 * assignment in 0x114f and cannot represent a separate Fn press. */
enum { FN_AF=2, AF_START=0x10360987u, AF_STOP=0x103609a1u,
       AF_DRIVE=0x1022bbd5u, AF_REQUESTS=0xb1818b98u, FN_ROLE=0xb1f7cf60u };
static u32 attempts,accepted,stops,last_button,after_start,after_stop;

static void collect(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"button",LOAD(last_button));
    z72_diagnostics_u32(log,"requests",LOAD(attempts));
    z72_diagnostics_u32(log,"accepted",LOAD(accepted));
    z72_diagnostics_u32(log,"releases",LOAD(stops));
    z72_diagnostics_u32(log,"start_mask",LOAD(after_start));
    z72_diagnostics_u32(log,"stop_mask",LOAD(after_stop));
}
const struct z72_diagnostics_source af_hold_diagnostics={"af_area_hold",collect};

static void cancel(u32 token)
{
    __atomic_compare_exchange_n(&key,&token,0,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

void af_hold_input(u32 packet)
{
    if (!packet) return;
    u32 token=LOAD(key);
    if (token) {
        if (z72_f2_held(packet,(token&15u)-1)) return;
        cancel(token);
    }
    for (u32 i=0;i<Z72_F2_BUTTONS;++i) {
        if (!z72_f2_pressed(packet,i) || !af_hold_target(i) ||
            !z72_f2_held(packet,i) || z72_f2_was_held(packet,i)) continue;
        if (z72_f2_photo_context()) {
            generation+=16;
            STORE(key,generation|(i+1));
        }
        break;
    }
}

int af_hold_pending(void) { return LOAD(grant)!=0; }

static int leaving_photo(void)
{
    u32 menu=BYTE(0xb1824f0cu),review=BYTE(0xb1828174u);
    return WORD(0xb25519b8u) || z72_photo_powering_off() ||
        (menu>=1 && menu<=3) || (review>=1 && review<=3);
}

static int conflict(void)
{
    return auto_armed() || (trap_options()&TRAP_ENABLED) || trap_half_ours() ||
           pre_capture_switch_on();
}

static u32 drive(void) { return CALL(AF_DRIVE,u32,void)(); }

static int fn_busy(void)
{
    return BYTE(FN_ROLE)==9 || ((WORD(AF_REQUESTS)|drive())&FN_AF);
}

/* Both operations use the same public controller as a native Fn assignment.
 * The controller queues its own input work. Check the AF drive mask after
 * acknowledgement, not just the UI request bit. Never write either mask. */
void af_hold_service(void)
{
    u32 token=LOAD(grant);
    if (!token) return;
    if (LOAD(key)==token && !leaving_photo() && !conflict()) {
        if (owned && (drive()&FN_AF)) return;
        if (!owned && !fn_busy() && !WORD(Z72_AFON_GATE)) {
            STORE(last_button,token&15u);
            STORE(attempts,LOAD(attempts)+1);
            CALL(AF_START,void,u32)(FN_AF);
            u32 mask=drive();
            STORE(after_start,mask);
            /* Even a declined request can have set the UI bit. Balance it. */
            owned=1;
            if (mask&FN_AF) {
                STORE(accepted,LOAD(accepted)+1);
                if (LOAD(key)==token && !leaving_photo() && !conflict()) return;
            }
        }
    }
    cancel(token);
    /* A real Fn assigned to AF-ON can take over the shared Fn channel.
     * The rear AF-ON and shutter have independent sources. */
    if (owned && BYTE(FN_ROLE)!=9 && ((WORD(AF_REQUESTS)|drive())&FN_AF)) {
        CALL(AF_STOP,void,u32)(FN_AF);
        u32 mask=drive();
        STORE(after_stop,mask);
        if (mask&FN_AF) return;
        STORE(stops,LOAD(stops)+1);
    }
    owned=0;
    STORE(grant,0);
}

static u32 user_slot(void)
{
    u32 mode=CALL(0x1063c7d5u,u32,u32)(0);
    return mode>=7 && mode<=9 ? mode-6 : 0;
}

static int ready(void)
{
    return z72_f2_photo_context() && !z72_photo_powering_off() &&
        !WORD(0xb18698e8u) && BYTE(0xb23f6a80u)==2 && !BYTE(0xb23f6a81u) &&
        !CALL(0x106355a1u,u32,void)() && !CALL(0x10580591u,u32,u32,u32)(0x44,0);
}

static int can_restore(void)
{
    u32 ids[Z72_AF_CHOICES],count=z72_photo_af_available_targets(ids);
    for (u32 i=0;i<count;++i)
        if (ids[i]==previous) return 1;
    return 0;
}

static int finish(void)
{
    u32 token=LOAD(grant);
    int replaced=revision!=z72_photo_af_revision() || slot!=user_slot();
    if (token) {
        if (token==LOAD(key) && (replaced || leaving_photo() || conflict() ||
            !z72_photo_af_picker_available())) {
            cancel(token);
        }
        return 1;
    }
    /* Restore only once AF-ON has been released. Display handoff and bursts
     * can postpone this step. Never write into a movie or different U bank. */
    if (!replaced) {
        if (!ready() || !z72_photo_af_picker_available()) return 1;
        /* C1/C2 and tracking can still be queued for resume after a movie
         * switch, even when their native base already equals previous. */
        if ((changed || previous!=z72_photo_af_current()) && can_restore() &&
            !z72_photo_af_temporary(previous)) return 1;
    }
    previous=0;
    return 0;
}

int af_hold_update(void)
{
    if (previous && finish()) return 1;
    u32 token=LOAD(key);
    if (!token) return 0;
    u32 target=z72_f2_active_target(&af_hold_action,(token&15u)-1);
    if (!target || !trap_available() || conflict() || z72_photo_capture_owned(0) ||
        fn_busy() || WORD(Z72_AFON_GATE) || !z72_f2_photo_context() ||
        !z72_photo_af_picker_available() || z72_photo_powering_off()) {
        cancel(token);
        return 0;
    }
    if (!ready()) return 1;
    previous=z72_photo_af_current();
    revision=z72_photo_af_revision();
    slot=user_slot();
    changed=target!=previous;
    if (changed && !z72_photo_af_temporary(target)) {
        changed=0;
        cancel(token);
        finish();
        return 1;
    }
    if (token==LOAD(key)) {
        STORE(grant,token);
    } else finish();
    return 1;
}
