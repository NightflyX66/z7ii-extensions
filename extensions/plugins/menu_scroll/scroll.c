/* SPDX-License-Identifier: MIT */
/* Z 7II C 1.70. GuiMnu owns the widget tree, row map and animation state.
 * The display task updates the thumb and signals viewport completion. */
#include "diagnostics.h"
#include "extension_settings.h"
#include "features.h"
#include "inline_call.h"
#include "menu_font.h"
#include "menu_input.h"
#include "menu_scroll_trace.h"
#include "motion.h"
#include "setup_switch.h"
#include "title_glyphs.h"

typedef z72_u32 u32;
typedef unsigned short u16;
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(volatile u16 *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    TOUCH=0xb181c528u, VIEW=0xb201bc74u, SAVED=0xb181b5ccu,
    LIST_BOUNDS=0x1063a359u, LIST_PAGE=0x1063a1ebu, LIST_TOUCH=0x10622e8du,
    PRESS=1, DRAG=2, FLICK=3, DRAGGING=1, SETTLING=2,
    INPUT_EVENT=3, DRAW_EVENT=7
};

struct touch_view {
    u16 top,focus;
    u32 page,index,count,horizontal;
    int start;
    u32 source,source_size;
    struct scroll_rect bounds;
    u32 bitmap,bitmap_size;
    struct scroll_rect lcd;
    u32 screen_size;
    struct scroll_rect output;
    int offset,low,high;
    u32 before,after;
};
_Static_assert(__builtin_offsetof(struct touch_view,lcd)==0x30,"C 1.70 LCD viewport");
_Static_assert(sizeof(struct touch_view)==0x58,"C 1.70 touch view");
static volatile struct touch_view *const view=(volatile struct touch_view *)VIEW;

static const struct z72_inline_site press_site={
    .site=0x1044ff20u,.original=0xffb4f1d2u,.continuation=0x68e8e042u,.island=0x100ffc78u
};
static const struct z72_inline_site touch_site={
    .site=0x1044ff74u,.original=0xff8af1d2u,.continuation=0x68606020u,.island=0x100ffc48u
};
static const struct z72_inline_site viewport_site={
    .site=0x10623726u,.original=0xff73f013u,.continuation=0xb0059802u,.island=0x100ffc40u
};
static const struct z72_inline_site refresh_site={
    /* The touch viewport binds mode 2. Both the initial submission and
     * interpolated updates call the same presenter in this path. */
    .site=0x10578428u,.original=0xf8b0f7ffu,.continuation=0x26007822u,.island=0x100ffc38u
};
static const struct z72_inline_site release_site={
    .site=0x10622fe0u,.original=0xfc18f7ffu,.continuation=0xe002e02bu,.island=0x100ffc70u
};
static const struct z72_inline_site origin_site={
    .site=0x1063a122u,.original=0xfbcdf7feu,.continuation=0x1b304604u,.island=0x100ffc68u
};
static const struct z72_inline_site bar_site={
    .site=0x106386feu,.original=0xff91f7ffu,.continuation=0x0000f8bdu,.island=0x100ffc60u
};
static const struct z72_inline_site thumb_site={
    .site=0x10739e86u,.original=0xfdcff7ffu,.continuation=0x1008f9bdu,.island=0x100ffc58u
};
static const struct z72_inline_site action_site={
    .site=0x1044e864u,.original=0xfee7f7ffu,.continuation=0xf5b44605u,.island=0x100ffc50u
};
static enum z72_inline_result touch_hook,release_hook,origin_hook,bar_hook;
static enum z72_inline_result action_hook,thumb_hook,press_hook,viewport_hook;
static enum z72_inline_result refresh_hook;
static u32 bar_widget,bar_count;
static int bar_last,bar_slots;

struct rows {
    unsigned char raw[SCROLL_MAX_ITEMS];
    int last,top,focus,slots;
};
static struct {
    struct rows rows;
    struct scroll_glide glide;
    u32 page,clock,elapsed;
    int pitch,height,origin,position,coasting,drawing;
    u32 parked;
    int resume,first_offset,painted,prepared;
} list;
static struct {
    int offset,top;
    u32 widgets,header;
} rest;
static struct scroll_drag drag;
static struct scroll_sweep sweep;
static struct {
    u32 time,widget,header,widgets,first;
    int x,y,last_x,last_y,deferred,brake;
    u32 saved[15];
} press;
static u32 presented,glides,refills;
static u32 flicks,release_only,quick_flicks,late_flicks;
static u32 move_gaps,move_ms,last_move;
static u32 long_swipes,edge_frames,brakes,key_stops,last_key,tail_flicks;
static u32 first_move_ms,first_draw_ms,last_drag_px,last_glide_px;

static u32 animation_enabled;
static u32 pending_enable;

static u32 enabled(void) { return __atomic_load_n(&animation_enabled,__ATOMIC_ACQUIRE); }

static u32 now(void) { return CALL(0x1062e59du,u32,void)(); }

/* C 1.70 keeps the last submitted viewport and the interpolated LCD
 * position separately. Read the latter only for our own bitmap. */
static int lcd_y(void)
{
    return view->bitmap && WORD(0xb1d66934u)==view->bitmap ? HALF(0xb1d6693eu) : -1;
}

#include "live_thumb.h"

#if Z72_MENU_SCROLL_TRACE
/* Sample only volatile display state from the trace worker. Never take
 * the LCD lock or call a menu routine from that task. */
int z72_scroll_trace_display(void)
{
    u32 state=WORD(TOUCH+4);
    if ((state!=DRAGGING && state!=SETTLING) || WORD(TOUCH+0x18)!=LIST_BOUNDS ||
        view->horizontal) return 0;
    int y=lcd_y();
    if (y>=0) SCROLL_TRACE("LCD",state,y,view->lcd.y,view->offset,WORD(0xb1d66964u),
                           __atomic_load_n(&track.visible,__ATOMIC_ACQUIRE),
                           __atomic_load_n(&track.refreshes,__ATOMIC_ACQUIRE),WORD(0xb1d66960u));
    return 1;
}

