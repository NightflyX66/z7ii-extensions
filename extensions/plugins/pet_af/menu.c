/* SPDX-License-Identifier: MIT */
#include "pet.h"
#include "photo_menu.h"
#include "extension_settings.h"
#include "setup_switch.h"

typedef z72_u32 u32;
enum { LBL_TITLE, LBL_OFF, LBL_ON, LBL_COUNT };
enum { PET_MODE_ID = 0x3652u, STATUS_SLOT = 268u };

struct pet_choice_page {
    u32 header[6], title[24], rows[2][7], maps[2];
    u32 events[2][ROTATION_EVENTS][4], callbacks[5];
};

static struct pet_choice_page mode_page;
static u32 first_label;
/* Atomically packs (change_seq << 2) | (mode & 1u), where mode is 0=OFF, 1=ON (unified Cat/Dog Gen4). */
static u32 mode_state;
static z72_open_setup_choice open_choice;
static const struct z72_feature_setup pet_menu;

/* Accept legacy saved values 0/1/2 (normalize non-zero to ON). */
static int valid(u32 value) { return value <= 2u; }
static struct extension_settings_file config = Z72_EXTENSION_SETTINGS("PETMODE", 0x314d5450u, valid);

u32 pet_af_mode(void)
{
    return (__atomic_load_n(&mode_state, __ATOMIC_ACQUIRE) & 3u) ? PET_AF_ON : PET_AF_OFF;
}

u32 pet_af_enabled_epoch(void)
{
    u32 state = __atomic_load_n(&mode_state, __ATOMIC_ACQUIRE);
    return (state & 3u) ? state : 0u;
}

static void set_mode_state(u32 value)
{
    u32 norm = value ? PET_AF_ON : PET_AF_OFF;
    u32 cur = __atomic_load_n(&mode_state, __ATOMIC_ACQUIRE);
    if ((cur & 3u) == norm) return;
    u32 next = (((cur >> 2) + 1u) << 2) | norm;
    __atomic_store_n(&mode_state, next, __ATOMIC_RELEASE);
}

static void apply(const u32 *words, u32 count)
{
    (void)count;
    if (words[0] <= 2u) set_mode_state(words[0] ? PET_AF_ON : PET_AF_OFF);
}

static const u32 defaults[] = {0};
static const struct extension_settings_profile profiles[] = {
    {.file = &config, .defaults = defaults, .count = 1, .apply = apply},
    {0},
};

static u32 status(void) { return pet_af_mode() ? 0xd2u : 0xd1u; }
static u32 status_text_slot(void)
{
    static const char *const texts[2] = {"OFF", "ON"};
    if (!Z72_SWITCH_WORD(0xb20287b8u + 12u * STATUS_SLOT)) return 0u;
    Z72_SWITCH_CALL(0x10636a07u, void, const char *, u32, u32)(texts[pet_af_mode()], STATUS_SLOT, 2);
    return STATUS_SLOT;
}

static void init(const u32 *page)
{
    setup_switch_page_init(page, first_label + LBL_TITLE, PET_MODE_ID + pet_af_mode());
}

static u32 open(u32 a, u32 b, u32 c, u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(mode_page.header, mode_page.callbacks);
}

static u32 save(u32 value)
{
    u32 norm = value ? PET_AF_ON : PET_AF_OFF;
    if (!extension_settings_save(&config, norm)) return 1;
    set_mode_state(norm);
    z72_photo_menu_refresh_status(&pet_menu);
    return 0;
}

static u32 choose_off(u32 a, u32 b, u32 c, u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(PET_AF_OFF);
}

static u32 choose_on(u32 a, u32 b, u32 c, u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return save(PET_AF_ON);
}

static struct z72_menu_page bind_page(u32 text, z72_open_setup_choice opener)
{
    const u32 *stock = (const void *)0xb18545fcu;
    const z72_menu_callback actions[2] = {choose_off, choose_on};
    void (*copy)(void *, const void *, u32) = Z72_SWITCH_CALL(0x10360facu, void, void *, const void *, u32);
    first_label = text;
    open_choice = opener;

    const u32 *stock_title = (const u32 *)stock[2];
    const u32 *stock_rows = (const u32 *)stock[3];
    const u32 *stock_events = (const u32 *)Z72_SWITCH_WORD(stock[4]);

    copy(mode_page.header, stock, sizeof(mode_page.header));
    copy(mode_page.title, stock_title, sizeof(mode_page.title));
    copy(mode_page.callbacks, (const void *)0x10969c14u, sizeof(mode_page.callbacks));

    mode_page.title[0] = first_label + LBL_TITLE;
    mode_page.title[1] = 1;
    mode_page.header[1] = 0x1187c510u;
    mode_page.header[2] = (u32)mode_page.title;
    mode_page.header[3] = (u32)mode_page.rows;
    mode_page.header[4] = (u32)mode_page.maps;
    mode_page.header[5] = (2u << 16) | 2u;
    mode_page.callbacks[0] = (u32)init;

    /* Per-row event tables preserving stock OK close/return action. */
    for (u32 row = 0; row < 2u; ++row) {
        for (u32 col = 0; col < 7u; ++col) mode_page.rows[row][col] = stock_rows[col];
        mode_page.rows[row][0] = first_label + LBL_OFF + row;
        mode_page.rows[row][1] = mode_page.rows[row][2] = 0xffffu;
        mode_page.rows[row][6] = PET_MODE_ID + row;
        mode_page.maps[row] = (u32)mode_page.events[row];
        copy(mode_page.events[row], stock_events, sizeof(mode_page.events[row]));
        for (u32 i = 0; i < ROTATION_EVENTS; ++i) {
            u32 *entry = mode_page.events[row][i];
            if (entry[0] == 0x257 || entry[0] == 0x25c || entry[0] == 0x27d)
                entry[1] = (u32)actions[row];
            if (entry[0] == 0x252 || entry[0] == 0x27f) {
                entry[1] = entry[2] = 0;
                entry[3] = 0x430u;
            }
        }
    }
    return (struct z72_menu_page){mode_page.header, mode_page.callbacks};
}

static const unsigned short *label(u32 language, u32 offset)
{
    static const unsigned short *const labels[][LBL_COUNT] = {
        {u"Enhanced animal detection", u"Off", u"On"},
        {u"增强动物识别", u"关", u"开"},
        {u"增強動物辨識", u"關", u"開"},
    };
    return labels[language][offset];
}

static const struct z72_feature_setup pet_menu = {
    .group = Z72_PHOTO_GROUP,
    .label_count = LBL_COUNT,
    .label = label,
    .open = open,
    .value = status,
    .bind_page = bind_page,
    .value_text_slot = status_text_slot,
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_pet_af = {
    .setup = &pet_menu,
    .settings_profiles = profiles,
    .prepare_hooks = pet_af_ready,
    .install_hooks = pet_af_install,
    .diagnostics = &pet_af_diagnostics,
};
