/* SPDX-License-Identifier: MIT */
#ifndef Z72_FULL_MASTER_H
#define Z72_FULL_MASTER_H
#include <stdint.h>
int full_available(const char *filename);
int full_prepare(const char *filename,uint32_t hash,uint32_t slot);
void full_finish(int saved);
void full_enable(uint32_t slot);
int full_pause_base(uint32_t slot);
void full_load_release(void);
int full_burst_suspended(void);
uint32_t full_grain_enabled(void);
void full_set_grain(uint32_t enabled);
uint32_t full_glow_mode(void);
void full_set_glow_mode(uint32_t mode);
uint32_t full_glow_strength(void);
void full_set_glow_strength(uint32_t strength);
uint32_t full_grain_level(void);
void full_set_grain_level(uint32_t level);
uint32_t full_grain_size(void);
void full_set_grain_size(uint32_t size);
uint32_t full_grain_bias(void);
void full_set_grain_bias(uint32_t bias);
int full_grain_ready(void);
void full_update_grain(void);
uint32_t full_master_grain_settings(void);
int full_master_grain_install(void);
#ifdef Z72_PHOTO_XPAN
int full_xpan_jpeg_set(uint32_t area);
#endif
int full_master_grain_worker(unsigned index);
int full_master_grain_busy(void);
int full_master_glow_only(void);
void full_master_grain_notice_visible(void);
void full_update_release(void);
int full_guard_shutter(uint32_t callback);
enum full_jpeg_activity { FULL_JPEG_IDLE, FULL_JPEG_LUT, FULL_JPEG_FILM, FULL_JPEG_COMBINED,
                          FULL_JPEG_GLOW, FULL_JPEG_GLOW_COMBINED };
enum full_jpeg_activity full_jpeg_activity(void);
unsigned full_raw_status(void);
#endif