static void trace_touch(const unsigned char *packet,u32 page)
{
    int x=(short)HALF((u32)packet+0x12),y=(short)HALF((u32)packet+0x14);
    int moving=(packet[9]==DRAG || packet[9]==FLICK) && x>=0 && x<720 &&
               y>=0 && y<480 && (x || y);
    SCROLL_TRACE("TOUCH",packet[9],packet[8],packet[10],WORD((u32)packet+0x38)==1,
                 moving ? x-press.x : 0,moving ? press.y-y : 0,page ? HALF(page+2) : 0,WORD(TOUCH+4));
}
#endif

/* The group flag on Custom Settings affects button navigation. Touch
 * scrolling only needs a single column of evenly spaced, live widgets. */
static int layout_pitch(u32 page)
{
    if (!page || HALF(page)!=2 || !WORD(page+4) || !HALF(page+0x14) || !WORD(page+0x24)) return 0;
    u32 header=WORD(page+0x28);
    if (!header) return 0;
    u32 count=HALF(header+0x14),slots=HALF(header+0x16),layout=WORD(header+4);
    if (count<=slots || count>SCROLL_MAX_ITEMS || !layout || HALF(layout)!=slots) return 0;
    return scroll_pitch((const struct scroll_rect *)WORD(layout+4),slots);
}

/* Use Nikon's visibility predicate, including disabled rows. */
static int map_rows(u32 page,u32 cursor,struct rows *r)
{
    int pitch=layout_pitch(page);
    if (!pitch) return 0;
    u32 count=HALF(WORD(page+0x28)+0x14);
    int n=0;
    u32 first=HALF(page+0x18);
    r->top=r->focus=-1;
    for (u32 i=0;i<count;++i) {
        if (!CALL(0x10638563u,u32,u32,u32,u32)(page,i,0x50002)) continue;
        if (i==first) r->top=n;
        if (i==cursor) r->focus=n;
        r->raw[n++]=i;
    }
    r->slots=HALF(WORD(page+0x28)+0x16);
    r->last=n-r->slots;
    return r->last>0 && r->top>=0 && r->focus>=0 ? pitch : 0;
}

static int at_rest(u32 page)
{
    return rest.offset && page==list.page && page==view->page &&
        WORD(page+0x24)==rest.widgets && WORD(page+0x28)==rest.header &&
        HALF(page+0x18)==list.rows.raw[rest.top];
}

#include "row_cache.h"

static void align_window(int top);

/* Keep taps in place and reveal one row when the cursor crosses an edge. */
static u32 follow_cursor(u32 page,u32 cursor)
{
    struct rows r;
    if (enabled() && page==list.page && map_rows(page,cursor,&r)) {
        if (at_rest(page) && r.top==rest.top && r.last==list.rows.last && r.slots==list.rows.slots)
            align_window(rest.top);
        list.parked=0;
        rest.offset=0;
        return r.raw[scroll_follow(r.top,r.focus,r.last,r.slots)];
    }
    return CALL(0x106388c1u,u32,u32,u32)(page,cursor);
}

/* Give the scrollbar one position per logical pixel. Nikon's separate
 * page counter in touch setup stays intact. */
__attribute__((used,noinline))
static void scrollbar(u32 page,u16 *index,u16 *count,u32 widget)
{
    struct rows r;
    /* The widget layout calls us for every refill. Reuse this gesture's
     * visible indices while drawing, including a clipped end window. */
    int pitch;
    u32 animate=enabled();
    if (animate && page==list.page && list.drawing) {
        pitch=list.pitch;
        bar_last=list.rows.last;
        bar_slots=list.rows.slots;
        *index=(list.drawing-1)*pitch;
    } else if (animate && page && (pitch=map_rows(page,HALF(page+0x18)+HALF(page+0x16),&r))) {
        bar_last=r.last;
        bar_slots=r.slots;
        *index=scroll_clamp(r.top,0,r.last)*pitch;
        if (at_rest(page) && r.top==rest.top && r.top<r.last && pitch==list.pitch)
            *index+=rest.offset;
    } else {
        bar_widget=0;
        CALL(0x10638625u,void,u32,u16 *,u16 *)(page,index,count);
        return;
    }
    bar_widget=widget;
    *count=bar_count=bar_last*pitch+1;
}

/* Nikon uses the same count for position and size, making the thumb
 * half a track tall for nine rows. Supply the visible fraction as the
 * per-draw minimum. The widget and shared graphic stay unmodified. */
__attribute__((used,noinline))
static void thumb_size(const struct scroll_rect *bounds,short *size,u32 widget)
{
    CALL(0x10739a29u,void,const struct scroll_rect *,short *)(bounds,size);
    if (!enabled() || !widget || widget!=bar_widget || WORD(widget+0x98)!=0 ||
        WORD(widget+0xa0)!=bar_count || bar_count<=1) return;
    int track=(short)HALF(widget+0x16)-(short)HALF(widget+0x12);
    if (track>size[1] && track<=480)
        size[1]=scroll_thumb(track,bar_last,size[1],bar_slots);
}

/* Both C 1.70 callers hold the scrollbar widget in r4. */
__attribute__((naked)) static void bar_layout(void)
{
    __asm__ volatile("mov r3,r4\n b.w scrollbar");
}

__attribute__((naked)) static void bar_measure(void)
{
    __asm__ volatile("mov r2,r4\n b.w thumb_size");
}

static void show_window(int top,int highlight)
{
#if Z72_MENU_SCROLL_TRACE
    u32 begin=now();
#endif
    const struct rows *r=&list.rows;
    u32 first=r->raw[top],cursor=r->raw[scroll_focus(r->top,r->focus,top,r->slots)];
    if (HALF(list.page+0x18)!=first || HALF(list.page+0x16)!=cursor-first) {
        list.drawing=top+1;
        CALL(0x10639f19u,void,u32,u32,u32)(list.page,first,cursor-first);
        list.drawing=0;
    }
#if Z72_MENU_SCROLL_TRACE
    u32 bound=now();
#endif
    CALL(0x106389a1u,void,u32,u32,u32)(list.page,cursor,highlight);
#if Z72_MENU_SCROLL_TRACE
    u32 focused=now();
#endif
    CALL(0x1061db49u,void,u32)(list.page);
#if Z72_MENU_SCROLL_TRACE
    u32 painted=now();
    SCROLL_TRACE("COST",top,bound-begin,focused-bound,painted-focused,painted-begin);
    u32 root=WORD(list.page+0xc);
    u32 help=root ? CALL(0x10635cefu,u32,u32,u32)(9,root) : 0;
    SCROLL_TRACE("WINDOW",HALF(list.page+2),top,first,cursor,highlight,
                 help ? (int)WORD(help+0x2c) : -1,list.origin,list.coasting);
#endif
}

