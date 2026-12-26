/* SPDX-License-Identifier: MIT */
#include "shortcut.h"
#include "extension_settings.h"

static z72_u32 assignments,extra_assignments[2];
enum { EXTRA_BIT=4*Z72_F2_NATIVE_BUTTONS };
static int valid(z72_u32 word)
{
    /* Keep the original nibbles in place so existing button assignments load unchanged. */
    return (word>>(EXTRA_BIT+Z72_F2_NATIVE_BUTTONS))==0;
}
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("AFAREA",0x31414641u,valid);
static int extra_valid(z72_u32 word) { return word<1u<<(5*Z72_F2_LEGACY_EXTRA_BUTTONS); }
static int nav_valid(z72_u32 word) { return word<1u<<(5*Z72_F2_NAV_BUTTONS); }
static struct extension_settings_file extra_configs[]={
    Z72_EXTENSION_SETTINGS("AFKEYS",0x314b4641u,extra_valid),
    Z72_EXTENSION_SETTINGS("AFNAV",0x314e4641u,nav_valid)
};

/* One word per f2 button. A zero mask is the unassigned state used by
 * the f2 dispatcher when replacing a binding or rolling back a failed save. */
static z72_u32 cycles[Z72_F2_BUTTONS];
static struct extension_settings_file cycle_config=Z72_EXTENSION_SETTINGS("AFCYCLE",0x31434641u,0);

static z72_u32 holds[Z72_F2_BUTTONS];
static struct extension_settings_file hold_config=Z72_EXTENSION_SETTINGS("AFHOLD",0x31484641u,0);

static int valid_holds(const z72_u32 *words,z72_u32 count)
{
    if (count!=Z72_F2_BUTTONS) return 0;
    for (z72_u32 i=0;i<count;++i)
        if (words[i]!=z72_photo_af_legacy_target(words[i])) return 0;
    return 1;
}

z72_u32 af_hold_target(z72_u32 button)
{
    return button<Z72_F2_BUTTONS ? __atomic_load_n(&holds[button],__ATOMIC_ACQUIRE) : 0;
}

int af_hold_configured(void)
{
    for (z72_u32 i=0;i<Z72_F2_BUTTONS;++i)
        if (af_hold_target(i)) return 1;
    return 0;
}

static int valid_cycles(const z72_u32 *words,z72_u32 count)
{
    if (count!=Z72_F2_BUTTONS) return 0;
    z72_u32 valid_mask=0;
    /* Settings are loaded before the AF menu has built its row table. */
    for (z72_u32 id=1;id<=Z72_AF_MAX;++id)
        if (z72_photo_af_legacy_target(id)==id) valid_mask|=af_cycle_bit(id);
    for (z72_u32 i=0;i<count;++i)
        if (words[i]&~valid_mask) return 0;
    return 1;
}

z72_u32 af_cycle_mask(z72_u32 button)
{
    return button<Z72_F2_BUTTONS ? __atomic_load_n(&cycles[button],__ATOMIC_ACQUIRE) : 0;
}

static int save_button(const struct extension_settings_file *file,z72_u32 *values,
                       extension_record_valid valid_record,z72_u32 button,z72_u32 value)
{
    if (button>=Z72_F2_BUTTONS) return 0;
    if (__atomic_load_n(&values[button],__ATOMIC_ACQUIRE)==value) return 1;
    z72_u32 next[Z72_F2_BUTTONS];
    for (z72_u32 i=0;i<Z72_F2_BUTTONS;++i) next[i]=__atomic_load_n(&values[i],__ATOMIC_ACQUIRE);
    next[button]=value;
    if (!extension_settings_save_record(file,next,Z72_F2_BUTTONS,valid_record)) return 0;
    __atomic_store_n(&values[button],value,__ATOMIC_RELEASE);
    return 1;
}

int af_cycle_save(z72_u32 button,z72_u32 mask)
{
    return save_button(&cycle_config,cycles,valid_cycles,button,mask);
}

int af_hold_save(z72_u32 button,z72_u32 target)
{
    return save_button(&hold_config,holds,valid_holds,button,target);
}

