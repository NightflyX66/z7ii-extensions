/* SPDX-License-Identifier: MIT */
#ifndef Z72_SHUTTER_INPUT_H
#define Z72_SHUTTER_INPUT_H
#include "z72.h"
/* GPIO input event 0x22. The native input task serializes these edges. */
enum { Z72_AFON_DOWN=0x1022d0a7u, Z72_AFON_UP=0x1022d08fu, Z72_AFON_GATE=0xb23f7ee0u,
       Z72_AFON_PHYSICAL=0xb18698f4u };
void z72_shutter_notify(z72_u32 event);
int z72_shutter_input_ready(void);
int z72_shutter_input_install(void);
int z72_shutter_input_active(void);
void z72_shutter_replay(z72_u32 flags);
#endif
