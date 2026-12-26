/* SPDX-License-Identifier: MIT */
#include "wide.h"
#include "photo_af.h"
#include "diagnostics.h"
#include "inline_call.h"

/* C 1.70 focus overlay's primary drawing method. This runs after the AF
 * display task has built the stock rectangles, before emitting draw commands. */
#define WIDE_DISPLAY_RENDERER 0xb181a5d8u
#define WIDE_DISPLAY_DRAW_SLOT (*(volatile z72_u32 *)(WIDE_DISPLAY_RENDERER+4u))
#define WIDE_DISPLAY_DRAW_NATIVE 0x10767d11u
#define WIDE_DISPLAY_REQUEST 0xb1fa3dc8u

enum { WIDE_DISPLAY_BITMAP=1, DYNAMIC_DISPLAY=6, WIDE_DISPLAY_WITH_SUBJECT=7,
       WIDE_DISPLAY_PITCH_X=16, WIDE_DISPLAY_PITCH_Y=2, WIDE_DISPLAY_BORDER=2,
       SLOT_BYTES=0x303fu<<7, BANK_SLOTS=5, PIXEL_BYTES=3 };

/* Only the LCD/EVF allocation in 0x106dd554. HDMI has a separate call. */
static const struct z72_inline_site bitmap_site={
    .site=0x106dd5beu,.original=0xfa04f759u,.continuation=0xe0047821u,.island=0x100ffee8u
};
static u32 bitmap_hook;
static int enlarged_request;
static volatile u32 lcd_peak,evf_peak,large_draws,bank_switches,fallbacks;

static void collect(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"bitmap_hook",bitmap_hook);
    z72_diagnostics_u32(log,"lcd_peak_bytes",lcd_peak);
    z72_diagnostics_u32(log,"evf_peak_bytes",evf_peak);
    z72_diagnostics_u32(log,"large_draws",large_draws);
    z72_diagnostics_u32(log,"bank_switches",bank_switches);
    z72_diagnostics_u32(log,"fallbacks",fallbacks);
}
const struct z72_diagnostics_source wide_display_diagnostics={"wide_af_bitmap",collect};

/* 0x106369ca spaces the ten LCD/EVF bitmaps by SLOT_BYTES. Format 5
 * stores two color bytes and one alpha byte per pixel (0x1068fa44).
 * Keep the logical color ID for the native descriptor and pointer table,
 * but give an oversized frame the start of its five-slot bank. */
__attribute__((used,noinline))
static u32 wide_bitmap_address(u32 slot,unsigned char *request,unsigned short *bitmap,u32 display)
{
    if ((u32)request==WIDE_DISPLAY_REQUEST && enlarged_request && slot<2*BANK_SLOTS) {
        u32 bytes=(u32)bitmap[1]*bitmap[2]*PIXEL_BYTES;
        volatile u32 *peak=display==1 ? &lcd_peak : &evf_peak;
        if (bytes>*peak) *peak=bytes;
        if (bytes>SLOT_BYTES) {
            ++large_draws;
            /* A geometry change already flips banks and invalidates all
             * cached colors. A color-only miss keeps the same bank. In
             * that case repeat the stock flip and palette selection so
             * the previous surface stays intact until presentation. */
            const volatile u32 *valid=(const volatile u32 *)0xb1fa56c0u;
            for (u32 i=0;i<2*BANK_SLOTS;++i) {
                if (!valid[i]) continue;
                CALL(0x106dd51fu,void,u32)(display);
                CALL(0x106dd49fu,void,u32,unsigned char *)(display,request);
                slot=Z72_DISPLAY_BYTE(0xb181a614u);
                *(unsigned char *)bitmap=slot;
                ++bank_switches;
                break;
            }
            slot=slot<BANK_SLOTS ? 0 : BANK_SLOTS;
        }
    }
    return CALL(0x106369cbu,u32,u32)(slot);
}

__attribute__((naked)) static void bitmap_address(void)
{
    /* At the stock BL, r5 is the request, sp+4 the padded bitmap, r7 the output. */
    __asm__ volatile("mov r1,r5\n add r2,sp,#4\n mov r3,r7\n b.w wide_bitmap_address");
}

void wide_display_update(void)
{
    if (__atomic_load_n(&bitmap_hook,__ATOMIC_ACQUIRE)==Z72_INLINE_BUSY)
        __atomic_store_n(&bitmap_hook,z72_inline_call_install(&bitmap_site,(u32)bitmap_address),__ATOMIC_RELEASE);
}

typedef z72_u32 (*wide_display_draw_fn)(z72_u32,const struct z72_af_display_rect *,
                                        unsigned char *,z72_u32,z72_u32);

static void wide_display_resize_axis(short *origin,short *size,int steps,int low,int high,int pitch)
{
    int span=high-low;
    int resized=steps>(int)WIDE_FIXED_MAX ? wide_af_scaled_extent(*size,steps,span) :
        (*size*steps+(int)WIDE_STOCK/2)/(int)WIDE_STOCK;
    if (resized<4) resized=4; /* The native renderer draws two-pixel sides. */
    if (pitch) {
        int limit=span&-pitch;
        if (resized>limit) resized=limit;
        resized&=~1;
    }
    int start=*origin+(*size-resized)/2;
    if (pitch) {
        int padded=(resized+pitch-1)&-pitch;
        start=wide_af_fit_start(start&~1,low,high-padded);
    }
    *origin=start;
    *size=resized;
}

