/* SPDX-License-Identifier: MIT */
#include "portrait.h"

enum {
    NOTIFICATION_ROOT=0xb1fa710cu, NOTIFICATION_WIDGET_PAINT=0x1048416bu,
    NOTIFICATION_STYLES=0x1094102cu, LIVE_NOTIFICATION_TABLE=0x1094929cu,
    FONT_SYMBOL_MEASURE=0x106b6cc1u, FONT_SYMBOL_DRAW=0x106b6e65u, FONT_BITMAP_LOCK=0xb1808c38u,
    OSD_CLEAR=0x105a95f3u, OSD_IMAGE=0x105a9911u, OSD_FINISH=0x105a8b43u
};

struct panel_transform { int scale,dx,dy; };

/* C 1.70 keeps the i-menu widgets at their original pixel size. The
 * EVF rectangle pairs at 116be30c/116be374 and 116be3dc/116be3e4 use
 * the same translation as the native dial helper at 105434b0. */
enum {
    EVF_W=1280, EVF_H=960, EVF_X=(EVF_W-LCD_W)/2, EVF_Y=470,
    EVF_MARGIN=EVF_H-EVF_Y-LCD_H, EVF_SIDE=(EVF_H-LCD_H)/2,
    PANEL_INSET=(LCD_W-LCD_H)/2, HEADER_SHIFT=GRID_TOP-OLD_TOP,
    HINT_SHIFT=FOOTER_Y-STOCK_HINT_START, PANEL_SHIFT=LCD_W-LCD_H,
    EVF_PANEL_BOTTOM=LCD_H+4, /* The WB help bar at b1823cc8 ends at y=954. */
    EVF_HINT_BOTTOM=EVF_PANEL_BOTTOM+HINT_SHIFT
};
struct origin { int x,top,bottom; };
static const struct origin lcd_origin;
static const struct origin evf_origins[]={
    [Z72_LCD_LANDSCAPE]={EVF_X,EVF_Y,EVF_MARGIN},
    [Z72_LCD_LEFT]={EVF_MARGIN,EVF_SIDE,EVF_SIDE},
    [Z72_LCD_RIGHT]={EVF_W-LCD_W-EVF_MARGIN,EVF_SIDE,EVF_SIDE},
    [UPSIDE_DOWN]={EVF_X,EVF_MARGIN,EVF_Y}
};

/* These surfaces and the font override are owned by the graphics task. */
static u32 evf_menu;
static u32 footer_orientation,footer_dirty,dial_orientation,live_inverted;
static const struct z72_lcd_box footer_area={0,FOOTER_Y,LCD_H,LCD_W-FOOTER_Y};
static const struct z72_lcd_box dial_area={0,DIAL_TOP,LCD_H,GRID_TOP-DIAL_TOP};
static const struct z72_lcd_box evf_footer={-PANEL_INSET,FOOTER_Y,LCD_W,EVF_HINT_BOTTOM-FOOTER_Y};
static const struct z72_lcd_box evf_dial={-PANEL_INSET,DIAL_STOCK_TOP+HEADER_SHIFT,LCD_W,OLD_TOP-DIAL_STOCK_TOP};
static const struct z72_lcd_box adjust_confirm={636,4,80,48};
static const struct panel_transform adjust_transform={ADJUST_SCALE,ADJUST_DX,ADJUST_DY};
static const struct panel_transform toast_transform={ADJUST_SCALE,ADJUST_DX,150};
static const struct panel_transform tracking_hint_transform={TRACKING_HINT_SCALE,TRACKING_HINT_DX,TRACKING_HINT_DY};

/* The portrait finder has room for the full 720-pixel strips and
 * settings panels, centred on the same four-column grid. */
static const struct panel_transform evf_header_transform={UNIT_SCALE,-PANEL_INSET,HEADER_SHIFT};
static const struct panel_transform evf_hint_transform={UNIT_SCALE,-PANEL_INSET,HINT_SHIFT};
static const struct panel_transform evf_setting_transform={UNIT_SCALE,-PANEL_INSET,PANEL_SHIFT};

static const struct panel_transform *evf_panel(enum page page,struct z72_lcd_box box,u32 hint)
{
    if (setting_page(page)) return &evf_setting_transform;
    if (hint) return &evf_hint_transform;
    if (box.y<OLD_TOP-2 && box.y+box.h<=OLD_TOP) return &evf_header_transform;
    return 0;
}

/* Match the main OSD by its registered address. The scratch surface and
 * the outgoing panel can both be active during an eye-sensor switch. */
static int menu_surface(int width,int height)
{
    u32 canvas=WORD(0xb181d384u),table=WORD(DRAW_TARGET+4);
    if (!canvas || !table || (table&3u)) return 0;
    u32 index=CALL(0x1056a0dbu,u32,void)();
    if (!index || index>=33 || table!=WORD(DRAW_TARGET+4)) return 0;
    u32 slot=table+24*index;
    return WORD(slot)==canvas && HALF(slot+10)==width && HALF(slot+12)==height;
}

static const struct origin *menu_origin(u32 orientation)
{
    return evf_menu ? &evf_origins[orientation] : &lcd_origin;
}

static struct z72_lcd_box rotated_box(struct z72_lcd_box box,u32 orientation)
{
    const struct origin *offset=menu_origin(orientation);
    box=z72_lcd_rotate_box(box,orientation);
    box.x+=offset->x;
    box.y+=offset->top;
    return box;
}

static struct z72_lcd_box portrait_box(struct z72_lcd_box stock,u32 orientation)
{
    if (orientation==2) return (struct z72_lcd_box){LCD_H-stock.y-stock.h,stock.x,stock.h,stock.w};
    return (struct z72_lcd_box){stock.y,LCD_W-stock.x-stock.w,stock.h,stock.w};
}

static void clear_band(struct z72_lcd_box box,u32 orientation)
{
    struct z72_lcd_box dest=rotated_box(box,orientation);
    int bottom=(evf_menu ? EVF_H : LCD_H)-dest.y-dest.h;
    u32 args[7]={(u32)dest.x,(u32)bottom,(u32)dest.w,(u32)dest.h,0,0,0};
    CALL(OSD_CLEAR,void,const u32 *)(args);
}

