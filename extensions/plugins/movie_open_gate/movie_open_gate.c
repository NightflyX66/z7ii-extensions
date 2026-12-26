/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "extension_settings.h"
#include "i_menu.h"
#include "inline_call.h"
#include "movie_capture.h"
#include "movie_raw_source.h"

static z72_u32 og_full_display(z72_u32 work,z72_u32 result);
static z72_u32 og_full_direct_display(z72_u32 work);
#define Z72_NLOG_DISPLAY_FRAME og_full_display
#define Z72_NLOG_DISPLAY_BODY og_full_direct_display
#include "movie_nlog_completion.h"

typedef z72_u32 u32;
typedef unsigned char u8;
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(volatile unsigned short *)(a))
#define BYTE(a) (*(volatile u8 *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum { OG_SHOOTING_MODE=0xb25519b8u };
static u32 og_icon_base,og_size_title,og_wheel_title;

enum {
    OG_25=1, OG_30, OG_50,
    OG_CHOICES=OG_50, OG_SIZE_FHD25=10u
};
struct og_rate { u32 sensor,codec,period,lines,preset,label,pick; };
static const struct og_rate og_rates[]={
    [OG_25]={5u,3u,40000u,5770u,10u,25u,0x105941c3u},
    [OG_30]={4u,2u,33367u,4814u, 9u,30u,0x105941adu},
    [OG_50]={3u,1u,20000u,2884u, 8u,50u,0x10594199u}
};
static u32 og_active_choice=OG_25;
static u32 og_menu_pending;

static const struct og_rate *og_active_rate(void)
{
    return &og_rates[__atomic_load_n(&og_active_choice,__ATOMIC_ACQUIRE)];
}

#include "open_gate_sensor_start.h"
#include "open_gate_window_transport.h"
#include "open_gate_apply_shadows.h"

#define SWITCH_WINDOW_US 12000000u

enum {
    META_SLOT=0xb1887e84u, META_NATIVE=0x10327977u,
    SENSOR_SLOT=0xb23ed64cu, SENSOR_NATIVE=0x1026c66fu,
    NOTICE_SLOT=0xb1868534u, NOTICE_NATIVE=0x10394d07u,
    RESOURCE_BASE=0xb18a77a0u, MODE_TABLE=0x12062b30u,
    WINDOW_LIST=0xc0070u, WINDOW_LENGTHS=0xc13b0u,
    READOUT_ROW=0x4d40u, READOUT_HEIGHT=0xb18a77dau,
    SYNC_ROW=0x14f0u, SYNC_OFFSET=0x18u, SYNC_HEIGHT_OFFSET=0x1au,
    SYNC_ORIGIN=0x20061238u, SYNC_HEIGHT=0x2006123cu, STOCK_ORIGIN=146u,
    SYNC_SHADOW_HEIGHT=0xb2b36980u,
    PACKET_COUNT=92u, WINDOW_PACKET_BYTES=17u, WINDOW_OFFSET=8u, START_OFFSET=6u,
    TEST_START=28u, TEST_HEIGHT=1840u, RECEIVE_WIDTH=2760u,
    FRONT_HEIGHT=0x20069d00u, FRONT_WIDTH=0x20069d04u,
    SCALER_HEIGHT=0x20069e78u, SCALER_WIDTH=0x20069e7cu, SCALER_OUTPUT=0x20069ed4u,
    DMA_FORMAT=GEOMETRY+0x14u, DMA_WIDTH=GEOMETRY+0x18u, DMA_HEIGHT=GEOMETRY+0x1cu,
    CFB_WIDTH=1380u, CFB_STOCK=778u, CFB_TEST=920u, RAW_TEST=1380u,
    CFB_PITCH=2080u, CFB_PACKED_PITCH=1038u, FRAME_LINES=SENSOR_MODE+0x94u, LINE_CLOCKS=SENSOR_MODE+0x9cu,
    SENSOR_RESTART=0x01u, SENSOR_REFRESH=0x1cu, SENSOR_REPLAY=0x20u, SENSOR_STOP=0x40u,
    FX_HD_SENSOR_MODE=9u, MENU_SENSOR_MODE=11u, OG_STANDBY_TYPE=0x1du, STANDBY_CLASS=6u, RECORD_CLASS=11u,
    STILL_REQUEST=0x100u|RECORD_CLASS, VIEW_FRAMES=2u*RAW_SLOT_COUNT,
    ENC_WIDTH=1920u, ENC_HEIGHT=1080u
};
enum {IDLE, PRIME, STARTING, WIDE, RESTORED, DECLINED, SUSPENDED};
enum {STOCK_VIEW, STOCK_RAW, TEST_VIEW, TEST_RAW, OTHER};
enum {MENU_RASTER=0xb25eeff8u, MENU_CLASS=3u};

static _Alignas(4) u8 front[376],scaler[148];
static _Alignas(4) u8 raw_front[376],raw_scaler[148];
static _Alignas(4) u32 raw_raster[14];
static u32 raw_config,raw_descriptor,raw_kept,raw_attempt,raw_frame_seen;
static u32 return_stopped,return_attempt;
static u32 state,wide_input,wait_ok,start_window_sent;
static u32 replay_class,replay_hook_installed;
static u32 og_stock_requested,og_i_requested;
static u32 og_preference;
static int og_resume_after_photo;
static int og_restore_choice(const u32 *words,u32 count);
static int og_start_live_choice(u32 choice);
static void og_i_request_reapply(void);
static u32 og_i_refresh_pending;
static u32 og_i_retry_at,og_i_retry_used;
static u32 task_control[8], task_descriptor[7], worker_running,deadline;
static u32 recording_buffers_ready,og_record_pool_retiring;
static u32 wide_resource,sync_override;
static u32 view_frames,view_last_slot,view_last_time;
static void mipu_retire(void);
static void reset_recording_setup(void);

