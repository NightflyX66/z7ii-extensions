/* SPDX-License-Identifier: MIT */
/* Bare-metal entry for qemu-system-arm -kernel (ELF entry, SVC mode, MMU and caches off). */
    .syntax unified
    .arm
    .section .text.start, "ax"
    .global _start
_start:
    cpsid   if
    ldr     r0, =vectors
    mcr     p15, 0, r0, c12, c0, 0          @ VBAR
    ldr     sp, =__stack_top
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b
    bl      emu_target_main                  @ Thumb: ld.lld turns this into BLX
2:  b       2b

#ifdef EMU_SMP
/* QEMU virt only. PSCI CPU_ON starts CPU 1 on its own stack, well below
 * the primary's stack painting area. No such call is made on the camera. */
    .arch_extension virt
    .global emu_start_helper
    .type emu_start_helper, %function
emu_start_helper:
    ldr     r0, =0x84000003
    mov     r1, #1
    ldr     r2, =secondary
    mov     r3, #0
    hvc     #0
    bx      lr
secondary:
    cpsid   if
    ldr     r0, =vectors
    mcr     p15, 0, r0, c12, c0, 0
    ldr     sp, =__stack_top - 0x100000
    bl      emu_helper_loop
    b       .
#endif

    .balign 32
vectors:
    b       exc_reset
    b       exc_undef
    b       exc_svc
    b       exc_pabt
    b       exc_dabt
    b       exc_reset
    b       exc_irq
    b       exc_fiq

    .macro  report name
exc_\name:
    mov     r2, lr
    ldr     r1, =msg_\name
    mov     r0, #4                           @ SYS_WRITE0
    svc     0x123456                         @ ARM-state semihosting
    ldr     r1, =0x20023                     @ ADP_Stopped_RunTimeErrorUnknown
    mov     r0, #0x18                        @ SYS_EXIT
    svc     0x123456
3:  b       3b
    .endm
    report reset
    report undef
    report svc
    report pabt
    report dabt
    report irq
    report fiq

@ Stack high-water mark (emu_plat.stack_paint / stack_used). ARM state, no stack use, so the
@ caller's stack pointer is the one the next call starts from. EMU_STACK_PAINT bytes below it
@ are filled with a pattern; the deepest word that no longer holds it is the high-water mark.
    .equ    EMU_STACK_PAINT, 0x10000
    .equ    EMU_STACK_MAGIC, 0x5ac35ac3
    .text
    .arm
    .global emu_stack_paint
    .type   emu_stack_paint, %function
emu_stack_paint:                             @ uint32_t emu_stack_paint(void)
    mov     r0, sp
    sub     r1, r0, #EMU_STACK_PAINT
    ldr     r2, =EMU_STACK_MAGIC
1:  str     r2, [r1], #4
    cmp     r1, r0
    blo     1b
    bx      lr
    .size   emu_stack_paint, . - emu_stack_paint

    .global emu_stack_used
    .type   emu_stack_used, %function
emu_stack_used:                              @ uint32_t emu_stack_used(uint32_t top)
    sub     r1, r0, #EMU_STACK_PAINT
    ldr     r2, =EMU_STACK_MAGIC
1:  cmp     r1, r0
    bhs     2f
    ldr     r3, [r1]
    cmp     r3, r2
    addeq   r1, r1, #4
    beq     1b
2:  sub     r0, r0, r1                       @ EMU_STACK_PAINT = the paint was not deep enough
    bx      lr
    .size   emu_stack_used, . - emu_stack_used
    .ltorg

    .section .rodata.msgs, "a"
msg_reset: .asciz "EXCEPTION reset\n"
msg_undef: .asciz "EXCEPTION undefined instruction\n"
msg_svc:   .asciz "EXCEPTION svc\n"
msg_pabt:  .asciz "EXCEPTION prefetch abort\n"
msg_dabt:  .asciz "EXCEPTION data abort\n"
msg_irq:   .asciz "EXCEPTION irq\n"
msg_fiq:   .asciz "EXCEPTION fiq\n"