static int panel_bottom(enum page page)
{
    return evf_menu && page==EXTERNAL_SETTING ? EVF_PANEL_BOTTOM : LCD_H;
}

static u32 menu_draw_layout(u32 output,u32 layout,enum page page)
{
    u32 next=take_menu_rotation(output,page);
    if (next) {
        /* Erase only the previous menu's footprint on the larger finder. */
        footer_orientation=footer_dirty=dial_orientation=0;
        struct z72_lcd_box old={0,0,LCD_W,panel_bottom(page)};
        if (evf_menu && is_portrait(layout)) {
            old.x=-PANEL_INSET;
            if (page==EXTERNAL_SETTING) old.y=PANEL_SHIFT;
            else old.h=EVF_HINT_BOTTOM;
        } else if (evf_menu && layout==LANDSCAPE_LAYOUT) old.h=EVF_PANEL_BOTTOM;
        clear_band(old,evf_menu && is_rotated(layout) ? layout : Z72_LCD_LANDSCAPE);
    } else {
        /* Ordinary partial paints keep the layout shared with input. */
        if (layout) return layout;
        u32 sensed=CALL(ORIENTATION_GET,u32,void)();
        if (sensed>UPSIDE_DOWN) {
            sensed=last_menu_orientation();
            if (!sensed && !evf_menu) sensed=z72_lcd_live_orientation();
        }
        next=is_rotated(sensed) ? sensed : LANDSCAPE_LAYOUT;
    }
    set_menu_orientation(output,next);
    return next;
}

static void begin_footer(u32 orientation)
{
    if (!footer_dirty && footer_orientation==orientation) return;
    struct z72_lcd_box area=evf_menu ? evf_footer : footer_area;
    if (footer_orientation && footer_orientation!=orientation) clear_band(area,footer_orientation);
    clear_band(area,orientation);
    footer_orientation=orientation;
    footer_dirty=0;
}

static void begin_dial(u32 orientation)
{
    if (dial_orientation==orientation) return;
    struct z72_lcd_box area=evf_menu ? evf_dial : dial_area;
    if (dial_orientation) clear_band(area,dial_orientation);
    clear_band(area,orientation);
    dial_orientation=orientation;
}

static u32 overlaps(struct z72_lcd_box a,struct z72_lcd_box b)
{
    return a.x<b.x+b.w && b.x<a.x+a.w && a.y<b.y+b.h && b.y<a.y+a.h;
}

static u32 touch_toast_target(u32 target)
{
    /* Live notification records 21 through 25 describe the five touch modes.
     * The native painter attaches item 7 to group 4 only while drawing it. */
    u32 index=(unsigned short)HALF(DISPLAY_SNAPSHOT+0x248);
    if (index<21 || index>25) return 0;
    u32 node=WORD(NOTIFICATION_ROOT+0xa0);
    if (!ram_words(node,3)) return 0;
    u32 widget=WORD(node+8);
    u32 style=(unsigned short)HALF(LIVE_NOTIFICATION_TABLE+24*index);
    if (!ram_words(widget,0x50/4) || WORD(widget)!=7 ||
        WORD(widget+0x4c)!=NOTIFICATION_WIDGET_PAINT ||
        WORD(widget+8)!=WORD(NOTIFICATION_STYLES+32*style)) return 0;

    /* Resolve the native notification plane and match the currently selected
     * graphics buffer. Live-view focus, overlays, and other messages can use
     * the same coordinates while the toast is being painted. */
    u32 output=WORD(NOTIFICATION_ROOT+0xbc), layer=WORD(NOTIFICATION_ROOT+0xc0);
    if (output>2 || (layer!=1 && layer!=4) || WORD(NOTIFICATION_ROOT+0xc4)!=2) return 0;
    u32 surface=CALL(0x1068cf07u,u32,u32,u32,u32)(output,layer,2);
    u32 buffer=ram_words(surface,0x2c/4) ? WORD(surface+0x28) : 0;
    /* The graphics task's own registry can live in the low graphics RAM
     * mapping. Use the same current-slot lookup as the native renderer. */
    u32 table=WORD(DRAW_TARGET+4);
    if (!buffer || target==0xff || !table || (table&3u)) return 0;
    u32 slot=table+24*CALL(0x1056a0dbu,u32,void)();
    return BYTE(slot+8)==target && WORD(slot)==buffer;
}

static struct z72_lcd_box text_bounds(const volatile unsigned short *desc)
{
    const struct origin *src=menu_origin(0);
    return (struct z72_lcd_box){desc[0x5e/2]-src->x,LCD_H+src->bottom-desc[0x64/2],
        desc[0x62/2]-desc[0x5e/2],desc[0x64/2]-desc[0x60/2]};
}

static u32 relocate_hint(struct z72_lcd_box *box,u32 command)
{
    int full_width=box->x==0 && box->w==LCD_W && (command==0x13 || command==0x17);
    if (box->x<STOCK_HINT_LEFT && !full_width) {
        if (command!=0x17 || box->x+box->w<=STOCK_HINT_LEFT) return 0;
        box->w-=STOCK_HINT_LEFT-box->x;
        box->x=STOCK_HINT_LEFT;
    }
    scale_box(box,FOOTER_SCALE,FOOTER_SCALE,FOOTER_DX,FOOTER_DY);
    if (full_width) { box->x=0; box->w=LCD_H; }
    return box->y>=FOOTER_Y && onscreen(*box,LCD_H,LCD_W);
}

/* The 0x19 renderer scales before rotating about the destination centre.
 * Its input box therefore describes the image before the quarter-turn. */
__attribute__((target("hwdiv")))
static struct z72_lcd_box quarter_turn_image_box(struct z72_lcd_box dest,int sw,int sh,u32 angle)
{
    int width=(dest.w*sw+sh/2)/sh, height=(dest.h*sh+sw/2)/sw;
    if (width<1) width=1;
    if (height<1) height=1;
    int half=(width+height)/2;
    if (angle==90) {
        dest.x+=height-half;
        dest.y+=dest.h-half;
    } else {
        dest.x+=dest.w-half;
        dest.y+=width-half;
    }
    dest.w=width;
    dest.h=height;
    return dest;
}