/* Stock 0.45 can store subject variants as separate bits. Collapse them
 * when reading, without rewriting the card or changing AFDETECT. */
static int readable_cycles(const z72_u32 *words,z72_u32 count)
{
    if (count!=Z72_F2_BUTTONS) return 0;
    for (z72_u32 i=0;i<count;++i)
        if (words[i]>>Z72_AF_MAX) return 0;
    return 1;
}

void af_shortcut_load(void)
{
    z72_u32 saved[Z72_F2_BUTTONS];
    if (extension_settings_load_record(&cycle_config,saved,Z72_F2_BUTTONS,readable_cycles))
        for (z72_u32 i=0;i<Z72_F2_BUTTONS;++i) {
            z72_u32 mask=0;
            for (z72_u32 id=1;id<=Z72_AF_MAX;++id)
                if (saved[i]&af_cycle_bit(id)) mask|=af_cycle_bit(z72_photo_af_legacy_target(id));
            cycles[i]=mask;
        }
    if (extension_settings_load_record(&hold_config,saved,Z72_F2_BUTTONS,valid_holds))
        for (z72_u32 i=0;i<Z72_F2_BUTTONS;++i) holds[i]=saved[i];
    int word=extension_settings_select(&config);
    __atomic_store_n(&assignments,word<0 ? 0u : (z72_u32)word,__ATOMIC_RELEASE);
    for (unsigned slot=0;slot<2;++slot) {
        word=extension_settings_select(&extra_configs[slot]);
        __atomic_store_n(&extra_assignments[slot],word<0 ? 0u : (z72_u32)word,__ATOMIC_RELEASE);
    }
}

z72_u32 af_shortcut_target(z72_u32 button)
{
    if (button>=Z72_F2_BUTTONS) return 0;
    if (button>=Z72_F2_NATIVE_BUTTONS) {
        unsigned slot=button>=Z72_F2_UP_BUTTON;
        unsigned shift=5*(button-(slot ? Z72_F2_UP_BUTTON : Z72_F2_NATIVE_BUTTONS));
        z72_u32 word=__atomic_load_n(&extra_assignments[slot],__ATOMIC_ACQUIRE);
        z72_u32 target=(word>>shift)&31u;
        return z72_photo_af_legacy_target(target);
    }
    z72_u32 word=__atomic_load_n(&assignments,__ATOMIC_ACQUIRE);
    z72_u32 target=((word>>(4*button))&15u)|(((word>>(EXTRA_BIT+button))&1u)<<4);
    return z72_photo_af_legacy_target(target);
}

int af_shortcut_save(z72_u32 button,z72_u32 target)
{
    if (button>=Z72_F2_BUTTONS || (target && !z72_photo_af_name(target))) return 0;
    if (button>=Z72_F2_NATIVE_BUTTONS) {
        unsigned slot=button>=Z72_F2_UP_BUTTON;
        unsigned shift=5*(button-(slot ? Z72_F2_UP_BUTTON : Z72_F2_NATIVE_BUTTONS));
        z72_u32 previous=__atomic_load_n(&extra_assignments[slot],__ATOMIC_ACQUIRE);
        z72_u32 updated=(previous&~(31u<<shift))|(target<<shift);
        if (previous==updated) return 1;
        if (!extension_settings_save(&extra_configs[slot],updated)) return 0;
        __atomic_store_n(&extra_assignments[slot],updated,__ATOMIC_RELEASE);
        return 1;
    }
    unsigned shift=4*button;
    unsigned high=EXTRA_BIT+button;
    z72_u32 previous=__atomic_load_n(&assignments,__ATOMIC_ACQUIRE);
    z72_u32 updated=(previous&~((15u<<shift)|(1u<<high)))|((target&15u)<<shift)|((target>>4)<<high);
    if (previous==updated) return 1;
    if (!extension_settings_save(&config,updated)) return 0;
    __atomic_store_n(&assignments,updated,__ATOMIC_RELEASE);
    return 1;
}
