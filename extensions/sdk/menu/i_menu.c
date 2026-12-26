/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "photo_af.h"
#include "photo_af_i.h"

#define WORD(a) (*(volatile z72_u32 *)(a))
enum { OPEN_SLOT=0xb1821a14u, CLOSE_SLOT=0xb1821a18u,
       INPUT_SLOT=0xb1821a1cu, EVENT_SLOT=0xb1821a20u, UPDATE_SLOT=0xb1821a24u,
       PICTURE_KEY_SLOT=0xb1823b44u, APP=0xb1821a08u, APP_STATE=0xb1821964u };
#define NATIVE_OPEN ((z72_u32 (*)(void))0x105c13cdu)
#define NATIVE_CLOSE ((z72_u32 (*)(void))0x105c1517u)
#define NATIVE_UPDATE ((z72_u32 (*)(void))0x105c0a19u)

static const struct z72_i_menu_client *clients[2]; /* photo, movie */
static void (*update_i_layout)(void);
static const struct z72_photo_i_client *photo_clients[Z72_FEATURE_COUNT];
static z72_u32 photo_count;
static z72_u32 (*picture_key_map)(z72_u32);
static z72_u32 (*setting_direction_map)(z72_u32);
static z72_u32 movie_root_refresh;
static int observes_photo, consumes_photo, handles_picture_key;

static int root_visible(void)
{
    const z72_u32 active=*(const volatile unsigned char *)0xb1821b18u;
    const z72_u32 scene=*(const volatile unsigned short *)APP_STATE;
    return (active==3u || active==4u) && WORD(0xb202f728u+4u*active)==APP &&
        WORD(APP_STATE+4u) && (scene==0u || scene==0x3100u);
}

void z72_i_menu_request_update(void)
{
    /* GuiMnu consumes notification 0x1b at 1053ee56 and updates the active app. */
    ((void (*)(z72_u32,z72_u32))0x104bd99fu)(0x1bu,0);
    const z72_u32 event=((z72_u32 (*)(void))0x10634031u)();
    ((void (*)(z72_u32,z72_u32))0x10634089u)(event,0x80u);
}

void z72_movie_i_refresh_root(void)
{
    if (!clients[1] || WORD(0xb25519b8u)!=1u || !root_visible()) return;
    __atomic_store_n(&movie_root_refresh,1u,__ATOMIC_RELEASE);
    z72_i_menu_request_update();
}

static void notify_photo(enum z72_photo_i_phase phase)
{
    for (z72_u32 i=0;i<photo_count;++i)
        if (photo_clients[i]->notify) photo_clients[i]->notify(phase);
}

static z72_u32 dispatch_i_open(void)
{
    z72_u32 result=NATIVE_OPEN();
    if (update_i_layout) update_i_layout();
    if (!WORD(0xb25519b8u)) notify_photo(Z72_PHOTO_I_OPENED);
    return result;
}

static z72_u32 photo_i_close(void)
{
    /* Close can arrive after the mode switch. Return photo widgets before the native close. */
    notify_photo(Z72_PHOTO_I_CLOSING);
    return NATIVE_CLOSE();
}

static z72_u32 dispatch_i_update(void)
{
    const z72_u32 mode=WORD(0xb25519b8u);
    /* A pending movie setting change already rebuilds the root. Let the
     * next display frame retry any turn once the new widgets are in place. */
    if (__atomic_exchange_n(&movie_root_refresh,0u,__ATOMIC_ACQ_REL) &&
        mode==1u && clients[1] && root_visible())
        return clients[1]->event(2u);
    z72_u32 result=NATIVE_UPDATE();
    if (update_i_layout) update_i_layout();
    if (!WORD(0xb25519b8u)) notify_photo(Z72_PHOTO_I_UPDATED);
    return result;
}

static z72_u32 dispatch_i_input(z72_u32 key)
{
    z72_u32 mode=WORD(0xb25519b8u);
    if (!mode)
        for (z72_u32 i=0;i<photo_count;++i) {
            const struct z72_photo_i_client *client=photo_clients[i];
            z72_u32 result=0;
            if (client->consume_input && client->consume_input(key,&result)) return result;
        }
    z72_u32 result=mode<2 && clients[mode] ? clients[mode]->input(key) : Z72_I_NATIVE_INPUT(key);
    if (!mode) notify_photo(Z72_PHOTO_I_INPUT_DONE);
    return result;
}

