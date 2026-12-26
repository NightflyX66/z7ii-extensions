/* SPDX-License-Identifier: MIT */
#ifndef Z72_PIXEL_SHIFT_H
#define Z72_PIXEL_SHIFT_H

#include "features.h"
#include "extension_settings.h"
#include "pixel_grid.h"

#define PIXEL_LOAD(var) __atomic_load_n(&(var),__ATOMIC_ACQUIRE)
#define PIXEL_STORE(var,value) __atomic_store_n(&(var),(value),__ATOMIC_RELEASE)
#define PIXEL_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define PIXEL_WORD(a) (*(volatile z72_u32 *)(a))
#define PIXEL_BYTE(a) (*(volatile unsigned char *)(a))
#define PIXEL_HALF(a) (*(volatile unsigned short *)(a))

enum { PIXEL_OFF, PIXEL_ONE, PIXEL_REPEAT };
enum {
    PIXEL_MODE, PIXEL_COUNT, PIXEL_DELAY, PIXEL_GAP, PIXEL_X, PIXEL_Y,
    PIXEL_FIELDS,
    PIXEL_X_MIN=8, PIXEL_Y_MIN=6, PIXEL_STEP_CHOICES=7
};
enum pixel_cal_result {
    PIXEL_CAL_NONE, PIXEL_CAL_ARMED, PIXEL_CAL_RUNNING, PIXEL_CAL_SAVED,
    PIXEL_CAL_CAPTURE_FAILED, PIXEL_CAL_FIT_FAILED, PIXEL_CAL_VERIFY_FAILED,
    PIXEL_CAL_CARD_FAILED, PIXEL_CAL_MANUAL, PIXEL_CAL_CANCELLED,
    PIXEL_CAL_LOG_FAILED, PIXEL_CAL_SAVED_LOG_FAILED, PIXEL_CAL_RESTORE_FAILED
};
enum pixel_text {
    PIXEL_TITLE, PIXEL_MODE_TITLE, PIXEL_COUNT_TITLE, PIXEL_DELAY_TITLE, PIXEL_GAP_TITLE,
    PIXEL_REPEAT_TEXT, PIXEL_ONE_TEXT, PIXEL_OFF_TEXT,
    PIXEL_4_TEXT, PIXEL_8_TEXT, PIXEL_16_TEXT, PIXEL_32_TEXT,
    PIXEL_0S, PIXEL_1S, PIXEL_2S, PIXEL_3S, PIXEL_5S, PIXEL_10S,
    PIXEL_CAL_TITLE, PIXEL_X_TITLE, PIXEL_Y_TITLE, PIXEL_STEP_6,
    PIXEL_CAL_START_TEXT=PIXEL_STEP_6+9, PIXEL_CAL_RESET_TEXT,
    PIXEL_CAL_ARMED_TEXT, PIXEL_CAL_RUNNING_TEXT, PIXEL_CAL_SAVED_TEXT,
    PIXEL_CAL_CAPTURE_TEXT, PIXEL_CAL_FIT_TEXT, PIXEL_CAL_VERIFY_TEXT, PIXEL_CAL_CARD_TEXT,
    PIXEL_CAL_MANUAL_TEXT, PIXEL_CAL_CANCELLED_TEXT, PIXEL_CAL_LOG_TEXT, PIXEL_CAL_SAVED_LOG_TEXT,
    PIXEL_CAL_RESTORE_TEXT,
    /* A '#' in these stands for "shot/shots" (calibration_hud.h). */
    PIXEL_SERIES_START_TEXT, PIXEL_SERIES_CAMERA_TEXT, PIXEL_SERIES_SENSOR_TEXT, PIXEL_SERIES_FILE_TEXT,
    PIXEL_SERIES_GROUP_TEXT, PIXEL_HUD_PREPARE, PIXEL_HUD_CAPTURE, PIXEL_HUD_ANALYZE,
    PIXEL_HUD_WRITE=PIXEL_HUD_CAPTURE+8, PIXEL_LABEL_COUNT
};

extern const struct z72_feature_setup pixel_shift_menu;

extern const struct extension_settings_profile pixel_settings_profiles[];
z72_u32 pixel_setting(z72_u32 field);
int pixel_save_setting(z72_u32 field,z72_u32 value);
void pixel_finish_single(void);

int pixel_start_tasks(void);
int pixel_running(void);
int pixel_apply_profile(z72_u32 settings,z72_u32 mode);
void pixel_publish_settings(z72_u32 settings,z72_u32 mode);
int pixel_calibration_select(int start);
void pixel_calibration_cancel(void);
unsigned pixel_calibration_status(void);
void pixel_refresh_menu(void);
z72_u32 pixel_text_id(unsigned label);
const unsigned short *pixel_label(z72_u32 translation,unsigned label);

static inline z72_u32 pixel_tick(void)
{
    return PIXEL_CALL(0x1062e59du,z72_u32,void)();
}

static inline void pixel_sleep(z72_u32 interval)
{
    PIXEL_CALL(0x103dc539u,void,z72_u32)(interval);
}

#endif