static u32 load(const u32 *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static void store(u32 *p,u32 value) { __atomic_store_n(p,value,__ATOMIC_RELEASE); }

static int og_valid_choice(u32 value) { return value<=OG_CHOICES; }
static struct extension_settings_file og_settings=Z72_EXTENSION_SETTINGS("OPENGATE",0x3130474fu,og_valid_choice);

static int og_save_choice(u32 value)
{
    if (!extension_settings_save(&og_settings,value)) return 0;
    store(&og_preference,value);
    store(&og_menu_pending,0u);
    return 1;
}

static int og_confirm_choice(u32 choice)
{
    if (og_save_choice(choice)) return 1;
    if (!load(&og_preference)) {
        u32 expected=PRIME;
        __atomic_compare_exchange_n(&state,&expected,DECLINED,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
    }
    return 0;
}

static int og_selected_stage(u32 stage)
{
    return (stage>=PRIME && stage<=WIDE) || stage==SUSPENDED;
}

/* 0x10325af6 stores the selected work type in the transition request.
 * The standby work builder sets capture+4 only after the sensor replay. */
static u32 replay_capture_request(u32 request)
{
    if (og_selected_stage(load(&state))) {
        const u32 capture=WORD(request), type=BYTE(request+0x10u);
        u32 target=0;
        if (known_ram(capture,0x2f90u) && BYTE(capture)==1u && !BYTE(capture+1u) &&
            BYTE(capture+0x4d4u)==4u && BYTE(capture+0x4d5u)==1u && BYTE(capture+0x4d6u)==og_active_rate()->sensor) {
            if (type==OG_STANDBY_TYPE) target=STANDBY_CLASS;
            else if (type==RAW_TYPE) {
                /* 0x103193ec selects the same class for REC states 1..5 and
                 * for a pending movie still (0x103298f6). Latch the cause
                 * before the sensor task waits for the channels to stop. */
                const u32 rec=BYTE(0xb1868b02u);
                const int still=(rec<1u || rec>5u) && CALL(0x103298f7u,int,void)();
                target=still ? STILL_REQUEST : RECORD_CLASS;
            }
        }
        store(&replay_class,target);
    }
    return CALL(0x10233db9u,u32,u32)(request);
}

static int install_replay_hook(void)
{
    static const struct z72_inline_site site={
        .site=0x10325b60u,.original=0xf92af70eu,.continuation=0xd0282801u,.island=0x100fffa8u
    };
    if (!replay_hook_installed)
        replay_hook_installed=z72_inline_call_install(&site,(u32)replay_capture_request)==Z72_INLINE_READY;
    return replay_hook_installed;
}

static int profile(void)
{
    return BYTE(SENSOR_MODE)==FX_HD_SENSOR_MODE && og_sensor_period_matches(og_active_rate());
}

static int stock_readout_row(u32 row)
{
    return z72_raw_identity_span(row,8u) && WORD(row)==0x00100014u &&
        HALF(row+4u)==RECEIVE_WIDTH && HALF(row+6u)==STOCK_HEIGHT;
}

static int stock_sync_row(u32 row)
{
    return z72_raw_identity_span(row,0x50u) && HALF(row+0x12u)==2780u &&
        HALF(row+0x14u)==RECEIVE_WIDTH && HALF(row+0x16u)==20u &&
        HALF(row+SYNC_OFFSET)==STOCK_ORIGIN && HALF(row+SYNC_HEIGHT_OFFSET)==STOCK_HEIGHT;
}

static void override_sync_row(u32 row)
{
    sync_override=row+SYNC_HEIGHT_OFFSET;
    HALF(sync_override)=TEST_HEIGHT;
    __asm__ volatile("dmb sy" ::: "memory");
}

static void release_sync_row(void)
{
    if (!sync_override) return;
    if (HALF(sync_override)==TEST_HEIGHT) HALF(sync_override)=STOCK_HEIGHT;
    __asm__ volatile("dmb sy" ::: "memory");
    sync_override=0;
}

static u32 clock_us(void)
{
    unsigned long long time;
    CALL(0x103a30f1u,void,unsigned long long *)(&time);
    return (u32)time;
}

static u32 geometry(void)
{
    if (WORD(FRONT_WIDTH)!=(RECEIVE_WIDTH<<16) || WORD(FRONT_HEIGHT)!=WORD(SCALER_HEIGHT) ||
        WORD(SCALER_WIDTH)!=WORD(DMA_WIDTH)) return OTHER;
    const u32 input=WORD(FRONT_HEIGHT)>>16, output=WORD(SCALER_OUTPUT), dma=WORD(DMA_HEIGHT);
    if (dma!=output<<16) return OTHER;
    if (WORD(DMA_FORMAT)==6u && WORD(DMA_WIDTH)==(CFB_WIDTH<<16)) {
        if (input==STOCK_HEIGHT && output==CFB_STOCK) return STOCK_VIEW;
        if (input==TEST_HEIGHT && output==CFB_TEST) return TEST_VIEW;
    }
    if (WORD(DMA_FORMAT)==RAW_FORMAT && WORD(DMA_WIDTH)==(RAW_WIDTH<<16)) {
        if (input==STOCK_HEIGHT && output==RAW_HEIGHT) return STOCK_RAW;
        if (input==TEST_HEIGHT && output==RAW_TEST) return TEST_RAW;
    }
    return OTHER;
}

#include "open_gate_diagnostics.h"

/* Only used in the native stopped interval, before the sensor program. It
 * keeps the last programmed scaler and writer in agreement until prepare. */
static void set_geometry(u32 input,u32 output)
{
    WORD(FRONT_HEIGHT)=input<<16;
    WORD(SCALER_HEIGHT)=input<<16;
    WORD(SCALER_OUTPUT)=output;
    WORD(DMA_HEIGHT)=output<<16;
    __asm__ volatile("dsb sy" ::: "memory");
    CALL(0x1020bfabu,void,u32)(0x84u);
}

static void retire_raw_raster(int stopped)
{
    store(&raw_kept,0u);
    if (stopped) mipu_retire();
    if (raw_config && (stopped || (!WORD(PENDING_STOP) && !WORD(SUBMITTED))) &&
        WORD(raw_config+0x18u)==(u32)raw_raster) {
        WORD(raw_config+0x18u)=raw_descriptor;
        __asm__ volatile("dmb sy" ::: "memory");
    }
}

static void restore_input(int stopped)
{
    if (!__atomic_exchange_n(&wide_input,0u,__ATOMIC_ACQ_REL)) return;
    release_sync_row();
    wide_resource=0;
    retire_raw_raster(stopped);
    const u32 front=WORD(FRONT_HEIGHT)>>16, scaler=WORD(SCALER_HEIGHT)>>16;
    if (stopped && !WORD(PENDING_STOP) && !(WORD(SUBMITTED)&~1u) &&
        WORD(FRONT_WIDTH)==(RECEIVE_WIDTH<<16) && (front==TEST_HEIGHT || scaler==TEST_HEIGHT)) {
        if (WORD(DMA_FORMAT)==6u && WORD(DMA_WIDTH)==(CFB_WIDTH<<16) && WORD(SCALER_WIDTH)==WORD(DMA_WIDTH))
            set_geometry(STOCK_HEIGHT,CFB_STOCK);
        else if (WORD(DMA_FORMAT)==RAW_FORMAT && WORD(DMA_WIDTH)==(RAW_WIDTH<<16) && WORD(SCALER_WIDTH)==WORD(DMA_WIDTH))
            set_geometry(STOCK_HEIGHT,RAW_HEIGHT);
    }
    if (load(&state)==WIDE) store(&state,RESTORED);
}

static u32 send_window(u32 selector,u32 context)
{
    if (selector!=2u || context!=SENSOR_MODE || load(&state)!=STARTING || !profile())
        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);

    const u32 packet=packet_address(), resource=WORD(RESOURCE_BASE);
    if (!packet || packet!=resource+WINDOW_LIST+WINDOW_OFFSET+START_OFFSET ||
        CALL(0x102fe127u,u32,u32,u32)(0u,context)!=6u || BYTE(MODE_TABLE+36u)!=6u) {

        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
    }
    const volatile unsigned short *lengths=(const volatile unsigned short *)(resource+WINDOW_LENGTHS);
    u32 total=0;
    for (u32 i=0;i<PACKET_COUNT;++i) {
        const u32 bytes=lengths[i];
        if (bytes<4u || bytes>192u || total+bytes>0x220u) {

            return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
        }
        total+=bytes;
    }
    if (lengths[0]!=WINDOW_OFFSET || lengths[1]!=WINDOW_PACKET_BYTES || lengths[PACKET_COUNT]) {

        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
    }
    const u32 row=resource+READOUT_ROW;
    if (!stock_readout_row(row)) {

        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
    }
    const u32 sync_row=resource+SYNC_ROW;
    if (!stock_sync_row(sync_row)) {

        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
    }
    const u32 path=geometry();
    if (WORD(PENDING_STOP) || (WORD(SUBMITTED)&~1u) || (path!=STOCK_VIEW && path!=STOCK_RAW)) {

        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
    }
    set_geometry(TEST_HEIGHT,path==STOCK_VIEW ? CFB_TEST : RAW_TEST);
    const u32 expected=path==STOCK_VIEW ? TEST_VIEW : TEST_RAW;
    if (geometry()!=expected) {
        set_geometry(STOCK_HEIGHT,path==STOCK_VIEW ? CFB_STOCK : RAW_HEIGHT);

        return CALL(0x102fe1ebu,u32,u32,u32)(selector,context);
    }

    store(&wide_input,1);

    const u8 *source=(const u8 *)(resource+WINDOW_LIST);
    for (u32 i=0;i<PACKET_COUNT;++i) {
        const u8 *data=source;
        const u32 bytes=lengths[i];
        u8 window[WINDOW_PACKET_BYTES];
        if (i==1u) {
            for (u32 j=0;j<WINDOW_PACKET_BYTES;++j) window[j]=source[j];
            window[START_OFFSET]=(u8)TEST_START;
            window[START_OFFSET+1u]=(u8)(TEST_START>>8);
            window[START_OFFSET+2u]=(u8)TEST_HEIGHT;
            window[START_OFFSET+3u]=(u8)(TEST_HEIGHT>>8);
            data=window;
        }
        const u32 result=CALL(0x10367fe1u,u32,const u8 *,u32)(data,bytes);
        if (result) {

            return result;
        }

        source+=bytes;
    }
    /* The native restart next loads resource 80's full-image row through
     * 0x10300564. Keep its height aligned with the sensor packet until the
     * synchronous restart returns. The 2-line auxiliary row is independent. */
    /* Native selector 1 stages the full-size row through 0x102ff398 and
     * 0x10295c10. Match its height as well, using the original register writer. */
    wide_resource=resource;
    HALF(row+6u)=TEST_HEIGHT;
    override_sync_row(sync_row);
    start_window_sent=1u;
    return 0;
}

/* Recording ends in a stopped restart. Retire the recording raster
 * before re-entering the verified standby expansion path. */
static int resume_wide_view(u32 waited)
{
    if (load(&og_stock_requested)) return 0;
    const u32 movie=BYTE(RAW_MOVIE_PHASE);
    const u32 front_height=WORD(FRONT_HEIGHT), dma_height=WORD(DMA_HEIGHT);
    int raw_geometry=front_height==(TEST_HEIGHT<<16) && dma_height==(RAW_TEST<<16);
    raw_geometry=raw_geometry || (front_height==(STOCK_HEIGHT<<16) && dma_height==(RAW_HEIGHT<<16));
    if (!load(&return_stopped) || load(&return_attempt) || !load(&raw_kept) ||
        !waited || !profile() || !four_slots() || WORD(PENDING_STOP) || (WORD(SUBMITTED)&~1u) ||
        (movie!=2u && movie!=3u) ||
        BYTE(RAW_ENCODER_PHASE)!=3u ||
        WORD(FRONT_WIDTH)!=(RECEIVE_WIDTH<<16) || !raw_geometry ||
        WORD(SCALER_HEIGHT)!=front_height || WORD(DMA_FORMAT)!=RAW_FORMAT || WORD(DMA_WIDTH)!=(RAW_WIDTH<<16) ||
        WORD(SCALER_WIDTH)!=WORD(DMA_WIDTH)) return 0;

    store(&return_attempt,1u);
    retire_raw_raster(1);
    store(&wide_input,0u);
    /* Both sensor restart and replay must qualify fresh standby frames. */
    store(&raw_attempt,0u);
    store(&view_frames,0u);
    wide_resource=0;
    set_geometry(STOCK_HEIGHT,RAW_HEIGHT);
    store(&state,STARTING);
    return 1;
}

static u32 start_sensor(u32 native,u32 shadow,u32 mode)
{
    const u32 stage=load(&state);
    if (stage!=STARTING && !(stage==WIDE && resume_wide_view(wait_ok))) {
        if (stage==WIDE && BYTE(SENSOR_MODE)==MENU_SENSOR_MODE && WORD(OG_SHOOTING_MODE)==1u &&
            !load(&og_stock_requested) && !load(&raw_kept) && !BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE)) {
            store(&view_frames,0u);
            store(&deadline,0u);
            store(&state,SUSPENDED);
        }
        restore_input(wait_ok);
        return CALL(native,u32,u32)(mode);
    }
    const int ready=wait_ok && !WORD(PENDING_STOP) && !(WORD(SUBMITTED)&~1u) && profile() && four_slots();
    start_window_sent=0;
    const u32 result=CALL(ready ? shadow : native,u32,u32)(mode);
    if (wide_resource) {
        const u32 readout=wide_resource+READOUT_ROW+6u;
        if (HALF(readout)==TEST_HEIGHT) HALF(readout)=STOCK_HEIGHT;
        __asm__ volatile("dmb sy" ::: "memory");
    }
    /* After a partial sensor transfer, wait for a native stopped restart. */
    store(&state,result || !start_window_sent ? DECLINED : WIDE);
    return result;
}