static u32 cursor_widget(u32 page)
{
    u32 widgets=WORD(page+0x24),header=WORD(page+0x28);
    u32 raw=HALF(page+0x18)+HALF(page+0x16);
    if (!widgets || !header || !HALF(page+0x14) || raw>=HALF(header+0x14)) return 0;
    return CALL(0x10634623u,u32,u32,u32,u32)(widgets,1,raw);
}

static void cursor_visible(u32 page,u32 visible)
{
    CALL(0x106389a1u,void,u32,u32,u32)(page,HALF(page+0x18)+HALF(page+0x16),visible);
    CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
}

/* Return the logical canvas to Nikon's native slots. Rebind even
 * when the first index hasn't changed, so no shifted pixels survive. */
static void align_window(int top)
{
    saved_rows.bitmap=0;
    rest.offset=0;
    if (top==rest.top) {
#if Z72_MENU_SCROLL_TRACE
        u32 begin=now();
#endif
        CALL(0x10637dc7u,void,u32,u32)(list.page,1);
        CALL(0x10637dc7u,void,u32,u32)(list.page,0);
        CALL(0x106386d7u,void,u32)(list.page);
        SCROLL_TRACE("ALIGN",top,now()-begin);
    }
    show_window(top,0);
}

/* A reused page or a new visibility filter can give the same screen
 * coordinates different meanings. Only translate taps on our old rows. */
static int same_window(u32 page)
{
    struct rows r;
    if (!at_rest(page) || !list.parked || cursor_widget(page)!=list.parked ||
        CALL(0x1063619du,u32,u32)(list.parked) ||
        map_rows(page,HALF(page+0x18)+HALF(page+0x16),&r)!=list.pitch ||
        r.top!=rest.top || r.top>=r.last || r.last!=list.rows.last || r.slots!=list.rows.slots) return 0;
    for (int i=r.top;i<=r.top+r.slots;++i)
        if (r.raw[i]!=list.rows.raw[i]) return 0;
    return 1;
}

/* After a swipe, OK or Right should reveal the cursor before it can open
 * anything. A tap already puts focus on the touched widget. Other events,
 * including arrow navigation, stay with the original menu dispatcher. */
static u32 menu_action(u32 page,u32 event)
{
    u32 (*native)(u32,u32)=CALL(0x1044e637u,u32,u32,u32);
    if (!enabled()) return native(page,event);
    if (saved_rows.bitmap) {
        /* Native completion calls render(commit), notifies the menu,
         * then leaves SETTLING. Forward the notification normally.
         * The next drag still has to validate both copies of the rows. */
        u32 state=WORD(TOUCH+4);
        int parked=list.parked && saved_rows.bitmap==view->bitmap && at_rest(page);
        int keep=scroll_keep_rows(event,state==SETTLING,parked);
        if (!keep) saved_rows.bitmap=0;
        SCROLL_TRACE("NOTICE",event==SCROLL_ROW_CHANGED,state,parked,keep);
    }
    int confirm=event==0x257 || event==0x25c || event==0x270 || event==0x27d;
    if (rest.offset) {
        if (!at_rest(page)) rest.offset=0;
        else if (confirm || (event>=0x255 && event<=0x25c)) {
            if (same_window(page)) align_window(rest.top);
            else rest.offset=0;
        }
    }
    if (list.parked && page==list.page && confirm) {
        u32 widget=cursor_widget(page);
        u32 parked=list.parked;
        list.parked=0;
        if (widget==parked && !CALL(0x1063619du,u32,u32)(widget)) {
            cursor_visible(page,1);
            return 0x430;
        }
    }
    return native(page,event);
}

static int lcd_pixels(int pixels)
{
    int span=list.rows.slots*list.pitch;
    return scroll_div(pixels*list.height+span/2,span);
}

/* The gesture bitmap goes away when Nikon thaws the menu. Copy its
 * visible rectangle back to the list canvas before that last submission.
 * Keep the header, tabs and scrollbar on the normal widget path. */
static void park_window(int top)
{
    int offset=list.position-top*list.pitch;
    if (!offset) return;
    int dy=list.position-list.origin*list.pitch;
    struct scroll_rect crop=view->lcd,dest=view->bounds;
    crop.right=view->output.right; /* Exclude the temporary moving thumb. */
    crop.y=list.height+(dy<0 ? -lcd_pixels(-dy) : lcd_pixels(dy));
    crop.bottom=crop.y+list.height;
    if (crop.y<0 || crop.bottom>(int)(view->bitmap_size>>16)) return;
    rest.offset=offset;
    rest.top=top;
    rest.header=WORD(list.page+0x28);
    rest.widgets=WORD(list.page+0x24);
    CALL(0x106386d7u,void,u32)(list.page);
    CALL(0x1061db49u,void,u32)(list.page);
#if Z72_MENU_SCROLL_TRACE
    u32 begin=now();
#endif
    int saved=save_rows(top,crop.y);
#if Z72_MENU_SCROLL_TRACE
    u32 copied=now();
#endif
    copy_area(0,&crop,&dest);
#if Z72_MENU_SCROLL_TRACE
    u32 parked=now();
#endif
    if (saved==1) {
        saved_rows.parked=row_stamp(view->source,720,dest);
        saved_rows.time=now();
        saved_rows.bitmap=view->bitmap;
    }
    SCROLL_TRACE("SAVE",top,saved,copied-begin,parked-copied,now()-parked);
}

/* Nikon requests three bitmap slots during a drag. A partially overlapping
 * window contributes only the rows that are missing from the center. */
