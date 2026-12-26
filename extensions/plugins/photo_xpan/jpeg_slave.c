/* SPDX-License-Identifier: MIT */
#include "../../sdk/core/code_copy.h"
#include "slave_peer.h"
#include "jpeg_crop.h"
#include "preview_crop.h"
#ifdef Z72_DATE_STAMP
#include "../date_stamp/stamp.h"
#endif

enum {
    JPEG_ACTION=0x1012daccu, JPEG_ACTION_BYTES=0x154u,
    JPEG_ACTION_HASH=0xfefd9e23u, JPEG_ENCODER=0x1011600fu,
    QUANT_TABLE_WORD=0x1012df4cu, QUANT_TABLE=0xc16c3da0u,
    QUANT_LOAD=0x86u, FINISH_BRANCH=0x152u
};

static __attribute__((used)) z72_u32 encode_image(z72_u32 request,z72_u32 owner)
{
    const z72_u32 area=z72_xpan_slave_crop_area();
#ifdef Z72_DATE_STAMP
    struct stamp_jpeg stamp;
    stamp.encoder=JPEG_ENCODER;
    stamp.owner=owner;
    if (z72_stamp_slave_snapshot(&stamp.style))
        return z72_xpan_crop_jpeg(request,z72_stamp_encode,&stamp,0xc1000000u,0xc8200000u,area);
#endif
    (void)owner;
    return z72_xpan_crop_jpeg(request,z72_native_jpeg_encode,(void *)JPEG_ENCODER,0xc1000000u,0xc8200000u,area);
}

static __attribute__((naked)) void encode_image_entry(void)
{
    __asm__ volatile("mov r1,r4\n b encode_image");
}

static const struct {
    unsigned short offset;
    z72_u32 target;
} calls[]={
    {0x00cu,0x100f988du},
    {0x014u,0x100f988du},
    {0x01cu,0x100f988du},
    {0x030u,0x10135ac1u},
    {0x04cu,0x1012b065u},
    {0x054u,0x1012b7d5u},
    {0x090u,0x101675b8u},
    {0x0a0u,0x1012d981u},
    {0x0a6u,(z72_u32)encode_image_entry},
    {0x146u,0x100cbb09u}
};

enum { CALL_COUNT=sizeof(calls)/sizeof(*calls), STUB_BYTES=8u };
static _Alignas(32) unsigned char shadow[JPEG_ACTION_BYTES+(CALL_COUNT+1u)*STUB_BYTES+4u];
static z72_u32 ready,synced_cores;

int z72_xpan_slave_prepare(void)
{
    if (*(const volatile z72_u32 *)QUANT_TABLE_WORD!=QUANT_TABLE ||
        copy_code(shadow,JPEG_ACTION,JPEG_ACTION_BYTES,JPEG_ACTION_HASH)) return 0;

    const z72_u32 start=(z72_u32)shadow;
    /* Keep the native local branches. Only the exits and literal references
     * need relocation. The codec wrapper affects this full JPEG action. */
    for (z72_u32 i=0;i<CALL_COUNT;++i)
        write_call(start+calls[i].offset,start+JPEG_ACTION_BYTES+i*STUB_BYTES,calls[i].target);

    const z72_u32 finish=start+JPEG_ACTION_BYTES+CALL_COUNT*STUB_BYTES;
    write_stub(finish,0x1012d441u);
    const z72_u32 branch=start+FINISH_BRANCH;
    *(volatile unsigned short *)branch=(unsigned short)(0xe000u|((finish-branch-4u)>>1));
    const z72_u32 literal=finish+STUB_BYTES;
    *(volatile z72_u32 *)literal=QUANT_TABLE;
    const z72_u32 load=start+QUANT_LOAD;
    *(volatile unsigned short *)load=(unsigned short)(0x4800u|((literal-((load+4u)&~3u))>>2));

    clean_code(shadow,sizeof(shadow));
    __asm__ volatile("dsb sy" ::: "memory");
    __atomic_store_n(&ready,1,__ATOMIC_RELEASE);
    return 1;
}