static u32 normal_start(u32 mode)
{
    return start_sensor(0x102d9781u,(u32)restart_normal|1u,mode);
}

static u32 alternate_start(void)
{
    return start_sensor(0x102d9929u,(u32)restart_alternate|1u,0u);
}

static u32 startup_wait(u32 mask,u32 delay,u32 tag)
{
    const u32 result=CALL(0x1026c345u,u32,u32,u32,u32)(mask,delay,tag);
    if (!result) wait_ok=0;
    return result;
}

static void dispatch_sensor(u32 handler,u32 events)
{
    const int stopping=(events&SENSOR_STOP) && load(&wide_input);
    CALL(handler,void,u32)(events);
    if (!stopping) return;
    if (load(&raw_kept) && load(&raw_frame_seen) && BYTE(RAW_MOVIE_PHASE)==2u && BYTE(RAW_ENCODER_PHASE)==3u &&
        BYTE(0xb1868510u)==13u && !WORD(PENDING_STOP) && !WORD(SUBMITTED))
        store(&return_stopped,1u);
    /* The next prepare starts with stock tables after all channels stop. */
    if (!WORD(PENDING_STOP) && !WORD(SUBMITTED) &&
        !WORD(FRONT_HEIGHT) && !WORD(SCALER_HEIGHT) && load(&wide_input))
        restore_input(0);
}

