/* SPDX-License-Identifier: MIT */
/* Extend the native f2 overview and use scrolling lists for assignments. */
#include "f2_menu.h"
#include "setup_switch.h"
#include "af_control_bindings.h"
#include "display_state.h"
#include "live_hooks.h"

typedef z72_u32 u32;
#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL Z72_SWITCH_CALL
enum { AF_MENU_BUTTONS=Z72_F2_BUTTONS, AF_NATIVE_BUTTONS=Z72_F2_NATIVE_BUTTONS,
       AF_ACTIONS=16, AF_MENU_ROWS=Z72_F2_STOCK_ROWS+1+AF_ACTIONS,
       AF_MENU_EVENTS=16, AF_MENU_NONE_EVENTS=15,
       AF_MENU_TOTAL_ROWS=151+(Z72_F2_STOCK_ROWS+1)*Z72_F2_EXTRA_BUTTONS+AF_MENU_BUTTONS*AF_ACTIONS,
       FIRST_ROW_ID=0x3400u, FACTORY_ROW_ID=FIRST_ROW_ID-Z72_F2_EXTRA_BUTTONS, UNASSIGNED=0xd7u,
       STOCK_ROW_ID=0x3600u,
       F2_ROOT=0xb2bbb7d4u, F2_ROOT_ID=0x196u, F2_ROOT_NATIVE_ROWS=9,
       F2_ROOT_ROWS=F2_ROOT_NATIVE_ROWS+Z72_F2_EXTRA_BUTTONS,
       F2_ROOT_WIDGETS=0x116db358u, F2_ROOT_WIDGET_COUNT=9, F2_WIDGET_WORDS=8,
       F2_TITLE_WIDGET=0x86a, F2_DESCRIPTION_WIDGET=0x86b, F2_TEXT_RIGHT=374,
       F2_TEXT_TOP=60, F2_TEXT_HEIGHT=52, F2_TEXT_UNITS=64, F2_MIN_FONT_SIZE=14,
       F2_BODY=0x86c, F2_REAR=0x1587, F2_BODY_DRAW=0x10650bd1u };
static const u32 af_menu_pages[]={0xb2bbb800,0xb2bbb8b0,0xb2bbb960,0xb2bbba10,0xb2bbba68};
static const u32 af_menu_headers[]={0xb1850b64,0xb1850bc4,0xb1850c24,0xb1850c84,0xb1850cb4};
static const u32 af_menu_callback_tables[]={0x10968e54,0x10968ea4,0x10968ef4,0x10968f44,0x10968f6c};
static const u32 af_menu_counts[]={45,45,11,24,26};
static const u32 af_menu_none[]={0x106c8a71,0x106c9605,0x106c966d,0x106c9835,0x106c9969};
static const u32 af_menu_root_rows[]={0,1,2,4,5};
static struct {
    u32 header[6],title[24],rows[AF_MENU_ROWS][7],maps[AF_MENU_ROWS],callbacks[5];
    const struct z72_f2_action *row_action[AF_MENU_ROWS];
} af_menus[AF_MENU_BUTTONS];
static u32 af_menu_events[AF_MENU_TOTAL_ROWS][AF_MENU_EVENTS+1][4];

static u32 af_root_callbacks[5],af_title_native_draw,af_description_native_draw;
static u32 root_header[6],root_rows[F2_ROOT_ROWS][7];
static u32 root_widgets[F2_ROOT_WIDGET_COUNT][F2_WIDGET_WORDS];
static u32 root_maps[F2_ROOT_ROWS],root_events[F2_ROOT_ROWS][AF_MENU_EVENTS+1][4],root_focus,stock_resume;
static u32 root_layout[4],root_rects[3][F2_ROOT_ROWS][2];
static const struct z72_f2_action *actions[AF_ACTIONS];
static const struct z72_f2_extra_controls *extra;
static u32 added;
static const u32 properties[]={0x1145,0x114a,0x114f,0x1153,0x1156};
/* C 1.70 switch groups built by 1038b47e, in f2 button order. */
static const unsigned char held_offsets[Z72_F2_BUTTONS]={
    0x04,0x2c,0x04,0x2c,0x18,0x18,0x18,0x18,0x04,0x04,0x04,0x04,0x18
};
static const u32 button_masks[Z72_F2_BUTTONS]={
    0x4000,0x4000,0x200000,0x8000,0x2000,2,0x08000000,0x4000,0x20,0x10,0x40,0x80,1
};
static const struct z72_f2_action *active_action(u32 button,u32 *target);

static u32 overview_row(u32 button)
{
    return button<AF_NATIVE_BUTTONS ? af_menu_root_rows[button] : F2_ROOT_NATIVE_ROWS+button-AF_NATIVE_BUTTONS;
}

static int available(const struct z72_f2_action *action,u32 button)
{
    return !action->buttons || (action->buttons&(1u<<button));
}

void z72_f2_extend(const struct z72_f2_extra_controls *controls)
{
    extra=controls;
}

void z72_f2_observe_input(u32 packet)
{
    if (extra && extra->observe) extra->observe(packet);
    else z72_features_observe_input(packet);
}

