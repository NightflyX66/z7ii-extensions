/* SPDX-License-Identifier: MIT */
#ifndef Z72_PET_AF_H
#define Z72_PET_AF_H

#include "subject_af.h"

enum { PET_AF_OFF = 0u, PET_AF_ON = 1u };

z72_u32 pet_af_enabled_epoch(void);
z72_u32 pet_af_mode(void);
int pet_af_ready(void);
void pet_af_install(void);
extern const struct z72_diagnostics_source pet_af_diagnostics;

#endif