static z72_u32 dispatch_i_event(z72_u32 code)
{
    z72_u32 mode=WORD(0xb25519b8u);
    return mode<2 && clients[mode] ? clients[mode]->event(code) : Z72_I_NATIVE_EVENT(code);
}

int z72_i_rebuild_allowed(void)
{
    /* C 1.70 event 2 at 105c1ec4 closes the menu if either check fails. */
    return !((z72_u32 (*)(z72_u32))0x1061dd6du)(0x2c) &&
        (((z72_u32 (*)(void))0x10631501u)()!=4 || !((z72_u32 (*)(void))0x1069577du)());
}

void z72_i_menu_rebuild(void)
{
    /* GuiMnu only. Preserve the photo AF and movie frame-size handlers. */
    if (WORD(0xb25519b8u)<2u && WORD(APP_STATE+4u) && z72_i_rebuild_allowed())
        dispatch_i_event(2u);
}

static void dispatch_picture_key(z72_u32 key)
{
    if (picture_key_map) key=picture_key_map(key);
    for (z72_u32 i=0;i<photo_count;++i)
        if (photo_clients[i]->consume_picture_key && photo_clients[i]->consume_picture_key(key)) return;
    Z72_PICTURE_NATIVE_KEY(key);
}

z72_u32 z72_photo_i_setting_direction(z72_u32 direction)
{
    return setting_direction_map ? setting_direction_map(direction) : direction;
}

int z72_i_menu_prepare(void)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->update_i_layout) {
            if (update_i_layout) return 0;
            update_i_layout=feature->update_i_layout;
        }
        const struct z72_i_menu_client *movie=feature->movie_i;
        if (movie) {
            if (clients[1]) return 0;
            clients[1]=movie;
        }
        const struct z72_photo_i_client *photo=feature->photo_i;
        if (!photo) continue;
        photo_clients[photo_count++]=photo;
        observes_photo |= photo->notify!=0;
        consumes_photo |= photo->consume_input!=0;
        handles_picture_key |= photo->map_picture_key!=0 || photo->consume_picture_key!=0;
        if (photo->map_picture_key) {
            if (picture_key_map) return 0;
            picture_key_map=photo->map_picture_key;
        }
        if (photo->map_setting_direction) {
            if (setting_direction_map) return 0;
            setting_direction_map=photo->map_setting_direction;
        }
    }
    if (z72_photo_af_count()) clients[0]=&z72_photo_af_i;
    if ((clients[0] || clients[1] || observes_photo || consumes_photo) &&
        WORD(INPUT_SLOT)!=(z72_u32)Z72_I_NATIVE_INPUT) return 0;
    if ((clients[0] || clients[1]) && WORD(EVENT_SLOT)!=(z72_u32)Z72_I_NATIVE_EVENT) return 0;
    if ((observes_photo || update_i_layout) && WORD(OPEN_SLOT)!=(z72_u32)NATIVE_OPEN) return 0;
    if (observes_photo && WORD(CLOSE_SLOT)!=(z72_u32)NATIVE_CLOSE) return 0;
    if ((observes_photo || update_i_layout || clients[1]) && WORD(UPDATE_SLOT)!=(z72_u32)NATIVE_UPDATE) return 0;
    if (handles_picture_key && WORD(PICTURE_KEY_SLOT)!=(z72_u32)Z72_PICTURE_NATIVE_KEY) return 0;
    return !clients[0] || z72_photo_af_i_prepare();
}

void z72_i_menu_publish(void)
{
    if (observes_photo || update_i_layout)
        __atomic_store_n(&WORD(OPEN_SLOT),(z72_u32)dispatch_i_open,__ATOMIC_RELEASE);
    if (observes_photo)
        __atomic_store_n(&WORD(CLOSE_SLOT),(z72_u32)photo_i_close,__ATOMIC_RELEASE);
    if (observes_photo || update_i_layout || clients[1])
        __atomic_store_n(&WORD(UPDATE_SLOT),(z72_u32)dispatch_i_update,__ATOMIC_RELEASE);
    if (handles_picture_key) __atomic_store_n(&WORD(PICTURE_KEY_SLOT),(z72_u32)dispatch_picture_key,__ATOMIC_RELEASE);
    if (clients[0] || clients[1]) __atomic_store_n(&WORD(EVENT_SLOT),(z72_u32)dispatch_i_event,__ATOMIC_RELEASE);
    if (clients[0] || clients[1] || observes_photo || consumes_photo)
        __atomic_store_n(&WORD(INPUT_SLOT),(z72_u32)dispatch_i_input,__ATOMIC_RELEASE);
}
