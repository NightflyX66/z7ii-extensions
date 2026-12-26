/* SPDX-License-Identifier: MIT */
#include "playback_i.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum {
    HEADER=0xb1856c24u, PAGE=0xb2bc4720u, STOCK_ROWS=14, EVENTS=42,
    EMPTY_HEADER=0xb1856c0cu, EMPTY_PAGE=0xb2bc46f4u, EMPTY_EVENTS=11,
    CHOICE=0xb2bc3f64u, MAX_ROWS=STOCK_ROWS+8
};
static u32 rows[MAX_ROWS][7],maps[MAX_ROWS],events[MAX_ROWS][EVENTS][4],row_count;
static u32 empty_events[EMPTY_EVENTS+1][4],empty_map;
static struct z72_menu_page current;

static void copy(void *dst,const void *src,u32 bytes)
{
    Z72_SWITCH_CALL(0x10360facu,void,void *,const void *,u32)(dst,src,bytes);
}

z72_u32 z72_playback_i_choice_address(void) { return CHOICE; }

int z72_playback_i_active(void)
{
    return Z72_SWITCH_CALL(0x1063c2b3u,u32,void)()==PAGE;
}

u32 z72_playback_i_close(u32 a,u32 b,u32 c,u32 d)
{
    u32 result=Z72_SWITCH_CALL(0x10723aebu,u32,u32,u32,u32,u32)(a,b,c,d);
    if (!z72_playback_i_active()) {
        int refresh=0;
        for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
            const struct z72_playback_i_menu *m=z72_feature_registry[i]->playback_i;
            if (m && m->take_refresh) refresh|=m->take_refresh();
        }
        if (refresh) Z72_SWITCH_CALL(0x10722e83u,void,void)();
    }
    return result;
}

static int choice_owned(void)
{
    return Z72_SWITCH_WORD(CHOICE)==3 && Z72_SWITCH_WORD(CHOICE+0x28)==(u32)current.header &&
        Z72_SWITCH_CALL(0x1061daafu,u32,u32,u32)(3,0)==CHOICE;
}

static void select_choice(struct z72_menu_page page,unsigned short row,unsigned short offset)
{
    *(volatile unsigned short *)(CHOICE+0x16)=row;
    *(volatile unsigned short *)(CHOICE+0x18)=offset;
    current=page;
    Z72_SWITCH_WORD(CHOICE+0x10)=(u32)page.callbacks;
    Z72_SWITCH_WORD(CHOICE+0x28)=(u32)page.header;
    __asm__ volatile("dmb sy" ::: "memory");
}

u32 z72_playback_i_open(struct z72_menu_page page)
{
    if (!choice_owned()) return 1;
    select_choice(page,0,0);
    Z72_SWITCH_CALL(0x1063ab75u,void,u32,u32)(3,0);
    return 0;
}

u32 z72_playback_i_refresh(struct z72_menu_page page)
{
    if (!choice_owned() || Z72_SWITCH_CALL(0x1063c2b3u,u32,void)()!=CHOICE) return 1;
    const struct z72_menu_page previous=current;
    const unsigned short row=*(const volatile unsigned short *)(CHOICE+0x16);
    const unsigned short offset=*(const volatile unsigned short *)(CHOICE+0x18);
    select_choice(page,0,0);
    if (!Z72_SWITCH_CALL(0x1063a7a7u,u32,u32,u32)(3,0)) {
        select_choice(previous,row,offset);
        return 1;
    }
    Z72_SWITCH_CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
    return 0;
}

void z72_playback_i_back(int empty)
{
    u32 row=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_playback_i_menu *m=z72_feature_registry[i]->playback_i;
        if (!m) continue;
        for (u32 n=0;n<m->count;++n,++row)
            if (m->rows[n].status) rows[row][5]=m->rows[n].status();
    }
    Z72_SWITCH_CALL(0x1063ab75u,void,u32,u32)(3,empty ? 0x2cu : 0x2du);
}