static void render(u32 page,u32 slot,u32 commit,struct scroll_rect *area)
{
    if (page!=list.page || page!=view->page || slot>2) {
        close_track();
        WORD(TOUCH+0x1c)=LIST_PAGE;
        list.coasting=0;
        CALL(LIST_PAGE,void,u32,u32,u32,struct scroll_rect *)(page,slot,commit,area);
        return;
    }
    if (commit) {
        close_track();
        saved_rows.bitmap=0;
        int landed=list.coasting;
        int top=landed ? (int)scroll_div(list.position,list.pitch) : list.rows.top;
        list.coasting=0;
        WORD(TOUCH+0x1c)=LIST_PAGE;
        show_window(top,!landed);
        list.parked=landed ? cursor_widget(page) : 0;
        if (list.parked) park_window(top);
        SCROLL_TRACE("COMMIT",HALF(page+2),landed,top,rest.offset,list.position,
                     list.glide.end,list.parked!=0,HALF(page+0x16));
        HALF(SAVED+2)=HALF(page+0x18);
        HALF(SAVED+4)=HALF(page+0x16);
        return;
    }
    struct scroll_strip strip=scroll_strip(list.origin,list.rows.last,(int)slot-1,list.rows.slots);
    if (!strip.rows) {
        *area=(struct scroll_rect){0};
        return;
    }
    *area=view->bounds;
    area->y+=strip.skip*list.pitch;
    area->bottom=area->y+strip.rows*list.pitch;
    if (rest.offset && slot==1) {
        /* The row map was just validated in prepare_list(). The scrollbar
         * can reuse it while we redraw the first unshifted window. */
        list.drawing=strip.top+1;
#if Z72_MENU_SCROLL_TRACE
        u32 begin=now();
#endif
        int restored=restore_rows(strip.top);
        if (restored==1) {
            sweep.reused=1;
            CALL(0x106386d7u,void,u32)(page);
        }
        SCROLL_TRACE("RESTORE",strip.top,restored,now()-begin);
        if (restored!=1) align_window(strip.top);
        list.drawing=0;
    }
    else show_window(strip.top,0);
    list.painted=strip.top;
}

static int prepare_list(int dy)
{
    if (WORD(TOUCH+0x1c)!=LIST_PAGE) return 0;
    u32 page=view->page;
    int pitch=map_rows(page,view->top+view->focus,&list.rows);
    int height=view->lcd.bottom-view->lcd.y;
    if (!pitch || !view->bitmap || !view->source ||
        height<=0 || height>682 || (int)(view->bitmap_size>>16)<3*height ||
        view->bounds.x<0 || view->bounds.right<=view->bounds.x ||
        view->bounds.right>(short)view->source_size || view->bounds.y<0 ||
        view->bounds.bottom>(short)(view->source_size>>16) ||
        view->lcd.x<0 || view->lcd.right<=view->lcd.x || view->lcd.right>(short)view->bitmap_size ||
        view->bounds.bottom-view->bounds.y!=list.rows.slots*pitch) return 0;
    /* A shortcut to the last custom group may leave empty slots at the
     * bottom. Anchor the drag at the last complete window. */
    if (list.rows.top>list.rows.last) list.rows.top=list.rows.last;
    list.resume=at_rest(page) && rest.top==list.rows.top && rest.top<list.rows.last &&
        pitch==list.pitch ? rest.offset : 0;
    if (!list.resume) rest.offset=0;
    /* A downward swipe can start with a sliver of the following row
     * still visible at the bottom. Anchor at the next whole row with
     * a negative offset. This is the same physical crop, now covered
     * by the center and preceding slot alone. */
    list.origin=list.rows.top;
    if (dy<0 && list.resume+dy>0) {
        ++list.origin;
        list.resume-=pitch;
    }
    view->start+=list.resume;
    list.page=page;
    list.pitch=pitch;
    list.height=height;
    list.painted=-1;
    list.prepared=0;
    list.first_offset=scroll_first_frame(list.resume,dy,list.origin,list.rows.last,pitch);
    SCROLL_TRACE("BEGIN",HALF(page+2),list.origin,list.rows.last,list.rows.slots,pitch,
                 list.resume,list.first_offset,height);
    list.parked=0;
    WORD(TOUCH+0x1c)=(u32)render;
    return 1;
}

static int valid_point(int x,int y)
{
    return x>=0 && x<720 && y>=0 && y<480 && (x || y);
}

static void list_touch(const unsigned char *packet,u32 widget)
{
    unsigned kind=packet[9];
    int x=(short)HALF((u32)packet+0x12),y=(short)HALF((u32)packet+0x14);
    if (kind==PRESS && packet[8]==1) {
        if (WORD(TOUCH+0x1c)==(u32)render) WORD(TOUCH+0x1c)=LIST_PAGE;
        press.time=now();
        press.widget=widget;
        press.x=press.last_x=x;
        press.y=press.last_y=y;
        drag=(struct scroll_drag){press.time,y,0};
        sweep=(struct scroll_sweep){.moved=press.time,.y=y};
        last_move=0;
        return;
    }
    if ((kind!=DRAG && kind!=FLICK) || WORD(TOUCH+0x18)!=LIST_BOUNDS ||
        view->horizontal || view->count<2 || packet[8]>1) {
        press.widget=0;
        return;
    }
    u32 tick=now();
    if (packet[8]) {
        if (last_move) {
            __atomic_fetch_add(&move_gaps,1,__ATOMIC_RELAXED);
            __atomic_fetch_add(&move_ms,tick-last_move,__ATOMIC_RELAXED);
        }
        last_move=tick;
        if (valid_point(x,y)) {
            press.last_x=x;
            press.last_y=y;
            scroll_sample(&drag,y,tick);
        }
        if (WORD((u32)packet+0x38)==1) {
            int dy=press.y-y;
            if (!valid_point(x,y) || scroll_abs(x-press.x)>=scroll_abs(dy)) dy=0;
            prepare_list(dy);
        }
        return;
    }

    u32 start_widget=press.widget;
    press.widget=0;
    if (kind!=FLICK) return;
    __atomic_fetch_add(&flicks,1,__ATOMIC_RELAXED);
    u32 state=WORD(TOUCH+4);
    if (!state) __atomic_fetch_add(&release_only,1,__ATOMIC_RELAXED);
    if (state==DRAGGING && tick-drag.time>=88)
        __atomic_fetch_add(&late_flicks,1,__ATOMIC_RELAXED);
    if (drag.time!=press.time || !start_widget || start_widget!=widget ||
        !valid_point(x,y) ||
        (short)HALF((u32)packet+0x28)!=press.x || (short)HALF((u32)packet+0x2a)!=press.y) return;
    int carry=scroll_quick_flick(x-press.x,press.y-y,tick-press.time,packet[10],
                                 view->bounds.bottom-view->bounds.y);
    if (!carry) return;
    if (!state) {
        /* C 1.70 routes a release with no prior drag through the tap
         * handler. Start its normal viewport here, before that decision.
         * The original release packet then reaches release() exactly once. */
        if (last_move || (short)view->start!=press.y || !prepare_list(0)) return;
        __atomic_store_n(&first_move_ms,tick-press.time,__ATOMIC_RELAXED);
        WORD(TOUCH+0xc)=0;
        CALL(0x10623685u,void,const unsigned char *,u32,u32)(packet,list.page,widget);
        __atomic_store_n(&first_draw_ms,now()-tick,__ATOMIC_RELAXED);
    } else if (state!=DRAGGING || WORD(TOUCH+0x1c)!=(u32)render) return;
    drag=(struct scroll_drag){now(),y,carry};
    SCROLL_TRACE("QUICK",carry,tick-press.time,state);
    __atomic_fetch_add(&quick_flicks,1,__ATOMIC_RELAXED);
}

