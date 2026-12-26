/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "menu_font.h"
#include "diagnostics.h"
#include "flexible.h"
#include "i_menu.h"
#include "photo_capture_state.h"
#include "color_publisher.h"
#include "display_state.h"
#include "../live_lut/full_master.h"

/* C 1.70 photo carousel. B and L pages reuse the five stock card widgets. The
 * profile index stays in the module and is never passed to a native setter. */
#define CLOUD_PC_APP 0xb1823b30u
#define CLOUD_PC_STATE 0xb1823aecu
#define CLOUD_PC_PENDING 0xb20316d4u
#define CLOUD_PC_OPEN 0x10590563u
#define CLOUD_PC_CLOSE 0x1059079du
#define CLOUD_PC_EVENT 0x10591763u
#define CLOUD_PC_ARROW 0x1058fa1fu
#define CLOUD_PC_DRAG 0x10590279u
#define CLOUD_PC_DRAG_SLOT 0xb181c544u
#define CLOUD_I_APP 0xb1821a08u
#define CLOUD_I_STATE 0xb1821964u
/* Native dynamic text slots used by the Picture Control tile and carousel. */
#define CLOUD_I_TEXT 88u
#define CLOUD_PAGE_TEXT 89u
#define CLOUD_I_WHEEL_SCENE 0xb202f644u
#define CLOUD_I_WHEEL_SCENE_SLOT 0xb1823aacu
#define CLOUD_I_WHEEL_MODEL 0xb202ee24u
#define CLOUD_I_WHEEL_ICONS 0xb20983a0u
#define CLOUD_I_WHEEL_SLOTS 0xb2031518u
#define CLOUD_I_WHEEL_STOCK_BASES 28u
#define CLOUD_SHORTCUT_SCENE 0xb2030cccu
#define CLOUD_SHORTCUT_MODEL 0xb2030654u
#define CLOUD_SHORTCUT_TITLE 0xb2030640u
#define CLOUD_SHORTCUT_NATIVE_TITLE 0x1058884bu
#define CLOUD_SHORTCUT_GUI 0xb18233bcu
#define CLOUD_SHORTCUT_STOCK_COUNT 0xb1823ae4u
#define CLOUD_SHORTCUT_STOCK_POSITION 0xb1823ae8u
#define CLOUD_F2_INFO_SCENE 0xb202e9b0u
#define CLOUD_F2_OVERLAY_SCENE 0xb18238e4u
#define CLOUD_PC_CARDS 5u
#define CLOUD_PC_NATIVE_ROWS 37u
#define CLOUD_PAGE_WIDGET 0x8050u

static u32 cloud_browse,cloud_page_first,cloud_picker_active;
static unsigned short cloud_native_start[2],cloud_native_focus[2];

static u32 cloud_photo_picker(void)
{
    /* Photo and movie share the carousel and can report the same page state. */
    return cloud_photo_mode() && CLOUD_BYTE(CLOUD_PC_STATE+5)==1 &&
           !CLOUD_BYTE(CLOUD_PC_STATE+6) && CLOUD_BYTE(CLOUD_PC_STATE+7)!=2;
}

static u32 cloud_view(void)
{
    return FN(0x10591911u,u32,void)();
}

static u32 cloud_widget(u32 view,u32 id)
{
    return FN(0x10635cefu,u32,u32,u32)(id,WORD(view+0xc));
}

static u32 cloud_card(u32 view,u32 index)
{
    return FN(0x10634623u,u32,u32,u32,u32)(WORD(view+0x24),1,index);
}

static u32 cloud_view_ready(u32 view)
{
    if(!view || !WORD(view+0xc) || !WORD(view+0x24))
        return 0;
    u32 layout=WORD(view+0x28);
    if(!layout || CLOUD_HALF(layout+0x14)!=CLOUD_PC_NATIVE_ROWS || CLOUD_HALF(layout+0x16)!=CLOUD_PC_CARDS)
        return 0;
    for(u32 i=0;i<CLOUD_PC_CARDS;++i) {
        u32 card=cloud_card(view,i);
        if(!card || CLOUD_HALF(card)!=0x8000u+i || WORD(card+8)!=0x8cu+i)
            return 0;
    }
    return 1;
}

static u32 cloud_b_edge(u32 view,int direction,u32 page_step)
{
    if(!view || !cloud_profile_count)
        return 0;
    u32 layout=WORD(view+0x28);
    if(!layout || CLOUD_HALF(layout+0x14)!=CLOUD_PC_NATIVE_ROWS || !CLOUD_HALF(view+0x14))
        return 0;
    u32 first=CLOUD_HALF(view+0x18);
    u32 focus=first+CLOUD_HALF(view+0x16);
    u32 position=page_step ? first : focus;
    if(position>=CLOUD_PC_NATIVE_ROWS)
        return 0;
    u32 mode=page_step ? 0x10002u : 2u;
    u32 steps=page_step && direction>0 ? CLOUD_PC_CARDS : 1u;
    /* The native step skips unselectable rows and wraps at the ends. */
    for(u32 i=0;i<steps;++i) {
        u32 next=FN(0x10638a19u,u32,u32,u32,u32,u32,int)(view,mode,CLOUD_PC_NATIVE_ROWS,position,direction);
        if(direction<0 ? next>=position : next<=position)
            return direction<0 ? cloud_profile_count : 1u;
        position=next;
    }
    return 0;
}

static char *cloud_number(char *label,u32 index)
{
    if(index>=10)
        *label++=(char)('0'+index/10);
    *label++=(char)('0'+index%10);
    *label=0;
    return label;
}

char *cloud_slot_label(char *label,u32 index)
{
    u32 lut=cloud_lut_slot(index);
    if(lut) {
        *label++='L';
        if(lut<10u) *label++='0';
        return cloud_number(label,lut);
    }
    *label++='B';
    *label++='-';
    return cloud_number(label,cloud_profile_number(index));
}

/* C 1.70 Picture Control HUD. Each base has a normal and an edited
 * glyph, with separate foreground and outline bitmaps. */
static const struct z72_inline_site cloud_picture_hud_site={
    .site=0x10525c7eu,.original=0xfe3df7fdu,.continuation=0x48b4bdf8u,.island=0x100ffe28u
};
enum { CLOUD_HUD_WIDGET=26u, CLOUD_HUD_DESCRIPTOR=0xb181f51cu, CLOUD_HUD_CONTROL=0xb181f45cu,
       CLOUD_HUD_UPDATE=0x10525c01u, CLOUD_HUD_IMAGES=0x1094a6f6u, CLOUD_HUD_OUTLINES=0x1094a7aeu };
static u32 cloud_picture_hud_ready;

static void cloud_picture_hud_draw(u32 widget,u32 foreground,u32 outline,u32 image,u32 shadow)
{
    FN(0x105238fdu,void,u32,u32,u32,u32,u32)(widget,foreground,outline,image,shadow);
    if(widget!=CLOUD_HUD_WIDGET || foreground!=1 || outline ||
       cloud_browse || !z72_color_photo_ready() ||
       !WORD(0xb20287b4u+CLOUD_PAGE_TEXT*12u+4u))
        return;
    u32 index=cloud_selected_profile();
    if(!index) return;
    u32 offset=4u*cloud_native_base(index);
    if(image==CLOUD_HALF(CLOUD_HUD_IMAGES+offset+2u)) offset+=2u;
    if(image!=CLOUD_HALF(CLOUD_HUD_IMAGES+offset) || shadow!=CLOUD_HALF(CLOUD_HUD_OUTLINES+offset))
        return;
    u32 object=WORD(CLOUD_HUD_CONTROL+0x54u);
    if(!CLOUD_BYTE(CLOUD_HUD_CONTROL+0x31u) || !z72_style_ram(object,0x120) || !WORD(object+0x28))
        return;
    char label[5];
    cloud_slot_label(label,index);
    /* The carousel and live HUD are exclusive. Borrow its backed text
     * slot for this native text update, then restore the layout byte. */
    volatile unsigned char *slot=(void *)(CLOUD_HUD_CONTROL+0x5cu);
    unsigned char original=*slot;
    *slot=CLOUD_PAGE_TEXT;
    u32 palette=CLOUD_BYTE(0xb181da91u)==2 ? 0x2f8u : 1u;
    FN(0x10523b8du,void,u32,u32,u32,const char *,u32)(2,widget,foreground,label,palette);
    *slot=original;
    FN(0x1052278du,void,u32,u32,u32)(widget,outline,0x2edu);
}

