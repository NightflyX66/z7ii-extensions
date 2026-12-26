/* SPDX-License-Identifier: MIT */
/*
 * Bare-metal platform for the emulator harness (qemu-system-arm, no firmware, no libc).
 * Output and exit through ARM semihosting (Thumb state on an A-profile core: SVC 0xAB;
 * operation numbers from the Arm "Semihosting for AArch32 and AArch64" specification:
 * SYS_WRITE0 = 0x04, SYS_EXIT = 0x18, ADP_Stopped_ApplicationExit = 0x20026).
 * Timing from the ARMv7 Generic Timer (CNTPCT/CNTFRQ) when ID_PFR1 reports one (Cortex-A7);
 * Cortex-A9 has none and gets no timing. Stack high-water mark of every core call from a
 * painted stack (start.S emu_stack_paint / emu_stack_used). Not camera code.
 */
#include <stddef.h>
#include <stdint.h>

#include "burst_job.h"

static uint32_t semihost(uint32_t op, uint32_t arg)
{
    register uint32_t r0 __asm__("r0") = op;
    register uint32_t r1 __asm__("r1") = arg;
    __asm__ volatile("svc 0xab" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}

static void sh_puts(const char *s) { semihost(0x04u, (uint32_t)(uintptr_t)s); }

static int has_generic_timer(void)
{
    uint32_t pfr1;
    __asm__ volatile("mrc p15, 0, %0, c0, c1, 1" : "=r"(pfr1));
    return ((pfr1 >> 16) & 15u) != 0;
}

static uint64_t gt_ticks(void)
{
    uint32_t lo, hi;
    __asm__ volatile("isb\n\tmrrc p15, 0, %0, %1, c14" : "=r"(lo), "=r"(hi));   /* CNTPCT */
    return ((uint64_t)hi << 32) | lo;
}

static uint32_t gt_freq(void)
{
    uint32_t f;
    __asm__ volatile("mrc p15, 0, %0, c14, c0, 0" : "=r"(f));                   /* CNTFRQ */
    return f;
}

/* The compiler may emit these for struct copies/zeroing in harness code (core never does). */
void *memset(void *d, int v, size_t n)
{
    volatile uint8_t *p = d;
    while (n--) *p++ = (uint8_t)v;
    return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    volatile uint8_t *p = d;
    const uint8_t *q = s;
    while (n--) *p++ = *q++;
    return d;
}

extern uint8_t __heap_start[], __heap_end[];

/* start.S: stack painting for the high-water mark (no stack use of their own). */
uint32_t emu_stack_paint(void);
uint32_t emu_stack_used(uint32_t top);

void emu_exit(uint32_t code)
{
    /* AArch32 SYS_EXIT takes the reason code itself; anything but ApplicationExit = failure. */
    semihost(0x18u, code ? 0x20023u /* RunTimeErrorUnknown */ : 0x20026u);
    for (;;) {}
}

int emu_target_main(void)
{
    emu_plat p = {sh_puts, 0, 0, emu_stack_paint, emu_stack_used};
    if (has_generic_timer()) {
        p.ticks = gt_ticks;
        p.ticks_per_s = gt_freq();
    }
    sh_puts(has_generic_timer() ? "TARGET generic-timer\n" : "TARGET no-timer\n");
    int rc = emu_run_all(&p, __heap_start, (size_t)(__heap_end - __heap_start));
    emu_exit((uint32_t)rc);
    return rc;
}
