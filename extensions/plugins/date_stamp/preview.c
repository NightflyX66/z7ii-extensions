/* SPDX-License-Identifier: MIT */
#include "stamp.h"
#include "../../sdk/core/inline_call.h"

typedef uint32_t u32;

static __attribute__((naked)) u32 native_preview(u32 request)
{
    __asm__ volatile("push {r4,lr}\n mov r4,r0\n ldr.w pc, 1f\n .p2align 2\n1: .word 0x102c807b");
}

static u32 preview(u32 request)
{
    struct stamp_style style;
    if (!z72_stamp_master_snapshot(&style)) return native_preview(request);
    return z72_stamp_encode_previews(request,native_preview,&style);
}

int z72_stamp_master_preview_install(void)
{
    static const struct z72_inline_site site={0x102c8076u,0x4604b510u,0xf8d068c0u,0x100ffc10u};
    static enum z72_inline_result hook=Z72_INLINE_BUSY;
    if (hook==Z72_INLINE_BUSY) hook=z72_inline_entry_install(&site,(u32)preview);
    return hook==Z72_INLINE_READY;
}
