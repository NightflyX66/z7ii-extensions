/* SPDX-License-Identifier: MIT */
#include "portrait.h"
#include "photo_status.h"

/* Publish the display and layout together. During an eye-sensor switch
 * the old display's key mapping must not leak onto the new display. */
static u32 painted_menu,adjust_orientation,external_app;

u32 menu_orientation(void)
{
    u32 painted=__atomic_load_n(&painted_menu,__ATOMIC_ACQUIRE);
    return rotation_enabled() && (painted>>8)==(WORD(DISPLAY_OUTPUTS)&7u) ? painted&0xffu : 0;
}
u32 last_menu_orientation(void)
{
    return __atomic_load_n(&painted_menu,__ATOMIC_ACQUIRE)&0xffu;
}
void set_menu_orientation(u32 output,u32 orientation)
{
    __atomic_store_n(&painted_menu,(output<<8)|orientation,__ATOMIC_RELEASE);
}
u32 adjustment_orientation(void) { return __atomic_load_n(&adjust_orientation,__ATOMIC_ACQUIRE); }
void set_adjustment_orientation(u32 orientation) { __atomic_store_n(&adjust_orientation,orientation,__ATOMIC_RELEASE); }
void set_external_app(u32 app) { __atomic_store_n(&external_app,app,__ATOMIC_RELEASE); }

void reset_menu_layout(void)
{
    if (__atomic_load_n(&external_app,__ATOMIC_RELAXED)) set_external_app(0);
    if (__atomic_load_n(&painted_menu,__ATOMIC_RELAXED)) set_menu_orientation(0,0);
}

static u32 external_root(u32 app)
{
    switch (app) {
    case PICTURE_ID: return PICTURE_APP;
    case WB_ID: return WB_APP;
    case DEVICE_INFO_ID: return DEVICE_INFO_APP;
    default: return 0;
    }
}

static u32 i_menu_app(u32 app)
{
    return (app==3 || app==4) && WORD(APP_ROOTS+app*4)==I_MENU_APP;
}

u32 menu_app_active(void)
{
    u32 app=BYTE(APP_CURRENT);
    if (i_menu_app(app)) return 1;
    if (!app || app!=__atomic_load_n(&external_app,__ATOMIC_ACQUIRE)) return 0;
    u32 root=external_root(app);
    return root && WORD(APP_ROOTS+app*4)==root;
}

enum page current_page(void)
{
    u32 app=BYTE(APP_CURRENT);
    /* Both tasks can take over the display while the shooting app is still selected. */
    u32 menu_state=BYTE(MENU_TASK_STATE), playback_state=BYTE(PLAYBACK_TASK_STATE);
    if (WORD(MENU_REQUEST) || (menu_state>=1 && menu_state<=3) ||
        (playback_state>=1 && playback_state<=3)) return NATIVE_SCREEN;
    if (app==15 && WORD(APP_ROOTS+15*4)==INFORMATION_APP) return NATIVE_SCREEN;
    /* 0x10000D through 0x10000F select the shared aperture/shutter/ISO app. */
    if (app>=11 && app<=13 && WORD(APP_ROOTS+app*4)==LIVE_ADJUST_APP) return LIVE_ADJUST;
    if (app && app==__atomic_load_n(&external_app,__ATOMIC_ACQUIRE)) {
        u32 root=external_root(app);
        if (root && WORD(APP_ROOTS+app*4)==root) return EXTERNAL_SETTING;
    }
    u32 op=BYTE(DISPLAY_SNAPSHOT);
    if (op!=0 && op!=2 && op!=5) return OTHER;
    if (app==0 && WORD(APP_ROOTS)==LIVE_APP && !BYTE(DISPLAY_SNAPSHOT+0x1a6)) return LIVE;
    if (op!=0) return OTHER;
    if (!i_menu_app(app)) return OTHER;
    u32 state=BYTE(I_MENU_STATE), variant=BYTE(I_MENU_STATE+1);
    if (state==3) return GRID;
    if (variant==0 || variant==0x31) {
        if (state==0) return GRID;
        if (state==2) return DIAL;
    }
    return state<=2 ? SETTING : OTHER;
}

u32 onscreen(struct z72_lcd_box b,int width,int height)
{
    return b.x>=0 && b.y>=0 && b.w>0 && b.h>0 && b.x+b.w<=width && b.y+b.h<=height;
}

struct z72_lcd_box tile_box(int index,int x,int y,int w,int h)
{
    return (struct z72_lcd_box){(index%4)*CELL_W+x,GRID_TOP+(index/4)*CELL_H+y,w,h};
}


void scale_box(struct z72_lcd_box *box,int sx,int sy,int dx,int dy)
{
    int right=fixed_product(box->x+box->w,sx), bottom=fixed_product(box->y+box->h,sy);
    int left=fixed_product(box->x,sx), top=fixed_product(box->y,sy);
    *box=(struct z72_lcd_box){left+dx,top+dy,right>left ? right-left : 1,bottom>top ? bottom-top : 1};
}

