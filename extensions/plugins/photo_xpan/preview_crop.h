/* SPDX-License-Identifier: MIT */
#ifndef Z72_XPAN_PREVIEW_CROP_H
#define Z72_XPAN_PREVIEW_CROP_H

#include <stdint.h>

uint32_t z72_xpan_encode_preview(uint32_t request,uint32_t owner,uint32_t (*encode)(uint32_t));
int z72_xpan_rgb_preview_install(void);
int z72_xpan_nef_preview_install(void);

#endif