static u32 native_touch(const unsigned char *packet,u32 page,u32 *widget)
{
    return CALL(LIST_TOUCH,u32,const unsigned char *,u32,u32 *)(packet,page,widget);
}

/* Defer selection on every scrollable list. Pressing a different row
 * would otherwise redraw its highlight and Help before we know whether
 * the finger is scrolling. Leave tab activation to the native handler. */
static int defer_press(u32 page)
{
    if (!page || WORD(TOUCH+0x18)!=LIST_BOUNDS || WORD(TOUCH+0x1c)!=LIST_PAGE ||
        WORD(TOUCH+4) || !WORD(page+0xc) || !CALL(0x1061dafbu,u32,u32)(page)) return 0;
    if (rest.offset && at_rest(page))
        return same_window(page) && press.x>=view->bounds.x && press.x<view->bounds.right &&
            press.y>=view->bounds.y && press.y<view->bounds.bottom;
    return layout_pitch(page)!=0;
}

static u32 confirm_tap(const unsigned char *packet,u32 page,u32 *widget)
{
    saved_rows.bitmap=0;
    if (press.brake) return 0;
    if (rest.offset) {
        if (!same_window(page)) return 0;
        int y=press.y,index=-1;
        int shift=scroll_tap(&y,view->bounds.bottom,list.pitch,rest.offset);
        HALF((u32)press.saved+0x14)=HALF((u32)press.saved+0x2a)=y;
        align_window(rest.top+shift);
        *widget=CALL(0x1063bf83u,u32,u32,const void *,int *)
            (page,(unsigned char *)press.saved+0x12,&index);
        if (!*widget || index<0) {
            CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
            return 0;
        }
    }
    list.parked=0;
    native_touch((const unsigned char *)press.saved,page,widget);
    return native_touch(packet,page,widget);
}

static u32 dispatch_touch(const unsigned char *packet,u32 page,u32 *widget)
{
    if (!enabled()) return native_touch(packet,page,widget);
#if Z72_MENU_SCROLL_TRACE
    trace_touch(packet,page);
#endif
    unsigned kind=packet[9],down=packet[8];
    if (kind==PRESS && down==1) {
        press.deferred=press.brake=0;
        list_touch(packet,*widget);
        if (defer_press(page)) {
            /* Preserve Nikon's original packet and initialize its drag view
             * without selecting a widget under the unshifted coordinates. */
            if (!at_rest(page)) rest.offset=0;
            press.header=WORD(page+0x28);
            press.widgets=WORD(page+0x24);
            press.first=HALF(page+0x18);
            for (int i=0;i<15;++i) press.saved[i]=WORD((u32)packet+4*i);
            CALL(0x10622635u,void,const unsigned char *,u32)(packet,*widget);
            CALL(0x10622cb3u,void,const unsigned char *,u32,u32)(packet,page,*widget);
            if (!view->horizontal && view->count>=2) {
                WORD(TOUCH+0xc)=0;
                press.deferred=1;
                return 1;
            }
        }
        saved_rows.bitmap=0;
        rest.offset=0;
        return native_touch(packet,page,widget);
    }
    if (press.deferred) {
        press.deferred=0;
        if (!page || page!=view->page || WORD(page+0x28)!=press.header ||
            WORD(page+0x24)!=press.widgets || HALF(page+0x18)!=press.first) return 0;
        if (kind==PRESS && !down) return confirm_tap(packet,page,widget);
    }
    list_touch(packet,*widget);
    u32 result=native_touch(packet,page,widget);
    /* The initial bitmap draw can block input dispatch. Measure idle time
     * from when the menu was ready to process the next movement. */
    if (down==1 && (kind==DRAG || kind==FLICK) && WORD(TOUCH+4)==DRAGGING &&
        WORD(TOUCH+0x1c)==(u32)render) {
        u32 ready=now();
        if (WORD((u32)packet+0x38)==1) {
            __atomic_store_n(&first_move_ms,last_move-press.time,__ATOMIC_RELAXED);
            __atomic_store_n(&first_draw_ms,ready-last_move,__ATOMIC_RELAXED);
        }
        if (scroll_moved(&sweep,press.last_y,last_move)) {
            if (sweep.count==1) sweep.first_draw=ready-last_move;
            sweep.moved=ready;
        }
        SCROLL_TRACE("MOVE",ready-last_move,last_move-press.time,drag.carry,
                     view->offset-list.pitch*list.rows.slots,view->lcd.y,lcd_y(),sweep.count,sweep.direction);
    }
    return result;
}

/* A recycled middle slot can also be short at an end. The stock drag
 * copier stretches that slot to full height, so give the underlying blit
 * the exact source and destination rectangles for each refill. */
static void fill(int slot,int origin)
{
    struct scroll_strip strip=scroll_strip(origin,list.rows.last,slot-1,list.rows.slots);
    if (!strip.rows) return;
    if (list.painted!=strip.top) {
        show_window(strip.top,0);
        list.painted=strip.top;
    }
    struct scroll_rect area=view->bounds;
    area.y+=strip.skip*list.pitch;
    area.bottom=area.y+strip.rows*list.pitch;
    int height=lcd_pixels(area.bottom-area.y);
    int y=slot*list.height;
    if (origin+(slot-1)*list.rows.slots<0) y+=list.height-height;
    struct scroll_rect dest={0,y,(short)view->bitmap_size,y+height};
    area.x=0;
    area.right=(short)view->source_size;
    copy_area(1,&area,&dest);
}

/* Near a boundary the LCD is interpolating through the last two slots.
 * Copy the boundary window into the unused slot, then paint the next
 * window on the GUI canvas while that interpolation finishes. Do not
 * change the origin or overwrite the visible center until the switch. */
