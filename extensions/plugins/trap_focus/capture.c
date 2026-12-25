/* SPDX-License-Identifier: MIT */
#include "trap.h"
#include "../af_area_shortcut/shortcut.h"
#include "../auto_capture/auto_capture.h"
#include "../non_cpu_focus/focus_assist.h"
#include "f2_menu.h"
#include "photo_menu.h"
#include "shutter_input.h"
#include "status_icons.h"
extern __attribute__((visibility("hidden"))) const struct z72_feature z72_trap_focus;
#define WORD(a) (*(volatile z72_u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_ACQUIRE)
#define STORE(v,x) __atomic_store_n(&(v),(x),__ATOMIC_RELEASE)
static z72_u32 tick(void) { return CALL(0x1062e59du,z72_u32,void)(); }
enum {
    RELEASE_SUBSCRIBERS=0xb1869908u, RELEASE_NATIVE=0x103ed471u,
    HALF_DOWN=0x1022aa83u, HALF_UP=0x1022a9edu, FULL_DOWN=0x1022aa5du, FULL_UP=0x1022aa25u,
    AF_RESULT_SLOT=0xb1861434u, AF_RESULT_NATIVE=0x1022bb69u, AF_RESULT_EVENT=0x04270011u,
    AF_REPORT_RESULT=0, AF_REPORT_UNCONFIRMED=0xb4, AF_RESULT_IN_FOCUS=2,
    FOCUS_UNKNOWN=0, FOCUS_LOST, FOCUS_READY,
    FOCUS_MAX_AGE_MS=150, FOCUS_REARM_MS=150, RELEASE_TIMEOUT_MS=500, BATCH_IDLE_TIMEOUT_MS=30000
};

static const unsigned char trap_shot_counts[]={1,2,3,4,5,10,20};
_Static_assert(sizeof(trap_shot_counts)==TRAP_SHOT_OPTIONS,"Trap focus shot options");
static z72_u32 trap_full_owned,trap_submitting_full;
static z72_u32 trap_armed_settings, trap_need_loss, trap_remaining, trap_batch_started;
static z72_u32 trap_focus_lost, trap_focus_lost_since;
static z72_u32 trap_mf_loss_session,trap_mf_lost_since,trap_mf_trigger_session;
static z72_u32 trap_release_started, trap_release_pending, trap_half_owned, trap_accepted, trap_maintenance;
/* Auto capture asks to keep the half-press between and around its bursts so
 * the camera focuses first. Input task only; menus or playback drop it. */
static z72_u32 trap_half_hold;
static z72_u32 trap_auto_batch,trap_manual_presses;
/* With the half-press it also holds AF-ON, so AF starts even when Custom
 * Setting a "AF activation" is AF-ON only (half-press AF off). */
static z72_u32 trap_afon_owned;
/* Latest decoded AF report for other features: (tick << 2) | FOCUS_*. */
static z72_u32 trap_focus_seen;
static z72_u32 trap_shutter_half(void) { return WORD(0xb18698e4u); }
static z72_u32 trap_shutter_full(void) { return WORD(0xb18698e8u); }
/* The GPIO callback 1022aaae records SW1, SW2 and AF-ON before posting edges. */
static z72_u32 trap_af_on(void) { return WORD(Z72_AFON_PHYSICAL); }

int trap_manual_input(void) { return trap_shutter_half() || trap_shutter_full() || trap_af_on(); }
z72_u32 trap_manual_epoch(void) { return LOAD(trap_manual_presses); }

static z72_u32 trap_photo_context(void)
{
    unsigned menu=BYTE(0xb1824f0cu);
    return !WORD(0xb25519b8u) && !(menu>=1 && menu<=3);
}

static z72_u32 trap_photo_view(void)
{
    unsigned output=WORD(0xb181d3a4u)&7u, scene=BYTE(0xb181da91u), review=BYTE(0xb1828174u);
    return trap_photo_context() && !(review>=1 && review<=3) &&
           ((output==1 && scene==0) || (output==4 && scene==2)) && !BYTE(0xb1821b18u);
}

static z72_u32 trap_capture_idle(void)
{
    /* Native shot phase, independent of the remote SDK's half-press ownership. */
    return BYTE(0xb23f6a80u)==2 && !BYTE(0xb23f6a81u);
}

static z72_u32 trap_ready,trap_release_slot;