static void sensor_task(u32 events)
{
    const u32 transition=events&(SENSOR_RESTART|SENSOR_REPLAY|SENSOR_STOP);
    if (transition) og_trace_sample(OG_TRACE_SENSOR_BEGIN,events);
    if ((events&SENSOR_RESTART) && (load(&state)==STARTING || load(&wide_input))) {
        wait_ok=1;
        dispatch_sensor((u32)(sensor_code+2)|1u,events);
        release_sync_row();
        if (load(&state)==STARTING) store(&state,DECLINED);
        og_trace_sample(OG_TRACE_SENSOR_END,events);
        return;
    }
    /* The command-8 continuation also reaches 0x102d9a2c(2) and reloads
     * this row. Keep the override scoped to the native sensor dispatch. */
    if ((events&SENSOR_REFRESH) && !(events&(SENSOR_RESTART|SENSOR_REPLAY|SENSOR_STOP)) &&
        load(&state)==WIDE && load(&wide_input) && !WORD(PENDING_STOP) &&
        wide_resource && WORD(RESOURCE_BASE)==wide_resource && profile() &&
        stock_sync_row(wide_resource+SYNC_ROW)) {
        override_sync_row(wide_resource+SYNC_ROW);
        CALL(SENSOR_NATIVE,void,u32)(events);
        release_sync_row();

        return;
    }
    dispatch_sensor(SENSOR_NATIVE,events);
    if (transition) og_trace_sample(OG_TRACE_SENSOR_END,events);
}

static u32 recording_window_check(u32 waited)
{
    if (load(&og_record_pool_retiring)) return OG_CHECK_BUFFERS;
    if (!waited) return OG_CHECK_WAIT;
    if (load(&og_stock_requested) || load(&state)!=WIDE) return OG_CHECK_MODE;
    if (load(&raw_attempt) || !load(&recording_buffers_ready)) return OG_CHECK_BUFFERS;
    if (load(&view_frames)<VIEW_FRAMES) return OG_CHECK_FRAMES;
    if (BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE)) return OG_CHECK_PHASE;
    if (WORD(PENDING_STOP) || (WORD(SUBMITTED)&~1u)) return OG_CHECK_STOP;
    if (!profile()) return OG_CHECK_PROFILE;
    if (!four_slots()) return OG_CHECK_SLOTS;
    return OG_CHECK_READY;
}

static u32 window_resource(u32 *packet)
{
    const u32 resource=WORD(RESOURCE_BASE);
    *packet=packet_address();
    return *packet && stock_readout_row(resource+READOUT_ROW) && stock_sync_row(resource+SYNC_ROW) ? resource : 0;
}

static u32 replay_window(u32 resource,u32 packet)
{
    const u32 height=resource+READOUT_ROW+6u;
    HALF(packet)=TEST_START;
    HALF(packet+2u)=TEST_HEIGHT;
    HALF(height)=TEST_HEIGHT;
    override_sync_row(resource+SYNC_ROW);
    const u32 result=CALL(0x102d9929u,u32,void)();
    HALF(packet)=STOCK_START;
    HALF(packet+2u)=STOCK_HEIGHT;
    HALF(height)=STOCK_HEIGHT;
    release_sync_row();
    return result;
}

static int replay_return_window(u32 waited)
{
    if (load(&state)!=WIDE || !load(&return_stopped)) return 0;
    u32 packet;
    const u32 resource=window_resource(&packet);
    if (!resource || resource!=wide_resource || !resume_wide_view(waited)) return 0;

    const u32 result=replay_window(resource,packet);
    if (result || HALF(READOUT_HEIGHT)!=TEST_HEIGHT || WORD(SYNC_HEIGHT)!=TEST_HEIGHT) return 0;
    wide_resource=resource;
    store(&wide_input,1u);
    store(&state,WIDE);

    CALL(0x1026c1d5u,void,u32)(result);
    return 1;
}

/* Replay selector 2 with the validated standby window before class 11
 * opens its DMA writer. */
static int keep_recording_window(u32 waited)
{
    const u32 check=recording_window_check(waited);
    og_trace_sample(OG_TRACE_RECORD_CHECK,check);
    if (check!=OG_CHECK_READY) return 0;
    u32 packet;
    const u32 resource=window_resource(&packet);
    if (!resource || resource!=wide_resource) {
        og_trace_sample(OG_TRACE_RECORD_CHECK,OG_CHECK_RESOURCE);
        return 0;
    }

    store(&return_stopped,0u);
    store(&return_attempt,0u);
    store(&raw_frame_seen,0u);
    reset_recording_setup();
    store(&recording_buffers_ready,0u);
    store(&raw_attempt,1u);
    store(&raw_kept,1u);
    const u32 result=replay_window(resource,packet);
    og_trace_sample(OG_TRACE_REPLAY_RESULT,result);

    if (result || WORD(SYNC_HEIGHT)!=TEST_HEIGHT) {
        restore_input(!WORD(PENDING_STOP) && !(WORD(SUBMITTED)&~1u));
        return 0;
    }
    CALL(0x1026c1d5u,void,u32)(result);
    return 1;
}

static int menu_replay_pending(void)
{
    if (load(&og_stock_requested)) return 0;
    const u32 stage=load(&state);
    if (BYTE(SENSOR_MODE)!=FX_HD_SENSOR_MODE) return 0;
    if (stage==SUSPENDED) return load(&replay_class)==STANDBY_CLASS;
    if (load(&og_i_requested))
        return stage==PRIME;
    return stage==PRIME && BYTE(MENU_RASTER)==MENU_CLASS;
}

/* The menu has a temporary sensor period. Check the FX timing after the
 * native replay, before the next class-6 prepare programs receiver and DMA. */