static void prepare_roll(int offset)
{
    int dir=offset<0 ? -1 : 1,slots=list.rows.slots;
    int edge=list.origin+dir*slots;
    if (list.prepared || scroll_abs(offset)<(slots-1)*list.pitch ||
        dir*(list.glide.end-edge*list.pitch)<=0 || list.painted!=edge) return;
    int y=lcd_y();
    if (y<0 || y>2*list.height || dir*(y-list.height)<0) return;
    int origin=edge+dir*slots;
    struct scroll_strip center=scroll_strip(origin,list.rows.last,0,slots);
    if (!center.rows) return;
    SCROLL_TRACE("PREPARE",list.position,edge,dir,center.top,y);
    fill(1-dir,origin);
    show_window(center.top,0);
    list.painted=center.top;
    list.prepared=dir;
}

static void request_frame(void)
{
    __atomic_store_n(&presented,1,__ATOMIC_RELEASE);
    u32 id=CALL(0x10634031u,u32,void)();
    CALL(0x10634089u,void,u32,u32)(id,0x800);
}

static void frame_ready(u32 event,const u32 *message)
{
    (void)event;
    if (message[3]==1) {
        SCROLL_TRACE("READY",lcd_y());
        request_frame();
    }
}

static int present(int offset,int animate)
{
    int delta=lcd_pixels(scroll_abs(offset));
    view->offset=list.rows.slots*list.pitch+offset;
    view->lcd.y=list.height+(offset<0 ? -delta : delta);
    view->lcd.bottom=view->lcd.y+list.height;
    if (!animate && __atomic_load_n(&track.bitmap,__ATOMIC_ACQUIRE))
        __atomic_store_n(&track.origin,list.origin,__ATOMIC_RELEASE);
    SCROLL_TRACE("PRESENT",list.origin*list.pitch+offset,animate,view->lcd.y,lcd_y(),list.elapsed);
    int ok=CALL(0x1063762du,u32,u32,volatile struct scroll_rect *,u32,u32)
        (1,&view->lcd,animate,animate ? (u32)frame_ready : 0);
    if (!ok) SCROLL_TRACE("REJECT",offset,animate);
    return ok;
}

/* At the edge of the cache the opposite slot is entirely off screen. Put
 * the next frame there and switch directly to it. Mode 0 waits for that
 * frame to reach the LCD, so the old slots can now be safely recycled.
 * There is no return trip through the bitmap and no repeated end frame. */
static int roll(int next,int direction)
{
    int ready=list.prepared==direction;
    int top=ready ? list.origin+direction*list.rows.slots :
        scroll_cache_row(list.position,next,list.pitch,direction);
    SCROLL_TRACE("REFILL",list.position,next,direction,top,ready);
    list.prepared=0;
    list.origin=top+direction*list.rows.slots;
    if (!ready) fill(1-direction,list.origin);
    if (!present(-direction*list.rows.slots*list.pitch,0)) return 0;
    list.position=top*list.pitch;
    view->before=direction>0;
    view->after=direction<0;
    __atomic_fetch_add(&refills,1,__ATOMIC_RELAXED);
    if (list.position==list.glide.end) return 0;
    fill(1,list.origin);
    /* Limit the synchronous transfer to one row. Have the LCD interpolate
     * the remainder of the step as it would anywhere else in the list. */
    if (list.position!=next) {
        if (!present(next-list.origin*list.pitch,1)) return 0;
        list.position=next;
    } else request_frame();
    return 1;
}

static int advance(int first)
{
    if (list.position==list.glide.end) return 0;
    int span=list.rows.slots*list.pitch,base=list.origin*list.pitch;
    u32 tick=now(),dt=tick-list.clock;
    list.clock=tick;
    list.elapsed+=scroll_tick(dt);
    int next=scroll_position(&list.glide,list.elapsed);
    /* Even after a missed refresh, roll only into a fully off-screen slot. */
    next=scroll_clamp(next,list.position-span,list.position+span);
    /* Do not reverse direction when a display callback is delayed. */
    if ((next-list.position)*(list.glide.end-list.position)<0) next=list.position;
    int offset=next-base;
    /* Finish a pending drag before recycling a neighbor. If a later step
     * would skip the entire last row, interpolate to the edge as well.
     * This keeps the handoff within one row and gives us a frame to
     * prepare the next window without stalling the LCD. */
    if (scroll_abs(offset)>span && (first || scroll_abs(list.position-base)<span-list.pitch)) {
        offset=offset<0 ? -span : span;
        next=base+offset;
        __atomic_fetch_add(&edge_frames,1,__ATOMIC_RELAXED);
    }
    if (offset>span) return roll(next,1);
    if (offset< -span) return roll(next,-1);
    if (offset>0 && !view->after) {
        fill(2,list.origin);
        view->after=1;
    }
    if (offset<0 && !view->before) {
        fill(0,list.origin);
        view->before=1;
    }
    if (!present(offset,1)) return 0;
    list.position=next;
    prepare_roll(offset);
    return 1;
}

static int owns_view(void)
{
    return WORD(TOUCH+0x1c)==(u32)render && WORD(TOUCH+0x18)==LIST_BOUNDS &&
           view->page==list.page && !view->horizontal;
}

/* A partial row needs the lower neighbor only while still visible.
 * Once the drag crosses it, Nikon has already drawn the two slots we
 * need. A reversal will request the other slot through normal dispatch. */
static u32 start_view(u32 channel,u32 bitmap,u32 width,u32 height,
                      volatile struct scroll_rect *lcd,volatile struct scroll_rect *output)
{
    struct scroll_rect extended;
    close_track();
    if (lcd==&view->lcd && owns_view()) {
        if (list.resume && list.first_offset>0 && !view->after) {
            struct scroll_rect area;
            render(list.page,2,0,&area);
            CALL(0x106229cfu,void,u32,u32,struct scroll_rect *)(list.page,2,&area);
            view->after=1;
        }
        int offset=list.first_offset;
        if ((offset<0 && !view->before) || (offset>0 && !view->after)) offset=0;
        lcd->y=list.height+(offset<0 ? -lcd_pixels(-offset) : lcd_pixels(offset));
        lcd->bottom=lcd->y+list.height;
        view->offset=list.rows.slots*list.pitch+offset;
        int status=open_track(bitmap,width,height);
        if (status==1) {
            /* The native call copies both rectangles synchronously. Keep
             * the logical list bounds and touch targets unchanged. */
            extended=*output;
            lcd->right=extended.right=width;
            output=&extended;
        }
        SCROLL_TRACE("TRACK",status,view->output.right,width,height,
                     track.top,track.travel,track.length,track.left);
    }
    return CALL(0x10637611u,u32,u32,u32,u32,u32,volatile struct scroll_rect *,volatile struct scroll_rect *)
        (channel,bitmap,width,height,lcd,output);
}

