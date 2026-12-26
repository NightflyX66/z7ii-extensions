/* SPDX-License-Identifier: MIT */
#include "disp.h"
#include "lcd_presets.h"
#include "display_state.h"
#include "photo_status.h"
#include "inline_call.h"
#define DISP_WORD(a) (*(volatile z72_u32 *)(a))
#define DISP_BYTE(a) (*(volatile unsigned char *)(a))
#define DISP_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define DISP_INFORMATION_APP 0xb1823598u
#define DISP_INFORMATION_KEY 0x104ea4cfu
#define DISP_INFORMATION_UPDATE 0x104ea8e9u
#define DISP_WIDGETS 64u
#define DISP_ISO_WIDGET 15u
#define DISP_COUNT_WIDGET 16u
#define DISP_COUNT_CONTROLS 0xb2bb1f88u
#define DISP_COUNT_PAINTER 0x10650bd1u

struct selection {
    z72_u32 preset,changed_ms,save_attempts;
    int stored;
};
static struct selection selections[DISP_TARGETS];

/* The GUI owns one set of native widgets. Remember which output owns the
 * saved masks/property even after the firmware starts routing to the other. */
static z72_u32 active_output,owned_property,disp_saved_page,disp_owned_page;
static z72_u32 disp_masks[2][DISP_WIDGETS],disp_mask_key=0xffffffffu;
static volatile z72_u32 disp_dirty;
static z72_u32 disp_restore_pending;

static enum disp_target target_for(z72_u32 output)
{
    return output==Z72_EVF_OUTPUT ? DISP_EVF : DISP_LCD;
}

static z72_u32 page_property(z72_u32 output)
{
    return output==Z72_EVF_OUTPUT ? Z72_PHOTO_EVF_PAGE : Z72_PHOTO_LCD_PAGE;
}

static z72_u32 mask_address(z72_u32 output,z72_u32 widget,z72_u32 bank)
{
    /* Each bank contains one word each for LCD, external display and EVF. */
    return DISP_WORD(0x1094aa24u+4*widget)+12*bank+(output==Z72_EVF_OUTPUT ? 12u : 4u);
}

static void disp_load_settings(void)
{
    for (enum disp_target target=DISP_LCD;target<DISP_TARGETS;++target) {
        struct selection *sel=&selections[target];
        sel->stored=disp_load(target);
        sel->preset=sel->stored<0 ? 0u : (z72_u32)sel->stored;
    }
}

static void disp_select_page(enum disp_target target,z72_u32 page)
{
    struct selection *sel=&selections[target];
    __atomic_store_n(&sel->preset,page,__ATOMIC_RELEASE);
    /* Coalesce rapid presses. Only a GUI refresh may commit the selection. */
    sel->changed_ms=DISP_CALL(0x1062e59du,z72_u32,void)();
    sel->save_attempts=(int)page==sel->stored ? 0u : 2u;
}

static int disp_photo_mode(void)
{
    /* The OSD setter selects its bank using property 0x168c, which can
     * change independently of the shooting-mode word during handoff. */
    return !DISP_WORD(0xb25519b8u) &&
        !DISP_CALL(0x1063c7d5u,z72_u32,z72_u32)(0x168cu);
}

static int disp_information_visible(void)
{
    return DISP_BYTE(0xb1821b18u)==15 && DISP_WORD(0xb202f764u)==DISP_INFORMATION_APP;
}

/* Also called by the display task. Use only reads here, no GUI calls. */
static z72_u32 live_context(enum disp_mode mode)
{
    z72_u32 menu=DISP_BYTE(0xb1824f0cu),playback=DISP_BYTE(0xb1828174u);
    if (DISP_WORD(0xb25519b8u)!=mode || DISP_WORD(0xb181dabcu) ||
        (menu>=1 && menu<=3) || (playback>=1 && playback<=3)) return 0;
    z72_u32 output=z72_settled_output();
    if (mode==DISP_PHOTO && output==Z72_LCD_OUTPUT && disp_information_visible()) return output;
    z72_u32 op=DISP_BYTE(0xb202be70u),state=DISP_BYTE(0xb202c017u);
    /* In movie live view the highlighted AF controls still leave the
     * exposure row visible. Keep the EV readout through that transition. */
    int movie_af=mode==DISP_MOVIE && op==0x0b;
    if (DISP_BYTE(0xb1821b18u) || DISP_WORD(0xb202f728u)!=0xb1821b1cu ||
        (op!=0 && op!=2 && op!=5 && !movie_af) || DISP_BYTE(0xb202c016u) ||
        (mode==DISP_MOVIE ? state>3 : state!=0)) return 0;
    return output;
}

