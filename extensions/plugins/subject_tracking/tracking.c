/* SPDX-License-Identifier: MIT */
#include "photo_af.h"
#include "tracking.h"
#include "extension_settings.h"
#include "display_state.h"
#include "icon.h"
typedef z72_u32 u32;
#define WORD Z72_DISPLAY_WORD
#define BYTE Z72_DISPLAY_BYTE
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    TRACK_MODE=0x56b, TRACK_AF_C=2, TRACK_AREA=0x56c, TRACK_AUTO=6,
    TRACK_STATE=0x1061dcbfu, TRACK_ENTER=0x10633291u, TRACK_EXIT=0x10553eedu,
    TRACK_CANCEL=0x106332ffu, TRACK_OK_KEY=0x1b, TRACK_EXIT_KEY=0x19,
    TRACK_HINT_WIDGET=30, TRACK_HINT_DESCRIPTOR=0xb181f81cu, TRACK_HINT_CONTROL=0xb181f72cu
};
static int valid(u32 value) { return value<=1; }
static struct extension_settings_file cfg=Z72_EXTENSION_SETTINGS("TRACKDEV",0x314b5254u,valid);
static u32 stored,resume_pending,owned_reticle,poll_after;
static u32 session;

static u32 is_selected(void) { return __atomic_load_n(&session,__ATOMIC_ACQUIRE)&1u; }

/* GUI owns the selection. An off/on transition between two worker frames
 * must invalidate any saved position, even on the same AF area and lens. */
static void set_selected(int value)
{
    if (is_selected()!=(u32)value) __atomic_add_fetch(&session,1u,__ATOMIC_RELEASE);
}

/* C 1.70 widget 30 draws the tracking key legends. Its descriptor has three
 * banks of LCD / external / EVF page masks. Only the GUI callback owns this
 * override. Let the native layout remove and recreate its own text objects. */
static void hide_tracking_hints(int hide)
{
    static const unsigned char offset[]={4,12,16,24,28,36};
    static u32 saved[sizeof(offset)];
    static int hidden;
    if (hide==hidden) return;
    for (u32 i=0;i<sizeof(offset);i++) {
        volatile u32 *mask=(volatile u32 *)(TRACK_HINT_DESCRIPTOR+offset[i]);
        if (hide) { saved[i]=*mask; *mask=0; }
        else *mask=saved[i];
    }
    hidden=hide;
    CALL(0x10554cf9u,void,void)(); /* Invalidate the native display snapshot. */
}

static int remember(u32 value)
{
    if (stored==value) return 1;
    if (!extension_settings_save(&cfg,value)) return 0;
    stored=value;
    return 1;
}

static int available(void)
{
    return !WORD(0xb25519b8u) && CALL(0x1063c7d5u,u32,u32)(TRACK_MODE)==TRACK_AF_C;
}
static int backed(void) { return CALL(0x1063c7d5u,u32,u32)(TRACK_AREA)==TRACK_AUTO; }
static int active(void) { return is_selected() && available() && backed(); }
static z72_u32 tracking_live(void)
{
    z72_u32 output=WORD(0xb181d3a4u)&7u,scene=BYTE(0xb181da91u);
    z72_u32 menu=BYTE(0xb1824f0cu),playback=BYTE(0xb1828174u);
    return ((output==1 && !scene) || (output==4 && scene==2)) &&
        !BYTE(0xb1821b18u) && WORD(0xb202f728u)==0xb1821b1cu &&
        !BYTE(0xb202be70u) &&
        !BYTE(0xb202c016u) && !BYTE(0xb202c017u) && !WORD(0xb181dabcu) &&
        !(menu>=1 && menu<=3) && !(playback>=1 && playback<=3);
}

u32 subject_tracking_live_session(void)
{
    u32 token=__atomic_load_n(&session,__ATOMIC_ACQUIRE);
    return (token&1u) && tracking_live() && available() && backed() ? token : 0;
}

static void disarm(void)
{
    u32 was_selected=is_selected(),owned=owned_reticle;
    set_selected(0);
    owned_reticle=resume_pending=poll_after=0;
    if (was_selected && !z72_photo_af_movie()) {
        if (backed()) CALL(TRACK_EXIT,u32,u32)(TRACK_EXIT_KEY);
        else if (owned) CALL(TRACK_CANCEL,u32,void)();
    }
}

static int restore(const u32 *words,u32 count)
{
    (void)count;
    disarm();
    stored=resume_pending=words[0];
    return 1;
}