static void release(const unsigned char *packet,u32 page,u32 widget,u32 animate)
{
    if (WORD(TOUCH+4)!=DRAGGING || page!=list.page || !owns_view()) {
        SCROLL_TRACE("NATIVE",packet[9],WORD(TOUCH+4),page==list.page,owns_view());
        CALL(0x10622815u,void,const unsigned char *,u32,u32,u32)(packet,page,widget,animate);
        return;
    }
    int span=list.rows.slots*list.pitch;
    int pos=list.origin*list.pitch+view->offset-span;
    list.position=scroll_clamp(pos,0,list.rows.last*list.pitch);
    list.clock=now();
    list.elapsed=16; /* Aim for the next refresh on release. */
    int carry=packet[9]==FLICK ?
        scroll_flick(&drag,list.clock,press.time,view->offset-span-list.resume,packet[10]) :
        scroll_release(&drag,list.clock);
    int x=(short)HALF((u32)packet+0x12),y=(short)HALF((u32)packet+0x14);
    int tail=0;
    SCROLL_TRACE("LIFT",packet[9],packet[10],list.clock-press.time,list.clock-drag.time,
                 list.clock-sweep.moved,drag.carry,carry,valid_point(x,y));
    if (sweep.direction) {
        /* A lift beyond the screen may have no usable coordinates.
         * Retain the last real movement without projecting to (0,0). */
        int flick=packet[9]==FLICK;
        if (!flick || !valid_point(x,y)) {
            x=press.last_x;
            y=press.last_y;
        }
        int distance=press.y-y;
        if (!flick || scroll_vertical(distance,packet[10])) {
            /* Only a confirmed vertical flick can add movement after
             * the final drag. A stationary lift must stay stationary. */
            if (flick && scroll_abs(x-press.x)<scroll_abs(distance) &&
                (list.clock-sweep.moved<88 || scroll_abs(press.last_y-y)>=24) &&
                scroll_moved(&sweep,y,list.clock) && sweep.direction!=2)
                tail=press.last_y-y;
            int speed=scroll_swipe(&sweep,carry,x-press.x,distance,span,
                                   list.clock-press.time,list.clock,flick);
            if (flick && sweep.first_draw>=64)
                SCROLL_TRACE("FLICK",sweep.first_draw,sweep.count,distance,
                             list.clock-sweep.moved,carry,speed,sweep.reused);
            if (speed!=carry) __atomic_fetch_add(&long_swipes,1,__ATOMIC_RELAXED);
            carry=speed;
        }
    }
    list.glide=scroll_start(list.position,list.rows.last,list.pitch,carry,tail);
    SCROLL_TRACE("PLAN",list.position,list.glide.end,list.glide.duration,carry,tail,
                 sweep.count,sweep.direction,lcd_y());
    if (tail*carry>0) __atomic_fetch_add(&tail_flicks,1,__ATOMIC_RELAXED);
    __atomic_store_n(&last_drag_px,scroll_abs(view->offset-span-list.resume),__ATOMIC_RELAXED);
    __atomic_store_n(&last_glide_px,scroll_abs(list.glide.end-list.position),__ATOMIC_RELAXED);
    list.coasting=1;
    __atomic_store_n(&presented,0,__ATOMIC_RELEASE);
    CALL(0x10622713u,void,u32)(SETTLING);
    if (advance(1)) __atomic_fetch_add(&glides,1,__ATOMIC_RELAXED);
    else {
        CALL(0x10637673u,void,u32)(1);
        CALL(0x1062273du,void,void)();
    }
}

static int active(void) { return list.coasting; }

static u32 route(u32 event,u32 message,u32 c,u32 d,z72_menu_input_fn native)
{
    if (!owns_view() || WORD(TOUCH+4)!=SETTLING) {
        SCROLL_TRACE("CANCEL",event,WORD(TOUCH+4),owns_view());
        close_track();
        list.coasting=0;
        if (WORD(TOUCH+0x1c)==(u32)render) WORD(TOUCH+0x1c)=LIST_PAGE;
    } else if (event==DRAW_EVENT) {
        SCROLL_TRACE("DRAW",list.position,lcd_y(),__atomic_load_n(&presented,__ATOMIC_RELAXED));
        if (!__atomic_exchange_n(&presented,0,__ATOMIC_ACQ_REL) || advance(0)) return 0;
        /* Native completion calls render once with commit set, then thaws UI. */
    } else if (event==INPUT_EVENT && message) {
        u32 packet[15];
        u32 input=CALL(0x1053c3f3u,u32,u32,u32,u32 *)(0,0,packet);
        int brake=input==0x50 && ((unsigned char *)packet)[8]==1 && ((unsigned char *)packet)[9]==PRESS;
        if (brake || (input!=0x50 && input!=0xb4)) {
            SCROLL_TRACE("STOP",brake,list.position,list.glide.end,lcd_y());
            if (brake) __atomic_fetch_add(&brakes,1,__ATOMIC_RELAXED);
            else {
                __atomic_fetch_add(&key_stops,1,__ATOMIC_RELAXED);
                __atomic_store_n(&last_key,input,__ATOMIC_RELAXED);
            }
            CALL(0x10637673u,void,u32)(1);
            struct scroll_rect visible;
            if (CALL(0x10637669u,u32,u32,struct scroll_rect *)(1,&visible)) {
                int dy=visible.y-list.height;
                int px=scroll_div(scroll_abs(dy)*list.rows.slots*list.pitch+list.height/2,list.height);
                int pos=list.origin*list.pitch+(dy<0 ? -px : px);
                list.position=scroll_clamp(pos,0,list.rows.last*list.pitch);
            }
            CALL(0x1062273du,void,void)();
            u32 result=native(event,message,c,d);
            /* A braking touch can start another drag, but cannot confirm a row. */
            if (brake && view->page==list.page && WORD(TOUCH+0x1c)==LIST_PAGE) {
                WORD(TOUCH+0xc)=0;
                press.brake=1;
                list.parked=cursor_widget(list.page);
                if (list.parked && !rest.offset) cursor_visible(list.page,0);
            }
            return result;
        }
    }
    return native(event,message,c,d);
}

