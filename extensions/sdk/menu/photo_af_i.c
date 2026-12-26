/* SPDX-License-Identifier: MIT */
/* C 1.70 photo AF picker. Both entry points consume a snapshot of the
 * currently available registered areas; the camera filters its own rows. */
#include "photo_af.h"
#include "photo_af_i.h"
#include "photo_af_picker.h"
#include "photo_af_subject_icons.h"
#include "setup_switch.h"
#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL Z72_SWITCH_CALL
#include "wide_af_i_native.h"

#define AF_I_BYTE(address) (*(volatile unsigned char *)(address))

enum {
    AF_I_APP_STATE=0xb1821964u, AF_I_SETTING=0xb1824270u,
    AF_I_VALUES=0xb20327b4u, AF_I_CURSOR=0xb1824564u, AF_I_NAV=0xb203250cu,
    AF_I_AF_S_SCENE=0x47, AF_I_AF_C_SCENE=0x48,
    AF_I_STOCK=9, AF_I_STOCK_SLOTS=16,
    AF_I_CHOICES=Z72_AF_CHOICES,
    AF_I_PITCH=120, AF_I_ROW=112, AF_I_HEIGHT=60,
    AF_I_LEFT=0xe6, AF_I_RIGHT=0xe4, AF_I_OFF=0xd1,
    AF_I_FOCUS=0x248, AF_I_OTHER=0x202, AF_I_FRAME=0x2f7, AF_I_BACKGROUND=0x2f4,
    AF_I_OK=0x1b, AF_I_TOUCH=0x50, AF_I_LAYOUT=0x1c,
    AF_I_MAIN_EVENTS=31, AF_I_SETTINGS_EVENTS=36
};

_Static_assert(AF_TILES<=12,"C 1.70 has twelve contiguous status pairs");

static const struct {
    z72_u32 page,header,entries;
} af_i_stock[]={
    {0xb2bc6ce0u,0x1147,0x116c7948u},
    {0xb2bc6cecu,0x1148,0x116c7a48u},
    {0xb2bc72f8u,0x1147,0x116c79c8u},
    {0xb2bc7304u,0x1148,0x116c7ac8u}
};

struct af_i_page {
    z72_u32 header[3],entries[AF_TILES+2][2];
    z72_u32 title[2][5],title_spec[2][9],title_rects[2][2][2],title_rows[2][5];
    z72_u32 tiles[AF_TILES][5],tile_specs[AF_TILES][9];
    z72_u32 icons[AF_TILES][5],rects[AF_TILES][4][2],outlines[AF_TILES][6];
};

static struct af_i_page af_i_pages[sizeof(af_i_stock)/sizeof(af_i_stock[0])];
static z72_u32 af_i_dispatch[3][2],af_i_root_keys[AF_I_MAIN_EVENTS][2];
static z72_u32 af_i_setting_keys[AF_I_SETTINGS_EVENTS][2];
#define AF_I_CODE_BYTES (WIDE_I_CODE_END-WIDE_I_CODE_START)
static _Alignas(64) unsigned char af_i_code[AF_I_CODE_BYTES+sizeof(wide_i_branches)];

static z72_u32 af_i_local(z72_u32 address)
{
    return (z72_u32)af_i_code+address-WIDE_I_CODE_START;
}

static void af_i_copy(void *destination,const void *source,z72_u32 bytes)
{
    ((void (*)(void *,const void *,z72_u32))0x10360facu)(destination,source,bytes);
}

static struct af_picker picker;
static z72_u32 subject_keys[AF_OFF];
static z72_u32 page_scene;
static void af_i_build(z72_u32 variant);

static z72_u32 af_i_is_open(void)
{
    if (WORD(0xb25519b8u) ||
        (HALF(AF_I_APP_STATE)!=0x1601u && HALF(AF_I_APP_STATE)!=0x1701u) ||
        (unsigned short)HALF(AF_I_VALUES+2)!=AF_TILES) return 0;
    z72_u32 page=WORD(AF_I_SETTING+0x70);
    for (z72_u32 i=0;i<sizeof(af_i_stock)/sizeof(af_i_stock[0]);++i)
        if (page==(z72_u32)af_i_pages[i].header) return 1;
    return 0;
}