static z72_u32 disp_context(void)
{
    return live_context(DISP_PHOTO);
}

static int disp_overlays(void)
{
    z72_u32 output=__atomic_load_n(&active_output,__ATOMIC_ACQUIRE);
    if (!output || output!=disp_context()) return Z72_LCD_NATIVE;
    enum disp_target target=target_for(output);
    if (!(disp_settings(target)&DISP_MASTER)) return Z72_LCD_NATIVE;
    if (disp_information_visible()) return 0;
    z72_u32 page=__atomic_load_n(&selections[target].preset,__ATOMIC_ACQUIRE);
    if (page>=DISP_LIVE_PAGES) return Z72_LCD_NATIVE;
    z72_u32 layout=disp_components(target,page);
    return (int)(layout&DISP_GRID_MASK) |
           (layout&DISP_HISTOGRAM ? Z72_LCD_HISTOGRAM : 0) |
           (layout&DISP_HIGHLIGHTS ? Z72_LCD_HIGHLIGHTS : 0);
}

static void disp_count_bracket_paint(z72_u32 object,z72_u32 check_pending)
{
    z72_u32 output=__atomic_load_n(&active_output,__ATOMIC_ACQUIRE);
    enum disp_target target=target_for(output);
    z72_u32 page=__atomic_load_n(&selections[target].preset,__ATOMIC_ACQUIRE);
    if (output && disp_context()==output && !disp_information_visible() &&
        page<DISP_LIVE_PAGES && !(disp_components(target,page)&DISP_BASIC))
        DISP_CALL(0x106361b7u,void,z72_u32,z72_u32)(object,0);
    DISP_CALL(DISP_COUNT_PAINTER,void,z72_u32,z72_u32)(object,check_pending);
}

static void disp_count_brackets(int hide)
{
    /* The native count callback still enables subcontrols 1-4 when the
     * count is masked out. Hide them in the native dirty-list pass so the
     * original painter clears their previous pixels. */
    z72_u32 descriptor=DISP_WORD(0x1094aa24u+4*DISP_COUNT_WIDGET);
    if (DISP_WORD(descriptor+0x2c)!=DISP_COUNT_CONTROLS) return;
    z72_u32 expected=hide ? DISP_COUNT_PAINTER : (z72_u32)disp_count_bracket_paint;
    z72_u32 replacement=hide ? (z72_u32)disp_count_bracket_paint : DISP_COUNT_PAINTER;
    for (z72_u32 i=1;i<=4;++i) {
        z72_u32 object=DISP_WORD(DISP_COUNT_CONTROLS+48*i+0x24);
        if (object<0xb1800000u || object>0xc0000000u-0x50u || (object&3u) ||
            DISP_WORD(object+0x4c)!=expected) continue;
        DISP_WORD(object+0x4c)=replacement;
        /* A rebuilt object may already have painted before it was bound. */
        if (hide) DISP_CALL(0x106361b7u,void,z72_u32,z72_u32)(object,0);
    }
}

void disp_settings_changed(void)
{
    __atomic_store_n(&disp_dirty,1,__ATOMIC_RELEASE);
}

static z72_u32 disp_next(enum disp_target target,z72_u32 start)
{
    const z72_u32 count=disp_choices(target);
    for (z72_u32 i=1;i<=count;++i) {
        z72_u32 page=start+i;
        if (page>=count) page-=count;
        z72_u32 bit=page==DISP_LIVE_PAGES ? DISP_INFO_PAGE : 1u<<page;
        if (disp_settings(target)&bit) return page;
    }
    return 0; /* Configuration validation keeps at least one page enabled. */
}