static void cloud_picture_hud_refresh(void)
{
    static u32 previous,output;
    if(!__atomic_load_n(&cloud_picture_hud_ready,__ATOMIC_ACQUIRE) || !z72_color_photo_ready())
        return;
    u32 current=cloud_selected_profile();
    u32 target=z72_active_photo_output();
    if(!target || z72_display_work_pending()) return;
    if((current!=previous || target!=output) && (current || previous))
        FN(CLOUD_HUD_UPDATE,void,void)();
    previous=current;
    output=target;
}

static void cloud_widget_content(u32 widget,u32 slot,u32 kind)
{
    if(WORD(widget+0xc)==kind) {
        FN(0x106361c9u,u32,u32,u32,u32)(widget,slot,kind);
    } else {
        FN(0x1063636du,void,u32)(widget);
        WORD(widget+0x44)=1;
        WORD(widget+8)=slot;
        WORD(widget+0xc)=kind;
        FN(0x10636369u,void,u32)(widget);
    }
}

static void cloud_draw_title(u32 view,const char *title)
{
    u32 widget=cloud_widget(view,0x8001u);
    if(widget) {
        FN(0x10636a07u,void,const char *,u32,u32)(title,0xc8,0x2a);
        cloud_widget_content(widget,0xc8,2);
    }
}

/* Ordinary widgets stay owned by the native view manager even while detached
 * from its drawing list. The stock close path releases the whole pool. */
static u32 cloud_managed_widget(u32 manager,u32 id)
{
    u32 table=WORD(manager+8),count=CLOUD_HALF(manager+4);
    for(u32 i=0;i<count;++i) {
        u32 widget=WORD(table+4*i);
        if(widget && WORD(widget)==id)
            return widget;
    }
    return 0;
}

static void cloud_page_indicator(u32 view,u32 page)
{
    u32 root=WORD(view+0xc),manager=WORD(view+0x24);
    u32 widget=cloud_widget(view,CLOUD_PAGE_WIDGET);
    if(page) {
        if(!WORD(0xb20287b4u+CLOUD_PAGE_TEXT*12u+4u))
            return;
        char label[6];
        char *end=cloud_number(label,page);
        *end++='/';
        cloud_number(end,(cloud_profile_count+CLOUD_PC_CARDS-1u)/CLOUD_PC_CARDS);
        FN(0x10636a07u,void,const char *,u32,u32)(label,CLOUD_PAGE_TEXT,11);
        if(!widget) {
            widget=cloud_managed_widget(manager,CLOUD_PAGE_WIDGET);
            if(!widget) {
                u32 left=cloud_widget(view,0x800fu),right=cloud_widget(view,0x8010u);
                u32 slot=FN(0x106345fbu,u32,u32,u32)(manager,0);
                if(!left || !right || slot>=CLOUD_HALF(manager+4))
                    return;
                unsigned short center=(CLOUD_HALF(left+0x10)+CLOUD_HALF(right+0x14))/2u;
                unsigned short y=CLOUD_HALF(left+0x16);
                unsigned short rect[8]={center-100u,y,center+100u,y+34u,
                                        center-100u,y,center+100u,y+34u};
                widget=FN(0x10634623u,u32,u32,u32,u32)(manager,0,slot);
                if(!widget)
                    return;
                FN(0x1059204fu,void,u32,u32,const unsigned short *,u32)(
                    widget,CLOUD_PAGE_TEXT,rect,CLOUD_PAGE_WIDGET);
            }
            FN(0x10635cebu,u32,u32,u32)(root,widget);
        }
        cloud_widget_content(widget,CLOUD_PAGE_TEXT,2);
    } else if(widget) {
        FN(0x10635cf3u,u32,u32,u32)(root,widget);
    } else {
        return;
    }
    u32 dots=WORD(CLOUD_PC_STATE+0x30);
    for(u32 i=0;i<dots && i<8;++i) {
        u32 id=0x8011u+i;
        u32 dot=cloud_widget(view,id);
        if(page && dot) {
            FN(0x10635cf3u,u32,u32,u32)(root,dot);
        } else if(!page && !dot) {
            dot=cloud_managed_widget(manager,id);
            if(dot)
                FN(0x10635cebu,u32,u32,u32)(root,dot);
        }
    }
}

static u32 cloud_child_attached(u32 parent,u32 child)
{
    return FN(0x1034fc39u,u32,u32,u32,u32)(parent+0xec,child,0)!=0;
}

static struct cloud_i_tile {
    u32 icon,painter,index;
    u32 text[0x120/4];
} cloud_i_tiles[2];

static unsigned short cloud_i_wheel_icons[CLOUD_PC_NATIVE_ROWS+CLOUD_PROFILE_CAPACITY];
static u32 cloud_i_wheel_stock,cloud_i_wheel_position;
static u32 cloud_i_wheel_dirty,cloud_i_wheel_changed_at;
static unsigned short cloud_shortcut_icons[CLOUD_PC_NATIVE_ROWS+CLOUD_PROFILE_CAPACITY];
static u32 cloud_shortcut_stock,cloud_shortcut_position,cloud_shortcut_pending;
static int cloud_shortcut_opening;
static u32 cloud_shortcut_hooks;

struct cloud_f2_view {
    u32 scene,model,slots,title;
};
static const struct cloud_f2_view cloud_f2_info={
    CLOUD_F2_INFO_SCENE,0xb202e744u,0xb202e9c8u,0x104e4c4bu
};
static const struct cloud_f2_view cloud_f2_overlay={
    CLOUD_F2_OVERLAY_SCENE,0xb2030dd8u,0xb2030fdeu,0x104ed427u
};
static const struct cloud_f2_view *cloud_f2_bound;
static unsigned short cloud_f2_icons[CLOUD_PC_NATIVE_ROWS+CLOUD_PROFILE_CAPACITY];
static unsigned short cloud_f2_slots[CLOUD_PC_NATIVE_ROWS-CLOUD_I_WHEEL_STOCK_BASES];
static u32 cloud_f2_stock,cloud_f2_position,cloud_f2_native_position;
static int cloud_f2_title_pending;
/* High half: scene generation, odd while bound. Low half: signed detents. */
static u32 cloud_f2_input;
enum { CLOUD_HOOK_LEGACY=1, CLOUD_HOOK_INFO=2, CLOUD_HOOK_OVERLAY=4,
       CLOUD_HOOK_DRAW=8, CLOUD_HOOK_WORKER=16 };

/* Both shortcut GUI key routes call this dial dispatcher. The separate
 * property worker can also advance 0x525 for the same held control. */
static const struct z72_inline_site cloud_shortcut_key_site={
    .site=0x10604cdcu,.original=0x43f8e92du,.continuation=0x461e2841u,.island=0x100fff90u
};
static const struct z72_inline_site cloud_shortcut_worker_site={
    .site=0x102a5594u,.original=0x4ff0e92du,.continuation=0x4606460fu,.island=0x100fff98u
};
static const struct z72_inline_site cloud_f2_draw_site={
    .site=0x1058b900u,.original=0xfd03f7ffu,.continuation=0xbd704630u,.island=0x100fff88u
};
static const struct z72_inline_site cloud_f2_info_site={
    .site=0x104e2806u,.original=0x43f0e92du,.continuation=0x2124b089u,.island=0x100fff80u
};
static const struct z72_inline_site cloud_f2_overlay_site={
    .site=0x104eb9e2u,.original=0x5ff0e92du,.continuation=0x20052700u,.island=0x100fff78u
};

static u32 cloud_i_draw(u32 widget,u32 predicate);

u32 cloud_i_wheel_active(void)
{
    return CLOUD_BYTE(CLOUD_I_STATE)==2 && WORD(CLOUD_I_WHEEL_SCENE_SLOT)==CLOUD_I_WHEEL_SCENE &&
           WORD(CLOUD_I_WHEEL_MODEL+0x14)==(u32)cloud_i_wheel_icons;
}

static u32 cloud_i_reset(struct cloud_i_tile *tile)
{
    u32 icon=tile->icon;
    if(!icon)
        return 0;
    if(WORD(icon+0x4c)==(u32)cloud_i_draw) {
        WORD(icon+0x4c)=tile->painter;
        WORD(icon+0x44)=1;
    }
    FN(0x1063636du,void,u32 *)(tile->text);
    tile->icon=0;
    return 1;
}

