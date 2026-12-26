/* SPDX-License-Identifier: MIT */
#include "color_picker.h"
#include "photo_grid_layout.h"
#include "setup_switch.h"

typedef z72_u32 u32;
#define WORD Z72_SWITCH_WORD
#define CALL Z72_SWITCH_CALL
#define HALF(a) (*(volatile unsigned short *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))

enum {
    CANVAS_ID=0x37f8, VALUE_ID, RED_ID, GREEN_ID, BLUE_ID, HINT_ID,
    VALUE_SLOT=266,
    GRID_X=97, GRID_Y=92, GRID_W=400, GRID_H=288,
    BLUE_X=520, BLUE_W=32,
    SWATCH_X=576, SWATCH_Y=94, SWATCH_W=96, SWATCH_H=64,
    TEX_W=128, TEX_H=64
};

static struct {
    u32 header[6],title[9][8],map,callbacks[5];
    u32 rgb;
    int blue_focus,texture_blue;
    u32 (*finish)(u32 rgb,int save);
} picker;
static _Alignas(64) unsigned char texture[TEX_H][TEX_W][4];

void z72_stamp_rgb_text(u32 rgb,char text[8])
{
    static const char digits[]="0123456789ABCDEF";
    text[0]='#';
    for (u32 i=0;i<6;++i) text[1+i]=digits[(rgb>>(20u-4u*i))&15u];
    text[7]=0;
}

static void write_value(void)
{
    /* Check the backing buffer, which is allocated before the slot has text. */
    if (!WORD(0xb20287b8u+12u*VALUE_SLOT+4u)) return;
    char text[8];
    z72_stamp_rgb_text(picker.rgb,text);
    CALL(0x10636a07u,void,const char *,u32,u32)(text,VALUE_SLOT,2);
}

void z72_stamp_color_picker_begin(u32 rgb)
{
    picker.rgb=rgb;
    picker.blue_focus=0;
    write_value();
}

static u32 xy(int x,int y) { return (u32)x|((u32)y<<16); }

static void fill(u32 origin,int x,int y,int w,int h,u32 rgba)
{
    const u32 rect[]={xy(x,y),xy(x+w,y+h)},paint[]={2,rgba};
    CALL(0x1074c3cdu,void,const u32 *,const u32 *,const u32 *,u32)(rect,&origin,paint,0);
}

static void frame(u32 origin,int x,int y,int w,int h,u32 rgba)
{
    fill(origin,x,y,w,2,rgba);
    fill(origin,x,y+h-2,w,2,rgba);
    fill(origin,x,y,2,h,rgba);
    fill(origin,x+w-2,y,2,h,rgba);
}

static void draw_grid(void)
{
    int blue=picker.rgb&255u;
    if (picker.texture_blue!=blue) {
        for (int y=0;y<TEX_H;++y) {
            unsigned char green=(unsigned char)(255-y*255/(TEX_H-1));
            for (int x=0;x<TEX_W;++x) {
                texture[y][x][0]=(unsigned char)(x*255/(TEX_W-1));
                texture[y][x][1]=green;
                texture[y][x][2]=(unsigned char)blue;
                texture[y][x][3]=255;
            }
        }
        CALL(0x1034f9edu,void,const void *,u32)(texture,sizeof(texture));
        picker.texture_blue=blue;
    }
    /* Match the native photo-grid texture descriptor and its top-left coordinates. */
    u32 image[23]={0};
    image[1]=1;
    image[2]=(u32)texture;
    image[5]=xy(TEX_W,TEX_H);
    image[6]=xy(GRID_X,GRID_Y);
    image[7]=xy(GRID_X+GRID_W,GRID_Y+GRID_H);
    image[16]=360;
    image[19]=TEX_W;
    image[20]=TEX_H;
    CALL(0x10739985u,void,void)();
    CALL(0x105aa2dbu,void,const u32 *)(image);
    CALL(0x105a8b47u,void,void)();
    CALL(0x10739989u,void,void)();
}

