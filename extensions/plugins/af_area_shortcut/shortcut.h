/* SPDX-License-Identifier: MIT */
#ifndef Z72_AF_AREA_SHORTCUT_H
#define Z72_AF_AREA_SHORTCUT_H
#include "f2_menu.h"
#include "photo_af.h"
z72_u32 af_shortcut_target(z72_u32 button);
int af_shortcut_save(z72_u32 button,z72_u32 target);
/* Stored by stable target ID, independent of the order and focus mode. */
static inline z72_u32 af_cycle_bit(z72_u32 target)
{
    return target && target<=Z72_AF_MAX ? 1u<<(target-1) : 0;
}
z72_u32 af_cycle_mask(z72_u32 button);
int af_cycle_save(z72_u32 button,z72_u32 mask);
z72_u32 af_hold_target(z72_u32 button);
int af_hold_save(z72_u32 button,z72_u32 target);
void af_hold_input(z72_u32 packet);
int af_hold_update(void);
/* Run on the maintenance task. The Nikon Fn request waits for the input task. */
int af_hold_configured(void);
int af_hold_pending(void);
void af_hold_service(void);
extern __attribute__((visibility("hidden"))) const struct z72_diagnostics_source af_hold_diagnostics;
void af_shortcut_load(void);
extern __attribute__((visibility("hidden"))) struct z72_f2_action af_hold_action;
extern __attribute__((visibility("hidden"))) const struct z72_f2_action af_action;
extern __attribute__((visibility("hidden"))) struct z72_f2_action af_cycle_action;
extern __attribute__((visibility("hidden"))) const struct z72_menu_resources af_shortcut_resources;
#endif