static int af_i_open_picker(z72_u32 scene)
{
    if (!af_picker_open(&picker)) return 0;
    for (z72_u32 i=0;i<AF_OFF;++i) subject_keys[i]=af_detection_badge(af_subjects[i]);
    page_scene=scene;
    for (z72_u32 i=AF_I_STOCK;i<AF_TILES;++i) {
        WORD(AF_I_VALUES+i*8+4)=0;
        WORD(AF_I_VALUES+i*8+8)=i;
        WORD(AF_I_VALUES+0x194+i*8)=0;
        WORD(AF_I_VALUES+0x198+i*8)=0;
    }
    HALF(AF_I_VALUES+2)=AF_TILES;
    WORD(AF_I_CURSOR+0x1c)=WORD(AF_I_CURSOR+0xc);
    WORD(AF_I_NAV)=AF_TILES;
    return 1;
}

static z72_u32 af_i_first(z72_u32 row)
{
    return (row ? picker.subject : picker.area)&~(AF_COLUMNS-1u);
}

static z72_u32 af_i_icon(z72_u32 row,z72_u32 column)
{
    z72_u32 count=row ? picker.subject_count : picker.area_count;
    if (!column || column==AF_STRIDE-1)
        return count>1 ? (column ? AF_I_RIGHT : AF_I_LEFT) : 0;
    z72_u32 index=af_i_first(row)+column-1;
    if (index>=count) return 0;
    if (row) {
        z72_u32 i=picker.subjects[index];
        if (i==AF_OFF) return picker.areas[picker.area]==Z72_AF_TRACK ? 0xd7 : AF_I_OFF;
        return subject_keys[i];
    }
    z72_u32 id=picker.areas[index];
    /* Use the i-menu masks, except for the registered dynamic S/M pair. */
    static const unsigned short stock[]={0,0x107a,0x10b3,0,0x10b9,0x10b7,0,0,0x10b1};
    if (id<=Z72_AF_AUTO && stock[id]) return stock[id];
    return z72_photo_af_icon(id);
}

static z72_u32 af_i_title(z72_u32 row)
{
    z72_u32 id=picker.areas[picker.area];
    if (!row) return z72_photo_af_name(id);
    z72_u32 subject=af_subjects[picker.subjects[picker.subject]];
    return id==Z72_AF_TRACK ? 0xd7u : af_detection_label(subject);
}

/* One synchronous RGBA tile, using the same native texture command as the
 * photo picker. No new slots in the shared live-view icon atlas. */
static void af_i_subject_draw(z72_u32 widget,z72_u32 subject,int white)
{
    static _Alignas(64) z72_u32 pixels[32*32];
    const z72_u32 *mask=af_i_subject_masks[subject-1];
    for (z72_u32 i=0;i<32*32;++i) {
        z72_u32 alpha=(mask[i/16]>>(2*(i%16)))&3u;
        pixels[i]=(white ? 0xffffffu : 0u)|(alpha*85u<<24);
    }
    CALL(0x1034f9edu,void,const void *,z72_u32)(pixels,sizeof(pixels));
    z72_u32 a=WORD(widget+0x10),b=WORD(widget+0x14);
    z72_u32 x=((a&65535u)+(b&65535u)-32)/2,y=((a>>16)+(b>>16)-32)/2;
    z72_u32 image[23]={0};
    image[1]=1;
    image[2]=(z72_u32)pixels;
    image[5]=32u|(32u<<16);
    image[6]=x|(y<<16);
    image[7]=image[6]+image[5];
    image[16]=360;
    image[19]=image[20]=32;
    CALL(0x10739985u,void,void)();
    CALL(0x105aa2dbu,void,const z72_u32 *)(image);
    CALL(0x105a8b47u,void,void)();
    CALL(0x10739989u,void,void)();
}

/* 105c0c3a -> 10610f18 -> 1060e240 repaints layout 1c from the single
 * native cursor just before submission. It rewrites +30/+38/+40 but leaves
 * the type-15 selection fill at +b0 intact. Restore the two colors at draw
 * time, only on this page's own tiles. */