u32 z72_f2_route_input(u32 packet,u32 a,u32 b,u32 c)
{
    enum { CONSUMED=0x80 };
    static unsigned char routed[Z72_F2_BUTTONS];
    int shooting=packet && z72_f2_photo_context();
    struct z72_f2_directions directions={0};
    for (u32 button=0;button<Z72_F2_BUTTONS;++button) {
        int down=z72_f2_held(packet,button),before=z72_f2_was_held(packet,button);
        if (!before) routed[button]=0;
        if (shooting && z72_f2_pressed(packet,button)) {
            u32 target=0;
            const struct z72_f2_action *action=active_action(button,&target);
            u32 logical=action ? action->direction : button;
            if (logical>=Z72_F2_UP_BUTTON && logical<=Z72_F2_RIGHT_BUTTON) {
                for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
                    const struct z72_feature *feature=z72_feature_registry[i];
                    if (feature->consume_photo_direction && feature->consume_photo_direction(logical)) {
                        routed[button]=CONSUMED;
                        break;
                    }
                }
                if (action && !routed[button]) routed[button]=(unsigned char)logical;
            }
        }
        u32 route=routed[button];
        if (route) {
            directions.consumed|=1u<<button;
            if (route!=CONSUMED) {
                if (down && shooting) directions.held|=1u<<route;
                if (before) directions.previous|=1u<<route;
            }
        }
        if (!down || (route!=CONSUMED && !shooting)) routed[button]=0;
    }
    if (extra) return extra->route(packet,a,b,c,&directions);
    if (directions.consumed) {
        /* The native photo handler copies this prefix into its work packet. */
        u32 mapped[0x174/4];
        for (u32 i=0;i<sizeof(mapped)/sizeof(*mapped);++i) mapped[i]=((const u32 *)packet)[i];
        for (u32 bits=directions.consumed;bits;bits&=bits-1u) z72_f2_clear_key(mapped,__builtin_ctz(bits));
        z72_f2_project_directions(mapped,&directions);
        return Z72_INPUT_NATIVE((u32)mapped,a,b,c);
    }
    return Z72_INPUT_NATIVE(packet,a,b,c);
}

int z72_f2_photo_view(void)
{
    u32 menu=Z72_DISPLAY_BYTE(0xb1824f0cu),playback=Z72_DISPLAY_BYTE(0xb1828174u);
    return !Z72_DISPLAY_BYTE(0xb1821b18u) && WORD(0xb202f728u)==0xb1821b1cu &&
        !Z72_DISPLAY_BYTE(0xb202be70u) && !WORD(0xb25519b8u) && !WORD(0xb181dabcu) &&
        !Z72_DISPLAY_BYTE(0xb202c016u) && !Z72_DISPLAY_BYTE(0xb202c017u) &&
        !(menu>=1 && menu<=3) && !(playback>=1 && playback<=3);
}

int z72_f2_photo_context(void)
{
    u32 output=WORD(Z72_ACTIVE_OUTPUT_BITS)&7u,scene=Z72_DISPLAY_BYTE(0xb181da91u);
    return ((output==Z72_LCD_OUTPUT && scene==0u) || (output==Z72_EVF_OUTPUT && scene==2u)) &&
        z72_f2_photo_view();
}

int z72_f2_pressed(u32 packet,u32 button)
{
    return packet && button<Z72_F2_BUTTONS && (WORD(packet+held_offsets[button]+0x0c)&button_masks[button]);
}

int z72_f2_held(u32 packet,u32 button)
{
    return packet && button<Z72_F2_BUTTONS && (WORD(packet+held_offsets[button])&button_masks[button]);
}

int z72_f2_was_held(u32 packet,u32 button)
{
    return packet && button<Z72_F2_BUTTONS && (WORD(packet+held_offsets[button]+4)&button_masks[button]);
}

void z72_f2_clear_key(u32 *packet,u32 button)
{
    u32 *group=packet+held_offsets[button]/4;
    for (u32 i=0;i<5;++i) group[i]&=~button_masks[button];
}

void z72_f2_project_directions(u32 *packet,const struct z72_f2_directions *directions)
{
    for (u32 bits=directions->held|directions->previous;bits;bits&=bits-1u) {
        u32 button=__builtin_ctz(bits),source=1u<<button,mask=button_masks[button];
        u32 *group=packet+held_offsets[button]/4;
        if (directions->held&source) group[0]|=mask;
        if (directions->previous&source) group[1]|=mask;
        u32 edge=(group[0]^group[1])&mask;
        group[2]=(group[2]&~mask)|edge;
        group[3]=(group[3]&~mask)|(edge&group[0]);
        group[4]=(group[4]&~mask)|(edge&group[1]);
    }
}

static u32 af_menu_button(u32 page)
{
    for (u32 i=0;i<AF_NATIVE_BUTTONS;++i) if (page==af_menu_pages[i]) return i;
    if (extra && page==F2_ROOT)
        for (u32 i=AF_NATIVE_BUTTONS;i<AF_MENU_BUTTONS;++i)
            if (WORD(page+0x28)==(u32)af_menus[i].header) return i;
    return AF_MENU_BUTTONS;
}

u32 z72_f2_current_button(void)
{
    return af_menu_button(CALL(0x1063c2b3u,u32,void)());
}

u32 z72_f2_native_assignment(u32 button)
{
    return button<AF_NATIVE_BUTTONS ? CALL(0x1063c7d5u,u32,u32)(properties[button]) : 0;
}

static const struct z72_f2_action *active_action(u32 button,u32 *target)
{
    if (button>=(extra ? AF_MENU_BUTTONS : AF_NATIVE_BUTTONS) || z72_f2_native_assignment(button)) return 0;
    /* Resolve any conflicting saved assignments in menu order. */
    for (u32 i=0;i<added;++i) {
        if (!available(actions[i],button)) continue;
        *target=actions[i]->target(button);
        if (*target) return actions[i];
    }
    return 0;
}

u32 z72_f2_active_target(const struct z72_f2_action *action,u32 button)
{
    u32 target=0;
    return active_action(button,&target)==action ? target : 0;
}

int z72_f2_has_assignment(u32 button)
{
    u32 target;
    return active_action(button,&target)!=0;
}

static void af_menu_set_status(u32 widgets,u32 row,u32 value)
{
    if (widgets && CALL(0x1063464fu,u32,u32,u32,u32)(widgets,row,0)) {
        u32 widget=CALL(0x1063466du,u32,u32,u32,u32)(widgets,row,0);
        if (widget) CALL(0x106361cdu,void,u32,u32)(widget,value);
    }
}

