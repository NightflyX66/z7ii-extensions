/* SPDX-License-Identifier: MIT */
#ifndef Z72_FLEXIBLE_COLOR_H
#define Z72_FLEXIBLE_COLOR_H

#include "z72.h"
#include "inline_call.h"
#include "np3_flexible.h"
#define Z72_STYLE_LIMIT_PAIRED_DELTA
#include "flexible_style_tables.h"

typedef z72_u32 u32;
#define FN(a,result,...) ((result (*)(__VA_ARGS__))(a))
#define WORD(a) (*(volatile u32 *)(a))
#define CLOUD_BYTE(a) (*(volatile unsigned char *)(a))
#define CLOUD_HALF(a) (*(volatile unsigned short *)(a))

enum {
    CLOUD_PC_RED=0x080fu, CLOUD_PC_AUTO=0x02cfu, CLOUD_PC_STANDARD=0x0001u,
    CLOUD_PC_STANDARD_INDEX=1, CLOUD_PC_NATIVE_COUNT=28, CLOUD_LUT_NEUTRAL=CLOUD_PC_NATIVE_COUNT,
    CLOUD_CANDIDATES=99, CLOUD_LUT_SLOTS=16, CLOUD_PROFILE_CAPACITY=CLOUD_CANDIDATES+CLOUD_LUT_SLOTS,
    CLOUD_BOOT_INDEX=CLOUD_PROFILE_CAPACITY+1, CLOUD_FILENAME=110,
    CLOUD_NP3_CAPACITY=4096
};
enum { CLOUD_RESTORE_DONE, CLOUD_RESTORE_NEW, CLOUD_RESTORE_WAITING };

struct cloud_pc_record {
    char name[20];
    u32 named;
    unsigned char parameters[0x38];
    unsigned short base, reserved;
};
_Static_assert(sizeof(struct cloud_pc_record)==0x54,"C 1.70 Picture Control record");

struct cloud_profile {
    struct cloud_pc_record native;
    struct z72_np3_flexible profile;
    struct z72_style_fixed style;
    u32 file_bytes, file_hash, lut_slot;
    enum z72_style_chroma_mode chroma;
    u32 native_index;
    const unsigned char *native_curve;
};

struct cloud_catalog_storage {
    struct cloud_profile profiles[CLOUD_BOOT_INDEX];
    unsigned char style_prepared[CLOUD_BOOT_INDEX];
    char profile_filenames[CLOUD_PROFILE_CAPACITY][CLOUD_FILENAME];
    char filenames[CLOUD_CANDIDATES][CLOUD_FILENAME];
    struct z72_np3_flexible scan_profile;
};

struct cloud_style_storage {
    struct z72_style_state states[2];
    struct z72_style_transaction transaction;
};

/* The catalog is populated by the startup task, then owned by the photo GUI.
 * The publisher holds cloud_style_mutex while it reads style tables. */
extern __attribute__((visibility("hidden"))) struct cloud_catalog_storage *cloud_catalog;
extern __attribute__((visibility("hidden"))) struct cloud_style_storage *cloud_style;
extern __attribute__((visibility("hidden"))) u32 cloud_style_mutex[2];
extern __attribute__((visibility("hidden"))) u32 cloud_profile_count,cloud_catalog_pending;
extern __attribute__((visibility("hidden"))) u32 cloud_confirmed,cloud_restore_pending,cloud_restore_last_attempt;
extern __attribute__((visibility("hidden"))) u32 cloud_legacy_curves_ready;

void *cloud_allocate_storage(void);
void cloud_discard_storage(void *owner);
u32 cloud_scan_profiles(void);
u32 cloud_scan_catalog(void);
u32 cloud_catalog_match(void);
u32 cloud_prepare_style(u32 index);
u32 cloud_profile_number(u32 index);
u32 cloud_lut_slot(u32 index);
int cloud_save_selection(u32 index);

u32 cloud_photo_mode(void);
u32 cloud_picker_ready(void);
u32 cloud_picker_is_active(void);
u32 cloud_i_wheel_active(void);
int cloud_shortcut_owns_lock(void);
void cloud_shortcut_save(void);
int cloud_install_hook(const struct z72_inline_site *site,u32 target,int entry);
int cloud_menu_ready(void);
void cloud_install_menu(void);
void cloud_install_shooting_menu(void);
u32 cloud_shooting_profile(void);
char *cloud_slot_label(char *label,u32 index);
void cloud_start_photo_init(void);
void cloud_before_live_update(void);
void cloud_restore_selection(void);
struct z72_diagnostic_log;
void cloud_isp_diagnostics(struct z72_diagnostic_log *log);
u32 cloud_requested_profile(void);
u32 cloud_selected_profile(void);
u32 cloud_native_base(u32 index);
void cloud_preview(u32 index);
u32 cloud_lut_preview_enabled(void);
void cloud_set_lut_preview(u32 enabled);
u32 cloud_lut_base(void);
void cloud_set_lut_base(u32 base);
u32 cloud_lut_strength(void);
void cloud_set_lut_strength(u32 step);
void cloud_ensure_catalog(void);

enum { CLOUD_LUT_MENU_LABEL_COUNT=16 };
extern const struct z72_feature_setup cloud_lut_menu;
extern const struct z72_menu_font cloud_lut_font;
void cloud_lut_load_settings(void);
u32 cloud_film_notice_label(int combined);
u32 cloud_glow_notice_label(int combined);

#endif