static u32 cloud_i_draw(u32 widget,u32 predicate)
{
    for(u32 plane=0;plane<2;++plane) {
        struct cloud_i_tile *tile=&cloud_i_tiles[plane];
        if(tile->icon!=widget)
            continue;
        if(!WORD(widget+0x28) || cloud_browse ||
           cloud_requested_profile()!=tile->index)
            return FN(tile->painter,u32,u32,u32)(widget,predicate);
        /* Draw in the native icon's pass with its current focus palette. */
        u32 *text=tile->text;
        z72_style_copy(text+0x34/4,(const void *)(widget+0x34),16);
        text[0x44/4]=1;
        return FN(0x10650bd1u,u32,u32 *,u32)(text,predicate);
    }
    return 0;
}

static u32 cloud_i_apply(u32 root,struct cloud_i_tile *tile,u32 record,u32 index)
{
    u32 parent=WORD(record),icon=WORD(record+8);
    if(!z72_style_ram(parent,0x100) || !z72_style_ram(icon,0x100) ||
       WORD(parent+0x48)!=root || WORD(icon+0x48)!=parent ||
       FN(0x10635cefu,u32,u32,u32)(WORD(parent),root)!=parent ||
       !cloud_child_attached(parent,icon))
        return cloud_i_reset(tile);
    u32 painter=WORD(icon+0x4c),left=WORD(icon+0x10),right=WORD(icon+0x14);
    if(icon==tile->icon && painter==(u32)cloud_i_draw && index==tile->index &&
       left==tile->text[0x98/4] && right==tile->text[0x9c/4])
        return 0;
    cloud_i_reset(tile);
    painter=WORD(icon+0x4c);
    if(!painter || painter==(u32)cloud_i_draw)
        return 0;
    char label[5];
    cloud_slot_label(label,index);
    FN(0x10636a07u,void,const char *,u32,u32)(label,CLOUD_I_TEXT,4);
    u32 *text=tile->text;
    FN(0x10361035u,void,void *,u32)(text,sizeof(tile->text));
    text[2]=CLOUD_I_TEXT;
    text[3]=2;
    text[4]=text[0x98/4]=left;
    text[5]=text[0x9c/4]=right;
    text[0x28/4]=text[0x2c/4]=1;
    text[0x48/4]=parent;
    FN(0x10636369u,void,u32 *)(text);
    FN(0x1065109bu,u32,u32 *,u32)(text,1);
    tile->icon=icon;
    tile->painter=painter;
    tile->index=index;
    WORD(icon+0x4c)=(u32)cloud_i_draw;
    WORD(icon+0x44)=WORD(parent+0x44)=1;
    return 1;
}

static void cloud_i_refresh(void)
{
    if(!cloud_photo_mode())
        return;
    u32 app=CLOUD_BYTE(0xb1821b18u),state=CLOUD_BYTE(CLOUD_I_STATE);
    u32 variant=CLOUD_BYTE(CLOUD_I_STATE+1);
    if((app!=3 && app!=4) || WORD(0xb202f728u+app*4)!=CLOUD_I_APP ||
       (state!=3 && !cloud_i_wheel_active() && (state!=0 || (variant!=0 && variant!=0x31))))
        return;
    u32 root=FN(0x1060d027u,u32,void)();
    if(!root)
        return;
    u32 plane=root==WORD(0xb18242ecu);
    struct cloud_i_tile *tile=&cloud_i_tiles[plane];
    u32 index=cloud_browse ? 0 : cloud_requested_profile();
    u32 changed=0;
    if(index && index==cloud_confirmed && WORD(0xb20287b4u+CLOUD_I_TEXT*12u+4u)) {
        for(u32 i=0;i<12;++i)
            if(FN(0x10604c3bu,u32,u32)(i)==0x15u) {
                changed=cloud_i_apply(root,tile,(plane ? 0xb2097a10u : 0xb20970b0u)+200*i,index);
                break;
            }
    } else {
        changed=cloud_i_reset(tile);
    }
    if(changed)
        FN(0x10635cf7u,void,u32,u32)(root,0x106355dbu);
}

static void cloud_wheel_label(char label[27],u32 index)
{
    char *end=cloud_slot_label(label,index);
    *end++=' ';
    const char *name=cloud_catalog->profiles[index-1].native.name;
    for(u32 i=0;i<sizeof(cloud_catalog->profiles[0].native.name) && name[i];++i)
        *end++=name[i];
    *end=0;
}

static void cloud_i_wheel_title(u32 position,u32 unused)
{
    (void)unused;
    if(position<cloud_i_wheel_stock) {
        FN(0x105c3e97u,void,u32)(position);
        return;
    }
    u32 index=position-cloud_i_wheel_stock+1;
    if(!cloud_photo_mode() || index>cloud_profile_count)
        return;
    char label[27];
    cloud_wheel_label(label,index);

    /* Use the native named-C title painter for the current B preset. */
    for(u32 plane=0;plane<2;++plane) {
        FN(0x1058c215u,void,u32)(plane*2);
        u32 root=FN(0x1058c209u,u32,void)();
        if(root) {
            FN(0x105c3e4fu,void,const char *,u32,u32,u32)(
                label,CLOUD_BYTE(0xb1821ac0u+5*plane),plane ? 0x2f4u : 0x2edu,root);
            if(FN(0x10631947u,u32,void)()==(plane ? 4u : 1u) ||
               (!plane && FN(0x105c180fu,u32,void)()))
                FN(0x10635cf7u,void,u32,u32)(root,0x106355dbu);
        }
    }
    FN(0x1058c215u,void,u32)(0);
}

static void cloud_save_current(void)
{
    if(cloud_save_selection(cloud_confirmed)) return;
    cloud_confirmed=cloud_catalog_match();
    cloud_restore_pending=cloud_confirmed ? CLOUD_RESTORE_NEW : CLOUD_RESTORE_DONE;
    cloud_preview(cloud_confirmed);
}

static void cloud_i_wheel_save(void)
{
    if(cloud_i_wheel_dirty && cloud_photo_mode()) {
        cloud_save_current();
        cloud_i_wheel_dirty=0;
    }
}

static void cloud_wheel_select(u32 position,u32 stock,u32 slots)
{
    u32 index=position<stock ? 0 : position-stock+1;
    if(!index) {
        u32 slot=position<CLOUD_I_WHEEL_STOCK_BASES ? position :
                 CLOUD_HALF(slots+2*(position-CLOUD_I_WHEEL_STOCK_BASES));
        FN(0x1063c7e1u,u32,u32,u32)(0x525u,slot);
    }
    cloud_confirmed=index;
    cloud_preview(index);
    cloud_restore_pending=index ? CLOUD_RESTORE_WAITING : CLOUD_RESTORE_DONE;
    cloud_restore_last_attempt=FN(0x1062e59du,u32,void)();
}

static u32 cloud_i_wheel_step(u32 key,u32 steps)
{
    u32 count=cloud_i_wheel_stock+cloud_profile_count;
    while(steps>=count)
        steps-=count;
    if(!steps)
        return 0;
    u32 forward=key==0x42u || key==0x43u;
    u32 next=cloud_i_wheel_position+(forward ? steps : count-steps);
    if(next>=count)
        next-=count;
    cloud_wheel_select(next,cloud_i_wheel_stock,CLOUD_I_WHEEL_SLOTS);
    cloud_i_wheel_changed_at=cloud_restore_last_attempt;
    cloud_i_wheel_dirty=1;
    cloud_i_wheel_position=next;

    for(u32 i=0;i<steps;++i)
        FN(0x1058be99u,void,u32)(key);
    FN(0x1058b30bu,void,void)();
    cloud_i_wheel_title(next,0);
    cloud_i_refresh();
    return 1;
}

static int cloud_shortcut_active(void)
{
    return WORD(CLOUD_I_WHEEL_SCENE_SLOT)==CLOUD_SHORTCUT_SCENE && WORD(CLOUD_SHORTCUT_GUI+0x18) &&
           WORD(CLOUD_SHORTCUT_SCENE+0x10)==CLOUD_SHORTCUT_MODEL &&
           __atomic_load_n(&WORD(CLOUD_SHORTCUT_MODEL+0x14),__ATOMIC_ACQUIRE)==(u32)cloud_shortcut_icons;
}