static void refresh_values(u32 button)
{
    u32 page=button<AF_NATIVE_BUTTONS ? af_menu_pages[button] : F2_ROOT;
    u32 widgets=WORD(page+0x28)==(u32)af_menus[button].header ? WORD(page+0x24) : 0;
    u32 native=z72_f2_native_assignment(button);
    u32 count=af_menus[button].header[5]&0xffffu;
    for (u32 row=1;row<count;++row) {
        const struct z72_f2_action *action=af_menus[button].row_action[row];
        if (!action) break;
        u32 target=action->target(button);
        if (native && target) {
            action->save(button,0);
            target=0; /* The native assignment has priority even on a read-only card. */
        }
        u32 icon=target ? action->icon(target) : UNASSIGNED;
        af_menus[button].rows[row][5]=icon;
        af_menu_set_status(widgets,row,icon);
    }
}

static const struct z72_f2_action *selected(u32 button,u32 *index)
{
    u32 count=af_menus[button].header[5]&0xffffu;
    for (u32 row=1;row<count;++row) {
        const struct z72_f2_action *action=af_menus[button].row_action[row];
        if (!action) break;
        if (af_menus[button].rows[row][5]!=UNASSIGNED) {
            if (index) *index=row;
            return action;
        }
    }
    return 0;
}

static u32 af_description_label(const u32 *page)
{
    u32 row=HALF((u32)page+0x16)+HALF((u32)page+0x18);
    const u32 *header=(const u32 *)page[10];
    if (row>=(header[5]&0xffffu)) return 0;
    u32 id=WORD(header[3]+row*28+24);
    u32 buttons=extra ? AF_MENU_BUTTONS : AF_NATIVE_BUTTONS;
    for (u32 button=0;button<buttons;++button) {
        u32 stable=button<AF_NATIVE_BUTTONS ? WORD(0x116e2040u+af_menu_root_rows[button]*28+24) :
            FACTORY_ROW_ID+button-AF_NATIVE_BUTTONS;
        if (id!=stable) continue;
        u32 target=0;
        const struct z72_f2_action *action;
        if (button<AF_NATIVE_BUTTONS) {
            action=selected(button,0);
            if (action) target=action->target(button);
        } else {
            action=active_action(button,&target);
        }
        return action && target ? action->name(target) :
            button>=AF_NATIVE_BUTTONS ? extra->factory_label : 0;
    }
    return 0;
}

/* Prefer a word boundary near the middle, with a slightly longer first
 * line for unspaced labels. Never split a UTF-16 surrogate pair. */
static u32 af_grid_break(const unsigned short *text,u32 count)
{
    u32 best=0,score=~0u,ideal=(count*3+2)/5;
    for (u32 i=1;i<count;++i) {
        u32 prev=text[i-1],next=text[i];
        if (next=='\n') return i;
        if ((next&0xfc00u)==0xdc00u || prev==' ' || prev=='(' || prev==u'（' ||
            next==')' || next==u'）' || next=='/' || next=='-' ||
            next==u'ー' || next==u'、' || next==u'。') continue;
        u32 cost=i>ideal ? i-ideal : ideal-i;
        if (next!=' ' && next!='(' && next!=u'（' && prev!='/' && prev!=u'→' && prev!=u'←')
            cost+=prev=='-' ? count/4 : count;
        if (cost<score) { best=i; score=cost; }
    }
    return best;
}

static int af_grid_measure(u32 widget,unsigned short size[2])
{
    return CALL(0x10739c93u,int,u32,unsigned short *)(widget,size) && size[0] && size[1];
}

static int af_grid_text_fits(u32 widget,const unsigned short size[2])
{
    return HALF(widget+0x10)+size[0]<=F2_TEXT_RIGHT && size[1]<=F2_TEXT_HEIGHT;
}

static int af_wrap_grid_text(u32 widget,unsigned short *wrapped)
{
    unsigned short size[2]={0};
    if (!af_grid_measure(widget,size)) return 0;
    if (af_grid_text_fits(widget,size)) return 1;

    /* C 1.70 resolves the localized label and font on the first measurement.
     * Replace only this widget's rendered run. The original label ID and
     * resource stay intact, and the native setter rebuilds it on selection. */
    u32 layout=WORD(widget+0x60);
    if (!layout) return 0;
    const unsigned short *text=(const unsigned short *)WORD(layout+0x20);
    u32 bytes=WORD(layout+0x24),count=bytes/2;
    if (!text || (bytes&1u) || count>F2_TEXT_UNITS) return 0;
    u32 split=af_grid_break(text,count);
    if (!split) return 0;
    u32 height=size[1];
    if (text[split]!='\n') {
        u32 used=0;
        for (u32 i=0;i<split;++i) wrapped[used++]=text[i];
        wrapped[used++]='\n';
        while (split<count && text[split]==' ') ++split;
        while (split<count) wrapped[used++]=text[split++];
        WORD(layout+0x70)=(u32)wrapped;
        WORD(layout+0x28)=used*2;
        height*=2;
    }

    /* The stock 40 px line advance is independent of the glyph size. Check
     * both dimensions again because the painter can outgrow its clear rect. */
    HALF(widget+0x66)=F2_TEXT_HEIGHT/2;
    u32 normal=HALF(layout+0xc),pixels=normal;
    while (pixels && pixels*height>normal*F2_TEXT_HEIGHT) --pixels;
    for (;pixels>=F2_MIN_FONT_SIZE;--pixels) {
        HALF(layout+0xc)=HALF(layout+0xe)=pixels;
        WORD(layout+0xac)=WORD(layout+0xb0)=0; /* Cached text extents. */
        WORD(layout+0xdc)=0; /* Recompute the run before painting. */
        if (!af_grid_measure(widget,size)) return 0;
        if (af_grid_text_fits(widget,size)) return 1;
    }
    return 0;
}

