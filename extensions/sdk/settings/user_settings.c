/* SPDX-License-Identifier: MIT */
#include "user_settings.h"
#include "extension_settings_internal.h"
#include "features.h"
#include "inline_call.h"
#include "movie_menu.h"
#include "photo_menu.h"

typedef z72_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum { SLOT_COUNT=Z72_SETTINGS_USER_SLOTS, PROFILE_COUNT=48 };
enum { RESET_OTHER_HOOK, RESET_ACTIVE_HOOK, HOOK_COUNT };
enum { SAVE_EVENTS=17, SAVE_OK=5, SAVE_TOUCH=14 };

struct record {
    u32 count,words[Z72_SETTINGS_RECORD_WORDS];
};

struct profile_state {
    const struct extension_settings_profile *profile;
    const struct z72_feature_setup *setup;
    struct record saved[SLOT_COUNT+1],current;
    int pending;
    u32 retry_after;
};

static struct profile_state profiles[PROFILE_COUNT];
static u32 profile_count,current_slot,busy,pending_hooks,requested_resets;
static u32 restore_after;
static int restore_waiting;
static int save_pages_ready;
static const struct {
    u32 header,stock_maps,stock_confirm;
} save_pages[SLOT_COUNT]={
    {0xb1853edcu,0x11810dd4u,0x106fb97fu},
    {0xb1853ef4u,0x11810ddcu,0x106fb997u},
    {0xb1853f0cu,0x11810de4u,0x106fb9afu},
};
static struct {
    u32 maps[2],events[SAVE_EVENTS][4];
} save_items[SLOT_COUNT];
/* The menu tail-calls the first entry for an inactive slot. The active-slot
 * request returns through the second call before native completion is signaled. */
static const struct z72_inline_site reset_other_site={
    .site=0x103e3e38u,.original=0x4604b510u,.continuation=0xf77d48d7u,.island=0x100ffeb8u,
};
static const struct z72_inline_site reset_active_site={
    .site=0x1042f3fcu,.original=0xfef6f7ffu,.continuation=0x46052c03u,.island=0x100ffec0u,
};

static int record_valid(const struct extension_settings_profile *profile,const u32 *words,u32 count)
{
    return count && count<=profile->count && extension_settings_record_valid(profile->file,words,count,profile->valid);
}

static void copy_record(struct record *record,const u32 *words,u32 count)
{
    record->count=count;
    for (u32 i=0;i<count;++i) record->words[i]=words[i];
}

static void select_record(struct profile_state *state,const u32 *words,u32 count)
{
    copy_record(&state->current,words,count);
    if (state->profile->apply) state->profile->apply(words,count);
    else state->pending=1;
}

static void refresh_status(const struct z72_feature_setup *setup)
{
    if (!setup || !setup->value) return;
    if (setup->group==Z72_PHOTO_GROUP) z72_photo_menu_refresh_status(setup);
    if (setup->group==Z72_MOVIE_GROUP || setup->group==Z72_MOVIE_BOTTOM_GROUP)
        z72_movie_menu_refresh_status(setup);
    if (setup->group==Z72_SETUP_GROUP || setup->group==Z72_SETUP_BOTTOM_GROUP)
        z72_setup_menu_refresh_status(setup);
}

static int same_record(const struct record *record,const u32 *words,u32 count)
{
    if (record->count!=count) return 0;
    for (u32 i=0;i<count;++i) if (record->words[i]!=words[i]) return 0;
    return 1;
}

static void apply_slot(u32 slot,int refresh)
{
    for (u32 i=0;i<profile_count;++i) {
        struct profile_state *state=&profiles[i];
        const struct record *record=&state->saved[slot];
        const struct extension_settings_profile *profile=state->profile;
        if (!refresh && !slot && profile->snapshot &&
            (!profile->resume_on_boot || !profile->resume_on_boot(record->words[0]))) continue;
        int inherited=!record->count;
        if (inherited) record=&state->saved[0];
        const u32 *words=record->words;
        u32 mask=profile->user_slot_selection_mask,value;
        if (inherited && mask) {
            value=words[0]&~mask;
            words=&value;
        }
        if (same_record(&state->current,words,record->count) && !profile->restore) continue;
        select_record(state,words,record->count);
        if (refresh && !state->pending) refresh_status(state->setup);
    }
    current_slot=slot;
    restore_waiting=0;
}