u32 stock_adjust_panel(struct z72_lcd_box box)
{
    /* The fast arrows paint 22–24 pixels beyond their glyph rectangles. */
    return box.x>=ADJUST_LEFT && box.x+box.w<=ADJUST_RIGHT && box.y>=ADJUST_TOP &&
           box.y+box.h<=ADJUST_BOTTOM && box.w>0 && box.h>0;
}


u32 stock_hint(int top,int bottom)
{
    return top>=STOCK_HINT_START && bottom>top && bottom>STOCK_GRID_END && bottom<=LCD_H+4;
}

u32 stock_dial(int top,int bottom)
{
    return top>=DIAL_STOCK_TOP && bottom>top && bottom<=OLD_TOP;
}


static u32 relocate_tile(struct z72_lcd_box *box,u32 image)
{
    if (box->x<0 || box->x>=LCD_W || box->y<OLD_TOP-2 || box->y>=OLD_TOP+2*CELL_H ||
        box->w<=0 || box->w>LCD_W || box->h<=0 || box->h>LCD_H) return 0;
    int cx=box->x+box->w/2, cy=box->y+box->h/2;
    if (cy<OLD_TOP || cy>=OLD_TOP+2*CELL_H || box->w>CELL_W+(image ? 12 : 0) || box->h>CELL_H) return 0;
    int col=clamp(cx/CELL_W,0,5), row=(cy-OLD_TOP)/CELL_H;
    int w=box->w, h=box->h;
    if (w>CELL_W) {
        /* The accepted overshoot is small, so finding the fitted height is bounded. */
        while (h>1 && h*w>box->h*CELL_W) --h;
        w=CELL_W;
    }
    int x=clamp(cx-col*CELL_W-w/2,0,CELL_W-w);
    int y=clamp(cy-OLD_TOP-row*CELL_H-h/2,0,CELL_H-h);
    *box=tile_box(row*6+col,x,y,w,h);
    return 1;
}

static int movie_meter_top(struct z72_lcd_box box)
{
    if (!onscreen(box,138,LCD_H) || WORD(SHOOTING_MODE)!=1) return 0;
    /* Video has two native meter positions. The backgrounds, L/R labels and
     * the individual segments share the same bounds at each position. */
    if (box.y>=352 && box.y+box.h<=392) return 354;
    return box.y>=222 && box.y+box.h<=262 ? 224 : 0;
}

u32 movie_meter_segment(struct z72_lcd_box box)
{
    if (box.w!=4 || box.h!=10 || box.x<22 || box.x>126 || (box.x-22)%8) return 0;
    int top=movie_meter_top(box);
    return top && (box.y==top+4 || box.y==top+22);
}

u32 live_corner_icon(struct z72_lcd_box box)
{
    /* C 1.70 LCD widget 56: outer clear and inset bitmap rectangles. */
    return (box.x==2 && box.y==86 && box.w==54 && box.h==36) ||
           (box.x==4 && box.y==88 && box.w==50 && box.h==32);
}

_Static_assert(TRACKING_HINT_TOP*TRACKING_HINT_SCALE/UNIT_SCALE+TRACKING_HINT_DY>=
               Z72_LCD_PORTRAIT_HISTOGRAM_TOP+Z72_LCD_PORTRAIT_HISTOGRAM_HEIGHT,
               "Portrait tracking hints must clear below the histogram.");