static z72_u32 af_i_tile_draw(z72_u32 widget,z72_u32 canvas)
{
    z72_u32 color=WORD(widget+0xb0);
    WORD(widget+0x30)=color!=AF_I_BACKGROUND;
    WORD(widget+0x38)=color==AF_I_BACKGROUND;
    WORD(widget+0x40)=color;
    z72_u32 icon=WORD(widget+8);
    if (icon!=0xd7 && WORD(widget+0x28) && WORD(widget+0x44) && !WORD(widget+0xc)) {
        for (z72_u32 i=0;i<AF_OFF;++i) {
            if (icon!=subject_keys[i]) continue;
            /* Type 6 paints just the native background, without the AF frame. */
            WORD(widget+0xc)=6;
            z72_u32 result=CALL(0x10710a4du,z72_u32,z72_u32,z72_u32)(widget,canvas);
            WORD(widget+0xc)=0;
            af_i_subject_draw(widget,af_subjects[i],color==AF_I_BACKGROUND);
            return result;
        }
    }
    return CALL(0x10710a4du,z72_u32,z72_u32,z72_u32)(widget,canvas);
}

static void af_i_paint(struct af_i_page *view)
{
    z72_u32 scene=CALL(0x1060d027u,z72_u32,void)();
    for (z72_u32 row=0;row<2;++row) {
        z72_u32 title=CALL(0x10635cefu,z72_u32,z72_u32,z72_u32)(view->title_spec[row][0],scene);
        if (title) CALL(0x106361cdu,void,z72_u32,z72_u32)(title,view->title_rows[row][2]);
    }
    for (z72_u32 i=0;i<AF_TILES;++i) {
        z72_u32 row=i/AF_STRIDE,column=i%AF_STRIDE;
        z72_u32 widget=CALL(0x10635cefu,z72_u32,z72_u32,z72_u32)(view->tile_specs[i][0],scene);
        z72_u32 frame=CALL(0x10635cefu,z72_u32,z72_u32,z72_u32)(view->outlines[i][0],scene);
        if (!widget || !frame) continue;
        z72_u32 icon=af_i_icon(row,column);
        view->icons[i][2]=icon ? icon : AF_I_OFF;
        z72_u32 index=af_i_first(row)+column-1;
        int choice=icon && column && column<AF_STRIDE-1;
        int cursor=choice && index==(row ? picker.subject : picker.area);
        int saved=choice && (row ? picker.subjects[index]==picker.original_subject : index==picker.original_area);
        z72_u32 color=cursor ? (row==picker.row ? AF_I_FOCUS : AF_I_OTHER) : AF_I_BACKGROUND;
        if (icon) CALL(0x106361cdu,void,z72_u32,z72_u32)(widget,icon);
        CALL(0x106361b7u,void,z72_u32,z72_u32)(widget,!!icon);
        WORD(widget+0xb0)=color;
        if (HALF(widget+4)==15 && WORD(widget+0x4c)==0x10710a4du)
            WORD(widget+0x4c)=(z72_u32)af_i_tile_draw;
        CALL(0x1063618bu,void,z72_u32,z72_u32)(widget,1);
        CALL(0x106362afu,void,z72_u32,z72_u32)(frame,saved && !cursor ? AF_I_FOCUS : AF_I_FRAME);
    }
}

static void af_i_refresh(void)
{
    for (z72_u32 display=0;display<2;++display) {
        CALL(0x1060d03fu,void,z72_u32)(display);
        struct af_i_page *view=(struct af_i_page *)WORD(AF_I_SETTING+0x6c);
        if (!view || view!=(struct af_i_page *)WORD(AF_I_SETTING+0x70)) continue;
        for (z72_u32 row=0;row<2;++row) view->title_rows[row][2]=af_i_title(row);
        CALL(0x106101c1u,void,z72_u32,z72_u32,z72_u32,z72_u32)(0,1,AF_TILES+1,1);
        CALL(0x1060dcbfu,void,void)();
        af_i_paint(view);
    }
    CALL(0x1060d03fu,void,z72_u32)(0);
}

