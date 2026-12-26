/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_AF_H
#define Z72_PHOTO_AF_H
#include "features.h"
/* IDs in AFAREA, AFKEYS and AFNAV are persistent, independent of list order. */
enum { Z72_AF_PINPOINT=1, Z72_AF_SINGLE, Z72_AF_DYNAMIC, Z72_AF_SMALL, Z72_AF_LARGE,
       Z72_AF_AUTO=8, Z72_AF_NATIVE=10, Z72_AF_C1=11, Z72_AF_C2=12, Z72_AF_TRACK=13,
       Z72_AF_DYNAMIC_M=22, Z72_AF_MAX=Z72_AF_DYNAMIC_M, Z72_AF_CHOICES=10 };
struct z72_af_display_rect {
    short x,y,width,height;
    z72_u32 attributes;
};
struct z72_photo_af_area {
    z72_u32 target,base_row,label,icon; /* Stable target ID; base_row is a native menu row. */
    int (*available)(void);
    int (*selected)(void);
    /* A held shortcut must leave the saved preset and tracking profile intact. */
    int (*select)(int persist);
    /* Also cancels a pending restore. Presets sharing this callback switch
     * within their family via select(), which owns the whole transition. */
    int (*leave)(int persist);
    z72_u32 outline; /* Optional second mask for the live HUD. */
    z72_u32 base_label,base_icon,base_outline;
    z72_u32 (*assist_points)(const struct z72_af_display_rect *rect,z72_u32 count,
                             const short *viewport,struct z72_af_display_rect *out);
};
const struct z72_photo_af_area *z72_photo_af_extension(z72_u32 id);
z72_u32 af_detection_subject(void);
z72_u32 af_detection_label(z72_u32 subject);
z72_u32 af_detection_badge(z72_u32 subject);
int af_detection_save(z72_u32 subject);
int z72_photo_af_prepare(void);
void z72_photo_af_publish(void);
int z72_photo_af_movie(void);
int z72_photo_af_live_ready(void);
z72_u32 z72_photo_af_count(void);
z72_u32 z72_photo_af_target(z72_u32 row);
z72_u32 z72_photo_af_source_row(z72_u32 row);
z72_u32 z72_photo_af_name(z72_u32 target);
z72_u32 z72_photo_af_icon(z72_u32 target);
z72_u32 z72_photo_af_outline(z72_u32 foreground);
/* Shared photo picker, command dials and f2 assignment helpers. */
z72_u32 z72_photo_af_legacy_target(z72_u32 id);
z72_u32 z72_photo_af_current(void);
z72_u32 z72_photo_af_native_area(z72_u32 id);
z72_u32 z72_photo_af_index(const z72_u32 *ids,z72_u32 count);
void z72_af_detection_update(void);
/* Standalone photo subject badge, zero while detection is suspended. */
z72_u32 z72_af_detection_icon(void);
int z72_photo_af_picker_available(void);
z72_u32 z72_photo_af_available_targets(z72_u32 *ids);
z72_u32 z72_photo_af_selected_target(void);
z72_u32 z72_photo_af_sync_icon(void);
int z72_photo_af_hud_ready(void);
void z72_photo_af_hud_before(void);
void z72_photo_af_hud_after(void);
void z72_photo_af_hud_prepare_draw(z72_u32 root);
void z72_photo_af_dial_update(void);
int z72_photo_af_select(z72_u32 target);
int z72_photo_af_temporary(z72_u32 target);
z72_u32 z72_photo_af_revision(void);
#endif
