/* SPDX-License-Identifier: MIT */
#include "flexible.h"
#include "extension_settings.h"
#include "np3_calibration.h"
#include "color_publisher.h"
#include "diagnostics.h"
#include "../live_lut/isp_peer.h"
#include "../live_lut/full_master.h"
#include "../live_lut/lut_peer.h"

#define CLOUD_PC_PHOTO_DESCRIPTOR 0xb29a33d0u
static void cloud_refresh_selection(void);
static void cloud_before_capture(void);
static void cloud_note_live_update(void);
static void cloud_live_published(const u32 *root,const struct z72_style_transaction *transaction);
static const struct z72_style_fixed *cloud_active_style(void);
static enum z72_style_chroma_mode cloud_active_chroma(void);
static int cloud_active_lut(void);

#define CLOUD_LIVE_CONTROLLER 0xb238d458u
#define CLOUD_PC_BASE_VALUE 0xb2551958u
#define CLOUD_PC_EFFECTIVE_BASE 0xb2551b9cu
#define CLOUD_RESTORE_INTERVAL 250u
#define CLOUD_RESTORE_REFRESH_LIMIT 4u

#define CLOUD_CAPTURE_POLICY (*(volatile unsigned char *)0xb20d2cc2u)
#define CLOUD_CAPTURE_ACTION 0x10268d6bu
#define CLOUD_ROOT_WORDS 53u
#define CLOUD_PUBLISH_TARGETS 0xb18095c4u

/* Hook the running update inside the writer shared by photo and movie. */
static const struct z72_inline_site cloud_update_site={
    .site=0x10268cc0u,.original=0xfc01f057u,.continuation=0x1144f8d6u,.island=0x100fffb8u
};
static const struct z72_inline_site cloud_legacy_curve_site={
    .site=0x103d685cu,.original=0xfd56f7ffu,.continuation=0x46012201u,.island=0x100ffd60u
};
static const u32 cloud_capture_slots[]={
    0xb2bc85d0u,0xb2bd1568u,0xb2bd1d74u,0xb2bd2698u,0xb2bd4894u
};
static u32 cloud_publisher_active;
u32 cloud_legacy_curves_ready;
struct cloud_style_storage *cloud_style;
/* Controllers are locked before this mutex. Publication never locks them. */
u32 cloud_style_mutex[2];
/* Low two bits hold the original policy plus one. Bit 2 marks peer routing. */
enum { CLOUD_POLICY_PEER=4u, CLOUD_POLICY_CHANGING=8u };
static u32 cloud_capture_policy_owner;
static u32 cloud_active;
static u32 cloud_style_enabled;
static u32 cloud_lut_preview;
static u32 cloud_lut_base_choice=CLOUD_PC_STANDARD_INDEX;
static u32 cloud_lut_strength_step=LUT_STRENGTH_MAX;
/* Protect the same-slot rebuild across native descriptor publications. */
static u32 cloud_rebase_profile,cloud_rebase_submitted;
static u32 cloud_isp_peer_active;
static u32 cloud_publish_base[2]={UINT32_MAX,UINT32_MAX};
static u32 cloud_applied[2],cloud_deferred[2];

/* Shared video callbacks can give the native router back without waiting
 * for a photo publisher that still holds the style mutex. */
