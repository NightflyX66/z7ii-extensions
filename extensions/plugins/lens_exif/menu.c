/* SPDX-License-Identifier: MIT */
/* On/off row in the Photo shooting menu, persisted with extension_settings
 * (sdk/settings/extension_settings.h). Same switch page and save pattern as
 * tracking_reacquire/menu.c and focal_length/menu.c. Off unless LENSMAKE.CFG
 * holds 1. */
#include "lens_exif.h"
#include "photo_menu.h"
#include "extension_settings.h"
#include "setup_switch.h"
#include "menu_font.h"
#include "glyphs.h"

typedef z72_u32 u32;
enum { LENS_EXIF_ENABLE_ID=0x3730u };
static u32 enabled;
static int valid(u32 value) { return value<=1; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("LENSMAKE",0x314d584cu,valid);

int lens_exif_enabled(void) { return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE)!=0; }

void lens_exif_load(void)
{
    int value=extension_settings_select(&config);
    __atomic_store_n(&enabled,value==1,__ATOMIC_RELEASE);
}

static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;
static const unsigned short font_labels[]={0};
static const struct z72_menu_font font={
    lens_brand_glyphs,sizeof(lens_brand_glyphs)/sizeof(lens_brand_glyphs[0]),font_labels,1
};

static u32 status(void) { return lens_exif_enabled() ? 0xd2u : 0xd1u; }

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],LENS_EXIF_ENABLE_ID+!lens_exif_enabled());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 save(u32 value)
{
    if (value==(u32)lens_exif_enabled()) return 0;
    /* Enabling needs the worker task. Keep the option off if it cannot start. */
    if (value && !lens_exif_start()) return 1;
    if (!extension_settings_save(&config,value)) return 1;
    __atomic_store_n(&enabled,value,__ATOMIC_RELEASE);
    z72_photo_menu_refresh_status(&lens_exif_menu);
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

static const struct setup_switch_menu *prepare(u32 label,u32 *status_cell,u32 row,z72_open_setup_choice opener)
{
    const z72_menu_callback actions[]={on,off};
    setup_switch_prepare(&choice,LENS_EXIF_ENABLE_ID,actions,init);
    choice.title[0]=label;
    choice.title[1]=1;
    (void)status_cell;
    (void)row;
    open_choice=opener;
    return &choice;
}

const struct z72_feature_setup lens_exif_menu={
    .group=Z72_PHOTO_GROUP,.labels={u"Fill photo lens brand",u"补写照片镜头品牌",u"補寫相片鏡頭品牌"},
    .open=open,.value=status,.prepare=prepare,.menu_font=&font
};