int cloud_shortcut_owns_lock(void)
{
    return cloud_shortcut_opening || cloud_shortcut_active();
}

static void cloud_shortcut_title(u32 position,u32 unused)
{
    (void)position;
    (void)unused;
    if(cloud_shortcut_position<cloud_shortcut_stock) {
        FN(CLOUD_SHORTCUT_NATIVE_TITLE,void,u32)(cloud_shortcut_position);
        return;
    }
    u32 root=FN(0x1058c209u,u32,void)();
    if(!root) return;
    char label[27];
    u32 text[0x98/4]={0};
    u32 layout=CLOUD_SHORTCUT_GUI+0xd2u;
    u32 slot=CLOUD_BYTE(layout),font=CLOUD_BYTE(layout+4u);
    cloud_wheel_label(label,cloud_shortcut_position-cloud_shortcut_stock+1);
    FN(0x10587e9du,void,u32)(root);
    FN(0x10636a07u,void,const char *,u32,u32)(label,slot,font);
    text[0x18/4]=FN(0x10636aedu,u32,u32)(font);
    text[0x28/4]=1;
    text[0x38/4]=FN(0x1058a5d5u,u32,void)();
    text[0x3c/4]=0x1000;
    text[0x40/4]=0x2ed;
    text[0x44/4]=1;
    FN(0x10587a1fu,void,u32,u32,u32 *,u32)(CLOUD_HALF(layout+2u),slot,text,root);
    FN(0x10635cf7u,void,u32,u32)(root,0x106355dbu);
}

static int cloud_shortcut_open(void)
{
    u32 stock=WORD(CLOUD_SHORTCUT_MODEL),position=WORD(CLOUD_SHORTCUT_MODEL+8u);
    if(WORD(CLOUD_SHORTCUT_TITLE)!=CLOUD_SHORTCUT_NATIVE_TITLE ||
       WORD(CLOUD_SHORTCUT_MODEL+0x14)!=CLOUD_I_WHEEL_ICONS ||
       stock!=WORD(CLOUD_SHORTCUT_STOCK_COUNT) || stock<CLOUD_I_WHEEL_STOCK_BASES ||
       stock>CLOUD_PC_NATIVE_ROWS || position>=stock)
        return 0;
    /* The native shortcut takes 0x5f before opening its dial scene. */
    cloud_shortcut_opening=1;
    cloud_ensure_catalog();
    cloud_shortcut_opening=0;
    if(!cloud_profile_count) return 0;
    u32 index=cloud_requested_profile();
    if(!index && cloud_restore_pending) index=cloud_confirmed;
    cloud_shortcut_stock=stock;
    cloud_shortcut_position=index ? stock+index-1 : position;
    for(u32 i=0;i<stock;++i)
        cloud_shortcut_icons[i]=CLOUD_HALF(CLOUD_I_WHEEL_ICONS+2*i);
    for(u32 i=0;i<cloud_profile_count;++i)
        cloud_shortcut_icons[stock+i]=cloud_shortcut_icons[cloud_native_base(i+1)];
    WORD(CLOUD_SHORTCUT_MODEL)=stock+cloud_profile_count;
    WORD(CLOUD_SHORTCUT_MODEL+8u)=cloud_shortcut_position;
    WORD(CLOUD_SHORTCUT_TITLE)=(u32)cloud_shortcut_title;
    __atomic_store_n(&WORD(CLOUD_SHORTCUT_MODEL+0x14),(u32)cloud_shortcut_icons,__ATOMIC_RELEASE);
    FN(0x1058b8c7u,void,u32)(CLOUD_SHORTCUT_SCENE);
    return 1;
}

static const struct cloud_f2_view *cloud_f2_visible(void)
{
    const struct cloud_f2_view *view;
    switch(WORD(CLOUD_I_WHEEL_SCENE_SLOT)) {
    case CLOUD_F2_INFO_SCENE: {
        u32 mode=CLOUD_BYTE(0xb18216d5u);
        if(mode!=8 && mode!=16) return 0;
        view=&cloud_f2_info;
        break;
    }
    case CLOUD_F2_OVERLAY_SCENE:
        if(CLOUD_BYTE(0xb18235d4u)!=9) return 0;
        view=&cloud_f2_overlay;
        break;
    default:
        return 0;
    }
    return WORD(view->scene+0x10)==view->model ? view : 0;
}

static int cloud_f2_current(const struct cloud_f2_view *view)
{
    u32 app=CLOUD_BYTE(0xb1821b18u);
    return view==&cloud_f2_info ? app==9 : app==0x18 || app==0x1a;
}

static int cloud_f2_select(int steps)
{
    if(!steps || !cloud_photo_mode()) return 0;
    u32 count=cloud_f2_stock+cloud_profile_count;
    u32 moves=steps<0 ? (u32)-steps : (u32)steps;
    while(moves>=count) moves-=count;
    if(!moves) return 0;
    u32 position=cloud_f2_position+(steps>0 ? moves : count-moves);
    if(position>=count) position-=count;
    cloud_f2_position=position;
    if(position<cloud_f2_stock) cloud_f2_native_position=position;
    cloud_wheel_select(position,cloud_f2_stock,(u32)cloud_f2_slots);
    cloud_shortcut_pending=1;
    return (int)moves;
}

static void cloud_f2_close(void)
{
    const struct cloud_f2_view *view=cloud_f2_bound;
    if(!view) return;
    u32 input=__atomic_load_n(&cloud_f2_input,__ATOMIC_RELAXED);
    input=__atomic_exchange_n(&cloud_f2_input,(input&0xffff0000u)+0x10000u,__ATOMIC_ACQ_REL);
    cloud_f2_select((short)input);
    if(WORD(view->model+0x14)==(u32)cloud_f2_icons) {
        WORD(view->model)=cloud_f2_stock;
        WORD(view->model+8u)=cloud_f2_native_position;
        WORD(view->model+0x14)=CLOUD_I_WHEEL_ICONS;
    }
    cloud_f2_bound=0;
}

static void cloud_f2_request_update(void)
{
    /* GuiMnu handles 0x1b by calling the active application's update slot. */
    FN(0x104bd99fu,void,u32,u32)(0x1bu,0);
    FN(0x10634089u,void,u32,u32)(FN(0x10634031u,u32,void)(),0x80u);
}

static void cloud_f2_draw(void)
{
    const struct cloud_f2_view *view=cloud_f2_visible();
    if(view && cloud_picker_ready() && cloud_photo_mode() &&
       (cloud_shortcut_hooks&(view==&cloud_f2_info ? CLOUD_HOOK_INFO : CLOUD_HOOK_OVERLAY)) &&
       WORD(view->model+0x14)==CLOUD_I_WHEEL_ICONS &&
       (FN(0x1063c7d5u,u32,u32)(0x168cu)!=1u || FN(0x1063c7d5u,u32,u32)(0xc1fu)==1u)) {
        u32 stock=WORD(view->model),position=WORD(view->model+8u);
        if(stock>=CLOUD_I_WHEEL_STOCK_BASES && stock<=CLOUD_PC_NATIVE_ROWS && position<stock) {
            cloud_f2_close();
            cloud_ensure_catalog();
            if(cloud_profile_count) {
                u32 index=cloud_requested_profile();
                if(!index && cloud_restore_pending) index=cloud_confirmed;
                cloud_f2_stock=stock;
                cloud_f2_native_position=position;
                cloud_f2_position=index ? stock+index-1 : position;
                for(u32 i=0;i<stock;++i)
                    cloud_f2_icons[i]=CLOUD_HALF(CLOUD_I_WHEEL_ICONS+2*i);
                for(u32 i=0;i<stock-CLOUD_I_WHEEL_STOCK_BASES;++i)
                    cloud_f2_slots[i]=CLOUD_HALF(view->slots+2*i);
                for(u32 i=0;i<cloud_profile_count;++i)
                    cloud_f2_icons[stock+i]=cloud_f2_icons[cloud_native_base(i+1)];
                WORD(view->model)=stock+cloud_profile_count;
                WORD(view->model+8u)=cloud_f2_position;
                WORD(view->model+0x14)=(u32)cloud_f2_icons;
                cloud_f2_bound=view;
                cloud_f2_title_pending=index!=0;
                __atomic_fetch_add(&cloud_f2_input,0x10000u,__ATOMIC_RELEASE);
                if(cloud_f2_title_pending) cloud_f2_request_update();
            }
        }
    }
    FN(0x1058b30bu,void,void)();
}

