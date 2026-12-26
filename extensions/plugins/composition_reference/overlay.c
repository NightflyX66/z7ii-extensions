/* SPDX-License-Identifier: MIT */
#include "reference.h"
#include <stdint.h>
#include "card_read.h"
#include "display_state.h"
#include "graphics.h"
#include "lcd_orientation.h"
#include "reference_files.h"

#define WORD Z72_DISPLAY_WORD
#define BYTE Z72_DISPLAY_BYTE
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    LCD_W=Z72_LCD_WIDTH, LCD_H=Z72_LCD_HEIGHT,
    REFERENCE_LCD_TARGET=2, REFERENCE_SCRATCH_TARGET=1, REFERENCE_CLIP_RECTS=32,
    /* Native allocation 5 is the photo LCD scratch OSD. */
    REFERENCE_LCD_OSD=0xb181d384u, REFERENCE_LCD_SCRATCH_OSD=0xb181d388u,
    GRAPHICS_TASK_ID=0xb1808bd0u, OSD_IMAGE=0x105a9911u, OSD_FINISH=0x105a8b43u
};
enum { REFERENCE_PARTIAL, REFERENCE_TOGGLE_FRAME, REFERENCE_SCRATCH, REFERENCE_RESTORE };
enum asset_action { RELOAD, SELECT_IMAGE, SELECT_OPACITY, RESTORE_OPTIONS };

/* Only the menu and settings restore use staging. The graphics task
 * reads the displayed copy while holding the asset lock. */
static _Alignas(64) struct composition_file composition_asset;
static struct composition_file *staging;
static void *staging_owner;
enum { STAGING_BYTES=(sizeof(struct composition_file)+63u)&~63u };
static u32 composition_image_ready,composition_requested,composition_asset_busy,composition_revision;
static u32 composition_painted,composition_repaint,composition_redrawn;
static u32 composition_present_pending,composition_boot_pending;
static u32 composition_kick; /* GUI task. */
static u32 composition_restore; /* Graphics task, after a native scratch present. */
static u32 composition_anchors[3][3];
static const u32 composition_full_clear[7]={0,0,LCD_W,LCD_H,0,0,0};
static const unsigned char composition_alpha[REFERENCE_OPACITIES]={
    26,64,128,191,255,51,77,102,153,179,204,230
};

static int clamp(int value,int low,int high)
{
    return value<low ? low : value>high ? high : value;
}

static void composition_select_anchors(void)
{
    for (u32 row=0;row<3;++row) {
        for (u32 col=0;col<3;++col) {
            u32 x=(2+3*col)*REFERENCE_W/10, y=(2+3*row)*REFERENCE_H/10;
            u32 alpha=composition_asset.rgba[4*(y*REFERENCE_STRIDE+x)+3];
            if (!alpha) {
                /* Include sparse PNGs whose visible pixels miss the grid centers. */
                for (u32 sy=row*REFERENCE_H/3;sy<(row+1)*REFERENCE_H/3;++sy) {
                    for (u32 sx=col*REFERENCE_W/3;sx<(col+1)*REFERENCE_W/3;++sx) {
                        u32 candidate=composition_asset.rgba[4*(sy*REFERENCE_STRIDE+sx)+3];
                        if (candidate>alpha) { x=sx; y=sy; alpha=candidate; }
                    }
                }
            }
            composition_anchors[row][col]=alpha ? 2*y*LCD_W+2*x+1 : 0;
        }
    }
}

const struct composition_file *composition_read(u32 slot)
{
    u32 file[10];
    if (!z72_reference_open(file,slot)) return 0;
    int ready=file[6]==REFERENCE_BYTES && !file[7] &&
        card_read(file,staging,STAGING_BYTES,REFERENCE_BYTES,1);
    return card_close(file) && ready && reference_header_valid(staging->header) ? staging : 0;
}

int composition_asset_acquire(void)
{
    if (__atomic_exchange_n(&composition_asset_busy,1,__ATOMIC_ACQUIRE)) return 0;
    staging_owner=CALL(0x1034fe31u,void *,u32,u32)(STAGING_BYTES+63u,0);
    if (!staging_owner) staging_owner=CALL(0x1034fe31u,void *,u32,u32)(STAGING_BYTES+63u,1);
    if (!staging_owner) {
        __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
        return 0;
    }
    staging=(void *)(((uintptr_t)staging_owner+63u)&~(uintptr_t)63u);
    return 1;
}