static int install(void)
{
    if (origin_hook==Z72_INLINE_BUSY)
        origin_hook=z72_inline_call_install(&origin_site,(u32)follow_cursor);
    if (origin_hook==Z72_INLINE_READY && thumb_hook==Z72_INLINE_BUSY)
        thumb_hook=z72_inline_call_install(&thumb_site,(u32)bar_measure);
    if (thumb_hook==Z72_INLINE_READY && bar_hook==Z72_INLINE_BUSY)
        bar_hook=z72_inline_call_install(&bar_site,(u32)bar_layout);
    if (bar_hook==Z72_INLINE_READY && release_hook==Z72_INLINE_BUSY)
        release_hook=z72_inline_call_install(&release_site,(u32)release);
    if (release_hook==Z72_INLINE_READY && action_hook==Z72_INLINE_BUSY)
        action_hook=z72_inline_call_install(&action_site,(u32)menu_action);
    if (action_hook==Z72_INLINE_READY && viewport_hook==Z72_INLINE_BUSY)
        viewport_hook=z72_inline_call_install(&viewport_site,(u32)start_view);
    if (viewport_hook==Z72_INLINE_READY && refresh_hook==Z72_INLINE_BUSY)
        refresh_hook=z72_inline_call_install(&refresh_site,(u32)refresh_view);
    if (viewport_hook==Z72_INLINE_READY && press_hook==Z72_INLINE_BUSY)
        press_hook=z72_inline_call_install(&press_site,(u32)dispatch_touch);
    if (press_hook==Z72_INLINE_READY && touch_hook==Z72_INLINE_BUSY)
        touch_hook=z72_inline_call_install(&touch_site,(u32)dispatch_touch);
    return touch_hook==Z72_INLINE_READY;
}

enum { ANIMATION_ROW=0x3800u };
static struct setup_switch_menu choice;
static z72_open_setup_choice open_choice;
static const struct z72_feature_setup setup;

static int valid(u32 value) { return value<=1u; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("MENUSCRL",0x314c4353u,valid);

static void load_settings(void)
{
    pending_enable=extension_settings_select(&config)==1;
}

static void publish(u32 value)
{
    pending_enable=0;
    __atomic_store_n(&animation_enabled,value,__ATOMIC_RELEASE);
    z72_setup_menu_refresh_status(&setup);
}

/* A saved setting can be retried when the patch service is busy at startup. */
static void install_saved(void)
{
#if Z72_MENU_SCROLL_TRACE
    z72_scroll_trace_start();
#endif
    if (pending_enable && install()) publish(1);
}

static u32 save(u32 value)
{
    if (!pending_enable && value==enabled()) return 0;
    if (value ? !install() : owns_view()) return 1;
    if (!extension_settings_save(&config,value)) return 1;
    if (!value) {
        /* The two-choice page has no scrollable viewport. The preceding
         * list will redraw on return, so discard its parked state. */
        close_track();
        saved_rows.bitmap=0;
        rest.offset=0;
        list.coasting=list.parked=list.page=0;
        press.widget=0;
        press.deferred=press.brake=0;
    }
    publish(value);
    return 0;
}

static u32 enable(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(1);
}

static u32 disable(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(0);
}

static u32 status(void) { return enabled() ? 0xd2u : 0xd1u; }

static void page_init(const u32 *page)
{
    setup_switch_page_init(page,choice.title[0],ANIMATION_ROW+!enabled());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(choice.header,choice.callbacks);
}

static const struct setup_switch_menu *prepare(u32 label,u32 *cell,u32 row,z72_open_setup_choice opener)
{
    (void)cell; (void)row;
    const z72_menu_callback actions[]={enable,disable};
    setup_switch_prepare(&choice,ANIMATION_ROW,actions,page_init);
    choice.title[0]=label;
    choice.title[1]=1;
    open_choice=opener;
    return &choice;
}

static const unsigned short font_labels[]={0};
static const struct z72_menu_font font={
    animation_glyphs,sizeof(animation_glyphs)/sizeof(*animation_glyphs),font_labels,1
};

static const struct z72_feature_setup setup={
    .group=Z72_SETUP_GROUP,.labels={u"Elegant animation",u"优雅动画",u"優雅動畫"},
    .open=open,.value=status,.prepare=prepare,.menu_font=&font
};

static void collect(struct z72_diagnostic_log *log)
{
#if Z72_MENU_SCROLL_TRACE
    z72_scroll_trace_collect(log);
#endif
    z72_diagnostics_u32(log,"active",enabled());
    z72_diagnostics_u32(log,"glides",__atomic_load_n(&glides,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"refills",__atomic_load_n(&refills,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"flicks",__atomic_load_n(&flicks,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"release_only",__atomic_load_n(&release_only,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"quick_flicks",__atomic_load_n(&quick_flicks,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"late_flicks",__atomic_load_n(&late_flicks,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"long_swipes",__atomic_load_n(&long_swipes,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"tail_flicks",__atomic_load_n(&tail_flicks,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"first_move_ms",__atomic_load_n(&first_move_ms,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"first_draw_ms",__atomic_load_n(&first_draw_ms,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"last_drag_px",__atomic_load_n(&last_drag_px,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"last_glide_px",__atomic_load_n(&last_glide_px,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"edge_frames",__atomic_load_n(&edge_frames,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"brakes",__atomic_load_n(&brakes,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"key_stops",__atomic_load_n(&key_stops,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"last_key",__atomic_load_n(&last_key,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"move_gaps",__atomic_load_n(&move_gaps,__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"move_ms",__atomic_load_n(&move_ms,__ATOMIC_RELAXED));
}

static const struct z72_menu_input_client menu_input={.active=active,.route=route};
static const struct z72_diagnostics_source diagnostics={"menu_scroll",collect};
const struct z72_feature z72_menu_scroll={
    .setup=&setup,.load_settings=load_settings,.install_hooks=install_saved,
    .update_live=install_saved,.diagnostics=&diagnostics,.menu_input=&menu_input
};
