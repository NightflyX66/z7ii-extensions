/* SPDX-License-Identifier: MIT */
#ifndef Z72_PORTRAIT_DISPLAY_H
#define Z72_PORTRAIT_DISPLAY_H

#include "display_state.h"
#include "graphics.h"
#include "lcd_orientation.h"

typedef z72_u32 u32;
#define WORD Z72_DISPLAY_WORD
#define BYTE Z72_DISPLAY_BYTE
#define HALF(a) (*(volatile short *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum {
    APP_ROOTS=0xb202f728u, APP_CURRENT=0xb1821b18u, MENU_REQUEST=0xb181dabcu,
    MENU_TASK_STATE=0xb1824f0cu, PLAYBACK_TASK_STATE=0xb1828174u, SHOOTING_MODE=0xb25519b8u,
    LIVE_APP=0xb1821b1cu, I_MENU_APP=0xb1821a08u, I_MENU_STATE=0xb1821964u,
    LIVE_ADJUST_APP=0xb1821e48u, INFORMATION_APP=0xb1823598u,
    PICTURE_APP=0xb1823b30u, WB_APP=0xb1823d84u, DEVICE_INFO_APP=0xb1824e48u,
    PICTURE_ID=1, WB_ID=10, DEVICE_INFO_ID=14,
    DISPLAY_SNAPSHOT=0xb202be70u, ORIENTATION_GET=0x103d4097u,
    DISPLAY_OUTPUTS=Z72_ACTIVE_OUTPUT_BITS, DRAW_TARGET=Z72_GRAPHICS_TARGET
};

enum { LCD_W=Z72_LCD_WIDTH, LCD_H=Z72_LCD_HEIGHT, OLD_TOP=280, GRID_TOP=440, CELL_W=120, CELL_H=73,
       TITLE_TOP=370, TITLE_SHIFT=162, STOCK_HINT_START=418, STOCK_GRID_END=426,
       FOOTER_Y=GRID_TOP+3*CELL_H+1, FOOTER_SCALE=57344,
       FOOTER_DX=-211, FOOTER_DY=295, STOCK_HINT_LEFT=242,
       DIAL_STOCK_TOP=44, DIAL_TOP=283, DIAL_SHIFT=254,
       SETTING_SHIFT=235, EXTERNAL_SHIFT=394,
       ADJUST_LEFT=93, ADJUST_RIGHT=627, ADJUST_TOP=350, ADJUST_BOTTOM=438,
       ADJUST_SCALE=57344, ADJUST_DX=-75, ADJUST_DY=87,
       UPSIDE_DOWN=Z72_LCD_INVERTED, LANDSCAPE_LAYOUT=4,
       HUD_DX=10, HUD_DY=8, HUD_STOCK_BOTTOM=112,
       TRACKING_HINT_TOP=372, TRACKING_HINT_BOTTOM=420,
       TRACKING_HINT_SCALE=49152, TRACKING_HINT_DX=-42, TRACKING_HINT_DY=323,
       HUD_SCALE=41943, WIDTH_SCALE=43691, UNIT_SCALE=65536 };
enum page { OTHER, NATIVE_SCREEN, LIVE, GRID, DIAL, SETTING, EXTERNAL_SETTING, LIVE_ADJUST, LIVE_TOAST };
enum placement { UNMAPPED, NORMAL, FIT_WIDTH, FIT_PAGE, HUD };

static inline u32 grid_page(enum page page) { return page==GRID || page==DIAL; }
static inline u32 setting_page(enum page page) { return page==SETTING || page==EXTERNAL_SETTING; }
static inline u32 live_page(enum page page) { return page==LIVE || page==LIVE_ADJUST; }
static inline u32 is_portrait(u32 orientation) { return orientation==1 || orientation==2; }
static inline u32 is_rotated(u32 orientation) { return orientation>=1 && orientation<=UPSIDE_DOWN; }
static inline u32 stock_tracking_hint(struct z72_lcd_box box)
{
    /* C 1.70 live widget 30, including the native clear rectangle. */
    return box.x>=195 && box.x+box.w<=523 && box.y>=TRACKING_HINT_TOP &&
           box.y+box.h<=TRACKING_HINT_BOTTOM && box.w>0 && box.h>0;
}

static inline int fixed_product(int a,int b) { return (int)(((long long)a*b)>>16); }
static inline int clamp(int value,int low,int high) { return value<low ? low : value>high ? high : value; }
static inline u32 ram_words(u32 address,u32 words)
{
    return address>=0xb1800000u && address<=0xc0000000u-words*4 && !(address&3u);
}

u32 rotation_enabled(void);
enum page current_page(void);
u32 menu_app_active(void);
u32 menu_orientation(void);
u32 last_menu_orientation(void);
void set_menu_orientation(u32 output,u32 orientation);
u32 adjustment_orientation(void);
void set_adjustment_orientation(u32 orientation);
void set_external_app(u32 app);
void reset_menu_layout(void);

u32 onscreen(struct z72_lcd_box box,int width,int height);
struct z72_lcd_box tile_box(int index,int x,int y,int w,int h);
void scale_box(struct z72_lcd_box *box,int sx,int sy,int dx,int dy);
u32 stock_adjust_panel(struct z72_lcd_box box);
u32 stock_hint(int top,int bottom);
u32 stock_dial(int top,int bottom);
u32 live_corner_icon(struct z72_lcd_box box);
enum placement relocate_live(struct z72_lcd_box *box);
enum placement relocate_box(struct z72_lcd_box *box,enum page page,u32 image);
u32 movie_meter_segment(struct z72_lcd_box box);
u32 movie_meter_label(struct z72_lcd_box physical,struct z72_lcd_box *logical,u32 orientation);

int portrait_input_ready(void);
void portrait_input_install(void);
extern __attribute__((visibility("hidden"))) const struct z72_photo_i_client portrait_photo_i;
void portrait_menu_frame(u32 route,u32 frame);
void portrait_menu_update(void);
u32 take_menu_rotation(u32 output,enum page page);
void portrait_live_touch(u32 orientation);
void portrait_live_before(void);
void portrait_live_after(void);
u32 portrait_draw(volatile u32 *message);

#endif