void composition_asset_release(void)
{
    CALL(0x1034fe7fu,void,void *)(staging_owner);
    staging_owner=0;
    staging=0;
    __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
}

static int load_asset(u32 options,enum asset_action action)
{
    if (!composition_asset_acquire()) return 0;
    u32 slot=composition_slot(options),revision=z72_reference_revision(slot);
    const struct composition_file *loaded=composition_read(slot);
    if ((action==SELECT_IMAGE && !loaded) ||
        ((action==SELECT_IMAGE || action==SELECT_OPACITY) && !composition_save(options))) {
        composition_asset_release();
        return 0;
    }
    __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
    if (loaded) {
        u32 alpha=composition_alpha[composition_opacity(options)];
        for (u32 i=0;i<sizeof(composition_asset.rgba);i+=4) {
            for (u32 c=0;c<3;++c) composition_asset.rgba[i+c]=loaded->rgba[i+c];
            composition_asset.rgba[i+3]=(unsigned char)((loaded->rgba[i+3]*alpha+127u)/255u);
        }
        composition_select_anchors();
        publish(composition_asset.rgba,sizeof(composition_asset.rgba));
    }
    __atomic_store_n(&composition_revision,revision,__ATOMIC_RELEASE);
    __atomic_store_n(&composition_image_ready,loaded!=0,__ATOMIC_RELEASE);
    if (action==RESTORE_OPTIONS) {
        composition_apply_options(options);
        __atomic_store_n(&composition_boot_pending,!!(options&REFERENCE_BOOT),__ATOMIC_RELEASE);
    }
    composition_asset_release();
    return 1;
}

int composition_restore_view(u32 options)
{
    if (composition_available() && options==composition_options()) return 1;
    if (composition_available() || (options&(REFERENCE_BUTTON_MASK|REFERENCE_BOOT)))
        return load_asset(options,RESTORE_OPTIONS);
    composition_apply_options(options);
    __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
    __atomic_store_n(&composition_boot_pending,0,__ATOMIC_RELEASE);
    return 1;
}

int composition_select_image(u32 slot)
{
    if (slot>=Z72_REFERENCE_SLOTS) return 0;
    return load_asset((composition_options()&~(u32)REFERENCE_SLOT_MASK)|(slot<<REFERENCE_SLOT_SHIFT),
                      SELECT_IMAGE);
}

int composition_select_opacity(u32 opacity)
{
    if (opacity>=REFERENCE_OPACITIES) return 0;
    return load_asset((composition_options()&~(u32)REFERENCE_OPACITY_MASK)|(opacity<<REFERENCE_OPACITY_SHIFT),
                      SELECT_OPACITY);
}

int composition_available(void)
{
    return __atomic_load_n(&composition_image_ready,__ATOMIC_ACQUIRE);
}

void composition_load_selected(void)
{
    if (!composition_available()) load_asset(composition_options(),RELOAD);
}

void composition_set_boot(int enabled)
{
    if (enabled) composition_load_selected();
    __atomic_store_n(&composition_boot_pending,enabled,__ATOMIC_RELEASE);
}

static int composition_live(void)
{
    return (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)==Z72_LCD_OUTPUT && z72_f2_photo_context();
}

static void composition_suspend(void)
{
    /* The eye sensor changes the output without leaving photo live view.
     * The LCD may come back with a different or cleared OSD surface. */
    if (__atomic_load_n(&composition_painted,__ATOMIC_ACQUIRE))
        __atomic_store_n(&composition_repaint,1,__ATOMIC_RELEASE);
    if (!z72_f2_photo_view())
        __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
}

static void composition_input(u32 packet)
{
    u32 options=composition_options(),button=composition_button(options);
    if (!composition_live()) {
        composition_suspend();
        if (packet && button && (options&REFERENCE_HOLD) &&
            z72_f2_was_held(packet,button-1) && !z72_f2_held(packet,button-1))
            __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
        return;
    }
    if (!packet || !button || !composition_available()) return;
    --button;
    u32 pressed=z72_f2_pressed(packet,button);
    if (!pressed && (!(options&REFERENCE_HOLD) || z72_f2_held(packet,button))) return;
    u32 target=pressed ? z72_f2_active_target(&composition_action,button) : 0;
    if (!target) __atomic_store_n(&composition_requested,0,__ATOMIC_RELEASE);
    else if (target==2) __atomic_store_n(&composition_requested,1,__ATOMIC_RELEASE);
    else __atomic_fetch_xor(&composition_requested,1,__ATOMIC_ACQ_REL);
}

