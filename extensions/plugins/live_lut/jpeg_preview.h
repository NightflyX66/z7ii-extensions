/* SPDX-License-Identifier: MIT */
#ifndef Z72_JPEG_PREVIEW_H
#define Z72_JPEG_PREVIEW_H

#ifdef Z72_ISP_SLAVE_SERVICE
#include <stdint.h>
uint32_t z72_film_slave_preview_settings(void);
int z72_film_slave_preview_install(void);
#else
int z72_film_master_preview_install(void);
#endif

#endif