static const unsigned char information_groups[DISP_WIDGETS]={
    /* Shooting mode (5) stays with the exposure row on both outputs, even
     * though the LCD places it at the top. Metering is 7, shots left is 16. */
    [5]=DISP_BASIC,[7]=DISP_BASIC,[8]=DISP_BASIC,[9]=DISP_BASIC,
    [10]=DISP_BASIC,[11]=DISP_BASIC,[13]=DISP_BASIC,[DISP_EV_WIDGET]=DISP_BASIC,
    [DISP_ISO_WIDGET]=DISP_BASIC,[DISP_COUNT_WIDGET]=DISP_BASIC,
    [17]=DISP_BASIC,[34]=DISP_BASIC,
    /* Focus mode (2), AF-area mode (3), Active D-Lighting (6), release
     * mode (53) and the other status indicators around the frame. */
    [2]=DISP_DETAILED,[3]=DISP_DETAILED,[6]=DISP_DETAILED,
    [26]=DISP_DETAILED,[27]=DISP_DETAILED,[38]=DISP_DETAILED,
    [40]=DISP_DETAILED,[41]=DISP_DETAILED,[44]=DISP_DETAILED,
    [46]=DISP_DETAILED,[48]=DISP_DETAILED,[50]=DISP_DETAILED,
    [52]=DISP_DETAILED,[53]=DISP_DETAILED,[60]=DISP_DETAILED};

/* The native detailed photo page is page 0. On custom pages, follow
 * the icon's own information group, including on the horizon layout. */
int disp_exposure_page(enum disp_mode mode)
{
    z72_u32 output=live_context(mode);
    if (!output || disp_information_visible() || DISP_BYTE(0xb202be70u+0x40)!=mode) return 0;
    /* Movie standby and recording use their own native widget masks.
     * Never apply photo DISP presets or write a photo page in movie mode. */
    if (mode==DISP_MOVIE) return 1;
    enum disp_target target=target_for(output);
    z72_u32 page=DISP_BYTE(0xb202be70u+0x19e);
    if (!(disp_settings(target)&DISP_MASTER)) return page==0;
    if (__atomic_load_n(&active_output,__ATOMIC_ACQUIRE)!=output || (page!=0 && page!=3)) return 0;
    z72_u32 preset=__atomic_load_n(&selections[target].preset,__ATOMIC_ACQUIRE);
    return (disp_components(target,preset)&information_groups[DISP_EV_WIDGET])!=0;
}

static void disp_restore_page(void)
{
    if (!disp_restore_pending) return;
    z72_u32 page=DISP_CALL(0x1063c7d5u,z72_u32,z72_u32)(owned_property);
    if (page!=disp_owned_page || page==disp_saved_page ||
        DISP_CALL(0x1063c7e1u,z72_u32,z72_u32,z72_u32)(owned_property,disp_saved_page))
        disp_restore_pending=0;
}

static void disp_restore(int photo_mode)
{
    z72_u32 output=__atomic_load_n(&active_output,__ATOMIC_ACQUIRE);
    if (!output) return;
    __atomic_store_n(&active_output,0,__ATOMIC_RELEASE);
    for (z72_u32 i=0;i<DISP_WIDGETS;++i) {
        if (!information_groups[i]) continue;
        for (z72_u32 bank=0;bank<2;++bank) {
            z72_u32 addr=mask_address(output,i,bank);
            DISP_WORD(addr)=(DISP_WORD(addr)&~0x99u)|disp_masks[bank][i];
        }
    }
    __asm__ volatile("dmb sy" ::: "memory");
    disp_count_brackets(0);
    disp_restore_pending=1;
    disp_mask_key=0xffffffffu;
    if (photo_mode) {
        disp_restore_page();
        DISP_CALL(0x10554cf9u,void,void)();
    }
}

/* Run on the existing GUI task before the native snapshot and layout pass.
 * Use native standard/horizon pages so angle sampling and page cleanup remain
 * native. Never disguise the snapshot by changing it around a callback. */
