/* SPDX-License-Identifier: MIT */
#include "color_publisher.h"
#include "display_state.h"
#include "live_color_action.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

/* Both workers and the two running-update helpers use this C 1.70 entry. */
static const struct z72_inline_site publisher={
    .site=0x102e49feu,.original=0x41f0e92du,.continuation=0x4604460du,.island=0x100fffc8u
};
static u32 checked,installing,installed,filter_mutex[2];
static z72_color_processor processor;
static z72_color_filter final_filter;
static struct z72_live_color live_action;
static u32 generator_installing,generator_ready,full_requested;
static z72_color_generator generator_callback;
static z72_color_photo_guard generator_photo_guard;

static u32 hash(u32 address,u32 bytes)
{
    const volatile unsigned char *p=(const void *)address;
    u32 value=2166136261u;
    for (u32 i=0;i<bytes;++i) value=(value^p[i])*16777619u;
    return value;
}

int z72_color_publisher_prepare(void)
{
    if (__atomic_load_n(&checked,__ATOMIC_ACQUIRE)) return 1;
    if (hash(publisher.site,1372)==0x4e0c5884u &&
        hash(0x103d58d0u,140)==0x555f2eddu && hash(0x103d1e5cu,58)==0x3099b367u)
        __atomic_store_n(&checked,1,__ATOMIC_RELEASE);
    /* Another requester can validate and install while this caller hashes. */
    return __atomic_load_n(&checked,__ATOMIC_ACQUIRE)!=0;
}

int z72_color_photo_mode(void)
{
    u32 mode=BYTE(0xb2018820u);
    return !WORD(0xb25519b8u) && (mode<5u || mode>7u);
}

static int color_photo_context_ready(void)
{
    u32 menu=BYTE(0xb1824f0cu),playback=BYTE(0xb1828174u),op=BYTE(0xb202be70u);
    return z72_color_photo_mode() &&
        !WORD(0xb181dabcu) && (menu<1 || menu>3) && (playback<1 || playback>3) &&
        (op==0 || op==2 || op==5) && !BYTE(0xb202be70u+0x1a6u) &&
        (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u) && WORD(0xb238d45cu);
}

int z72_color_photo_ready(void)
{
    return !BYTE(0xb1821b18u) && WORD(0xb202f728u)==0xb1821b1cu && color_photo_context_ready();
}

int z72_color_photo_setup_ready(void)
{
    u32 app=BYTE(0xb1821b18u);
    if(app==0) return z72_color_photo_ready();
    /* The photo graph stays active behind the i menu and its Picture Control app. */
    return ((app==1 && WORD(0xb202f72cu)==0xb1823b30u) ||
            ((app==3 || app==4) && WORD(0xb202f728u+app*4u)==0xb1821a08u)) &&
           color_photo_context_ready();
}

int z72_color_live_target(u32 handle)
{
    return z72_color_photo_mode() && handle==WORD(0xb18095c8u) && handle!=WORD(0xb18095ccu);
}

__attribute__((naked,noinline,aligned(4)))
static u32 native(u32 handle __attribute__((unused)),const u32 *root __attribute__((unused)),
                  u32 a __attribute__((unused)),u32 b __attribute__((unused)))
{
    __asm__ volatile("push.w {r4-r8,lr}\n ldr.w pc,[pc,#0]\n .word 0x102e4a03");
}

u32 z72_color_publisher_forward(u32 handle,const u32 *root,u32 a,u32 b)
{
    z72_color_filter filter=__atomic_load_n(&final_filter,__ATOMIC_ACQUIRE);
    if (!filter || !z72_color_live_target(handle)) return native(handle,root,a,b);
    CALL(0x103d5919u,void,u32 *)(filter_mutex);
    u32 result=native(handle,filter(handle,root),a,b);
    CALL(0x103d58fbu,void,u32 *)(filter_mutex);
    return result;
}

void z72_color_publisher_rgb(u32 handle,const u32 *pointers,const void *matrix)
{
    z72_color_filter filter=__atomic_load_n(&final_filter,__ATOMIC_ACQUIRE);
    if (!filter || !z72_color_live_target(handle)) {
        CALL(0x102e56c9u,void,u32,const u32 *)(handle,pointers);
        return;
    }
    /* The NP3 preset-to-preset fast path publishes RGB without a root. */
    u32 root[53]={0};
    _Alignas(4) unsigned char aligned_matrix[176];
    for (u32 i=0;i<sizeof(aligned_matrix);++i) aligned_matrix[i]=((const unsigned char *)matrix)[i];
    root[21]=(u32)aligned_matrix;root[25]=(u32)pointers;
    CALL(0x103d5919u,void,u32 *)(filter_mutex);
    const u32 *forward=filter(handle,root);
    CALL(0x102e56c9u,void,u32,const u32 *)(handle,(const u32 *)forward[25]);
    CALL(0x103d58fbu,void,u32 *)(filter_mutex);
}

