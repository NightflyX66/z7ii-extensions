/* SPDX-License-Identifier: MIT */
#include "disp.h"
#include "extension_settings.h"
#include "movie_menu.h"
#include "photo_menu.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum { FIRST_ROW=0x3342u };
static u32 enabled;
static int valid(u32 value) { return value<(1u<<DISP_MODES); }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("EVDISP",0x31435645u,valid);

int disp_exposure_enabled(enum disp_mode mode)
{
    return (__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)>>mode)&1u;
}

static void ev_restore(void)
{
    int value=extension_settings_select(&config);
    __atomic_store_n(&enabled,value<0 ? 0u : (u32)value,__ATOMIC_RELEASE);
}

/* Both shooting menus can be opened in either camera mode. The row that
 * opened the shared On/Off page determines which preference to edit. */
static const struct z72_feature_setup photo_setup,movie_setup;
static struct setup_switch_menu choice;
static struct binding { u32 title; z72_open_setup_choice open; } parents[DISP_MODES];
static enum disp_mode editing;

static u32 photo_status(void) { return disp_exposure_enabled(DISP_PHOTO) ? 0xd2u : 0xd1u; }
static u32 movie_status(void) { return disp_exposure_enabled(DISP_MOVIE) ? 0xd2u : 0xd1u; }

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],FIRST_ROW+!disp_exposure_enabled(editing));
}

static u32 open(enum disp_mode mode)
{
    editing=mode;
    choice.title[0]=parents[mode].title;
    return parents[mode].open(choice.header,choice.callbacks);
}

static u32 ev_open_photo(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open(DISP_PHOTO);
}

static u32 ev_open_movie(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open(DISP_MOVIE);
}

static u32 save(u32 value)
{
    u32 current=__atomic_load_n(&enabled,__ATOMIC_ACQUIRE);
    u32 next=(current&~(1u<<editing))|(value<<editing);
    if (next==current) return 0;
    if (!extension_settings_save(&config,next)) return 1;
    __atomic_store_n(&enabled,next,__ATOMIC_RELEASE);
    if (editing==DISP_MOVIE) z72_movie_menu_refresh_status(&movie_setup);
    else z72_photo_menu_refresh_status(&photo_setup);
    return 0;
}

static u32 on(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(1);
}

static u32 off(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(0);
}

static const struct setup_switch_menu *prepare(enum disp_mode mode,u32 title,z72_open_setup_choice opener)
{
    if (!choice.header[0]) {
        const z72_menu_callback actions[]={on,off};
        setup_switch_prepare(&choice,FIRST_ROW,actions,init);
        choice.title[0]=title;
        choice.title[1]=1;
    }
    parents[mode]=(struct binding){title,opener};
    return &choice;
}

static const struct setup_switch_menu *prepare_photo(u32 title,u32 *cell,u32 row,z72_open_setup_choice opener)
{
    (void)cell; (void)row;
    return prepare(DISP_PHOTO,title,opener);
}

static const struct setup_switch_menu *prepare_movie(u32 title,u32 *cell,u32 row,z72_open_setup_choice opener)
{
    (void)cell; (void)row;
    return prepare(DISP_MOVIE,title,opener);
}

static const unsigned short *movie_help(u32 language,u32 offset)
{
    (void)offset;
    static const unsigned short *const text[]={
        u"Show the exposure compensation\n"
        u"value in movie live view. In mode M\n"
        u"with fixed ISO, compensation only\n"
        u"shifts the meter reference.",
        u"在视频取景时显示曝光补偿值。\n"
        u"M 模式下固定 ISO 时，曝光补偿\n"
        u"仅改变测光基准。",
        u"在短片實時顯示中顯示曝光補償值。\n"
        u"M 模式下固定 ISO 時，曝光補償\n"
        u"僅改變測光基準。"
    };
    return text[language];
}

static const struct z72_feature_setup photo_setup={
    .group=Z72_PHOTO_GROUP,.labels={u"Simple exposure comp display",u"简易曝光补偿显示",u"簡易曝光補償顯示"},
    .open=ev_open_photo,.value=photo_status,.prepare=prepare_photo
};
static const struct z72_feature_setup movie_setup={
    .group=Z72_MOVIE_BOTTOM_GROUP,.labels={u"Simple exposure comp display",u"简易曝光补偿显示",u"簡易曝光補償顯示"},
    .label_count=2,.label=movie_help,.help=1,
    .open=ev_open_movie,.value=movie_status,.prepare=prepare_movie
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_photo_ev_display={
    .setup=&photo_setup,.load_settings=ev_restore,
    .update_live=disp_exposure_update,.before_live_idle=disp_exposure_update
};
__attribute__((visibility("hidden"))) const struct z72_feature z72_movie_ev_display={.setup=&movie_setup};