static void disp_update(void)
{
    const int photo_mode=disp_photo_mode();
    if (photo_mode) {
        disp_restore_page();
        if (disp_restore_pending) return;
    }
    z72_u32 output=photo_mode ? disp_context() : 0;
    enum disp_target target=target_for(output);
    if (!output || !(disp_settings(target)&DISP_MASTER) ||
        DISP_CALL(0x1055213bu,z72_u32,void)()!=page_property(output)) {
        disp_restore(photo_mode);
        return;
    }
    if (active_output && active_output!=output) {
        disp_restore(1);
        if (disp_restore_pending) return;
    }
    if (DISP_CALL(0x106355a1u,z72_u32,void)()) return;
    z72_u32 page=DISP_CALL(0x1063c7d5u,z72_u32,z72_u32)(page_property(output));
    if (page>=disp_choices(target) || disp_context()!=output) {
        disp_restore(1);
        return;
    }
    if (!active_output) {
        if (DISP_BYTE(0xb202be70u)) return;
        for (z72_u32 i=0;i<DISP_WIDGETS;++i) {
            if (!information_groups[i]) continue;
            for (z72_u32 bank=0;bank<2;++bank)
                disp_masks[bank][i]=DISP_WORD(mask_address(output,i,bank))&0x99u;
        }
        owned_property=page_property(output);
        disp_saved_page=page; disp_owned_page=page;
        __atomic_store_n(&active_output,output,__ATOMIC_RELEASE);
    } else if (page!=disp_owned_page) {
        /* Live view can reopen on a stock page. Save it for the next exit
         * and reapply the still-selected custom preset in this GUI pass. */
        disp_saved_page=page;
        disp_owned_page=page;
        disp_mask_key=0xffffffffu;
    }
    z72_u32 preset=selections[target].preset;
    z72_u32 bit=preset==DISP_LIVE_PAGES ? DISP_INFO_PAGE : 1u<<preset;
    if (!(disp_settings(target)&bit)) {
        preset=disp_next(target,preset);
        disp_select_page(target,preset);
    }
    int information=target==DISP_LCD && preset==DISP_LIVE_PAGES;
    z72_u32 layout=information ? 0 : disp_components(target,preset);
    z72_u32 base=information ? 4u : (layout&DISP_HORIZON) ? 3u : 0u;
    z72_u32 groups=layout&DISP_INFO_MASK;
    /* Holding ISO must only reveal ISO when the basic group is off. */
    z72_u32 iso_adjust=!information && DISP_BYTE(0xb202be70u)==5;
    z72_u32 key=(iso_adjust<<16)|(preset<<8)|groups;
    z72_u32 dirty=__atomic_exchange_n(&disp_dirty,0,__ATOMIC_ACQ_REL);
    if (key!=disp_mask_key || dirty) {
        /* Explicit ordinary status groups only. Unidentified controls,
         * always-visible warnings and the separate AF layer stay native. */
        for (z72_u32 i=0;i<DISP_WIDGETS;++i) {
            if (!information_groups[i]) continue; /* Other controls have their own owners. */
            z72_u32 ordinary=information_groups[i];
            /* Snapshot +0x300 selects the second bank during the observed
             * AF operation. Leave the other outputs and third bank native. */
            for (z72_u32 bank=0;bank<2;++bank) {
                z72_u32 mask=disp_masks[bank][i];
                if (!information) {
                    z72_u32 visible=(groups&ordinary) || (iso_adjust && i==DISP_ISO_WIDGET);
                    /* Cover page 0/3 in both native visibility nibbles. */
                    mask=(visible && (mask&1u)) ? 0x99u : 0u;
                }
                z72_u32 addr=mask_address(output,i,bank);
                DISP_WORD(addr)=(DISP_WORD(addr)&~0x99u)|mask;
            }
        }
        __asm__ volatile("dmb sy" ::: "memory");
        disp_mask_key=key;
        DISP_CALL(0x10554cf9u,void,void)();
        z72_photo_status_invalidate();
    }
    /* The setter reselects its property internally. Do not feed a page
     * from this profile to another output or to a newly entered movie. */
    if (disp_context()!=output || DISP_CALL(0x1055213bu,z72_u32,void)()!=owned_property) {
        disp_restore(disp_photo_mode());
        return;
    }
    if (page!=base) {
        if (!DISP_CALL(0x105543bbu,z72_u32,z72_u32)(base)) {
            /* The native OSD setter writes its snapshot before the property.
             * Roll back through the same API if the property write fails. */
            if (disp_context()==output && DISP_CALL(0x1055213bu,z72_u32,void)()==owned_property)
                DISP_CALL(0x105543bbu,z72_u32,z72_u32)(disp_owned_page);
            disp_restore(disp_photo_mode());
            return;
        }
        disp_owned_page=base;
        DISP_CALL(0x10554cf9u,void,void)();
        z72_photo_status_invalidate();
    }
    if (disp_context()!=output) return;
    disp_count_brackets(!information && !(groups&DISP_BASIC) && !disp_information_visible());
    if (target!=DISP_LCD) return;
    /* Page four is a native app transition, not just an OSD property. Retry on
     * the next idle update if the stock controller is temporarily blocked. */
    if (information && !disp_information_visible() && !DISP_BYTE(0xb202be70u))
        DISP_CALL(0x1061ff63u,void,z72_u32)(0xb1821b1cu);
    else if (!information && disp_information_visible())
        DISP_CALL(0x105af219u,void,z72_u32,z72_u32,z72_u32)(DISP_INFORMATION_APP,4,0x100000);
}