static int enter_standby_view(u32 waited,u32 target)
{
    u32 expected=load(&state);
    const int compatible=target==STANDBY_CLASS && BYTE(SENSOR_MODE)==FX_HD_SENSOR_MODE &&
        !load(&og_stock_requested) && (expected==SUSPENDED || (expected==WIDE && !load(&raw_kept)));
    if ((!compatible && !(expected==PRIME && menu_replay_pending())) ||
        !__atomic_compare_exchange_n(&state,&expected,STARTING,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return 0;

    if (!waited || WORD(PENDING_STOP) || (WORD(SUBMITTED)&~1u) ||
        BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE) || !four_slots()) return 0;
    u32 packet;
    const u32 resource=window_resource(&packet);
    if (!resource) return 0;

    const u32 result=replay_window(resource,packet);
    const u32 lines=WORD(FRAME_LINES);
    const u32 expected_lines=og_active_rate()->lines;
    if (result || !profile() || (lines!=expected_lines && lines!=expected_lines+2u) || HALF(LINE_CLOCKS)!=499u ||
        HALF(READOUT_HEIGHT)!=TEST_HEIGHT || WORD(SYNC_HEIGHT)!=TEST_HEIGHT) return 0;

    wide_resource=resource;
    store(&view_frames,0u);
    store(&wide_input,1u);
    store(&state,WIDE);
    CALL(0x1026c1d5u,void,u32)(result);
    return 1;
}

/* The bit-5 restart also replays the stock sensor program. Resume the
 * native sequence after its wait, restoring input before that replay. */
__attribute__((used,noinline)) static void resume_replay(u32 driver,u32 delay)
{
    if (WORD(driver+0x10u)) return;
    const u32 waited=CALL(0x1026c345u,u32,u32,u32,u32)(4u,delay,0x15u);
    CALL(0x103610d3u,void,u32,u32)(0xb18685c0u,4u);
    const u32 target=__atomic_exchange_n(&replay_class,0u,__ATOMIC_ACQ_REL);
    /* A menu return can pass through a temporary sensor mode. If the first
     * replay falls back to stock, og_after_live can retry once the view is
     * stable. Its deadline distinguishes that retry from the native return. */
    const int menu_return=target==STANDBY_CLASS && load(&state)==SUSPENDED && !load(&deadline);
    if (enter_standby_view(waited,target)) return;
    if (replay_return_window(waited)) return;
    /* A standby shutter uses stock FHD through JPEG completion. No encoder
     * stop follows it. Keep the OG selection for the next class-6 replay. */
    if (target==STILL_REQUEST && waited && load(&state)==WIDE && !load(&raw_kept) &&
        !load(&og_stock_requested) && !BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE)) {
        store(&view_frames,0u);
        store(&deadline,0u);
        store(&state,SUSPENDED);
    }
    if (target==RECORD_CLASS && keep_recording_window(waited)) return;
    restore_input(waited!=0u);
    const u32 result=CALL(0x102d9929u,u32,void)();
    CALL(0x1026c1d5u,void,u32)(result);
    if (load(&state)==STARTING)
        store(&state,menu_return && !result && !load(&og_stock_requested) ? SUSPENDED : DECLINED);
}

__attribute__((used,noinline)) static u32 restoring_replay(void)
{
    if (menu_replay_pending()) return 1u;
    return load(&wide_input);
}

__attribute__((naked)) static u32 sensor_notice(void)
{
    __asm__ volatile(
        "ldr ip, =0x1026c85b\n"
        "cmp lr, ip\n"
        "bne 1f\n"
        "push {r0,r1,r2,r3,r4,lr}\n"
        "bl restoring_replay\n"
        "cmp r0, #0\n"
        "pop.w {r0,r1,r2,r3,r4,lr}\n"
        "beq 1f\n"
        "push {r4,lr}\n"
        "ldr ip, =0x10394d07\n"
        "blx ip\n"
        "mov r0, r5\n"
        "mov r1, r11\n"
        "bl resume_replay\n"
        "pop.w {r4,lr}\n"
        "ldr pc, =0x1026c87b\n"
        "1: ldr pc, =0x10394d07\n"
        ".ltorg\n");
}

static const void *front_table(u32 type,u32 size)
{
    if (load(&wide_input) && type==6u && size==4u) return front;
    if (load(&raw_kept) && type==11u && size==4u) return raw_front;
    return CALL(0x102ce4a1u,const void *,u32,u32)(type,size);
}

static const void *scaler_table(u32 type,u32 size)
{
    if (load(&wide_input) && type==6u && size==4u) return scaler;
    if (load(&raw_kept) && type==11u && size==4u) return raw_scaler;
    return CALL(0x102ce4cbu,const void *,u32,u32)(type,size);
}

static int stock_raster(u32 desc,u32 width,u32 pitch,u32 height)
{
    return known_ram(desc,0x38u) && BYTE(desc+0x24u)==2u && HALF(desc+0x26u)==pitch &&
        HALF(desc+0x28u)==width && HALF(desc+0x2au)==height &&
        HALF(desc+0x2cu)==width && HALF(desc+0x2eu)==height;
}

#include "open_gate_standby.h"

static int og_record_ready(void);
static void og_record_retire_native_slots(void);
static void og_record_release_native_slots(void);
static void og_record_upload(const u32 *request,u32 work);
static void og_record_attach_notice(void);
static void og_record_detach_notice(void);
#include "open_gate_live_codec.h"
#include "open_gate_isp_input.h"
#include "open_gate_isp_aux.h"
#include "open_gate_band.h"

static u32 apply_raster(const u32 *config,u32 flags)
{
    /* The DMA writer handles the extra rows. The stock ISP is deliberately
     * allowed to read its original 778 rows from the same full-width slot. */
    const u32 desc=config[6];
    if (!load(&wide_input) || BYTE((u32)config+1u)!=4u)
        return CALL(0x1023c847u,u32,const u32 *,u32)(config,flags);
    if (load(&raw_kept) && (u32)config==0xb25eeff8u && BYTE((u32)config)==11u &&
        stock_raster(desc,RAW_WIDTH,RAW_STRIDE,RAW_HEIGHT)) {
        for (u32 i=0;i<14u;++i) raw_raster[i]=WORD(desc+4u*i);
        HALF((u32)raw_raster+0x2au)=RAW_TEST;
        HALF((u32)raw_raster+0x2eu)=RAW_TEST;
        raw_config=(u32)config;
        raw_descriptor=desc;
        /* The online writer also reads this config's active height. */
        WORD((u32)config+0x18u)=(u32)raw_raster;
        const u32 result=CALL(0x1023c847u,u32,const u32 *,u32)(config,flags);

        return result;
    }
    if (BYTE((u32)config)!=6u || !stock_raster(desc,CFB_WIDTH,CFB_PITCH,CFB_STOCK))
        return CALL(0x1023c847u,u32,const u32 *,u32)(config,flags);
    u32 local[8], raster[14];
    for (u32 i=0;i<8u;++i) local[i]=config[i];
    for (u32 i=0;i<14u;++i) raster[i]=WORD(desc+4u*i);
    HALF((u32)raster+0x2au)=CFB_TEST;
    HALF((u32)raster+0x2eu)=CFB_TEST;
    local[6]=(u32)raster;
    const u32 result=CALL(0x1023c847u,u32,const u32 *,u32)(local,flags);

    return result;
}

