/* SPDX-License-Identifier: MIT */
#include "preview_crop.h"
#include "jpeg_crop.h"
#include "slave_peer.h"

typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
#define WORD(address) (*(const volatile u32 *)(address))

#ifdef Z72_ISP_SLAVE_SERVICE
enum { CONTEXT_BASE=0xc1000000u, CONTEXT_END=0xc8200000u, PLANE_BASE=0xc8000000u,
       PAGE_TABLE=0xc18e4000u, ALLOC=0x10069db9u, FREE=0x10069e07u, COPY=0x10167704u };
#else
#include "inline_call.h"
#include "xpan.h"
enum { CONTEXT_BASE=0xb1800000u, CONTEXT_END=0xb5f00000u, PLANE_BASE=0xb6000000u,
       PAGE_TABLE=0xb2b74000u, ALLOC=0x1034fe31u, FREE=0x1034fe7fu, COPY=0x10360facu };
#endif

enum { THUMB_WIDTH=160, THUMB_HEIGHT=120, RGB_PITCH=THUMB_WIDTH*3 };

static int context(u32 address,u32 bytes)
{
    return z72_xpan_jpeg_ram(address,bytes,CONTEXT_BASE,CONTEXT_END);
}

static u32 divide(u32 numerator,u32 denominator)
{
    u32 quotient;
    __asm__(".arch_extension idiv\n udiv %0,%1,%2" : "=r"(quotient) : "r"(numerator),"r"(denominator));
    return quotient;
}

static u32 capture_crop(u32 owner,struct z72_aspect_crop *crop)
{
#ifdef Z72_ISP_SLAVE_SERVICE
    const u32 area=z72_xpan_slave_crop_area();
#else
    const u32 area=z72_xpan_capture_area();
#endif
    if (!area || !context(owner,0x4f8)) return 0;
    u32 metadata=WORD(owner+0x4f4);
    if (!context(metadata,0x201)) return 0;
    u8 native=*(const u8 *)(metadata+0x200);
    if (native!=0 && native!=4) return 0;
    u32 height=native==0 ? Z72_XPAN_FX_HEIGHT : Z72_XPAN_WIDE_HEIGHT;
    return z72_aspect_crop(area,Z72_XPAN_SOURCE_WIDTH,height,crop) && (crop->left || crop->top) ? height : 0;
}

static int plane_cache(u32 address,u32 bytes)
{
    u32 ttbr,control;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0\n mrc p15,0,%1,c2,c0,2" : "=&r"(ttbr),"=&r"(control));
    if ((control&0x80000007u) || (ttbr&0xffffc000u)!=PAGE_TABLE ||
        (address&63u) || address<PLANE_BASE || address>UINT32_MAX-bytes) return -1;
    int cached=0;
    for (u32 page=address>>20;page<=(address+bytes-1)>>20;++page) {
        u32 entry=WORD(PAGE_TABLE+4*page)^(page<<20);
        if (entry!=0x14422u && entry!=0x14426u) return -1;
        cached|=entry==0x14426u;
    }
    return cached;
}

static void copy_row(void *destination,const void *source,u32 bytes)
{
    /* The native row-copy helpers on both engines enter in ARM state. */
    ((void (*)(void *,const void *,u32))COPY)(destination,source,bytes);
}

static u8 *backup_alloc(u32 bytes)
{
    u8 *(*alloc)(u32,u32)=(void *)ALLOC;
    u8 *backup=alloc(bytes,0);
    return backup ? backup : alloc(bytes,1);
}

static struct z72_aspect_crop project(const struct z72_aspect_crop *crop,u32 height,
                                      u32 width,u32 rows,u32 x_align,u32 y_align)
{
    u32 w=divide(width*crop->width+Z72_XPAN_SOURCE_WIDTH/2u,Z72_XPAN_SOURCE_WIDTH)&~(x_align-1u);
    u32 h=divide(rows*crop->height+height/2u,height)&~(y_align-1u);
    return (struct z72_aspect_crop){w,h,((width-w)/2u)&~1u,(rows-h)/2u};
}

struct thumb_crop { struct z72_aspect_crop input,output; };

static struct thumb_crop thumb_geometry(const struct z72_aspect_crop *crop,u32 height)
{
    /* Nikon fits the source in the 160x120 canvas before this stage. */
    u32 active=divide(THUMB_WIDTH*height+Z72_XPAN_SOURCE_WIDTH,Z72_XPAN_SOURCE_WIDTH)&~1u;
    struct z72_aspect_crop input=project(crop,height,THUMB_WIDTH,active,2,2);
    input.top+=(THUMB_HEIGHT-active)/2u;
    u32 w=THUMB_WIDTH,h=THUMB_HEIGHT;
    if (w*crop->height>h*crop->width)
        w=divide(h*crop->width,crop->height)&~1u;
    else
        h=divide(w*crop->height,crop->width)&~1u;
    return (struct thumb_crop){input,{w,h,((THUMB_WIDTH-w)/2u)&~1u,(THUMB_HEIGHT-h)/2u}};
}