enum placement relocate_live(struct z72_lcd_box *box)
{
    int x=box->x, y=box->y;
    if (z72_photo_status_lcd_box(*box)) {
        box->x=x-Z72_PHOTO_STATUS_LCD_X+LCD_H-Z72_PHOTO_STATUS_WIDTH-6;
        box->y=128;
        return NORMAL;
    }
    /* Keep the compensation icon, its outline and text together above
     * the portrait meter, including the font's tighter glyph bounds. */
    /* A full clear can still refer to the previous mode's rectangle. */
    int ev_y=WORD(SHOOTING_MODE)==1 ? Z72_LCD_MOVIE_EV_Y : Z72_LCD_EV_Y;
    if (box->h==Z72_LCD_EV_H && (y==Z72_LCD_EV_Y || y==Z72_LCD_MOVIE_EV_Y)) ev_y=y;
    if (x>=Z72_LCD_EV_X && x+box->w<=Z72_LCD_EV_X+Z72_LCD_EV_W &&
        y>=ev_y && y+box->h<=ev_y+Z72_LCD_EV_H) {
        box->x+=LCD_H-6-Z72_LCD_EV_W-Z72_LCD_EV_X;
        box->y+=184-ev_y;
        return NORMAL;
    }
    /* This icon extends below the stock top strip. Give it a separate row
     * below the left-edge status indicators so it cannot cover the shutter. */
    if (live_corner_icon(*box)) {
        box->x+=8; box->y-=14;
        return NORMAL;
    }
    /* The top status rows form a single strip. Keep their stock spacing,
     * including independently drawn symbols and their clear rectangles. */
    if (y>=0 && y+box->h<=HUD_STOCK_BOTTOM && x>=0 && x+box->w<=LCD_W+4) {
        scale_box(box,HUD_SCALE,HUD_SCALE,HUD_DX,HUD_DY);
        return HUD;
    }
    /* Fit the whole tracking strip between the metering and shot-count icons
     * above the shutter, aperture and ISO row. */
    if (stock_tracking_hint(*box)) {
        scale_box(box,TRACKING_HINT_SCALE,TRACKING_HINT_SCALE,TRACKING_HINT_DX,TRACKING_HINT_DY);
        return NORMAL;
    }
    if (box->w>240 || box->h>155) return 0;
    int meter_top=movie_meter_top(*box);
    if (meter_top) { box->x+=8; box->y+=374-meter_top; }
    else if (x>=0 && x+box->w<=74 && y>=270 && y+box->h<=306) {
        /* Native microphone indicators, including WIDE. */
        box->x+=8; box->y+=60;
    } else if (x<95 && y>=90 && y<232) {
        /* Touch mode and focal length occupy the stock y=128..224 strip.
         * Keep that group above the card status on the portrait LCD. */
        box->x+=3;
        box->y+=(y>=128 && y<224) ? 100 : 365;
    }
    else if (x>=655 && y>=120 && y<=185) { box->x-=243; box->y+=366; }
    else if (x>=680 && y>=225 && y<440) { box->x-=240; box->y+=13; }
    else if (x<45 && y>=300 && y<=355) { box->x+=4; box->y+=108; }
    else if (x<80 && y>=392 && y<430) {
        box->x+=Z72_LCD_PORTRAIT_BATTERY_DX;
        box->y+=Z72_LCD_PORTRAIT_BATTERY_DY;
    }
    else if (x>=110 && x<180 && y>=392 && y<430) { box->x+=10; box->y+=242; }
    else if (x>=620 && y>=388 && y<430) { box->x-=240; box->y+=154; }
    else if (x<50 && y>=430) { box->x+=8; box->y+=160; }
    else if (x>=590 && y>=425) { box->x-=240; box->y+=180; }
    else if (x>=125 && x<590 && y>=425) { box->x-=125; box->y+=236; }
    else return 0;
    box->x=clamp(box->x,0,LCD_H-box->w);
    box->y=clamp(box->y,0,LCD_W-box->h);
    return NORMAL;
}

/* C 1.70 uses +0x70 as the touch-only rectangle for these live LCD
 * buttons. The native hit test adds the margins at +0x78 to that rectangle. */

#define MOVIE_METER_CONTROL 0xb2bb2948u
static short movie_meter_rects[68][4];
static u32 movie_meter_saved, movie_meter_orientation;

static void movie_meter_layout(u32 orientation)
{
    if (!rotation_enabled() || current_page()!=LIVE || WORD(SHOOTING_MODE)!=1 ||
        (WORD(DISPLAY_OUTPUTS)&7u)!=1 || BYTE(0xb181da91u)!=0) orientation=0;
    if (WORD(0x1094aa88u)!=0xb181f42cu ||
        WORD(0xb181f454u)!=68 || WORD(0xb181f458u)!=MOVIE_METER_CONTROL) return;
    if (!movie_meter_saved) {
        if (!orientation) return;
        const volatile short *first=(const volatile short *)(MOVIE_METER_CONTROL+4);
        const volatile short *alternate=(const volatile short *)(MOVIE_METER_CONTROL+34*48+4);
        if (first[0]!=18 || first[1]!=374 || first[2]!=134 || first[3]!=388 ||
            alternate[0]!=18 || alternate[1]!=244 || alternate[2]!=134 || alternate[3]!=258) return;
        for (u32 row=0;row<68;++row) {
            const volatile short *rect=(const volatile short *)(MOVIE_METER_CONTROL+row*48+4);
            for (u32 i=0;i<4;++i) movie_meter_rects[row][i]=rect[i];
        }
        movie_meter_saved=1;
    }
    if (orientation==__atomic_load_n(&movie_meter_orientation,__ATOMIC_ACQUIRE) ||
        z72_display_work_pending()) return;
    for (u32 row=0;row<68;++row) {
        const short *source=movie_meter_rects[row];
        struct z72_lcd_box dest={source[0],source[1],source[2]-source[0],source[3]-source[1]};
        if (orientation==1 || orientation==2) {
            dest.x+=8;
            dest.y+=374-(row<34 ? 354 : 224);
        }
        if (orientation) dest=z72_lcd_rotate_box(dest,orientation);
        volatile short *rect=(volatile short *)(MOVIE_METER_CONTROL+row*48+4);
        rect[0]=dest.x; rect[1]=dest.y;
        rect[2]=dest.x+dest.w; rect[3]=dest.y+dest.h;
    }
    __asm__ volatile("dmb sy" ::: "memory");
    __atomic_store_n(&movie_meter_orientation,orientation,__ATOMIC_RELEASE);
}

