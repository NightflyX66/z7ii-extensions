/* SPDX-License-Identifier: MIT */
#ifndef Z72_I_MENU_H
#define Z72_I_MENU_H
#include "z72.h"
struct z72_i_menu_client {
    z72_u32 (*input)(z72_u32 key);
    z72_u32 (*event)(z72_u32 event);
};
enum z72_photo_i_phase {
    Z72_PHOTO_I_OPENED, Z72_PHOTO_I_CLOSING, Z72_PHOTO_I_UPDATED, Z72_PHOTO_I_INPUT_DONE
};
struct z72_photo_i_client {
    int (*consume_input)(z72_u32 key,z72_u32 *result);
    void (*notify)(enum z72_photo_i_phase phase);
    /* The layout's key mapping runs before any Picture Control consumer. */
    z72_u32 (*map_picture_key)(z72_u32 key);
    int (*consume_picture_key)(z72_u32 key);
    /* Native direction order is up, down, right, left. */
    z72_u32 (*map_setting_direction)(z72_u32 direction);
};
#define Z72_I_NATIVE_INPUT ((z72_u32 (*)(z72_u32))0x105c1639u)
#define Z72_I_NATIVE_EVENT ((z72_u32 (*)(z72_u32))0x105c1eb1u)
#define Z72_PICTURE_NATIVE_KEY ((void (*)(z72_u32))0x105915bbu)
int z72_i_menu_prepare(void);
void z72_i_menu_publish(void);
z72_u32 z72_photo_i_setting_direction(z72_u32 direction);
void z72_i_menu_request_update(void);
int z72_i_rebuild_allowed(void);
void z72_i_menu_rebuild(void);
void z72_movie_i_refresh_root(void);
#endif
