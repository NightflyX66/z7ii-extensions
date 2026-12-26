/* SPDX-License-Identifier: MIT */
#include "photo_grid.h"
#include "inline_call.h"
#include "playback.h"
#include "setup_switch.h"

typedef z72_u32 u32;

enum { SELECTOR_MODE=3, TRANSFER_SELECTOR=1, DESCRIPTOR_FORMAT_WORD=3 };

/* Both original and relocated image-control code build the same descriptor.
 * The island occupies the next aligned word pair in the code-cache padding. */
static const struct z72_inline_site descriptor_site={
    .site=0x1063e6e2u,.original=0x41f0e92du,.continuation=0x4605460cu,.island=0x100fffe0u
};
static u32 selected_formats;
static int installed,configured;

__attribute__((naked,noinline,aligned(4)))
static void original_descriptor(const unsigned char *spec __attribute__((unused)),u32 *descriptor __attribute__((unused)))
{
    __asm__ volatile("push.w {r4-r8,lr}\n ldr.w pc,[pc,#0]\n .word 0x1063e6e7");
}

static void filter_descriptor(const unsigned char *spec,u32 *descriptor)
{
    u32 formats=__atomic_load_n(&selected_formats,__ATOMIC_ACQUIRE);
    if (formats && spec[0x1a]==SELECTOR_MODE && spec[0x1b]==TRANSFER_SELECTOR &&
        Z72_SWITCH_WORD(ROTATION_PAGE)==2 && z72_photo_grid_owns(Z72_SWITCH_WORD(ROTATION_PAGE+0x28),0))
        descriptor[DESCRIPTOR_FORMAT_WORD]&=formats;
}

static void native_descriptor(const unsigned char *spec,u32 *descriptor)
{
    original_descriptor(spec,descriptor);
    filter_descriptor(spec,descriptor);
}

static void playback_descriptor(const unsigned char *spec,u32 *descriptor)
{
    Z72_SWITCH_CALL(z72_playback_translate(0x1063e6e3u),void,const unsigned char *,u32 *)(spec,descriptor);
    filter_descriptor(spec,descriptor);
}

static int configure(void)
{
    static const u32 sites[]={0x1063e77cu,0x1063f3f8u};
    if (!configured)
        configured=z72_playback_patch_calls(sites,sizeof(sites)/sizeof(*sites),(u32)playback_descriptor);
    return configured;
}

const struct z72_playback_client z72_photo_grid_catalog={.configure=configure};

int z72_photo_grid_filter_begin(u32 formats)
{
    if (!installed) {
        if (z72_inline_entry_install(&descriptor_site,(u32)native_descriptor)!=Z72_INLINE_READY) return 0;
        installed=1;
    }
    __atomic_store_n(&selected_formats,formats,__ATOMIC_RELEASE);
    return 1;
}

void z72_photo_grid_filter_end(void)
{
    __atomic_store_n(&selected_formats,0,__ATOMIC_RELEASE);
    if (installed && z72_inline_entry_restore(&descriptor_site,(u32)native_descriptor)!=Z72_INLINE_BUSY)
        installed=0;
}
