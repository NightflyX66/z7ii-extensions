/* SPDX-License-Identifier: MIT */
#ifndef Z72_FEATURE_LABELS_H
#define Z72_FEATURE_LABELS_H
#include "z72.h"
/* The last factory string uses offsets[Z72_FACTORY_LABEL_COUNT] as its end. */
#define Z72_FACTORY_LABEL_COUNT 0x9e4u
#define Z72_FIRST_FEATURE_LABEL (Z72_FACTORY_LABEL_COUNT+1u)
#define Z72_FACTORY_ICON_COUNT 0x15e4u
#define Z72_FACTORY_ICON_TABLE 0x110595dcu
z72_u32 z72_feature_icon_limit(void);
int z72_feature_labels_install(void);

/* Private rows regenerated from the active page and language. The SDK
 * reserves a label after each block for the final UTF-16 length. */
struct z72_menu_dynamic_text {
    z72_u32 rows,units,first;
    unsigned short *storage;
    unsigned char latin_style; /* Style for ASCII rows; zero uses the menu default. */
};
struct z72_menu_text_edit {
    struct z72_menu_dynamic_text *block;
    z72_u32 *offsets,base,language,row,used;
};
void z72_menu_text_begin(struct z72_menu_text_edit *edit,struct z72_menu_dynamic_text *block);
z72_u32 z72_menu_text_put(struct z72_menu_text_edit *edit,const unsigned short *label);
void z72_menu_text_end(struct z72_menu_text_edit *edit);
#endif