static z72_u32 af_i_render(void)
{
    /* Layout 0x1c uses the full body count and a separate footer. Layout
     * 0x10 fixes the body at 14 tiles and uses entry 15 for the footer. The
     * native display switch clears +6c when the secondary page is absent. */
    CALL(0x106230f7u,void,z72_u32)(0);
    CALL(0x106230fdu,void,z72_u32)(0);
    WORD(AF_I_SETTING+0x2c)=AF_TILES;
    for (z72_u32 display=0;display<2;++display) {
        CALL(0x1060d03fu,void,z72_u32)(display);
        z72_u32 page=WORD(AF_I_SETTING+0x6c);
        if (!page) continue;
        const z72_u32 (*entries)[2]=(const z72_u32 (*)[2])WORD(page+4);
        WORD(AF_I_SETTING+0x24)=CALL(0x10604783u,z72_u32,void)();
        WORD(AF_I_SETTING+0x28)=CALL(0x10604963u,z72_u32,void)();
        CALL(0x106119fbu,void,z72_u32,z72_u32)(entries[AF_TILES+1][0],entries[AF_TILES+1][1]);
        CALL(0x106119fbu,void,z72_u32,z72_u32)(entries[0][0],entries[0][1]);
        CALL(0x1061006bu,void,z72_u32,z72_u32)(WORD(entries[0][0]),0);
        CALL(0x10612d09u,void,void)();
        CALL(0x106127cdu,void,void)();
        CALL(0x10612b8bu,void,void)();
    }
    af_i_refresh();
    return 1;
}

static z72_u32 af_i_draw(z72_u32 scene,z72_u32 lcd,z72_u32 evf,z72_u32 pool,z72_u32 parent)
{
    z72_u32 count=HALF(AF_I_VALUES+2);
    if (!lcd || !evf || !pool || WORD(0xb25519b8u) ||
        (scene!=AF_I_AF_S_SCENE && scene!=AF_I_AF_C_SCENE) || AF_I_BYTE(AF_I_VALUES)!=scene-0x24 ||
        (count!=AF_I_STOCK && (page_scene!=scene || count!=AF_TILES)) ||
        CALL(0x104e6403u,z72_u32,void)()>=0xf)
        return CALL(0x10613a3du,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32)(
            scene,lcd,evf,pool,parent);

    /* Stock 10613a3c scene initialization for the photo AF view. Substitute
     * the private descriptor before its first render, inside native open. */
    z72_u32 display=CALL(0x10631947u,z72_u32,void)();
    z72_u32 first=display==1 || (display==4 && CALL(0x10632495u,z72_u32,void)());
    z72_u32 variant=(first ? 0u : 2u)+scene-AF_I_AF_S_SCENE;
    if (count==AF_I_STOCK && !af_i_open_picker(scene))
        return CALL(0x10613a3du,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32)(
            scene,lcd,evf,pool,parent);
    struct af_i_page *view=&af_i_pages[variant];
    af_i_build(variant);
    z72_u32 page=(z72_u32)view->header;
    CALL(0x1060cfa5u,void,void)();
    AF_I_BYTE(AF_I_SETTING)=scene;
    WORD(AF_I_SETTING+0x30)=parent;
    WORD(AF_I_SETTING+0x6c)=page;
    WORD(AF_I_SETTING+0x70)=page;
    WORD(AF_I_SETTING+0x74)=0;
    WORD(AF_I_SETTING+0x78)=lcd;
    WORD(AF_I_SETTING+0x7c)=evf;
    WORD(AF_I_SETTING+0x80)=pool;
    return af_i_render();
}

static z72_u32 af_i_photo_af_tile(z72_u32 row)
{
    return !WORD(0xb25519b8u) && row<12 && AF_I_BYTE(AF_I_VALUES)==1 &&
        CALL(0x10602087u,z72_u32,z72_u32)(row)==0x15 &&
        CALL(0x106020edu,z72_u32,void)()==0x23;
}

#include "photo_af_i_wheel.h"

