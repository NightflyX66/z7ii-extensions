/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "setup_switch.h"

static const z72_u32 *choice_header;

void z72_setup_menu_publish_choice(const z72_u32 *header,const z72_u32 *callbacks)
{
    choice_header=header;
    setup_switch_publish_slot(header,callbacks);
}

static int setup_page_owned(const z72_u32 *header)
{
    return header && header==choice_header && Z72_SWITCH_WORD(ROTATION_PAGE)==2 &&
        Z72_SWITCH_WORD(ROTATION_PAGE+0x28)==(z72_u32)header;
}

static void setup_page_select(const z72_u32 *header,const z72_u32 *callbacks)
{
    choice_header=header;
    *(volatile unsigned short *)(ROTATION_PAGE+0x16)=0;
    *(volatile unsigned short *)(ROTATION_PAGE+0x18)=0;
    Z72_SWITCH_WORD(ROTATION_PAGE+0x10)=(z72_u32)callbacks;
    Z72_SWITCH_WORD(ROTATION_PAGE+0x28)=(z72_u32)header;
}

z72_u32 z72_setup_menu_show_child(const z72_u32 *previous,const z72_u32 *header,const z72_u32 *callbacks)
{
    if (!setup_page_owned(previous)) return 1;
    setup_page_select(header,callbacks);
    __asm__ volatile("dmb sy" ::: "memory");
    Z72_SWITCH_CALL(0x1063ab75u,void,z72_u32,z72_u32)(2,ROTATION_PAGE_ID);
    return 0;
}

z72_u32 z72_setup_menu_try_child(const z72_u32 *previous,const z72_u32 *header,const z72_u32 *callbacks)
{
    if (!setup_page_owned(previous)) return 1;
    const z72_u32 *old_callbacks=(const z72_u32 *)Z72_SWITCH_WORD(ROTATION_PAGE+0x10);
    volatile unsigned short *focus=(volatile unsigned short *)(ROTATION_PAGE+0x16);
    unsigned short row=focus[0],offset=focus[1];
    setup_page_select(header,callbacks);
    __asm__ volatile("dmb sy" ::: "memory");
    if (!Z72_SWITCH_CALL(0x1063a7a7u,z72_u32,z72_u32,z72_u32)(2,ROTATION_PAGE_ID)) {
        setup_page_select(previous,old_callbacks);
        focus[0]=row;
        focus[1]=offset;
        return 1;
    }
    Z72_SWITCH_CALL(0x10635a8bu,void,z72_u32,z72_u32,z72_u32)(0x106355a1u,3,7);
    return 0;
}

int z72_setup_menu_can_open(void)
{
    return !Z72_SWITCH_WORD(ROTATION_PAGE+0x24) && setup_page_owned(choice_header);
}

z72_u32 z72_setup_menu_open(const z72_u32 *header,const z72_u32 *callbacks)
{
    if (Z72_SWITCH_WORD(ROTATION_PAGE+0x24)) return 1;
    return z72_setup_menu_try_child(choice_header,header,callbacks);
}