static int cloud_f2_update(const struct cloud_f2_view *view)
{
    if(cloud_f2_bound!=view || cloud_f2_visible()!=view ||
       WORD(view->model+0x14)!=(u32)cloud_f2_icons || !cloud_photo_mode()) return 0;
    int steps=(short)__atomic_fetch_and(&cloud_f2_input,0xffff0000u,__ATOMIC_ACQ_REL);
    int moves=cloud_f2_select(steps);
    if(moves) {
        for(int i=0;i<moves;++i)
            FN(0x1058be99u,void,u32)(steps>0 ? 0x42u : 0x41u);
        FN(0x1058b30bu,void,void)();
    }
    if(moves || cloud_f2_title_pending) {
        cloud_f2_title_pending=0;
        if(cloud_f2_position<cloud_f2_stock) {
            FN(view->title,void,u32)(cloud_f2_position);
        } else {
            char label[27];
            cloud_wheel_label(label,cloud_f2_position-cloud_f2_stock+1);
            if(view==&cloud_f2_info) FN(0x104e2f25u,void,u32,const char *)(1,label);
            else FN(0x104eada5u,void,const char *)(label);
        }
    }
    return 1;
}

__attribute__((naked,noinline,aligned(4)))
static void cloud_f2_info_original(void)
{
    __asm__ volatile("push.w {r4-r9,lr}\n ldr.w pc,[pc,#0]\n .word 0x104e280b");
}

__attribute__((naked,noinline,aligned(4)))
static void cloud_f2_overlay_original(void)
{
    __asm__ volatile("push.w {r4-r12,lr}\n ldr.w pc,[pc,#0]\n .word 0x104eb9e7");
}

static void cloud_f2_info_update(void)
{
    if(!cloud_f2_update(&cloud_f2_info)) cloud_f2_info_original();
}

static void cloud_f2_overlay_update(void)
{
    if(!cloud_f2_update(&cloud_f2_overlay)) cloud_f2_overlay_original();
}

void cloud_shortcut_save(void)
{
    if(cloud_f2_bound && (!cloud_f2_current(cloud_f2_bound) || cloud_f2_visible()!=cloud_f2_bound))
        cloud_f2_close();
    if(cloud_shortcut_active()) return;
    if(WORD(CLOUD_SHORTCUT_MODEL+0x14)==(u32)cloud_shortcut_icons) {
        WORD(CLOUD_SHORTCUT_MODEL)=cloud_shortcut_stock;
        WORD(CLOUD_SHORTCUT_MODEL+8u)=WORD(CLOUD_SHORTCUT_STOCK_POSITION);
        __atomic_store_n(&WORD(CLOUD_SHORTCUT_MODEL+0x14),CLOUD_I_WHEEL_ICONS,__ATOMIC_RELEASE);
        if(WORD(CLOUD_SHORTCUT_TITLE)==(u32)cloud_shortcut_title)
            WORD(CLOUD_SHORTCUT_TITLE)=CLOUD_SHORTCUT_NATIVE_TITLE;
    }
    if(cloud_shortcut_pending) {
        cloud_save_current();
        cloud_shortcut_pending=0;
    }
}

__attribute__((naked,noinline,aligned(4)))
static u32 cloud_shortcut_original(u32 key,u32 wrap,u32 mode,u32 *steps)
{
    __asm__ volatile("push.w {r3-r9,lr}\n ldr.w pc,[pc,#0]\n .word 0x10604ce1");
}

static u32 cloud_shortcut_key(u32 key,u32 wrap,u32 mode,u32 *steps)
{
    u32 caller=(u32)__builtin_return_address(0);
    if((caller!=0x105877d3u && caller!=0x10587b2bu) || !cloud_picker_ready() || !cloud_photo_mode() ||
       WORD(CLOUD_I_WHEEL_SCENE_SLOT)!=CLOUD_SHORTCUT_SCENE || !WORD(CLOUD_SHORTCUT_GUI+0x18) ||
       WORD(CLOUD_SHORTCUT_SCENE+0x10)!=CLOUD_SHORTCUT_MODEL ||
       FN(0x106020edu,u32,void)()!=0x15u ||
       (FN(0x1063c7d5u,u32,u32)(0x168cu)==1u && FN(0x1063c7d5u,u32,u32)(0xc1fu)!=1u) ||
       (!cloud_shortcut_active() && !cloud_shortcut_open()))
        return cloud_shortcut_original(key,wrap,mode,steps);
    if(key<0x41u || key>0x44u) return 0;
    u32 count=cloud_shortcut_stock+cloud_profile_count;
    u32 next=cloud_shortcut_position+(key==0x42u || key==0x43u ? 1u : count-1u);
    if(next>=count) next-=count;
    cloud_shortcut_position=next;
    cloud_wheel_select(next,cloud_shortcut_stock,CLOUD_I_WHEEL_SLOTS);
    cloud_shortcut_pending=1;
    *steps=1;
    return 1;
}

__attribute__((naked,noinline,aligned(4)))
static void cloud_shortcut_worker_original(int main,int sub)
{
    __asm__ volatile("push.w {r4-r11,lr}\n ldr.w pc,[pc,#0]\n .word 0x102a5599");
}

static void cloud_shortcut_worker(int main,int sub)
{
    if(cloud_photo_mode()) {
        if(cloud_shortcut_active()) return;
        u32 input=__atomic_load_n(&cloud_f2_input,__ATOMIC_ACQUIRE);
        const struct cloud_f2_view *view=cloud_f2_visible();
        if((input&0x10000u) && view && cloud_f2_current(view) &&
           WORD(view->model+0x14)==(u32)cloud_f2_icons) {
            u32 generation=input&0xffff0000u;
            do {
                u32 next=generation|(unsigned short)(input+(u32)main+(u32)sub);
                if(__atomic_compare_exchange_n(&cloud_f2_input,&input,next,0,__ATOMIC_RELEASE,__ATOMIC_ACQUIRE)) {
                    if(next!=generation) cloud_f2_request_update();
                    return;
                }
            } while((input&0xffff0000u)==generation);
        }
    }
    cloud_shortcut_worker_original(main,sub);
}

static int cloud_i_consume(u32 key,u32 *result)
{
    if(!cloud_photo_mode())
        return 0;
    if(cloud_picker_ready() && key>=0x41u && key<=0x44u &&
       !FN(0x104a96ffu,u32,void)()) {
        if(cloud_i_wheel_active()) {
            *result=cloud_i_wheel_step(key,FN(0x10542629u,u32,void)());
            return 1;
        }
        if(!CLOUD_BYTE(CLOUD_I_STATE) && FN(0x106020edu,u32,void)()==0x15u &&
           FN(0x10604b0du,u32,void)()) {
            cloud_ensure_catalog();
            if(!cloud_profile_count)
                return 0;
            /* Enter the native dial scene with no initial stock adjustment. */
            WORD(CLOUD_I_STATE+0x38)=0;
            FN(0x105c0263u,void,u32)(2);
            u32 stock=WORD(CLOUD_I_WHEEL_MODEL),position=WORD(CLOUD_I_WHEEL_MODEL+8);
            if(WORD(CLOUD_I_WHEEL_SCENE_SLOT)==CLOUD_I_WHEEL_SCENE &&
               WORD(CLOUD_I_WHEEL_MODEL+0x14)==CLOUD_I_WHEEL_ICONS &&
               stock>=CLOUD_I_WHEEL_STOCK_BASES && stock<=CLOUD_PC_NATIVE_ROWS && position<stock) {
                cloud_i_wheel_stock=stock;
                for(u32 i=0;i<stock;++i)
                    cloud_i_wheel_icons[i]=CLOUD_HALF(CLOUD_I_WHEEL_ICONS+2*i);
                for(u32 i=0;i<cloud_profile_count;++i)
                    cloud_i_wheel_icons[stock+i]=cloud_i_wheel_icons[cloud_native_base(i+1)];
                u32 index=cloud_requested_profile();
                if(!index && cloud_restore_pending)
                    index=cloud_confirmed;
                cloud_i_wheel_position=index ? stock+index-1 : position;
                WORD(CLOUD_I_STATE+0x80)=cloud_i_wheel_position;
                FN(0x105c73d3u,void,u32,u32,u32,u32,u32)((u32)cloud_i_wheel_title,0,0,0,0);
                FN(0x105c2a5du,void,u32,const unsigned short *,u32,u32)(
                    stock+cloud_profile_count,cloud_i_wheel_icons,0,0);
                FN(0x1058b8c7u,void,u32)(CLOUD_I_WHEEL_SCENE);
                cloud_i_wheel_step(key,1);
                *result=0;
                return 1;
            }
        }
    }
    return 0;
}

