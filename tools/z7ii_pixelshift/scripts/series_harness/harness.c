/* SPDX-License-Identifier: MIT */
/* Host harness for a pixel shift series (extensions/plugins/pixel_shift/capture.c). Not camera
 * code. run.sh redirects the firmware registers to harness_memory and the calls to
 * harness_call. Time only advances in pixel_sleep. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned harness_u32;
void *harness_memory(harness_u32 address);
void *harness_call(harness_u32 address);

#include "ps/capture.c"
#include "labels.h"

/* ------------------------------------------------------------- memory and time */
static unsigned char *ram;   /* 0xb1800000..0xb5f00000 */
enum { RAM_BYTES=0x04700000 };
void *harness_memory(harness_u32 address)
{
    if (address<0xb1800000u || address>=0xb1800000u+RAM_BYTES) {
        printf("FAIL: access outside RAM %#x\n",address);
        abort();
    }
    return ram+(address-0xb1800000u);
}

static harness_u32 now;
static jmp_buf idle;

/* -------------------------------------------------------------------- scenario */
enum { NEVER=99 };
static struct scenario {
    unsigned drop_shot,drops;       /* the sensor loses the first `drops` commands of this shot */
    unsigned fail_release_shot;     /* the native release returns an error */
    unsigned cancel_shot,power_shot;/* mode Off / power off while this shot is taken */
    unsigned pending_shot;          /* the position command of this shot is never answered */
    unsigned refuse_shot;           /* the queue refuses the first command of this shot */
    unsigned wrong_shot;            /* the sensor stays away from the centre after this shot */
    unsigned stuck_shot;            /* the sensor stops half way to this position */
    unsigned cancel_send_shot;      /* mode Off while this position is sent */
    unsigned tag_failure;           /* pixel_nef_tag fails on this picture */
    int busy,restore_failure,review_failure,return_lost;
} plan;
static unsigned shots,sends,sends_at[64],reads,tags,mode,count_setting,center_sends;
static int refused;
static harness_u32 properties[0x2000];
static int target[3],position[3];
static unsigned char report;

static unsigned current_shot(void) { return shots+1; }

static int pixel_vr_submit(const struct vr_request *message)
{
    if (z72_photo_powering_off() || !bus_idle()) return 0;
    if (message->opcode!=0xf040u && message!=&center_request && current_shot()==plan.refuse_shot && !refused++)
        return 0;
    reply=0x102u;
    if (message->opcode==0xf040u) {
        ++reads;
        unsigned char *out=message->output;
        for (int axis=0;axis<3;++axis) {
            out[2*axis]=(unsigned char)target[axis]; out[2*axis+1]=(unsigned char)(target[axis]>>8);
            out[VR_POSITION+2*axis]=(unsigned char)position[axis];
            out[VR_POSITION+2*axis+1]=(unsigned char)(position[axis]>>8);
        }
        out[VR_REPORT]=report;
        reply=0;
        return 1;
    }
    const unsigned char *p=message->payload;
    int x=(short)(p[1]|p[2]<<8),y=(short)(p[3]|p[4]<<8);
    ++sends;
    if (message==&center_request) {
        ++center_sends;
        if (plan.return_lost) { reply=0; return 1; }
    } else {
        unsigned shot=current_shot();
        ++sends_at[shot];
        if (shot==plan.cancel_send_shot) mode=PIXEL_OFF;
        if (shot==plan.pending_shot) { WORD(BODY_VR_PENDING)=1; return 1; }
        if (shot==plan.drop_shot && sends_at[shot]<=plan.drops) {
            /* Accepted by the bus, but the sensor goes back to native control at the centre. */
            for (int axis=0;axis<3;++axis) target[axis]=position[axis]=0;
            report=VR_NORMAL;
            reply=0;
            return 1;
        }
    }
    target[0]=position[0]=-4*x;
    target[1]=target[2]=position[1]=position[2]=-4*y;
    if (message!=&center_request && current_shot()==plan.stuck_shot) position[0]+=60;
    report=VR_HOLD;
    reply=0;
    return 1;
}

static void take_picture(void)
{
    unsigned shot=current_shot();
    pixel_job=2;
    if (shot==plan.fail_release_shot) pixel_release_result=1;
    else {
        pixel_release_result=0;
        pixel_file_id=0x20000001u+(shot<<5);
        pixel_file_result=PIXEL_FILE_DONE;
        ++shots;
    }
    pixel_job=3;
    if (shot==plan.cancel_shot) mode=PIXEL_OFF;
    if (shot==plan.power_shot) BYTE(0xb2098509u)=1;
    if (shot==plan.wrong_shot) position[0]=400;
}

