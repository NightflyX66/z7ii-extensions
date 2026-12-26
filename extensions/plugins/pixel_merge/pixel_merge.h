/* SPDX-License-Identifier: MIT */
#ifndef Z72_PIXEL_MERGE_H
#define Z72_PIXEL_MERGE_H

#include "z72.h"
#include "core/ps_assist.h"

#define WORD(a) (*(volatile z72_u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum { MERGE_TIFF=1, MERGE_NEFX, MERGE_JPEG, MERGE_DNG, MERGE_DNG_FAST, MERGE_DNG_ADAPTIVE, MERGE_FORMAT_END };
enum {
    MERGE_FILE_ERROR=0x10c, MERGE_LAYOUT_ERROR, MERGE_MEMORY_ERROR,
    MERGE_OUTPUT_ERROR, MERGE_CANCELLED, MERGE_DECODE_ERROR,
    MERGE_ALIGN_ERROR,  /* advanced DNG: no frame aligned to the reference, nothing saved */
    MERGE_SERIES_ERROR  /* frames differ in ISO, exposure time, aperture, focal length or lens */
};
enum { MERGE_IDLE, MERGE_STARTING, MERGE_SCANNING, MERGE_WRITING };
/* MERGE_CA_NOT_USED: advanced DNG formats, which do not use the lateral CA profile (the
 * result screen then shows the plain "Saved" message). */
enum { MERGE_CA_NO_PROFILE, MERGE_CA_APPLIED, MERGE_CA_NO_MEMORY, MERGE_CA_RANGE, MERGE_CA_NOT_USED };

/* used/frames: frames in place in the last saved or failed merge / frames in the set. With
 * used<frames, the advanced DNG formats left out the frames that did not align, and the
 * standard formats merged frames that were not taken where they should (placement.h). */
struct merge_status {
    unsigned state,cancel,percent,result,ca,used,frames;
};

struct merge_gallery;
struct merge_group;
struct z72_diagnostic_log;
struct z72_menu_input_client;
struct z72_menu_resources;

extern const struct z72_menu_input_client pixel_merge_input;
extern const struct z72_menu_resources pixel_merge_resources;

void __aeabi_memcpy4(void *dst,const void *src,z72_u32 size);

static inline z72_u32 merge_tick(void) { return CALL(0x1062e59du,z72_u32,void)(); }
static inline void merge_sleep(z72_u32 interval) { CALL(0x103dc539u,void,z72_u32)(interval); }

/* *used: for the advanced DNG formats the frames that aligned, reference included; for the
 * standard formats the frames of the set less the displaced ones; 0 if alignment did not run. */
unsigned merge_write_image(const z72_u32 *ids,unsigned count,int (*stop_requested)(void),
                           unsigned *ca_status,unsigned *used,unsigned format,
                           void (*progress)(unsigned),ps_assist *assist);
void merge_output_log(struct z72_diagnostic_log *log);

int merge_reserve(void);
void merge_unreserve(void);
void merge_scan(struct merge_gallery *gallery);
void merge_output(const struct merge_group *group,unsigned format);
void merge_set_cancel(int cancel);
int merge_stop_requested(void);
struct merge_status merge_get_status(void);
void merge_refresh_timers(void);

int merge_menu_prepare(void);
int merge_menu_current(void);
int merge_menu_holds_shutter(void);
void merge_menu_wake(void);

#endif
