/* SPDX-License-Identifier: MIT */
#ifndef Z72_MENU_FONT_H
#define Z72_MENU_FONT_H
#include "z72.h"

struct z72_menu_glyph {
    unsigned short character,bytes;
    z72_u32 address;
};

struct z72_menu_font {
    const struct z72_menu_glyph *glyphs; /* Sorted, including glyph zero. */
    z72_u32 count;
    const unsigned short *labels; /* Offsets from this feature's first menu label. */
    z72_u32 label_count;
};

int z72_menu_fonts_ready(void);
z72_u32 z72_menu_fonts_bytes(void);
void z72_menu_fonts_install(unsigned char *storage,unsigned char *styles);
/* A 24-pixel style for captions, or the menu default while the font tables are not installed. */
unsigned char z72_menu_small_style(void);
#endif