static enum placement relocate_label(struct z72_lcd_box *stock,struct z72_lcd_box *dest,enum page page,int anchor_y)
{
    /* The font API positions the lower edge in its bottom-left coordinate space. */
    stock->y=clamp(anchor_y-stock->h,0,LCD_H-stock->h);
    if (grid_page(page) && anchor_y>=218 && anchor_y<OLD_TOP && stock->h<=OLD_TOP-208)
        stock->y=clamp(stock->y,208,OLD_TOP-stock->h);
    *dest=*stock;
    enum placement placement=relocate_box(dest,page,0);
    if (placement) return placement;
    /* Some live widgets supply a tighter box than their surrounding UI slot. */
    if (!live_page(page)) return 0;
    stock->y=clamp(anchor_y,0,LCD_H-stock->h);
    *dest=*stock;
    return relocate_box(dest,page,0);
}

static u32 title_clear(u32 command,struct z72_lcd_box stock)
{
    return command==0x17 && stock.x==88 && stock.y==228 && stock.w==544 && stock.h==44;
}

/* An edge shared in the original 6x2 grid can border two separate tiles. */
static u32 relocate_edge(struct z72_lcd_box stock,struct z72_lcd_box *boxes)
{
    if (stock.w<=2 && stock.h>=CELL_H-3 && stock.h<=CELL_H+3) {
        int col=(stock.x+CELL_W/2)/CELL_W;
        int y=stock.y-OLD_TOP;
        if (col<0 || col>6 || stock.x<col*CELL_W-2 || stock.x>col*CELL_W+1) return 0;
        int row=y<=2 && y>=-2 ? 0 : y>=CELL_H-2 && y<=CELL_H+2 ? 1 : -1;
        if (row<0) return 0;
        int right=row*6+col;
        if (col>0) boxes[0]=tile_box(right-1,CELL_W-stock.w,0,stock.w,CELL_H);
        if (col==6 || (col>0 && right%4!=0)) return 1;
        boxes[col>0]=tile_box(right,0,0,stock.w,CELL_H);
        return col>0 ? 2 : 1;
    }
    if (stock.h<=2 && stock.w>=CELL_W-2 && stock.w<=CELL_W+3) {
        int col=(stock.x+stock.w/2)/CELL_W;
        int y=stock.y-OLD_TOP;
        if (col<0 || col>=6 || stock.x<col*CELL_W-2 || stock.x>col*CELL_W+2) return 0;
        int edge=y<=2 && y>=-2 ? 0 : y>=CELL_H-3 && y<=CELL_H+2 ? 1 :
                 y>=2*CELL_H-3 && y<=2*CELL_H+2 ? 2 : -1;
        if (edge<0) return 0;
        if (edge>0) boxes[0]=tile_box((edge-1)*6+col,0,CELL_H-stock.h,CELL_W,stock.h);
        if (edge<2) boxes[edge>0]=tile_box(edge*6+col,0,0,CELL_W,stock.h);
        return edge==1 ? 2 : 1;
    }
    return 0;
}

static const volatile unsigned short *text_descriptor;
static const struct panel_transform *text_transform;
static enum page text_page;
static u32 text_orientation;
static int text_symbol_sx, text_symbol_sy, text_symbol_top, text_symbol_bottom;

static u32 draw_rotation(u32 orientation)
{
    return orientation==UPSIDE_DOWN ? 180u : orientation==2 ? 90u : 270u;
}

static u32 hint_text(const volatile unsigned short *desc)
{
    struct z72_lcd_box b=text_bounds(desc);
    return stock_hint(b.y,b.y+b.h);
}

/* Decode through the same native bitmap reader and allocator as the stock symbol callback. */
struct symbol_info {
    u32 width,height,depth,format,attributes[3],palette,bytes,stride,source[3];
};

static u32 decode_symbol(u32 asset,u32 length,struct symbol_info *info)
{
    u32 reader[3]={0}, allocation=0;
    CALL(0x103d5919u,void,u32)(FONT_BITMAP_LOCK);
    CALL(0x106b76fdu,void,u32 *)(reader);
    if (reader[0]) {
        CALL(0x106b75a5u,void,u32,u32,u32 *,struct symbol_info *,u32)(asset,length,reader,info,0);
        if (info->width && info->width<=LCD_H && info->height && info->height<=LCD_H &&
            info->stride && info->bytes && info->bytes<=128*1024 &&
            info->stride<=info->bytes && (unsigned long long)info->stride*info->height<=info->bytes) {
            allocation=CALL(0x106b7395u,u32,u32)(info->bytes+127);
        }
        if (allocation) {
            u32 output[2]={(allocation+127)&~127u,info->bytes};
            if (!CALL(0x106b7521u,u32,u32 *,struct symbol_info *,const u32 *)(reader,info,output)) {
                CALL(0x1034fe7fu,void,u32)(allocation);
                allocation=0;
            }
        } else {
            CALL(0x1054d799u,void,u32 *,u32 *,u32 *)(reader,reader+1,reader+2);
        }
    }
    CALL(0x103d58fbu,void,u32)(FONT_BITMAP_LOCK);
    return allocation;
}