static void af_fit_grid_text(u32 widget,unsigned short *wrapped)
{
    if (extra && WORD(widget+0x44) && WORD(widget+0xc)==1 && !af_wrap_grid_text(widget,wrapped))
        CALL(0x106361cdu,void,u32,u32)(widget,extra->overflow_label);
}

static u32 af_title_draw(u32 widget,u32 predicate)
{
    static unsigned short wrapped[F2_TEXT_UNITS+1];
    af_fit_grid_text(widget,wrapped);
    return CALL(af_title_native_draw,u32,u32,u32)(widget,predicate);
}

static u32 af_description_draw(u32 widget,u32 predicate)
{
    static unsigned short wrapped[F2_TEXT_UNITS+1];
    u32 label=af_description_label((const u32 *)F2_ROOT);
    if (label && WORD(widget+8)!=label)
        CALL(0x106361cdu,void,u32,u32)(widget,label);
    af_fit_grid_text(widget,wrapped);
    return CALL(af_description_native_draw,u32,u32,u32)(widget,predicate);
}

static void af_install_text_draw(const u32 *page,u32 id,u32 hook,u32 *native_draw)
{
    u32 widget=CALL(0x10635cefu,u32,u32,u32)(id,page[3]);
    if (!widget) return;
    u32 draw=WORD(widget+0x4c);
    if (!draw || draw==hook) return;
    *native_draw=draw;
    __asm__ volatile("dmb sy" ::: "memory");
    WORD(widget+0x4c)=hook;
}

static void af_menu_summary(const u32 *page)
{
    if (!page[9]) return;
    u32 buttons=extra ? AF_MENU_BUTTONS : AF_NATIVE_BUTTONS;
    for (u32 i=0;i<buttons;++i) {
        refresh_values(i);
        u32 index;
        if (i>=AF_NATIVE_BUTTONS) {
            u32 target;
            const struct z72_f2_action *action=active_action(i,&target);
            af_menu_set_status(page[9],overview_row(i),action ? action->icon(target) :
                               extra->factory_icon[i-AF_NATIVE_BUTTONS]);
        } else if (selected(i,&index)) {
            af_menu_set_status(page[9],overview_row(i),af_menus[i].rows[index][5]);
        }
    }
    if (extra)
        af_install_text_draw(page,F2_TITLE_WIDGET,(u32)af_title_draw,&af_title_native_draw);
    af_install_text_draw(page,F2_DESCRIPTION_WIDGET,(u32)af_description_draw,&af_description_native_draw);
}

static void af_menu_root_init(const u32 *page)
{
    CALL(0x106c227bu,void,const u32 *)(page);
    af_menu_summary(page);
}
static void af_menu_root_update(const u32 *page)
{
    if (extra && page[10]!=(u32)root_header) return;
    CALL(0x106c24bfu,void,const u32 *)(page);
    af_menu_summary(page);
}

static u32 af_stock_focus(u32 button,u32 id)
{
    u32 target,index;
    const struct z72_f2_action *action=active_action(button,&target);
    if (action==extra->stock->action) {
        index=extra->stock->index(target);
        return index<Z72_F2_STOCK_ROWS ? STOCK_ROW_ID+index : id;
    }
    if (action==extra->legacy_playback) {
        /* F2KEYS from earlier builds can still hold the Playback shortcut. */
        for (index=1;index<Z72_F2_STOCK_ROWS;++index)
            if (extra->stock->choice(button,index).row[0]==action->title) return STOCK_ROW_ID+index;
    }
    return id;
}

static void af_menu_init(const u32 *page)
{
    u32 button=af_menu_button((u32)page);
    if (button==AF_MENU_BUTTONS) return;
    refresh_values(button);
    /* Use the generic list's touch bounds and scroll callbacks, as installed
     * by the native list initializer at 0x1063a3c8. */
    CALL(0x106230f7u,void,u32)(0x1063a359u);
    CALL(0x106230fdu,void,u32)(0x1063a1ebu);
    u32 last=af_menus[button].rows[(af_menus[button].header[5]&0xffffu)-1][6];
    u32 id=last;
    if (button<AF_NATIVE_BUTTONS) {
        u32 value=z72_f2_native_assignment(button);
        if (value<84) id=af_control_bindings[button][value];
    }
    u32 index;
    if (selected(button,&index)) id=af_menus[button].rows[index][6];
    if (button>=AF_NATIVE_BUTTONS) {
        id=stock_resume ? stock_resume : af_stock_focus(button,id);
        stock_resume=0;
    }
    if ((int)CALL(0x10638957u,u32,const u32 *,u32)(page,id)<0)
        id=last;
    CALL(0x10638983u,void,const u32 *,u32)(page,id);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,id,1);
}

static int clear_others(u32 button,const struct z72_f2_action *keep,u32 *displaced)
{
    for (u32 i=0;i<added;++i) {
        const struct z72_f2_action *action=actions[i];
        if (action==keep) continue;
        u32 target=action->target(button);
        if (!target) continue;
        if (!action->save(button,0)) return 0;
        displaced[i]=target;
    }
    return 1;
}

static void restore_displaced(u32 button,const u32 *displaced)
{
    for (u32 i=0;i<added;++i)
        if (displaced[i]) actions[i]->save(button,displaced[i]);
}

static void af_select_overview(void)
{
    /* Restore a grid index before the firmware reads the replacement header. */
    HALF(F2_ROOT+0x16)=root_focus ? root_focus-1 : 0;
    HALF(F2_ROOT+0x18)=0;
    stock_resume=0;
    WORD(F2_ROOT+0x28)=(u32)root_header;
}

static u32 af_extra_back(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    af_select_overview();
    CALL(0x1063ab75u,void,u32,u32)(2,F2_ROOT_ID);
    return 0;
}