static void cloud_i_notify(enum z72_photo_i_phase phase)
{
    if(!cloud_picker_ready()) {
        if(phase==Z72_PHOTO_I_OPENED) cloud_start_photo_init();
        return;
    }
    if(phase==Z72_PHOTO_I_CLOSING) {
        cloud_i_wheel_save();
        cloud_i_reset(&cloud_i_tiles[0]);
        cloud_i_reset(&cloud_i_tiles[1]);
        return;
    }
    if(!cloud_photo_mode()) return;
    if(phase==Z72_PHOTO_I_INPUT_DONE) {
        if(!cloud_i_wheel_active()) cloud_i_wheel_save();
        return;
    }
    if(phase==Z72_PHOTO_I_UPDATED && cloud_i_wheel_dirty && (!cloud_i_wheel_active() ||
       FN(0x1062e59du,u32,void)()-cloud_i_wheel_changed_at>=300u))
        cloud_i_wheel_save();
    cloud_restore_selection();
    cloud_i_refresh();
}

static void cloud_update_cards(u32 view,u32 first)
{
    u32 manager=WORD(view+0x24);
    for(u32 i=0;i<CLOUD_PC_CARDS;++i) {
        u32 label=cloud_card(view,i);
        /* The slot contents changed. The native text setter invalidates the
         * card's rendered glyphs even when the resource ID stays the same. */
        FN(0x106361c9u,u32,u32,u32,u32)(label,WORD(label+8),WORD(label+0xc));
        if(!FN(0x1063464fu,u32,u32,u32,u32)(manager,i,0))
            continue;
        u32 thumb=FN(0x1063466du,u32,u32,u32,u32)(manager,i,0);
        u32 attached=cloud_child_attached(label,thumb);
        if(first && first+i>cloud_profile_count) {
            /* The native thumbnail draws a black fill when disabled. Remove
             * the child instead and keep the card frame and label. */
            if(attached)
                FN(0x10636331u,void,u32,u32)(label,thumb);
            continue;
        }
        u32 image;
        if(first) {
            image=cloud_catalog->profiles[first+i-1u].native.base==CLOUD_PC_RED ? 0x1418u : 0x1423u;
        } else {
            u32 record=WORD(WORD(view+0x28)+0xc)+28*i;
            image=WORD(record+0x14);
        }
        FN(0x106361c9u,u32,u32,u32,u32)(thumb,image,WORD(thumb+0xc));
        if(!attached)
            FN(0x10636329u,void,u32,u32)(label,thumb);
        FN(0x1063618bu,void,u32,u32)(thumb,1);
    }
}

static void cloud_show_page(u32 index)
{
    u32 first=(index-1u)/CLOUD_PC_CARDS*CLOUD_PC_CARDS+1u;
    for(u32 i=0;i<CLOUD_PC_CARDS;++i) {
        char label[5]=" ";
        if(first+i<=cloud_profile_count)
            cloud_slot_label(label,first+i);
        FN(0x10636a07u,void,const char *,u32,u32)(label,0x8cu+i,4);
    }

    cloud_browse=index;
    cloud_page_first=first;
    for(u32 plane=0;plane<2;++plane) {
        FN(0x10591993u,void,u32,u32)(plane,1);
        u32 view=cloud_view();
        if(!cloud_view_ready(view))
            continue;
        FN(0x1058f487u,void,u32,u32,u32)(view,0,index-first);
        cloud_update_cards(view,first);
        cloud_draw_title(view,cloud_catalog->profiles[index-1u].profile.name);
        cloud_page_indicator(view,(index-1u)/CLOUD_PC_CARDS+1u);
        FN(0x1058f9efu,void,u32)(view);
        FN(0x1058f9cbu,void,u32)(view);
        FN(0x10635cf7u,void,u32,u32)(WORD(view+0xc),0x106355dbu);
    }
    FN(0x1058c793u,void,void)();
    cloud_preview(index);
}

static u32 cloud_begin_page(u32 index)
{
    if(!index || index>cloud_profile_count || !cloud_view_ready(cloud_view()))
        return 0;
    for(u32 plane=0;plane<2;++plane) {
        FN(0x10591993u,void,u32,u32)(plane,1);
        u32 view=cloud_view();
        cloud_native_start[plane]=CLOUD_HALF(view+0x18);
        cloud_native_focus[plane]=CLOUD_HALF(view+0x16);
    }
    FN(0x1058c793u,void,void)();
    cloud_show_page(index);
    return 1;
}

static void cloud_leave_page(int direction)
{
    if(!cloud_browse)
        return;
    cloud_browse=0;
    for(u32 plane=0;plane<2;++plane) {
        FN(0x10591993u,void,u32,u32)(plane,1);
        u32 view=cloud_view();
        if(!cloud_view_ready(view))
            continue;
        FN(0x105901a3u,void,void)();
        FN(0x1058f487u,void,u32,u32,u32)(view,direction ? 0 : cloud_native_start[plane],
                                       direction ? 0 : cloud_native_focus[plane]);
        /* Start at Auto and use the stock backward step to find the last
         * selectable native preset, including when the C slots are sparse. */
        if(direction<0)
            FN(0x1058f3f7u,void,u32,int,u32)(view,-1,2);
        cloud_update_cards(view,0);
        cloud_page_indicator(view,0);
        FN(0x1058f8cfu,void,void)();
        FN(0x1058f971u,void,u32)(view);
        FN(0x1058f9efu,void,u32)(view);
        FN(0x1058f9cbu,void,u32)(view);
        FN(0x10635cf7u,void,u32,u32)(WORD(view+0xc),0x106355dbu);
    }
    FN(0x1058c793u,void,void)();
}

static void cloud_move(int direction,u32 step)
{
    if(!cloud_browse)
        return;
    int anchor=(int)(step==1 ? cloud_browse : cloud_page_first);
    int next=anchor+direction*(int)step;
    if(next<1 || next>(int)cloud_profile_count) {
        cloud_leave_page(direction);
        FN(0x1058f88fu,void,void)();
        cloud_preview(0);
        return;
    }
    cloud_show_page((u32)next);
}

static void cloud_confirm(void)
{
    if(!cloud_photo_picker() || !cloud_browse)
        return;
    if(cloud_save_selection(cloud_browse)) {
        cloud_confirmed=cloud_browse;
        cloud_restore_pending=CLOUD_RESTORE_NEW;
    } else cloud_preview(cloud_confirmed);
    cloud_leave_page(0);
    /* Restore the original 0x525 value, then let native exit clean up. */
    WORD(CLOUD_PC_PENDING+8)=0;
    FN(0x10590765u,void,void)();
    WORD(CLOUD_PC_PENDING)=0;
    FN(0x1058c54bu,void,u32)(2);
}

static void cloud_picker_key(u32 key)
{
    if(cloud_photo_picker()) {
        int direction=0;
        switch(key) {
        case 0x02: case 0x06: case 0x08: case 0x39: case 0x3d: case 0x3e: case 0x42:
            direction=1;
            break;
        case 0x03: case 0x07: case 0x09: case 0x3a: case 0x3f: case 0x40: case 0x41:
            direction=-1;
            break;
        }
        if(direction && cloud_browse) {
            cloud_move(direction,1);
            return;
        }
        if(direction && cloud_begin_page(cloud_b_edge(cloud_view(),direction,0)))
            return;
        if(key==0x1b) {
            if(cloud_browse) {
                cloud_confirm();
                return;
            }
            cloud_confirmed=0;
            cloud_restore_pending=CLOUD_RESTORE_DONE;
            cloud_save_selection(0);
        }
        if(cloud_browse && key==0x52) {
            u32 view=cloud_view();
            u32 cell=CLOUD_HALF(view+0x16);
            u32 id=cloud_page_first+cell;
            cloud_show_page(cell<CLOUD_PC_CARDS && id<=cloud_profile_count ? id : cloud_browse);
            return;
        }
        /* B exposes the NP3 settings as stored on SD. Stock Adjust would edit
         * the placeholder native card instead. */
        if(cloud_browse && (key==0x05 || key==0x3c || key==0x43))
            return;
    }
    Z72_PICTURE_NATIVE_KEY(key);
}