static void cloud_release_capture_policy(void)
{
    u32 owner=__atomic_load_n(&cloud_capture_policy_owner,__ATOMIC_ACQUIRE);
    if(!owner || owner==CLOUD_POLICY_CHANGING ||
       !__atomic_compare_exchange_n(&cloud_capture_policy_owner,&owner,CLOUD_POLICY_CHANGING,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return;
    unsigned char expected=(owner&CLOUD_POLICY_PEER) ? 2 : 1;
    __atomic_compare_exchange_n(&CLOUD_CAPTURE_POLICY,&expected,(unsigned char)((owner&3u)-1u),0,
                                __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    __atomic_store_n(&cloud_capture_policy_owner,0,__ATOMIC_RELEASE);
}

static u32 cloud_pipeline_photo(void)
{
    if(cloud_photo_mode()) return 1;
    cloud_release_capture_policy();
    return 0;
}

/* Native policy 0 selects automatically, 1 is local and 2 is peer.
 * Retain the original value across direct B/L transitions. */
static u32 cloud_set_capture_policy(u32 policy)
{
    if(!policy || !cloud_pipeline_photo()) {
        cloud_release_capture_policy();
        return policy;
    }
    u32 owner=__atomic_load_n(&cloud_capture_policy_owner,__ATOMIC_ACQUIRE);
    if(owner==CLOUD_POLICY_CHANGING) return 1;
    unsigned char previous=(owner&CLOUD_POLICY_PEER) ? 2 : 1;
    if(owner && previous==policy) return CLOUD_CAPTURE_POLICY!=policy;
    if(!__atomic_compare_exchange_n(&cloud_capture_policy_owner,&owner,CLOUD_POLICY_CHANGING,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return 1;
    unsigned char current=owner ? previous : CLOUD_CAPTURE_POLICY;
    if(current>2 || !cloud_photo_mode() ||
       !__atomic_compare_exchange_n(&CLOUD_CAPTURE_POLICY,&current,(unsigned char)policy,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        __atomic_store_n(&cloud_capture_policy_owner,owner,__ATOMIC_RELEASE);
        if(!cloud_photo_mode()) cloud_release_capture_policy();
        return 1;
    }
    u32 original=owner ? (owner&3u) : (u32)current+1u;
    u32 next=original|(policy==2 ? CLOUD_POLICY_PEER : 0);
    __atomic_store_n(&cloud_capture_policy_owner,next,__ATOMIC_RELEASE);
    return !cloud_pipeline_photo();
}

static u32 cloud_capture_action(void *context,u32 a,u32 b,u32 c)
{
    u32 cell=(u32)context;
    if(cloud_pipeline_photo() && z72_style_ram(cell,0x78)) {
        u32 root=WORD(cell+12);
        if(z72_style_ram(root,0x274) && !WORD(cell+4) &&
           !*(const unsigned char *)(cell+0x74) &&
           (*(const unsigned char *)(root+13)!=0x12 || WORD(root+0x270)))
            cloud_before_capture();
    }
    return FN(CLOUD_CAPTURE_ACTION,u32,void *,u32,u32,u32)(context,a,b,c);
}

static u32 cloud_publish_target(u32 bank)
{
    return WORD(CLOUD_PUBLISH_TARGETS+4u*(bank+1u));
}

/* The live preview is a fit. Interpolate its correction tables, while
 * the still JPEG blends the output of the complete 3D lookup. */
static const struct z72_style_fixed *cloud_scaled_preview(const struct z72_style_fixed *style,u32 weight)
{
    static const struct z72_style_fixed *previous;
    static struct z72_style_fixed scaled;
    static u32 previous_weight;
    if(previous!=style || previous_weight!=weight) {
        for(u32 channel=0;channel<3;++channel)
            for(u32 node=0;node<129;++node) {
                u32 identity=node==128 ? 4095u : node*32u;
                scaled.rgb[channel][node]=(identity*(LUT_WEIGHT_FULL-weight)+
                    style->rgb[channel][node]*weight+LUT_WEIGHT_FULL/2)>>8;
            }
        for(u32 row=0;row<6;++row)
            for(u32 node=0;node<32;++node)
                scaled.cpxs_delta[row][node]=(style->cpxs_delta[row][node]*(int)weight+
                    LUT_WEIGHT_FULL/2)>>8;
        previous=style;
        previous_weight=weight;
    }
    return &scaled;
}

static u32 cloud_publish(u32 handle,const u32 *root,u32 a,u32 b)
{
    if(!__atomic_load_n(&cloud_publisher_active,__ATOMIC_ACQUIRE) || !cloud_pipeline_photo())
        return z72_color_publisher_forward(handle,root,a,b);
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if(!cloud_pipeline_photo()) {
        FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
        return z72_color_publisher_forward(handle,root,a,b);
    }
    u32 target=2;
    if((handle==cloud_publish_target(0) || handle==cloud_publish_target(1)) &&
       z72_style_ram(handle,8))
        target=*(const unsigned char *)(handle+4);

    int prepared=-1;
    if(target<2) {
        cloud_refresh_selection();
        /* The shared secondary branch only uploads unrelated native data. */
        if(!(target==1 && z72_style_ram((u32)root,CLOUD_ROOT_WORDS*4) && root[51])) {
            struct z72_style_state *state=&cloud_style->states[target];
            u32 base=WORD(CLOUD_PC_EFFECTIVE_BASE);
            if(cloud_publish_base[target]!=base) {
                cloud_publish_base[target]=base;
                state->rgb_valid=state->cpxs_valid=state->matrix_valid=state->tone_valid=0;
            }
            int lut=cloud_active_lut();
            int active=cloud_style_enabled && base==cloud_native_base(cloud_active);
            enum z72_style_chroma_mode mode=cloud_active_chroma();
            const struct z72_style_fixed *style=cloud_active_style();
            if(lut) {
                int neutral=cloud_lut_base()==CLOUD_LUT_NEUTRAL;
                if(target) {
                    mode=Z72_STYLE_LUT_BASE;
                    active=active && neutral;
                } else {
                    active=active && cloud_lut_preview_enabled();
                    u32 step=cloud_lut_strength();
                    if(!step) {
                        mode=Z72_STYLE_LUT_BASE;
                        active=active && neutral;
                    } else if(step<LUT_STRENGTH_MAX) {
                        mode=neutral ? Z72_STYLE_LUT_PREVIEW : Z72_STYLE_LUT_NATIVE_PREVIEW;
                        if(active) style=cloud_scaled_preview(style,lut_strength_weight(step));
                    } else {
                        mode=neutral ? Z72_STYLE_LUT_PREVIEW : Z72_STYLE_LUT_NATIVE_PREVIEW;
                    }
                }
            }
            prepared=z72_style_prepare_with_limit(state,&cloud_style->transaction,root,
                style,active,mode,!lut);
        }
    }
    const u32 *forward=prepared==1 ? cloud_style->transaction.root : root;
    u32 result=z72_color_publisher_forward(handle,forward,a,b);
    if(!result && prepared>=0) {
        z72_style_commit(&cloud_style->states[target],&cloud_style->transaction);
        if(cloud_style->transaction.applied) __atomic_add_fetch(&cloud_applied[target],1,__ATOMIC_RELAXED);
        if(cloud_style->transaction.deferred) __atomic_add_fetch(&cloud_deferred[target],1,__ATOMIC_RELAXED);
        if(!target) cloud_live_published(root,&cloud_style->transaction);
    } else if(!result && !target) {
        cloud_live_published(root,0);
    }
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    return result;
}

/* Count the original running updates for the startup rebuild. The native
 * controller reaches the publisher hook from inside its own critical section. */
static u32 cloud_running_update(u32 bank,const void *request)
{
    if(__atomic_load_n(&cloud_publisher_active,__ATOMIC_ACQUIRE) &&
       cloud_pipeline_photo() && bank<=1) cloud_note_live_update();
    return FN(0x102c04c7u,u32,u32,const void *)(bank,request);
}

static u32 cloud_pipeline_prepare(void)
{
    if(CLOUD_CAPTURE_POLICY>2 || !z72_color_publisher_prepare())
        return 1;
    for(u32 i=0;i<sizeof(cloud_capture_slots)/sizeof(cloud_capture_slots[0]);++i)
        if(WORD(cloud_capture_slots[i])!=CLOUD_CAPTURE_ACTION) return 1;
    FN(0x103d58d1u,void,u32 *)(cloud_style_mutex);
    return !cloud_style_mutex[0] || (int)cloud_style_mutex[0]<0 || cloud_style_mutex[1]!=0xffffffffu;
}

static void cloud_pipeline_install(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
    for(u32 i=0;i<sizeof(cloud_capture_slots)/sizeof(cloud_capture_slots[0]);++i)
        WORD(cloud_capture_slots[i])=(u32)cloud_capture_action;
    __atomic_store_n(&cloud_publisher_active,1,__ATOMIC_RELEASE);
}
static u32 cloud_picker_installed;
static u32 cloud_init_started;
static u32 cloud_rendered;
static u32 cloud_rendered_stock_id;
static u32 cloud_live_applied;
static u32 cloud_live_ready;
static u32 cloud_boot_profile,cloud_boot_requests;
static u32 cloud_boot_first_generated,cloud_boot_updates;
u32 cloud_confirmed,cloud_restore_pending,cloud_restore_last_attempt;
static u32 cloud_restore_refreshes;

u32 cloud_lut_preview_enabled(void)
{
    return __atomic_load_n(&cloud_lut_preview,__ATOMIC_ACQUIRE);
}

void cloud_set_lut_preview(u32 enabled)
{
    int running=__atomic_load_n(&cloud_publisher_active,__ATOMIC_ACQUIRE)!=0;
    if(running) FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    __atomic_store_n(&cloud_lut_preview,enabled,__ATOMIC_RELEASE);
    if(running) {
        if(cloud_active_lut()) {
            /* Let the existing live refresh retry publish the new state. */
            __atomic_store_n(&cloud_live_ready,0,__ATOMIC_RELEASE);
            cloud_restore_refreshes=0;
        }
        FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    }
}

u32 cloud_lut_base(void)
{
    return __atomic_load_n(&cloud_lut_base_choice,__ATOMIC_ACQUIRE);
}

void cloud_set_lut_base(u32 base)
{
    int running=__atomic_load_n(&cloud_publisher_active,__ATOMIC_ACQUIRE)!=0;
    if(running) FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if(__atomic_load_n(&cloud_picker_installed,__ATOMIC_ACQUIRE) && cloud_lut_slot(cloud_confirmed)) {
        if(running && cloud_requested_profile()==cloud_confirmed &&
           full_pause_base(cloud_lut_slot(cloud_confirmed))) {
            cloud_rebase_submitted=0;
            __atomic_store_n(&cloud_rebase_profile,cloud_confirmed,__ATOMIC_RELEASE);
        }
        cloud_restore_pending=CLOUD_RESTORE_NEW;
    }
    __atomic_store_n(&cloud_lut_base_choice,base,__ATOMIC_RELEASE);
    if(running) FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
}

u32 cloud_lut_strength(void)
{
    return __atomic_load_n(&cloud_lut_strength_step,__ATOMIC_ACQUIRE);
}

void cloud_set_lut_strength(u32 step)
{
    int running=__atomic_load_n(&cloud_publisher_active,__ATOMIC_ACQUIRE)!=0;
    if(running) FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    __atomic_store_n(&cloud_lut_strength_step,step,__ATOMIC_RELEASE);
    if(running) {
        if(cloud_active_lut()) {
            __atomic_store_n(&cloud_live_ready,0,__ATOMIC_RELEASE);
            cloud_restore_refreshes=0;
        }
        FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    }
}

u32 cloud_photo_mode(void)
{
    return z72_color_photo_mode();
}

u32 cloud_requested_profile(void)
{
    if(!cloud_photo_mode())
        return 0;
    u32 id=__atomic_load_n(&cloud_rendered,__ATOMIC_ACQUIRE);
    if(!id || *(volatile unsigned short *)0xb188b2dau!=
              __atomic_load_n(&cloud_rendered_stock_id,__ATOMIC_RELAXED))
        return 0;
    return id;
}

u32 cloud_selected_profile(void)
{
    u32 id=cloud_requested_profile();
    if(!id)
        return 0;
    const struct cloud_profile *profile=&cloud_catalog->profiles[id-1u];
    const struct cloud_pc_record *owned=&profile->native;
    const volatile struct cloud_pc_record *current=(const void *)CLOUD_PC_PHOTO_DESCRIPTOR;
    u32 base=owned->base;
    u32 native=cloud_native_base(id);
    if(profile->lut_slot && native!=profile->native_index)
        base=*FN(0x103d7013u,const unsigned short *,u32)(native);
    if(current->base!=base)
        return 0;
    if(profile->native_curve && WORD(CLOUD_PC_PHOTO_DESCRIPTOR+0x58)!=(u32)profile->native_curve)
        return 0;
    for(u32 i=0;i<sizeof(owned->name);++i)
        if(current->name[i]!=owned->name[i])
            return 0;
    return id;
}

static int cloud_software_style(u32 index)
{
    return index && (cloud_lut_slot(index) ||
        cloud_catalog->profiles[index-1u].profile.base==Z72_NP3_FLEXIBLE_BASE);
}

/* Native Picture Controls use stock table generation. */
static void cloud_refresh_selection(void)
{
    u32 selected=cloud_selected_profile();
    int enabled=cloud_software_style(selected);
    int ready=enabled && WORD(CLOUD_PC_EFFECTIVE_BASE)==cloud_native_base(selected);
    u32 slot=ready ? cloud_lut_slot(selected) : 0;
    const struct cloud_profile *profile=ready ? &cloud_catalog->profiles[selected-1u] : 0;
    enum z72_style_chroma_mode mode=profile ? profile->chroma : Z72_STYLE_CHROMA_NORMAL;
    if(slot) mode=Z72_STYLE_LUT_BASE;
    /* Native bases feed the stock ISP output into the same JPEG lookup. */
    int replace=profile && (!slot || cloud_lut_base()==CLOUD_LUT_NEUTRAL);
    int peer_ready=z72_isp_peer_set(replace ? &profile->style : 0,mode,profile && !slot);
    u32 policy=slot ? (peer_ready ? 2u : 0u) : (ready && !peer_ready);
    if(cloud_set_capture_policy(policy) || (slot && !peer_ready)) {
        z72_isp_peer_set(0,Z72_STYLE_CHROMA_NORMAL,0);
        selected=0;
        enabled=0;
        peer_ready=0;
    }
    u32 rebase=__atomic_load_n(&cloud_rebase_profile,__ATOMIC_ACQUIRE);
    u32 rendered=__atomic_load_n(&cloud_rendered,__ATOMIC_ACQUIRE);
    int same_slot=rebase && rebase==cloud_confirmed && (!rendered || rendered==rebase) &&
        CLOUD_HALF(0xb188b2dau)==__atomic_load_n(&cloud_rendered_stock_id,__ATOMIC_RELAXED);
    int rebase_ready=cloud_rebase_submitted && slot && selected==rebase && peer_ready &&
        WORD(CLOUD_PC_BASE_VALUE)==cloud_native_base(rebase);
    if(!same_slot || rebase_ready) {
        __atomic_store_n(&cloud_rebase_profile,0,__ATOMIC_RELEASE);
        full_enable(peer_ready ? slot : 0);
    }
    __atomic_store_n(&cloud_isp_peer_active,ready && peer_ready,__ATOMIC_RELEASE);
    cloud_active=selected;
    cloud_style_enabled=enabled;
}

static void cloud_before_capture(void)
{
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    cloud_refresh_selection();
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
}

static const struct z72_style_fixed *cloud_active_style(void)
{
    return cloud_style_enabled ? &cloud_catalog->profiles[cloud_active-1u].style : 0;
}

static enum z72_style_chroma_mode cloud_active_chroma(void)
{
    return cloud_style_enabled ? cloud_catalog->profiles[cloud_active-1u].chroma : Z72_STYLE_CHROMA_NORMAL;
}

static int cloud_active_lut(void)
{
    return cloud_style_enabled && cloud_lut_slot(cloud_active)!=0;
}

void cloud_isp_diagnostics(struct z72_diagnostic_log *log)
{
    struct z72_isp_capture_stats stats={0};
    z72_isp_peer_read_stats(&stats);
    z72_diagnostics_u32(log,"isp_peer_active",__atomic_load_n(&cloud_isp_peer_active,__ATOMIC_ACQUIRE));
    u32 owner=__atomic_load_n(&cloud_capture_policy_owner,__ATOMIC_ACQUIRE);
    z72_diagnostics_u32(log,"isp_local_route",owner>0 && owner<CLOUD_POLICY_PEER);
    z72_diagnostics_u32(log,"isp_preview_applied",__atomic_load_n(&cloud_applied[0],__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"isp_preview_deferred",__atomic_load_n(&cloud_deferred[0],__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"isp_main_capture_applied",__atomic_load_n(&cloud_applied[1],__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"isp_main_capture_deferred",__atomic_load_n(&cloud_deferred[1],__ATOMIC_RELAXED));
    z72_diagnostics_u32(log,"isp_peer_capture_applied",stats.applied[0]+stats.applied[1]);
    z72_diagnostics_u32(log,"isp_peer_capture_deferred",stats.deferred[0]+stats.deferred[1]);
    z72_diagnostics_u32(log,"isp_peer_capture_restored",stats.restored[0]+stats.restored[1]);
}

u32 cloud_native_base(u32 index)
{
    if(!index) return 0;
    const struct cloud_profile *profile=&cloud_catalog->profiles[index-1u];
    u32 choice=cloud_lut_base();
    return profile->lut_slot && choice!=CLOUD_LUT_NEUTRAL ? choice : profile->native_index;
}

/* Wait for four running updates after the first rebuild before retrying. */
static void cloud_note_live_update(void)
{
    if(__atomic_load_n(&cloud_boot_first_generated,__ATOMIC_ACQUIRE) &&
       __atomic_load_n(&cloud_boot_updates,__ATOMIC_RELAXED)<4u)
        __atomic_fetch_add(&cloud_boot_updates,1,__ATOMIC_RELAXED);
}

static u32 cloud_generate_live_color(const u32 *source,const u32 *output)
{
    u32 index=__atomic_load_n(&cloud_boot_profile,__ATOMIC_ACQUIRE);
    u32 requests=__atomic_load_n(&cloud_boot_requests,__ATOMIC_RELAXED);
    const unsigned char *flags=(const unsigned char *)source+0x14;
    if(!cloud_pipeline_photo() || !index || requests>=2 || flags[0] || (flags[1]!=0 && flags[1]!=3) ||
       (requests && (!__atomic_load_n(&cloud_boot_first_generated,__ATOMIC_ACQUIRE) ||
        __atomic_load_n(&cloud_boot_updates,__ATOMIC_RELAXED)<4u)) ||
       WORD(CLOUD_PC_BASE_VALUE) || WORD(CLOUD_PC_EFFECTIVE_BASE) ||
       __atomic_load_n(&cloud_live_ready,__ATOMIC_ACQUIRE)==index ||
       cloud_selected_profile()!=index ||
       !__atomic_compare_exchange_n(&cloud_boot_requests,&requests,requests+1,0,
                                    __ATOMIC_RELAXED,__ATOMIC_RELAXED))
        return z72_color_generate_native(source,output);
    /* The native caller owns this 24-byte record on its stack. Its +0x14
     * reaches the generators as the full-rebuild flag. Mode 3 skips CPXS
     * even with that flag set. Use full mode for this one local request. */
    u32 input[6];
    z72_style_copy(input,source,sizeof(input));
    ((unsigned char *)input)[0x14]=1;
    ((unsigned char *)input)[0x15]=0;
    u32 result=z72_color_generate_native(input,output);
    if(!requests)
        __atomic_store_n(&cloud_boot_first_generated,1,__ATOMIC_RELEASE);
    return result;
}

static void cloud_live_published(const u32 *root,const struct z72_style_transaction *transaction)
{
    u32 applied=transaction && transaction->applied;
    __atomic_store_n(&cloud_live_applied,applied ? cloud_active : 0,__ATOMIC_RELEASE);
    if(!cloud_active)
        return;
    u32 base=cloud_native_base(cloud_active);
    if(WORD(CLOUD_PC_EFFECTIVE_BASE)!=base || !transaction || transaction->deferred)
        return;
    /* A disabled LUT preview acknowledges the native tables after a
     * successful publication, including any cached tables we restored. */
    int ready=cloud_software_style(cloud_active) ?
        applied || (cloud_active_lut() && (!cloud_lut_preview_enabled() || !cloud_lut_strength())) :
        root[25] && root[26];
    if(ready)
        __atomic_store_n(&cloud_live_ready,cloud_active,__ATOMIC_RELEASE);
}

static void cloud_publish_live(u32 previous,u32 index)
{
    if(!previous || previous==index || !index || cloud_native_base(previous) ||
       cloud_native_base(index) || cloud_lut_slot(previous) || cloud_lut_slot(index) ||
       !WORD(CLOUD_LIVE_CONTROLLER+4))
        return;
    /* The previous software preset already used Auto on this live target.
     * Recompose only RGB and CPXS from its cached native originals. */
    FN(0x103d5919u,void,u32)(CLOUD_LIVE_CONTROLLER+8);
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    u32 handle=cloud_publish_target(0);
    if(WORD(CLOUD_LIVE_CONTROLLER+4) && z72_style_ram(handle,8) &&
       !CLOUD_BYTE(handle+4) && !WORD(CLOUD_PC_EFFECTIVE_BASE) &&
       cloud_live_applied==previous && cloud_active==index &&
       cloud_selected_profile()==index && cloud_style_enabled) {
        u32 root[CLOUD_ROOT_WORDS];
        FN(0x10361035u,void,void *,u32)(root,sizeof(root));
        if(z72_style_prepare(&cloud_style->states[0],&cloud_style->transaction,root,cloud_active_style(),
                              1,cloud_active_chroma())==1 && cloud_style->transaction.applied) {
            z72_color_publisher_rgb(handle,cloud_style->transaction.rgb_pointers,cloud_style->states[0].matrix);
            for(u32 i=0;i<12;++i)
                FN(0x1036bf89u,void,u32,u32,u32)(handle,i,cloud_style->transaction.cpxs_pointers[i]);
            /* Stock live action finishes with this target's commit. Do not
             * send a new frame, touch the capture target, or change routing. */
            FN(0x102e5489u,void,void)();
            z72_style_commit(&cloud_style->states[0],&cloud_style->transaction);
            __atomic_store_n(&cloud_live_applied,index,__ATOMIC_RELEASE);
            __atomic_store_n(&cloud_live_ready,index,__ATOMIC_RELEASE);
        }
    }
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    FN(0x103d58fbu,void,u32)(CLOUD_LIVE_CONTROLLER+8);
}

static __attribute__((naked)) u32 cloud_build_legacy_descriptor(u32 base,const struct cloud_profile *profile)
{
    /* The profile begins with the native record. Preserve its address in
     * the original builder's saved r4 and mark this call with its return PC. */
    __asm__ volatile("push {r4, lr}\n mov r4, r1\n movs r2, #0\n"
                     "movw r3, #0x6799\n movt r3, #0x103d\n blx r3\n"
                     ".Lcloud_legacy_descriptor_return:\n pop {r4, pc}\n");
}

static __attribute__((used,noinline)) u32 cloud_set_legacy_curve(u32 descriptor,
                                                               const struct cloud_profile *profile)
{
    /* The photo descriptor mutex is held here, before the native edit
     * notification. The curve stays in the catalog, outside the C slots. */
    if(profile && descriptor==CLOUD_PC_PHOTO_DESCRIPTOR) {
        static u32 revision=0x40000000u;
        WORD(descriptor+0x58)=(u32)profile->native_curve;
        WORD(descriptor+0x5c)=++revision;
    }
    return FN(0x103d630du,u32,u32)(descriptor);
}

static __attribute__((naked)) u32 cloud_legacy_curve_hook(u32 descriptor)
{
    /* The stock builder has pushed r4-r8 and LR. */
    __asm__ volatile("adr.w r2, .Lcloud_legacy_descriptor_return\n adds r2, #1\n"
                     "ldr r1, [sp, #20]\n cmp r1, r2\n ite eq\n"
                     "ldreq r1, [sp]\n movne r1, #0\n b.w cloud_set_legacy_curve\n");
}

static u32 cloud_set_preview_descriptor(u32 index,u32 base,u32 stock_id)
{
    const struct cloud_profile *profile=&cloud_catalog->profiles[index-1u];
    const struct cloud_pc_record *native=&profile->native;
    struct cloud_pc_record lut_native;
    if(profile->lut_slot && base!=profile->native_index) {
        if(FN(0x103d72d1u,u32,u32,struct cloud_pc_record *)(base,&lut_native)!=1) return 0;
        z72_style_copy(lut_native.name,native->name,sizeof(lut_native.name));
        lut_native.named=1;
        native=&lut_native;
    }
    /* Bank 0 is photo. The native builder leaves the active ID and C slots
     * alone and serializes the descriptor update with its own mutex. */
    if(profile->native_curve) {
        if(cloud_build_legacy_descriptor(base,profile)!=1) return 0;
    } else if(FN(0x103d6799u,u32,u32,const struct cloud_pc_record *,u32)(base,native,0)!=1) {
        return 0;
    }
    __atomic_store_n(&cloud_rendered_stock_id,stock_id,__ATOMIC_RELAXED);
    __atomic_store_n(&cloud_rendered,index,__ATOMIC_RELEASE);
    return 1;
}

void cloud_preview(u32 index)
{
    if(!cloud_photo_mode())
        return;
    if(index && cloud_prepare_style(index))
        index=0;
    u32 previous=cloud_selected_profile();
    u32 wheel=cloud_i_wheel_active() || cloud_shortcut_owns_lock();
    if(!wheel)
        FN(0x106b91a1u,void,u32)(0x5f);
    __atomic_store_n(&cloud_rendered,0,__ATOMIC_RELEASE);
    u32 surrogate=0;
    if(cloud_lut_slot(index) || (previous && cloud_lut_slot(previous)) ||
       (index && cloud_catalog->profiles[index-1u].native_curve) ||
       (previous && cloud_catalog->profiles[previous-1u].native_curve))
        z72_color_request_full(1);
    if(index) {
        surrogate=cloud_native_base(index);
        if(!cloud_set_preview_descriptor(index,surrogate,CLOUD_HALF(0xb188b2dau)))
            index=0;
    }
    if(!index)
        FN(0x1063cc75u,u32,u32)(FN(0x1063cc51u,u32,void)());
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if(index!=__atomic_load_n(&cloud_rebase_profile,__ATOMIC_ACQUIRE))
        __atomic_store_n(&cloud_rebase_profile,0,__ATOMIC_RELEASE);
    __atomic_store_n(&cloud_live_ready,0,__ATOMIC_RELEASE);
    cloud_restore_refreshes=0;
    cloud_refresh_selection();
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    if(index) {
        /* The descriptor builder only publishes the edited flag (0x1684).
         * The photo graph also reads the runtime base selector (0x1677). */
        FN(0x10100641u,u32,u32,u32,u32)(0x1677u,surrogate,1);
        if(index==__atomic_load_n(&cloud_rebase_profile,__ATOMIC_ACQUIRE)) {
            FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
            cloud_rebase_submitted=1;
            cloud_refresh_selection();
            FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
        }
    }
    if(!wheel)
        FN(0x106b91c5u,void,u32)(0x5f);
    cloud_publish_live(previous,index);
}

/* Run before publishing the UI callbacks. An already active Auto graph can
 * accept the saved descriptor from the SD task. Its native builder queues
 * the edit notification; no scene transition or base change is needed. */
static void cloud_restore_at_startup(void)
{
    u32 index=cloud_confirmed;
    if(!cloud_catalog_pending || !index ||
       __atomic_load_n(&cloud_boot_profile,__ATOMIC_ACQUIRE)!=index ||
       !cloud_photo_mode() || !WORD(CLOUD_LIVE_CONTROLLER+4) ||
       WORD(CLOUD_PC_BASE_VALUE) || WORD(CLOUD_PC_EFFECTIVE_BASE) ||
       CLOUD_HALF(CLOUD_PC_PHOTO_DESCRIPTOR+0x50)!=CLOUD_PC_AUTO ||
       !WORD(CLOUD_PC_PHOTO_DESCRIPTOR+0x54))
        return;
    u32 stock_id=CLOUD_HALF(0xb188b2dau);
    if(stock_id!=(u32)FN(0x1063cc51u,u32,void)())
        return;
    u32 now=FN(0x1062e59du,u32,void)();
    if(!cloud_set_preview_descriptor(index,0,stock_id))
        return;
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    cloud_refresh_selection();
    if(cloud_active==index) {
        cloud_restore_pending=CLOUD_RESTORE_WAITING;
        cloud_restore_last_attempt=now;
    }
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
}

void cloud_ensure_catalog(void)
{
    if(!cloud_catalog_pending || !cloud_photo_mode() || !cloud_scan_catalog())
        return;
    cloud_catalog_pending=0;
    u32 index=cloud_catalog_match();
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    if(index && cloud_catalog->style_prepared[CLOUD_BOOT_INDEX-1u]) {
        z72_style_copy(&cloud_catalog->profiles[index-1u].style,&cloud_catalog->profiles[CLOUD_BOOT_INDEX-1u].style,
                       sizeof(cloud_catalog->profiles[0].style));
        __atomic_store_n(&cloud_catalog->style_prepared[index-1u],1,__ATOMIC_RELEASE);
    }
    if(index && cloud_rendered==CLOUD_BOOT_INDEX && cloud_catalog->profiles[index-1u].native_curve) {
        /* The active native snapshot still refers to the reserved boot copy. */
        cloud_catalog->profiles[index-1u].native_curve=cloud_catalog->profiles[CLOUD_BOOT_INDEX-1u].native_curve;
    }
    if(cloud_active==CLOUD_BOOT_INDEX && index)
        cloud_active=index;
    if(cloud_confirmed==CLOUD_BOOT_INDEX)
        cloud_confirmed=index;
    if(cloud_rendered==CLOUD_BOOT_INDEX)
        __atomic_store_n(&cloud_rendered,index,__ATOMIC_RELEASE);
    if(cloud_live_applied==CLOUD_BOOT_INDEX)
        __atomic_store_n(&cloud_live_applied,index,__ATOMIC_RELEASE);
    if(__atomic_load_n(&cloud_live_ready,__ATOMIC_ACQUIRE)==CLOUD_BOOT_INDEX)
        __atomic_store_n(&cloud_live_ready,index,__ATOMIC_RELEASE);
    if(__atomic_load_n(&cloud_boot_profile,__ATOMIC_ACQUIRE)==CLOUD_BOOT_INDEX)
        __atomic_store_n(&cloud_boot_profile,index,__ATOMIC_RELEASE);
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    if(index) {
        cloud_save_selection(index);
    } else {
        cloud_restore_pending=CLOUD_RESTORE_DONE;
        cloud_preview(0);
    }
}

void cloud_restore_selection(void)
{
    if(!__atomic_load_n(&cloud_picker_installed,__ATOMIC_ACQUIRE) ||
       !cloud_photo_mode() || !cloud_confirmed || cloud_picker_is_active() || !WORD(CLOUD_LIVE_CONTROLLER+4))
        return;
    /* A deliberate stock selection can move the native slot. Recovery after
     * a successful restore is only for a rebuild of the same native slot. */
    if(!cloud_restore_pending && cloud_requested_profile()!=cloud_confirmed)
        return;
    u32 base=cloud_native_base(cloud_confirmed);
    u32 rebuild=cloud_restore_pending==CLOUD_RESTORE_NEW || cloud_selected_profile()!=cloud_confirmed ||
                WORD(CLOUD_PC_BASE_VALUE)!=base;
    u32 base_ready=!rebuild && WORD(CLOUD_PC_EFFECTIVE_BASE)==base;
    if(base_ready) {
        if(__atomic_load_n(&cloud_live_ready,__ATOMIC_ACQUIRE)==cloud_confirmed) {
            cloud_restore_pending=CLOUD_RESTORE_DONE;
            return;
        }
        if(!cloud_software_style(cloud_confirmed) || cloud_restore_refreshes>=CLOUD_RESTORE_REFRESH_LIMIT)
            return;
    }
    u32 now=FN(0x1062e59du,u32,void)();
    if(cloud_restore_pending==CLOUD_RESTORE_WAITING &&
       now-cloud_restore_last_attempt<CLOUD_RESTORE_INTERVAL)
        return;
    /* Startup can activate the controller before loading the camera's slot. */
    if(CLOUD_HALF(0xb188b2dau)!=(u32)FN(0x1063cc51u,u32,void)())
        return;
    cloud_restore_pending=CLOUD_RESTORE_WAITING;
    cloud_restore_last_attempt=now;
    if(rebuild) {
        cloud_preview(cloud_confirmed);
    } else {
        /* The Auto base can already match while startup publications still
         * omit both color tables. Re-notify the current descriptor and base
         * through the native queue, without changing either property. */
        u32 event=FN(0x101010dfu,u32,u32)(1);
        if(event) {
            FN(0x10101001u,void,u32,u32,u32)(event,0x1677u,base);
            if(base_ready) {
                if(cloud_lut_slot(cloud_confirmed)) z72_color_request_full(1);
                u32 edited=FN(0x1061d413u,u32,u32)(0x1684u);
                FN(0x10101001u,void,u32,u32,u32)(event,0x1684u,edited);
                ++cloud_restore_refreshes;
            }
            FN(0x10100ee1u,u32,u32)(event);
        }
    }
}

void cloud_before_live_update(void)
{
    cloud_shortcut_save();
    if(!cloud_pipeline_photo()) {
        if(__atomic_load_n(&cloud_isp_peer_active,__ATOMIC_ACQUIRE) ||
           __atomic_load_n(&cloud_rebase_profile,__ATOMIC_ACQUIRE)) {
            FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
            __atomic_store_n(&cloud_rebase_profile,0,__ATOMIC_RELEASE);
            full_enable(0);
            z72_isp_peer_set(0,Z72_STYLE_CHROMA_NORMAL,0);
            __atomic_store_n(&cloud_isp_peer_active,0,__ATOMIC_RELEASE);
            FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
        }
        if(__atomic_exchange_n(&cloud_live_ready,0,__ATOMIC_ACQ_REL))
            cloud_restore_refreshes=0;
        return;
    }
    if(!__atomic_load_n(&cloud_picker_installed,__ATOMIC_ACQUIRE)) {
        cloud_start_photo_init();
        return;
    }
    if(cloud_restore_pending==CLOUD_RESTORE_NEW)
        cloud_restore_selection();
}

u32 cloud_picker_ready(void)
{
    return __atomic_load_n(&cloud_picker_installed,__ATOMIC_ACQUIRE);
}

int cloud_install_hook(const struct z72_inline_site *site,u32 target,int entry)
{
    for(u32 attempt=0;attempt<4;++attempt) {
        while(!z72_color_photo_setup_ready()) FN(0x103dc539u,void,u32)(50);
        if(!cloud_menu_ready()) return 0;
        enum z72_inline_result result=entry ? z72_inline_entry_install(site,target) : z72_inline_call_install(site,target);
        if(result!=Z72_INLINE_BUSY) return result==Z72_INLINE_READY;
        FN(0x103dc539u,void,u32)(50);
    }
    return 0;
}

static int cloud_install_publisher(void)
{
    const u32 update=(u32)cloud_running_update;
    if(!cloud_install_hook(&cloud_update_site,update,0)) return 0;
    for(u32 attempt=0;attempt<4;++attempt) {
        while(!z72_color_photo_setup_ready()) FN(0x103dc539u,void,u32)(50);
        if(!cloud_menu_ready()) break;
        enum z72_inline_result result=z72_color_publisher_install(0);
        if(result==Z72_INLINE_READY) {
            z72_color_publisher_bind(cloud_publish);
            return 1;
        }
        if(result!=Z72_INLINE_BUSY) break;
        FN(0x103dc539u,void,u32)(50);
    }
    z72_inline_call_restore(&cloud_update_site,update);
    return 0;
}

static void cloud_init(void)
{
    /* The task may first run after the camera changes modes again. */
    while(!z72_color_photo_setup_ready())
        FN(0x103dc539u,void,u32)(50);
    if(!cloud_menu_ready() || cloud_pipeline_prepare()) return;
    void *owner=cloud_allocate_storage();
    if(!owner) return;
    u32 legacy_hook=(u32)cloud_legacy_curve_hook;
    cloud_legacy_curves_ready=cloud_install_hook(&cloud_legacy_curve_site,legacy_hook,0);
    cloud_confirmed=cloud_scan_profiles();
    if((!cloud_profile_count && !cloud_catalog_pending) || !cloud_install_publisher()) {
        if(cloud_legacy_curves_ready) z72_inline_call_restore(&cloud_legacy_curve_site,legacy_hook);
        cloud_legacy_curves_ready=0;
        cloud_discard_storage(owner);
        return;
    }

    cloud_pipeline_install();
    cloud_restore_pending=cloud_confirmed ? CLOUD_RESTORE_NEW : CLOUD_RESTORE_DONE;
    if(cloud_software_style(cloud_confirmed) && !cloud_lut_slot(cloud_confirmed))
        __atomic_store_n(&cloud_boot_profile,cloud_confirmed,__ATOMIC_RELEASE);
    enum z72_inline_result result=Z72_INLINE_BUSY;
    for(u32 attempt=0;attempt<4 && result==Z72_INLINE_BUSY;++attempt) {
        result=z72_color_generator_install(cloud_generate_live_color,cloud_pipeline_photo);
        if(result==Z72_INLINE_BUSY) FN(0x103dc539u,void,u32)(50);
    }
    if(result!=Z72_INLINE_READY)
        __atomic_store_n(&cloud_boot_profile,0,__ATOMIC_RELEASE);
    if(z72_color_photo_ready()) cloud_restore_at_startup();
    cloud_install_menu();
    __atomic_store_n(&cloud_picker_installed,1,__ATOMIC_RELEASE);
}

static void cloud_init_task(void *unused)
{
    (void)unused;
    cloud_init();
    for(;;) FN(0x101045f1u,void,void)();
}

/* The photo live view and i menu can both start the same background scan. */
void cloud_start_photo_init(void)
{
    if(__atomic_load_n(&cloud_init_started,__ATOMIC_ACQUIRE) || !z72_color_photo_setup_ready() ||
       !extension_settings_module_drive())
        return;
    static u32 task[8],descriptor[7];
    const u32 *source=FN(0x103d3dffu,const u32 *,u32)(0x10005);
    u32 address=(u32)source;
    if((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(descriptor)) ||
        (address>=0xb1800000u && address<=0xb5f00000u-sizeof(descriptor))))
        return;
    if(__atomic_exchange_n(&cloud_init_started,1,__ATOMIC_ACQ_REL))
        return;
    for(u32 i=0;i<7;++i) descriptor[i]=source[i];
    descriptor[0]=(descriptor[0]&~255u)|1u;
    descriptor[2]=16384u;
    descriptor[6]&=0xffffu;
    FN(0x103dc46bu,int,void *,void (*)(void *),void *)(task,cloud_init_task,descriptor);
    if((int)task[0]>0)
        FN(0x103606dfu,int,void *)(task);
}
