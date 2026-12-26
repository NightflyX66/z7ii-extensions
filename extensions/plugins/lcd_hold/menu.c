/* SPDX-License-Identifier: MIT */
#include "lcd_hold.h"
#include "features.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum { FIRST_ROW=0x37d0u };
static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;
static struct binding { u32 title,*cell,row; } parents[LCD_OPTIONS];
static u32 editing;

static u32 selected(u32 option) { return (lcd_hold_settings()>>option)&1u; }
static u32 playback_status(void) { return selected(LCD_PLAYBACK) ? 0xd2u : 0xd1u; }
static u32 menu_status(void) { return selected(LCD_MENUS) ? 0xd2u : 0xd1u; }

void lcd_hold_refresh(void)
{
    for (u32 i=0;i<LCD_OPTIONS;++i)
        setup_switch_set_status(parents[i].cell,parents[i].row,selected(i));
}

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],FIRST_ROW+!selected(editing));
}

static u32 open(u32 option)
{
    editing=option;
    choice.title[0]=parents[option].title;
    return open_choice(choice.header,choice.callbacks);
}

static u32 open_playback(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open(LCD_PLAYBACK);
}

static u32 open_menus(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open(LCD_MENUS);
}

static u32 on(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return !lcd_hold_save(editing,1);
}

static u32 off(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return !lcd_hold_save(editing,0);
}

/* As with the two Custom DISP rows, the GUI opens one editor at a time. */
static const struct setup_switch_menu *prepare_playback(u32 label,u32 *cell,u32 row,z72_open_setup_choice opener)
{
    const z72_menu_callback actions[]={on,off};
    setup_switch_prepare(&choice,FIRST_ROW,actions,init);
    choice.title[0]=label;
    choice.title[1]=1;
    parents[LCD_PLAYBACK]=(struct binding){label,cell,row};
    open_choice=opener;
    return &choice;
}

static const struct setup_switch_menu *prepare_menus(u32 label,u32 *cell,u32 row,z72_open_setup_choice opener)
{
    (void)opener;
    parents[LCD_MENUS]=(struct binding){label,cell,row};
    return &choice;
}

static const unsigned short *playback_help(u32 language,u32 offset)
{
    (void)offset;
    static const unsigned short *const body[]={
        u"With Automatic display switch,\n"
        u"photos and movies stay on the LCD\n"
        u"if you cover the eye sensor during\n"
        u"playback. Image review after\n"
        u"shooting is unaffected.",
        u"使用“自动显示开关”时，\n"
        u"在显示屏上播放照片或视频\n"
        u"不会自动切换至取景器。\n"
        u"不影响拍摄后的图像查看。",
        u"使用「自動顯示切換」時，\n"
        u"在螢幕上重播相片或短片\n"
        u"不會自動切換至觀景器。\n"
        u"不影響拍攝後的影像重看。"
    };
    return body[language];
}

static const unsigned short *menu_help(u32 language,u32 offset)
{
    (void)offset;
    static const unsigned short *const body[]={
        u"With Automatic display switch,\n"
        u"menus opened on the LCD stay\n"
        u"there if you cover the eye sensor.\n"
        u"The i menu and live view are\n"
        u"unaffected.",
        u"使用“自动显示开关”时，\n"
        u"在显示屏上打开的菜单\n"
        u"不会自动切换至取景器。\n"
        u"不影响 i 菜单和实时取景。",
        u"使用「自動顯示切換」時，\n"
        u"在螢幕上開啟的選單\n"
        u"不會自動切換至觀景器。\n"
        u"不影響 i 選單和實時顯示。"
    };
    return body[language];
}

static const struct z72_feature_setup playback_setup={
    .group=Z72_SETUP_GROUP,
    .labels={u"Keep playback on LCD",u"播放时保持 LCD 显示",u"重播時保持 LCD 顯示"},
    .label_count=2,.label=playback_help,.help=1,
    .open=open_playback,.value=playback_status,.prepare=prepare_playback
};

static const struct z72_feature_setup menu_setup={
    .group=Z72_SETUP_GROUP,
    .labels={u"Keep menus on LCD",u"菜单中保持 LCD 显示",u"選單中保持 LCD 顯示"},
    .label_count=2,.label=menu_help,.help=1,
    .open=open_menus,.value=menu_status,.prepare=prepare_menus
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_lcd_playback={
    .setup=&playback_setup,.load_settings=lcd_hold_restore,
    .install_hooks=lcd_hold_install_saved,.update_live=lcd_hold_install_saved
};
__attribute__((visibility("hidden"))) const struct z72_feature z72_lcd_menus={.setup=&menu_setup};