void z72_f2_stock_option_done(u32 button)
{
    if (button<AF_NATIVE_BUTTONS || button>=AF_MENU_BUTTONS || af_menu_button(F2_ROOT)!=button) return;
    /* The parameter page's native Back event will reopen this page. */
    root_focus=overview_row(button)+1;
    af_select_overview();
}

static u32 af_menu_clear(u32 a,u32 b,u32 c,u32 d)
{
    u32 button=z72_f2_current_button();
    if (button>=AF_MENU_BUTTONS) return 1;
    u32 displaced[AF_ACTIONS]={0};
    if (!clear_others(button,0,displaced)) {
        restore_displaced(button,displaced);
        return 1;
    }
    u32 result=button<AF_NATIVE_BUTTONS ?
        CALL(af_menu_none[button],u32,u32,u32,u32,u32)(a,b,c,d) : 0;
    refresh_values(button);
    return button>=AF_NATIVE_BUTTONS ? af_extra_back(a,b,c,d) : result;
}

int z72_f2_assign(const struct z72_f2_action *action,u32 button,u32 target,u32 a,u32 b,u32 c,u32 d)
{
    if (button>=AF_MENU_BUTTONS || !available(action,button)) return 0;
    u32 prior=action->target(button);
    if (!action->save(button,target)) return 0;
    u32 displaced[AF_ACTIONS]={0};
    if (clear_others(button,action,displaced)) {
        /* Commit native None, including paired power-zoom cleanup, after
         * persisting the new binding and clearing the previous owner. */
        if (button<AF_NATIVE_BUTTONS)
            CALL(af_menu_none[button],u32,u32,u32,u32,u32)(a,b,c,d);
        if (!z72_f2_native_assignment(button)) {
            refresh_values(button);
            return 1;
        }
    }
    action->save(button,prior);
    restore_displaced(button,displaced);
    return 0;
}

int z72_f2_prepare(struct z72_menu_page *initial)
{
    added=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i)
        for (const struct z72_f2_action *action=z72_feature_registry[i]->f2;action;action=action->next) {
            if (added==AF_ACTIONS) return 0;
            actions[added++]=action;
        }
    if (!added) return 1;
    if (WORD(0xb2bbb7d4u+0x28)!=0xb1850b4c || WORD(0xb2bbb7d4u+0x10)!=0x10968e18) return 0;
    if (extra && (WORD(0xb1850b4cu+0x14)!=0x90009u || WORD(0xb1850b4cu+0xc)!=0x116e2040u ||
        WORD(0xb1850b4cu+0x10)!=0x1171e958u || WORD(0xb1850b4cu+8)!=F2_ROOT_WIDGETS)) return 0;
    for (u32 i=0;i<AF_NATIVE_BUTTONS;++i) {
        const u32 *header=(const u32 *)af_menu_headers[i];
        if (WORD(af_menu_pages[i]+0x28)!=af_menu_headers[i] ||
            WORD(af_menu_pages[i]+0x10)!=af_menu_callback_tables[i] ||
            header[0]!=0x1030 || header[5]!=(0x70000u|af_menu_counts[i])) return 0;
        u32 map=WORD(header[4]+(af_menu_counts[i]-1)*4);
        u32 first=WORD(header[4]+4);
        if (WORD(map+(AF_MENU_NONE_EVENTS-1)*16)!=0x31a ||
            WORD(first+(AF_MENU_EVENTS-1)*16)!=0x31a) return 0;
    }
    for (u32 i=0;i<added;++i) {
        if (!actions[i]->prepare_choice) continue;
        struct z72_menu_page choice=actions[i]->prepare_choice();
        if (!initial->header) *initial=choice;
    }
    return 1;
}

void z72_f2_add_right(u32 events[][4],u32 count,u32 callback,u32 destination)
{
    /* The Setup list omits the alternate native Right event. */
    for (u32 i=0;i<4;++i) events[count][i]=events[count-1][i];
    events[count-1][0]=0x270;
    events[count-1][1]=callback;
    events[count-1][2]=0;
    events[count-1][3]=destination;
}

static u32 af_direct_pick(u32 a,u32 b,u32 c,u32 d)
{
    u32 page=CALL(0x1063c2b3u,u32,void)(),button=af_menu_button(page);
    if (button==AF_MENU_BUTTONS) return 1;
    u32 row=HALF(page+0x16)+HALF(page+0x18);
    if (row>=(af_menus[button].header[5]&0xffffu)) return 1;
    const struct z72_f2_action *action=af_menus[button].row_action[row];
    if (!action || action->open || !z72_f2_assign(action,button,1,a,b,c,d)) return 1;
    return button>=AF_NATIVE_BUTTONS ? af_extra_back(a,b,c,d) : 0;
}

static u32 af_stock_pick(u32 a,u32 b,u32 c,u32 d)
{
    u32 button=z72_f2_current_button();
    if (button<AF_NATIVE_BUTTONS || button>=AF_MENU_BUTTONS || !extra->stock->ready()) return 1;
    u32 row=HALF(F2_ROOT+0x16)+HALF(F2_ROOT+0x18);
    if (row>=(af_menus[button].header[5]&0xffffu)) return 1;
    u32 id=af_menus[button].rows[row][6],index=id-STOCK_ROW_ID;
    if (index>=Z72_F2_STOCK_ROWS) return 1;
    struct z72_f2_stock_choice choice=extra->stock->choice(button,index);
    if (!choice.row || !choice.value) return 1;
    if (choice.open) {
        u32 result=choice.open(button,choice.value);
        if (!result) stock_resume=id;
        return result;
    }
    if (!z72_f2_assign(extra->stock->action,button,choice.value,a,b,c,d)) return 1;
    return af_extra_back(a,b,c,d);
}