static z72_u32 af_i_root_ok(void)
{
    z72_u32 row=CALL(0x10601e77u,z72_u32,void)(),status[2];
    if (!af_i_photo_af_tile(row)) return CALL(0x105c2193u,z72_u32,void)();
    CALL(0x1060262bu,void,z72_u32 *,z72_u32)(status,row);
    if (status[1]) return CALL(0x105c2193u,z72_u32,void)();

    CALL(0x10613c73u,void,void)();
    CALL(0x10606f1du,void,z72_u32)(0x23);
    CALL(af_i_local(0x105c1215u),void,z72_u32)(0x16);
    return 0;
}

static z72_u32 af_i_confirm(void)
{
    if (af_i_is_open() && (z72_photo_af_movie() || CALL(0x1060e05fu,z72_u32,void)() ||
        !af_picker_apply(&picker))) return 0;
    return CALL(0x105c2055u,z72_u32,void)();
}

/* 105c16de submits the frame before the input controller returns. Update
 * the private cursors here. The native setter 1060263a would apply AF early. */
static z72_u32 af_i_changed(void)
{
    af_i_refresh();
    return 1;
}

static z72_u32 af_i_direction(z72_u32 direction,z72_u32 native,int stick)
{
    if (!af_i_is_open() ||
        (stick && CALL(0x1063c7d5u,z72_u32,z72_u32)(0x1151)==3))
        return CALL(native,z72_u32,void)();
    direction=z72_photo_i_setting_direction(direction);
    if (direction>=2) af_picker_step(&picker,picker.row && picker.subject_count>1,direction==2);
    else picker.row^=1;
    return af_i_changed();
}

static z72_u32 af_i_dial(z72_u32 key)
{
    if (!af_i_is_open()) return CALL(WORD(0x116d1f4cu+(key-0x41)*8),z72_u32,void)();
    if (CALL(0x1063c7d5u,z72_u32,z72_u32)(0x116b)==2) return 0;
    z72_u32 row=key>=0x43;
    if (row && picker.subject_count==1) return 0;
    z72_u32 steps=CALL(0x10542629u,z72_u32,void)();
    if (!steps) steps=1;
    while (steps--) af_picker_step(&picker,row,key==0x42 || key==0x43);
    return af_i_changed();
}

static z72_u32 af_i_up_dial(void) { return af_i_dial(0x41); }
static z72_u32 af_i_down_dial(void) { return af_i_dial(0x42); }
static z72_u32 af_i_sub_next(void) { return af_i_dial(0x43); }
static z72_u32 af_i_sub_prev(void) { return af_i_dial(0x44); }

static z72_u32 af_i_up(void) { return af_i_direction(0,0x105c20f5u,0); }
static z72_u32 af_i_down(void) { return af_i_direction(1,0x105c2115u,0); }
static z72_u32 af_i_right(void) { return af_i_direction(2,0x105c20d7u,0); }
static z72_u32 af_i_left(void) { return af_i_direction(3,0x105c202fu,0); }
static z72_u32 af_i_stick_up(void) { return af_i_direction(0,0x105c24a9u,1); }
static z72_u32 af_i_stick_down(void) { return af_i_direction(1,0x105c24c5u,1); }
static z72_u32 af_i_stick_right(void) { return af_i_direction(2,0x105c24fdu,1); }
static z72_u32 af_i_stick_left(void) { return af_i_direction(3,0x105c24e1u,1); }