static u32 read_slot(void)
{
    u32 mode=CALL(0x1063c7d5u,u32,u32)(0); /* Native U1/U2/U3 are 7/8/9. */
    return mode>9 ? current_slot : mode>=7 ? mode-6 : 0;
}

static void snapshot_regular(int entering_user)
{
    /* Both live display passes and menu events can request an update. */
    enum { SAMPLE_MS=50, RETRY_MS=1000 };
    static u32 last_sample;
    u32 now=CALL(0x1062e59du,u32,void)();
    if (!entering_user && last_sample && now-last_sample<SAMPLE_MS) return;
    last_sample=now;
    for (u32 i=0;i<profile_count;++i) {
        struct profile_state *state=&profiles[i];
        const struct extension_settings_profile *profile=state->profile;
        if (!profile->regular_snapshot || state->pending) continue;
        if (!entering_user && state->retry_after && (int)(now-state->retry_after)<0) continue;
        u32 previous=state->saved[0].words[0],value=previous;
        if (!profile->regular_snapshot(&value,entering_user) ||
            (value==previous && !state->retry_after) || !record_valid(profile,&value,1)) continue;
        /* Keep the return value in RAM even if the card fails. Retry only
         * from a safe regular-mode sample, never from inside a U slot. */
        state->saved[0].words[0]=value;
        copy_record(&state->current,&value,1);
        state->retry_after=0;
        if (!extension_settings_write_slot(profile->file,&value,1,profile->valid,0)) {
            state->retry_after=now+RETRY_MS;
            if (!state->retry_after) state->retry_after=1; /* Zero means clean, including at clock wrap. */
        }
    }
}

static void update_slot(void)
{
    u32 slot=read_slot();
    if (slot==current_slot) return;
    if (!current_slot) snapshot_regular(1);
    apply_slot(slot,1);
}

static void restore_pending(void)
{
    u32 now=0;
    if (restore_waiting) {
        now=CALL(0x1062e59du,u32,void)();
        if ((int)(now-restore_after)<0) return;
    }
    int pending=0;
    for (u32 i=0;i<profile_count;++i) {
        struct profile_state *state=&profiles[i];
        if (!state->pending) continue;
        if (state->profile->restore(state->current.words,state->current.count)) {
            state->pending=0;
            refresh_status(state->setup);
        } else pending=1;
    }
    if (pending) restore_after=CALL(0x1062e59du,u32,void)()+100u;
    restore_waiting=pending;
}

static int lock(void) { return !__atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE); }
static void unlock(void) { __atomic_store_n(&busy,0,__ATOMIC_RELEASE); }

static u32 cache_present;

static int invalidate_cache(u32 slot)
{
    if (!slot || !(cache_present&(1u<<(slot-1)))) return 1;
    if (!extension_settings_discard_cache(slot)) return 0;
    cache_present&=~(1u<<(slot-1));
    return 1;
}

static void finish_resets(void)
{
    if (!__atomic_load_n(&requested_resets,__ATOMIC_ACQUIRE)) return;
    u32 requests=__atomic_exchange_n(&requested_resets,0,__ATOMIC_ACQ_REL);
    for (u32 slot=1;slot<=SLOT_COUNT;++slot) {
        if (!(requests&(1u<<slot))) continue;
        int cleared=invalidate_cache(slot) && extension_settings_clear_slot(slot);
        for (u32 i=0;i<profile_count;++i) {
            struct profile_state *state=&profiles[i];
            const struct extension_settings_profile *profile=state->profile;
            struct record *record=&state->saved[slot];
            record->count=cleared ? 0 : extension_settings_read_slot(profile->file,record->words,
                                                                     profile->count,profile->valid,slot);
        }
        if (current_slot==slot) apply_slot(slot,1);
    }
}

void z72_user_settings_finish_resets(void)
{
    if (!__atomic_load_n(&requested_resets,__ATOMIC_ACQUIRE) || !lock()) return;
    finish_resets();
    unlock();
}

