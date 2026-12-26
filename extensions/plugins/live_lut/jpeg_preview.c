/* SPDX-License-Identifier: MIT */
#include "jpeg_preview.h"
#include "film_grain.h"
#include "film_glow.h"
#include "full_copy.h"
#include "../../sdk/abi/slave_peer.h"
#include "../photo_xpan/jpeg_crop.h"
#ifdef Z72_PHOTO_XPAN
#include "../photo_xpan/preview_crop.h"
#endif

typedef uint32_t u32;
typedef unsigned char byte;
#define WORD(a) (*(const volatile u32 *)(a))

#ifdef Z72_ISP_SLAVE_SERVICE
#include "../../sdk/core/code_copy.h"
#ifdef Z72_DATE_STAMP
#include "../date_stamp/stamp.h"
#endif
enum { CONTEXT_BASE=0xc1000000u, CONTEXT_END=0xc8200000u, PLANE_BASE=0xc8000000u,
       PAGE_TABLE=0xc18e4000u, ALLOC=0x10069db9u, FREE=0x10069e07u, ENCODE=0x1011600fu };
#else
#include "full_master.h"
#include "../../sdk/core/inline_call.h"
enum { CONTEXT_BASE=0xb1800000u, CONTEXT_END=0xb5f00000u, PLANE_BASE=0xb6000000u,
       PAGE_TABLE=0xb2b74000u, ALLOC=0x1034fe31u, FREE=0x1034fe7fu, ENCODE=0x102b3363u };
#endif

enum { MAX_WIDTH=1920, MAX_HEIGHT=1280, MAX_JPEG_WIDTH=8256, GRAIN_FULL_WEIGHT=256 };
static struct film_glow glow_field;
static _Alignas(32) byte row_buffer[MAX_WIDTH];
static _Alignas(32) byte grain_buffer[MAX_WIDTH];
static u32 busy,sequence;

static int context(u32 address,u32 bytes)
{
    return z72_xpan_jpeg_ram(address,bytes,CONTEXT_BASE,CONTEXT_END);
}

static int plane_cache(u32 address,u32 bytes)
{
    if ((address&63u) || address<PLANE_BASE || address>UINT32_MAX-bytes) return -1;
    int cached=0;
    for (u32 page=address>>20;page<=(address+bytes-1)>>20;++page) {
        u32 entry=WORD(PAGE_TABLE+4*page)^(page<<20);
        if (entry!=0x14422u && entry!=0x14426u) return -1;
        cached|=entry==0x14426u;
    }
    return cached;
}

static int preview_luma(u32 request,u32 owner,struct z72_xpan_nv16 *image)
{
    if (!context(request,0x30) || !context(owner,0x420) ||
        *(const byte *)(request+0xc) || WORD(request+0x28)) return -1;
    u32 output=WORD(owner+0x41c),destination=WORD(request+4);
    if (!context(output,0xf0) ||
        (destination!=output+0x78 && destination!=output+0x8c && destination!=output+0xa0)) return -1;
    u32 source=WORD(request),previews=WORD(owner+0x418);
    if (!context(previews,0x68)) return -1;
    u32 descriptor=destination==output+0x78 ? 0x14 : destination==output+0x8c ? 0x30 : 0x4c;
    if (source!=previews+descriptor) return -1;
    const struct z72_xpan_nv16 *s=(const void *)source;
    if (s->format!=1 || s->offset || s->extra || !s->width || (s->width&1u) || s->width>MAX_WIDTH ||
        !s->height || s->height>MAX_HEIGHT || s->pitch_y<s->width || s->pitch_y>s->width+64u ||
        s->pitch_uv<s->width || s->pitch_uv>s->width+64u) return -1;
    u32 ttbr,control;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0\n mrc p15,0,%1,c2,c0,2" : "=&r"(ttbr),"=&r"(control));
    if ((control&0x80000007u) || (ttbr&0xffffc000u)!=PAGE_TABLE) return -1;
    u32 y_bytes=s->pitch_y*s->height,uv_bytes=s->pitch_uv*s->height;
    int cached=plane_cache(s->y,y_bytes);
    if (cached<0 || plane_cache(s->uv,uv_bytes)<0 || (cached && (s->pitch_y&31u)) ||
        (s->y<s->uv+uv_bytes && s->uv<s->y+y_bytes)) return -1;
    *image=*s;
    return cached;
}

