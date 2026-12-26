/* SPDX-License-Identifier: MIT */
#include "card_slave.h"
#include "slave_loader.h"

typedef z72_slave_u32 u32;
#include "diagnostics.h"

#define NATIVE(addr,result,...) ((result (*)(__VA_ARGS__))(addr))

static struct z72_slave_state *const state=(void *)Z72_SLAVE_STATE;
__attribute__((used,section(".z72_peer"),aligned(64)))
static const u32 bootstrap=Z72_CARD_SLAVE_MAGIC;
static u32 request;

static const volatile struct z72_card_slave_file *staged_file(void)
{
    /* The installed master's r5 state publishes its resident card entry and slot. */
    const volatile u32 *anchor=(const void *)Z72_MASTER_ALIASED(Z72_MASTER_R5_ANCHOR);
    z72_invalidate_from_poc(anchor,8);
    const u32 owner=anchor[0];
    if ((owner&3u) || owner<0xb2c00000u || owner>0xb5f00000u-48u-sizeof(struct load_diagnostics) ||
        (owner^anchor[1])!=~0u) return 0;

    const volatile u32 *main=(const void *)Z72_MASTER_ALIASED(owner);
    const volatile struct load_diagnostics *d=(const void *)(main+12);
    z72_invalidate_from_poc(main,48u+sizeof(*d));
    const u32 image=main[9];
    if ((image&63u) || image<0xb2c00000u || image>0xb5f00000u-sizeof(struct z72_card_slave_file) ||
        d->version!=1u || d->size!=sizeof(*d) || !d->attempts || d->status!=11u ||
        d->module_result || d->slot>1u) return 0;
    const volatile struct z72_card_slave_file *file=(const void *)Z72_MASTER_ALIASED(image);
    z72_invalidate_from_poc(file,sizeof(*file));
    if (file->magic!=Z72_CARD_SLAVE_MAGIC || file->slot!=d->slot ||
        file->bytes<Z72_HOST_HEADER+64u || file->bytes>Z72_HOST_MAX_FILE ||
        file->address!=z72_card_stage_address(file->bytes)) return 0;
    return file;
}

static void sync_private_sections(const volatile u32 *entries,u32 address,u32 count)
{
    z72_clean_to_poc(entries,count*sizeof(*entries));
    for (u32 i=0;i<count;++i) {
        u32 va=address+(i<<20);
        __asm__ volatile("mcr p15,0,%0,c8,c3,3" :: "r"(va) : "memory");
    }
    __asm__ volatile("dsb sy\n isb sy" ::: "memory");
}

static void executable(void *image,u32 bytes)
{
    const u32 address=(u32)image;
    const u32 count=(bytes+Z72_SLAVE_SECTION_BYTES-1u)>>20;
    volatile u32 *entries=(volatile u32 *)Z72_SLAVE_PRIVATE_TABLE+(address>>20);
    u32 zero=0;
    z72_clean_to_poc(image,bytes);
    /* Move only the resident image to the native cached attributes.
     * No companion code is running while these translations change. */
    for (u32 i=0;i<count;++i) entries[i]=0;
    sync_private_sections(entries,address,count);
    for (u32 i=0;i<count;++i) entries[i]=(address+(i<<20))|Z72_SLAVE_SECTION_CACHED;
    sync_private_sections(entries,address,count);
    __asm__ volatile("dsb sy\n mcr p15,0,%0,c7,c1,0\n dsb sy\n isb sy"
                     :: "r"(zero) : "memory");
}

static enum z72_slave_status load_private(void)
{
    if (z72_card_ttbr()!=Z72_SLAVE_PRIVATE_TABLE ||
        !z72_card_slave_sections((const volatile u32 *)Z72_SLAVE_PRIVATE_TABLE,Z72_SLAVE_PRIVATE_BASE))
        return Z72_SLAVE_BAD_MEMORY;
    const volatile struct z72_card_slave_file *file=staged_file();
    if (!file) return Z72_SLAVE_BAD_HEADER;
    const void *source=(const void *)file->address;
    const u32 bytes=file->bytes, capacity=file->address-Z72_SLAVE_PRIVATE_BASE;
    z72_invalidate_from_poc(source,bytes);
    return z72_slave_load(source,bytes,(void *)Z72_SLAVE_PRIVATE_BASE,capacity,executable);
}

static void finish(void)
{
    for (u32 wait=0;wait<200u;++wait) {
        z72_invalidate_from_poc(state,sizeof(*state));
        if (state->request!=request) break;
        if (state->status==Z72_SLAVE_ENTRY_FAILED && state->image==(u32)&bootstrap) {
            enum z72_slave_status status=load_private();
            /* Readers only use the directory after this task publishes success. */
            state->image=status==Z72_SLAVE_LOADED ? Z72_SLAVE_PRIVATE_BASE : 0;
            z72_clean_to_poc(state,sizeof(*state));
            __atomic_store_n(&state->status,status,__ATOMIC_RELEASE);
            z72_clean_to_poc(state,sizeof(*state));
            break;
        }
        NATIVE(0x10036009,void,u32)(5u);
    }
    for (;;) NATIVE(0x1003c5b4,void,void)();
}

static const struct {
    u32 exinf,attributes;
    void (*entry)(void);
    u32 priority,stack_size,rest[7];
} task={.attributes=0x41,.entry=finish,.priority=81,.stack_size=8192};

u32 z72_main(const struct z72_slave_api *api)
{
    if (!api || api->abi!=Z72_SLAVE_ABI || api->size<sizeof(*api) || api->target!=Z72_SLAVE_TARGET)
        return 1;
    z72_invalidate_from_poc(state,sizeof(*state));
    const u32 transfer=state->request;
    if ((transfer&63u) || transfer<Z72_PEER_BASE || transfer>=Z72_PEER_BASE+Z72_PEER_SIZE ||
        state->status!=Z72_SLAVE_RECEIVING || state->image+Z72_HOST_HEADER!=(u32)&bootstrap) return 1;
    request=transfer;
    int id=NATIVE(0x1003bc3c,int,const void *)(&task);
    if (id>0) NATIVE(0x1003c2f0,int,int,u32)(id,0);
    /* The r5 failure path retains this small entry and publishes no directory.
     * Its final state write hands off publication to the new task. */
    return 1;
}
