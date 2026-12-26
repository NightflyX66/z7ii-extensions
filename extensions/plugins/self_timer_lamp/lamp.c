/* SPDX-License-Identifier: MIT */
#include "lamp.h"
#include "extension_settings.h"
#include "photo_menu.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum { FIRST_ROW=0x37e0u, FRONT_STATE=0xb18a7dd4u, FRONT_SLOT=0xb18a7ddcu, FRONT_DRIVER=0x103d3705u };
static u32 enabled=1;
static int supported;
static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;
static const struct z72_feature_setup menu;

static int valid(u32 value) { return value<=1; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("SELFLAMP",0x314c5453u,valid);

static u32 lamp_enabled(void) { return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE); }

static void apply(const u32 *words,u32 count)
{
    (void)count;
    __atomic_store_n(&enabled,words[0],__ATOMIC_RELEASE);
}

static const u32 defaults[]={1};
static const struct extension_settings_profile profiles[]={
    {.file=&config,.defaults=defaults,.count=1,.apply=apply},
    {0},
};

static u32 front_lamp(const struct lamp_command *request,struct lamp_command *result)
{
    /* The light worker serializes requests. Sample the setting at idle,
     * as a slot change during a blink must still let the native driver
     * cancel its timer when the steady phase starts. */
    static u32 countdown_enabled=1;
    if (!*(const volatile unsigned char *)FRONT_STATE) countdown_enabled=lamp_enabled();
    if (self_timer_lamp_suppress(countdown_enabled,request,result)) return 0;
    return ((u32 (*)(const struct lamp_command *,struct lamp_command *))FRONT_DRIVER)(request,result);
}

static int visible(void) { return supported; }

static int prepare_hooks(void)
{
    /* Hide only this row if the C 1.70 front lamp dispatch table differs. */
    supported=Z72_SWITCH_WORD(FRONT_SLOT)==FRONT_DRIVER &&
              Z72_SWITCH_WORD(FRONT_DRIVER-1u)==0x41f0e92du &&
              Z72_SWITCH_WORD(FRONT_DRIVER+3u)==0x78804604u;
    return 1;
}

static void install(void)
{
    u32 expected=FRONT_DRIVER;
    if (supported)
        __atomic_compare_exchange_n(&Z72_SWITCH_WORD(FRONT_SLOT),&expected,(u32)front_lamp,
                                    0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}

static u32 status(void) { return lamp_enabled() ? 0xd2u : 0xd1u; }

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],FIRST_ROW+!lamp_enabled());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 save(u32 value)
{
    if (!extension_settings_save(&config,value)) return 1;
    z72_photo_menu_refresh_status(&menu);
    return 0;
}

static u32 on(u32 a,u32 b,u32 c,u32 d) { (void)a; (void)b; (void)c; (void)d; return save(1); }
static u32 off(u32 a,u32 b,u32 c,u32 d) { (void)a; (void)b; (void)c; (void)d; return save(0); }

static const struct setup_switch_menu *prepare(u32 label,u32 *cell,u32 row,z72_open_setup_choice opener)
{
    (void)cell; (void)row;
    const z72_menu_callback actions[]={on,off};
    setup_switch_prepare(&choice,FIRST_ROW,actions,init);
    choice.title[0]=label;
    choice.title[1]=1;
    open_choice=opener;
    return &choice;
}

static const unsigned short *help(u32 language,u32 offset)
{
    (void)offset;
    static const unsigned short *const text[]={
        u"Choose Disable to keep the front lamp\n"
        u"off during the self-timer countdown.\n"
        u"AF-assist and red-eye reduction\n"
        u"are unchanged.",
        u"选择禁用后，自拍延迟期间相机\n"
        u"正面的指示灯不亮。AF 辅助照明\n"
        u"和防红眼功能不受影响。",
        u"選擇停用後，自拍延遲期間相機\n"
        u"正面的指示燈不亮。AF 輔助照明\n"
        u"和減輕紅眼功能不受影響。"
    };
    return text[language];
}

static const struct z72_feature_setup menu={
    .group=Z72_PHOTO_GROUP,.labels={u"Self-timer lamp",u"自拍指示灯",u"自拍指示燈"},
    .label_count=2,.label=help,.help=1,.open=open,.value=status,.prepare=prepare,.visible=visible
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_self_timer_lamp={
    .setup=&menu,.settings_profiles=profiles,.prepare_hooks=prepare_hooks,.install_hooks=install
};