/* One sample is a luma byte, an interleaved UV pair, or one RGB pixel. */
static void render_thumb(u8 *pixels,u32 pitch,const u8 *stock,const struct thumb_crop *geometry,
                         u32 bytes,u32 shift,u8 black)
{
    const struct z72_aspect_crop *in=&geometry->input,*out=&geometry->output;
    u32 row_bytes=(THUMB_WIDTH>>shift)*bytes,columns=out->width>>shift;
    u32 dx=divide((u32)in->width<<16,out->width),dy=divide((u32)in->height<<16,out->height);
    for (u32 y=0;y<THUMB_HEIGHT;++y) {
        u8 *row=pixels+y*pitch;
        for (u32 x=0;x<row_bytes;++x) row[x]=black;
        if (y<out->top || y>=out->top+out->height) continue;
        u32 sy=in->top+(((y-out->top)*dy+dy/2u)>>16);
        const u8 *src=stock+sy*row_bytes+(in->left>>shift)*bytes;
        row+=(out->left>>shift)*bytes;
        for (u32 x=0;x<columns;++x) {
            u32 sx=(x*dx+dx/2u)>>16;
            for (u32 k=0;k<bytes;++k) row[x*bytes+k]=src[sx*bytes+k];
        }
    }
}

struct plane { u8 *pixels,*backup; u32 pitch; int cached; };

static void snapshot(const struct plane *p,u32 width,u32 height)
{
    if (p->cached) z72_slave_peer_invalidate(p->pixels,p->pitch*height);
    for (u32 y=0;y<height;++y) copy_row(p->backup+y*width,p->pixels+y*p->pitch,width);
}

static void restore(const struct plane *p,u32 width,u32 height)
{
    for (u32 y=0;y<height;++y) copy_row(p->pixels+y*p->pitch,p->backup+y*width,width);
    if (p->cached) z72_slave_peer_clean(p->pixels,p->pitch*height);
}

uint32_t z72_xpan_encode_preview(u32 address,u32 owner,u32 (*encode)(u32))
{
    struct z72_aspect_crop capture;
    u32 height=capture_crop(owner,&capture);
    if (!height || !context(address,0x30)) return encode(address);
    u32 *request=(void *)address;
    u32 output=WORD(owner+0x41c),previews=WORD(owner+0x418);
    if ((request[3]&255u) || request[10] || !context(request[11],0x60) ||
        !context(output,0x104) || !context(previews,0x68)) return encode(address);

    u32 destination=request[1],source=request[0],descriptor;
    switch (destination-output) {
    case 0x78: case 0xc8: descriptor=0x14; break;
    case 0x8c: case 0xdc: descriptor=0x30; break;
    case 0xa0: descriptor=0x4c; break;
    default: return encode(address);
    }
    if (source!=previews+descriptor) return encode(address);
    struct z72_xpan_nv16 image=*(const struct z72_xpan_nv16 *)source;
    u16 *dimensions=(void *)destination;
    u32 w=image.width,h=image.height;
    const int thumbnail=descriptor==0x4c;
    if (image.format!=1 || image.offset || image.extra || !w || w>1920u || (w&1u) || !h || h>1280u ||
        (thumbnail && (w!=THUMB_WIDTH || h!=THUMB_HEIGHT)) ||
        dimensions[1]!=w || dimensions[2]!=h ||
        image.pitch_y<w || image.pitch_uv<w || image.pitch_y>w+64u || image.pitch_uv>w+64u)
        return encode(address);

    struct z72_aspect_crop crop=project(&capture,height,w,h,4,8);
    u32 y_bytes=image.pitch_y*h,uv_bytes=image.pitch_uv*h;
    int y_cache=plane_cache(image.y,y_bytes),uv_cache=plane_cache(image.uv,uv_bytes);
    if (!crop.width || !crop.height || y_cache<0 || uv_cache<0 ||
        (image.y<image.uv+uv_bytes && image.uv<image.y+y_bytes)) return encode(address);

    /* Keep the original planes for the second file in RAW+JPEG. Moving the
     * crop to their aligned origins also handles narrow crops at any even x. */
    u8 *backup=backup_alloc(2u*w*h);
    if (!backup) return encode(address);
    struct plane y={(void *)image.y,backup,image.pitch_y,y_cache};
    struct plane uv={(void *)image.uv,backup+w*h,image.pitch_uv,uv_cache};
    snapshot(&y,w,h);
    snapshot(&uv,w,h);
    if (thumbnail) {
        const struct thumb_crop geometry=thumb_geometry(&capture,height);
        render_thumb(y.pixels,y.pitch,y.backup,&geometry,1,0,16);
        render_thumb(uv.pixels,uv.pitch,uv.backup,&geometry,2,1,128);
    } else {
        for (u32 row=0;row<crop.height;++row) {
            u32 offset=(row+crop.top)*w+crop.left;
            copy_row(y.pixels+row*y.pitch,y.backup+offset,crop.width);
            copy_row(uv.pixels+row*uv.pitch,uv.backup+offset,crop.width);
        }
        image.width=crop.width;
        image.height=crop.height;
        request[0]=(u32)&image;
    }
    if (y.cached) z72_slave_peer_clean(y.pixels,y_bytes);
    if (uv.cached) z72_slave_peer_clean(uv.pixels,uv_bytes);
    __asm__ volatile("dsb sy" ::: "memory");
    u32 result=encode(address);
    request[0]=source;
    if (!thumbnail && result && WORD(request[11])==1u && WORD(destination+0xc)) {
        dimensions[1]=image.width;
        dimensions[2]=image.height;
    }
    restore(&y,w,h);
    restore(&uv,w,h);
    __asm__ volatile("dsb sy" ::: "memory");
    ((void (*)(void *))FREE)(backup);
    return result;
}