static u32 apply_input(u32 mask,const void *table)
{
    const u32 driver=0xb26b38b4u;
    WORD(driver+4u)|=mask;
    WORD(driver+0xcu)|=mask;
    BYTE(driver+0x18u)|=2u;
    if (mask&0x80u) WORD(driver+0x20u)=1u;
    return CALL((u32)(input_code+2)|1u,u32,u32,u32,const void *)(mask,0u,table);
}

__attribute__((used,noinline)) static u32 prepare_resume(u32 work)
{
    if (!load(&wide_input) || !profile() || !known_ram(work,0x148u))
        return 0x10232051u;
    const u32 capture=WORD(work+0x144u);
    if (!known_ram(capture,0x168bu) || BYTE(capture+0x4d4u)!=4u)
        return 0x10232051u;
    const u32 type=BYTE(capture+0x168au), desc=WORD(work+0x68u);
    if (type==6u && stock_raster(desc,CFB_WIDTH,CFB_PITCH,CFB_STOCK))
        return (u32)(prepare_code+0x10)|1u;
    if (type==11u && load(&raw_kept) && BYTE(capture)==1u && !BYTE(capture+1u) &&
        BYTE(capture+0x4d5u)==1u && BYTE(capture+0x4d6u)==og_active_rate()->sensor && !WORD(PENDING_STOP) &&
        !(WORD(SUBMITTED)&~1u) && stock_raster(desc,RAW_WIDTH,RAW_STRIDE,RAW_HEIGHT))
        return (u32)(prepare_code+0x10)|1u;
    return 0x10232051u;
}

__attribute__((naked)) static u32 capture_notify(void)
{
    __asm__ volatile(
        "ldr ip, =0x10232051\n"
        "cmp lr, ip\n"
        "bne 1f\n"
        "push {r4,lr}\n"
        "mov r4, r6\n"
        "ldr ip, =0x10327977\n"
        "blx ip\n"
        "mov r0, r4\n"
        "bl prepare_resume\n"
        "pop.w {r4,lr}\n"
        "bx r0\n"
        "1: ldr pc, =0x10327977\n"
        ".ltorg\n"
    );
}

/* Count consecutive frames over two passes through the four DMA slots. */
static void standby_frame(void)
{
    if (BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE) || WORD(PENDING_STOP) ||
        geometry()!=TEST_VIEW || WORD(PREVIEW+8u)!=CFB_PITCH || WORD(PREVIEW+0x70u)!=3u) return;

    const u32 slot=WORD(PREVIEW+0x74u), base=WORD(PREVIEW+0x78u);
    const u32 tail=(CFB_PACKED_PITCH*CFB_TEST)&~511u;
    if (slot>=RAW_SLOT_COUNT || base!=z72_raw_slot_address(slot) ||
        WORD(PREVIEW+0x7cu)!=base+tail || WORD(PREVIEW+0x74u)!=slot) return;

    u32 frames=load(&view_frames);
    if (frames && slot==view_last_slot) return;
    const u32 now=clock_us(), period=now-view_last_time;
    const u32 expected=og_active_rate()->period;
    if (frames && (slot!=(view_last_slot+1u)%RAW_SLOT_COUNT || period<expected-2000u || period>expected+2000u))
        frames=0;
    view_last_time=now;
    view_last_slot=slot;
    if (frames<VIEW_FRAMES) ++frames;
    store(&view_frames,frames);
}

static int raw_capture_active(void)
{
    return load(&raw_kept) && BYTE(RAW_MOVIE_PHASE)==1u && BYTE(RAW_ENCODER_PHASE)==1u &&
        BYTE(CAPTURE_TYPE)==RAW_TYPE && profile() && !WORD(PENDING_STOP) &&
        geometry()==TEST_RAW && (WORD(GEOMETRY+0x2cu)&2u) && WORD(PREVIEW+8u)==RAW_STRIDE;
}

#include "open_gate_native_record.h"
#include "open_gate_full_preview.h"

static void reset_recording_setup(void)
{
    for (u32 i=0;i<OG_REC_FIELDS;++i) store(&og_record_trace[i],0u);
    if (load(&og_active_choice)==OG_50) {
        store(&og_record_release_active,0u);
        og_record_reset_inputs();
    }
    og_isp_ring_reset();
    og_band_gain_filtered=-1;
    store(&og_record_trace[OG_REC_START_US],clock_us());
    isp_prepared=0;
    store(&native_pool_ready,0u);
    live_codec_setup=0;
    store(&live_codec_configured,0u);
    store(&live_sps_size,0u);
    store(&og_record_mode_changed,0u);
    store(&og_full_front,0u);
    store(&og_full_work,0u);
    store(&og_full_disabled,0u);
    store(&og_full_job,OG_FULL_IDLE);
}

/* The native wait returns before display and encoder enqueue. */
static void capture_completed(u32 work,u32 observed,u32 expected,u32 result)
{
    if (og_standby_frame_work(work)) {
        const u32 body=WORD(OG_STANDBY_LCD_EVENT);
        if (result==1u && body && !(body&(body-1u)) && !(observed&0x80000000u) &&
            (observed&expected&body)) {
            store(&og_standby_request,WORD(work+8u));
            store(&og_standby_frame,work);
        }
        return;
    }
    if (result==1u && expected && !(observed&0x80000000u) && (observed&expected)==expected &&
        load(&mipu_active) && raw_capture_active() && known_ram(work,0x148u) &&
        BYTE(work+0xdu)==RAW_TYPE && WORD(work+0x30u))
        og_full_frame_ready(work,WORD(work+8u));
}

static void observe_raw_irq(void)
{
    if (load(&state)==WIDE && load(&wide_input) && (WORD(RAW_IRQ)&WORD(RAW_MASK)&0x40u)) {
        if (BYTE(RAW_MOVIE_PHASE)==1u) {
            if (!load(&raw_frame_seen) && raw_capture_active() && WORD(PREVIEW+0x70u)==3u) {
                const u32 slot=WORD(PREVIEW+0x74u), base=WORD(PREVIEW+0x78u);
                const u32 tail=(RAW_TEST*RAW_STRIDE)&~511u;
                const int valid=slot<RAW_SLOT_COUNT && base==z72_raw_slot_address(slot) &&
                    WORD(PREVIEW+0x7cu)==base+tail && WORD(PREVIEW+0x74u)==slot;
                if (valid) store(&raw_frame_seen,1u);
            }
        } else {
            standby_frame();
        }
    }
}

static u32 raw_irq(u32 a,u32 b,u32 c,u32 d)
{
    observe_raw_irq();
    return CALL(RAW_IRQ_NATIVE,u32,u32,u32,u32,u32)(a,b,c,d);
}

