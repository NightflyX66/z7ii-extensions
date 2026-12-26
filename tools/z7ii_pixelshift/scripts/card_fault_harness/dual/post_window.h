/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
uint32_t merge_window_address(const void *dst,uint32_t bytes);
unsigned char *merge_window_map(uint32_t address,uint32_t bytes);
