/* SPDX-License-Identifier: MIT */
#include "playback_menu.h"
#include "feature_labels.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum { ROOT=0xb1853984u, PAGE=0xb2bb7524u, STOCK_ROWS=11u, AFTER_ROTATE_TALL=8u };
static struct z72_menu_storage playback_menu;
static u32 added_count;

static struct z72_menu_page bind_rows(enum z72_menu_group group,const struct z72_menu_row *added,
                                      u32 count,u32 start,u32 ordinal,z72_open_setup_choice open)
{
    for (u32 i=0;i<count;++i) {
        u32 row=start+i;
        z72_menu_prepare_row(&playback_menu,row,ordinal+i,added[i].callback,added[i].value);
        u32 *item=playback_menu.rows[row];
        item[1]=item[2]=0xffff;
        item[3]=0;
        item[6]=(group==Z72_PLAYBACK_TOP_GROUP ? 0x2e3fu : 0x2e3cu)-i;
    }
    return z72_features_menu_bind(group,playback_menu.rows,playback_menu.maps,Z72_MENU_EVENTS,
                                  start,Z72_FIRST_FEATURE_LABEL,open);
}

int z72_playback_menu_prepare(z72_open_setup_choice open,struct z72_menu_page *first)
{
    struct z72_menu_row added[Z72_FEATURE_COUNT];
    u32 top=z72_features_menu_rows(Z72_PLAYBACK_TOP_GROUP,added);
    u32 middle=z72_features_menu_rows(Z72_PLAYBACK_GROUP,added+top);
    added_count=top+middle;
    if (!added_count) return 1;
    if (added_count>Z72_MENU_EXTRA_ROWS) return 0;
    const u32 *header=(const u32 *)ROOT,*maps=(const u32 *)0x117c3464u;
    const u32 (*rows)[7]=(const u32 (*)[7])0x117bae48u;
    if (header[0]!=0x1002u || header[3]!=(u32)rows || header[4]!=(u32)maps || header[5]!=0x8000bu ||
        rows[AFTER_ROTATE_TALL-1][0]!=0x178u || Z72_SWITCH_WORD(PAGE)!=0x00120002u ||
        Z72_SWITCH_WORD(PAGE+0x28)!=ROOT || Z72_SWITCH_WORD(PAGE+4)!=Z72_SWITCH_WORD(SETUP_PAGE+4) ||
        Z72_SWITCH_WORD(0x1180b848u+16*(Z72_MENU_EVENTS-1))!=0x31au) return 0;
    for (u32 i=0;i<STOCK_ROWS;++i) {
        const u32 dest=top+i+(i>=AFTER_ROTATE_TALL ? middle : 0u);
        for (u32 k=0;k<7;++k) playback_menu.rows[dest][k]=rows[i][k];
        playback_menu.maps[dest]=maps[i];
    }
    if (top) *first=bind_rows(Z72_PLAYBACK_TOP_GROUP,added,top,0,0,open);
    if (middle) {
        struct z72_menu_page page=bind_rows(Z72_PLAYBACK_GROUP,added+top,middle,top+AFTER_ROTATE_TALL,top,open);
        if (!first->header) *first=page;
    }
    return 1;
}

void z72_playback_menu_publish(void)
{
    if (!added_count) return;
    Z72_SWITCH_WORD(ROOT+12)=(u32)playback_menu.rows;
    Z72_SWITCH_WORD(ROOT+16)=(u32)playback_menu.maps;
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_WORD(ROOT+20)=0x80000u+STOCK_ROWS+added_count;
}

void z72_playback_switch_status(u32 *cell,u32 row,u32 enabled)
{
    setup_switch_update_status(PAGE,cell,row,enabled);
}
