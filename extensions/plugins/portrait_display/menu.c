/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "portrait.h"
#include "extension_settings.h"
#include "setup_switch.h"

enum { PORTRAIT_ENABLE_ID=0x3710u };
static u32 enabled=1;
static int valid(u32 value) { return value<=1; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("ROTDEV",0x31544f52u,valid);

u32 rotation_enabled(void) { return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE)!=0; }

static void restore(void)
{
    int value=extension_settings_select(&config);
    __atomic_store_n(&enabled,value!=0,__ATOMIC_RELEASE);
}

static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;
static u32 *parent_status,parent_row;

static u32 status(void) { return rotation_enabled() ? 0xd2u : 0xd1u; }

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],PORTRAIT_ENABLE_ID+!rotation_enabled());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 save(u32 value)
{
    if (value==(u32)rotation_enabled()) return 0;
    if (!extension_settings_save(&config,value)) return 1;
    __atomic_store_n(&enabled,value,__ATOMIC_RELEASE);
    setup_switch_set_status(parent_status,parent_row,value);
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
    setup_switch_prepare(&choice,PORTRAIT_ENABLE_ID,actions,init);
    choice.title[0]=label;
    choice.title[1]=1;
    parent_status=status_cell;
    parent_row=row;
    open_choice=opener;
    return &choice;
}

static const struct z72_feature_setup setup={
    .group=Z72_SETUP_GROUP,.labels={u"Auto rotate info",u"自动旋转信息显示",u"自動旋轉資訊顯示"},
    .open=open,.value=status,.prepare=prepare
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_portrait_display={
    .setup=&setup,.prepare_hooks=portrait_input_ready,.install_hooks=portrait_input_install,.load_settings=restore,
    .update_live=portrait_live_before,.after_live=portrait_live_after,.layout_draw=portrait_draw,
    .photo_i=&portrait_photo_i,.update_i_layout=portrait_menu_update,.observe_display_frame=portrait_menu_frame
};