static void composition_texture(void)
{
    u32 image[23];
    CALL(0x10361035u,void,void *,u32)(image,sizeof(image));
    image[1]=1; /* Native RGBA texture. */
    image[2]=(u32)composition_asset.rgba;
    image[5]=REFERENCE_W|(REFERENCE_H<<16);
    image[7]=LCD_W|(LCD_H<<16);
    image[16]=360;
    image[19]=REFERENCE_STRIDE;
    image[20]=REFERENCE_H;
    CALL(OSD_IMAGE,void,const u32 *)(image);
}

static int composition_active_osd(u32 canvas)
{
    u32 index;
    /* Compare registry indices because the active-surface getter translates
     * buffer addresses. The native OSD allocation is a raw address. */
    return canvas && CALL(0x1056a091u,u32,u32,u32,u32,u32 *)(
        canvas,LCD_W|(LCD_H<<16),0,&index) && index &&
        index==CALL(0x1056a0dbu,u32,void)();
}

static int composition_canvas_erased(void)
{
    u32 canvas=WORD(REFERENCE_LCD_OSD);
    /* The display allocation is in native direct-access RAM. */
    if ((canvas&3u) || canvas<0xbd200000u || canvas>0xd0000000u-LCD_W*LCD_H*4)
        return 0;
    const volatile u32 *pixels=(const volatile u32 *)canvas;
    u32 checked=0;
    for (u32 row=0;row<3;++row) {
        for (u32 col=0;col<3;++col) {
            u32 anchor=composition_anchors[row][col];
            if (!anchor) continue;
            if (pixels[anchor-1]>>24) return 0;
            checked=1;
        }
    }
    return checked && composition_active_osd(canvas);
}

static u32 composition_clear(volatile u32 *message,u32 paint,u32 mode,const u32 *rect)
{
    u32 graphics=CALL(0x106449afu,u32,void)();
    if (!graphics) return 0;
    if (paint && __atomic_exchange_n(&composition_asset_busy,1,__ATOMIC_ACQUIRE)) return 0;
    if (paint && !__atomic_load_n(&composition_image_ready,__ATOMIC_ACQUIRE)) {
        __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
        return 0;
    }
    /* The stock GUI can erase the whole primary OSD outside the clear queue.
     * Recover before the next widget draw even if the scratch route was skipped. */
    if (mode==REFERENCE_PARTIAL && paint && composition_canvas_erased())
        mode=REFERENCE_RESTORE;
    u32 refresh=mode!=REFERENCE_PARTIAL;
    u32 enabled=CALL(0x10643441u,u32,u32)(0x1131);
    u32 old_count=WORD(WORD(graphics+0x1c)+0x208), count=0;
    if (old_count>REFERENCE_CLIP_RECTS) {
        if (paint) __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
        return 0;
    }
    int old[REFERENCE_CLIP_RECTS][4], clipped[REFERENCE_CLIP_RECTS][4];
    /* Match integer getter and setter, including the native list length. */
    if (old_count) CALL(0x10643495u,void,u32,u32,void *)(0x1106,old_count*4,old);
    if (refresh) {
        CALL(0x10643407u,void,u32,u32,const void *)(0x1106,4,composition_full_clear);
        if (!enabled) CALL(0x106433cbu,void,u32,u32)(0x1131,1);
    } else {
        if (!enabled) {
            for (u32 i=0;i<4;++i) clipped[0][i]=(int)rect[i];
            count=1;
        } else {
            int x0=(int)rect[0], y0=(int)rect[1];
            int x1=x0+(int)rect[2], y1=y0+(int)rect[3];
            for (u32 i=0;i<old_count;++i) {
                int left=clamp(old[i][0],x0,x1), bottom=clamp(old[i][1],y0,y1);
                int right=clamp((int)((u32)old[i][0]+(u32)old[i][2]),x0,x1);
                int top=clamp((int)((u32)old[i][1]+(u32)old[i][3]),y0,y1);
                if (right<=left || top<=bottom) continue;
                clipped[count][0]=left; clipped[count][1]=bottom;
                clipped[count][2]=right-left; clipped[count++][3]=top-bottom;
            }
        }
    }

    u32 payload=refresh ? (u32)composition_full_clear : message[5];
    u32 local[7]={message[0],message[1],message[2],(u32)z72_graphics_defer_completion,message[4],payload,0};
    z72_graphics_native(local);
    if (refresh) {
        if (paint) composition_texture();
        CALL(OSD_FINISH,void,void)();
        if (mode==REFERENCE_SCRATCH) composition_restore=1;
        else composition_restore=0;
        if (mode==REFERENCE_TOGGLE_FRAME) {
            __atomic_store_n(&composition_painted,paint,__ATOMIC_RELEASE);
            __atomic_store_n(&composition_redrawn,1,__ATOMIC_RELEASE);
        }
    } else if (count) {
        CALL(0x10643407u,void,u32,u32,const void *)(0x1106,count*4,clipped);
        if (!enabled) CALL(0x106433cbu,void,u32,u32)(0x1131,1);
        composition_texture();
        CALL(OSD_FINISH,void,void)();
    }
    if (refresh || count) {
        CALL(0x10643407u,void,u32,u32,const void *)(0x1106,old_count*4,old);
        if (!enabled) CALL(0x106433cbu,void,u32,u32)(0x1131,0);
    }
    if (paint) __atomic_store_n(&composition_asset_busy,0,__ATOMIC_RELEASE);
    if (refresh && mode!=REFERENCE_SCRATCH)
        __atomic_store_n(&composition_present_pending,1,__ATOMIC_RELEASE);
    message[6]=local[6];
    CALL(message[3],void,u32,u32)(0x42010062u,local[6]);
    return 1;
}

