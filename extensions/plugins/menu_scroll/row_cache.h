/* SPDX-License-Identifier: MIT */
/* GuiMnu only. Parking a fractional row replaces the aligned canvas
 * with a scaled crop. Save its original pixels once, without resampling,
 * so consecutive drags need not rebuild the same widgets. */
#ifndef Z72_MENU_SCROLL_ROW_CACHE_H
#define Z72_MENU_SCROLL_ROW_CACHE_H

static struct {
    u32 bitmap,source,time,aligned,parked;
    struct scroll_rect bounds,spare;
    int height,slots,last,top,menu;
    unsigned char raw[SCROLL_MAX_SLOTS+1];
} saved_rows;

static void copy_area(int to_bitmap,struct scroll_rect *from,struct scroll_rect *to)
{
    CALL(0x1063539fu,void,u32,volatile u32 *,struct scroll_rect *,u32,volatile u32 *,struct scroll_rect *,u32,u32)
        (to_bitmap ? view->source : view->bitmap,to_bitmap ? &view->source_size : &view->bitmap_size,
         from,to_bitmap ? view->bitmap : view->source,to_bitmap ? &view->bitmap_size : &view->source_size,
         to,1,1);
}

static int cache_surfaces(void)
{
    u32 source=view->source,bitmap=view->bitmap;
    enum { MAIN_OSD=0xb181d384u, SOURCE_BYTES=720*480*4 };
    return view->source_size==(720|(480<<16)) && source==WORD(MAIN_OSD) &&
        osd_surface(source,SOURCE_BYTES) && track_surface(bitmap,LCD_WIDTH,3*list.height) &&
        (source+SOURCE_BYTES<=bitmap || bitmap+3*list.height*LCD_WIDTH*4<=source);
}

/* Check both the parked list and the off-screen copy. Sample staggered
 * pixels across the labels and values without rereading a whole frame. */
static u32 row_stamp(u32 address,int stride,struct scroll_rect box)
{
    u32 stamp=1;
    for (int y=0;y<box.bottom-box.y;y+=4) {
        const volatile u32 *row=(const volatile u32 *)address+(box.y+y)*stride;
        for (int x=box.x+((y/4*7)&15);x<box.right;x+=16)
            stamp=(stamp^row[x])*16777619u;
    }
    return stamp;
}

static int save_rows(int top,int crop)
{
    struct scroll_rect bounds=view->bounds,spare=bounds;
    int span=bounds.bottom-bounds.y;
    int y=scroll_spare_y(list.height,crop,span);
    if (y<0 || bounds.x<0 || bounds.right>720 || bounds.right-bounds.x<16 ||
        bounds.y<0 || bounds.bottom>480 || top<0 || top>=list.rows.last ||
        !cache_surfaces()) return -1;
    int visible=lcd_y();
    if (visible>=0 && scroll_abs(visible-crop)>2) return -2;
    spare.y=y;
    spare.bottom=y+span;
    u32 before=row_stamp(view->source,720,bounds);
    copy_area(1,&bounds,&spare);
    if (before!=row_stamp(view->bitmap,LCD_WIDTH,spare)) return -3;
    saved_rows.aligned=before;
    saved_rows.source=view->source;
    saved_rows.bounds=bounds;
    saved_rows.spare=spare;
    saved_rows.height=list.height;
    saved_rows.top=top;
    saved_rows.slots=list.rows.slots;
    saved_rows.last=list.rows.last;
    saved_rows.menu=HALF(list.page+2);
    for (int i=0;i<=list.rows.slots;++i) saved_rows.raw[i]=list.rows.raw[top+i];
    return 1;
}

/* Recheck this gesture's row map and both surfaces before reading any
 * saved pixels. A new menu, reallocated buffer or change of settings
 * must use the normal widget path. Never retain a pointer across a miss. */
static int restore_rows(int top)
{
    u32 bitmap=saved_rows.bitmap;
    saved_rows.bitmap=0;
    if (!bitmap) return 0;
    if (now()-saved_rows.time>2000) return -1;
    struct scroll_rect box=view->bounds;
    if (bitmap!=view->bitmap || saved_rows.source!=view->source ||
        saved_rows.menu!=HALF(list.page+2) || saved_rows.height!=list.height ||
        saved_rows.top!=top || saved_rows.slots!=list.rows.slots || saved_rows.last!=list.rows.last ||
        box.x!=saved_rows.bounds.x || box.right!=saved_rows.bounds.right ||
        box.y!=saved_rows.bounds.y || box.bottom!=saved_rows.bounds.bottom ||
        !cache_surfaces()) return -2;
    for (int i=0;i<=list.rows.slots;++i)
        if (saved_rows.raw[i]!=list.rows.raw[top+i]) return -2;
    if (row_stamp(view->source,720,box)!=saved_rows.parked ||
        row_stamp(bitmap,LCD_WIDTH,saved_rows.spare)!=saved_rows.aligned) return -3;
    copy_area(0,&saved_rows.spare,&box);
    if (row_stamp(view->source,720,box)!=saved_rows.aligned) return -4;
    rest.offset=0;
    return 1;
}

#endif