static void copy_pixels(byte *destination,const byte *source,u32 bytes)
{
    u32 bulk=0;
    if (!(((u32)destination|(u32)source)&31u) && bytes>=32u) {
        bulk=bytes&~31u;
        full_copy_aligned(destination,source,bulk);
    }
    for (u32 i=bulk;i<bytes;++i) destination[i]=source[i];
}

static void invalidate_span(const volatile void *data,u32 bytes)
{
    u32 address=(u32)data;
    z72_slave_peer_invalidate((const void *)(address&~31u),bytes+(address&31u));
}

static void clean_span(const volatile void *data,u32 bytes)
{
    u32 address=(u32)data;
    z72_slave_peer_clean((const void *)(address&~31u),bytes+(address&31u));
}

static u32 settings(void)
{
#ifdef Z72_ISP_SLAVE_SERVICE
    return z72_film_slave_preview_settings();
#else
    return full_master_grain_settings();
#endif
}

static u32 preview_grain_weight(u32 owner,u32 width,u32 *size)
{
    /* The native full JPEG destination retains its dimensions after the
     * encoder releases the full-size NV16 surface. */
    const uint16_t *jpeg=(const void *)(WORD(owner+0x41c)+0x38);
    u32 full_width=jpeg[1];
    if (!full_width || full_width>MAX_JPEG_WIDTH) return 0;
    if (width>=full_width) return GRAIN_FULL_WEIGHT;
    /* The quotient fits in nine bits. Avoid a runtime divide on the main E6. */
    u32 ratio=0,numerator=width*GRAIN_FULL_WEIGHT+full_width/2u;
    for (u32 bit=GRAIN_FULL_WEIGHT;bit;bit>>=1) {
        u32 trial=ratio|bit;
        if (trial*full_width<=numerator) ratio=trial;
    }
    u32 full_step=1u<<(*size-FILM_GRAIN_FINE);
    u32 scaled_step=full_step*ratio;
    /* Averaging at the reduced resolution weakens grain, especially when
     * many fine grains contribute to one preview pixel. */
    u32 weight=scaled_step+ratio;
    if (scaled_step>=3u*GRAIN_FULL_WEIGHT) {
        *size=FILM_GRAIN_COARSE;
        weight/=5u;
    } else if (scaled_step>=3u*GRAIN_FULL_WEIGHT/2u) {
        *size=FILM_GRAIN_FINE+1u;
        weight/=3u;
    } else {
        *size=FILM_GRAIN_FINE;
        weight/=2u;
    }
    return weight<GRAIN_FULL_WEIGHT ? weight : GRAIN_FULL_WEIGHT;
}

static void grade_grain_row(byte *row,u32 width,struct film_grain grain,u32 weight)
{
    copy_pixels(grain_buffer,row,width);
    film_grain_row(grain_buffer,width,grain);
    if (weight<GRAIN_FULL_WEIGHT) {
        copy_pixels(row_buffer,row,width);
        for (u32 x=0;x<width;++x) {
            u32 mixed=grain_buffer[x]*weight+row_buffer[x]*(GRAIN_FULL_WEIGHT-weight);
            grain_buffer[x]=(byte)((mixed+GRAIN_FULL_WEIGHT/2u)>>8);
        }
    }
    copy_pixels(row,grain_buffer,width);
}

static u32 submit_preview(u32 request,u32 owner)
{
    u32 (*native)(u32)=(void *)ENCODE;
#ifdef Z72_PHOTO_XPAN
    return z72_xpan_encode_preview(request,owner,native);
#else
    (void)owner;
    return native(request);
#endif
}