static u32 draw_menu_symbol(const u32 *glyph,u32 capacity,u32 *attributes,u32 descriptor)
{
    (void)capacity; (void)attributes;
    if (!glyph[0]) return 0; /* Measurement is handled by the stock callback. */
    u32 code=glyph[1], asset=0, length=0;
    if (code>=0xe700 && code<=0xe702 && BYTE(descriptor+0x7e + 8*(code-0xe700))==1) {
        u32 override=WORD(descriptor+0x80+8*(code-0xe700));
        CALL(0x106b734bu,void,u32,u32 *,u32 *)(override,&length,&asset);
    } else {
        CALL(0x106b7345u,void,u32,u32 *,u32 *)(code,&length,&asset);
    }
    if (!asset || !length) return 0;

    int metrics[4];
    u32 context=WORD(descriptor+0x94);
    if (CALL(0x10673cb5u,u32,u32,int *)(context,metrics)) return 0;
    struct symbol_info info;
    CALL(0x10361035u,void,void *,u32)(&info,sizeof(info));
    u32 allocation=decode_symbol(asset,length,&info);
    if (!allocation) return 0;

    const int *matrix=(const int *)glyph[2];
    int w=(int)info.width, h=(int)info.height;
    const struct origin *offset=menu_origin(text_orientation);
    int x=matrix[5]-offset->bottom*UNIT_SCALE, baseline=matrix[2]-offset->x*UNIT_SCALE;
    if (text_orientation==1) {
        x=LCD_H*UNIT_SCALE-x;
        baseline=LCD_W*UNIT_SCALE-baseline;
    } else if (text_orientation==UPSIDE_DOWN) {
        baseline=x;
        x=LCD_W*UNIT_SCALE-(matrix[2]-offset->x*UNIT_SCALE);
    }
    int ascent=(int)((long long)(unsigned short)HALF(descriptor+0xa)*
                     ((long long)metrics[1]-metrics[2])/2);
    /* The native provider vertically centres the bitmap on the font's em box. */
    int top=baseline-fixed_product(h*(UNIT_SCALE/2)+ascent,text_symbol_sy);
    struct z72_lcd_box box={x>>16,top>>16,fixed_product(w,text_symbol_sx),fixed_product(h,text_symbol_sy)};
    int canvas_width=text_orientation==UPSIDE_DOWN ? LCD_W : LCD_H;
    int inset=evf_menu && is_portrait(text_orientation) ? PANEL_INSET : 0;
    if (box.y>=text_symbol_top && box.x>=-inset && box.x+box.w<=canvas_width+inset &&
        box.y+box.h<=text_symbol_bottom && box.w>0 && box.h>0) {
        static const unsigned char formats[]={0,1,5,7,9,10};
        u32 kind[5]={info.depth,info.format,info.palette,0,0};
        CALL(0x106b74c3u,void,u32 *)(kind);
        if (kind[3]<sizeof(formats)) {
            struct z72_lcd_box dest=rotated_box(box,text_orientation);
            u32 image[23];
            CALL(0x10361035u,void,void *,u32)(image,sizeof(image));
            image[1]=formats[kind[3]];
            image[2]=(allocation+127)&~127u;
            image[5]=(u32)w | ((u32)h<<16);
            image[6]=(u32)dest.x | ((u32)dest.y<<16);
            image[7]=(u32)(dest.x+dest.w) | ((u32)(dest.y+dest.h)<<16);
            image[8]=WORD(descriptor+0x28);
            image[14]=kind[4];
            image[16]=draw_rotation(text_orientation);
            image[19]=((u32)w+15)&~15u;
            image[20]=((u32)h+7)&~7u;
            CALL(OSD_IMAGE,void,const u32 *)(image);
            CALL(OSD_FINISH,void,void)();
            CALL(0x10673ecfu,u32,u32,u32)(context,image[8]);
        }
    }
    CALL(0x1034fe7fu,void,u32)(allocation);
    return 0;
}

/* This callback is installed only for the duration of one synchronous text
 * packet. Bounding-box queries retain the stock matrix for text alignment. */
