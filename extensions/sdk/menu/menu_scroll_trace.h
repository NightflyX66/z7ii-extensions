/* SPDX-License-Identifier: MIT */
#ifndef Z72_MENU_SCROLL_TRACE_H
#define Z72_MENU_SCROLL_TRACE_H

#ifndef Z72_MENU_SCROLL_TRACE
#define Z72_MENU_SCROLL_TRACE 0
#endif

/* Enabled only in a camera test build. All producers enqueue small records.
 * Only the trace worker may format CSV or call the card service. */
#if Z72_MENU_SCROLL_TRACE
#include "z72.h"
struct z72_diagnostic_log;
void z72_scroll_trace_start(void);
void z72_scroll_trace_record(const char *tag,const int *fields);
void z72_scroll_trace_input(const z72_u32 *event);
int z72_scroll_trace_display(void);
void z72_scroll_trace_collect(struct z72_diagnostic_log *log);
#define SCROLL_TRACE(tag,...) z72_scroll_trace_record(tag,(const int[8]){__VA_ARGS__})
#else
#define SCROLL_TRACE(tag,...) ((void)0)
#endif
#endif
