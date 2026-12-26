/* SPDX-License-Identifier: MIT */
/* Forced include for nef_io.c in the fuzz build: "fuzz:" opens the virtual file (fz_vfile.h). */
#include <stdio.h>
FILE *fz_fopen(const char *path, const char *mode);
#define fopen fz_fopen