static z72_u32 af_i_settings_touch(void)
{
    z72_u32 page=WORD(AF_I_SETTING+0x6c);
    if (page && af_i_is_open()) {
        z72_u32 touch,widget;
        CALL(0x10623521u,void,z72_u32 *,z72_u32 *)(&touch,&widget);
        if (widget && AF_I_BYTE(touch+9)==1 && !CALL(0x10623147u,z72_u32,void)()) {
            const z72_u32 (*entries)[2]=(const z72_u32 (*)[2])WORD(page+4);
            for (z72_u32 i=0;i<AF_TILES;++i) {
                if (WORD(WORD(entries[i+1][0]+4))!=WORD(widget)) continue;
                z72_u32 row=i/AF_STRIDE,column=i%AF_STRIDE;
                if (!af_i_icon(row,column) || (row && picker.subject_count==1)) return 0;
                if (AF_I_BYTE(touch+8)) {
                    WORD(AF_I_APP_STATE+0x30)=widget;
                    return 1;
                }
                z72_u32 pressed=WORD(AF_I_APP_STATE+0x30);
                WORD(AF_I_APP_STATE+0x30)=0;
                if (pressed!=widget || !CALL(0x106375b7u,z72_u32,z72_u32,z72_u32)(widget,touch+0x12)) return 0;
                if (!column || column==AF_STRIDE-1) af_picker_step(&picker,row,column!=0);
                else {
                    z72_u32 index=af_i_first(row)+column-1;
                    if (row==picker.row && index==(row ? picker.subject : picker.area)) return af_i_confirm();
                    af_picker_choose(&picker,row,index);
                }
                return af_i_changed();
            }
        }
    }
    return CALL(af_i_local(0x105c254du),z72_u32,void)();
}

static z72_u32 af_i_input(z72_u32 key)
{
    z72_u32 controller=(z72_u32)Z72_I_NATIVE_INPUT;
    z72_u32 was_open=af_i_is_open();
    if (was_open || ((key==AF_I_OK || key==AF_I_TOUCH) && !AF_I_BYTE(AF_I_APP_STATE) &&
        af_i_photo_af_tile(CALL(0x10601e77u,z72_u32,void)()) && z72_photo_af_available_targets(0)))
        controller=af_i_local((z72_u32)Z72_I_NATIVE_INPUT);
    if (key>=AF_I_WHEEL_FIRST_KEY && key<=AF_I_WHEEL_LAST_KEY &&
        (af_i_wheel_active() || af_i_wheel_available()))
        controller=af_i_local((z72_u32)Z72_I_NATIVE_INPUT);
    return CALL(controller,z72_u32,z72_u32)(key);
}

static z72_u32 af_i_event(z72_u32 event)
{
    if (event!=2 || !af_i_is_open()) {
        z72_u32 result=Z72_I_NATIVE_EVENT(event);
        if (af_i_is_open()) af_i_refresh();
        return result;
    }
    /* Match the native event 2 admission before using its private rebuild. */
    if (z72_i_rebuild_allowed())
        CALL(af_i_local(0x105c1d87u),void,void)();
    return 0;
}

