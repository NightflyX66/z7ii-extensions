/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_GRID_H
#define Z72_PHOTO_GRID_H

#include "z72.h"

struct z72_photo_grid_edit { z72_u32 id,selected; };

struct z72_photo_grid_client {
    struct z72_photo_grid_edit *marks;
    z72_u32 limit,title,count,resume_image;
    int (*selectable)(z72_u32 id);
    z72_u32 (*marked)(z72_u32 id);
    z72_u32 (*pending)(void);
    int (*apply)(const struct z72_photo_grid_edit *marks,z72_u32 count);
    z72_u32 (*done)(int confirmed,int full);
};

void z72_photo_grid_prepare(void);
int z72_photo_grid_open(struct z72_photo_grid_client *client,z72_u32 formats,int filtered);
int z72_photo_grid_owns(z72_u32 header,const struct z72_photo_grid_client *client);
void z72_photo_grid_leave(void);

int z72_photo_grid_filter_begin(z72_u32 formats);
void z72_photo_grid_filter_end(void);
extern __attribute__((visibility("hidden"))) const struct z72_playback_client z72_photo_grid_catalog;
extern __attribute__((visibility("hidden"))) const struct z72_menu_input_client z72_photo_grid_input;

#endif