int trap_available(void) { return LOAD(trap_ready)!=0; }

static int trap_capture_owned(void) { return LOAD(trap_maintenance)!=0; }

static z72_u32 trap_detection_enabled(z72_u32 options)
{
    /* Auto capture owns the shutter only while focusing or shooting; while it
     * watches, trap focus still stays out of its way. */
    if (!(options&TRAP_ENABLED) || !LOAD(trap_ready) || z72_photo_capture_owned(&z72_trap_focus) ||
        auto_armed()) return 0;
    switch ((options>>TRAP_START_SHIFT)&TRAP_START_MASK) {
    case TRAP_SHUTTER: return trap_shutter_half();
    case TRAP_AF_ON: return trap_af_on();
    case TRAP_EITHER: return trap_shutter_half() || trap_af_on();
    default: return 1;
    }
}

static void trap_release_half(void)
{
    if (!trap_half_owned || trap_release_pending) return;
    if (!trap_shutter_half()) {
        if (WORD(0xb23f7e70u) || WORD(0xb18698ecu)) return;
        CALL(HALF_UP,void,void)();
    }
    trap_half_owned=0;
}

static void trap_press_afon(void)
{
    if (trap_af_on() || trap_afon_owned || WORD(Z72_AFON_GATE)) return;
    CALL(Z72_AFON_DOWN,void,void)();
    trap_afon_owned=1;
}

/* Keep it while the user physically holds AF-ON: their release sends AF-ON up. */
static void trap_release_afon(void)
{
    if (!trap_afon_owned) return;
    if (!trap_af_on()) {
        if (WORD(Z72_AFON_GATE)) return;
        CALL(Z72_AFON_UP,void,void)();
    }
    trap_afon_owned=0;
}

static void trap_release_focus(void)
{
    trap_release_half();
    trap_release_afon();
}

static void trap_stop_auto(void)
{
    if (trap_auto_batch) trap_remaining=0;
    trap_half_hold=0;
}

/* State transitions and shutter calls run on the native input task. */
static void trap_maintain_input(void *unused)
{
    (void)unused;
    z72_u32 now=tick(), options=trap_options();

    if (trap_armed_settings!=options || !trap_photo_context()) {
        trap_armed_settings=options;
        trap_focus_lost=trap_need_loss=trap_remaining=0;
        trap_mf_loss_session=trap_mf_trigger_session=0;
    }
    if (!trap_photo_context()) trap_half_hold=0;
    if ((trap_half_hold || trap_auto_batch) && trap_manual_input()) trap_stop_auto();
    if (!trap_remaining && !trap_detection_enabled(options)) trap_focus_lost=trap_need_loss=0;

    if (trap_release_pending) {
        /* Let the physical full-press callback take over the native down. */
        if (trap_auto_batch && trap_shutter_full()) return;
        unsigned phase=BYTE(0xb23f6a80u);
        if (phase>=6 && phase<=10) trap_accepted=1;
        if ((trap_accepted || now-trap_release_started>=RELEASE_TIMEOUT_MS) &&
            !WORD(0xb23f7e70u) && !WORD(0xb18698f0u)) {
            z72_shutter_notify(FULL_UP);
            CALL(FULL_UP,void,void)();
            trap_release_pending=0;
            if (!trap_accepted) trap_remaining=0;
            trap_batch_started=now;
        }
        return;
    }
    /* The first release can wait for the camera or the synthetic half-press. */
    if (trap_mf_trigger_session &&
        (trap_mf_trigger_session!=mf_session() || mf_rangefinder_state(now)!=MF_RANGE_CONFIRMED ||
         !trap_detection_enabled(options))) {
        trap_mf_trigger_session=trap_remaining=trap_need_loss=0;
    }
    if (!trap_remaining) {
        trap_mf_trigger_session=0;
        trap_auto_batch=0;
        if (!trap_half_hold) trap_release_focus();
        STORE(trap_maintenance,trap_half_owned || trap_half_hold || trap_afon_owned);
        return;
    }
    if (now-trap_batch_started>=BATCH_IDLE_TIMEOUT_MS) {
        trap_remaining=trap_mf_trigger_session=0;
        trap_release_focus();
        return;
    }
    if (!trap_photo_view() || !trap_capture_idle() || WORD(0xb23f7e70u) ||
        (trap_shutter_full() && !LOAD(trap_full_owned))) return;

    if (!trap_shutter_half() && !trap_half_owned) {
        CALL(HALF_DOWN,void,void)();
        trap_half_owned=1;
        if (WORD(0xb23f7e70u)) return;
    }
    if (trap_auto_batch && trap_manual_input()) {
        trap_stop_auto();
        return;
    }
    --trap_remaining;
    trap_mf_trigger_session=0;
    trap_release_started=now;
    trap_release_pending=1;
    trap_accepted=0;
    STORE(trap_submitting_full,1);
    z72_shutter_notify(FULL_DOWN);
    CALL(FULL_DOWN,void,void)();
    STORE(trap_submitting_full,0);
}