static u32 composition_draw(volatile u32 *message)
{
    if (message[4]!=Z72_GRAPHICS_FAMILY+0x17) return 0;
    u32 requested=__atomic_load_n(&composition_requested,__ATOMIC_ACQUIRE);
    u32 painted=__atomic_load_n(&composition_painted,__ATOMIC_ACQUIRE);
    u32 address=message[5], completion=message[3], target=BYTE(Z72_GRAPHICS_TARGET);
    if ((requested || painted) && (target==REFERENCE_LCD_TARGET || target==REFERENCE_SCRATCH_TARGET) &&
        (completion==Z72_GRAPHICS_COMPLETE || completion==(u32)z72_graphics_defer_completion) && address>=0xb1800000u && address<=0xc0000000u-7u*4 && !(address&3u)) {
        const volatile u32 *source=(const volatile u32 *)address;
        u32 rect[4]={source[0],source[1],source[2],source[3]};
        if (!source[4] && !source[5] && !source[6] && rect[2] && rect[3] &&
            rect[0]<LCD_W && rect[1]<LCD_H && rect[2]<=LCD_W-rect[0] && rect[3]<=LCD_H-rect[1] &&
            composition_live()) {
            if (target==REFERENCE_LCD_TARGET) {
                u32 mode=REFERENCE_PARTIAL;
                u32 repaint=__atomic_exchange_n(&composition_repaint,0,__ATOMIC_ACQ_REL);
                if (requested!=painted || (requested && repaint)) mode=REFERENCE_TOGGLE_FRAME;
                else if (composition_restore && composition_active_osd(WORD(REFERENCE_LCD_OSD)))
                    mode=REFERENCE_RESTORE;
                if (composition_clear(message,requested,mode,rect)) return 1;
                if (repaint) __atomic_store_n(&composition_repaint,1,__ATOMIC_RELEASE);
            } else if (requested && !rect[0] && !rect[1] && rect[2]==LCD_W && rect[3]==LCD_H &&
                       composition_active_osd(WORD(REFERENCE_LCD_SCRATCH_OSD))) {
                /* The temporary present starts with a native full clear.
                 * Seed it before its widgets, then seed the regular surface
                 * on its first clear after the original target is restored. */
                if (composition_clear(message,1,REFERENCE_SCRATCH,rect)) return 1;
            }
        }
    }
    return 0;
}