static void af_i_build(z72_u32 variant)
{
    const z72_u32 (*entries)[2]=(const z72_u32 (*)[2])af_i_stock[variant].entries;
    struct af_i_page *out=&af_i_pages[variant];
    out->header[0]=(af_i_stock[variant].header&255u)|(AF_I_LAYOUT<<8);
    out->header[1]=(z72_u32)out->entries;
    out->header[2]=AF_TILES+2;
    out->entries[0][0]=(z72_u32)out->title;
    out->entries[0][1]=2;
    af_i_copy(out->entries[AF_TILES+1],entries[AF_I_STOCK_SLOTS-1],sizeof(out->entries[0]));
    for (z72_u32 row=0;row<2;++row) {
        z72_u32 *spec=out->title_spec[row];
        af_i_copy(spec,(const void *)WORD(entries[0][0]),sizeof(out->title_spec[row]));
        out->title[row][0]=(z72_u32)spec;
        out->title_rows[row][1]=1;
        out->title_rows[row][2]=af_i_title(row);
        spec[1]=(z72_u32)out->title_rows[row];
        spec[2]=1;
        for (z72_u32 display=0;display<2;++display) {
            const z72_u32 *rect=(const z72_u32 *)spec[3+display*2];
            for (z72_u32 corner=0;corner<2;++corner)
                out->title_rects[row][display][corner]=rect[corner]+((row*AF_I_ROW-32u)<<16);
            spec[3+display*2]=spec[4+display*2]=(z72_u32)out->title_rects[row][display];
        }
    }

    const z72_u32 *first_tile=(const z72_u32 *)entries[1][0];
    const z72_u32 *first_spec=(const z72_u32 *)first_tile[1];
    for (z72_u32 i=0;i<AF_TILES;++i) {
        z72_u32 column=i%AF_STRIDE,row=i/AF_STRIDE;
        z72_u32 icon=af_i_icon(row,column);
        out->icons[i][0]=i;
        out->icons[i][2]=icon ? icon : AF_I_OFF;
        af_i_copy(out->tiles[i],first_tile,sizeof(out->tiles[i]));
        af_i_copy(out->tile_specs[i],first_spec,sizeof(out->tile_specs[i]));
        af_i_copy(out->outlines[i],(const void *)first_tile[4],sizeof(out->outlines[i]));
        out->tiles[i][1]=(z72_u32)out->tile_specs[i];
        out->tiles[i][4]=(z72_u32)out->outlines[i];
        out->tile_specs[i][1]=(z72_u32)out->icons;
        out->tile_specs[i][2]=AF_TILES;
        /* Two half-width arrows plus four choices span the stock five columns.
         * 10611c10 expands each outline three pixels outside its touch box. */
        for (z72_u32 rect=0;rect<4;++rect) {
            const z72_u32 *frame=(const z72_u32 *)first_spec[4+(rect&2u)];
            z72_u32 x=(frame[0]&0xffffu)+(column ? (2*column-1)*AF_I_PITCH/2 : 0);
            z72_u32 width=(!column || column==AF_STRIDE-1) ? AF_I_PITCH/2 : AF_I_PITCH;
            z72_u32 y=(frame[0]>>16)-38+row*AF_I_ROW;
            z72_u32 inset=(rect&1u) ? 0 : 12;
            out->rects[i][rect][0]=x|((y+inset)<<16);
            out->rects[i][rect][1]=(x+width-6)|((y+AF_I_HEIGHT-inset)<<16);
            out->tile_specs[i][3+rect]=(z72_u32)out->rects[i][rect];
        }
        out->entries[i+1][0]=(z72_u32)out->tiles[i];
        out->entries[i+1][1]=1;
    }
}

static z72_u32 af_i_ready(void)
{
    if (WORD(0x116d2110u)!=0x116d1e08u || WORD(0x116d2114u)!=AF_I_MAIN_EVENTS ||
        WORD(0x116d2118u)!=0x116d1f00u || WORD(0x116d211cu)!=AF_I_SETTINGS_EVENTS ||
        WORD(0x116d2120u)!=0x116d2020u || WORD(0x116d2124u)!=AF_I_WHEEL_EVENTS ||
        WORD(0x116d13b8u)!=0x105c44b7u || WORD(0x116d1e4cu)!=0x105c2193u || WORD(0x116d1f8cu)!=0x105c2055u) return 0;
    z72_u32 hash=2166136261u;
    for (z72_u32 a=WIDE_I_CODE_START;a<WIDE_I_CODE_END;++a)
        hash=(hash^AF_I_BYTE(a))*16777619u;
    if (hash!=WIDE_I_CODE_HASH) return 0;
    for (z72_u32 i=0;i<sizeof(af_i_stock)/sizeof(af_i_stock[0]);++i) {
        z72_u32 page=af_i_stock[i].page;
        if (WORD(page)!=af_i_stock[i].header || WORD(page+4)!=af_i_stock[i].entries ||
            WORD(page+8)!=AF_I_STOCK_SLOTS) return 0;
    }
    return 1;
}

