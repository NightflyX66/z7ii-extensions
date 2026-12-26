/* SPDX-License-Identifier: MIT */
/* cc -std=c11 -Iextensions/sdk/abi -Iextensions/sdk/display extensions/tests/lcd_hold.c */
#include <assert.h>
#include "../plugins/lcd_hold/lcd_hold.h"

enum { PLAY=1u<<LCD_PLAYBACK, MENU=1u<<LCD_MENUS, BOTH=PLAY|MENU };

static unsigned lcd(unsigned flags,unsigned menu,unsigned playback)
{
    return lcd_hold_mode(flags,LCD_AUTOMATIC,LCD_AUTOMATIC,Z72_LCD_OUTPUT,menu,playback,0);
}

int main(void)
{
    for (unsigned state=1;state<=3;++state) {
        assert(lcd(0,state,0)==LCD_AUTOMATIC);
        assert(lcd(0,0,state)==LCD_AUTOMATIC);
        assert(lcd(PLAY,0,state)==LCD_MONITOR_ONLY);
        assert(lcd(MENU,0,state)==LCD_AUTOMATIC);
        assert(lcd(MENU,state,0)==LCD_MONITOR_ONLY);
        assert(lcd(PLAY,state,0)==LCD_AUTOMATIC);
        /* Opening MENU over playback follows only the menu switch. */
        assert(lcd(PLAY,state,1)==LCD_AUTOMATIC);
        assert(lcd(MENU,state,1)==LCD_MONITOR_ONLY);
        assert(lcd(BOTH,state,1)==LCD_MONITOR_ONLY);
        assert(lcd_hold_mode(BOTH,0,0,Z72_LCD_OUTPUT,0,state,LCD_IMAGE_REVIEW)==LCD_AUTOMATIC);
    }

    /* Live view, the i menu, and task shutdown. */
    assert(lcd(BOTH,0,0)==LCD_AUTOMATIC);
    assert(lcd(BOTH,4,4)==LCD_AUTOMATIC);
    for (unsigned output=0;output<8;++output) {
        if (output==Z72_LCD_OUTPUT) continue;
        assert(lcd_hold_mode(BOTH,0,0,output,0,1,0)==LCD_AUTOMATIC);
        assert(lcd_hold_mode(BOTH,0,0,output,1,0,0)==LCD_AUTOMATIC);
    }
    /* Respect both manual monitor modes and temporary firmware overrides. */
    for (unsigned mode=1;mode<=5;++mode) {
        assert(lcd_hold_mode(BOTH,mode,0,Z72_LCD_OUTPUT,1,0,0)==mode);
        assert(lcd_hold_mode(BOTH,mode,mode,Z72_LCD_OUTPUT,0,1,0)==mode);
        assert(lcd_hold_mode(BOTH,0,mode,Z72_LCD_OUTPUT,0,1,0)==LCD_AUTOMATIC);
    }
    return 0;
}