static void draw(u32 widget)
{
    CALL(0x10739c3bu,void,u32)(widget);
    if (!WORD(widget+0x44)) return;
    u32 origin=CALL(0x10739c47u,u32,u32)(widget);
    draw_grid();
    for (int i=1;i<4;++i) {
        fill(origin,GRID_X+GRID_W*i/4,GRID_Y,1,GRID_H,0xffffff40u);
        fill(origin,GRID_X,GRID_Y+GRID_H*i/4,GRID_W,1,0xffffff40u);
    }
    u32 rg=picker.rgb&0xffff00u;
    for (int i=0;i<16;++i) {
        u32 shade=rg|(255-17*i);
        fill(origin,BLUE_X,GRID_Y+GRID_H*i/16,BLUE_W,GRID_H/16,(shade<<8)|255u);
    }
    frame(origin,GRID_X-2,GRID_Y-2,GRID_W+4,GRID_H+4,
          picker.blue_focus ? 0x818181ffu : 0xf4c95affu);
    frame(origin,BLUE_X-2,GRID_Y-2,BLUE_W+4,GRID_H+4,
          picker.blue_focus ? 0xf4c95affu : 0x818181ffu);
    int x=GRID_X+((picker.rgb>>16)&255u)*(GRID_W-1)/255;
    int y=GRID_Y+(255-((picker.rgb>>8)&255u))*(GRID_H-1)/255;
    int by=GRID_Y+(255-(picker.rgb&255u))*(GRID_H-1)/255;
    frame(origin,x-7,y-7,15,15,0x000000ffu);
    frame(origin,x-5,y-5,11,11,0xffffffffu);
    fill(origin,BLUE_X-4,by-2,BLUE_W+8,5,0x000000ffu);
    fill(origin,BLUE_X-4,by,BLUE_W+8,1,0xffffffffu);
    fill(origin,SWATCH_X,SWATCH_Y,SWATCH_W,SWATCH_H,(picker.rgb<<8)|255u);
    frame(origin,SWATCH_X-2,SWATCH_Y-2,SWATCH_W+4,SWATCH_H+4,0x818181ffu);
}

static u32 widget(const u32 *page,u32 id)
{
    return page[3] ? CALL(0x10635cefu,u32,u32,u32)(id,page[3]) : 0;
}

static void touch_widget(u32 object,u32 state) { (void)object; (void)state; }

static void init(const u32 *page)
{
    u32 canvas=widget(page,CANVAS_ID);
    if (!canvas || HALF(canvas+4)!=6 || WORD(canvas+0x4c)!=0x106eefb3u) return;
    CALL(0x1062262fu,void,u32,void (*)(u32,u32))(canvas,touch_widget);
    CALL(0x106232efu,void,u32,u32,u32,u32)(canvas,0x05cb02cbu,0,0);
    WORD(canvas+0xcc)=0;
    WORD(canvas+0x4c)=(u32)draw;
}

static void redraw(void)
{
    const u32 *page=(const u32 *)ROTATION_PAGE;
    u32 canvas=widget(page,CANVAS_ID);
    if (!canvas || WORD(canvas+0x4c)!=(u32)draw) return;
    write_value();
    u32 label=widget(page,VALUE_ID);
    if (label) CALL(0x106361cdu,void,u32,u32)(label,VALUE_SLOT);
    CALL(0x1063618bu,void,u32,u32)(canvas,1);
    CALL(0x1063618bu,void,u32,u32)(WORD(canvas+0x48),1);
    CALL(0x1061db49u,void,const u32 *)(page);
    CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
}

static unsigned clamp(int value) { return value<0 ? 0 : value>255 ? 255 : (unsigned)value; }

static u32 adjust(unsigned shift,int amount)
{
    unsigned next=clamp((int)((picker.rgb>>shift)&255u)+amount);
    u32 rgb=(picker.rgb&~(255u<<shift))|(next<<shift);
    if (rgb!=picker.rgb) {
        picker.rgb=rgb;
        redraw();
    }
    return 0;
}

#define MOVE(name,shift,amount) static u32 name(void) { return adjust(shift,amount); }
MOVE(left,16,-1)
MOVE(right,16,1)
MOVE(up,picker.blue_focus ? 0 : 8,1)
MOVE(down,picker.blue_focus ? 0 : 8,-1)
MOVE(left_fast,16,-16)
MOVE(right_fast,16,16)
MOVE(up_fast,picker.blue_focus ? 0 : 8,16)
MOVE(down_fast,picker.blue_focus ? 0 : 8,-16)
#undef MOVE

static u32 toggle_blue(void)
{
    picker.blue_focus=!picker.blue_focus;
    redraw();
    return 0;
}

