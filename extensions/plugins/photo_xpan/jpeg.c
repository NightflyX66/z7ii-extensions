/* SPDX-License-Identifier: MIT */
#include "photo_capture_state.h"
#include "xpan.h"
#include "preview_crop.h"
#include "../live_lut/full_master.h"
#include "../live_lut/jpeg_preview.h"

static z72_u32 active_area,live_source_height,playback_ready,nef_ready;

z72_u32 z72_xpan_capture_area(void) { return __atomic_load_n(&active_area,__ATOMIC_ACQUIRE); }
z72_u32 z72_xpan_live_source_height(void) { return __atomic_load_n(&live_source_height,__ATOMIC_ACQUIRE); }

int z72_xpan_jpeg_update(void)
{
    if (!playback_ready)
        playback_ready=z72_xpan_jpeg_playback_ready();
    if (!nef_ready && z72_card_peer_active())
        nef_ready=z72_xpan_nef_xmp_ready();
    const z72_u32 area=z72_xpan_crop_enabled() ? z72_xpan_area() : Z72_VIEW_ORIGINAL;
    const z72_u32 previous=z72_xpan_capture_area();
    if (area!=previous && playback_ready && nef_ready && z72_photo_capture_idle() &&
        (!area || (full_master_grain_install() && z72_film_master_preview_install() &&
                   z72_xpan_rgb_preview_install() && z72_xpan_nef_preview_install())) &&
        full_xpan_jpeg_set(area))
        __atomic_store_n(&active_area,area,__ATOMIC_RELEASE);

    z72_u32 height=0;
    if (area) {
        const z72_u32 native=z72_photo_property(0x169eu);
        if (native==0) height=Z72_XPAN_FX_HEIGHT;
        if (native==4) height=Z72_XPAN_WIDE_HEIGHT;
    }
    return __atomic_exchange_n(&live_source_height,height,__ATOMIC_ACQ_REL)!=height;
}