static void af_grid_restore_layout(void)
{
    /* The native focus handler chooses an eight- or nine-cell lens layout. */
    root_header[1]=(u32)root_layout;
    root_header[5]=(F2_ROOT_ROWS<<16)|F2_ROOT_ROWS;
}

static int af_grid_row_available(u32 row)
{
    return row<F2_ROOT_ROWS && (row!=F2_ROOT_NATIVE_ROWS-1 || WORD(0xb182507cu)!=1);
}

static void af_grid_draw_patch(u32 widget,const struct z72_f2_picture_patch *patch)
{
    u32 x=HALF(widget+0x10)+patch->x,y=HALF(widget+0x12)+patch->y;
    unsigned short rect[4]={x,y,x+patch->width,y+patch->height};
    WORD(widget+8)=patch->icon;
    CALL(0x1075428du,void,u32,const unsigned short *,u32,u32)(widget,rect,0,0);
}

static u32 af_grid_draw_rear(u32 widget,u32 predicate)
{
    u32 dirty=WORD(widget+0x44) && WORD(widget+0x28);
    u32 result=CALL(F2_BODY_DRAW,u32,u32,u32)(widget,predicate);
    if (!dirty || WORD(widget+8)!=F2_REAR || WORD(F2_ROOT+0x28)!=(u32)root_header ||
        WORD(widget+0x48)!=WORD(F2_ROOT+0xc)) return result;
    u32 key=HALF(F2_ROOT+0x16)+HALF(F2_ROOT+0x18)-F2_ROOT_NATIVE_ROWS;
    if (key>=Z72_F2_EXTRA_BUTTONS) return result;

    /* A hidden overlapping widget still clears its rectangle in the stock
     * painter. Submit only the opaque patches in the body widget's draw pass. */
    af_grid_draw_patch(widget,&extra->rear_cover);
    af_grid_draw_patch(widget,&extra->rear_highlight[key]);
    WORD(widget+8)=F2_REAR;
    return result;
}

static void af_grid_picture(const u32 *page,u32 row)
{
    u32 window=page[3];
    u32 body=CALL(0x10635cefu,u32,u32,u32)(F2_BODY,window);
    if (row>=F2_ROOT_NATIVE_ROWS) {
        u32 key=row-F2_ROOT_NATIVE_ROWS;
        u32 title=CALL(0x10635cefu,u32,u32,u32)(F2_TITLE_WIDGET,window);
        u32 description=CALL(0x10635cefu,u32,u32,u32)(F2_DESCRIPTION_WIDGET,window);
        CALL(0x106361cdu,void,u32,u32)(title,extra->title[key]);
        CALL(0x106361cdu,void,u32,u32)(description,af_description_label(page));
        CALL(0x106361cdu,void,u32,u32)(body,F2_REAR);
    }
    if (body) {
        WORD(body+0x4c)=row>=F2_ROOT_NATIVE_ROWS ? (u32)af_grid_draw_rear : F2_BODY_DRAW;
        WORD(body+0x44)=1;
        WORD(window+0x44)=1;
    }
}

static void af_grid_focus(const u32 *page,u32 row)
{
    CALL(0x106c1f8du,void,const u32 *,u32)(page,row);
    if (row<F2_ROOT_NATIVE_ROWS) {
        CALL(0x106c1fb3u,void,const u32 *,int)(page,0);
        af_grid_restore_layout();
    }
    af_grid_picture(page,row);
}

static void af_grid_root_init(const u32 *page)
{
    if (page[10]!=(u32)root_header) {
        af_menu_init(page);
        return;
    }
    u32 row=root_focus ? root_focus-1 : HALF((u32)page+0x16)+HALF((u32)page+0x18);
    root_focus=0;
    CALL(0x106c227bu,void,const u32 *)(page);
    af_grid_restore_layout();
    if (!af_grid_row_available(row)) row=0;
    for (u32 i=0;i<Z72_F2_EXTRA_BUTTONS;++i) {
        u32 index=F2_ROOT_NATIVE_ROWS+i;
        u32 widget=CALL(0x10634623u,u32,u32,u32,u32)(page[9],1,index);
        CALL(0x10637277u,void,u32)(widget);
        WORD(widget+0xc)=0;
        CALL(0x10636321u,void,u32)(widget);
        CALL(0x106395b5u,void,const u32 *,const u32 *,u32,u32)(page,root_rows[index],widget,index);
        CALL(0x106361cdu,void,u32,u32)(widget,extra->button_icon[i]);
    }
    CALL(0x10637dc7u,void,const u32 *,u32)(page,0);
    if (!af_grid_row_available(F2_ROOT_NATIVE_ROWS-1)) {
        u32 ring=CALL(0x10634623u,u32,u32,u32,u32)(page[9],1,F2_ROOT_NATIVE_ROWS-1);
        CALL(0x106361b7u,void,u32,u32)(ring,0);
    }
    af_grid_focus(page,row);
    af_menu_root_update(page);
}

static u32 af_grid_move(int step)
{
    const u32 *page=(const u32 *)CALL(0x1063c2b3u,u32,void)();
    if ((u32)page!=F2_ROOT || page[10]!=(u32)root_header) return 1;
    u32 row=HALF(F2_ROOT+0x16)+HALF(F2_ROOT+0x18);
    if (row>=F2_ROOT_ROWS) row=0;
    if (step) {
        int cells=step==2 || step==-2 ? (F2_ROOT_ROWS+1)&~1 : F2_ROOT_ROWS;
        do {
            int next=(int)row+step;
            if (next<0) next+=cells;
            else if (next>=cells) next-=cells;
            row=(u32)next;
        } while (!af_grid_row_available(row));
    } else if (!af_grid_row_available(row)) {
        row=0;
    }
    af_grid_focus(page,row);
    CALL(0x1061db25u,void,const u32 *)(page);
    return CALL(0x10635a8bu,u32,u32,u32,u32)(0x106355a1u,3,7);
}

