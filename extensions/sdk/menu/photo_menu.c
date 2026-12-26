/* SPDX-License-Identifier: MIT */
#include "photo_menu.h"
#include "feature_labels.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum {
    HEADER=0xb18556dcu, PAGE=0xb2bb7e14u, STOCK_ROWS=36, EXTRA_ROWS=32, EVENTS=107,
    LAST_MAP=0x118707f4u, FIRST_ID=0x3320u
};

static struct {
    u32 rows[STOCK_ROWS+EXTRA_ROWS][7],maps[STOCK_ROWS+EXTRA_ROWS];
    u32 events[EXTRA_ROWS][EVENTS+Z72_HELP_EXTRA_EVENTS][4],added;
} photo;

static void copy(void *dst,const void *src,u32 bytes)
{
    Z72_SWITCH_CALL(0x10360facu,void,void *,const void *,u32)(dst,src,bytes);
}

int z72_photo_menu_prepare(z72_open_setup_choice open,struct z72_menu_page *first)
{
    struct z72_menu_row added[Z72_FEATURE_COUNT];
    photo.added=z72_features_menu_rows(Z72_PHOTO_GROUP,added);
    if (!photo.added) return 1;
    if (photo.added>EXTRA_ROWS) return 0;

    const u32 *h=(const u32 *)HEADER;
    if (Z72_SWITCH_WORD(PAGE)!=0x00460002u || Z72_SWITCH_WORD(PAGE+0x28)!=HEADER ||
        Z72_SWITCH_WORD(PAGE+4)!=Z72_SWITCH_WORD(SETUP_PAGE+4) ||
        h[0]!=0x1003u || h[1]!=0x1187c3d0u || h[3]!=0x11820628u ||
        h[4]!=0x11872874u || h[5]!=0x80024u) return 0;
    const u32 (*rows)[7]=(const u32 (*)[7])h[3];
    const u32 *maps=(const u32 *)h[4];
    if (rows[STOCK_ROWS-1][0]!=0x669u || maps[STOCK_ROWS-1]!=LAST_MAP ||
        Z72_SWITCH_WORD(LAST_MAP+(EVENTS-1)*16u)!=0x31au) return 0;

    /* Append after Silent photography to preserve all stock row indices. */
    copy(photo.rows,rows,STOCK_ROWS*sizeof(*rows));
    copy(photo.maps,maps,STOCK_ROWS*sizeof(*maps));
    for (u32 i=0;i<photo.added;++i) {
        const u32 row=STOCK_ROWS+i;
        copy(photo.rows[row],rows[STOCK_ROWS-1],sizeof(*rows));
        photo.rows[row][5]=added[i].value;
        photo.rows[row][6]=FIRST_ID+i;
        photo.maps[row]=(u32)photo.events[i];
        copy(photo.events[i],(const void *)LAST_MAP,EVENTS*sizeof(photo.events[i][0]));
        for (u32 n=0;n<EVENTS;++n) {
            u32 *event=photo.events[i][n];
            if (event[0]==0x257 || event[0]==0x25c || event[0]==0x270 || event[0]==0x27d) {
                event[1]=(u32)added[i].callback;
                event[2]=0;
                event[3]=0x430;
            }
        }
    }
    struct z72_menu_page entry=z72_features_menu_bind(Z72_PHOTO_GROUP,photo.rows,photo.maps,EVENTS,STOCK_ROWS,
                                                    Z72_FIRST_FEATURE_LABEL,open);
    if (!first->header) *first=entry;
    return 1;
}

void z72_photo_menu_publish(void)
{
    if (!photo.added) return;
    Z72_SWITCH_WORD(HEADER+12)=(u32)photo.rows;
    Z72_SWITCH_WORD(HEADER+16)=(u32)photo.maps;
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_WORD(HEADER+20)=0x80000u+STOCK_ROWS+photo.added;
}

void z72_photo_menu_refresh_status(const struct z72_feature_setup *setup)
{
    u32 row=STOCK_ROWS;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature_setup *s=z72_feature_visible_menu(i);
        if (!s || s->group!=Z72_PHOTO_GROUP) continue;
        if (s==setup) {
            u32 *item=photo.rows[row];
            u32 value;
            if ((item[4]&8u) && s->value_text_slot) {
                value=s->value_text_slot();
                if (!value) return;
            } else value=s->value();
            setup_set_row_status(PAGE,&item[5],row,value);
            return;
        }
        ++row;
    }
}