static z72_u32 wide_display_draw(z72_u32 renderer,const struct z72_af_display_rect *rect,
                                 unsigned char *request,z72_u32 count,z72_u32 display)
{
    wide_display_draw_fn draw=(wide_display_draw_fn)WIDE_DISPLAY_DRAW_NATIVE;
    enlarged_request=0;
    if (renderer!=WIDE_DISPLAY_RENDERER || (z72_u32)rect!=0xb1fa3bc0u ||
        (z72_u32)request!=WIDE_DISPLAY_REQUEST || (display!=1 && display!=4))
        return draw(renderer,rect,request,count,display);

    /* This is the sole owner of the LCD/EVF focus renderer. Dynamic AF
     * supplies the optional type-6 adjustment through its registered area. */
    const short *viewport=(const short *)(request+0x0a);
    if (request[0]==DYNAMIC_DISPLAY && count>1 && count<=9) {
        const struct z72_photo_af_area *area=z72_photo_af_extension(Z72_AF_DYNAMIC_M);
        if (area && area->assist_points) {
            struct z72_af_display_rect points[9];
            u32 n=area->assist_points(rect,count,viewport,points);
            if (n) return draw(renderer,points,request,n,display);
        }
        return draw(renderer,rect,request,count,display);
    }
    if (!((count==1 && request[0]==WIDE_DISPLAY_BITMAP) ||
          (count==2 && request[0]==WIDE_DISPLAY_WITH_SUBJECT)))
        return draw(renderer,rect,request,count,display);

    z72_u32 scale=wide_af_live_scale();
    z72_u32 width_steps=scale&0xffu,height_steps=(scale>>8)&0xffu;
    if (!scale || scale==WIDE_DEFAULT_SIZE ||
        rect[0].width<4 || rect[0].height<4)
        return draw(renderer,rect,request,count,display);

    if (scale==WIDE_SMALL_SIZE) {
        struct z72_af_display_rect small[2];
        small[0]=rect[0];
        if (!wide_small_display_size(rect->width,rect->height,&small->width,&small->height))
            return draw(renderer,rect,request,count,display);
        small->x+=(rect->width-small->width)/2;
        small->y+=(rect->height-small->height)/2;
        if (count==2) small[1]=rect[1];
        return draw(renderer,small,request,count,display);
    }
    int enlarged=width_steps>WIDE_STOCK || height_steps>WIDE_STOCK;
    int left=viewport[0],top=viewport[1],right=viewport[2],bottom=viewport[3];
    if (enlarged) {
        /* Keep the native area bitmap and the native subject outline. The
         * bitmap allocator at 0x106dd296 rounds width to 16 and height to 2.
         * Fit that padded footprint inside both the canvas and the viewport. */
        const short *canvas=(const short *)(request+2);
        if (left<canvas[0]) left=canvas[0];
        if (top<canvas[1]) top=canvas[1];
        if (right>canvas[2]) right=canvas[2];
        if (bottom>canvas[3]) bottom=canvas[3];
        left=(left+WIDE_DISPLAY_BORDER+1)&~1;
        top=(top+WIDE_DISPLAY_BORDER+1)&~1;
        right=(right-WIDE_DISPLAY_BORDER)&~1;
        bottom=(bottom-WIDE_DISPLAY_BORDER)&~1;
        if (right-left<WIDE_DISPLAY_PITCH_X || bottom-top<4)
            return draw(renderer,rect,request,count,display);
    }
    struct z72_af_display_rect resized[2];
    resized[0]=rect[0];
    wide_display_resize_axis(&resized[0].x,&resized[0].width,width_steps,left,right,
                             enlarged ? WIDE_DISPLAY_PITCH_X : 0);
    wide_display_resize_axis(&resized[0].y,&resized[0].height,height_steps,top,bottom,
                             enlarged ? WIDE_DISPLAY_PITCH_Y : 0);
    if (enlarged) {
        u32 pitch=(resized[0].width+WIDE_DISPLAY_PITCH_X-1)&-WIDE_DISPLAY_PITCH_X;
        u32 capacity=__atomic_load_n(&bitmap_hook,__ATOMIC_ACQUIRE)==Z72_INLINE_READY ?
            BANK_SLOTS*SLOT_BYTES : SLOT_BYTES;
        if (pitch*resized[0].height*PIXEL_BYTES>capacity) {
            ++fallbacks;
            return draw(renderer,rect,request,count,display);
        }
        enlarged_request=1;
    }
    if (count==2) resized[1]=rect[1];
    return draw(renderer,resized,request,count,display);
}

z72_u32 wide_display_ready(void)
{
    return WIDE_DISPLAY_DRAW_SLOT==WIDE_DISPLAY_DRAW_NATIVE;
}

void wide_display_install(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
    WIDE_DISPLAY_DRAW_SLOT=(z72_u32)wide_display_draw;
}