static u32 render_text(u32 *context,void *options,const int *origin,void *metrics,void *bounds)
{
    u32 (*render)(u32 *,void *,const int *,void *,void *)=CALL(Z72_FONT_RENDER,u32,u32 *,void *,const int *,void *,void *);
    u32 *matrix=context+0x34/4;
    if (metrics || bounds || !origin) return render(context,options,origin,metrics,bounds);
    const volatile unsigned short *desc=text_descriptor;
    u32 inverted=text_orientation==UPSIDE_DOWN;
    u32 hint=!inverted && grid_page(text_page) && hint_text(desc);
    u32 child_hint=!inverted && setting_page(text_page) && hint_text(desc);
    if (!matrix[0] || !matrix[4] || matrix[0]>2*UNIT_SCALE ||
        matrix[4]>2*UNIT_SCALE || matrix[1] || matrix[3])
        return hint || child_hint ? 0 : render(context,options,origin,metrics,bounds);

    const struct origin *src=menu_origin(0);
    int mx=(int)(matrix[2]-src->x*UNIT_SCALE), my=(int)(matrix[5]-src->bottom*UNIT_SCALE);
    int x=(int)((u32)fixed_product(origin[0],(int)matrix[0])+mx)>>16;
    int y=LCD_H-((int)((u32)fixed_product(origin[1],(int)matrix[4])+my)>>16);
    int width=desc[0xac/2], height=desc[0xae/2];
    if (!width) width=desc[8/2];
    if (!height) height=desc[0xa/2];
    width=fixed_product(width,(int)matrix[0]);
    height=fixed_product(height,(int)matrix[4]);
    hint=hint || (!inverted && grid_page(text_page) && y>STOCK_GRID_END);
    child_hint=child_hint || (!inverted && setting_page(text_page) && y>STOCK_GRID_END);
    if (x<0 || x>=LCD_W || y<0 || y>panel_bottom(text_page) || (!child_hint &&
        (width<=0 || width>LCD_W || height<=0 || height>LCD_H)))
        return hint || child_hint ? 0 : render(context,options,origin,metrics,bounds);
    struct z72_lcd_box stock={x,y,width,height}, dest;
    struct z72_lcd_box meter;
    struct z72_lcd_box bounds_box=text_bounds(desc);
    u32 meter_label=text_page==LIVE && movie_meter_label(bounds_box,&meter,text_orientation);
    if (meter_label)
        dest=(struct z72_lcd_box){meter.x+(meter.w-width)/2,meter.y+(meter.h+height)/2,width,height};
    int anchor=y;
    if (grid_page(text_page)) {
        int left=bounds_box.x, top=bounds_box.y;
        int right=left+bounds_box.w, bottom=top+bounds_box.h;
        if (left>=88 && right<=632 && right>left && top>=208 && bottom<=OLD_TOP && bottom>top)
            anchor=bottom<OLD_TOP ? bottom : OLD_TOP-1;
    }
    enum placement place=UNMAPPED;
    const struct panel_transform *transform=evf_menu && !inverted ?
        evf_panel(text_page,bounds_box,hint) : text_transform;
    if (meter_label || transform) {
        if (hint) begin_footer(text_orientation);
        place=NORMAL;
    } else if (inverted) {
        dest=stock;
        place=NORMAL;
    } else if (hint) {
        dest=(struct z72_lcd_box){x,y-height,width,height};
        if (!relocate_hint(&dest,0)) return 0;
        begin_footer(text_orientation);
    } else if (child_hint) {
        place=text_page==SETTING ? FIT_WIDTH : FIT_PAGE;
    } else {
        place=relocate_label(&stock,&dest,text_page,anchor);
        if (!place || !onscreen(dest,LCD_H,LCD_W))
            return render(context,options,origin,metrics,bounds);
    }
    u32 dial=text_page==DIAL && (place==FIT_PAGE || transform==&evf_header_transform);
    if (dial) begin_dial(text_orientation);

    u32 saved[7];
    for (u32 i=0;i<7;++i) saved[i]=matrix[i];
    /* Use the same scale as the corresponding rectangles and bitmaps. */
    int sx=transform ? transform->scale : hint ? FOOTER_SCALE : place==HUD ? HUD_SCALE :
           place==FIT_WIDTH || place==FIT_PAGE ? WIDTH_SCALE : UNIT_SCALE;
    int sy=transform ? transform->scale : hint ? FOOTER_SCALE : place==HUD ? HUD_SCALE :
           place==FIT_PAGE ? WIDTH_SCALE : UNIT_SCALE;
    int child_shift=text_page==SETTING ? SETTING_SHIFT : EXTERNAL_SHIFT;
    int dx=transform ? transform->dx*UNIT_SCALE : hint ? FOOTER_DX*UNIT_SCALE :
           child_hint ? 0 : dest.x*UNIT_SCALE-x*sx;
    int dy=transform ? transform->dy*UNIT_SCALE : hint ? FOOTER_DY*UNIT_SCALE : child_hint ? child_shift*UNIT_SCALE :
           dest.y*UNIT_SCALE-stock.y*sy;
    int tx=dx+fixed_product(mx,sx);
    int ty=dy+LCD_H*sy-fixed_product(my,sy);
    int ax=fixed_product((int)saved[0],sx), ay=fixed_product((int)saved[4],sy);
    z72_lcd_font_transform(matrix,text_orientation,ax,ay,tx,ty);
    const struct origin *offset=menu_origin(text_orientation);
    matrix[2]+=offset->x*UNIT_SCALE;
    matrix[5]+=offset->bottom*UNIT_SCALE;
    /* Inline bitmap glyphs need the same rotation as ordinary text, including
     * live-view status symbols and OK/exit hints. */
    u32 provider_slot=0, provider=0, local_provider[5];
    if (inverted || hint || setting_page(text_page) || dial || live_page(text_page)) {
        u32 state=context[0x45d8/4];
        if (ram_words(state,0xbc/4) && WORD(state+0xb4)==1) {
            provider=WORD(state+0xb8);
            if (ram_words(provider,5) && WORD(provider+8)==FONT_SYMBOL_MEASURE &&
                WORD(provider+12)==FONT_SYMBOL_DRAW && WORD(provider+16)==(u32)text_descriptor) {
                for (u32 i=0;i<5;++i) local_provider[i]=WORD(provider+i*4);
                local_provider[3]=(u32)draw_menu_symbol;
                text_symbol_sx=sx;
                text_symbol_sy=sy;
                text_symbol_top=inverted || live_page(text_page) || evf_menu ? 0 :
                                hint ? FOOTER_Y : dial ? DIAL_TOP : child_shift;
                text_symbol_bottom=inverted ? panel_bottom(text_page) : dial ? GRID_TOP :
                                   evf_menu ? EVF_HINT_BOTTOM : LCD_W;
                provider_slot=state+0xb8;
                WORD(provider_slot)=(u32)local_provider;
            }
        }
    }
    u32 result=render(context,options,origin,metrics,bounds);
    if (provider_slot) WORD(provider_slot)=provider;
    for (u32 i=0;i<7;++i) matrix[i]=saved[i];
    return result;
}

static u32 portrait_text(volatile u32 *message,enum page page,u32 orientation)
{
    u32 descriptor=z72_graphics_text_descriptor(message);
    if (!descriptor) return 0;
    text_descriptor=(const volatile unsigned short *)descriptor;
    text_page=page==LIVE_TOAST ? LIVE : page;
    text_orientation=orientation;
    u32 reflow=is_portrait(orientation);
    u32 hint=reflow && (grid_page(page) || setting_page(page)) && hint_text(text_descriptor);
    struct z72_lcd_box bounds=text_bounds(text_descriptor);
    u32 dial=reflow && page==DIAL && stock_dial(bounds.y,bounds.y+bounds.h);
    u32 adjust=page==LIVE_ADJUST && stock_adjust_panel(bounds);
    u32 toast=page==LIVE_TOAST;
    u32 tracking_hint=reflow && live_page(page) && stock_tracking_hint(bounds);
    text_transform=reflow ? (toast ? &toast_transform : adjust ? &adjust_transform :
                             tracking_hint ? &tracking_hint_transform : 0) : 0;
    /* For these panels the stock backing rectangle retains its old origin. */
    return z72_graphics_render_text(message,descriptor,render_text,
        (hint || dial || adjust || toast || tracking_hint) && message[4]==Z72_GRAPHICS_FAMILY+0x34);
}