static void trap_release_notification(z72_u32 event,const void *argument)
{
    /* Stock input can replay SW2 after an inhibit without going through the dispatcher. */
    if (event==0x0410001bu && LOAD(trap_full_owned) && !LOAD(trap_submitting_full)) return;
    CALL(RELEASE_NATIVE,void,z72_u32,const void *)(event,argument);
}

static int trap_shutter_event(z72_u32 callback)
{
    if (!trap_available()) return 0;
    if ((callback==HALF_DOWN || callback==FULL_DOWN || callback==Z72_AFON_DOWN) &&
        (auto_armed() || trap_half_hold || trap_auto_batch)) {
        __atomic_add_fetch(&trap_manual_presses,1u,__ATOMIC_RELEASE);
        trap_stop_auto();
        if (callback==FULL_DOWN && trap_auto_batch && trap_release_pending) {
            /* The shutter is already down. The user's full-up now releases it. */
            trap_release_pending=0;
            return 1;
        }
    }
    if (callback==FULL_DOWN) {
        if (LOAD(trap_full_owned)) return 1;
        if (trap_remaining || trap_release_pending || (trap_photo_view() && trap_detection_enabled(trap_options()))) {
            STORE(trap_full_owned,1);
            return 1;
        }
    } else if (callback==FULL_UP && LOAD(trap_full_owned)) {
        if (!trap_shutter_full()) STORE(trap_full_owned,0);
        return 1;
    } else if (callback==HALF_UP && !trap_auto_batch &&
               (trap_remaining || trap_release_pending || trap_half_hold)) {
        if (!trap_shutter_half()) trap_half_owned=1;
        return 1;
    } else if (callback==HALF_DOWN && trap_half_owned) {
        trap_half_owned=0;
        return 1;
    } else if (callback==Z72_AFON_DOWN && trap_afon_owned) {
        /* Already down: the user's press takes it over. */
        trap_afon_owned=0;
        return 1;
    }
    return 0;
}

struct trap_focus_sample { z72_u32 time, result, options; };

static int trap_focus_available(z72_u32 options)
{
    return trap_detection_enabled(options) && trap_photo_view() && !trap_remaining &&
        !trap_release_pending && trap_capture_idle();
}

static void trap_fire_on_focus(z72_u32 options,z72_u32 mf_trigger_session)
{
    if (trap_need_loss || (trap_shutter_full() && !LOAD(trap_full_owned))) return;
    trap_need_loss=1;
    trap_auto_batch=0;
    trap_remaining=trap_shot_counts[options>>TRAP_SHOTS_SHIFT];
    trap_mf_trigger_session=mf_trigger_session;
    trap_batch_started=tick();
    STORE(trap_maintenance,1);
    trap_maintain_input(0);
}

static void trap_consider_focus(const struct trap_focus_sample *sample)
{
    z72_u32 options=trap_options();
    z72_u32 age=tick()-sample->time;

    if (sample->options!=options || mf_session()) return;
    if (trap_armed_settings!=options || !trap_photo_context()) {
        trap_armed_settings=options;
        trap_focus_lost=trap_need_loss=trap_remaining=0;
    }
    if (age>FOCUS_MAX_AGE_MS || !trap_focus_available(options)) return;
    if (sample->result==FOCUS_LOST) {
        if (!trap_focus_lost) trap_focus_lost_since=sample->time;
        trap_focus_lost=1;
        return;
    }
    if (trap_focus_lost && sample->time-trap_focus_lost_since>=FOCUS_REARM_MS) trap_need_loss=0;
    trap_focus_lost=0;
    trap_fire_on_focus(options,0);
}