static z72_u32 disp_can_change(z72_u32 output)
{
    /* Input ownership must not depend on the renderer being idle, or on an
     * earlier GUI pass having installed our layout. Consume the eligible DISP
     * request now; disp_update applies it when rendering can proceed. */
    if (!output || output!=disp_context() || DISP_BYTE(0xb202be70u) ||
        !(disp_settings(target_for(output))&DISP_MASTER) || !disp_photo_mode() ||
        DISP_CALL(0x1055213bu,z72_u32,void)()!=page_property(output)) return 0;
    /* Match the actual OSD/DISP handler (0x105543d3), rather than the zoom
     * handler's operation flags. Rendering-busy checks belong to disp_update. */
    if (disp_information_visible()) {
        z72_u32 state=DISP_BYTE(0xb2030091u)&63u;
        if (state==2 || state==5) return 0;
    } else {
        if (DISP_CALL(0x10630d23u,z72_u32,void)()==1) return 0;
        z72_u32 monitor=DISP_CALL(0x10631501u,z72_u32,void)();
        if ((monitor==3 || monitor==4) &&
            (!DISP_CALL(0x1069577du,z72_u32,void)() || DISP_CALL(0x1063192du,z72_u32,void)())) return 0;
    }
    if (!DISP_CALL(0x1061dd6du,z72_u32,z72_u32)(0x2a) &&
        (DISP_CALL(0x1061dd6du,z72_u32,z72_u32)(2) ||
         !DISP_CALL(0x10631f23u,z72_u32,void)())) return 0;
    return !DISP_CALL(0x10633d5du,z72_u32,void)() &&
           !DISP_CALL(0x10633d45u,z72_u32,void)();
}

static void disp_advance(z72_u32 output)
{
    enum disp_target target=target_for(output);
    z72_u32 current=selections[target].preset;
    z72_u32 next=disp_next(target,current);
    if (next==current || output!=disp_context()) return;
    disp_select_page(target,next);
    disp_settings_changed();
    disp_update();
}

static int disp_key(z72_u32 key,z72_u32 *result)
{
    if (key!=0x28) return 0;
    z72_u32 output=disp_context();
    if (!output || !disp_photo_mode()) return 0;
    disp_update();
    if (!disp_can_change(output)) return 0;
    disp_advance(output);
    *result=0x101;
    return 1;
}

static z72_u32 disp_information_key(z72_u32 key,z72_u32 a,z72_u32 b,z72_u32 c)
{
    if (key==0x28 && disp_information_visible() && disp_can_change(Z72_LCD_OUTPUT)) {
        disp_advance(Z72_LCD_OUTPUT);
        return 0x101;
    }
    return DISP_CALL(DISP_INFORMATION_KEY,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32)(key,a,b,c);
}

static void disp_after_refresh(void)
{
    z72_u32 output=active_output;
    if (!output || output!=disp_context()) return;
    enum disp_target target=target_for(output);
    struct selection *sel=&selections[target];
    if (!sel->save_attempts || !(disp_settings(target)&DISP_MASTER)) return;
    z72_u32 now=DISP_CALL(0x1062e59du,z72_u32,void)();
    if (now-sel->changed_ms<400u || DISP_CALL(0x106355a1u,z72_u32,void)()) return;
    if (sel->preset==DISP_LIVE_PAGES ? !disp_information_visible() :
        (disp_information_visible() || DISP_BYTE(0xb202be70u))) return;
    /* Do not start card I/O after SysC has requested shutdown. */
    if (DISP_BYTE(0xb2098509u) || DISP_BYTE(0xb2098521u) || DISP_BYTE(0xb20984e8u)) return;
    z72_u32 page=sel->preset;
    if (disp_save_page(target,page)) {
        sel->stored=(int)page;
        sel->save_attempts=0;
    } else {
        --sel->save_attempts;
        sel->changed_ms=now;
    }
}

