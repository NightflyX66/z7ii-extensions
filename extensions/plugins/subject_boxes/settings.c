/* SPDX-License-Identifier: MIT */
#include "settings.h"
#include "extension_settings.h"
#include "f2_menu.h"
#include "menu_font.h"
#include "photo_menu.h"
#include "setup_switch.h"
#include "direction_glyphs.h"

typedef z72_u32 u32;
enum { SWITCH_ROW=0x372au, DIRECTION_COUNT=4, SETTINGS_BITS=1+2*Z72_F2_BUTTONS };
_Static_assert(SETTINGS_BITS<32,"Two direction bindings fit in a settings word");
static u32 settings[2],first_direction_label;
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("WIDESEL",0x314c5357u,0);
static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;

static u32 value(u32 index) { return __atomic_load_n(&settings[index],__ATOMIC_ACQUIRE); }
static u32 direction_bit(u32 button,u32 direction)
{
    return 1u<<(1u+((direction-1u)&1u)*Z72_F2_BUTTONS+button);
}

static int valid(const u32 *words,u32 count)
{
    return count==2 && !(words[0]>>SETTINGS_BITS) && !(words[1]>>SETTINGS_BITS) && !(words[1]&1u);
}

int subject_boxes_switch_enabled(void) { return value(0)&1u; }

void subject_boxes_load_settings(void)
{
    u32 words[2]={0};
    if (extension_settings_load_record(&config,words,2,valid)!=2) return;
    for (u32 i=0;i<2;++i) __atomic_store_n(&settings[i],words[i],__ATOMIC_RELEASE);
}

static int save_word(u32 index,u32 next)
{
    u32 words[]={value(0),value(1)};
    if (words[index]==next) return 1;
    words[index]=next;
    if (!extension_settings_save_record(&config,words,2,valid)) return 0;
    __atomic_store_n(&settings[index],next,__ATOMIC_RELEASE);
    return 1;
}

static int save_direction(u32 button,u32 direction,u32 assigned)
{
    if (button>=Z72_F2_BUTTONS) return 0;
    u32 index=(direction-1u)/2u,bit=direction_bit(button,direction),old=value(index);
    return save_word(index,assigned ? old|bit : old&~bit);
}

#define DIRECTION_ACTION(name,direction) \
static u32 target_##name(u32 button) \
{ return button<Z72_F2_BUTTONS && (value((direction-1u)/2u)&direction_bit(button,direction)); } \
static int save_##name(u32 button,u32 assigned) { return save_direction(button,direction,assigned); } \
static u32 name_##name(u32 target) { (void)target; return first_direction_label+direction-1u; }
DIRECTION_ACTION(up,1u)
DIRECTION_ACTION(down,2u)
DIRECTION_ACTION(left,3u)
DIRECTION_ACTION(right,4u)
#undef DIRECTION_ACTION

static u32 direction_icon(u32 target) { (void)target;return 0xd7u; }

struct z72_f2_action subject_boxes_directions[DIRECTION_COUNT]={
    {.target=target_up,.save=save_up,.name=name_up,.icon=direction_icon,
     .direction=Z72_F2_UP_BUTTON,.next=&subject_boxes_directions[1]},
    {.target=target_down,.save=save_down,.name=name_down,.icon=direction_icon,
     .direction=Z72_F2_DOWN_BUTTON,.next=&subject_boxes_directions[2]},
    {.target=target_left,.save=save_left,.name=name_left,.icon=direction_icon,
     .direction=Z72_F2_LEFT_BUTTON,.next=&subject_boxes_directions[3]},
    {.target=target_right,.save=save_right,.name=name_right,.icon=direction_icon,
     .direction=Z72_F2_RIGHT_BUTTON}
};

static const unsigned short *direction_label(u32 language,u32 offset)
{
    static const unsigned short *const labels[][DIRECTION_COUNT]={
        {u"Direction key (up)",u"Direction key (down)",u"Direction key (left)",u"Direction key (right)"},
        {u"方向键（上）",u"方向键（下）",u"方向键（左）",u"方向键（右）"},
        {u"方向鍵（上）",u"方向鍵（下）",u"方向鍵（左）",u"方向鍵（右）"}
    };
    return labels[language][offset];
}

static void bind_directions(u32 label,u32 icon)
{
    (void)icon;
    first_direction_label=label;
    for (u32 i=0;i<DIRECTION_COUNT;++i) subject_boxes_directions[i].title=label+i;
}

const struct z72_menu_resources subject_boxes_resources={
    .labels=DIRECTION_COUNT,.label=direction_label,.bind=bind_directions
};

static u32 status(void) { return subject_boxes_switch_enabled() ? 0xd2u : 0xd1u; }

static void init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],SWITCH_ROW+!subject_boxes_switch_enabled());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static u32 save(u32 enabled)
{
    if (!save_word(0,(value(0)&~1u)|enabled)) return 1;
    z72_photo_menu_refresh_status(&subject_boxes_menu);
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
    (void)status_cell; (void)row;
    const z72_menu_callback actions[]={on,off};
    setup_switch_prepare(&choice,SWITCH_ROW,actions,init);
    choice.title[0]=label;
    choice.title[1]=1;
    open_choice=opener;
    return &choice;
}

/* C 1.70 lacks 键. Reuse the stock outlines for the other characters. */
static const struct z72_menu_glyph direction_glyphs[]={
    {0x0000,207,0x109f3a34u},
    {0x4e0a,70,0x10a1857bu},
    {0x4e0b,88,0x10a20a69u},
    {0x53f3,167,0x10a26cc1u},
    {0x5411,156,0x10a21b40u},
    {0x5de6,177,0x10a2d0c5u},
    {0x65b9,187,0x10a01586u},
    {0x9375,720,0x109c7921u},
    {0x952e,sizeof(direction_u952e),(u32)direction_u952e},
    {0xff08,104,0x109f5c06u},
    {0xff09,103,0x109f5c6eu}
};
/* The four resource labels follow the subject switching setup label. */
static const unsigned short direction_font_labels[]={1,2,3,4};
static const struct z72_menu_font direction_font={
    direction_glyphs,sizeof(direction_glyphs)/sizeof(*direction_glyphs),
    direction_font_labels,DIRECTION_COUNT
};

const struct z72_feature_setup subject_boxes_menu={
    .group=Z72_PHOTO_GROUP,.labels={u"Wide-area subject switching",u"宽区域主体切换",u"寬區域主體切換"},
    .open=open,.value=status,.prepare=prepare,.menu_font=&direction_font
};
