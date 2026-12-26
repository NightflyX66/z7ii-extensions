/* SPDX-License-Identifier: MIT */
#include "photo_grid.h"
#include "dcim_index.h"
#include "features.h"
#include "photo_grid_layout.h"
#include "menu_input.h"
#include "setup_switch.h"

typedef z72_u32 u32;

#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL Z72_SWITCH_CALL

static u32 grid_load(const u32 *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static void grid_store(u32 *p,u32 value) { __atomic_store_n(p,value,__ATOMIC_RELEASE); }
static u32 grid_tick(void) { return CALL(0x1062e59du,u32,void)(); }

static void redraw(void)
{
    CALL(0x1061db49u,void,const u32 *)((const u32 *)ROTATION_PAGE);
    CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
}

enum { GRID_THUMBNAILS, GRID_PREVIEW, GRID_VIEWS };
enum { GRID_INDEX=0x3b14, GRID_IMAGE=0x3b10, GRID_ROW=0x2d70 };
enum { GRID_TILES=Z72_PHOTO_GRID_TILES, GRID_RENDER_TABLE=0xb208f558u, GRID_STOCK_RENDER=0x109724a4u };
enum { GRID_DOUBLE_TAP_MS=450 };
enum { GRID_INPUT_READ=0xb181d309u };
enum { GRID_INPUT_EVENT=3, GRID_TOUCH_PACKET=0x50 };

static struct {
    u32 header[GRID_VIEWS][6], callbacks[5], maps[GRID_VIEWS];
    u32 thumbnails[116][8], preview[8][8], row[7], render[9];
    u32 ready,active,view,transition,returning,scene_open,grid_planes;
    u32 saved_index,saved_image,saved_display;
    struct z72_photo_grid_client *client;
    u32 block_touch_ok,pressed_image,pressed_tick,tapped_image,tapped_tick;
} grid;

int z72_photo_grid_owns(u32 header,const struct z72_photo_grid_client *client)
{
    return (!client || client==grid.client) &&
        (header==(u32)grid.header[GRID_THUMBNAILS] || header==(u32)grid.header[GRID_PREVIEW]);
}

static int grid_is_visible(u32 view)
{
    return grid.active && grid.scene_open && !grid.transition &&
           grid.view==view && WORD(ROTATION_PAGE+0x28)==(u32)grid.header[view] &&
           CALL(0x1063c2b3u,u32,void)()==ROTATION_PAGE;
}

static u32 grid_find_mark(const struct z72_photo_grid_client *client,u32 id,u32 count)
{
    for (u32 i=0;i<count;++i)
        if (dcim_media_key(grid_load(&client->marks[i].id))==dcim_media_key(id)) return i;
    return count;
}

static u32 grid_marked(const struct z72_photo_grid_client *client,u32 id)
{
    return client->marked ? client->marked(id) : 0;
}

static u32 grid_done(int confirmed,int full)
{
    return grid.client->done(confirmed,full);
}

static u32 grid_tile_image(u32 index)
{
    if (index>=GRID_TILES || index>=BYTE(0xb208f565u)) return 0;
    u32 tile=CALL(0x1070b7b1u,u32,u32)(index);
    return tile ? WORD(tile) : 0;
}

static void grid_draw_mark(u32 index)
{
    const struct z72_photo_grid_client *client=__atomic_load_n(&grid.client,__ATOMIC_ACQUIRE);
    if (!client || !grid.scene_open || grid.view!=GRID_THUMBNAILS || index>=GRID_TILES) return;
    u32 id=grid_tile_image(index), marked=0;
    if (dcim_card_id(id)) {
        u32 count=grid_load(&client->count), mark=grid_find_mark(client,id,count);
        marked=mark<count ? grid_load(&client->marks[mark].selected) : grid_marked(client,id);
    }
    CALL(0x105dd265u,void,u32,u32)(index,marked);
}

static void grid_set_planes(u32 enabled)
{
    /* The native transition compares two page headers. FTP reuses one slot,
     * so switch the image surface to the selector's geometry explicitly. */
    CALL(0x10637289u,void,u32,u32,u32,u32,u32)(7,1,enabled ? 2 : 0,0,!enabled);
    if (enabled)
        CALL(0x10637289u,void,u32,u32,u32,u32,u32)(4,1,2,0,1);
    u32 alternate=CALL(0x10631947u,u32,void)()==4;
    CALL(0x10637289u,void,u32,u32,u32,u32,u32)(4,2,0,0,enabled ? !alternate : alternate);
    grid.grid_planes=enabled;
}

static void grid_close_scene(u32 leaving)
{
    if (!grid.scene_open) return;
    grid.scene_open=0;
    grid.pressed_image=grid.tapped_image=0;
    if (WORD(GRID_RENDER_TABLE)==(u32)grid.render)
        WORD(GRID_RENDER_TABLE)=GRID_STOCK_RENDER;
    if (grid.view==GRID_PREVIEW)
        CALL(0x1061d141u,void,void)();
    if (leaving)
        /* Stock schedules this reset when the selector is removed from the menu stack. */
        CALL(0x1065602bu,void,void)();
    else if (grid.view==GRID_THUMBNAILS)
        CALL(0x10655e19u,u32,u32,u32,void *,void *,void *)(0x32,0,0,0,0);
}

void z72_photo_grid_leave(void)
{
    if (!grid.active) return;
    if (grid.scene_open && grid.view==GRID_THUMBNAILS &&
        (grid_load(&grid.client->count) || (grid.client->pending && grid.client->pending()))) {
        u32 id=grid_tile_image(CALL(0x1070f1b5u,u32,void)());
        if (dcim_card_id(id)) grid.client->resume_image=id;
    }
    grid_close_scene(1);
    z72_photo_grid_filter_end();
    if (grid.grid_planes) grid_set_planes(0);
    grid.active=0;
    __atomic_store_n(&grid.client,0,__ATOMIC_RELEASE);
    CALL(0x1063c7e1u,void,u32,u32)(GRID_INDEX,grid.saved_index);
    CALL(0x1063c7e1u,void,u32,u32)(GRID_IMAGE,grid.saved_image);
    CALL(0x106167e1u,void,u32)(grid.saved_display);
    CALL(0x1062deedu,u32,u32,u32)(5,0);
}

static void grid_destroy(const u32 *page)
{
    if ((u32)page==ROTATION_PAGE && !grid.transition) z72_photo_grid_leave();
}

static void grid_init(const u32 *page)
{
    if ((u32)page!=ROTATION_PAGE || !grid.active) return;
    grid.scene_open=1;
    if (grid.view==GRID_PREVIEW) {
        CALL(0x1070d81fu,void,const u32 *)(page);
        return;
    }
    /* Follow the native renderer's preview-return path for image focus. */
    u32 returning=grid.returning;
    unsigned char previous=BYTE(0xb181b5ccu);
    if (returning) BYTE(0xb181b5ccu)=1;
    CALL(0x1070d473u,void,const u32 *,u32)(page,0x5d);
    if (returning) BYTE(0xb181b5ccu)=previous;
    if (WORD(GRID_RENDER_TABLE)==GRID_STOCK_RENDER) {
        /* Let scrolling and delayed thumbnail draws paint the FTP marks. */
        __asm__ volatile("dmb sy" ::: "memory");
        WORD(GRID_RENDER_TABLE)=(u32)grid.render;
        for (u32 i=0;i<GRID_TILES;++i) grid_draw_mark(i);
    }
}

static int grid_show(u32 view,u32 returning)
{
    grid_close_scene(0);
    grid.transition=1;
    grid.view=view;
    grid.returning=returning;
    const u32 *previous=(const u32 *)WORD(ROTATION_PAGE+0x28);
    u32 result=z72_setup_menu_try_child(previous,grid.header[view],grid.callbacks);
    grid.transition=0;
    return result==0;
}

static u32 grid_back(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return grid_done(0,0);
}

static void grid_toggle_tile(u32 index)
{
    u32 id=grid_tile_image(index);
    if (!dcim_card_id(id)) return;
    u32 count=grid_load(&grid.client->count), mark=grid_find_mark(grid.client,id,count);
    if (mark<count) {
        grid_store(&grid.client->marks[mark].id,grid_load(&grid.client->marks[count-1].id));
        grid_store(&grid.client->marks[mark].selected,grid_load(&grid.client->marks[count-1].selected));
        grid_store(&grid.client->count,count-1);
    } else {
        u32 selected=!grid_marked(grid.client,id);
        if (count==grid.client->limit || (selected && !grid.client->selectable(id))) return;
        grid_store(&grid.client->marks[count].id,id);
        grid_store(&grid.client->marks[count].selected,selected);
        grid_store(&grid.client->count,count+1);
    }
    grid_draw_mark(index);
    redraw();
}

static u32 grid_toggle(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!grid_is_visible(GRID_THUMBNAILS)) return 1;
    grid_toggle_tile(CALL(0x1070f1b5u,u32,void)());
    return 0;
}