static z72_u32 disp_information_update(void)
{
    disp_update();
    if (DISP_BYTE(0xb1821b18u)!=15) return 0;
    z72_u32 result=DISP_CALL(DISP_INFORMATION_UPDATE,z72_u32,void)();
    disp_after_refresh();
    return result;
}

/* C 1.70 hides the two normal WB layers unconditionally on horizon page 3.
 * Reconcile visibility before the native exclusion and dirty checks. Repainting
 * after submission would show one frame without WB on each refresh. */
static const struct z72_inline_site wb_visibility_site={
    .site=0x1055ac2au,.original=0xfa06f7fau,.continuation=0x41f0e8bdu,.island=0x100ffea8u
};
static enum z72_inline_result wb_visibility_hook;

static void disp_horizon_white_balance(z72_u32 widget)
{
    const z72_u32 output=active_output;
    if (widget!=38 || !output || disp_context()!=output || disp_information_visible()) return;
    enum disp_target target=target_for(output);
    z72_u32 preset=selections[target].preset;
    if (DISP_BYTE(0xb202be70u+0x19e)!=3 || DISP_BYTE(0xb202be70u+0x40) ||
        preset>=DISP_LIVE_PAGES ||
        !(disp_settings(target)&DISP_MASTER) || !(disp_components(target,preset)&DISP_DETAILED)) return;

    z72_u32 descriptor=DISP_WORD(0x1094aa24u+4*widget);
    z72_u32 control=DISP_WORD(descriptor+0x2c);
    if (control!=0xb181fc0cu) return;
    if (DISP_BYTE(control+1) && DISP_BYTE(control+0x31)) return;
    /* The stock preset-specific path already has its own visibility rules. */
    z72_u32 wb=DISP_BYTE(0xb202be70u+0x18c);
    if (wb>=0x11 && wb<=0x16 && DISP_WORD(0xb202be70u+0x25c)) return;
    DISP_BYTE(control+1)=1;
    DISP_BYTE(control+0x31)=1;
}

static z72_u32 disp_wb_visibility(z72_u32 widget)
{
    disp_horizon_white_balance(widget);
    return DISP_CALL(0x1055503bu,z72_u32,z72_u32)(widget);
}

static void disp_before_live(void)
{
    if (wb_visibility_hook==Z72_INLINE_BUSY)
        wb_visibility_hook=z72_inline_call_install(&wb_visibility_site,(z72_u32)disp_wb_visibility);
    disp_update();
}

static int disp_ready(void)
{
    if (DISP_WORD(DISP_INFORMATION_APP+0x14)!=DISP_INFORMATION_KEY ||
        DISP_WORD(DISP_INFORMATION_APP+0x1c)!=DISP_INFORMATION_UPDATE) return 0;
    for (z72_u32 i=0;i<DISP_WIDGETS;++i) {
        z72_u32 descriptor=DISP_WORD(0x1094aa24u+4*i);
        if (descriptor<0xb1800000u || descriptor>=0xb1830000u || (descriptor&3u)) return 0;
    }
    return 1;
}

static void disp_install(void)
{
    z72_lcd_presets_bind(disp_overlays);
    DISP_WORD(DISP_INFORMATION_APP+0x14)=(z72_u32)disp_information_key;
    DISP_WORD(DISP_INFORMATION_APP+0x1c)=(z72_u32)disp_information_update;
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_custom_disp={
    .setup=&disp_menu,.prepare_hooks=disp_ready,.install_hooks=disp_install,
    .load_settings=disp_load_settings,.consume_live_key=disp_key,.update_live=disp_before_live,
    .after_live=disp_after_refresh,.before_live_idle=disp_before_live,.after_live_idle=disp_after_refresh
};