static u32 touch(void)
{
    u32 input=0,object=0;
    CALL(0x10623521u,void,u32 *,u32 *)(&input,&object);
    if (!input || !object || BYTE(input+8)!=1 ||
        object!=widget((const u32 *)ROTATION_PAGE,CANVAS_ID)) return 0;
    int x=HALF(input+0x12),y=HALF(input+0x14);
    if (y<GRID_Y || y>=GRID_Y+GRID_H) return 0;
    u32 vertical=(u32)(GRID_Y+GRID_H-1-y)*255u/(GRID_H-1);
    if (x>=GRID_X && x<GRID_X+GRID_W) {
        u32 red=(u32)(x-GRID_X)*255u/(GRID_W-1);
        picker.rgb=(red<<16)|(vertical<<8)|(picker.rgb&255u);
        picker.blue_focus=0;
    } else if (x>=BLUE_X-6 && x<BLUE_X+BLUE_W+6) {
        picker.rgb=(picker.rgb&0xffff00u)|vertical;
        picker.blue_focus=1;
    } else return 0;
    redraw();
    return 0;
}

static u32 save(void) { return picker.finish(picker.rgb,1); }
static u32 cancel(void) { return picker.finish(picker.rgb,0); }

static void text_widget(u32 row,u32 label,u32 id,int x,int y,int w)
{
    const u32 *heading=(const u32 *)Z72_PHOTO_GRID_WIDGETS;
    u32 *text=picker.title[row];
    for (u32 i=0;i<8;++i) text[i]=heading[i];
    text[0]=label;
    text[4]=xy(x,y);
    text[5]=xy(x+w,y+34);
    text[7]=id<<16;
}

struct z72_menu_page z72_stamp_color_picker_prepare(u32 title,u32 red,u32 green,u32 blue,u32 hint,
    u32 (*finish)(u32 rgb,int save))
{
    static const u32 events[][4]={
        {0x24f,(u32)cancel,0,0x430}, {0x252,(u32)cancel,0,0x430},
        {0x254,(u32)up,0,0x430}, {0x255,(u32)down,0,0x430},
        {0x256,(u32)left,0,0x430}, {0x257,(u32)right,0,0x430},
        {0x25c,(u32)save,0,0x430},
        {0x26e,(u32)up_fast,0,0x430}, {0x26f,(u32)down_fast,0,0x430},
        {0x270,(u32)right_fast,0,0x430}, {0x271,(u32)left_fast,0,0x430},
        {0x27d,(u32)save,0,0x430}, {0x27e,(u32)toggle_blue,0,0x430},
        {0x27f,(u32)cancel,0,0x430}, {0x2cb,(u32)touch,0,0x430},
        {0x2cf,(u32)cancel,0,0x430}, {0x31a,0,0,0x430}
    };
    const u32 *stock=(const u32 *)0xb1853fb4u; /* Single-row backing layout. */
    for (u32 i=0;i<6;++i) picker.header[i]=stock[i];
    const u32 *heading=(const u32 *)Z72_PHOTO_GRID_WIDGETS;
    for (u32 i=0;i<8;++i) picker.title[0][i]=heading[i];
    picker.title[0][0]=title;
    u32 *canvas=picker.title[1];
    canvas[1]=6;
    canvas[4]=xy(72,72);
    canvas[5]=xy(694,420);
    canvas[6]=1;
    canvas[7]=(CANVAS_ID<<16)|1u;
    text_widget(2,VALUE_SLOT,VALUE_ID,SWATCH_X,SWATCH_Y+SWATCH_H+24,114);
    /* The native setter rejects direct changes from resource text to slot text. */
    picker.title[2][1]=2;
    text_widget(3,red,RED_ID,GRID_X+GRID_W-22,386,34);
    text_widget(4,green,GREEN_ID,76,GRID_Y-6,26);
    text_widget(5,blue,BLUE_ID,BLUE_X+6,GRID_Y-34,32);
    text_widget(6,hint,HINT_ID,78,427,610);
    const u32 *back=(const u32 *)Z72_PHOTO_PREVIEW_WIDGETS+6*8;
    for (u32 i=0;i<8;++i) picker.title[7][i]=back[i];
    picker.title[8][6]=picker.title[8][7]=1;
    picker.header[2]=(u32)picker.title;
    picker.header[4]=(u32)&picker.map;
    picker.map=(u32)events;
    for (u32 i=1;i<5;++i) picker.callbacks[i]=WORD(0x10969c14u+4*i);
    picker.callbacks[0]=(u32)init;
    picker.finish=finish;
    picker.texture_blue=-1;
    return (struct z72_menu_page){picker.header,picker.callbacks};
}