static int write_profile(struct profile_state *state,const u32 *words,u32 count,u32 slot)
{
    const struct extension_settings_profile *profile=state->profile;
    if (!invalidate_cache(slot)) return 0;
    if (!extension_settings_write_slot(profile->file,words,count,profile->valid,slot)) return 0;
    copy_record(&state->saved[slot],words,count);
    return 1;
}

static int save_slot_profile(struct profile_state *state,u32 slot)
{
    const struct extension_settings_profile *profile=state->profile;
    if (!profile->snapshot)
        return write_profile(state,state->current.words,state->current.count,slot);
    u32 words[Z72_SETTINGS_RECORD_WORDS];
    u32 count=profile->count;
    if (!profile->snapshot(words,count) || !write_profile(state,words,count,slot)) return 0;
    if (slot==current_slot) {
        copy_record(&state->current,words,count);
        state->pending=0;
    }
    return 1;
}

static int save_profile(const struct extension_settings_file *file,const u32 *words,u32 count,
                        extension_record_valid valid)
{
    u32 i=0;
    while (i<profile_count && profiles[i].profile->file!=file) ++i;
    if (i==profile_count) return -1;
    struct profile_state *state=&profiles[i];
    if (count>state->profile->count || !extension_settings_record_valid(file,words,count,valid) ||
        !record_valid(state->profile,words,count) || !lock()) return 0;
    finish_resets();
    if (extension_settings_module_drive()) update_slot();
    int saved=1;
    int changed=!same_record(&state->current,words,count);
    if (current_slot || changed) saved=write_profile(state,words,count,current_slot);
    if (saved && changed) {
        copy_record(&state->current,words,count);
        if (state->profile->apply) state->profile->apply(words,count);
    }
    if (saved) state->pending=0;
    unlock();
    return saved;
}

static int same_stem(const char *a,const char *b)
{
    for (u32 i=0;i<sizeof(profiles[0].profile->file->stem);++i) {
        unsigned char x=a[i],y=b[i];
        if (x>='a' && x<='z') x-='a'-'A';
        if (y>='a' && y<='z') y-='a'-'A';
        if (x!=y) return 0;
        if (!x) break;
    }
    return 1;
}

#include "user_profile_cache.h"

int z72_user_settings_load(void)
{
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        const struct extension_settings_profile *profile=feature->settings_profiles;
        for (;profile && profile->file;++profile) {
            if (profile_count==PROFILE_COUNT || (profile->apply && profile->restore) ||
                (profile->user_slot_selection_mask && profile->count!=1) ||
                ((profile->regular_snapshot || profile->resume_on_boot) &&
                 (!profile->snapshot || !profile->restore || profile->count!=1)) ||
                (!profile->apply && !profile->restore) || !profile->defaults ||
                profile->count>Z72_SETTINGS_RECORD_WORDS || !record_valid(profile,profile->defaults,profile->count)) return 0;
            for (u32 j=0;j<profile_count;++j)
                if (same_stem(profiles[j].profile->file->stem,profile->file->stem)) return 0;
            struct profile_state *state=&profiles[profile_count++];
            state->profile=profile;
            state->setup=feature->setup;
            struct record *normal=&state->saved[0];
            normal->count=extension_settings_load_record(profile->file,normal->words,profile->count,profile->valid);
            if (!normal->count) copy_record(normal,profile->defaults,profile->count);
        }
    }
    if (!profile_count) return 1;
    extension_settings_route_saves(save_profile);
    if (extension_settings_module_drive()) {
        for (u32 slot=1;slot<=SLOT_COUNT;++slot) {
            if (!extension_settings_slot_exists(slot)) continue;
            u32 start=CALL(0x1062e59du,u32,void)();
            load_user_slot(slot);
            extension_settings_account_user_ms(CALL(0x1062e59du,u32,void)()-start);
        }
        pending_hooks=(1u<<HOOK_COUNT)-1u;
    }
    apply_slot(extension_settings_module_drive() ? read_slot() : 0,0);
    return 1;
}

static u32 save_slot(u32 slot)
{
    /* The native service releases its settings mutex before the CFG writes. */
    u32 (*native)(u32)=CALL(0x103e3e1du,u32,u32);
    if (!lock()) return 0;
    finish_resets();
    update_slot();
    u32 result=native(slot);
    if (result) {
        for (u32 i=0;i<profile_count;++i)
            if (!save_slot_profile(&profiles[i],slot)) result=0;
    }
    unlock();
    return result;
}