static int prepare_row(u32 dest,u32 source,const struct z72_playback_i_row *extra)
{
    const u32 *stock=(const u32 *)HEADER;
    copy(rows[dest],(const void *)(stock[3]+source*sizeof(rows[0])),sizeof(rows[0]));
    if (extra) {
        rows[dest][0]=extra->text;
        rows[dest][6]=extra->id;
        if (extra->status) {
            rows[dest][4]=0x1001;
            rows[dest][5]=extra->status();
        }
    }
    const u32 *map=(const u32 *)Z72_SWITCH_WORD(stock[4]+4*source);
    maps[dest]=(u32)events[dest];
    for (u32 i=0;i<EVENTS;++i) {
        u32 *event=events[dest][i];
        copy(event,map+i*4,16);
        if (event[1]==0x10723aebu) event[1]=(u32)z72_playback_i_close;
        if (extra && (event[0]==0x257 || event[0]==0x25c || event[0]==0x27d)) {
            event[1]=(u32)extra->open; event[2]=0; event[3]=0x4a;
        }
        if (event[0]==0x31a) return 1;
    }
    return 0;
}

int z72_playback_i_prepare(void)
{
    u32 extra=0;
    z72_menu_callback empty=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_playback_i_menu *m=z72_feature_registry[i]->playback_i;
        if (!m) continue;
        extra+=m->count;
        if (m->empty_action) {
            if (empty) return 0;
            empty=m->empty_action;
        }
        if (!current.header && m->first_page) current=m->first_page();
    }
    if (!extra) return 1;
    const u32 *h=(const u32 *)HEADER;
    if (extra>MAX_ROWS-STOCK_ROWS || h[0]!=0x800u || h[3]!=0x11896980u ||
        h[4]!=0x118aba44u || h[5]!=0x7000eu ||
        Z72_SWITCH_WORD(PAGE)!=0x002d0003u || Z72_SWITCH_WORD(PAGE+0x28)!=HEADER ||
        Z72_SWITCH_WORD(0x1075334cu)!=CHOICE) return 0;
    for (u32 i=0;i<11;++i) if (Z72_SWITCH_WORD(CHOICE+i*4)) return 0;
    u32 dest=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_playback_i_menu *m=z72_feature_registry[i]->playback_i;
        if (m) for (u32 n=0;n<m->count;++n)
            if (!prepare_row(dest++,1,&m->rows[n])) return 0;
    }
    for (u32 i=0;i<STOCK_ROWS;++i) if (!prepare_row(dest++,i,0)) return 0;
    row_count=dest;
    if (empty) {
        if (Z72_SWITCH_WORD(EMPTY_PAGE)!=0x002c0003u || Z72_SWITCH_WORD(EMPTY_PAGE+0x28)!=EMPTY_HEADER ||
            Z72_SWITCH_WORD(EMPTY_HEADER+16)!=0x118aba40u ||
            Z72_SWITCH_WORD(0x1189ea34u+(EMPTY_EVENTS-1)*16)!=0x31au) return 0;
        copy(empty_events,(const void *)0x1189ea34u,EMPTY_EVENTS*16);
        copy(empty_events[EMPTY_EVENTS],empty_events[EMPTY_EVENTS-1],16);
        u32 *event=empty_events[EMPTY_EVENTS-1];
        event[0]=0x252; event[1]=(u32)empty; event[2]=0; event[3]=0x4a;
        empty_map=(u32)empty_events;
    }
    return 1;
}

void z72_playback_i_publish(void)
{
    if (!row_count) return;
    if (current.header) {
        Z72_SWITCH_WORD(CHOICE+0x10)=(u32)current.callbacks;
        Z72_SWITCH_WORD(CHOICE+0x28)=(u32)current.header;
        __asm__ volatile("dmb sy" ::: "memory");
        Z72_SWITCH_WORD(CHOICE)=3;
    }
    Z72_SWITCH_WORD(HEADER+12)=(u32)rows;
    Z72_SWITCH_WORD(HEADER+16)=(u32)maps;
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_WORD(HEADER+20)=0x70000u+row_count;
    if (empty_map) Z72_SWITCH_WORD(EMPTY_HEADER+16)=(u32)&empty_map;
}