static u32 focus_marker(u32 color,struct z72_lcd_box box)
{
    u32 r=color>>24, g=(color>>16)&255u, b=(color>>8)&255u;
    if (r>=0xc0u && g<0x80u && b<0x60u) {
        /* The red low-battery glyph shares the AF colour. Its foreground
         * and outline occupy the same 60x32 native LCD slot (0xb2bb22e8). */
        if (box.x>=2 && box.x+box.w<=62 && box.y>=396 && box.y+box.h<=428 &&
            box.w>32 && box.h>0) return 0;
        return 1;
    }
    return r<0x40u && g>=0xc0u && b<0x40u;
}

static u32 consume_draw(volatile u32 *message)
{
    message[6]=0;
    CALL(Z72_GRAPHICS_COMPLETE,void,u32,u32)(0x42010062u,0);
    return 1;
}

static u32 overlay_draw(volatile u32 *message,u32 command,const struct z72_lcd_overlay_layout *layout)
{
    u32 words;
    switch (command) {
    case 0x13: words=8; break;
    case 0x16: case 0x17: words=7; break;
    case 0x19: words=19; break;
    case 0x1a: words=25; break;
    default: return 0;
    }
    if (message[3]!=Z72_GRAPHICS_COMPLETE || !ram_words(message[5],words)) return 0;
    const volatile u32 *source=(const volatile u32 *)message[5];
    struct z72_lcd_box box;
    u32 image=command==0x19 || command==0x1a,payload[25];
    for (u32 i=0;i<words;++i) payload[i]=source[i];
    if (image) {
        int x=(short)payload[6],y=(short)(payload[6]>>16);
        int w=(short)payload[7]-x,h=(short)(payload[7]>>16)-y;
        int sw=(short)payload[5]-(short)payload[4],sh=(short)(payload[5]>>16)-(short)(payload[4]>>16);
        if (payload[0]>1 || sw<=0 || sh<=0 || sw>LCD_W || sh>LCD_H) return 0;
        if (payload[0]==1) { w=sw; h=sh; }
        box=(struct z72_lcd_box){x+layout->dx,y+layout->dy,w,h};
        box=z72_lcd_rotate_box(box,layout->orientation);
        u32 angle=(draw_rotation(layout->orientation)+(payload[16]&0xffffu))%360u;
        if (command==0x19 && (angle==90 || angle==270)) box=quarter_turn_image_box(box,sw,sh,angle);
        payload[0]=0;
        payload[6]=(u32)(unsigned short)box.x|((u32)(unsigned short)box.y<<16);
        payload[7]=(u32)(unsigned short)(box.x+box.w)|((u32)(unsigned short)(box.y+box.h)<<16);
        payload[16]=(payload[16]&0xffff0000u)|angle;
    } else {
        box=(struct z72_lcd_box){(int)payload[0]+layout->dx,
            LCD_H-(int)payload[1]-(int)payload[3]+layout->dy,(int)payload[2],(int)payload[3]};
        box=z72_lcd_rotate_box(box,layout->orientation);
        payload[0]=box.x;
        payload[1]=LCD_H-box.y-box.h;
        payload[2]=box.w;
        payload[3]=box.h;
    }
    u32 local[7];
    for (u32 i=0;i<7;++i) local[i]=message[i];
    local[3]=(u32)z72_graphics_defer_completion;
    local[5]=(u32)payload;
    z72_graphics_draw_content(local);
    message[6]=local[6];
    CALL(Z72_GRAPHICS_COMPLETE,void,u32,u32)(0x42010062u,local[6]);
    return 1;
}