static __attribute__((used)) u32 encode_preview(u32 request,u32 owner)
{
    u32 packed=settings(),level=packed&255u;
    struct glow_settings glow=glow_unpack(packed);
    if (level>FILM_GRAIN_HIGH) level=0;
    if (!level && !glow.mode) return submit_preview(request,owner);

    struct z72_xpan_nv16 s;
    int cached=preview_luma(request,owner,&s);
    if (cached<0) return submit_preview(request,owner);
    u32 size=(packed>>8)&255u,bias=(packed>>16)&255u;
    if (size<FILM_GRAIN_FINE || size>FILM_GRAIN_COARSE) size=FILM_GRAIN_FINE;
    if (bias<FILM_GRAIN_BIAS_MIN || bias>FILM_GRAIN_BIAS_MAX) bias=FILM_GRAIN_BIAS_DEFAULT;
    u32 grain_weight=level ? preview_grain_weight(owner,s.width,&size) : 0;
    if ((!grain_weight && !glow.mode) || __atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE))
        return submit_preview(request,owner);
    /* The JPEG and NEF destinations share source planes. Keep a CPU-only
     * backup until the synchronous encoder has consumed the JPG pixels. */
    u32 stride=(s.width+31u)&~31u;
    byte *(*alloc)(u32,u32)=(void *)ALLOC;
    byte *backup=alloc(stride*s.height,0);
    if (!backup) backup=alloc(stride*s.height,1);
    if (!backup) {
        __atomic_store_n(&busy,0,__ATOMIC_RELEASE);
        return submit_preview(request,owner);
    }
    byte *pixels=(void *)s.y;
    for (u32 y=0;y<s.height;++y) {
        byte *row=pixels+y*s.pitch_y;
        if (cached) z72_slave_peer_invalidate(row,s.width);
        copy_pixels(backup+y*stride,row,s.width);
    }
    if (glow.mode) {
        /* Scale the diffusion grid to the three thumbnail/preview sizes. */
        u32 shift=s.width<=256 && s.height<=172 ? 0 : s.width<=1024 && s.height<=688 ? 2 : 3;
        film_glow_apply_scaled(&glow_field,pixels,s.width,s.height,s.pitch_y,cached,glow,shift,
                               row_buffer,copy_pixels,invalidate_span,clean_span);
    }
    if (grain_weight) {
        struct film_grain grain={(++sequence*0x85ebca6bu)|1u,
                                 ((2u<<level)-1u)*0x01010101u,0,size,bias};
        for (u32 y=0;y<s.height;++y) {
            byte *row=pixels+y*s.pitch_y;
            grade_grain_row(row,s.width,film_grain_offset(grain,y),grain_weight);
            if (cached) z72_slave_peer_clean(row,s.width);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    u32 result=submit_preview(request,owner);
    for (u32 y=0;y<s.height;++y) {
        byte *row=pixels+y*s.pitch_y;
        if (cached) z72_slave_peer_invalidate(row,s.width);
        copy_pixels(row,backup+y*stride,s.width);
        if (cached) z72_slave_peer_clean(row,s.width);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    ((void (*)(void *))FREE)(backup);
    __atomic_store_n(&busy,0,__ATOMIC_RELEASE);
    return result;
}

/* Both engines keep the preview job owner in r4 at the encoder call. */
static __attribute__((naked)) void encode_preview_entry(void)
{
    __asm__ volatile("mov r1,r4\n b encode_preview");
}

#ifndef Z72_ISP_SLAVE_SERVICE
int z72_film_master_preview_install(void)
{
    static const struct z72_inline_site sites[]={
        {0x102c7ce0u,0xfb3ff7ebu,0x141cf8d4u,0x100ffbe8u},
        {0x102c7e54u,0xfa85f7ebu,0x60302001u,0x100ffbf0u},
        {0x102c7fecu,0xf9b9f7ebu,0x60302001u,0x100ffbf8u},
    };
    static enum z72_inline_result hooks[3];
    for (u32 i=0;i<3;++i)
        if (hooks[i]==Z72_INLINE_BUSY) hooks[i]=z72_inline_call_install(&sites[i],(u32)encode_preview_entry);
    return hooks[0]==Z72_INLINE_READY && hooks[1]==Z72_INLINE_READY && hooks[2]==Z72_INLINE_READY;
}
#else
enum {
    NATIVE_ACTION=0x1012e28eu, THUMB_ACTION=0x1012de7cu, SMALL_ACTION=0x1012df64u,
    LARGE_ACTION=0x1012e0fau, ACTION_BYTES=NATIVE_ACTION-THUMB_ACTION,
    QUANT_TABLE=0xc16c3da0u, QUANT_OFFSET=(ACTION_BYTES+3u)&~3u,
};

static const struct { u32 address,target; } calls[]={
    {0x1012de86u,0x100f988du},{0x1012de8eu,0x100f988du},{0x1012de96u,0x100f988du},
    {0x1012deaau,0x10135ac1u},{0x1012dee2u,0x101675b8u},{0x1012def2u,0x1012d981u},
    {0x1012def8u,(u32)encode_preview_entry},
    {0x1012df70u,0x100f988du},{0x1012df78u,0x100f988du},{0x1012df80u,0x100f988du},
    {0x1012dfd0u,0x10135ac1u},{0x1012dffcu,0x10135ab1u},{0x1012e056u,0x101675b8u},
    {0x1012e066u,0x1012d981u},{0x1012e06cu,(u32)encode_preview_entry},
    {0x1012e0dcu,0x100f988du},{0x1012e0e4u,0x100f988du},
    {0x1012e106u,0x100f988du},{0x1012e10eu,0x100f988du},{0x1012e116u,0x100f988du},
    {0x1012e166u,0x10135ac1u},{0x1012e194u,0x10135ab1u},{0x1012e1eeu,0x101675b8u},
    {0x1012e1feu,0x1012d981u},{0x1012e204u,(u32)encode_preview_entry},
    {0x1012e274u,0x100f988du},{0x1012e27cu,0x100f988du},
};
static _Alignas(32) byte shadow[QUANT_OFFSET+4u+8u*(sizeof(calls)/sizeof(*calls))];
static u32 shadow_ready,synced_cores;

static u32 encode_action(u32 request)
{
    u32 (*native)(u32)=(void *)(NATIVE_ACTION|1u);
    u32 packed=settings();
    int effects=(packed&255u) || glow_unpack(packed).mode;
#ifdef Z72_PHOTO_XPAN
    effects|=z72_xpan_slave_crop_area()!=0;
#endif
    if (!__atomic_load_n(&shadow_ready,__ATOMIC_ACQUIRE) ||
        !effects || !context(request,0x10))
        return native(request);
    u32 owner=WORD(request+0xc);
    if (!context(owner,0x420) || !context(WORD(owner+0x418),0x68)) return native(request);
    u32 core;
    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(core));
    u32 bit=1u<<(core&31u);
    if (!(__atomic_load_n(&synced_cores,__ATOMIC_ACQUIRE)&bit)) {
        sync_code();
        __atomic_fetch_or(&synced_cores,bit,__ATOMIC_RELEASE);
    }
    u32 start=(u32)shadow|1u;
    ((u32 (*)(u32))(start+LARGE_ACTION-THUMB_ACTION))(request);
    ((u32 (*)(u32))(start+SMALL_ACTION-THUMB_ACTION))(request);
    return ((u32 (*)(u32))start)(request);
}

static u32 preview(u32 request)
{
#ifdef Z72_DATE_STAMP
    struct stamp_style style;
    if (z72_stamp_slave_snapshot(&style)) return z72_stamp_encode_previews(request,encode_action,&style);
#endif
    return encode_action(request);
}

int z72_film_slave_preview_install(void)
{
    static const struct { u32 slot,next; } routes[]={
        {0xc1931dc4u,0x1012ec85u},{0xc1933fc0u,0x1012e2c9u},
    };
    for (u32 i=0;i<sizeof(routes)/sizeof(*routes);++i) {
        const volatile u32 *slot=(const void *)routes[i].slot;
        if (slot[-3]!=0x1012dd71u || slot[-2] || slot[-1] ||
            slot[0]!=(NATIVE_ACTION|1u) || slot[3]!=routes[i].next) return 0;
    }
    if (WORD(0x1012e424u)==QUANT_TABLE &&
        !copy_code(shadow,THUMB_ACTION,ACTION_BYTES,0xb66fd90cu)) {
        u32 start=(u32)shadow,literal=start+QUANT_OFFSET;
        for (u32 i=0;i<sizeof(calls)/sizeof(*calls);++i)
            write_call(start+calls[i].address-THUMB_ACTION,literal+4u+8u*i,calls[i].target);
        /* The thumbnail's literal is inside the copied range. The two
         * other routines load the same quantization table from outside it. */
        *(u32 *)literal=QUANT_TABLE;
        u32 small_load=start+0x1012e042u-THUMB_ACTION,large_load=start+0x1012e1dau-THUMB_ACTION;
        *(unsigned short *)small_load=(unsigned short)(0x4900u|((literal-((small_load+4u)&~3u))>>2));
        *(unsigned short *)large_load=(unsigned short)(0x4900u|((literal-((large_load+4u)&~3u))>>2));
        clean_code(shadow,sizeof(shadow));
        __asm__ volatile("dsb sy" ::: "memory");
        __atomic_store_n(&shadow_ready,1,__ATOMIC_RELEASE);
    }
    for (u32 i=0;i<sizeof(routes)/sizeof(*routes);++i) {
        u32 *slot=(void *)routes[i].slot;
        __atomic_store_n(slot,(u32)preview,__ATOMIC_RELEASE);
        z72_slave_peer_clean(slot,sizeof(*slot));
    }
    return __atomic_load_n(&shadow_ready,__ATOMIC_ACQUIRE)!=0;
}
#endif
