/* SPDX-License-Identifier: MIT */
/* Flat RAM image for qemu-system-arm. RAM_BASE/RAM_END come from --defsym:
 *   virt:        RAM at 0x40000000 (image at +2 MB, QEMU puts the DTB at the RAM base)
 *   vexpress-a9: RAM at 0x60000000 */
ENTRY(_start)
SECTIONS
{
    . = RAM_BASE + 0x200000;
    .text : { KEEP(*(.text.start)) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) *(.got .got.*) }
    .bss (NOLOAD) : ALIGN(16) { __bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(16); __bss_end = .; }
    . = ALIGN(16);
    . += 0x400000;
    __stack_top = .;
    . = ALIGN(64);
    __heap_start = .;
    __heap_end = RAM_END - 0x100000;
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