static u32 standby_completion(u32 context,u32 a,u32 b,u32 c)
{
    if (WORD(OG_SHOOTING_MODE) && load(&wide_input)) return nlog_done_dispatch(context);
    return CALL(NLOG_DONE_NATIVE,u32,u32,u32,u32,u32)(context,a,b,c);
}

static u32 record_completion(u32 context,u32 a,u32 b,u32 c)
{
    if (WORD(OG_SHOOTING_MODE) && load(&wide_input)) return nlog_done_dispatch(context);
    return CALL(NLOG_DONE_NATIVE,u32,u32,u32,u32,u32)(context,a,b,c);
}

static const struct {u32 slot,native,hook;} hooks[]={
    {META_SLOT,META_NATIVE,(u32)capture_notify},
    {SENSOR_SLOT,SENSOR_NATIVE,(u32)sensor_task}, {NOTICE_SLOT,NOTICE_NATIVE,(u32)sensor_notice},
    {RAW_IRQ_SLOT,RAW_IRQ_NATIVE,(u32)raw_irq},
    {ISP_TASK_SLOT,ISP_TASK_NATIVE,(u32)isp_task},
    {MIPU_SUBMIT_SLOT,MIPU_SUBMIT_NATIVE,(u32)mipu_submit},
    {MIPU_WRITER_SLOT,MIPU_WRITER_NATIVE,(u32)mipu_writer},
    {OG_STANDBY_PLAN_SLOT,OG_STANDBY_PLAN_NATIVE,(u32)og_standby_plan},
    {OG_STANDBY_WRITER_SLOT,MIPU_WRITER_NATIVE,(u32)mipu_writer},
    {OG_STANDBY_SUBMIT_SLOT,MIPU_SUBMIT_NATIVE,(u32)mipu_submit},
    {OG_STANDBY_COMPLETION_SLOT,NLOG_DONE_NATIVE,(u32)standby_completion},
    {NLOG_DONE_SLOT,NLOG_DONE_NATIVE,(u32)record_completion},
    {NATIVE_GRAPH_SLOT,NATIVE_GRAPH,(u32)native_writer_graph},
    {LIVE_CODEC_SLOT,LIVE_CODEC_NATIVE,(u32)live_codec_task},
    {LIVE_CODEC_CB,LIVE_CODEC_CB_NATIVE,(u32)live_output},
    {OG_RECORD_TASK_SLOT,OG_RECORD_TASK_NATIVE,(u32)og_record_task},
};

static int install(void)
{
    if (!nlog_completion_prepare(capture_completed)) return 0;
    for (u32 i=0;i<sizeof(hooks)/sizeof(hooks[0]);++i) {
        if (z72_movie_hook_replace(hooks[i].slot,hooks[i].native,hooks[i].hook)) continue;
        while (i) {
            --i;
            z72_movie_hook_replace(hooks[i].slot,hooks[i].hook,hooks[i].native);
        }
        return 0;
    }
    return 1;
}

static void uninstall(void)
{
    for (u32 i=0;i<sizeof(hooks)/sizeof(hooks[0]);++i) {
        z72_movie_hook_replace(hooks[i].slot,hooks[i].hook,hooks[i].native);
    }
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (load(&og_full_job)==OG_FULL_OFFERED) og_full_process();
        if (load(&og_record_timeout) && !load(&live_codec_active) &&
            !__atomic_exchange_n(&og_record_busy,1u,__ATOMIC_ACQUIRE)) {
            og_record_reap_copy();
            store(&og_record_busy,0u);
        }
        const u32 stage=load(&state), until=load(&deadline);
        if (stage==WIDE && load(&og_i_refresh_pending)) {
            store(&og_i_refresh_pending,0u);
            if (!load(&og_stock_requested)) z72_movie_i_refresh_root();
        }
        og_record_release_native_slots();
        const u32 retry=load(&og_i_retry_at);
        if (stage==PRIME && retry && (int)(clock_us()-retry)>=0 && !load(&og_stock_requested)) {
            store(&og_i_retry_at,0u);
            og_i_request_reapply();
        }
        if (stage==PRIME && until && (int)(clock_us()-until)>=0 &&
            (load(&og_i_requested) || BYTE(MENU_RASTER)!=MENU_CLASS) &&
            !BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE)) {
            u32 expected=PRIME;
            __atomic_compare_exchange_n(&state,&expected,DECLINED,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
        } else if (stage==SUSPENDED && (load(&og_stock_requested) || !WORD(OG_SHOOTING_MODE) ||
                   (until && (int)(clock_us()-until)>=0))) {
            u32 expected=SUSPENDED;
            __atomic_compare_exchange_n(&state,&expected,RESTORED,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
        } else if (stage==WIDE && load(&return_attempt) && !load(&recording_buffers_ready) &&
            !BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE) && !BYTE(LIVE_CODEC_STATE) &&
            !load(&live_codec_active) && !load(&og_record_busy) && !load(&og_full_showing) &&
            !load(&og_record_timeout) && !WORD(PENDING_STOP)) {
            og_record_reset_inputs();
            og_record_neutral(og_record_frames[0].y);
            store(&recording_buffers_ready,1u);
        } else if ((stage==RESTORED || stage==DECLINED) && !load(&wide_input) &&
            !BYTE(RAW_MOVIE_PHASE) && !BYTE(RAW_ENCODER_PHASE) && !BYTE(LIVE_CODEC_STATE) &&
            !load(&live_codec_active) && !WORD(NATIVE_A8_HANDLE) && !load(&og_record_busy) &&
            !load(&og_full_showing) && !WORD(PENDING_STOP)) {
            uninstall();
            og_record_discard();
            store(&og_i_refresh_pending,0u);
            store(&state,IDLE);
            z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
        }
        const u32 sleep=stage==WIDE && load(&live_codec_active) && !load(&og_full_disabled) ? 2u : 50u;
        CALL(0x103dc539u,void,u32)(sleep);
    }
}

static int start_worker(void)
{
    if (worker_running) return 1;
    if (!task_control[0]) {
        const u32 *source=CALL(0x103d3dffu,const u32 *,u32)(0x10005u);
        const u32 address=(u32)source;
        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task_descriptor)) ||
            known_ram(address,sizeof(task_descriptor)))) return 0;
        for (u32 i=0;i<7u;++i) task_descriptor[i]=source[i];
        task_descriptor[0]=(task_descriptor[0]&~255u)|2u;
        task_descriptor[2]=8192u;
        task_descriptor[6]&=0xffffu;
        CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(task_control,worker,task_descriptor);
    }
    worker_running=(int)task_control[0]>0 && !CALL(0x103606dfu,int,void *)(task_control);
    return worker_running;
}

static int og_engaged(void)
{
    return load(&state)!=IDLE;
}