static void cloud_picker_event(u32 event)
{
    if(cloud_photo_picker()) {
        if(event==5) {
            if(cloud_browse) {
                cloud_confirm();
                return;
            }
            cloud_confirmed=0;
            cloud_restore_pending=CLOUD_RESTORE_DONE;
            cloud_save_selection(0);
        } else if(event==3 && cloud_browse) {
            /* The stock suspend action saves the native carousel position. */
            cloud_leave_page(0);
            FN(CLOUD_PC_EVENT,void,u32)(event);
            cloud_preview(cloud_confirmed);
            return;
        }
    }
    FN(CLOUD_PC_EVENT,void,u32)(event);
}

static void cloud_picker_drag(u32 view,u32 direction,u32 finalized,u32 position);

static void cloud_release_picker_drag(void)
{
    if(WORD(CLOUD_PC_DRAG_SLOT)==(u32)cloud_picker_drag)
        WORD(CLOUD_PC_DRAG_SLOT)=CLOUD_PC_DRAG;
}

static void cloud_picker_close(void)
{
    u32 photo=cloud_picker_active && cloud_photo_picker();
    u32 had_preview=cloud_browse;
    cloud_release_picker_drag();
    if(photo)
        cloud_leave_page(0);
    FN(CLOUD_PC_CLOSE,void,void)();
    cloud_picker_active=cloud_browse=0;
    if(photo && (cloud_confirmed || had_preview)) {
        cloud_preview(cloud_confirmed);
        if(cloud_confirmed) {
            cloud_restore_pending=CLOUD_RESTORE_WAITING;
            cloud_restore_last_attempt=FN(0x1062e59du,u32,void)();
        }
    }
    if(photo)
        cloud_i_refresh();
}

static void cloud_picker_arrow(void)
{
    if(!cloud_photo_picker()) {
        FN(CLOUD_PC_ARROW,void,void)();
        return;
    }
    u32 touch=0,widget=0;
    FN(0x10623521u,void,u32 *,u32 *)(&touch,&widget);
    if(touch && widget) {
        int direction=WORD(widget)==0x800fu ? -1 : 1;
        if(cloud_browse) {
            if(CLOUD_BYTE(touch+8)!=1)
                cloud_move(direction,CLOUD_PC_CARDS);
            return;
        }
        if(CLOUD_BYTE(touch+8)!=1 &&
           cloud_begin_page(cloud_b_edge(cloud_view(),direction,1)))
            return;
    }
    FN(CLOUD_PC_ARROW,void,void)();
}

static void cloud_picker_drag(u32 view,u32 direction,u32 finalized,u32 position)
{
    if(cloud_photo_picker()) {
        if(cloud_browse) {
            if(!finalized && position)
                FN(0x1059024du,void,u32,u32,u32,int)(view,position,0,-1);
            if(finalized && direction!=1)
                cloud_move(direction==2 ? 1 : -1,CLOUD_PC_CARDS);
            return;
        }
        u32 edge=direction!=1 ? cloud_b_edge(view,direction==2 ? 1 : -1,1) : 0;
        if(edge) {
            if(finalized && cloud_begin_page(edge))
                return;
            if(!finalized && position) {
                FN(0x1059024du,void,u32,u32,u32,int)(view,position,0,-1);
                return;
            }
        }
    }
    FN(CLOUD_PC_DRAG,void,u32,u32,u32,u32)(view,direction,finalized,position);
}

static void cloud_install_touch(void)
{
    if(WORD(CLOUD_PC_DRAG_SLOT)==CLOUD_PC_DRAG)
        WORD(CLOUD_PC_DRAG_SLOT)=(u32)cloud_picker_drag;
    for(u32 plane=0;plane<2;++plane) {
        FN(0x10591993u,void,u32,u32)(plane,1);
        u32 view=cloud_view();
        for(u32 id=0x800fu;id<=0x8010u;++id) {
            u32 widget=cloud_widget(view,id);
            if(widget && WORD(widget+0x8c)==CLOUD_PC_ARROW)
                WORD(widget+0x8c)=(u32)cloud_picker_arrow;
        }
    }
    FN(0x1058c793u,void,void)();
}

static void cloud_picker_open(void)
{
    if(!cloud_photo_mode()) {
        cloud_release_picker_drag();
        cloud_picker_active=cloud_browse=0;
        FN(CLOUD_PC_OPEN,void,void)();
        return;
    }
    u32 previously_browsing=cloud_browse;
    u32 selected=previously_browsing ? previously_browsing : cloud_requested_profile();
    if(!selected && cloud_restore_pending)
        selected=cloud_confirmed;
    cloud_leave_page(0);
    FN(CLOUD_PC_OPEN,void,void)();
    cloud_picker_active=cloud_photo_picker();
    if(cloud_picker_active) {
        cloud_ensure_catalog();
        if(selected==CLOUD_BOOT_INDEX)
            selected=cloud_confirmed;
        cloud_install_touch();
        if(selected && !cloud_begin_page(selected))
            cloud_preview(selected);
        if(!previously_browsing)
            cloud_confirmed=selected;
    }
}

u32 cloud_picker_is_active(void)
{
    return cloud_picker_active;
}

static int cloud_attach_open_picker(void)
{
    if(cloud_picker_active) return 1;
    /* A carousel opened during the background scan gets its widgets on
     * the GUI task once the catalog and publisher are ready. */
    if(!cloud_picker_ready() || CLOUD_BYTE(0xb1821b18u)!=1 || WORD(0xb202f72cu)!=CLOUD_PC_APP ||
       !cloud_photo_picker() || !cloud_view_ready(cloud_view())) return 0;
    cloud_picker_active=1;
    cloud_ensure_catalog();
    cloud_install_touch();
    return 1;
}

static int cloud_picture_key(u32 key)
{
    if(!cloud_picker_ready()) {
        cloud_start_photo_init();
        return 0;
    }
    if(!cloud_attach_open_picker()) return 0;
    cloud_picker_key(key);
    return 1;
}

int cloud_menu_ready(void)
{
    return WORD(CLOUD_PC_APP+0xc)==CLOUD_PC_OPEN &&
           WORD(CLOUD_PC_APP+0x10)==CLOUD_PC_CLOSE &&
           WORD(CLOUD_PC_APP+0x18)==CLOUD_PC_EVENT;
}

u32 cloud_shooting_profile(void)
{
    u32 index=cloud_confirmed;
    return index && index<=cloud_profile_count && cloud_photo_mode() &&
           (cloud_restore_pending || cloud_selected_profile()==index) ? index : 0;
}

static void cloud_shooting_status(u32 widget,u32 native_icon)
{
    enum { STATUS_SLOT=298u, TEXT_KIND=2u };
    if(!widget) return;
    u32 index=cloud_shooting_profile();
    if(index && WORD(0xb20287b8u+12u*STATUS_SLOT)) {
        char label[50]={0};
        cloud_slot_label(label,index);
        FN(0x10636a07u,void,const char *,u32,u32)(label,STATUS_SLOT,2);
        FN(0x106361c9u,void,u32,u32,u32)(widget,STATUS_SLOT,TEXT_KIND);
    } else if(WORD(widget+0xc)==TEXT_KIND && WORD(widget+8)==STATUS_SLOT) {
        /* The stock setter reuses the current kind. Restore the image kind
         * when a native Picture Control replaces the extension profile. */
        FN(0x106361c9u,void,u32,u32,u32)(widget,native_icon,0);
    } else {
        FN(0x106361cdu,void,u32,u32)(widget,native_icon);
    }
}