static void grid_touch(u32 touch)
{
    if (BYTE(touch+9)!=1) {
        grid.pressed_image=grid.tapped_image=0;
        return;
    }
    u32 index=CALL(0x1072db59u,u32,u32)(touch);
    u32 id=grid_tile_image(index);
    if (!dcim_card_id(id)) {
        grid.pressed_image=grid.tapped_image=0;
        return;
    }
    u32 now=grid_tick();
    if (BYTE(touch+8)==1) {
        grid.pressed_image=id;
        grid.pressed_tick=now;
        return;
    }
    u32 pressed=grid.pressed_image;
    grid.pressed_image=0;
    if (id!=pressed || now-grid.pressed_tick>GRID_DOUBLE_TAP_MS) {
        grid.tapped_image=0;
    } else if (id==grid.tapped_image && now-grid.tapped_tick<=GRID_DOUBLE_TAP_MS) {
        grid.tapped_image=0;
        grid_toggle_tile(index);
    } else {
        grid.tapped_image=id;
        grid.tapped_tick=now;
    }
}

static u32 route_input(u32 event,u32 message,u32 c,u32 d,z72_menu_input_fn stock)
{
    u32 packet[15];
    if (event!=GRID_INPUT_EVENT || !message || WORD(message) ||
        !grid_is_visible(GRID_THUMBNAILS) ||
        CALL(0x1053c3f3u,u32,u32,u32,u32 *)(0,0,packet)!=GRID_TOUCH_PACKET)
        return stock(event,message,c,d);

    /* The gallery's hit test and focus handler use the raw touch coordinates.
     * Setup applies its coordinate conversion only to ordinary menu widgets. */
    u32 touch=(u32)packet, state=grid.block_touch_ok;
    u32 read=BYTE(GRID_INPUT_READ);
    u32 bounds=CALL(0x1070c249u,u32,u32)(1);
    grid.block_touch_ok=CALL(0x103fae65u,u32,u32,u32)(bounds,touch+0x12);
    u32 result=stock(event,message,c,d);
    grid.block_touch_ok=state;
    if (BYTE(GRID_INPUT_READ)!=read && grid_is_visible(GRID_THUMBNAILS))
        grid_touch(touch);
    return result;
}