u32 movie_meter_label(struct z72_lcd_box physical,struct z72_lcd_box *logical,u32 orientation)
{
    if (!orientation || orientation!=__atomic_load_n(&movie_meter_orientation,__ATOMIC_ACQUIRE) ||
        WORD(SHOOTING_MODE)!=1) return 0;
    if (physical.w<=0 || physical.h<=0) return 0;
    for (u32 label=0;label<8;++label) {
        u32 row=2+(label/4)*34+label%4;
        const volatile short *rect=(const volatile short *)(MOVIE_METER_CONTROL+row*48+4);
        /* Native text alignment can tighten the glyph box inside the control,
         * or extend a font's em height two pixels beyond its rotated slot. */
        int cx=physical.x+physical.w/2, cy=physical.y+physical.h/2;
        if (cx<rect[0] || cx>=rect[2] || cy<rect[1] || cy>=rect[3] ||
            physical.x<rect[0]-2 || physical.y<rect[1]-2 ||
            physical.x+physical.w>rect[2]+2 || physical.y+physical.h>rect[3]+2) continue;
        const short *source=movie_meter_rects[row];
        *logical=(struct z72_lcd_box){source[0],source[1],source[2]-source[0],source[3]-source[1]};
        if (orientation!=UPSIDE_DOWN) {
            logical->x+=8;
            logical->y+=374-(row<34 ? 354 : 224);
        }
        return 1;
    }
    return 0;
}


enum placement relocate_box(struct z72_lcd_box *box,enum page page,u32 image)
{
    if (page==LIVE_ADJUST && stock_adjust_panel(*box)) {
        scale_box(box,ADJUST_SCALE,ADJUST_SCALE,ADJUST_DX,ADJUST_DY);
        return NORMAL;
    }
    if (live_page(page)) return relocate_live(box);
    if (page==SETTING) {
        if (!onscreen(*box,LCD_W,LCD_H)) return 0;
        scale_box(box,WIDTH_SCALE,UNIT_SCALE,0,SETTING_SHIFT);
        return FIT_WIDTH;
    }
    if (page==EXTERNAL_SETTING) {
        if (!onscreen(*box,LCD_W,LCD_H)) return 0;
        scale_box(box,WIDTH_SCALE,WIDTH_SCALE,0,EXTERNAL_SHIFT);
        return FIT_PAGE;
    }
    if (page==DIAL && stock_dial(box->y,box->y+box->h)) {
        if (!onscreen(*box,LCD_W,LCD_H)) return 0;
        scale_box(box,WIDTH_SCALE,WIDTH_SCALE,0,DIAL_SHIFT);
        return FIT_PAGE;
    }
    if (box->y>=208 && box->y+box->h<=OLD_TOP) {
        if (box->w>LCD_H) { box->x=0; box->w=LCD_H; }
        else box->x=clamp(box->x-120,0,LCD_H-box->w);
        box->y+=TITLE_SHIFT;
        return NORMAL;
    }
    return relocate_tile(box,image);
}

/* Publish a single LCD layout before the stock GUI pass. The paint, touch
 * and overlay owners use it even if the sensor changes halfway through. */
static u32 gui_depth;
static u32 previous_orientation;
void portrait_live_before(void)
{
    if (++gui_depth!=1) return;
    u32 orientation=0;
    int live=current_page()==LIVE;
    if (live && rotation_enabled() && (WORD(DISPLAY_OUTPUTS)&7u)==Z72_LCD_OUTPUT &&
        z72_active_live_output()==Z72_LCD_OUTPUT) {
        u32 sensed=CALL(ORIENTATION_GET,u32,void)();
        if (is_rotated(sensed)) orientation=sensed;
    }
    previous_orientation=z72_lcd_live_orientation();
    if (orientation!=previous_orientation && (!live || !z72_display_work_pending())) {
        z72_lcd_publish_orientation(orientation);
        if (live) CALL(0x10554cf9u,void,void)();
        else portrait_live_touch(0);
    }
    movie_meter_layout(z72_lcd_live_orientation());
}

void portrait_live_after(void)
{
    if (--gui_depth) return;
    u32 orientation=z72_lcd_live_orientation();
    if (previous_orientation || orientation)
        portrait_live_touch(current_page()==LIVE ? orientation : 0);
}
