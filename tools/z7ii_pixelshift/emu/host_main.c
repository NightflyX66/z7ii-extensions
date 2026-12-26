/* SPDX-License-Identifier: MIT */
/* Host side of the emulator harness: runs burst_job.c against the desktop build of ps_core
 * (tools/z7ii_pixelshift/build/libps_core.a) and prints the same HASH lines. Not camera code. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "burst_job.h"

static void host_puts(const char *s) { fputs(s, stdout); }

static uint64_t host_ticks(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

int main(void)
{
    size_t size = (size_t)192 << 20;   /* same budget as the 256 MB guest minus image/stack */
    uint8_t *mem = aligned_alloc(64, size);
    if (!mem) { fprintf(stderr, "out of memory\n"); return 2; }
    emu_plat p = {host_puts, host_ticks, 1000000000u, 0, 0};
    int rc = emu_run_all(&p, mem, size);
    free(mem);
    return rc;
}
