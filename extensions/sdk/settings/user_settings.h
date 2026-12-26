/* SPDX-License-Identifier: MIT */
#ifndef Z72_USER_SETTINGS_H
#define Z72_USER_SETTINGS_H
#include "z72.h"

int z72_user_settings_load(void);
z72_u32 z72_user_cache_hits(void);
z72_u32 z72_user_cache_built(void);
void z72_user_settings_publish(void);
void z72_user_settings_update(void);
void z72_user_settings_finish_resets(void);

#endif
