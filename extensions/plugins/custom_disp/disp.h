/* SPDX-License-Identifier: MIT */
#ifndef Z72_EXTENSION_CUSTOM_DISP_H
#define Z72_EXTENSION_CUSTOM_DISP_H
#include "features.h"
enum disp_target { DISP_LCD, DISP_EVF, DISP_TARGETS };
enum { DISP_EV_WIDGET=14 };
enum disp_mode { DISP_PHOTO, DISP_MOVIE, DISP_MODES };
enum { DISP_LIVE_PAGES=4, DISP_CHOICES=5, DISP_MASTER=16, DISP_INFO_PAGE=32, DISP_PAGES_MASK=47 };
/* Keep the original page format. A non-empty legacy nibble enables the
 * corresponding group. Only editing a group replaces its individual bits. */
enum { DISP_BASIC=0x0f, DISP_DETAILED=0xf0, DISP_INFO_MASK=DISP_BASIC|DISP_DETAILED,
       DISP_GRID_MASK=7<<8, DISP_HISTOGRAM=1<<11,
       DISP_HORIZON=1<<12, DISP_HIGHLIGHTS=1<<13 };
static inline z72_u32 disp_choices(enum disp_target target)
{
    return target==DISP_LCD ? DISP_CHOICES : DISP_LIVE_PAGES;
}
z72_u32 disp_settings(enum disp_target target);
z72_u32 disp_components(enum disp_target target,z72_u32 page);
int disp_save_flags(enum disp_target target,z72_u32 value);
int disp_save_components(enum disp_target target,z72_u32 page,z72_u32 value);
int disp_reset_components(enum disp_target target,z72_u32 page);
void disp_settings_changed(void);
int disp_exposure_page(enum disp_mode mode);
int disp_exposure_enabled(enum disp_mode mode);
void disp_exposure_update(void);
extern const struct z72_feature_setup disp_menu;
int disp_load(enum disp_target target);
int disp_save_page(enum disp_target target,z72_u32 page);
#endif
