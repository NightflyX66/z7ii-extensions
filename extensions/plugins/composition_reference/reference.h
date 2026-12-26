/* SPDX-License-Identifier: MIT */
#ifndef Z72_COMPOSITION_MODULE_H
#define Z72_COMPOSITION_MODULE_H

#include "composition_reference_format.h"
#include "extension_settings.h"
#include "f2_menu.h"

typedef z72_u32 u32;
enum {
    REFERENCE_BUTTON_LOW=7, REFERENCE_HOLD=8,
    REFERENCE_SLOT_SHIFT=4, REFERENCE_SLOT_MASK=15<<REFERENCE_SLOT_SHIFT,
    REFERENCE_OPACITY_SHIFT=8, REFERENCE_OPACITY_MASK=15<<REFERENCE_OPACITY_SHIFT,
    REFERENCE_BOOT=1<<12, REFERENCE_OPACITIES=12,
    REFERENCE_BUTTON_HIGH=1<<13, REFERENCE_BUTTON_MASK=REFERENCE_BUTTON_LOW|REFERENCE_BUTTON_HIGH,
    REFERENCE_DEFAULT=2<<REFERENCE_OPACITY_SHIFT
};
enum {
    REFERENCE_TITLE, REFERENCE_IMAGE, REFERENCE_OPACITY, REFERENCE_BOOT_TITLE,
    REFERENCE_TOGGLE, REFERENCE_WHILE_HELD, REFERENCE_UNAVAILABLE, REFERENCE_PICK,
    REFERENCE_SLOT_LABEL, REFERENCE_PERCENT=REFERENCE_SLOT_LABEL+Z72_REFERENCE_SLOTS,
    REFERENCE_LABELS=REFERENCE_PERCENT+REFERENCE_OPACITIES
};

struct composition_file {
    u32 header[REFERENCE_HEADER_BYTES/4];
    unsigned char rgba[REFERENCE_STRIDE*REFERENCE_H*4],eof[128];
};

/* Keep the stored hold, image, opacity and boot bits in their original places. */
static inline u32 composition_button(u32 options)
{
    return (options&REFERENCE_BUTTON_LOW)|((options&REFERENCE_BUTTON_HIGH)>>10);
}

static inline u32 composition_button_bits(u32 button)
{
    return (button&REFERENCE_BUTTON_LOW)|((button&8u)<<10);
}

static inline u32 composition_slot(u32 options)
{
    return (options&REFERENCE_SLOT_MASK)>>REFERENCE_SLOT_SHIFT;
}

static inline u32 composition_opacity(u32 options)
{
    return (options&REFERENCE_OPACITY_MASK)>>REFERENCE_OPACITY_SHIFT;
}

u32 composition_options(void);
extern const struct extension_settings_profile composition_profiles[];
void composition_load_binding(void);
int composition_save_binding(u32 options);
int composition_save(u32 options);
void composition_apply_options(u32 options);
int composition_restore_view(u32 options);
int composition_asset_acquire(void);
void composition_asset_release(void);
/* The read buffer is valid until the next read or composition_asset_release(). */
const struct composition_file *composition_read(u32 slot);
int composition_select_image(u32 slot);
int composition_select_opacity(u32 opacity);
void composition_load_selected(void);
void composition_set_boot(int enabled);
int composition_available(void);

struct z72_menu_page composition_picker_prepare(u32 first_label);
int composition_picker_load(void);
u32 composition_picker_done(void);
void composition_picker_select(u32 slot);

extern __attribute__((visibility("hidden"))) const struct z72_feature_setup composition_menu;
extern __attribute__((visibility("hidden"))) const struct z72_menu_resources composition_resources;
extern __attribute__((visibility("hidden"))) struct z72_f2_action composition_action;

#endif
