/* SPDX-License-Identifier: MIT */
#ifndef Z72_STAMP_COLOR_PICKER_H
#define Z72_STAMP_COLOR_PICKER_H

#include "features.h"

struct z72_menu_page z72_stamp_color_picker_prepare(z72_u32 title,z72_u32 red,
    z72_u32 green,z72_u32 blue,z72_u32 hint,z72_u32 (*finish)(z72_u32 rgb,int save));
void z72_stamp_color_picker_begin(z72_u32 rgb);
void z72_stamp_rgb_text(z72_u32 rgb,char text[8]);

#endif