static u32 grid_confirm(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!grid_is_visible(GRID_THUMBNAILS)) return 1;
    if (grid.block_touch_ok) return 0;
    int accepted=grid.client->apply(grid.client->marks,grid_load(&grid.client->count));
    if (accepted<0) return 1;
    if (accepted) grid_store(&grid.client->count,0);
    return grid_done(1,!accepted);
}

static u32 grid_end_preview(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!grid_is_visible(GRID_PREVIEW)) return 1;
    return grid_show(GRID_THUMBNAILS,1) ? 0 : grid_done(0,0);
}

static u32 grid_check_zoom_button(u32 a,u32 b,u32 c,u32 d)
{
    if (CALL(0x1053c48bu,u32,u32,u32,u32,u32,u32)(0,8,0,0,1)) return 0;
    return grid_end_preview(a,b,c,d);
}

static u32 grid_zoom(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (!grid_is_visible(GRID_THUMBNAILS)) return 1;
    u32 id=CALL(0x1063c7d5u,u32,u32)(GRID_IMAGE);
    if (!dcim_card_id(id) || !grid.client->selectable(id)) return 1;
    int index=CALL(0x1070dbffu,int,u32)(id);
    if (index<0) return 1;
    u32 image=CALL(0x1070b7b1u,u32,int)(index);
    if (!image || (HALF(image+0xa)&0x100)) return 1;
    CALL(0x10618511u,void,u32)(!CALL(0x1053cb13u,u32,void)());
    if (grid_show(GRID_PREVIEW,0)) return 0;
    if (grid_show(GRID_THUMBNAILS,1)) return 1;
    return grid_done(0,0);
}