static int arm_expand(u32 choice)
{
    if (og_engaged() || BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE) || load(&og_record_timeout)) return 0;
    if (!z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE)) return 0;
    if (!z72_movie_mux_ensure()) {
        z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
        return 0;
    }
    if (!start_worker() || !install_replay_hook()) goto failed;
    if (!og_record_prepare() || !install()) goto failed;
    if (choice==OG_50) {
        mipu_install_ring_seed();
        og_record_install_release();
    }
    install_isp_mesh_hook();
    install_isp_calibration_hook();
    install_isp_aux_hooks();
    install_live_metadata_hook();

    og_record_reset_inputs();
    store(&recording_buffers_ready,1u);
    store(&deadline,0u);
    store(&replay_class,0u);
    store(&view_frames,0u);
    store(&og_stock_requested,0u);
    store(&raw_attempt,0u);
    store(&raw_frame_seen,0u);
    store(&return_stopped,0u);
    store(&return_attempt,0u);
    store(&og_i_retry_at,0u);
    store(&og_i_retry_used,0u);
    store(&og_active_choice,choice);
    store(&state,PRIME);
    return 1;

failed:
    og_record_discard();
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
    return 0;
}

#include "open_gate_record_menu.h"

static int og_start_live_choice(u32 choice)
{
    const struct og_rate *rate=&og_rates[choice];
    if (!WORD(OG_SHOOTING_MODE) || WORD(0xb202f728u)!=0xb1821b1cu || og_size_preset()!=rate->preset ||
        BYTE(SENSOR_MODE)!=FX_HD_SENSOR_MODE || !og_sensor_period_matches(rate) || geometry()!=STOCK_VIEW ||
        load(&state)!=IDLE || WORD(PENDING_STOP) || !four_slots() || !og_i_arm(choice)) return 0;
    store(&og_i_refresh_pending,1u);
    og_i_request_reapply();
    return 1;
}

static int og_restore_choice(const u32 *words,u32 count)
{
    (void)count;
    const u32 stage=load(&state),wanted=words[0];
    store(&og_preference,wanted);
    if (!wanted) store(&og_menu_pending,0u);
    if (wanted ? og_mode_selected() && load(&og_active_choice)==wanted : stage==IDLE) return 1;
    if (BYTE(RAW_MOVIE_PHASE) || BYTE(RAW_ENCODER_PHASE)) return 0;
    if (!wanted) {
        if (stage==PRIME) {
            u32 expected=PRIME;
            __atomic_compare_exchange_n(&state,&expected,DECLINED,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
        } else if (stage==SUSPENDED || stage==WIDE) {
            if (!__atomic_exchange_n(&og_stock_requested,1,__ATOMIC_ACQ_REL) && stage==WIDE)
                og_i_request_reapply();
        }
        return 0;
    }
    if (stage==IDLE && og_start_live_choice(wanted)) store(&og_menu_pending,0u);
    return 0;
}

static const u32 og_defaults[]={0};
static const struct extension_settings_profile og_profiles[]={
    {.file=&og_settings,.defaults=og_defaults,.count=1,.restore=og_restore_choice},
    {0},
};

static int og_prepare(void)
{
    if (WORD(OG_STANDBY_COMPLETION_SLOT)!=NLOG_DONE_NATIVE || WORD(NLOG_DONE_SLOT)!=NLOG_DONE_NATIVE) return 0;
    const u32 stock_front=0x119b7834u, stock_scaler=0x119b97ccu;
    const u32 movie_front=0x119b8104u, movie_scaler=0x119b9b44u;
    if (WORD(stock_front)!=STOCK_HEIGHT || WORD(stock_front+4u)!=RECEIVE_WIDTH ||
        HALF(stock_scaler+0x16u)!=STOCK_HEIGHT || HALF(stock_scaler+0x6cu)!=CFB_STOCK ||
        WORD(movie_front)!=STOCK_HEIGHT || WORD(movie_front+4u)!=RECEIVE_WIDTH ||
        HALF(movie_scaler+0x16u)!=STOCK_HEIGHT || HALF(movie_scaler+0x6cu)!=RAW_HEIGHT) return 0;
    CALL(0x10360facu,void,void *,const void *,u32)(front,(const void *)stock_front,sizeof(front));
    CALL(0x10360facu,void,void *,const void *,u32)(scaler,(const void *)stock_scaler,sizeof(scaler));
    CALL(0x10360facu,void,void *,const void *,u32)(raw_front,(const void *)movie_front,sizeof(raw_front));
    CALL(0x10360facu,void,void *,const void *,u32)(raw_scaler,(const void *)movie_scaler,sizeof(raw_scaler));
    HALF((u32)raw_front)=TEST_HEIGHT;
    HALF((u32)raw_scaler+0x16u)=TEST_HEIGHT;
    HALF((u32)raw_scaler+0x6cu)=RAW_TEST;
    if (!build_capture_shadows((u32)apply_input,(u32)apply_raster,(u32)front_table,(u32)scaler_table) ||
        !build_sensor_shadow((u32)normal_start,(u32)alternate_start,(u32)startup_wait) ||
        !build_window_transport((u32)send_window)) return 0;
    if (!build_isp_input()) return 0;
    if (!build_mipu_writer() || !build_native_writer()) return 0;
    if (!live_build_codec()) return 0;
    if (!og_full_build()) return 0;
    if (!og_standby_plan_build()) return 0;
    og_band_build_lut();
    HALF((u32)front)=TEST_HEIGHT;
    HALF((u32)scaler+0x16u)=TEST_HEIGHT;
    HALF((u32)scaler+0x6cu)=CFB_TEST;
    return og_size_prepare();
}

static const unsigned short *og_label(u32 language,u32 offset)
{
    (void)language;
    if (offset==3u) return u"2058x1372; 50p";
    if (offset==2u) return u"2058x1372; 30p";
    return u"2058x1372; 25p";
}

static void og_bind(u32 text,u32 icon)
{
    og_size_title=text;
    og_wheel_title=text+1u;
    og_icon_base=icon;
}

static const struct z72_menu_resources og_resources={
    .labels=1+OG_CHOICES,.icons=sizeof(og_masks)/sizeof(og_masks[0]),
    .label=og_label,.images=og_masks,.bind=og_bind,
};

static const struct z72_i_menu_client og_i_menu={og_i_input,og_i_event};

__attribute__((visibility("hidden"))) const struct z72_feature z72_open_gate={
    .resources=&og_resources,.movie_i=&og_i_menu,.settings_profiles=og_profiles,
    .prepare_hooks=og_prepare,
    .install_hooks=og_size_publish,
    .update_live=og_before_live,
    .after_live=og_after_live,
    .after_live_idle=og_refresh_hud,
    .before_mux_header=og_mux_header,
    .diagnostics=&og_diagnostics,
};