static void fw_sleep(harness_u32 ms)
{
    now+=ms;
    if (pixel_state!=PIXEL_RUNNING && !pixel_cal_job) longjmp(idle,1);
    if (pixel_job==1) take_picture();
}
static harness_u32 fw_tick(void) { return now; }
static harness_u32 fw_zero(void) { return 0; }
static harness_u32 fw_one(void) { return 1; }
static void fw_clear(void *p,harness_u32 n) { memset(p,0,n); }
static void *fw_copy(void *d,const void *s,harness_u32 n) { return memcpy(d,s,n); }
static harness_u32 fw_property(harness_u32 id)
{
    if (id==PIXEL_REVIEW_PROPERTY && plan.review_failure) return 1; /* the cached value stays 0 */
    return properties[id&0x1fffu];
}
static harness_u32 fw_set_property(harness_u32 id,harness_u32 value)
{
    if (plan.restore_failure && sends>1) return 1;
    properties[id&0x1fffu]=value;
    return 0;
}
static harness_u32 fw_capture_ready(void) { return !plan.busy; }
static harness_u32 fw_native_vr(const unsigned char *selection,harness_u32 flags,void *none)
{
    for (int axis=0;axis<3;++axis) target[axis]=position[axis]=0;
    report=VR_NORMAL;
    return 1;
}

/* ------------------------------------------------------------------ live view */
enum { POOL=0xb3000000u, SLOTS=0xb3000100u, OBJECT=0xb3010000u, BLOCK_FIRST=5000, TEXT_BASE=3000 };
static unsigned language,draws;
static unsigned short storage[PIXEL_SERIES_TEXT_UNITS],dynamic[PIXEL_SERIES_TEXT_UNITS+1];
static harness_u32 fw_create(harness_u32 pool,harness_u32 zero,harness_u32 slot)
{
    WORD(SLOTS+4*slot)=OBJECT;
    return OBJECT;
}
static harness_u32 fw_set_text(harness_u32 object,harness_u32 text,harness_u32 kind)
{
    WORD(object+8)=text;
    WORD(object+0x44)=1;
    return 1;
}
static harness_u32 fw_show(harness_u32 object,harness_u32 visible)
{
    if (WORD(object+0x28)!=visible) WORD(object+0x44)=1;
    WORD(object+0x28)=visible;
    return 1;
}
static void fw_draw(void) { WORD(OBJECT+0x44)=0; ++draws; }

void z72_menu_text_begin(struct z72_menu_text_edit *edit,struct z72_menu_dynamic_text *block)
{
    *edit=(struct z72_menu_text_edit){.block=block,.language=language};
}
z72_u32 z72_menu_text_put(struct z72_menu_text_edit *edit,const unsigned short *label)
{
    unsigned n=0;
    while (n<edit->block->units && label[n]) { dynamic[n]=label[n]; ++n; }
    dynamic[n]=0;
    return edit->block->first;
}
void z72_menu_text_end(struct z72_menu_text_edit *edit) { (void)edit; }
z72_u32 pixel_text_id(unsigned text) { return TEXT_BASE+text; }

void *harness_call(harness_u32 address)
{
    switch (address) {
    case 0x1062e59du: return (void *)fw_tick;
    case 0x103dc539u: return (void *)fw_sleep;
    case 0x10361035u: return (void *)fw_clear;
    case 0x10360facu: return (void *)fw_copy;
    case 0x10100491u: return (void *)fw_property;
    case 0x106342dfu: return (void *)fw_set_property;
    case 0x103939a1u: return (void *)fw_native_vr;
    case 0x10229fddu: return (void *)fw_capture_ready;
    case 0x10634623u: return (void *)fw_create;
    case 0x106361c9u: return (void *)fw_set_text;
    case 0x106361b7u: return (void *)fw_show;
    case 0x105218bbu: return (void *)fw_draw;
    case 0x1063c7d5u: case 0x104d1e8bu: case 0x10496b8bu: case 0x1052336bu: case 0x1052273fu:
        return (void *)fw_one;
    case 0x105094e5u: return (void *)fw_one;
    case 0x1022cfa7u: case 0x1034ffbfu: case 0x103c09e9u: case 0x103bbba9u: case 0x1022aebdu:
    case 0x1022bbd5u: case 0x1022c8c7u: case 0x103bbb37u: case 0x101011f5u: case 0x10632663u:
    case 0x103b7cfbu: case 0x106533d5u: case 0x103db2c1u: case 0x106355a1u: case 0x1065101bu:
    case 0x1065109bu: case 0x10635cebu:
        return (void *)fw_zero;
    }
    printf("FAIL: unstubbed firmware call %#x\n",address);
    abort();
}