z72_u32 z72_xpan_slave_encode(z72_u32 request,z72_u32 a,z72_u32 b,z72_u32 c)
{
    z72_u32 entry=JPEG_ACTION|1u;
    if (__atomic_load_n(&ready,__ATOMIC_ACQUIRE)) {
        z72_u32 core;
        __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(core));
        const z72_u32 bit=1u<<(core&31u);
        if (!(__atomic_load_n(&synced_cores,__ATOMIC_ACQUIRE)&bit)) {
            sync_code();
            __atomic_fetch_or(&synced_cores,bit,__ATOMIC_RELEASE);
        }
        entry=(z72_u32)shadow|1u;
    }
    return ((z72_u32 (*)(z72_u32,z72_u32,z72_u32,z72_u32))entry)(request,a,b,c);
}

enum {
    NEF_ACTION=0x1012dc20u, NEF_BYTES=0x150u, NEF_HASH=0x4ce95a18u,
    NEF_QUANT_LOAD=0x80u, NEF_FINISH_BRANCH=0x14eu
};

static z72_u32 encode_nef_preview(z72_u32 request)
{
    return z72_xpan_crop_jpeg(request,z72_native_jpeg_encode,(void *)JPEG_ENCODER,
                             0xc1000000u,0xc8200000u,z72_xpan_slave_crop_area());
}

static const struct {
    unsigned short offset;
    z72_u32 target;
} nef_calls[]={
    {0x00cu,0x100f988du},
    {0x014u,0x100f988du},
    {0x01cu,0x100f988du},
    {0x032u,0x10135ab1u},
    {0x08eu,0x101675b8u},
    {0x09eu,0x1012d981u},
    {0x0a4u,(z72_u32)encode_nef_preview},
    {0x0f6u,0x10135ac1u}
};

enum { NEF_CALLS=sizeof(nef_calls)/sizeof(*nef_calls) };
static _Alignas(32) unsigned char nef_shadow[NEF_BYTES+(NEF_CALLS+1u)*STUB_BYTES+4u];
static z72_u32 nef_synced;

static z72_u32 nef_preview(z72_u32 request)
{
    if (!z72_xpan_slave_crop_area()) return ((z72_u32 (*)(z72_u32))(NEF_ACTION|1u))(request);
    z72_u32 core;
    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(core));
    const z72_u32 bit=1u<<(core&31u);
    if (!(__atomic_load_n(&nef_synced,__ATOMIC_ACQUIRE)&bit)) {
        sync_code();
        __atomic_fetch_or(&nef_synced,bit,__ATOMIC_RELEASE);
    }
    return ((z72_u32 (*)(z72_u32))((z72_u32)nef_shadow|1u))(request);
}

int z72_xpan_nef_preview_install(void)
{
    static const z72_u32 slots[]={0xc1931dacu,0xc1933fa8u};
    for (z72_u32 i=0;i<sizeof(slots)/sizeof(*slots);++i) {
        const volatile z72_u32 *slot=(const void *)slots[i];
        if (slot[-3]!=(JPEG_ACTION|1u) || slot[-2]!=1 || slot[-1] ||
            slot[0]!=(NEF_ACTION|1u) || slot[3]!=0x1012dd71u) return 0;
    }
    if (copy_code(nef_shadow,NEF_ACTION,NEF_BYTES,NEF_HASH)) return 0;
    const z72_u32 start=(z72_u32)nef_shadow;
    for (z72_u32 i=0;i<NEF_CALLS;++i)
        write_call(start+nef_calls[i].offset,start+NEF_BYTES+i*STUB_BYTES,nef_calls[i].target);
    const z72_u32 finish=start+NEF_BYTES+NEF_CALLS*STUB_BYTES;
    write_stub(finish,0x1012dacbu);
    const z72_u32 branch=start+NEF_FINISH_BRANCH;
    *(unsigned short *)branch=(unsigned short)(0xe000u|((finish-branch-4u)>>1));
    const z72_u32 literal=finish+STUB_BYTES,load=start+NEF_QUANT_LOAD;
    *(z72_u32 *)literal=QUANT_TABLE;
    *(unsigned short *)load=(unsigned short)(0x4f00u|((literal-((load+4u)&~3u))>>2));
    clean_code(nef_shadow,sizeof(nef_shadow));
    __asm__ volatile("dsb sy" ::: "memory");
    for (z72_u32 i=0;i<sizeof(slots)/sizeof(*slots);++i) {
        volatile z72_u32 *slot=(void *)slots[i];
        __atomic_store_n(slot,(z72_u32)nef_preview,__ATOMIC_RELEASE);
        z72_slave_peer_clean(slot,sizeof(*slot));
    }
    return 1;
}