static u32 dispatch(u32 handle,const u32 *root,u32 a,u32 b)
{
    z72_color_processor process=__atomic_load_n(&processor,__ATOMIC_ACQUIRE);
    return process ? process(handle,root,a,b) : z72_color_publisher_forward(handle,root,a,b);
}

enum z72_inline_result z72_color_publisher_install(z72_color_filter filter)
{
    if (__atomic_exchange_n(&installing,1,__ATOMIC_ACQUIRE)) return Z72_INLINE_BUSY;
    enum z72_inline_result result=Z72_INLINE_MISMATCH;
    if (z72_color_publisher_prepare()) {
        /* Flexible Color alone uses its existing mutex and native fast path. */
        if (filter && !filter_mutex[0]) CALL(0x103d58d1u,void,u32 *)(filter_mutex);
        if (!filter || ((int)filter_mutex[0]>0 && filter_mutex[1]==0xffffffffu)) {
            result=installed ? Z72_INLINE_READY : z72_inline_entry_install(&publisher,(u32)dispatch);
            if (result==Z72_INLINE_READY) {
                installed=1;
                if (filter) __atomic_store_n(&final_filter,filter,__ATOMIC_RELEASE);
            }
        }
    }
    __atomic_store_n(&installing,0,__ATOMIC_RELEASE);
    return result;
}

void z72_color_publisher_clear_filter(void)
{
    __atomic_store_n(&final_filter,0,__ATOMIC_RELEASE);
}

void z72_color_publisher_bind(z72_color_processor process)
{
    __atomic_store_n(&processor,process,__ATOMIC_RELEASE);
}

void z72_color_request_full(int requested)
{
    __atomic_store_n(&full_requested,requested!=0,__ATOMIC_RELEASE);
}

int z72_color_full_pending(void)
{
    return __atomic_load_n(&full_requested,__ATOMIC_ACQUIRE)!=0;
}

u32 z72_color_generate_native(const u32 *source,const u32 *output)
{
    const unsigned char *flags=(const unsigned char *)source+0x14;
    if (!z72_color_full_pending() || !z72_color_photo_mode() || (flags[1]!=0 && flags[1]!=3) ||
        !__atomic_exchange_n(&full_requested,0,__ATOMIC_ACQ_REL))
        return CALL(Z72_LIVE_COLOR_GENERATE,u32,const u32 *,const u32 *)(source,output);

    /* The native generator's full flag affects this stack request only.
     * Mode 3 omits color data even with the full flag, so use normal mode. */
    u32 input[6];
    for (u32 i=0;i<6;++i) input[i]=source[i];
    ((unsigned char *)input)[0x14]=1;
    ((unsigned char *)input)[0x15]=0;
    return CALL(Z72_LIVE_COLOR_GENERATE,u32,const u32 *,const u32 *)(input,output);
}

static u32 generate_live(const u32 *source,const u32 *output)
{
    z72_color_generator callback=__atomic_load_n(&generator_callback,__ATOMIC_ACQUIRE);
    return callback ? callback(source,output) : z72_color_generate_native(source,output);
}

static u32 live_action_dispatch(void *context)
{
    z72_color_photo_guard photo=__atomic_load_n(&generator_photo_guard,__ATOMIC_ACQUIRE);
    int needed=z72_color_full_pending() || __atomic_load_n(&generator_callback,__ATOMIC_ACQUIRE);
    u32 entry=(photo ? photo()!=0 : z72_color_photo_mode()) && needed ?
        (u32)live_action.code+3u : Z72_LIVE_COLOR_STOCK;
    return CALL(entry,u32,void *)(context);
}

enum z72_inline_result z72_color_generator_install(z72_color_generator callback,z72_color_photo_guard photo)
{
    if (__atomic_exchange_n(&generator_installing,1,__ATOMIC_ACQUIRE)) return Z72_INLINE_BUSY;
    enum z72_inline_result result=Z72_INLINE_MISMATCH;
    if (generator_ready || !z72_live_color_prepare(&live_action,(u32)generate_live)) {
        if (callback) {
            __atomic_store_n(&generator_photo_guard,photo,__ATOMIC_RELEASE);
            __atomic_store_n(&generator_callback,callback,__ATOMIC_RELEASE);
        }
        if (!generator_ready) {
            for (u32 i=0;i<sizeof(z72_live_color_slots)/sizeof(*z72_live_color_slots);++i)
                __atomic_store_n((u32 *)z72_live_color_slots[i],(u32)live_action_dispatch,__ATOMIC_RELEASE);
            generator_ready=1;
        }
        result=Z72_INLINE_READY;
    }
    __atomic_store_n(&generator_installing,0,__ATOMIC_RELEASE);
    return result;
}
