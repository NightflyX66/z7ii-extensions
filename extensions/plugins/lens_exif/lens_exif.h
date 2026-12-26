/* SPDX-License-Identifier: MIT */
#ifndef Z72_LENS_EXIF_H
#define Z72_LENS_EXIF_H

#include "z72.h"

enum lens_exif_result {
    LENS_EXIF_WRITTEN,     /* LensMake was written and verified. */
    LENS_EXIF_CURRENT,     /* LensMake is already populated. */
    LENS_EXIF_OTHER,       /* No recognized brand in LensModel. */
    LENS_EXIF_LAYOUT,      /* Not a Z 7II NEF layout this code understands. */
    LENS_EXIF_OPEN,
    LENS_EXIF_CHANGED,     /* The file changed between the read and write passes. */
    LENS_EXIF_APPEND,      /* The new brand data could not be staged. */
    LENS_EXIF_REOPEN,
    LENS_EXIF_COMMIT,      /* Publishing the updated Exif entry failed. */
    LENS_EXIF_STOPPED,     /* stop() interrupted the rewrite before publishing the brand. */
    LENS_EXIF_MEMORY,      /* The JPEG Exif segment could not be buffered. */
    LENS_EXIF_RESULTS
};

/* Path of a closed NEF on the card, for example "B:\DCIM\100NZ7_2\DSC_0001.NEF".
 * stop (may be 0) is polled right before the append and right before the pointer write;
 * a nonzero answer leaves the old pointer (LENS_EXIF_STOPPED). */
enum lens_exif_result lens_exif_rewrite(const char *path,int (*stop)(void));
enum lens_exif_result lens_exif_rewrite_jpeg(const char *path,int (*stop)(void));
const char *lens_exif_brand(const unsigned char *model);

struct z72_feature_setup;
int lens_exif_enabled(void);
void lens_exif_load(void);
int lens_exif_start(void);
extern const struct z72_feature_setup lens_exif_menu;

#endif
