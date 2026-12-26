/* SPDX-License-Identifier: MIT */
#ifndef Z72_XPAN_JPEG_CROP_H
#define Z72_XPAN_JPEG_CROP_H

#include "aspect.h"

struct z72_xpan_nv16 {
    uint8_t format,reserved;
    uint16_t pitch_y,pitch_uv,padding[2],width,height,offset;
    uint32_t extra,y,uv;
};
_Static_assert(sizeof(struct z72_xpan_nv16)==0x1c,"Native JPEG input descriptor");

static inline int z72_xpan_jpeg_ram(uint32_t address,uint32_t bytes,uint32_t first,uint32_t end)
{
    return !(address&3u) && address>=first && address<=end-bytes;
}

typedef uint32_t (*z72_jpeg_encoder)(uint32_t request,void *context);

static inline uint32_t z72_native_jpeg_encode(uint32_t request,void *context)
{
    return ((uint32_t (*)(uint32_t))context)(request);
}

/* The two full-JPEG callers use a synchronous stack request. The encoder
 * copies the surface into its work request and updates the native result
 * and destination objects before it returns. */
static inline uint32_t z72_xpan_crop_jpeg(uint32_t address,z72_jpeg_encoder encode,void *context,
                                         uint32_t first,uint32_t end,uint32_t area)
{
    if (!area || !z72_xpan_jpeg_ram(address,0x30,first,end)) return encode(address,context);
    uint32_t *request=(void *)address;
    const uint32_t source=request[0],destination=request[1],result=request[11];
    if ((request[3]&255u) || request[10] ||
        !z72_xpan_jpeg_ram(source,sizeof(struct z72_xpan_nv16),first,end) ||
        !z72_xpan_jpeg_ram(destination,0x10,first,end) ||
        !z72_xpan_jpeg_ram(result,0x60,first,end)) return encode(address,context);

    struct z72_xpan_nv16 crop=*(const struct z72_xpan_nv16 *)source;
    volatile uint16_t *dimensions=(volatile uint16_t *)destination;
    struct z72_aspect_crop window;
    if (crop.format!=1 || crop.offset || crop.extra ||
        !z72_aspect_crop(area,crop.width,crop.height,&window) || (!window.left && !window.top) ||
        dimensions[1]!=crop.width || dimensions[2]!=crop.height ||
        crop.pitch_y<crop.width || crop.pitch_uv<crop.width ||
        crop.pitch_y>crop.width+64u || crop.pitch_uv>crop.width+64u ||
        ((crop.y|crop.uv|crop.pitch_y|crop.pitch_uv)&63u) ||
        !crop.y || !crop.uv || crop.y>UINT32_MAX-crop.pitch_y*crop.height ||
        crop.uv>UINT32_MAX-crop.pitch_uv*crop.height) return encode(address,context);

    crop.y+=window.top*crop.pitch_y+window.left;
    crop.uv+=window.top*crop.pitch_uv+window.left;
    crop.width=window.width;
    crop.height=window.height;
    request[0]=(uint32_t)&crop;
    const uint32_t success=encode(address,context);
    request[0]=source;
    if (success && *(const volatile uint32_t *)result==1u &&
        ((const volatile uint32_t *)destination)[3]) {
        dimensions[1]=crop.width;
        dimensions[2]=crop.height;
    }
    return success;
}

int z72_xpan_slave_prepare(void);
uint32_t z72_xpan_slave_encode(uint32_t request,uint32_t a,uint32_t b,uint32_t c);
uint32_t z72_xpan_slave_crop_area(void);

#endif
