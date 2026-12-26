/* SPDX-License-Identifier: MIT */
#include "inline_call.h"
#include "aspect.h"

typedef z72_u32 u32;
typedef unsigned short u16;
typedef unsigned char u8;

enum {
    JPEG_DCF_TYPE=0, NEF_DCF_TYPE=1, DCF_TYPE_MASK=15,
    FULL_PREVIEW=1, SMALL_PREVIEW=4, LARGE_PREVIEW=5,
    IMAGE_SIZE=0x398, PREVIEW_SIZE=0x39c,
    DECODE_RECORDS=6, DECODE_WORDS=6
};

static u32 installing,ready;
static enum z72_inline_result size_hook,decode_hook;

__attribute__((naked)) static u32 native_size(u8 *file __attribute__((unused)))
{
    __asm__ volatile("push.w {r2-r8,r9,r10,lr}\n ldr.w pc,1f\n .balign 4\n 1: .word 0x1055f0bb");
}

__attribute__((naked)) static u32 native_decode(u8 *file __attribute__((unused)))
{
    __asm__ volatile("push.w {r4-r8,lr}\n ldr.w pc,1f\n .balign 4\n 1: .word 0x1056587b");
}

static int ram(const void *p,u32 bytes)
{
    const u32 address=(u32)p;
    return address>=0xb0000000u && address<=0xc0000000u-bytes && !(address&3u);
}

static int cropped_full_size(const u16 image[2])
{
    static const u16 stock_heights[]={Z72_XPAN_FX_HEIGHT,Z72_XPAN_WIDE_HEIGHT};
    for (u32 i=0;i<sizeof(stock_heights)/sizeof(*stock_heights);++i) {
        for (u32 area=1;area<Z72_VIEW_COUNT;++area) {
            struct z72_aspect_crop window;
            if (z72_aspect_crop(area,Z72_XPAN_SOURCE_WIDTH,stock_heights[i],&window) &&
                (window.top || window.left) && image[0]==window.width && image[1]==window.height)
                return 1;
        }
    }
    return 0;
}

static u8 *playback_photo_size(const u8 *file)
{
    if (!__atomic_load_n(&ready,__ATOMIC_ACQUIRE) || !ram(file,0x28) || file[0x24]) return 0;
    const u32 id=*(const u32 *)file;
    if (!id || (id&DCF_TYPE_MASK)>NEF_DCF_TYPE || file[4]>2u) return 0;
    u8 *size=*(u8 *const *)(file+0xc);
    if (!ram(size,PREVIEW_SIZE+4)) return 0;
    if (file[4]!=JPEG_DCF_TYPE || cropped_full_size((const u16 *)(size+IMAGE_SIZE))) return size;
    return 0;
}

static int preview_size(const u8 *file,u32 stream,u16 size[2])
{
    u32 (*query)(u32,u32,u32,u16 *)=(void *)0x1055dd59u;
    if (query(stream,file[4],*(const u32 *)file,size)) return 0;
    if (stream==FULL_PREVIEW) return cropped_full_size(size);
    return size[0] && size[1] &&
        size[0]<=(stream==SMALL_PREVIEW ? 640u : 1920u) &&
        size[1]<=(stream==SMALL_PREVIEW ? 480u : 1080u);
}

static u32 playback_size(u8 *file)
{
    const u32 result=native_size(file);
    u8 *size=playback_photo_size(file);
    if (!size) return result;
    const u32 request=*(const u16 *)(file+6);
    if (request>2 || (!request && file[4]==JPEG_DCF_TYPE)) return result;
    /* Playback ordinarily infers previews from a fixed aspect table. */
    u16 actual[2]={0};
    if (preview_size(file,request ? request+3u : FULL_PREVIEW,actual)) {
        u16 *expected=(u16 *)(size+(request ? PREVIEW_SIZE : IMAGE_SIZE));
        expected[0]=actual[0];
        expected[1]=actual[1];
    }
    return result;
}

static u32 playback_decode(u8 *file)
{
    const u32 result=native_decode(file);
    if (!playback_photo_size(file)) return result;
    u32 (*records)[DECODE_WORDS]=*(u32 (**)[DECODE_WORDS])(file+0x1c);
    if (!ram(records,DECODE_RECORDS*sizeof(*records))) return result;
    for (u32 i=0;i<DECODE_RECORDS;++i) {
        const u32 stream=(u8)records[i][0];
        if (records[i][1]!=1 || (stream!=SMALL_PREVIEW && stream!=LARGE_PREVIEW &&
            (stream!=FULL_PREVIEW || file[4]==JPEG_DCF_TYPE))) continue;
        u16 actual[2]={0};
        if (preview_size(file,stream,actual)) {
            records[i][2]=actual[0];
            records[i][3]=actual[1];
        }
    }
    return result;
}

int z72_xpan_jpeg_playback_ready(void)
{
    static const struct z72_inline_site size_site={
        .site=0x1055f0b6u,.original=0x47fce92du,.continuation=0x46042500u,.island=0x100ffd38u
    };
    static const struct z72_inline_site decode_site={
        .site=0x10565876u,.original=0x41f0e92du,.continuation=0x4604b086u,.island=0x100ffd40u
    };
    if (__atomic_load_n(&ready,__ATOMIC_ACQUIRE)) return 1;
    if (__atomic_exchange_n(&installing,1,__ATOMIC_ACQUIRE)) return 0;
    if (size_hook==Z72_INLINE_BUSY)
        size_hook=z72_inline_entry_install(&size_site,(u32)playback_size);
    if (size_hook==Z72_INLINE_READY && decode_hook==Z72_INLINE_BUSY)
        decode_hook=z72_inline_entry_install(&decode_site,(u32)playback_decode);
    const int installed=size_hook==Z72_INLINE_READY && decode_hook==Z72_INLINE_READY;
    if (installed) __atomic_store_n(&ready,1,__ATOMIC_RELEASE);
    __atomic_store_n(&installing,0,__ATOMIC_RELEASE);
    return installed;
}
