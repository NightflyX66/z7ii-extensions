/* SPDX-License-Identifier: MIT */
#ifndef Z72_LCD_ORIENTATION_H
#define Z72_LCD_ORIENTATION_H
#include "z72.h"

enum {
    Z72_LCD_WIDTH=720, Z72_LCD_HEIGHT=480,
    Z72_LCD_LANDSCAPE=0, Z72_LCD_LEFT, Z72_LCD_RIGHT, Z72_LCD_INVERTED
};

/* Live HUD positions shared by the graphics layout and feature painters. */
enum {
    Z72_LCD_PORTRAIT_BATTERY_DX=8, Z72_LCD_PORTRAIT_BATTERY_DY=160,
    Z72_LCD_EV_X=548, Z72_LCD_EV_Y=138, Z72_LCD_MOVIE_EV_Y=160, Z72_LCD_EV_W=104, Z72_LCD_EV_H=28,
    Z72_LCD_PORTRAIT_HISTOGRAM_TOP=474, Z72_LCD_PORTRAIT_HISTOGRAM_HEIGHT=101
};

struct z72_lcd_box { int x,y,w,h; };

/* The LCD layout owner publishes the same orientation for each GUI pass.
 * Consumers still check that their own surface is active. */
z72_u32 z72_lcd_live_orientation(void);
void z72_lcd_publish_orientation(z72_u32 orientation);

static inline struct z72_lcd_box z72_lcd_rotate_box(struct z72_lcd_box box,z72_u32 orientation)
{
    switch (orientation) {
    case Z72_LCD_INVERTED:
        return (struct z72_lcd_box){Z72_LCD_WIDTH-box.x-box.w,Z72_LCD_HEIGHT-box.y-box.h,box.w,box.h};
    case Z72_LCD_RIGHT:
        return (struct z72_lcd_box){box.y,Z72_LCD_HEIGHT-box.x-box.w,box.h,box.w};
    case Z72_LCD_LEFT:
        return (struct z72_lcd_box){Z72_LCD_WIDTH-box.y-box.h,box.x,box.h,box.w};
    default:
        return box;
    }
}

/* The font API uses bottom-left coordinates and 16.16 matrix entries. */
void z72_lcd_font_transform(z72_u32 matrix[7],z72_u32 orientation,int ax,int ay,int tx,int ty);

#endif
