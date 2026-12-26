/* SPDX-License-Identifier: MIT */
#ifndef Z72_FTP_UPLOAD_H
#define Z72_FTP_UPLOAD_H

#include "features.h"
#include "dcim_catalog.h"
#include "photo_grid.h"
#include "protocol.h"

typedef z72_u32 u32;
enum { FTP_CONFIGS=3, FTP_FOLDERS=6, FTP_BATCH=1000 };
enum {
    FTP_LOCAL_IDLE, FTP_LOCAL_CONFIG, FTP_LOCAL_OPEN, FTP_LOCAL_BUSY,
    FTP_LOCAL_READ, FTP_LOCAL_TIMEOUT, FTP_LOCAL_COMPLETE, FTP_LOCAL_NETWORK,
    FTP_LOCAL_TASK, FTP_LOCAL_CANCELLED, FTP_LOCAL_WAIT_WIFI, FTP_LOCAL_TOO_LARGE
};
enum { FTP_JOB_NONE, FTP_JOB_UPLOAD, FTP_JOB_CONFIG_SAVE, FTP_JOB_FOLDER_SEND, FTP_JOB_AUTO, FTP_JOB_CLAIM };
enum { FTP_EDIT_READY, FTP_EDIT_NEW, FTP_EDIT_BAD_ADDRESS, FTP_EDIT_BAD_USER,
       FTP_EDIT_SAVED, FTP_EDIT_SAVE_FAILED, FTP_EDIT_SAVING };
enum { FTP_BUFFER_OFF, FTP_BUFFER_READY, FTP_BUFFER_NO_MEMORY, FTP_BUFFER_RELEASING };
enum { FTP_PROFILE_MASK=3, FTP_LARGE=4, FTP_LEGACY_JPEG_ONLY=8, FTP_OVERWRITE=16, FTP_FORMAT_SHIFT=5 };
enum { FTP_TYPE_JPEG=1, FTP_TYPE_NEF=2, FTP_TYPE_MOV=4, FTP_TYPE_MP4=8,
       FTP_TYPES_ALL=15, FTP_FORMAT_MASK=FTP_TYPES_ALL<<FTP_FORMAT_SHIFT };
enum { FTP_WT7_UPLOAD_TEXT=0x488, FTP_SELECT_PHOTOS_TEXT=0x166 };
enum { FTP_PHOTO_PATH_BYTES=32 };

struct ftp_config { char address[24],user[64],password[64],folder[64]; };
struct ftp_status {
    u32 job,local,total,completed,pending,queue_full,cancel,discard;
    u32 auto_enabled,auto_profile,auto_error,auto_count,auto_dropped;
    u32 buffer_state,edit_state,has_result;
    struct ftp_result result;
};

u32 ftp_options(void);
u32 ftp_types(void);
u32 ftp_catalog_formats(void);
int ftp_save_options(u32 options);
void ftp_load_settings(void);
const char *ftp_profile_name(u32 profile);
int ftp_read_profile(struct ftp_config *config,u32 profile);
int ftp_write_profile(const struct ftp_config *config,u32 profile);
int ftp_config_request(struct ftp_request *request,const struct ftp_config *config);
int ftp_address_valid(const char *address);

int ftp_service_prepare(void);
void ftp_service_install(void);
int ftp_start_job(u32 job);
int ftp_send_folder_request(struct dcim_folder folder);
int ftp_save_draft(const struct ftp_config *config);
int ftp_read_draft(struct ftp_config *config);
int ftp_set_auto(int enabled);
int ftp_auto_enabled(void);
int ftp_set_large(int enabled);
int ftp_set_types(u32 types);
void ftp_cancel_upload(void);
void ftp_clear_uploads(void);
u32 ftp_current_job(void);
u32 ftp_pending(void);
u32 ftp_marked(u32 id);
int ftp_selectable(u32 id);
int ftp_photo_path(u32 id,char path[FTP_PHOTO_PATH_BYTES]);
int ftp_toggle_photo(u32 id);
int ftp_apply_marks(const struct z72_photo_grid_edit *marks,u32 count);
void ftp_get_status(struct ftp_status *status);
extern __attribute__((visibility("hidden"))) const struct z72_photo_capture_events ftp_photo_events;

static inline int ftp_transferring(u32 job)
{
    return job==FTP_JOB_UPLOAD || job==FTP_JOB_FOLDER_SEND || job==FTP_JOB_AUTO;
}

struct z72_menu_page ftp_keyboard_page(void);
void ftp_keyboard_prepare(void);
int ftp_keyboard_begin(u32 field,const char *value);
void ftp_keyboard_done(u32 field,const char *value);

#endif