/* ------------------------------------------------------- the rest of the module */
z72_u32 pixel_setting(z72_u32 field)
{
    return field==PIXEL_MODE ? mode : field==PIXEL_COUNT ? count_setting : field==PIXEL_X || field==PIXEL_Y ? 3 : 0;
}
void pixel_finish_single(void) { if (mode==PIXEL_ONE) mode=PIXEL_OFF; }
void pixel_publish_settings(z72_u32 settings,z72_u32 value) {}
void pixel_refresh_menu(void) {}
const struct extension_settings_profile pixel_settings_profiles[1];
const struct z72_feature_setup pixel_shift_menu;
unsigned pixel_nef_tag(z72_u32 id,z72_u32 group,unsigned frame,unsigned count)
{
    return ++tags==plan.tag_failure ? PIXEL_FILE_ERROR : 0;
}
unsigned pixel_nef_inspect(z72_u32 id,struct pixel_nef_source *source) { return PIXEL_FILE_ERROR; }
int pixel_nef_open(struct pixel_nef_source *source) { return 0; }
int pixel_nef_read(struct pixel_nef_source *source,unsigned row,unsigned rows,unsigned char *input,
                   unsigned short *pixels) { return 0; }
int pixel_nef_close(struct pixel_nef_source *source) { return 0; }
z72_u32 extension_settings_load_record(struct extension_settings_file *settings,z72_u32 *words,
                                       z72_u32 capacity,extension_record_valid valid) { return 0; }
int extension_settings_save_record(const struct extension_settings_file *settings,const z72_u32 *words,
                                   z72_u32 count,extension_record_valid valid) { return 1; }
char extension_settings_module_drive(void) { return 0; }
char *extension_settings_path(char *path,const char *name,const char *suffix) { return path; }
int extension_settings_directory_ready(char drive) { return 0; }
int z72_photo_capture_owned(const struct z72_feature *except) { return 0; }
int z72_photo_capture_hooks_active(void) { return 1; }
int z72_photo_review_pending(void) { return 0; }
int z72_photo_review_allowed(void) { return 1; }
int z72_photo_review_read(z72_u32 *value) { return 0; }
void z72_photo_review_ack(void) {}
void z72_photo_review_replay(void) {}
void z72_photo_review_show(z72_u32 value) {}
int z72_shutter_input_active(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }

/* ---------------------------------------------------------------------- checks */
static unsigned failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL line %d: %s\n",__LINE__,#c); ++failures; } } while (0)

static void reset(unsigned setting)
{
    memset(ram,0,RAM_BYTES);
    memset(properties,0,sizeof(properties));
    memset(sends_at,0,sizeof(sends_at));
    memset(target,0,sizeof(target));
    memset(position,0,sizeof(position));
    plan=(struct scenario){NEVER,0,NEVER,NEVER,NEVER,NEVER,NEVER,NEVER,NEVER,NEVER,0};
    count_setting=setting;
    mode=PIXEL_ONE;
    shots=sends=reads=tags=center_sends=draws=0;
    refused=0;
    report=VR_NORMAL;
    reply=0;
    pixel_full_owned=pixel_job=pixel_cal_job=pixel_cal_armed=pixel_settings_restore_mask=0;
    pixel_state=PIXEL_IDLE;
    pixel_tasks_started=1;
    pixel_cal_hud_text=pixel_cal_hud_object=pixel_series_failure=0;
    pixel_series_label.first=BLOCK_FIRST;
    pixel_series_label.storage=storage;
    language=1;
    memset(dynamic,0,sizeof(dynamic));
    BYTE(0xb23f6a80u)=2;                       /* capture idle */
    BYTE(BODY_VR_STATE)=1;
    WORD(VR_D2_CACHE)=1;
    BYTE(VR_D2_CACHE+4)=BYTE(VR_D2_SETTINGS)=1;
    BYTE(VR_D2_CACHE+5)=BYTE(VR_D2_SETTINGS+1)=2;
    WORD(0xb181d3a4u)=1;                       /* monitor, photo scene */
    WORD(0xb202f728u)=0xb1821b1cu;
    WORD(PIXEL_CAL_HUD_POOL)=POOL;
    HALF(POOL+4)=2000;
    WORD(POOL+8)=SLOTS;
}