static void trap_poll_input(void *unused)
{
    trap_maintain_input(unused);
    z72_u32 session=mf_session(),options=trap_options();
    if (!session || !trap_focus_available(options)) {
        trap_mf_loss_session=0;
        return;
    }

    z72_u32 time=tick();
    enum mf_range_state state=mf_rangefinder_state(time);
    if (mf_session()!=session) state=MF_RANGE_UNKNOWN;
    if (state==MF_RANGE_DEFOCUSED) {
        if (trap_mf_loss_session!=session) {
            trap_mf_loss_session=session;
            trap_mf_lost_since=time;
        }
        if (time-trap_mf_lost_since>=FOCUS_REARM_MS) trap_need_loss=0;
        return;
    }
    /* Stale, invalid and off-centre measurements interrupt the loss interval. */
    trap_mf_loss_session=0;
    if (state==MF_RANGE_CONFIRMED) trap_fire_on_focus(options,session);
}

static void trap_native_focus_result(z72_u32 event,const unsigned char *report)
{
    CALL(AF_RESULT_NATIVE,void,z72_u32,const unsigned char *)(event,report);
    z72_u32 options=trap_options();
    if (event!=AF_RESULT_EVENT || !report || !LOAD(trap_ready)) return;
    z72_u32 unconfirmed=*(const z72_u32 *)(report+AF_REPORT_UNCONFIRMED);

    /* CONTAF 10220028 maps its measured states 1/3 to report code 2.
     * It inverts the independent confirmation from 1022010c at +b4.
     * 1022b9bc takes its focus-lock path on code 2. */
    unsigned native_result=report[AF_REPORT_RESULT],result=FOCUS_UNKNOWN;
    if (native_result==AF_RESULT_IN_FOCUS && !unconfirmed) result=FOCUS_READY;
    else if (native_result<=AF_RESULT_IN_FOCUS && unconfirmed==1) result=FOCUS_LOST;
    if (result==FOCUS_UNKNOWN) return;
    STORE(trap_focus_seen,(tick()<<2)|result);
    if (!(options&TRAP_ENABLED)) return;
    const struct trap_focus_sample sample={tick(),result,options};
    CALL(0x10228d3bu,void,void (*)(const struct trap_focus_sample *),const void *,z72_u32)
        (trap_consider_focus,&sample,sizeof(sample));
}

struct trap_auto_request { z72_u32 value,manual_epoch; };

static int trap_auto_can_start(const struct trap_auto_request *request)
{
    return LOAD(trap_ready) && auto_armed() && request->manual_epoch==trap_manual_epoch() &&
        !trap_manual_input() && z72_f2_photo_context();
}

static void trap_begin_burst(const struct trap_auto_request *request)
{
    if (!request->value || trap_remaining || trap_release_pending || !trap_auto_can_start(request) ||
        !trap_capture_idle() || WORD(0xb23f7e70u)) return;
    trap_armed_settings=trap_options();
    trap_auto_batch=1;
    trap_remaining=request->value;
    trap_batch_started=tick();
    STORE(trap_maintenance,1);
    trap_maintain_input(0);
}

static void trap_end_burst(const struct trap_auto_request *unused)
{
    (void)unused;
    /* A pending release still completes in trap_maintain_input. */
    if (trap_auto_batch) trap_stop_auto();
}

static void trap_post(void (*function)(const struct trap_auto_request *),z72_u32 value,z72_u32 manual_epoch)
{
    const struct trap_auto_request request={value,manual_epoch};
    CALL(0x10228d3bu,void,void (*)(const struct trap_auto_request *),const void *,z72_u32)
        (function,&request,sizeof(request));
}

int trap_request_burst(z72_u32 shots,z72_u32 manual_epoch)
{
    if (!trap_available() || !shots) return 0;
    trap_post(trap_begin_burst,shots,manual_epoch);
    return 1;
}

void trap_cancel_burst(void)
{
    if (trap_available()) trap_post(trap_end_burst,0,0);
}

int trap_burst_busy(void) { return LOAD(trap_remaining)!=0 || LOAD(trap_release_pending)!=0; }