u32 portrait_draw(volatile u32 *message)
{
    u32 command=message[4]-Z72_GRAPHICS_FAMILY;
    if (command>=Z72_GRAPHICS_CODE_COUNT) return 0;
    enum page scene=current_page();
    u32 output=WORD(DISPLAY_OUTPUTS)&7u;
    u32 lcd=output==Z72_LCD_OUTPUT;
    u32 live_lcd=lcd && z72_active_live_output()==Z72_LCD_OUTPUT;
    u32 target=BYTE(DRAW_TARGET),words;
    evf_menu=0;
    const struct z72_lcd_overlay_layout *overlay=z72_graphics_overlay_layout();
    if (overlay && live_lcd && target==2)
        return overlay->orientation ? overlay_draw(message,command,overlay) : 0;
    /* The native display switch can repaint the i menu before restoring
     * the live-view scene. Route menu drawing by the selected output. */
    lcd=(grid_page(scene) || setting_page(scene)) ? lcd : live_lcd;
    if ((grid_page(scene) || setting_page(scene)) && rotation_enabled()) {
        if (output==Z72_EVF_OUTPUT) {
            if (WORD(SHOOTING_MODE)>1 || !menu_surface(EVF_W,EVF_H)) return 0;
            evf_menu=1;
        } else if (lcd && target==2 && !live_lcd && !menu_surface(LCD_W,LCD_H)) return 0;
    }
    enum page page=lcd || evf_menu ? scene : OTHER;
    u32 live_canvas=page==LIVE && target==2;
    if (page!=NATIVE_SCREEN && !rotation_enabled()) page=OTHER;
    u32 grid=grid_page(page);
    u32 adjust=adjustment_orientation();
    if (page!=LIVE_ADJUST && adjust && (!live_lcd || page==NATIVE_SCREEN || target==2)) {
        if (live_lcd && page!=NATIVE_SCREEN && is_rotated(adjust)) {
            struct z72_lcd_box panel={ADJUST_LEFT,ADJUST_TOP,ADJUST_RIGHT-ADJUST_LEFT,ADJUST_BOTTOM-ADJUST_TOP};
            struct z72_lcd_box confirm=adjust_confirm;
            if (is_portrait(adjust)) {
                scale_box(&panel,ADJUST_SCALE,ADJUST_SCALE,ADJUST_DX,ADJUST_DY);
                scale_box(&confirm,HUD_SCALE,HUD_SCALE,HUD_DX,HUD_DY);
            }
            clear_band(panel,adjust);
            clear_band(confirm,adjust);
        }
        set_adjustment_orientation(0);
    }
    static u32 cached_output;
    u32 menu_canvas=evf_menu || (lcd && target==2);
    if (scene==NATIVE_SCREEN || cached_output!=output || (!lcd && !evf_menu)) {
        footer_orientation=footer_dirty=dial_orientation=0;
        cached_output=output;
    }
    if (!grid && menu_canvas && footer_orientation) {
        clear_band(evf_menu ? evf_footer : footer_area,footer_orientation);
        footer_orientation=0;
        footer_dirty=0;
    }
    if (page!=DIAL && menu_canvas && dial_orientation) {
        clear_band(evf_menu ? evf_dial : dial_area,dial_orientation);
        dial_orientation=0;
    }
    /* The output can switch to the EVF while the i menu is still open. */
    if (scene==NATIVE_SCREEN || live_page(scene) ||
        (page==OTHER && (!rotation_enabled() || !menu_app_active()))) reset_menu_layout();
    u32 layout=page==LIVE ? z72_lcd_live_orientation() : menu_orientation();
    if (live_canvas) {
        u32 inverted=page==LIVE && layout==UPSIDE_DOWN;
        if (inverted!=live_inverted) {
            /* Clear the previous HUD on the graphics task's LCD surface. */
            clear_band((struct z72_lcd_box){0,0,LCD_W,LCD_H},UPSIDE_DOWN);
            live_inverted=inverted;
        }
    } else if (page==NATIVE_SCREEN || !live_lcd) live_inverted=0;
    if (grid && lcd && is_portrait(layout) && target==1 && command==0x17 &&
        message[3]==Z72_GRAPHICS_COMPLETE && ram_words(message[5],7)) {
        const volatile u32 *rect=(const volatile u32 *)message[5];
        if (rect[0]==0 && rect[1]==0 && rect[2]==LCD_W && rect[3]==LCD_H) footer_dirty=1;
    }
    u32 text=command==0x34 || command==0x37 || command==0x38;
    u32 toast=page==LIVE && is_rotated(layout) &&
             (text || command==0x13 || command==0x16 || command==0x17) && touch_toast_target(target);
    if (page==OTHER || page==NATIVE_SCREEN || (!menu_canvas && !toast)) return 0;
    u32 address=message[5];
    if (!text) {
        if (message[3]!=Z72_GRAPHICS_COMPLETE) return 0;
        switch (command) {
        case 0x13: words=8; break;
        case 0x16: case 0x17: words=7; break;
        case 0x19: case 0x1c: words=19; break;
        case 0x1a: words=25; break;
        default: return 0;
        }
        if (!ram_words(address,words)) return 0;
    }
    if (grid || setting_page(page)) {
        layout=menu_draw_layout(output,layout,page);
    } else if (page==LIVE_ADJUST) {
        /* Exposure adjustments keep their opening orientation. */
        layout=adjust;
        if (!layout) {
            u32 orientation=CALL(ORIENTATION_GET,u32,void)();
            layout=is_rotated(orientation) ? orientation : LANDSCAPE_LAYOUT;
            set_adjustment_orientation(layout);
        }
    }
    if (text) {
        if (!is_rotated(layout)) return 0;
        u32 handled=portrait_text(message,toast ? LIVE_TOAST : page,layout);
        if (!handled && grid) footer_dirty=1;
        return handled;
    }
    u32 image=command>=0x19 && command<=0x1c && command!=0x1b;
    const volatile u32 *source=(const volatile u32 *)address;
    const struct origin *src=menu_origin(0);
    struct z72_lcd_box stock;
    u32 angle=0;
    int source_width=0, source_height=0;
    if (image) {
        u32 mode=source[0], start=source[6], end=source[7];
        u32 source_start=source[4], source_end=source[5];
        if (mode>1) return 0;
        int x,y,w,h;
        if (command==0x1c) {
            /* This renderer has 16.16 destination coordinates and no angle. */
            x=(int)start>>16;
            y=(int)end>>16;
            w=((int)source[8]>>16)-x;
            h=((int)source[9]>>16)-y;
        } else {
            angle=source[16]&0xffffu;
            x=(short)start;
            y=(short)(start>>16);
            w=(short)end-x;
            h=(short)(end>>16)-y;
        }
        source_width=(short)source_end-(short)source_start;
        source_height=(short)(source_end>>16)-(short)(source_start>>16);
        if (mode==1) { w=source_width; h=source_height; }
        stock=(struct z72_lcd_box){x-src->x,y-src->top,w,h};
        if (w>=600 && h>=400) {
            if (grid && is_portrait(layout)) footer_dirty=1;
            return 0; /* Full preview and surface copies. */
        }
    } else {
        int x=(int)(source[0]-src->x), y=(int)(source[1]-src->bottom), w=(int)source[2], h=(int)source[3];
        if (evf_menu && w==EVF_W && h==EVF_H) {
            footer_dirty=1;
            return 0;
        }
        if (x<0 || x>LCD_W || y<-4 || y>=LCD_H || w<=0 || w>LCD_W || h<=0 || h>LCD_H) return 0;
        if (w==LCD_W && h==LCD_H) {
            if (grid && is_portrait(layout)) footer_dirty=1;
            return 0;
        }
        stock=(struct z72_lcd_box){x,LCD_H-y-h,w,h};
    }
    if (!toast && live_page(page) && ((image && command!=0x1c && focus_marker(source[8],stock)) ||
        (command==0x13 && focus_marker(source[4],stock))) && !movie_meter_segment(stock)) return 0;
    struct z72_lcd_box meter;
    if (!toast && page==LIVE && !image && movie_meter_label(stock,&meter,layout)) return 0;

    u32 backdrop=grid && (command==0x13 || command==0x17) && stock.x==0 && stock.y==OLD_TOP &&
                 stock.w==LCD_W && stock.h==2*CELL_H;
    u32 clear_title=page==GRID && title_clear(command,stock);
    u32 dial=page==DIAL && stock_dial(stock.y,stock.y+stock.h);
    /* The top grid border can extend two pixels into the stock dial strip. */
    if (dial && !image && stock.y>=OLD_TOP-2 && stock.h<=2 &&
        stock.w>=CELL_W-2 && stock.w<=CELL_W+3) dial=0;
    if (!is_rotated(layout)) return 0;
    u32 inverted=layout==UPSIDE_DOWN;
    u32 hint=!inverted && grid && onscreen(stock,LCD_W+4,LCD_H+4) && stock_hint(stock.y,stock.y+stock.h);
    u32 strip=!inverted && (hint || dial || (page==LIVE_ADJUST && stock_adjust_panel(stock)) ||
                            (image && live_page(page) && live_corner_icon(stock)));
    int panel_height=panel_bottom(page);
    if (!hint && !onscreen(stock,LCD_W+4,panel_height)) return dial ? consume_draw(message) : 0;
    if (image) {
        if (command==0x1c && (source[17] || source[18])) return strip ? consume_draw(message) : 0;
        if (!inverted && !hint && grid && stock.y>=OLD_TOP &&
            (source_width>2*CELL_W || source_height>2*CELL_H)) return 0;
        if (angle==360) angle=0;
        if (angle && (angle>270 || angle%90 || (!inverted && !strip && page!=EXTERNAL_SETTING)))
            return strip ? consume_draw(message) : 0;
        /* This path's mirror flag reflects across the entire LCD. */
        if (strip && command==0x19 && (source[15] || source_width<=0 || source_height<=0 ||
            source_width>LCD_W || source_height>LCD_H)) return consume_draw(message);
    }

    struct z72_lcd_box boxes[2];
    struct z72_lcd_box panel={0,GRID_TOP,LCD_H,3*CELL_H};
    const struct panel_transform *transform=evf_menu ? evf_panel(page,stock,hint) : 0;
    u32 count=1;
    if (inverted) {
        boxes[0]=stock;
        if (live_page(page) && !toast && !(page==LIVE_ADJUST && stock_adjust_panel(stock))) {
            struct z72_lcd_box hud=stock;
            if (!relocate_live(&hud)) return 0;
        }
        if (!onscreen(stock,LCD_W,panel_height)) return 0;
    } else if (transform) {
        boxes[0]=stock;
        boxes[0].x+=transform->dx;
        boxes[0].y+=transform->dy;
        if (hint) begin_footer(layout);
        if (dial) begin_dial(layout);
    } else if (hint) {
        boxes[0]=stock;
        if (!relocate_hint(&boxes[0],command)) return consume_draw(message);
        begin_footer(layout);
    } else if (dial) {
        boxes[0]=stock;
        if (!relocate_box(&boxes[0],page,image)) return consume_draw(message);
        begin_dial(layout);
    } else if (backdrop) boxes[0]=panel;
    else if (toast) {
        boxes[0]=stock;
        scale_box(&boxes[0],toast_transform.scale,toast_transform.scale,toast_transform.dx,toast_transform.dy);
        if (!onscreen(boxes[0],LCD_H,LCD_W)) return 0;
    }
    else if (clear_title) {
        /* Clear the reserved title band and the part of the old sideways
         * title above it, keeping the current grid and footer intact. */
        boxes[0]=(struct z72_lcd_box){0,TITLE_TOP,LCD_H,GRID_TOP-TITLE_TOP};
        boxes[1]=portrait_box(stock,layout);
        int bottom=clamp(boxes[1].y+boxes[1].h,0,TITLE_TOP);
        boxes[1].h=bottom-boxes[1].y;
        count=boxes[1].h>0 ? 2 : 1;
    } else {
        count=grid && !image ? relocate_edge(stock,boxes) : 0;
        if (!count) {
            boxes[0]=stock;
            if (!relocate_box(&boxes[0],page,image)) {
                /* An unrelated partial clear in landscape coordinates can erase a reflowed tile. */
                if (grid) {
                    if (command==0x17 && (overlaps(stock,z72_lcd_rotate_box(panel,layout)) ||
                        overlaps(stock,z72_lcd_rotate_box(footer_area,layout)))) return consume_draw(message);
                    if (overlaps(stock,z72_lcd_rotate_box(footer_area,layout))) footer_dirty=1;
                }
                return 0;
            }
            count=1;
        }
    }

    u32 payload[25], local[7];
    if (command==0x1c) {
        for (u32 i=0;i<25;++i) payload[i]=0;
        for (u32 i=0;i<6;++i) payload[i]=source[i];
        payload[8]=0xffffffffu;
        payload[9]=source[11];
        payload[11]=source[10];
        payload[17]=source[12];
        payload[18]=source[13];
        payload[20]=source[14];
        payload[21]=source[15];
        payload[22]=source[16];
    } else {
        for (u32 i=0;i<words;++i) payload[i]=source[i];
    }
    /* Image commands can clear beyond their destination before painting. */
    if (strip && image) payload[9]=0;
    for (u32 i=0;i<7;++i) local[i]=message[i];
    local[3]=(u32)z72_graphics_defer_completion;
    local[5]=(u32)payload;
    if (command==0x1c) local[4]=Z72_GRAPHICS_FAMILY+0x1a;
    angle+=draw_rotation(layout);
    if (angle>=360) angle-=360;
    for (u32 i=0;i<count;++i) {
        struct z72_lcd_box dest=rotated_box(boxes[i],layout);
        if (image) {
            if (strip && command==0x19 && (angle==90 || angle==270)) {
                dest=quarter_turn_image_box(dest,source_width,source_height,angle);
                if (dest.w>LCD_W || dest.h>LCD_H) return consume_draw(message);
            }
            payload[0]=0;
            payload[6]=(u32)(unsigned short)dest.x | ((u32)(unsigned short)dest.y<<16);
            payload[7]=(u32)(unsigned short)(dest.x+dest.w) | ((u32)(unsigned short)(dest.y+dest.h)<<16);
            payload[16]=(payload[16]&0xffff0000u) | angle;
        } else {
            payload[0]=(u32)dest.x;
            payload[1]=(u32)((evf_menu ? EVF_H : LCD_H)-dest.y-dest.h);
            payload[2]=(u32)dest.w;
            payload[3]=(u32)dest.h;
        }
        z72_graphics_draw_content(local);
    }
    message[6]=local[6];
    CALL(Z72_GRAPHICS_COMPLETE,void,u32,u32)(0x42010062u,local[6]);
    return 1;
}
