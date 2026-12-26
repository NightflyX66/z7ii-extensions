/* SPDX-License-Identifier: MIT */
#ifndef Z72_MENU_INPUT_H
#define Z72_MENU_INPUT_H

#include "z72.h"

typedef z72_u32 (*z72_menu_input_fn)(z72_u32,z72_u32,z72_u32,z72_u32);

/* Only the feature owning the current menu receives its GuiMnu input. */
struct z72_menu_input_client {
    int (*active)(void);
    int (*consume)(z72_u32 event,z72_u32 message);
    void (*after)(void);
    z72_u32 (*route)(z72_u32 event,z72_u32 message,z72_u32 c,z72_u32 d,z72_menu_input_fn native);
};

int z72_menu_input_prepare(void);
void z72_menu_input_install(void);
void z72_menu_input_wake(void);
/* Call from GuiMnu. The shared timer has at most one pending owner. */
int z72_menu_timer_schedule(z72_u32 delay,void (*callback)(void));
void z72_menu_timer_cancel(void (*callback)(void));

#endif