static void series(void)
{
    CHECK(pixel_shutter_event(0x1022aa5du)==1);
    CHECK(pixel_state==PIXEL_RUNNING);
    if (!setjmp(idle)) pixel_worker(0);
}

/* The text on the live view after one GUI pass, "" when hidden. */
static const char *screen(void)
{
    static char text[200];
    pixel_before_live();
    pixel_after_live();
    text[0]=0;
    if (WORD(SLOTS+4*PIXEL_CAL_HUD_SLOT)!=OBJECT || !WORD(OBJECT+0x28)) return text;
    unsigned id=WORD(OBJECT+8);
    const unsigned short *from=id==BLOCK_FIRST ? dynamic : id>=TEXT_BASE && id<TEXT_BASE+PIXEL_LABEL_COUNT ?
        label(language==8 ? 1 : language==9 ? 2 : 0,id-TEXT_BASE) : u"?";
    char *out=text;
    for (;*from;++from) {
        unsigned c=*from;
        if (c<0x80) *out++=(char)c;
        else {
            if (c<0x800) *out++=(char)(0xc0|c>>6);
            else { *out++=(char)(0xe0|c>>12); *out++=(char)(0x80|(c>>6&63)); }
            *out++=(char)(0x80|(c&63));
        }
    }
    *out=0;
    return text;
}
#define SCREEN(expected) do { const char *s_=screen(); if (strcmp(s_,expected)) { \
    printf("  FAIL line %d: screen \"%s\", expected \"%s\"\n",__LINE__,s_,expected); ++failures; } } while (0)

static void begin(const char *name) { printf("%s\n",name); }
static void check_restored(void)
{
    CHECK(report==VR_NORMAL && !position[0] && !position[1]);
    CHECK(!pixel_settings_restore_mask);
    CHECK(pixel_state==PIXEL_IDLE);
}