void cloud_install_menu(void)
{
    /* Photo shooting menu refresh, at the value widget for row 0x16f4. */
    static const struct z72_inline_site shooting_status_site={
        .site=0x10698776u,.original=0xfd29f79du,.continuation=0x610df241u,.island=0x100ffe40u
    };
    u32 worker=(u32)cloud_shortcut_worker;
    if(cloud_install_hook(&cloud_shortcut_worker_site,worker,1)) {
        cloud_shortcut_hooks=CLOUD_HOOK_WORKER;
        if(cloud_install_hook(&cloud_shortcut_key_site,(u32)cloud_shortcut_key,1))
            cloud_shortcut_hooks|=CLOUD_HOOK_LEGACY;
        if(cloud_install_hook(&cloud_f2_draw_site,(u32)cloud_f2_draw,0)) {
            cloud_shortcut_hooks|=CLOUD_HOOK_DRAW;
            if(cloud_install_hook(&cloud_f2_info_site,(u32)cloud_f2_info_update,1))
                cloud_shortcut_hooks|=CLOUD_HOOK_INFO;
            if(cloud_install_hook(&cloud_f2_overlay_site,(u32)cloud_f2_overlay_update,1))
                cloud_shortcut_hooks|=CLOUD_HOOK_OVERLAY;
        }
    }
    cloud_install_hook(&shooting_status_site,(u32)cloud_shooting_status,0);
    __atomic_store_n(&WORD(CLOUD_PC_APP+0xc),(u32)cloud_picker_open,__ATOMIC_RELEASE);
    __atomic_store_n(&WORD(CLOUD_PC_APP+0x10),(u32)cloud_picker_close,__ATOMIC_RELEASE);
    __atomic_store_n(&WORD(CLOUD_PC_APP+0x18),(u32)cloud_picker_event,__ATOMIC_RELEASE);
}

static const struct z72_photo_i_client photo_i={
    .consume_input=cloud_i_consume,.notify=cloud_i_notify,.consume_picture_key=cloud_picture_key
};

static u32 lut_label;

static const unsigned short *lut_text(u32 language,u32 offset)
{
    static const unsigned short *const text[][3]={
        {u"Applying 3D LUT...",u"正在应用 3D LUT...",u"正在套用 3D LUT..."},
        {u"Loading Y3D4...",u"正在加载 Y3D4...",u"正在載入 Y3D4..."},
        {u"Y3D4 load failed",u"未能加载 Y3D4",u"未能載入 Y3D4"}
    };
    return text[offset][language];
}

static void bind_lut_text(u32 first,u32 icon)
{
    (void)icon;
    lut_label=first;
}

/* C 1.70 Chinese message faces omit uppercase Y. Use the Latin
 * outline for Y and keep the supplemental face local to these labels. */
static const struct z72_menu_glyph lut_glyphs[]={
    {0x0000,207,0x109f3a34u},
    {0x0020,14,0x109f3b03u}, /* space */
    {0x002e,36,0x109f3eb1u}, /* . */
    {0x0033,172,0x109f4055u}, /* 3 */
    {0x0034,80,0x109f4101u}, /* 4 */
    {0x0044,108,0x109f470bu}, /* D */
    {0x0059,60,0x10b72daeu}, /* Y */
    {0x5165,151,0x10a17aa8u}, /* 入 */
    {0x52a0,241,0x1098c752u}, /* 加 */
    {0x5728,191,0x10a285c0u}, /* 在 */
    {0x672a,237,0x1098da3au}, /* 未 */
    {0x6b63,104,0x10a29f75u}, /* 正 */
    {0x80fd,459,0x10a12eecu}, /* 能 */
    {0x8f09,537,0x109b629du}, /* 載 */
    {0x8f7d,468,0x10a2830cu}, /* 载 */
};
/* The notices follow the 3D LUT menu label block. */
static const unsigned short lut_font_labels[]={CLOUD_LUT_MENU_LABEL_COUNT+1,CLOUD_LUT_MENU_LABEL_COUNT+2};
const struct z72_menu_font cloud_lut_font={
    lut_glyphs,sizeof(lut_glyphs)/sizeof(*lut_glyphs),
    lut_font_labels,sizeof(lut_font_labels)/sizeof(*lut_font_labels)
};
extern struct z72_menu_dynamic_text cloud_shooting_labels;
static const struct z72_menu_resources lut_resources={
    .labels=3,.label=lut_text,.bind=bind_lut_text,.dynamic=&cloud_shooting_labels
};

/* Same non-modal display service as screenshots. Only the GUI task may
 * post or dismiss a panel. A native warning always takes precedence. */
static void cloud_jpeg_notice(void)
{
    static u32 panel[8],posted;
    if(!lut_label || z72_photo_powering_off()) return;
    static u32 last_error;
    u32 status=full_raw_status();
    u32 now=FN(0x1062e59du,u32,void)();
    if(status!=2) last_error=0;
    enum full_jpeg_activity activity=full_jpeg_activity();
    u32 label=0;
    if(activity==FULL_JPEG_FILM || activity==FULL_JPEG_COMBINED)
        label=cloud_film_notice_label(activity==FULL_JPEG_COMBINED);
    else if(activity==FULL_JPEG_GLOW || activity==FULL_JPEG_GLOW_COMBINED)
        label=cloud_glow_notice_label(activity==FULL_JPEG_GLOW_COMBINED);
    else if(activity==FULL_JPEG_LUT || status==1 || (status==2 && (!last_error || now-last_error<2000)))
        label=lut_label+status;
    if(!label && !posted) return;
    int master_notice=(activity==FULL_JPEG_FILM || activity==FULL_JPEG_GLOW) && full_master_grain_busy();
    u32 menu=CLOUD_BYTE(0xb1824f0cu),playback=CLOUD_BYTE(0xb1828174u);
    int show=label && cloud_photo_mode() && !(menu>=1 && menu<=3) &&
             !(playback>=1 && playback<=3) && !cloud_picker_is_active();
    int visible=FN(0x10712c25u,u32,void)()!=0;
    if(posted) {
        int own=visible && FN(0x1071259fu,u32,void)()==posted;
        if(own) {
            if(!show || posted!=label) {
                FN(0x107125a5u,void,void)();
                posted=0;
            } else if(master_notice) full_master_grain_notice_visible();
        } else posted=0;
        return;
    }
    if(!show || visible || FN(0x106355a1u,u32,void)()) return;
    for(u32 i=0;i<8;++i) panel[i]=WORD(0x1094104cu+4*i);
    if(label==lut_label+2 && !last_error) last_error=now;
    panel[0]=posted=label;
    FN(0x10711badu,void,u32,u32,const void *,u32,u32)(1,posted,panel,1,0);
    if(master_notice && FN(0x10712c25u,u32,void)() && FN(0x1071259fu,u32,void)()==posted)
        full_master_grain_notice_visible();
}

static void cloud_before_live(void)
{
    if(full_master_grain_busy()) cloud_jpeg_notice();
    cloud_before_live_update();
}

static void cloud_after_live(void)
{
    cloud_attach_open_picker();
    cloud_install_shooting_menu();
    static enum z72_inline_result hud_hook=Z72_INLINE_BUSY;
    if(hud_hook==Z72_INLINE_BUSY && cloud_picker_ready() && z72_color_photo_ready() &&
       WORD(0x1094aa8cu)==CLOUD_HUD_DESCRIPTOR && WORD(0x10949b98u)==CLOUD_HUD_UPDATE &&
       WORD(CLOUD_HUD_DESCRIPTOR+0x2cu)==CLOUD_HUD_CONTROL) {
        hud_hook=z72_inline_call_install(&cloud_picture_hud_site,(u32)cloud_picture_hud_draw);
        if(hud_hook==Z72_INLINE_READY)
            __atomic_store_n(&cloud_picture_hud_ready,1,__ATOMIC_RELEASE);
    }
    cloud_restore_selection();
    full_update_release();
    cloud_picture_hud_refresh();
    cloud_jpeg_notice();
}

static void cloud_diagnostics(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"picker_ready",cloud_picker_ready());
    z72_diagnostics_u32(log,"profiles",cloud_profile_count);
    z72_diagnostics_u32(log,"selected",cloud_confirmed);
    z72_diagnostics_u32(log,"selected_lut",cloud_lut_slot(cloud_confirmed));
    z72_diagnostics_u32(log,"shortcut_hooks",cloud_shortcut_hooks);
    cloud_isp_diagnostics(log);
}

static const struct z72_diagnostics_source diagnostics={
    .section="flexible_color",.collect=cloud_diagnostics
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_flexible_color={
    .setup=&cloud_lut_menu,
    .load_settings=cloud_lut_load_settings,
    .resources=&lut_resources,
    .photo_i=&photo_i,
    .consume_shutter=full_guard_shutter,
    .diagnostics=&diagnostics,
    .update_live=cloud_before_live,
    .after_live=cloud_after_live,
    .before_live_idle=cloud_before_live,
    .after_live_idle=cloud_after_live
};
