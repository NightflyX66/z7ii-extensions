/* SPDX-License-Identifier: MIT */
#include "shortcut.h"
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

typedef z72_u32 u32;
static u32 pending[Z72_F2_BUTTONS];

static void cancel_pending(void)
{
    for (u32 i=0;i<Z72_F2_BUTTONS;++i)
        if (__atomic_load_n(&pending[i],__ATOMIC_RELAXED))
            __atomic_store_n(&pending[i],0,__ATOMIC_RELEASE);
}

/* Start after the actual area, even if it is unchecked or was chosen by
 * another button. The AF picker already applies the focus and camera limits. */
static u32 cycle_next(u32 mask)
{
    u32 ids[Z72_AF_CHOICES];
    u32 count=z72_photo_af_available_targets(ids);
    if (!count) return 0;
    u32 current=z72_photo_af_current(),start=0;
    for (u32 i=0;i<count;++i)
        if (ids[i]==current) start=i+1;
    for (u32 i=0;i<count;++i) {
        if (start==count) start=0;
        u32 id=ids[start++];
        if (id!=current && (mask&af_cycle_bit(id))) return id;
    }
    return 0;
}

static void af_shortcut_input(z72_u32 packet)
{
    /* The input callback precedes the GUI task. Capture only; never change
     * properties or write the CFG here. Native assignment None still reaches
     * this callback. +10/+38/+24 are press edges, not the held-state words. */
    if (!z72_f2_photo_context()) {
        cancel_pending();
        return;
    }
    if (!packet) return;
    for (u32 i=0;i<Z72_F2_BUTTONS;++i)
        if (z72_f2_pressed(packet,i) && (af_shortcut_target(i) || af_cycle_mask(i)))
            __atomic_fetch_add(&pending[i],1u,__ATOMIC_RELEASE);
}

/* Called on the existing GUI task before its native snapshot/layout pass.
 * Rendering congestion may defer a request; leaving photo live view cancels
 * it, so a menu, playback or movie transition cannot apply a stale shortcut. */
static void af_shortcut_update(void)
{
    if (af_hold_update()) {
        cancel_pending();
        return;
    }
    for (u32 i=0;i<Z72_F2_BUTTONS;++i) {
        u32 presses=__atomic_load_n(&pending[i],__ATOMIC_RELAXED);
        if (!presses) continue;
        if (!z72_f2_photo_context() || CALL(0x10580591u,u32,u32,u32)(0x44,0)) {
            cancel_pending();
            return;
        }
        if (CALL(0x106355a1u,u32,void)()) return;
        /* Consume one edge per GUI frame. Do not merge rapid presses while
         * a redraw is pending, or consume an edge cancelled by input. */
        if (!__atomic_compare_exchange_n(&pending[i],&presses,presses-1,0,
                                         __ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return;
        u32 target=z72_f2_active_target(&af_action,i);
        if (!target) {
            u32 mask=z72_f2_active_target(&af_cycle_action,i);
            if (mask) target=cycle_next(mask);
        }
        if (target) z72_photo_af_select(target);
        return;
    }
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_af_area_shortcut={
    .resources=&af_shortcut_resources,.f2=&af_action,.load_settings=af_shortcut_load,
    .diagnostics=&af_hold_diagnostics,
    /* Read the physical release before remapping, even outside photo live view. */
    .observe_raw_input=af_hold_input,.observe_input=af_shortcut_input,.update_live=af_shortcut_update
};
