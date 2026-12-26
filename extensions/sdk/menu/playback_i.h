/* SPDX-License-Identifier: MIT */
#ifndef Z72_PLAYBACK_I_H
#define Z72_PLAYBACK_I_H
#include "features.h"

struct z72_playback_i_row {
    z72_u32 text,id;
    z72_menu_callback open;
    z72_u32 (*status)(void);
};
struct z72_playback_i_menu {
    const struct z72_playback_i_row *rows;
    z72_u32 count;
    struct z72_menu_page (*first_page)(void);
    z72_menu_callback empty_action;
    int (*take_refresh)(void);
};
int z72_playback_i_prepare(void);
void z72_playback_i_publish(void);
int z72_playback_i_active(void);
z72_u32 z72_playback_i_choice_address(void);
z72_u32 z72_playback_i_open(struct z72_menu_page page);
z72_u32 z72_playback_i_refresh(struct z72_menu_page page);
void z72_playback_i_back(int empty);
__attribute__((visibility("hidden"))) z72_u32 z72_playback_i_close(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d);
#endif