static u32 first_matching_image(u32 formats)
{
    struct dcim_folder folder={DCIM_SD,DCIM_FOLDER_START};
    while (dcim_previous_card_folder(&folder)) {
        u32 id=dcim_find_media(folder.card,folder.number,0,1,0,formats);
        if (id) return id;
    }
    return 0;
}

int z72_photo_grid_open(struct z72_photo_grid_client *client,u32 formats,int filtered)
{
    if (!formats || !grid.ready || grid.active ||
        CALL(0x1063c2b3u,u32,void)()!=ROTATION_PAGE ||
        !CALL(0x1063c7d5u,u32,u32)(0x2f01) ||
        CALL(0x1062e919u,u32,void)() || CALL(0x1071ac9bu,u32,void)()) return 0;

    u32 initial=client->resume_image;
    if (filtered) {
        if (!client->selectable(initial)) initial=first_matching_image(formats);
        if (!initial || !z72_photo_grid_filter_begin(formats)) return 0;
    }
    if (!CALL(0x1062dea5u,u32,u32,u32)(5,0)) {
        z72_photo_grid_filter_end();
        return 0;
    }
    grid.saved_index=CALL(0x1063c7d5u,u32,u32)(GRID_INDEX);
    grid.saved_image=CALL(0x1063c7d5u,u32,u32)(GRID_IMAGE);
    grid.saved_display=CALL(0x10616d5fu,u32,void)();
    __atomic_store_n(&grid.client,client,__ATOMIC_RELEASE);
    grid.thumbnails[0][0]=grid.preview[0][0]=client->title;
    grid.active=1;
    CALL(0x1063c7e1u,void,u32,u32)(GRID_INDEX,1);
    if (dcim_card_id(initial))
        CALL(0x1063c7e1u,void,u32,u32)(GRID_IMAGE,initial);
    else if (!dcim_card_id(grid.saved_image))
        CALL(0x1063c7e1u,void,u32,u32)(GRID_IMAGE,0);
    CALL(0x106167e1u,void,u32)(1);
    grid_set_planes(1);
    if (grid_show(GRID_THUMBNAILS,0)) return 1;
    z72_photo_grid_leave();
    return 0;
}