#define SAVE_CONFIRM(slot) \
static u32 save_to_u##slot(u32 a,u32 b,u32 c,u32 d) \
{ (void)a; (void)b; (void)c; (void)d; return save_slot(slot); }
SAVE_CONFIRM(1)
SAVE_CONFIRM(2)
SAVE_CONFIRM(3)
#undef SAVE_CONFIRM

void z72_user_settings_publish(void)
{
    static const z72_menu_callback callbacks[]={save_to_u1,save_to_u2,save_to_u3};
    if (!profile_count || !extension_settings_module_drive() || save_pages_ready) return;
    for (u32 i=0;i<SLOT_COUNT;++i) {
        const volatile u32 *header=(const volatile u32 *)save_pages[i].header;
        if (header[4]!=save_pages[i].stock_maps || header[5]!=0x20002u) return;
        const u32 *maps=(const u32 *)header[4];
        const u32 (*events)[4]=(const u32 (*)[4])maps[0];
        if (events[SAVE_OK][0]!=0x257u || events[SAVE_TOUCH][0]!=0x27du ||
            events[SAVE_OK][1]!=save_pages[i].stock_confirm || events[SAVE_TOUCH][1]!=save_pages[i].stock_confirm ||
            events[SAVE_EVENTS-1][0]!=0x31au) return;
        for (u32 row=0;row<SAVE_EVENTS;++row)
            for (u32 word=0;word<4;++word) save_items[i].events[row][word]=events[row][word];
        save_items[i].events[SAVE_OK][1]=save_items[i].events[SAVE_TOUCH][1]=(u32)callbacks[i];
        save_items[i].maps[0]=(u32)save_items[i].events;
        save_items[i].maps[1]=maps[1];
    }
    /* Only the confirmation row is redirected. The cancel row uses its stock map. */
    for (u32 i=0;i<SLOT_COUNT;++i)
        __atomic_store_n((volatile u32 *)save_pages[i].header+4,(u32)save_items[i].maps,__ATOMIC_RELEASE);
    save_pages_ready=1;
}

__attribute__((naked)) static u32 native_reset_other(u32 slot __attribute__((unused)))
{
    __asm volatile("push {r4,lr}\n mov r4,r0\n ldr.w pc, 1f\n .p2align 2\n"
                   "1: .word 0x103e3e3d");
}

static u32 reset_other(u32 slot)
{
    u32 result=native_reset_other(slot);
    if (result && slot && slot<=SLOT_COUNT)
        __atomic_fetch_or(&requested_resets,1u<<slot,__ATOMIC_RELEASE);
    return result;
}

static u32 reset_active(u32 request)
{
    u32 result=CALL(0x1042f1edu,u32,u32)(request);
    /* The reset worker dispatches operations 15–17 for U1–U3. */
    u32 operation=request&255u;
    if (result && operation>=0x0fu && operation<=0x11u)
        __atomic_fetch_or(&requested_resets,1u<<(operation-0x0eu),__ATOMIC_RELEASE);
    return result;
}

void z72_user_settings_update(void)
{
    static const struct {
        const struct z72_inline_site *site;
        u32 (*callback)(u32);
    } hooks[HOOK_COUNT]={
        [RESET_OTHER_HOOK]={&reset_other_site,reset_other},
        [RESET_ACTIVE_HOOK]={&reset_active_site,reset_active},
    };
    if (!profile_count || !lock()) return;
    for (u32 i=0;pending_hooks && i<HOOK_COUNT;++i) {
        u32 bit=1u<<i;
        if (!(pending_hooks&bit)) continue;
        enum z72_inline_result result=i==RESET_ACTIVE_HOOK ?
            z72_inline_call_install(hooks[i].site,(u32)hooks[i].callback) :
            z72_inline_entry_install(hooks[i].site,(u32)hooks[i].callback);
        if (result==Z72_INLINE_BUSY) continue;
        pending_hooks&=~bit;
    }
    finish_resets();
    if (extension_settings_module_drive()) {
        update_slot();
        if (!current_slot) snapshot_regular(0);
    }
    restore_pending();
    unlock();
}
