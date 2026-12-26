/* SPDX-License-Identifier: MIT */
.syntax unified
.arm
.section .text.__aeabi_lmul,"ax",%progbits
.global __aeabi_lmul
.type __aeabi_lmul,%function
__aeabi_lmul:
    mul r12, r0, r3
    mla r12, r1, r2, r12
    umull r3, r1, r0, r2
    add r1, r1, r12
    mov r0, r3
    bx lr
.size __aeabi_lmul, .-__aeabi_lmul

.section .text.__aeabi_uidiv,"ax",%progbits
.global __aeabi_uidiv
.global __aeabi_uidivmod
.type __aeabi_uidiv,%function
.type __aeabi_uidivmod,%function
__aeabi_uidiv:
__aeabi_uidivmod:
    mov r3, #0
    cmp r1, #0
    beq .Lquotient
    mov r2, #1
.Lscale:
    cmp r1, r0, lsr #1
    movls r1, r1, lsl #1
    movls r2, r2, lsl #1
    bls .Lscale
.Ldivide:
    cmp r0, r1
    subhs r0, r0, r1
    orrhs r3, r3, r2
    mov r1, r1, lsr #1
    movs r2, r2, lsr #1
    bne .Ldivide
.Lquotient:
    mov r1, r0
    mov r0, r3
    bx lr
.size __aeabi_uidiv, .-__aeabi_uidiv
.size __aeabi_uidivmod, .-__aeabi_uidivmod

.section .text.__aeabi_idiv,"ax",%progbits
.global __aeabi_idiv
.global __aeabi_idivmod
.type __aeabi_idiv,%function
.type __aeabi_idivmod,%function
__aeabi_idiv:
__aeabi_idivmod:
    push {r4,r5,r6,lr}
    eor r4, r0, r1
    movs r5, r0
    rsbmi r0, r0, #0
    cmp r1, #0
    rsbmi r1, r1, #0
    bl __aeabi_uidivmod
    cmp r4, #0
    rsbmi r0, r0, #0
    cmp r5, #0
    rsbmi r1, r1, #0
    pop {r4,r5,r6,pc}
.size __aeabi_idiv, .-__aeabi_idiv
.size __aeabi_idivmod, .-__aeabi_idivmod
