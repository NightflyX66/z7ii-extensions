/* SPDX-License-Identifier: MIT */
#include "pixel_shift.h"
#include "photo_capture_state.h"
#include "photo_capture_hooks.h"
#include "shutter_input.h"
#include "display_state.h"
#include "extension_settings.h"
#include "nef.h"
#include "native_task.h"
#include "status_icons.h"
#include "feature_labels.h"

#define WORD PIXEL_WORD
#define BYTE PIXEL_BYTE
#define HALF PIXEL_HALF
#define CALL PIXEL_CALL

extern __attribute__((visibility("hidden"))) const struct z72_feature z72_pixel_shift;

#include "pixel_shift_vr.h"

enum {
    PIXEL_IDLE, PIXEL_RUNNING, PIXEL_STARTING, PIXEL_REVIEW_READY, PIXEL_REVIEW_SHOWING, PIXEL_CONFIGURING,
    PIXEL_REVIEW_EVENT=1, PIXEL_REVIEW_RPC=0x100u,
    PIXEL_REVIEW_PROPERTY=0x0308u, PIXEL_REVIEW_DESCRIPTOR=0x118fb584u,
    PIXEL_REVIEW_CACHE=0xb257586cu, PIXEL_DISPLAY_REFRESH_MS=500
};
enum {
    PIXEL_FILE_DONE=1, PIXEL_FILE_FAILED, PIXEL_IMAGE_CLOSED,
    PIXEL_SPLIT_NEF_CLOSED=4, PIXEL_SPLIT_JPEG_CLOSED=8,
    PIXEL_SPLIT_CLOSED=PIXEL_SPLIT_NEF_CLOSED|PIXEL_SPLIT_JPEG_CLOSED
};
enum { PIXEL_ROUTE_SINGLE=1, PIXEL_ROUTE_SPLIT_A, PIXEL_ROUTE_SPLIT_B };

/* A sensor position is sent up to three times before the series stops. */
enum { PIXEL_POSITION_TRIES=3 };

static const unsigned char pixel_delays[]={0,1,2,3,5,10};
static const unsigned char pixel_gaps[]={0,1,2,3,5,10,0};
static z72_u32 pixel_full_owned,pixel_pressed_at,pixel_count,pixel_delay,pixel_gap;
static z72_u32 pixel_state,pixel_tasks_started,pixel_review_request;
static z72_u32 pixel_job,pixel_release_result;
static z72_u32 pixel_observe_file,pixel_file_request,pixel_file_id,pixel_file_result;
static z72_u32 pixel_route,pixel_split_jpeg_id,pixel_split_closed;

static int pixel_photo_view(void)
{
    z72_u32 output=WORD(0xb181d3a4u)&7u,scene=BYTE(0xb181da91u);
    z72_u32 menu_mode=BYTE(0xb1824f0cu),review=BYTE(0xb1828174u);
    return ((output==1 && scene==0) || (output==4 && scene==2)) &&
        !BYTE(0xb1821b18u) && !WORD(0xb25519b8u) &&
        !BYTE(0xb202c016u) && !BYTE(0xb202c017u) &&
        !(menu_mode>=1 && menu_mode<=3) && !(review>=1 && review<=3);
}

static int pixel_hud_visible(void)
{
    unsigned char op=BYTE(0xb202be70u);
    return pixel_photo_view() && !WORD(0xb181dabcu) && WORD(0xb202f728u)==0xb1821b1cu &&
        (op==0 || op==2 || op==5) && !BYTE(0xb202c016u);
}

static void pixel_cal_refresh_timers(void)
{
    /* Keep the stock display and standby timers awake during RAW analysis. */
    CALL(0x106533d5u,void,z72_u32)(3);
    CALL(0x103db2c1u,void,void)();
}

static int pixel_ram_range(z72_u32 address,z72_u32 size)
{
    return !(address&3u) && address>=0xb1800000u && address<=0xb5f00000u-size;
}

#include "pixel_shift_capture_settings.h"
#include "calibration.h"
#include "calibration_hud.h"

static z72_u32 pixel_half_steps(void)
{
    return (PIXEL_X_MIN+pixel_setting(PIXEL_X))|((PIXEL_Y_MIN+pixel_setting(PIXEL_Y))<<8);
}

static void pixel_target(unsigned i,z72_u32 steps,int *x,int *y)
{
    /* Each group of four samples the four Bayer phases one pixel apart. */
    static const unsigned char corners[][2]={{0,0},{1,0},{1,1},{0,1}};
    const unsigned char *coarse=corners[i&3];
    const unsigned char *phase=corners[pixel_count>=16 ? (i>>2)&3 : 0];
    *x=21u*coarse[0]+phase[0]*((steps&255u)-coarse[0]);
    *y=18u*coarse[1]+phase[1]*(steps>>8);
}

static int pixel_cancelled(void)
{
    return z72_photo_powering_off() || !pixel_photo_view() ||
        (!PIXEL_LOAD(pixel_cal_job) && pixel_setting(PIXEL_MODE)==PIXEL_OFF);
}

int pixel_running(void)
{
    z72_u32 state=PIXEL_LOAD(pixel_state);
    return state!=PIXEL_IDLE && state!=PIXEL_REVIEW_READY;
}