void z72_photo_grid_prepare(void)
{
    /* Use the standard playback multi-select renderer and the zoom widget.
     * The active client owns selection, confirmation and exit events. */
    static const u32 widgets[]={Z72_PHOTO_GRID_WIDGETS,Z72_PHOTO_PREVIEW_WIDGETS};
    static const u32 layouts[]={0x02252002u,0x00251040u};
    static const u32 thumbnail_events[][4]={
        {0x24f,0,0,1}, {0x250,0x1063aec7u,0x1063af65u,0x430}, {0x251,0x1063aeedu,0,0x430},
        {0x254,0x107249a7u,0,0x430}, {0x255,0x107249adu,0,0x430},
        {0x256,0x107249a1u,0,0x430}, {0x257,0x1072499bu,0,0x430},
        {0x258,0x107249b3u,0,0x430}, {0x259,0x107249b9u,0,0x430},
        {0x25a,0x107249bfu,0,0x430}, {0x25b,0x107249c5u,0,0x430},
        {0x25c,(u32)grid_toggle,0,0x430}, {0x26e,0x107249a1u,0x1063af55u,0x430},
        {0x26f,0x1072499bu,0x1063af55u,0x430}, {0x270,0x107249cbu,0x1063af55u,0x430},
        {0x271,0x107249cfu,0x1063af55u,0x430},
        {0x27d,(u32)grid_confirm,0,0x430}, {0x27e,(u32)grid_zoom,0,0x430},
        {0x27f,(u32)grid_toggle,0,0x430},
        {0x2cf,(u32)grid_back,0,0x430}, {0x31a,0,0,0x430}
    };
    static const u32 preview_events[][4]={
        {0x24f,0,0,1}, {0x250,0x1063aec7u,0x1063af65u,0x430}, {0x251,0x1063aeedu,0,0x430},
        {0x2ce,0x1061cc97u,0,0x430}, {0x2cf,(u32)grid_end_preview,0,0x430},
        {0x2d1,(u32)grid_end_preview,0x1061cc99u,0x430},
        {0x24a,(u32)grid_check_zoom_button,0,0x430},
        {0x13b,(u32)grid_end_preview,0,0x430}, {0x31a,0,0,0x430}
    };
    if (grid.ready) return;
    const u32 *native_render=(const u32 *)GRID_STOCK_RENDER;
    if (native_render[4]!=0x1070f0d3u || native_render[8]!=0) return;
    for (u32 i=0;i<9;++i) grid.render[i]=native_render[i];
    grid.render[4]=(u32)grid_draw_mark;

    grid.row[1]=grid.row[2]=grid.row[5]=0xffffu;
    grid.row[4]=0x400;
    grid.row[6]=GRID_ROW;
    grid.maps[GRID_THUMBNAILS]=(u32)thumbnail_events;
    grid.maps[GRID_PREVIEW]=(u32)preview_events;
    for (u32 menu=0;menu<GRID_VIEWS;++menu) {
        const u32 (*component)[8]=(const u32 (*)[8])widgets[menu];
        u32 records=menu==GRID_THUMBNAILS ?
            sizeof(grid.thumbnails)/sizeof(grid.thumbnails[0]) :
            sizeof(grid.preview)/sizeof(grid.preview[0]);
        if (component[0][1]!=1 || component[records-1][6]!=1 || component[records-1][7]!=1) return;
        u32 (*titles)[8]=menu==GRID_THUMBNAILS ? grid.thumbnails : grid.preview;
        for (u32 row=0;row<records;++row)
            for (u32 col=0;col<8;++col) titles[row][col]=component[row][col];
        if (menu==GRID_THUMBNAILS) {
            titles[1][0]=0x333;
            /* Use the photo selector's mark glyph for the six selected states. */
            for (u32 i=0;i<GRID_TILES;++i) titles[23+i][0]=0x7c4;
        }
        u32 *header=grid.header[menu];
        header[0]=layouts[menu];
        header[1]=0x1187c340u;
        header[2]=(u32)titles;
        header[3]=(u32)grid.row;
        header[4]=(u32)&grid.maps[menu];
        header[5]=0x10001u;
    }
    grid.callbacks[0]=(u32)grid_init;
    grid.callbacks[1]=(u32)grid_destroy;
    grid.callbacks[2]=0x1063b1e5u;
    grid.ready=1;
}

static int grid_input_active(void) { return grid_is_visible(GRID_THUMBNAILS); }

const struct z72_menu_input_client z72_photo_grid_input={.active=grid_input_active,.route=route_input};