int z72_photo_af_i_prepare(void)
{
    if (!af_i_ready()) return 0;
    static z72_u32 wheel_keys[AF_I_WHEEL_EVENTS][2];
    static z72_u32 (*const dial[4])(void)={
        af_i_wheel_41,af_i_wheel_42,af_i_wheel_43,af_i_wheel_44
    };
    af_i_copy(af_i_dispatch,(const void *)0x116d2110u,sizeof(af_i_dispatch));
    af_i_copy(af_i_root_keys,(const void *)af_i_dispatch[0][0],sizeof(af_i_root_keys));
    af_i_copy(af_i_setting_keys,(const void *)af_i_dispatch[1][0],sizeof(af_i_setting_keys));
    af_i_copy(wheel_keys,(const void *)af_i_dispatch[2][0],sizeof(wheel_keys));
    for (z72_u32 i=0;i<4;++i) {
        af_i_root_keys[10+i][1]=(z72_u32)dial[i];
        wheel_keys[10+i][1]=(z72_u32)dial[i];
    }
    af_i_dispatch[2][0]=(z72_u32)wheel_keys;
    af_i_root_keys[8][1]=(z72_u32)af_i_root_ok;
    af_i_setting_keys[1][1]=(z72_u32)af_i_right;
    af_i_setting_keys[2][1]=(z72_u32)af_i_left;
    af_i_setting_keys[3][1]=(z72_u32)af_i_up;
    af_i_setting_keys[4][1]=(z72_u32)af_i_down;
    af_i_setting_keys[5][1]=(z72_u32)af_i_right;
    af_i_setting_keys[6][1]=(z72_u32)af_i_left;
    af_i_setting_keys[7][1]=(z72_u32)af_i_right;
    af_i_setting_keys[8][1]=(z72_u32)af_i_left;
    af_i_setting_keys[9][1]=(z72_u32)af_i_up_dial;
    af_i_setting_keys[10][1]=(z72_u32)af_i_down_dial;
    af_i_setting_keys[11][1]=(z72_u32)af_i_sub_next;
    af_i_setting_keys[12][1]=(z72_u32)af_i_sub_prev;
    af_i_setting_keys[13][1]=(z72_u32)af_i_stick_up;
    af_i_setting_keys[14][1]=(z72_u32)af_i_stick_down;
    af_i_setting_keys[15][1]=(z72_u32)af_i_stick_right;
    af_i_setting_keys[16][1]=(z72_u32)af_i_stick_left;
    af_i_setting_keys[17][1]=(z72_u32)af_i_confirm;
    af_i_setting_keys[25][1]=(z72_u32)af_i_settings_touch;
    af_i_dispatch[0][0]=(z72_u32)af_i_root_keys;
    af_i_dispatch[1][0]=(z72_u32)af_i_setting_keys;
    for (z72_u32 state=0;state<2;++state)
        for (z72_u32 i=0;i<af_i_dispatch[state][1];++i) {
            z72_u32 (*keys)[2]=(z72_u32 (*)[2])af_i_dispatch[state][0];
            if (keys[i][1]==0x105c254du) keys[i][1]=af_i_local(keys[i][1]);
        }
    af_i_copy(af_i_code,(const void *)WIDE_I_CODE_START,AF_I_CODE_BYTES);
    WORD(af_i_local(0x105c19d4u))=(z72_u32)af_i_dispatch;
    WORD(af_i_local(0x105c2668u))=(z72_u32)af_i_dispatch;
    for (z72_u32 i=0;i<sizeof(wide_i_branches)/sizeof(wide_i_branches[0]);++i) {
        z72_u32 site=af_i_local(wide_i_branches[i][0]);
        z72_u32 stub=(z72_u32)af_i_code+AF_I_CODE_BYTES+i*8;
        z72_u32 target=wide_i_branches[i][1];
        WORD(stub)=0xf000f8dfu;
        WORD(stub+4)=target==0x10613a3du ? (z72_u32)af_i_draw : target;
        z72_u32 delta=stub-site-4;
        z72_u32 j1=1u^(delta>>23&1u),j2=1u^(delta>>22&1u);
        z72_u32 link=HALF(site+2)&0x4000u;
        HALF(site)=(unsigned short)(0xf000u|(delta>>12&0x3ffu));
        HALF(site+2)=(unsigned short)(0x9000u|link|(j1<<13)|(j2<<11)|(delta>>1&0x7ffu));
    }
    for (z72_u32 p=(z72_u32)af_i_code;p<(z72_u32)af_i_code+sizeof(af_i_code);p+=32)
        __asm__ volatile("mcr p15,0,%0,c7,c11,1" :: "r"(p) : "memory");
    z72_u32 zero=0;
    __asm__ volatile("dsb sy\n mcr p15,0,%0,c7,c1,0\n dsb sy\n isb sy" :: "r"(zero) : "memory");
    return 1;
}


const struct z72_i_menu_client z72_photo_af_i={af_i_input,af_i_event};
