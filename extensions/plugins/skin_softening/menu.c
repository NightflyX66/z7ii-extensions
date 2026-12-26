/* SPDX-License-Identifier: MIT */
#include "skin.h"
#include "extension_settings.h"
#include "menu_font.h"
#include "photo_menu.h"
#include "setup_switch.h"
#include "value_images.h"
#include "../live_lut/full_master.h"
#include "glyphs.h"

typedef z72_u32 u32;
enum { TITLE, FIRST_CHOICE, LABELS=FIRST_CHOICE+SKIN_LEVELS };
enum { FIRST_ROW=0x37c0u, STATUS_SLOT=293u };

static struct {
    u32 header[6],title[24],rows[SKIN_LEVELS][7],maps[SKIN_LEVELS];
    u32 events[SKIN_LEVELS][ROTATION_EVENTS][4],callbacks[5];
} choice;
static z72_open_setup_choice open_choice;
static const struct z72_feature_setup menu;
extern const struct z72_diagnostics_source z72_skin_diagnostics;

static int valid(u32 value) { return value<SKIN_LEVELS; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("SKINSFT",0x31464b53u,valid);

static int install(void) { return full_master_grain_install() && z72_skin_install(); }

static void restore(void)
{
    int saved=extension_settings_select(&config);
    if (saved>SKIN_OFF && install()) z72_skin_set_level((u32)saved);
}

static u32 status(void) { return z72_skin_level()==SKIN_OFF ? Z72_VALUE_OFF : Z72_VALUE_NONE; }

static u32 status_text(void)
{
    static const char *const values[]={"OFF","Low","Std","High"};
    if (!Z72_SWITCH_WORD(0xb20287b8u+12u*STATUS_SLOT)) return 0;
    Z72_SWITCH_CALL(0x10636a07u,void,const char *,u32,u32)(values[z72_skin_level()],STATUS_SLOT,2);
    return STATUS_SLOT;
}

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],FIRST_ROW+z72_skin_level());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 pick(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    const volatile unsigned short *cursor=(const void *)(ROTATION_PAGE+0x16);
    const u32 selected=cursor[0]+cursor[1];
    if (Z72_SWITCH_WORD(ROTATION_PAGE+0x28)!=(u32)choice.header || !valid(selected)) return 1;
    if (selected==z72_skin_level()) return 0;
    if ((selected && !install()) || !extension_settings_save(&config,selected)) return 1;
    z72_skin_set_level(selected);
    z72_photo_menu_refresh_status(&menu);
    return 0;
}

static struct z72_menu_page bind(u32 text,z72_open_setup_choice opener)
{
    const u32 *stock=(const void *)0xb18545fcu;
    const u32 *events=(const void *)Z72_SWITCH_WORD(stock[4]);
    void (*copy)(void *,const void *,u32)=Z72_SWITCH_CALL(0x10360facu,void,void *,const void *,u32);
    open_choice=opener;
    copy(choice.header,stock,sizeof(choice.header));
    copy(choice.title,(const void *)stock[2],sizeof(choice.title));
    copy(choice.callbacks,(const void *)0x10969c14u,sizeof(choice.callbacks));
    choice.title[0]=text;
    choice.title[1]=1;
    choice.header[1]=0x1187c530u;
    choice.header[2]=(u32)choice.title;
    choice.header[3]=(u32)choice.rows;
    choice.header[4]=(u32)choice.maps;
    choice.header[5]=(SKIN_LEVELS<<16)|SKIN_LEVELS;
    choice.callbacks[0]=(u32)init;
    for (u32 row=0;row<SKIN_LEVELS;++row) {
        u32 *item=choice.rows[row];
        copy(item,(const void *)stock[3],sizeof(choice.rows[row]));
        item[0]=text+FIRST_CHOICE+row;
        item[1]=item[2]=0xffffu;
        item[6]=FIRST_ROW+row;
        choice.maps[row]=(u32)choice.events[row];
        copy(choice.events[row],events,sizeof(choice.events[row]));
        for (u32 i=0;i<ROTATION_EVENTS;++i) {
            u32 *entry=choice.events[row][i];
            if (entry[0]==0x257 || entry[0]==0x25c || entry[0]==0x27d) entry[1]=(u32)pick;
            if (entry[0]==0x252 || entry[0]==0x27f) {
                entry[1]=entry[2]=0;
                entry[3]=0x430u;
            }
        }
    }
    return (struct z72_menu_page){choice.header,choice.callbacks};
}

static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const labels[][LABELS]={
        {u"Skin softening",u"Off",u"Low",u"Standard",u"High"},
        {u"皮肤柔和",u"关闭",u"低",u"标准",u"高"},
        {u"皮膚柔和",u"關閉",u"低",u"標準",u"高"},
    };
    return labels[language][offset];
}

static const unsigned short font_labels[]={0,1,2,3,4};
static const struct z72_menu_font font={skin_glyphs,sizeof(skin_glyphs)/sizeof(*skin_glyphs),font_labels,LABELS};

static const struct z72_feature_setup menu={
    .group=Z72_PHOTO_GROUP,.label_count=LABELS,.label=label,.menu_font=&font,
    .open=open,.value=status,.value_text_slot=status_text,.bind_page=bind,
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_skin_softening={
    .setup=&menu,.load_settings=restore,.diagnostics=&z72_skin_diagnostics,
};