static const u32 defaults[]={0};
static const struct extension_settings_profile profiles[]={
    {.file=&cfg,.defaults=defaults,.count=1,.restore=restore,.user_slot_selection_mask=1u},
    {0},
};

static int leave(int persist)
{
    if (!is_selected() && !resume_pending && (!persist || !stored)) return 1;
    if (persist && !remember(0)) return 0;
    disarm();
    return 1;
}

static int select_tracking(int persist)
{
    if (!available() || (persist && !remember(1))) return 0;
    if (!backed()) {
        CALL(0x1063c7e1u,u32,u32,u32)(TRACK_AREA,TRACK_AUTO);
        if (!backed()) {
            if (persist) remember(0);
            disarm();
            return 0;
        }
    }
    if (!is_selected()) poll_after=0;
    resume_pending=0;
    set_selected(1);
    return 1;
}

static void update(void)
{
    if ((is_selected() || resume_pending) && z72_photo_af_movie()) {
        /* The movie transition owns the native reticle. End only our session. */
        set_selected(0);
        owned_reticle=poll_after=0;
        resume_pending=1;
        hide_tracking_hints(0);
        return;
    }
    if ((!is_selected() && !resume_pending) || !tracking_live()) {
        hide_tracking_hints(0);
        return;
    }
    if (resume_pending) {
        /* Wait for a live photo GUI and the camera's own AF settings. */
        if (!z72_photo_af_live_ready() || !available() || !backed() || z72_photo_af_selected_target()) return;
        resume_pending=0;
        set_selected(1);
    }
    if (!available() || !backed()) {
        hide_tracking_hints(0);
        disarm();
        remember(0);
        return;
    }
    u32 now=CALL(0x1062e59du,u32,void)();
    if ((!poll_after || (int)(now-poll_after)>=0) && !CALL(0x106355a1u,u32,void)()) {
        poll_after=now+100u;
        u32 state=CALL(TRACK_STATE,u32,void)();
        if (state<=1u) {
            const unsigned char source=0; /* Native non-latching first-OK path. */
            owned_reticle=CALL(TRACK_ENTER,u32,const unsigned char *)(&source);
        } else if (state<=3u) owned_reticle=1;
    }
    /* The alternate native "Adjust" presentation also uses this widget. */
    hide_tracking_hints(owned_reticle && BYTE(0xb202be70u+0x2d2)!=5);
}

static int handle_key(u32 key,u32 *result)
{
    if ((key!=TRACK_OK_KEY && key!=TRACK_EXIT_KEY) || !active() || !tracking_live()) return 0;
    if (key==TRACK_OK_KEY) { *result=0; return 1; }
    /* W(Q) itself takes the stock exit path after the shared dispatcher returns. */
    set_selected(0);
    owned_reticle=resume_pending=poll_after=0;
    z72_photo_af_sync_icon();
    remember(0);
    return 0;
}

static int ready(void)
{
    return *(const volatile unsigned short *)(TRACK_STATE-1u)==0xb510u &&
           *(const volatile unsigned short *)(TRACK_ENTER-1u)==0xb57cu &&
           *(const volatile unsigned short *)(TRACK_EXIT-1u)==0xb5f8u &&
           WORD(0x1094aa24u+4*TRACK_HINT_WIDGET)==TRACK_HINT_DESCRIPTOR &&
           WORD(0x10949b30u+4*TRACK_HINT_WIDGET)==0x10525e97u &&
           WORD(TRACK_HINT_DESCRIPTOR+0x2c)==TRACK_HINT_CONTROL && BYTE(TRACK_HINT_DESCRIPTOR+0x28)==5;
}

static struct z72_photo_af_area areas[]={
    {.target=13,.base_row=7,.label=0x7f8u,.available=available,.selected=active,.select=select_tracking,
     .leave=leave},
    {0}
};
static const struct z72_icon_resource image={0x100,sizeof(tracking_foreground),{0,0},tracking_foreground};
/* C 1.70 label 0x7f8 already contains the complete localized tracking title. */
static void bind(u32 label,u32 icon) { (void)label; areas[0].icon=icon; }
static const struct z72_menu_resources resources={.icons=1,.images=&image,.bind=bind};
__attribute__((visibility("hidden"))) const struct z72_feature z72_subject_tracking={
    .photo_af=areas,.resources=&resources,.settings_profiles=profiles,.prepare_hooks=ready,
    .update_live=update,.consume_live_key=handle_key
};