static u32 af_grid_left(void) { return af_grid_move(-1); }
static u32 af_grid_right(void) { return af_grid_move(1); }
static u32 af_grid_up(void) { return af_grid_move(-2); }
static u32 af_grid_down(void) { return af_grid_move(2); }
static u32 af_grid_touch(void) { return af_grid_move(0); }

static u32 af_extra_open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    u32 page=CALL(0x1063c2b3u,u32,void)();
    if (page!=F2_ROOT || WORD(page+0x28)!=(u32)root_header) return 1;
    u32 row=HALF(page+0x16)+HALF(page+0x18);
    if (row<F2_ROOT_NATIVE_ROWS || row>=F2_ROOT_ROWS) return 1;
    root_focus=row+1;
    stock_resume=0;
    WORD(page+0x28)=(u32)af_menus[AF_NATIVE_BUTTONS+row-F2_ROOT_NATIVE_ROWS].header;
    CALL(0x1063ab75u,void,u32,u32)(2,F2_ROOT_ID);
    return 0;
}

static void af_prepare_grid(void)
{
    const u32 *stock=(const u32 *)0xb1850b4cu;
    const u32 *layout=(const u32 *)stock[1];
    const u32 (*widgets)[F2_WIDGET_WORDS]=(const void *)stock[2];
    for (u32 i=0;i<6;++i) root_header[i]=stock[i];
    /* Keep the native line centers at y=86 and 138. Each fixed rectangle
     * clears both lines even when the next selection needs only one. */
    for (u32 i=0;i<F2_ROOT_WIDGET_COUNT;++i) {
        for (u32 j=0;j<F2_WIDGET_WORDS;++j) root_widgets[i][j]=widgets[i][j];
        u32 id=widgets[i][7]>>16;
        if (id==F2_TITLE_WIDGET || id==F2_DESCRIPTION_WIDGET) {
            u32 y=F2_TEXT_TOP+(id==F2_DESCRIPTION_WIDGET ? F2_TEXT_HEIGHT : 0);
            root_widgets[i][4]=(widgets[i][4]&0xffffu)|(y<<16);
            root_widgets[i][5]=F2_TEXT_RIGHT|((y+F2_TEXT_HEIGHT)<<16);
        }
    }
    root_header[2]=(u32)root_widgets;
    root_layout[0]=F2_ROOT_ROWS;
    for (u32 i=0;i<3;++i) root_layout[i+1]=(u32)root_rects[i];
    af_grid_restore_layout();
    root_header[3]=(u32)root_rows;
    root_header[4]=(u32)root_maps;
    for (u32 row=0;row<F2_ROOT_ROWS;++row) {
        int added_button=row>=F2_ROOT_NATIVE_ROWS;
        u32 source=added_button ? 0 : row;
        const u32 *native=(const u32 *)WORD(stock[4]+4*source);
        u32 *item=root_rows[row];
        for (u32 i=0;i<7;++i) item[i]=WORD(stock[3]+28*source+4*i);
        if (added_button) {
            u32 key=row-F2_ROOT_NATIVE_ROWS;
            item[0]=extra->title[key];
            item[5]=extra->factory_icon[key];
            item[6]=FACTORY_ROW_ID+key;
        }
        /* Keep the native two-column widths and button artwork. The last
         * tile ends above the bottom of the 720 x 480 canvas. */
        u32 y=68+43*(row/2);
        for (u32 i=0;i<3;++i) {
            const u32 *rect=(const u32 *)layout[i+1]+2*(row%2);
            root_rects[i][row][0]=(rect[0]&0xffffu)|((y+(i!=0))<<16);
            root_rects[i][row][1]=(rect[1]&0xffffu)|((y+40-(i!=0))<<16);
        }
        for (u32 i=0;i<AF_MENU_EVENTS-1;++i) {
            u32 *entry=root_events[row][i];
            for (u32 col=0;col<4;++col) entry[col]=native[4*i+col];
            switch (entry[0]) {
            case 0x254: case 0x26e: entry[1]=(u32)af_grid_up; break;
            case 0x255: case 0x26f: entry[1]=(u32)af_grid_down; break;
            case 0x256: case 0x271: entry[1]=(u32)af_grid_left; break;
            case 0x257: case 0x270: entry[1]=(u32)af_grid_right; break;
            case 0x2cc: entry[1]=(u32)af_grid_touch; break;
            case 0x27d:
                if (added_button) {
                    entry[1]=(u32)af_extra_open;
                    entry[3]=0x430;
                }
                /* OK can also arrive as 0x25c. Keep the native confirm
                 * destination and use the same callback for both events. */
                root_events[row][AF_MENU_EVENTS-1][0]=0x25c;
                for (u32 col=1;col<4;++col) root_events[row][AF_MENU_EVENTS-1][col]=entry[col];
                break;
            }
        }
        for (u32 col=0;col<4;++col) root_events[row][AF_MENU_EVENTS][col]=native[4*(AF_MENU_EVENTS-1)+col];
        root_maps[row]=(u32)root_events[row];
    }
}

