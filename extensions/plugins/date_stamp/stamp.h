/* SPDX-License-Identifier: MIT */
#ifndef Z72_DATE_STAMP_H
#define Z72_DATE_STAMP_H

#include <stdint.h>

enum { STAMP_OFF, STAMP_DATE, STAMP_DATE_TIME, STAMP_MINIMAL, STAMP_RECORD,
       STAMP_CUSTOM, STAMP_CHOICES };
enum { STAMP_SEGMENTS, STAMP_MONO };
enum { STAMP_YEAR=1, STAMP_YEAR_SHORT, STAMP_MONTH, STAMP_DAY,
       STAMP_HOUR, STAMP_MINUTE, STAMP_SECOND };
enum { STAMP_FORMAT_BYTES=32 };

struct stamp_style {
    _Alignas(4) char format[STAMP_FORMAT_BYTES];
    uint8_t size,margin,opacity,horizontal,vertical,font,glow,enabled;
    uint8_t y,cb,cr;
};

/* The settings writer owns this cache line. Publish an odd generation before
 * changing its payload and an even generation after the complete snapshot. */
struct stamp_channel {
    _Alignas(64) uint32_t payload[12];
    uint32_t generation;
};
_Static_assert(sizeof(struct stamp_style)<=sizeof(((struct stamp_channel *)0)->payload),
               "Date stamp style must fit its published payload");

void z72_stamp_publish(struct stamp_channel *channel,const struct stamp_style *style,int remote);
int z72_stamp_snapshot(const struct stamp_channel *channel,struct stamp_style *style,int remote);
int z72_stamp_parse(char *text,struct stamp_style *out,uint32_t *rgb);
uint32_t z72_stamp_preset(unsigned choice,struct stamp_style *style);
void z72_stamp_set_color(struct stamp_style *style,uint32_t rgb);

struct stamp_jpeg {
    uint32_t encoder,owner;
    struct stamp_style style;
};

uint32_t z72_stamp_encode(uint32_t request,void *context);
uint32_t z72_stamp_encode_previews(uint32_t request,uint32_t (*native)(uint32_t),
                                   const struct stamp_style *style);
int z72_stamp_master_preview_install(void);
int z72_stamp_master_snapshot(struct stamp_style *style);
int z72_stamp_remote_ready(void);
void z72_stamp_remote_publish(const struct stamp_style *style);
int z72_stamp_slave_snapshot(struct stamp_style *style);
#endif