int pixel_apply_profile(z72_u32 settings,z72_u32 mode)
{
    z72_u32 state=PIXEL_LOAD(pixel_state);
    if ((state!=PIXEL_IDLE && state!=PIXEL_REVIEW_READY) ||
        !__atomic_compare_exchange_n(&pixel_state,&state,PIXEL_CONFIGURING,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
    pixel_calibration_cancel();
    pixel_publish_settings(settings,mode);
    PIXEL_STORE(pixel_state,state);
    return 1;
}

static int pixel_shutter_event(z72_u32 callback)
{
    if (callback==0x1022aa25u)
        return __atomic_exchange_n(&pixel_full_owned,0,__ATOMIC_ACQ_REL)!=0;
    if (callback!=0x1022aa5du) return 0;
    if (PIXEL_LOAD(pixel_full_owned) || pixel_running() || PIXEL_LOAD(pixel_job)==2) {
        PIXEL_STORE(pixel_full_owned,1);
        return 1;
    }
    if (!PIXEL_LOAD(pixel_tasks_started) || z72_photo_powering_off() || !pixel_photo_view() ||
        (pixel_setting(PIXEL_MODE)==PIXEL_OFF && !PIXEL_LOAD(pixel_cal_armed))) return 0;

    PIXEL_STORE(pixel_full_owned,1);
    if (PIXEL_LOAD(reply)==0x102u) return 1;
    z72_u32 state=PIXEL_LOAD(pixel_state);
    do {
        if (state!=PIXEL_IDLE && state!=PIXEL_REVIEW_READY) return 1;
    } while (!__atomic_compare_exchange_n(&pixel_state,&state,PIXEL_STARTING,0,
                                          __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
    PIXEL_STORE(pixel_review_request,0);
    unsigned calibrate=__atomic_exchange_n(&pixel_cal_armed,0,__ATOMIC_ACQ_REL);
    PIXEL_STORE(pixel_cal_job,calibrate);
    if (calibrate) {
        PIXEL_STORE(pixel_cal_status[pixel_cal_index(calibrate)],PIXEL_CAL_RUNNING);
        PIXEL_STORE(pixel_cal_hud_text,PIXEL_HUD_PREPARE);
    } else PIXEL_STORE(pixel_cal_hud_text,0);
    pixel_pressed_at=pixel_tick();
    pixel_count=calibrate ? calibrate : 4u<<pixel_setting(PIXEL_COUNT);
    pixel_delay=pixel_delays[pixel_setting(PIXEL_DELAY)];
    pixel_gap=calibrate ? 0 : pixel_gaps[pixel_setting(PIXEL_GAP)];
    PIXEL_STORE(pixel_state,PIXEL_RUNNING);
    return 1;
}

static z72_u32 pixel_split_files(const volatile z72_u32 *groups,z72_u32 *jpeg,z72_u32 *nef)
{
    /* The stock card plan is [group count, count, ID, spare, count, ID, spare]. */
    if (groups[0]!=2 || groups[1]!=1 || groups[4]!=1) return 0;
    z72_u32 first=groups[2],second=groups[5];
    if ((first>>29)>1 || (second>>29)>1 || (first>>29)==(second>>29)) return 0;
    *nef=(first&15u)==1 ? first : second;
    *jpeg=*nef==first ? second : first;
    if ((*nef&15u)!=1 || (*jpeg&15u)!=0) return 0;
    return PIXEL_ROUTE_SPLIT_A+(*nef>>29);
}

static z72_u32 pixel_card_route(void)
{
    z72_u32 groups=CALL(0x10496b8bu,z72_u32,void)();
    if (groups==1) return PIXEL_ROUTE_SINGLE;
    if (groups!=2 || CALL(0x1034ffbfu,z72_u32,z72_u32)(0x161a)!=0) return 0;
    /* Ask the native planner where the current RAW+JPEG pair will go.
     * A split has one file per card; backup has both types on each card. */
    _Alignas(8) z72_u32 plan[10]={2,0,0,0,0,0,1},ids[7]={0};
    if (CALL(0x10496bb5u,z72_u32,const void *,void *,void *)(plan,0,ids)!=0x043a0080u) return 0;
    z72_u32 jpeg,nef;
    return pixel_split_files(ids,&jpeg,&nef);
}

static z72_u32 pixel_capture_ready(int require_prepared)
{
    int ready=!pixel_cancelled() && z72_photo_capture_idle() &&
        !CALL(0x1022cfa7u,z72_u32,z72_u32)(0x58) &&
        !CALL(0x1022cfa7u,z72_u32,z72_u32)(0x59) &&
        (!require_prepared ||
         (CALL(0x1063c7d5u,z72_u32,z72_u32)(PIXEL_SILENT_PHOTOGRAPHY)==1 &&
          CALL(0x104d1e8bu,z72_u32,void)()==1)) &&
        CALL(0x1034ffbfu,z72_u32,z72_u32)(0x1b04)==0 &&
        CALL(0x103c09e9u,z72_u32,z72_u32)(0x11b)!=1 &&
        !CALL(0x103bbba9u,z72_u32,void)() && !CALL(0x1022aebdu,z72_u32,void)() &&
        !CALL(0x1022bbd5u,z72_u32,void)() && !CALL(0x1022c8c7u,z72_u32,void)() &&
        (CALL(0x10229fddu,z72_u32,void)() || CALL(0x103bbb37u,z72_u32,void)()==2);
    return ready ? pixel_card_route() : 0;
}

static int pixel_wait_capture(z72_u32 start,z72_u32 delay_ms)
{
    while (pixel_tick()-start<delay_ms+12000u) {
        if (PIXEL_LOAD(pixel_cal_job) ? pixel_cal_stop_requested() : pixel_cancelled()) return 0;
        if (pixel_tick()-start>=delay_ms && pixel_capture_ready(0)) return 1;
        pixel_sleep(100);
    }
    return 0;
}

static int pixel_record_file_id(z72_u32 id)
{
    if ((id&15u)!=1) return 0;
    if (!CALL(0x105094e5u,z72_u32,z72_u32)(id)) return 0;
    z72_u32 empty=0;
    return __atomic_compare_exchange_n(&pixel_file_id,&empty,id,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED) ||
        empty==id;
}

static void pixel_finish_file(z72_u32 finished)
{
    if (finished==PIXEL_SPLIT_NEF_CLOSED || finished==PIXEL_SPLIT_JPEG_CLOSED) {
        z72_u32 closed=__atomic_or_fetch(&pixel_split_closed,finished,__ATOMIC_ACQ_REL);
        if (closed!=PIXEL_SPLIT_CLOSED) return;
        finished=PIXEL_IMAGE_CLOSED;
    }
    z72_u32 pending=0;
    __atomic_compare_exchange_n(&pixel_file_result,&pending,finished,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
}

static z72_u32 pixel_split_image(z72_u32 id)
{
    if (!id) return 0;
    if (id==PIXEL_LOAD(pixel_file_id)) return PIXEL_SPLIT_NEF_CLOSED;
    if (id==PIXEL_LOAD(pixel_split_jpeg_id)) return PIXEL_SPLIT_JPEG_CLOSED;
    return 0;
}

static z72_u32 pixel_split_file_notice(z72_u32 event,z72_u32 request,z72_u32 owner)
{
    if (event==0x041b0031u) {
        z72_u32 remaining=WORD(request+0x7c);
        if (remaining>=2) return 0;
        z72_u32 index=remaining+1,record=request+index*0xb8;
        return !WORD(owner+0x41c+4*index) && pixel_split_image(WORD(record+0x20)) &&
            (WORD(request+4) || BYTE(record+0x7c)) ? PIXEL_FILE_FAILED : 0;
    }
    z72_u32 jpeg,nef,empty=0;
    if (WORD(request+4) || pixel_split_files((const volatile z72_u32 *)(owner+0x10),&jpeg,&nef)!=PIXEL_LOAD(pixel_route) ||
        !CALL(0x105094e5u,z72_u32,z72_u32)(jpeg) || !pixel_record_file_id(nef)) return 0;
    __atomic_compare_exchange_n(&pixel_split_jpeg_id,&empty,jpeg,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    return 0;
}

static z72_u32 pixel_file_notice(z72_u32 event,z72_u32 argument)
{
    z72_u32 finished=0;
    if (PIXEL_LOAD(pixel_observe_file) && !PIXEL_LOAD(pixel_file_result) &&
        (event==0x041b0030u || event==0x041b0031u || event==0x041b0090u || event==0x041b0095u) &&
        pixel_ram_range(argument,0x364)) {
        z72_u32 owner=WORD(argument+0xc);
        z72_u32 context=pixel_ram_range(owner,0x4f8) ? WORD(owner+0x4f4) : 0;
        if (pixel_ram_range(context,0x27fb) && BYTE(context+0x27fa)==0) {
            if (PIXEL_LOAD(pixel_route)!=PIXEL_ROUTE_SINGLE)
                return pixel_split_file_notice(event,argument,owner);
            /* Peer output can finish without passing through the local
             * card worker. Its one-file group already contains the DCF ID.
             */
            if ((event==0x041b0090u || event==0x041b0095u) && !WORD(argument+4) &&
                WORD(owner+0x10)==1 && WORD(owner+0x14)==1)
                pixel_record_file_id(WORD(owner+0x18));
            if (event==0x041b0030u && !PIXEL_LOAD(pixel_file_request) &&
                !WORD(argument+4) && WORD(argument+0x7c)==1 && !WORD(argument+0x360) &&
                pixel_record_file_id(WORD(argument+0xd8))) {
                PIXEL_STORE(pixel_file_request,argument);
            }
            if (event==0x041b0031u && PIXEL_LOAD(pixel_file_request)==argument &&
                !WORD(argument+0x7c))
                finished=WORD(argument+4) || BYTE(argument+0x134) ? PIXEL_FILE_FAILED : PIXEL_FILE_DONE;
        }
    }
    return finished;
}

static z72_u32 pixel_image_notice(z72_u32 event,z72_u32 argument)
{
    if (event!=0x041f0002u || !PIXEL_LOAD(pixel_observe_file) || !pixel_ram_range(argument,20)) return 0;
    z72_u32 reported=WORD(argument);
    if (PIXEL_LOAD(pixel_route)!=PIXEL_ROUTE_SINGLE) return pixel_split_image(reported) ? reported : 0;
    z72_u32 id=PIXEL_LOAD(pixel_file_id);
    return id && reported==id ? PIXEL_IMAGE_CLOSED : 0;
}

static void pixel_finish_image(z72_u32 reported)
{
    if (!PIXEL_LOAD(pixel_observe_file)) return;
    /* Credit the physical file only after the native image-registration
     * callback returns. Recheck the ID against the exposure still in flight. */
    z72_u32 result=reported==PIXEL_IMAGE_CLOSED ? reported : pixel_split_image(reported);
    if (result) pixel_finish_file(result);
}

static z72_u32 pixel_release_done(z72_u32 event,z72_u32 argument,z72_u32 c,z72_u32 d)
{
    (void)event; (void)argument; (void)c; (void)d;
    return 0;
}

static void pixel_capture_worker(void *arg)
{
    (void)arg;
    for (;;) {
        z72_u32 expected=1;
        if (!__atomic_compare_exchange_n(&pixel_job,&expected,2,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            pixel_sleep(PIXEL_LOAD(pixel_state)==PIXEL_RUNNING ? 10 : 100);
            continue;
        }
        pixel_release_result=1;
        z72_u32 route=pixel_capture_ready(1);
        if (route && route==PIXEL_LOAD(pixel_route) && pixel_settings_match() && !z72_photo_powering_off()) {
            /* Byte 1 forces NEF on the single destination. Zero leaves the
             * native RAW+JPEG quality in force for the split-card plan. */
            const z72_u32 settings[5]={route==PIXEL_ROUTE_SINGLE ? 0x100u : 0,0,0,1,1};
            PIXEL_STORE(pixel_observe_file,1);
            pixel_release_result=CALL(0x103ba6ebu,z72_u32,const z72_u32 *,
                z72_u32 (*)(z72_u32,z72_u32,z72_u32,z72_u32))(settings,pixel_release_done);
        }
        PIXEL_STORE(pixel_job,3);
    }
}

static int pixel_take_frame(void)
{
    z72_u32 route=pixel_capture_ready(1),previous=PIXEL_LOAD(pixel_route);
    if (!route || (previous && previous!=route)) return 0;
    PIXEL_STORE(pixel_route,route);
    PIXEL_STORE(pixel_file_request,0);
    PIXEL_STORE(pixel_file_id,0);
    PIXEL_STORE(pixel_file_result,0);
    PIXEL_STORE(pixel_split_jpeg_id,0);
    PIXEL_STORE(pixel_split_closed,0);
    PIXEL_STORE(pixel_job,1);
    z72_u32 submitted=pixel_tick();
    do {
        z72_u32 job=PIXEL_LOAD(pixel_job),file=PIXEL_LOAD(pixel_file_result);
        if (job==3 && z72_photo_capture_idle() && (file || pixel_release_result)) break;
        if (PIXEL_LOAD(pixel_cal_job) && z72_photo_powering_off()) break;
        /* F040 shares the VR dispatcher with the native exposure. */
        pixel_sleep(50);
    } while (pixel_tick()-submitted<15000u);

    PIXEL_STORE(pixel_observe_file,0);
    z72_u32 queued=1;
    __atomic_compare_exchange_n(&pixel_job,&queued,0,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
    z72_u32 file=PIXEL_LOAD(pixel_file_result);
    return PIXEL_LOAD(pixel_job)==3 && !pixel_release_result && z72_photo_capture_idle() &&
        (file==PIXEL_FILE_DONE || file==PIXEL_IMAGE_CLOSED);
}

static int pixel_raw_vr_idle(void)
{
    return z72_photo_capture_idle() && !WORD(VR_CAPTURE_PENDING) && bus_idle();
}

static int pixel_wait_between_frames(struct d2_settings *saved,int calibrating,z72_u32 *status)
{
    for (z72_u32 i=0;i<30;++i) {
        if (calibrating ? pixel_cal_stop_requested() : pixel_cancelled()) return 0;
        if (pixel_capture_ready(1) && pixel_raw_vr_idle()) {
            struct vr_sample sample;
            read_sample(&sample);
            if (sample.status==0x102u) {
                if (status) *status=sample.status;
                return 0;
            }
            if (!sample.status && near_center(&sample) && settled(&sample) && wait_bus(100) &&
                (sample.telemetry[VR_REPORT]==VR_NORMAL ||
                 sample.telemetry[VR_REPORT]==VR_HOLD) && snapshot_d2(saved)) return 1;
        }
        pixel_sleep(100);
    }
    return 0;
}

static int pixel_capture_grid(struct d2_settings *saved,unsigned count,z72_u32 *ids,struct pixel_cal_round *round,
                              const struct pixel_cal_target *points)
{
    static unsigned char payload[]={0,0,0,0,0,16,16,0,0,2};
    static const struct vr_request command={.opcode=0xf1f1,.payload=payload};
    struct vr_sample center;
    z72_u32 gap_ms=pixel_gap*1000u,frame_started=0;
    z72_u32 steps=pixel_half_steps();
    unsigned shots=round ? round->shots : count,i=0;
    int position_issued=0;
    unsigned stage=0;
    z72_u32 result=0;
    for (;i<count;++i) {
        stage=PIXEL_CAL_WAIT_FRAME;
        result=0;
        while (i && pixel_tick()-frame_started<gap_ms && !pixel_cancelled()) pixel_sleep(50);
        /* Calibration may wait while the display returns to photo live view. */
        if (round && i ? pixel_cal_stop_requested() : pixel_cancelled()) break;
        if (i && !pixel_wait_between_frames(saved,round!=0,&result)) break;
        unsigned grid=pixel_cal_grid(i,shots);
        int x,y;
        if (points) {
            x=points[grid].x;
            y=points[grid].y;
        } else pixel_target(grid,steps,&x,&y);
        /* The flags byte precedes signed little-endian X and Y. */
        payload[1]=(unsigned char)x;
        payload[2]=(unsigned short)x>>8;
        payload[3]=(unsigned char)y;
        payload[4]=(unsigned short)y>>8;
        int in_place=0;
        for (unsigned tries=round ? 1 : PIXEL_POSITION_TRIES;;) {
            stage=PIXEL_CAL_SEND_D7;
            result=send_position(&command,saved);
            /* Both guards fail before the command reaches the dispatcher. */
            if ((result==0x100u || result==0x104u) &&
                pixel_wait_between_frames(saved,round!=0,0)) result=send_position(&command,saved);
            if (may_have_applied(result)) {
                position_issued=1;
                if (round) round->commanded|=1ull<<i;
            }
            if (result) break;
            stage=PIXEL_CAL_WAIT_D7;
            in_place=wait_position(i ? &center : 0,-4*(int)x,-4*(int)y,i ? 0 : &center);
            /* The target is absolute, so sending it again cannot add up. Wait for an idle
             * bus and a settled sensor first. A read still pending ends the series. */
            if (in_place || !--tries || !pixel_wait_between_frames(saved,0,&result)) break;
        }
        if (!in_place) break;
        frame_started=pixel_tick();
        stage=PIXEL_CAL_RELEASE;
        if (!pixel_take_frame()) break;
        stage=PIXEL_CAL_FILE_ID;
        z72_u32 id=PIXEL_LOAD(pixel_file_id);
        for (unsigned j=0;j<i;++j) if (ids[j]==id) id=0;
        if (!id) break;
        ids[i]=id;
        if (round) round->times[i]=frame_started;
    }
    if (!round && i<count && !pixel_cancelled())
        pixel_series_failed(stage==PIXEL_CAL_WAIT_FRAME ? PIXEL_SERIES_CAMERA_TEXT :
                            stage<=PIXEL_CAL_WAIT_D7 ? PIXEL_SERIES_SENSOR_TEXT : PIXEL_SERIES_FILE_TEXT,i+1,count);
    if (round && i<count) {
        round->failed_shot=i+1;
        round->capture_stage=stage;
        round->capture_status=result;
    }
    if (round && position_issued) round->vr_restore=PIXEL_CAL_VR_RESTORE_PENDING;
    if (z72_photo_powering_off() || !position_issued || !z72_photo_capture_idle() ||
        PIXEL_LOAD(pixel_job)==2) return 0;

    z72_u32 idle_wait=pixel_tick();
    while (!pixel_raw_vr_idle()) {
        if (z72_photo_powering_off() || !z72_photo_capture_idle() || pixel_tick()-idle_wait>=1500u) return 0;
        pixel_sleep(50);
    }
    /* Native release can replace the D2 parameters on the last shot. */
    if (wait_bus(250)) snapshot_d2(saved);
    if (z72_photo_powering_off()) return 0;
    /* After a failed calibration frame, release control to native VR directly. */
    int returned=(!round || i==count) && !send_position(&center_request,saved) && wait_position(0,0,0,0);
    if (z72_photo_powering_off()) return 0;
    int restored=restore_d2(saved);
    if (round) round->vr_restore=restored ? PIXEL_CAL_VR_RESTORED : PIXEL_CAL_VR_RESTORE_FAILED;
    return restored && returned && i==count;
}

static int pixel_capture_series(struct d2_settings *saved)
{
    z72_u32 ids[PIXEL_MAX_SHOTS],count=pixel_count;
    unsigned columns=count==PIXEL_COLUMN_ORDER_SHOTS;
    struct pixel_cal_target points[PIXEL_MAX_SHOTS];
    int calibrated=pixel_cal_load(count,points);
    ids[count-1]=0;
    int complete=pixel_capture_grid(saved,count,ids,0,calibrated ? points : 0);
    pixel_settings_restore_vr();
    if (complete) {
        z72_u32 group=(ids[0]&0x3fffffe0u)|2u;
        for (unsigned i=0;complete && i<count;++i)
            complete=!pixel_nef_tag(ids[i],group,pixel_grid_index(i,columns)+1u,count);
    }
    /* Every picture is on the card, but the merge list needs the group tags. */
    if (!complete && ids[count-1]) pixel_series_failed(PIXEL_SERIES_GROUP_TEXT,count,count);
    return complete;
}

static int pixel_cal_capture_round(struct d2_settings *saved,struct pixel_cal_round *round,
                                   const struct pixel_cal_target *points,unsigned shots)
{
    CALL(0x10360facu,void *,void *,const void *,z72_u32)(round->targets,points,shots*sizeof(*points));
    round->shots=shots;
    int complete=pixel_capture_grid(saved,shots+1,round->ids,round,round->targets);
    /* Restore while native capture is still idle. RAW registration only
     * needs the files this round already wrote. */
    pixel_settings_restore();
    round->restore_pending=PIXEL_LOAD(pixel_settings_restore_mask);
    return complete;
}

static unsigned pixel_cal_run(struct d2_settings *saved,struct pixel_cal_target *points,unsigned shots)
{
    _Static_assert(PIXEL_CAL_ROUNDS==4,"Localized HUD round count");
    if (!pixel_cal_load(shots,points)) {
        z72_u32 steps=pixel_half_steps();
        for (unsigned i=0;i<shots;++i) {
            int x,y;
            pixel_target(i,steps,&x,&y);
            points[i]=(struct pixel_cal_target){(signed char)x,(signed char)y};
        }
    }
    unsigned empty_rounds=0;
    for (unsigned r=0;;++r) {
        struct pixel_cal_round *round=&pixel_cal_rounds[r];
        if (r) {
            PIXEL_STORE(pixel_cal_hud_text,PIXEL_HUD_PREPARE);
            if (!pixel_wait_capture(pixel_tick(),0) || !pixel_settings_prepare() ||
                !wait_baseline(saved) || !pixel_capture_ready(1)) return PIXEL_CAL_CAPTURE_FAILED;
        }
        PIXEL_STORE(pixel_cal_hud_text,PIXEL_HUD_CAPTURE+2*r);
        if (!pixel_cal_capture_round(saved,round,points,shots)) return PIXEL_CAL_CAPTURE_FAILED;
        PIXEL_STORE(pixel_cal_hud_text,PIXEL_HUD_ANALYZE+2*r);
        int complete=pixel_cal_measure(round);
        if (pixel_cal_user_stopped()) return PIXEL_CAL_CANCELLED;
        if (!(round->raw_valid&1u)) return PIXEL_CAL_FIT_FAILED;
        /* Even a passing first round needs a second set of RAW measurements. */
        if (r && complete && pixel_cal_verify(round)) return PIXEL_CAL_SAVED;
        if (r+1==PIXEL_CAL_ROUNDS) return complete ? PIXEL_CAL_VERIFY_FAILED : PIXEL_CAL_FIT_FAILED;

        int usable=round->drift_valid && (round->raw_valid&((1ull<<shots)-2u));
        empty_rounds=usable ? 0 : empty_rounds+1;
        if (empty_rounds==2) return PIXEL_CAL_FIT_FAILED;
        pixel_cal_adjust_targets(round,points);
    }
}

static int pixel_capture_with_review_deferred(struct d2_settings *saved,struct pixel_cal_target *points,
                                              unsigned calibrate)
{
    /* The capture controller latches 0308 before the first GUI notification.
     * Mask only its live property value. Do not call the settings writer or
     * take over the controller's review state after it has already changed. */
    z72_u32 configured=CALL(0x10100491u,z72_u32,z72_u32)(PIXEL_REVIEW_PROPERTY);
    int review=configured && CALL(0x10632663u,z72_u32,void)();
    z72_u32 original=configured;
    if (configured>2 || !__atomic_compare_exchange_n(&WORD(PIXEL_REVIEW_CACHE),&original,0,0,
                                                       __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        pixel_series_failed(PIXEL_SERIES_START_TEXT,0,0);
        return 0;
    }

    unsigned cal_status=PIXEL_CAL_NONE;
    if (calibrate) cal_status=pixel_cal_run(saved,points,calibrate);
    int complete=calibrate ? cal_status==PIXEL_CAL_SAVED : pixel_capture_series(saved);
    if (calibrate && !complete) PIXEL_STORE(pixel_cal_status[pixel_cal_index(calibrate)],cal_status);
    z72_u32 suspended=0;
    if (configured && !__atomic_compare_exchange_n(&WORD(PIXEL_REVIEW_CACHE),&suspended,configured,0,
                                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) review=0;
    /* Normally the source is silent during the group. Reuse the native
     * GUI event at completion, unless a stock review RPC was already held. */
    z72_u32 empty=0;
    if (complete && review && !calibrate)
        __atomic_compare_exchange_n(&pixel_review_request,&empty,PIXEL_REVIEW_EVENT,
                                    0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    return complete;
}

static void pixel_worker(void *arg)
{
    (void)arg;
    z72_u32 last_restore=0;
    for (;;) {
        while (PIXEL_LOAD(pixel_state)!=PIXEL_RUNNING) {
            if (PIXEL_LOAD(pixel_settings_restore_mask) && pixel_tick()-last_restore>=1000u) {
                pixel_settings_restore();
                last_restore=pixel_tick();
            }
            pixel_sleep(100);
        }
        struct d2_settings saved;
        struct pixel_cal_target points[PIXEL_MAX_SHOTS];
        PIXEL_STORE(pixel_route,0);
        unsigned calibrate=PIXEL_LOAD(pixel_cal_job);
        if (calibrate) {
            pixel_cal_stop_reason=PIXEL_CAL_STOP_NONE;
            pixel_cal_refreshed=pixel_tick()-PIXEL_DISPLAY_REFRESH_MS;
            CALL(0x10361035u,void,void *,z72_u32)(pixel_cal_rounds,sizeof(pixel_cal_rounds));
        }
        pixel_series_failure=0;
        int ready=pixel_wait_capture(pixel_pressed_at,pixel_delay*1000u) && pixel_settings_prepare() &&
            wait_baseline(&saved) && pixel_capture_ready(1);
        if (!ready && !pixel_cancelled()) pixel_series_failed(PIXEL_SERIES_START_TEXT,0,0);
        int complete=ready && pixel_capture_with_review_deferred(&saved,points,calibrate);
        int restored=pixel_settings_restore();
        if (calibrate) {
            unsigned mode=pixel_cal_index(calibrate);
            unsigned result=PIXEL_LOAD(pixel_cal_status[mode]);
            if (pixel_cal_rounds[0].shots) PIXEL_STORE(pixel_cal_hud_text,PIXEL_HUD_WRITE);
            if (pixel_cal_user_stopped()) result=PIXEL_CAL_CANCELLED;
            else if (complete) {
                if (!restored) result=PIXEL_CAL_RESTORE_FAILED;
                else result=pixel_cal_save(calibrate,points) ? PIXEL_CAL_SAVED : PIXEL_CAL_CARD_FAILED;
            }
            else if (result==PIXEL_CAL_RUNNING) result=PIXEL_CAL_CAPTURE_FAILED;
            if (pixel_cal_rounds[0].shots && !z72_photo_powering_off() &&
                !pixel_cal_export(result,pixel_delay,PIXEL_LOAD(pixel_settings_restore_mask)))
                result=result==PIXEL_CAL_SAVED ? PIXEL_CAL_SAVED_LOG_FAILED : PIXEL_CAL_LOG_FAILED;
            PIXEL_STORE(pixel_cal_status[mode],result);
            pixel_cal_hud_finish(result);
            PIXEL_STORE(pixel_cal_job,0);
            PIXEL_STORE(pixel_state,PIXEL_IDLE);
            continue;
        }
        if (!restored) {
            complete=0;
            pixel_series_failed(PIXEL_CAL_RESTORE_TEXT,0,0);
        }
        pixel_series_hud_finish();
        pixel_finish_single();
        PIXEL_STORE(pixel_state,complete ? PIXEL_REVIEW_READY : PIXEL_IDLE);
    }
}

static int pixel_ready(void)
{
    return pixel_vr_queue_ready() &&
        WORD(PIXEL_REVIEW_DESCRIPTOR)==7 && WORD(PIXEL_REVIEW_DESCRIPTOR+4)==4 &&
        WORD(PIXEL_REVIEW_DESCRIPTOR+8)==PIXEL_REVIEW_CACHE &&
        WORD(0x10393a2cu)==0x460cb570u && WORD(0x103aa70cu)==0x43f8e92du &&
        WORD(0x103939a0u)==0x4614b5f8u && (unsigned short)HALF(0x103b7cfau)==0xe92du &&
        (unsigned short)HALF(0x103ba6eau)==0xe92du && WORD(0x103ba6ecu)==0x24004ff3u;
}

int pixel_start_tasks(void)
{
    static int attempted;
    static _Alignas(4) unsigned char descriptors[2][28];
    static z72_u32 controls[2][8];
    if (pixel_running() || z72_photo_capture_owned(&z72_pixel_shift) || !z72_shutter_input_active() ||
        !z72_photo_capture_hooks_active()) return 0;
    if (!attempted) {
        attempted=1;
        const unsigned char *original=z72_native_task_template();
        if (!original) return 0;
        PIXEL_STORE(pixel_tasks_started,z72_native_task_start(original,descriptors[0],controls[0],pixel_worker,1) &&
            z72_native_task_start(original,descriptors[1],controls[1],pixel_capture_worker,1));
    }
    return PIXEL_LOAD(pixel_tasks_started);
}

void pixel_calibration_cancel(void)
{
    unsigned armed=__atomic_exchange_n(&pixel_cal_armed,0,__ATOMIC_ACQ_REL);
    if (armed) PIXEL_STORE(pixel_cal_status[pixel_cal_index(armed)],PIXEL_CAL_NONE);
}

int pixel_calibration_select(int start)
{
    unsigned index=pixel_setting(PIXEL_COUNT),shots=4u<<index;
    if (pixel_running()) return 0;
    if (start) {
        if (!pixel_start_tasks()) return 0;
        PIXEL_STORE(pixel_cal_status[index],PIXEL_CAL_ARMED);
        PIXEL_STORE(pixel_cal_armed,shots);
        return 1;
    }
    if (!pixel_cal_save(shots,0)) return 0;
    pixel_calibration_cancel();
    PIXEL_STORE(pixel_cal_status[index],PIXEL_CAL_MANUAL);
    return 1;
}

unsigned pixel_calibration_status(void)
{
    unsigned index=pixel_setting(PIXEL_COUNT),status=PIXEL_LOAD(pixel_cal_status[index]);
    return !status && pixel_cal_load(4u<<index,0) ? PIXEL_CAL_SAVED : status;
}

static int pixel_owns_photo(void)
{
    return pixel_setting(PIXEL_MODE)!=PIXEL_OFF || PIXEL_LOAD(pixel_cal_armed) ||
        PIXEL_LOAD(pixel_state)!=PIXEL_IDLE || PIXEL_LOAD(pixel_full_owned) ||
        PIXEL_LOAD(pixel_settings_restore_mask) || PIXEL_LOAD(pixel_job)==2;
}

static int pixel_defer_review(z72_u32 event,z72_u32 value)
{
    (void)value;
    z72_u32 state=PIXEL_LOAD(pixel_state);
    if (event!=6 || (state!=PIXEL_RUNNING && state!=PIXEL_STARTING && state!=PIXEL_REVIEW_READY)) return 0;
    z72_u32 empty=0;
    __atomic_compare_exchange_n(&pixel_review_request,&empty,PIXEL_REVIEW_EVENT,
                                0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    return 1;
}

static int pixel_review_update(void)
{
    pixel_refresh_menu();
    z72_u32 state=PIXEL_LOAD(pixel_state);
    if (state!=PIXEL_STARTING && state!=PIXEL_RUNNING && state!=PIXEL_REVIEW_READY) return 0;
    if (z72_photo_review_pending()) {
        z72_u32 value=0;
        if (z72_photo_review_read(&value)) {
            if (!PIXEL_LOAD(pixel_cal_job)) PIXEL_STORE(pixel_review_request,PIXEL_REVIEW_RPC+value);
            z72_photo_review_ack();
        }
    }
    if (state!=PIXEL_REVIEW_READY) return 0;
    if (!PIXEL_LOAD(pixel_review_request) || !pixel_photo_view()) {
        __atomic_compare_exchange_n(&pixel_state,&state,PIXEL_IDLE,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
        return 0;
    }
    if (!z72_photo_capture_idle() || PIXEL_LOAD(pixel_full_owned) ||
        CALL(0x1022cfa7u,z72_u32,z72_u32)(0x58) || CALL(0x1022cfa7u,z72_u32,z72_u32)(0x59) ||
        !z72_photo_review_allowed()) return 0;
    if (!__atomic_compare_exchange_n(&pixel_state,&state,PIXEL_REVIEW_SHOWING,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;

    z72_u32 request=__atomic_exchange_n(&pixel_review_request,0,__ATOMIC_ACQ_REL);
    if (request==PIXEL_REVIEW_EVENT) z72_photo_review_replay();
    else if (request>=PIXEL_REVIEW_RPC) z72_photo_review_show(request-PIXEL_REVIEW_RPC);
    PIXEL_STORE(pixel_state,PIXEL_IDLE);
    return request!=0;
}

static z72_u32 hud_output;

static void pixel_before_live(void)
{
    hud_output=WORD(Z72_ACTIVE_OUTPUT_BITS)&7u;
}

static void pixel_after_live(void)
{
    pixel_cal_hud_update(hud_output);
}

static void pixel_install(void)
{
    z72_shutter_input_install();
}

static const struct z72_photo_capture_events pixel_events={
    .notices={
        [Z72_PHOTO_FILE_NOTICE]={pixel_file_notice,pixel_finish_file},
        [Z72_PHOTO_IMAGE_NOTICE]={pixel_image_notice,pixel_finish_image}
    },
    .defer_review=pixel_defer_review
};

static z72_u32 status_icon_id;

static void bind_status_icon(z72_u32 first_label,z72_u32 first_icon)
{
    (void)first_label;
    status_icon_id=first_icon;
}

static z72_u32 status_icon(void)
{
    if (!PIXEL_LOAD(pixel_tasks_started) || pixel_setting(PIXEL_MODE)==PIXEL_OFF) return 0;
    return status_icon_id+pixel_setting(PIXEL_COUNT);
}

static const struct z72_icon_resource status_images[]={
    {0,sizeof(status_pixel_4),{0,0},status_pixel_4},
    {0,sizeof(status_pixel_8),{0,0},status_pixel_8},
    {0,sizeof(status_pixel_16),{0,0},status_pixel_16},
    {0,sizeof(status_pixel_32),{0,0},status_pixel_32},
};
static const struct z72_menu_resources status_resources={
    .icons=sizeof(status_images)/sizeof(*status_images),.images=status_images,.bind=bind_status_icon,
    .dynamic=&pixel_series_label
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_pixel_shift={
    .prepare_hooks=pixel_ready,.install_hooks=pixel_install,.settings_profiles=pixel_settings_profiles,
    .setup=&pixel_shift_menu,.consume_shutter=pixel_shutter_event,.owns_photo_capture=pixel_owns_photo,
    .show_capture_review=pixel_review_update,.photo_events=&pixel_events,
    .update_live=pixel_before_live,.after_live=pixel_after_live,
    .resources=&status_resources,.photo_status_icon=status_icon
};
