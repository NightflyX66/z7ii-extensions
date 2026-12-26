/* SPDX-License-Identifier: MIT */
#ifndef Z72_COLOR_PUBLISHER_H
#define Z72_COLOR_PUBLISHER_H

#include "inline_call.h"

typedef z72_u32 (*z72_color_processor)(z72_u32,const z72_u32 *,z72_u32,z72_u32);
typedef const z72_u32 *(*z72_color_filter)(z72_u32,const z72_u32 *);
typedef z72_u32 (*z72_color_generator)(const z72_u32 *,const z72_u32 *);
typedef z72_u32 (*z72_color_photo_guard)(void);

/* Flexible Color composes its changes first and calls forward. The optional
 * final filter runs under the service mutex through synchronous consumption. */
int z72_color_publisher_prepare(void);
enum z72_inline_result z72_color_publisher_install(z72_color_filter filter);
void z72_color_publisher_clear_filter(void);
void z72_color_publisher_bind(z72_color_processor processor);
z72_u32 z72_color_publisher_forward(z72_u32 handle,const z72_u32 *root,z72_u32 a,z72_u32 b);
void z72_color_publisher_rgb(z72_u32 handle,const z72_u32 *pointers,const void *matrix);
int z72_color_photo_mode(void);
int z72_color_photo_ready(void);
int z72_color_photo_setup_ready(void);
int z72_color_live_target(z72_u32 handle);

/* The photo graph's producer is shared with Flexible Color's boot rebuild. */
enum z72_inline_result z72_color_generator_install(z72_color_generator generator,z72_color_photo_guard photo);
z72_u32 z72_color_generate_native(const z72_u32 *source,const z72_u32 *output);
void z72_color_request_full(int requested);
int z72_color_full_pending(void);

#endif