int main(void)
{
    ram=malloc(RAM_BYTES);
    for (unsigned setting=0;setting<4;++setting) {
        unsigned n=4u<<setting;
        begin("complete series");
        reset(setting); series();
        CHECK(shots==n && tags==n && sends==n+1 && center_sends==1);
        CHECK(pixel_state==PIXEL_REVIEW_READY && report==VR_NORMAL && !pixel_settings_restore_mask);
        SCREEN("");

        begin("a position lost once or twice is sent again");
        for (unsigned drops=1;drops<=2;++drops)
            for (unsigned shot=1;shot<=n;++shot) {
                reset(setting); plan.drop_shot=shot; plan.drops=drops; series();
                /* The centre is where a lost command leaves the sensor, so for a target of
                 * 0,0 the command is still reported lost: the sensor is not held there. */
                CHECK(shots==n && tags==n && sends_at[shot]==drops+1 && sends==n+1+drops);
                CHECK(pixel_state==PIXEL_REVIEW_READY);
                SCREEN("");
            }
    }

    begin("a position lost three times ends the series");
    reset(2); plan.drop_shot=7; plan.drops=NEVER; series();
    CHECK(shots==6 && sends_at[7]==3 && !sends_at[8] && !tags);
    check_restored();
    SCREEN("Shot 7/16: sensor error");

    begin("the next message replaces one that is still on screen");
    unsigned before=draws;
    mode=PIXEL_ONE; shots=0; memset(sends_at,0,sizeof(sends_at)); plan.drop_shot=12;
    pixel_full_owned=0; series();
    SCREEN("Shot 12/16: sensor error");
    CHECK(draws>before);

    begin("the message goes after ten seconds or with the next series");
    now+=9000; SCREEN("Shot 12/16: sensor error");
    now+=1500; SCREEN("");
    mode=PIXEL_ONE; shots=0; memset(sends_at,0,sizeof(sends_at)); pixel_full_owned=0; series();
    SCREEN("Shot 12/16: sensor error");
    mode=PIXEL_ONE; shots=0; memset(sends_at,0,sizeof(sends_at)); plan.drop_shot=NEVER;
    pixel_full_owned=0;
    CHECK(pixel_shutter_event(0x1022aa5du)==1);
    SCREEN("");

    begin("the first failure is the one shown, and shot 10 is written in full");
    reset(2); plan.drop_shot=10; plan.drops=NEVER; plan.restore_failure=1; series();
    CHECK(shots==9 && pixel_settings_restore_mask);
    SCREEN("Shot 10/16: sensor error");

    begin("a sensor away from its target is not sent again");
    reset(2); plan.stuck_shot=4; series();
    CHECK(shots==3 && sends_at[4]==1);
    SCREEN("Shot 4/16: sensor error");

    begin("other languages");
    reset(3); language=8; plan.drop_shot=32; plan.drops=NEVER; series();
    SCREEN("第 32/32 张：传感器未就位");
    reset(3); language=9; plan.drop_shot=1; plan.drops=NEVER; series();
    SCREEN("第 1/32 張：感應器未就位");

    begin("a refused command is sent once more after the bus settles");
    reset(2); plan.refuse_shot=5; series();
    CHECK(refused && shots==16 && sends==17 && pixel_state==PIXEL_REVIEW_READY);
    SCREEN("");

    begin("a command without an answer is not repeated");
    reset(2); plan.pending_shot=5; series();
    CHECK(shots==4 && sends_at[5]==1 && !tags && pixel_state==PIXEL_IDLE);
    SCREEN("Shot 5/16: sensor error");

    begin("failed release");
    reset(2); plan.fail_release_shot=3; series();
    CHECK(shots==2 && !sends_at[4]);
    check_restored();
    SCREEN("Shot 3/16: not saved");

    begin("camera not ready between shots");
    reset(1); plan.wrong_shot=2; series();
    CHECK(shots==2);
    SCREEN("Shot 3/8: camera busy");

    begin("camera not ready at the start");
    reset(2); plan.busy=1; series();
    CHECK(!shots && !sends);
    check_restored();
    SCREEN("Not started: camera busy");
    reset(2); plan.review_failure=1; series();
    CHECK(!shots && !sends);
    SCREEN("Not started: camera busy");

    begin("pictures saved but not grouped");
    reset(2); plan.tag_failure=9; series();
    CHECK(shots==16 && tags==9 && pixel_state==PIXEL_IDLE);
    SCREEN("Saved, photos not grouped");
    reset(2); plan.return_lost=1; series();
    CHECK(shots==16 && !tags);
    SCREEN("Saved, photos not grouped");

    begin("settings not restored");
    reset(2); plan.restore_failure=1; series();
    CHECK(shots==16 && tags==16 && pixel_state==PIXEL_IDLE);
    SCREEN("Restore settings failed");

    begin("no message when the user ends the series");
    reset(2); plan.cancel_shot=5; series();
    CHECK(shots==5 && !sends_at[6]);
    check_restored();
    SCREEN("");
    reset(2); plan.power_shot=5; series();
    CHECK(shots==5 && !sends_at[6] && !center_sends);
    CHECK(!pixel_cal_hud_text);

    begin("the mode can be turned off while a position is repeated");
    reset(2); plan.drop_shot=6; plan.drops=NEVER; plan.cancel_send_shot=6; series();
    CHECK(shots==5 && sends_at[6]==1);
    SCREEN("");

    begin("a saved mode without the menu text shows nothing");
    reset(2); pixel_series_label.storage=0; plan.drop_shot=7; plan.drops=NEVER; series();
    CHECK(shots==6);
    SCREEN("");

    begin("a calibration round does not repeat a lost position");
    reset(2);
    {
        static struct pixel_cal_round round;
        struct pixel_cal_target points[16];
        struct d2_settings saved;
        pixel_cal_job=16; pixel_count=16; mode=PIXEL_OFF; pixel_state=PIXEL_RUNNING;
        properties[PIXEL_SILENT_PHOTOGRAPHY]=1;
        for (unsigned i=0;i<16;++i) {
            int x,y;
            pixel_target(i,pixel_half_steps(),&x,&y);
            points[i]=(struct pixel_cal_target){(signed char)x,(signed char)y};
        }
        plan.drop_shot=7; plan.drops=1;
        CHECK(pixel_settings_prepare() && wait_baseline(&saved));
        CHECK(!pixel_cal_capture_round(&saved,&round,points,16));
        CHECK(shots==6 && sends_at[7]==1 && round.failed_shot==7 && round.capture_stage==PIXEL_CAL_WAIT_D7);
        CHECK(!pixel_series_failure && !pixel_cal_hud_text);
    }

    printf(failures ? "series harness: %u FAILED\n" : "series harness: OK\n",failures);
    return failures!=0;
}