static int composition_lcd_ready(void)
{
    if (!HALF(GRAPHICS_TASK_ID) || !WORD(REFERENCE_LCD_OSD)) return 0;
    const unsigned short *size=CALL(0x10635147u,const unsigned short *,u32)(0);
    return size && size[0]==LCD_W && size[1]==LCD_H &&
        CALL(0x10631947u,u32,void)()==Z72_LCD_OUTPUT &&
        CALL(0x106316d5u,u32,void)()==Z72_LCD_OUTPUT && !z72_display_work_pending();
}

static int composition_clear_backdrop(const short rect[4])
{
    if (!__atomic_load_n(&composition_requested,__ATOMIC_ACQUIRE) || !composition_live() ||
        BYTE(Z72_GRAPHICS_TARGET)!=REFERENCE_LCD_TARGET || !composition_lcd_ready() ||
        !composition_active_osd(WORD(REFERENCE_LCD_OSD))) return 0;
    int x=rect[0],y=rect[1],width=rect[2],height=rect[3];
    if (x<0 || y<0 || width<=0 || height<=0 || (u32)(x+width)>LCD_W || (u32)(y+height)>LCD_H) return 0;
    /* The native horizon clears directly in top-left coordinates. Send the
     * same rectangle through the synchronous graphics clear and reblend it
     * before returning to the horizon painter. */
    const u32 request[7]={(u32)x,(u32)(LCD_H-y-height),(u32)width,(u32)height,0,0,0};
    CALL(0x105a9669u,void,const u32 *)(request);
    return 1;
}

static void composition_install(void)
{
    z72_graphics_bind_lcd_backdrop(composition_clear_backdrop);
}

static void composition_update(void)
{
    if (!composition_live()) {
        composition_suspend();
        composition_kick=0;
        return;
    }
    u32 requested=__atomic_load_n(&composition_requested,__ATOMIC_ACQUIRE);
    u32 painted=__atomic_load_n(&composition_painted,__ATOMIC_ACQUIRE);
    u32 pending=__atomic_load_n(&composition_boot_pending,__ATOMIC_ACQUIRE);
    u32 options=composition_options();
    if (!requested && !painted && (options&(REFERENCE_BUTTON_MASK|REFERENCE_BOOT)) &&
        z72_reference_revision(composition_slot(options))!=
            __atomic_load_n(&composition_revision,__ATOMIC_ACQUIRE) && composition_lcd_ready())
        load_asset(options,RELOAD);
    if (!pending && !requested && !painted && !__atomic_load_n(&composition_redrawn,__ATOMIC_ACQUIRE)) {
        composition_kick=0;
        return;
    }
    if (!composition_lcd_ready()) return;
    /* Consume startup once, after native display initialization. */
    if (pending && __atomic_exchange_n(&composition_boot_pending,0,__ATOMIC_ACQ_REL) &&
        composition_available()) {
        __atomic_store_n(&composition_requested,1,__ATOMIC_RELEASE);
        requested=1;
    }
    u32 repaint=__atomic_load_n(&composition_repaint,__ATOMIC_ACQUIRE);
    u32 needs_draw=requested!=painted || (requested && repaint);
    u32 kick=needs_draw && composition_kick!=requested+1;
    if (kick) {
        composition_kick=requested+1;
        if (BYTE(Z72_GRAPHICS_TARGET)==REFERENCE_LCD_TARGET)
            CALL(0x105a9669u,void,const u32 *)(composition_full_clear);
    }
    u32 redrawn=__atomic_exchange_n(&composition_redrawn,0,__ATOMIC_ACQ_REL);
    if (redrawn || !needs_draw) composition_kick=0;
    if (kick || redrawn) CALL(0x10554cf9u,void,void)();
}

static void composition_present(void)
{
    if (!composition_live()) {
        composition_suspend();
        composition_kick=0;
        return;
    }
    /* A busy LCD can defer submission until a later native GUI pass. */
    if (!__atomic_load_n(&composition_present_pending,__ATOMIC_ACQUIRE) ||
        z72_display_work_pending()) return;
    if (__atomic_exchange_n(&composition_present_pending,0,__ATOMIC_ACQ_REL))
        CALL(0x105218bbu,void,void)();
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_composition_reference={
    .setup=&composition_menu,.resources=&composition_resources,.f2=&composition_action,
    .install_hooks=composition_install,
    .load_settings=composition_load_binding,.settings_profiles=composition_profiles,.observe_input=composition_input,
    .update_live=composition_update,.after_live=composition_present,.draw_content=composition_draw
};
