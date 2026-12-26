/* SPDX-License-Identifier: MIT */
#ifndef Z72_WIDE_SUBJECT_H
#define Z72_WIDE_SUBJECT_H
#include "z72.h"

enum { WIDE_SUBJECT_BIRDS=3,WIDE_SUBJECT_AIRCRAFT,WIDE_SUBJECT_VEHICLE,WIDE_SUBJECT_USB,WIDE_SUBJECT_COUNT };

/* One standalone 28x28 RGBA subject icon for Wide S, L, C1, C2 and Auto-area. */
struct z72_subject_af_detector;
struct wide_subject_provider {
    z72_u32 label,icon,legacy_area;
    int (*prepare)(void);
    const struct z72_subject_af_detector *detector;
};
int wide_register_subject(unsigned id,const struct wide_subject_provider *provider);
const struct wide_subject_provider *wide_subject_provider(unsigned id);
#endif