static void trap_set_hold(const struct trap_auto_request *request)
{
    if (request->value) {
        if (!trap_auto_can_start(request)) return;
        trap_half_hold=1;
        /* AF-ON first: with half-press AF off it is what focuses; the
         * half-press is still needed for the release path. */
        trap_press_afon();
        if (!trap_shutter_half() && !trap_half_owned && !WORD(0xb23f7e70u)) {
            CALL(HALF_DOWN,void,void)();
            trap_half_owned=1;
        }
        STORE(trap_maintenance,1);
        return;
    }
    trap_half_hold=0;
    if (!trap_remaining) {
        trap_release_focus();
        if (!trap_release_pending) trap_auto_batch=0;
        STORE(trap_maintenance,trap_release_pending || trap_half_owned || trap_afon_owned);
    }
}

void trap_hold_half(int on,z72_u32 manual_epoch)
{
    if (trap_available()) trap_post(trap_set_hold,on!=0,manual_epoch);
}

int trap_half_ours(void)
{
    return LOAD(trap_half_owned)!=0 || LOAD(trap_half_hold)!=0 || LOAD(trap_afon_owned)!=0;
}

int trap_afon_ours(void) { return LOAD(trap_afon_owned)!=0; }

int trap_focus_report(z72_u32 *when)
{
    z72_u32 seen=LOAD(trap_focus_seen);
    *when=seen>>2;
    return seen&3u;
}

static void trap_timer(void *arg)
{
    (void)arg;
    for (;;) {
        z72_u32 enabled=trap_options()&TRAP_ENABLED;
        if (LOAD(trap_ready) && (enabled || LOAD(trap_maintenance)))
            CALL(0x10228d59u,void,void (*)(void *),const void *,z72_u32)(trap_poll_input,0,0);
        /* Nikon's Fn AF-ON request posts to the input task and waits for
         * its acknowledgement. Never run that request on the input task. */
        int holding=af_hold_pending();
        if (holding) af_hold_service();
        int fast=enabled || LOAD(trap_maintenance) || holding || af_hold_configured();
        CALL(0x103dc539u,void,z72_u32)(fast ? 10 : 80);
    }
}

static z72_u32 trap_focus_ready(void)
{
    unsigned subscribers=BYTE(0xb18698cdu);
    if (WORD(AF_RESULT_SLOT)!=AF_RESULT_NATIVE || subscribers>2) return 0;
    for (unsigned i=0;i<subscribers;++i) {
        unsigned address=RELEASE_SUBSCRIBERS+4*i;
        if (WORD(address)==RELEASE_NATIVE) {
            trap_release_slot=address;
            return 1;
        }
    }
    return 0;
}

static void trap_focus_install(void)
{
    if (!z72_shutter_input_ready() || !trap_focus_ready()) return;

    static _Alignas(4) unsigned char descriptor[28];
    static z72_u32 task[8];
    const unsigned char *stock=CALL(0x103d3dffu,const unsigned char *,z72_u32)(0x1000d);
    if (!stock || !z72_shutter_input_install()) return;
    for (unsigned i=0;i<sizeof(descriptor);++i) descriptor[i]=stock[i];
    descriptor[0]=1;
    *(z72_u32 *)(descriptor+8)=8192;
    *(unsigned short *)(descriptor+26)=0;
    CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(task,trap_timer,descriptor);
    if ((int)task[0]<=0 || CALL(0x103606dfu,z72_u32,void *)(task)) return;

    STORE(WORD(trap_release_slot),(z72_u32)trap_release_notification);
    STORE(WORD(AF_RESULT_SLOT),(z72_u32)trap_native_focus_result);
    STORE(trap_ready,1);
    z72_photo_menu_refresh_status(&trap_menu);
}

static z72_u32 status_icon_id;

static void bind_status_icon(z72_u32 first_label,z72_u32 first_icon)
{
    (void)first_label;
    status_icon_id=first_icon;
}

static z72_u32 status_icon(void)
{
    return trap_available() && (trap_options()&TRAP_ENABLED) ? status_icon_id : 0;
}

static const struct z72_icon_resource status_images[]={
    {0,sizeof(status_trap),{0,0},status_trap},
};
static const struct z72_menu_resources status_resources={
    .icons=sizeof(status_images)/sizeof(*status_images),.images=status_images,.bind=bind_status_icon
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_trap_focus={
    .setup=&trap_menu,.settings_profiles=trap_settings_profiles,.install_hooks=trap_focus_install,
    .consume_shutter=trap_shutter_event,.owns_photo_capture=trap_capture_owned,
    .resources=&status_resources,.photo_status_icon=status_icon
};