void z72_f2_install(void)
{
    if (!added) return;
    const u32 *setup=(const u32 *)Z72_SETUP_MENU;
    const u32 *generic=(const u32 *)WORD(0x118111bcu);
    static const u32 titles[]={0x2b2,0x2b3,0x4ba,0x4d5,0x70b};
    const u32 *title=(const u32 *)WORD(0xb18545fcu+8);
    u32 offset=0;
    u32 buttons=extra ? AF_MENU_BUTTONS : AF_NATIVE_BUTTONS;
    for (u32 button=0;button<buttons;++button) {
        int added_button=button>=AF_NATIVE_BUTTONS;
        const u32 *stock=(const u32 *)af_menu_headers[added_button ? 0 : button];
        u32 native_count=af_menu_counts[added_button ? 0 : button];
        unsigned char stock_indices[Z72_F2_STOCK_ROWS];
        u32 count=native_count;
        if (added_button) {
            count=1;
            for (u32 i=1;i<Z72_F2_STOCK_ROWS;++i)
                if (extra->stock->choice(button,i).row) stock_indices[count++]=(unsigned char)i;
            ++count; /* Default function. */
        }
        for (u32 i=0;i<6;++i) af_menus[button].header[i]=setup[i];
        for (u32 i=0;i<24;++i) af_menus[button].title[i]=title[i];
        af_menus[button].title[0]=added_button ? extra->title[button-AF_NATIVE_BUTTONS] : titles[button];
        af_menus[button].title[1]=1;
        u32 choices=0;
        for (u32 i=0;i<added;++i) {
            const struct z72_f2_action *action=actions[i];
            if (added_button && (action==extra->stock->action || action==extra->legacy_playback)) continue;
            if (available(action,button)) af_menus[button].row_action[++choices]=action;
        }
        for (u32 row=0;row<count+choices;++row) {
            /* Shortcuts follow the Press heading. The added keys then show
             * the stock Fn choices and the key's original behaviour. */
            const struct z72_f2_action *action=af_menus[button].row_action[row];
            u32 source=action || (added_button && row) ? native_count-1 : row ? row-choices : 0;
            struct z72_f2_stock_choice choice={0};
            u32 stock_index=0;
            if (added_button && row>choices && row<count+choices-1) {
                stock_index=stock_indices[row-choices];
                choice=extra->stock->choice(button,stock_index);
            }
            const u32 *record=choice.row ? choice.row : (const u32 *)stock[3]+7*source;
            u32 *item=af_menus[button].rows[row];
            for (u32 i=0;i<7;++i) item[i]=record[i];
            z72_menu_callback confirm=0;
            if (action) {
                item[0]=action->title;
                item[1]=item[2]=0xffff;
                item[4]=0x1001; item[5]=0xd7;
                item[6]=FIRST_ROW_ID+(row-1)*AF_MENU_BUTTONS+button;
                confirm=action->open ? action->open : af_direct_pick;
            } else if (choice.row) {
                item[1]=item[2]=0xffff;
                item[6]=STOCK_ROW_ID+stock_index;
                if (choice.value) confirm=af_stock_pick;
                else item[0]=extra->dial_label;
            } else if (added_button && row) {
                item[0]=extra->factory_label;
                item[4]=0x1001;
                item[5]=extra->factory_icon[button-AF_NATIVE_BUTTONS];
                item[6]=FACTORY_ROW_ID+button-AF_NATIVE_BUTTONS;
                confirm=af_menu_clear;
            }
            const u32 *native=(const u32 *)WORD(stock[4]+source*4);
            /* A direct assignment on a native button uses the stock confirmation exit. */
            u32 confirm_destination=action && !action->open && !added_button ? 0x431 : 0x430;
            for (u32 i=0;i<AF_MENU_EVENTS;++i) {
                u32 *entry=af_menu_events[offset+row][i];
                for (u32 col=0;col<4;++col) entry[col]=generic[i*4+col];
                u32 ev=entry[0];
                int pick=ev==0x257 || ev==0x25c || ev==0x27d;
                if (pick || ev==0x252 || ev==0x27f) {
                    entry[1]=entry[2]=0; entry[3]=0x430;
                    if (added_button || action) {
                        if (pick) {
                            entry[1]=(u32)confirm;
                            entry[3]=confirm_destination;
                        }
                    } else {
                        /* Preserve the original confirmation and help routes for stock keys. */
                        u32 wanted=ev==0x25c ? 0x257 : ev;
                        for (u32 j=0;j<AF_MENU_EVENTS && native[j*4]!=0x31a;++j) {
                            if (native[j*4]!=wanted) continue;
                            for (u32 col=1;col<4;++col) entry[col]=native[j*4+col];
                            break;
                        }
                        if (pick && source==native_count-1) entry[1]=(u32)af_menu_clear;
                    }
                }
                if (added_button && (ev==0x256 || ev==0x271 || ev==0x2cf)) {
                    entry[1]=(u32)af_extra_back;
                    entry[2]=0;
                    entry[3]=0x430;
                }
            }
            if (confirm)
                z72_f2_add_right(af_menu_events[offset+row],AF_MENU_EVENTS,(u32)confirm,confirm_destination);
            af_menus[button].maps[row]=(u32)af_menu_events[offset+row];
        }
        offset+=count+choices;
        for (u32 i=0;i<5;++i)
            af_menus[button].callbacks[i]=added_button ? 0 : WORD(af_menu_callback_tables[button]+i*4);
        af_menus[button].callbacks[0]=(u32)af_menu_init;
        af_menus[button].header[2]=(u32)af_menus[button].title;
        af_menus[button].header[3]=(u32)af_menus[button].rows;
        af_menus[button].header[4]=(u32)af_menus[button].maps;
        af_menus[button].header[5]=0x80000u|(count+choices);
    }
    if (extra) af_prepare_grid();
    for (u32 i=0;i<5;++i) af_root_callbacks[i]=WORD(0x10968e18u+i*4);
    af_root_callbacks[0]=extra ? (u32)af_grid_root_init : (u32)af_menu_root_init;
    af_root_callbacks[4]=(u32)af_menu_root_update;
    __asm__ volatile("dmb sy" ::: "memory");
    for (u32 i=0;i<AF_NATIVE_BUTTONS;++i) {
        WORD(af_menu_pages[i]+0x10)=(u32)af_menus[i].callbacks;
        WORD(af_menu_pages[i]+0x28)=(u32)af_menus[i].header;
    }
    if (extra) WORD(F2_ROOT+0x28)=(u32)root_header;
    WORD(F2_ROOT+0x10)=(u32)af_root_callbacks;
}