#ifdef Z72_ISP_SLAVE_SERVICE
static u32 native_rgb(u32 request)
{
    return ((u32 (*)(u32))0x1012d4adu)(request);
}
#else
__attribute__((naked)) static u32 native_rgb(u32 request __attribute__((unused)))
{
    __asm__ volatile("push {r4,r5,r6,lr}\n ldr r4,[r0,#0xc]\n ldr.w pc,1f\n .balign 4\n 1: .word 0x102c527b");
}
#endif

static u32 rgb_preview(u32 request)
{
    struct z72_aspect_crop capture;
    u32 owner=context(request,0x10) ? WORD(request+0xc) : 0;
    u32 height=capture_crop(owner,&capture);
    u32 output=height ? WORD(owner+0x41c) : 0;
    if (!context(output,0x104) || WORD(output+0x2c)) return native_rgb(request);
    u32 result=native_rgb(request);
    const u16 *rgb=(const void *)(output+0xf0);
    if (WORD(owner+0x41c)!=output || WORD(output+0x2c)!=1 ||
        rgb[0]!=RGB_PITCH || rgb[3]!=THUMB_WIDTH || rgb[4]!=THUMB_HEIGHT) return result;
    u32 address=WORD(output+0x100),bytes=RGB_PITCH*THUMB_HEIGHT;
    int cached=plane_cache(address,bytes);
    if (cached<0) return result;
    u8 *backup=backup_alloc(bytes);
    if (!backup) return result;
    struct plane p={(void *)address,backup,RGB_PITCH,cached};
    snapshot(&p,RGB_PITCH,THUMB_HEIGHT);
    const struct thumb_crop geometry=thumb_geometry(&capture,height);
    render_thumb(p.pixels,p.pitch,backup,&geometry,3,0,0);
    if (cached) z72_slave_peer_clean(p.pixels,bytes);
    __asm__ volatile("dsb sy" ::: "memory");
    ((void (*)(void *))FREE)(backup);
    return result;
}

int z72_xpan_rgb_preview_install(void)
{
#ifdef Z72_ISP_SLAVE_SERVICE
    static const u32 slots[]={0xc1931cdcu,0xc1933eccu};
    for (u32 i=0;i<sizeof(slots)/sizeof(*slots);++i) {
        const u32 address=slots[i];
        if (WORD(address-12)!=0x1012d443u || WORD(address)!=0x1012d4adu ||
            WORD(address+4)!=1u || WORD(address+12)!=0x1012bba7u) return 0;
    }
    for (u32 i=0;i<sizeof(slots)/sizeof(*slots);++i) {
        volatile u32 *slot=(void *)slots[i];
        __atomic_store_n(slot,(u32)rgb_preview,__ATOMIC_RELEASE);
        z72_slave_peer_clean(slot,sizeof(*slot));
    }
    return 1;
#else
    static const struct z72_inline_site site={
        .site=0x102c5276u,.original=0x68c4b570u,.continuation=0x04f4f8d4u,.island=0x100ffbe0u
    };
    static enum z72_inline_result hook;
    if (hook==Z72_INLINE_BUSY) hook=z72_inline_replace_install(&site,(u32)rgb_preview);
    return hook==Z72_INLINE_READY;
#endif
}

#ifndef Z72_ISP_SLAVE_SERVICE
static u32 encode_nef_preview(u32 request)
{
    return z72_xpan_crop_jpeg(request,z72_native_jpeg_encode,(void *)0x102b3363u,
                             CONTEXT_BASE,CONTEXT_END,z72_xpan_capture_area());
}

int z72_xpan_nef_preview_install(void)
{
    /* The RAW-derived full-size JPEG is a separate optional NEF component. */
    static const struct z72_inline_site site={
        .site=0x102c7aa6u,.original=0xfc5cf7ebu,.continuation=0x141cf8d4u,.island=0x100ffbd8u
    };
    static enum z72_inline_result hook;
    if (hook==Z72_INLINE_BUSY) hook=z72_inline_call_install(&site,(u32)encode_nef_preview);
    return hook==Z72_INLINE_READY;
}
#endif
