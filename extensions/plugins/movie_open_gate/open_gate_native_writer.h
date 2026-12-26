/* SPDX-License-Identifier: MIT */

enum {
    NATIVE_GRAPH_SLOT=0xb2bd0fa4u, NATIVE_GRAPH=0x10269f0du,
    NATIVE_UPLOAD=0x10484bf5u,
    NATIVE_A8_HANDLE=0xb26b4cecu, NATIVE_POOL_TABLE=0xb1e93ffcu+0x38u*0x2cu,
    NATIVE_REGION=0x2cu, NATIVE_REGION_BASE=0x62700000u, NATIVE_REGION_MIN=360u*0x339800u,
    NATIVE_POOL_LOCK=0xb1888210u, NATIVE_REGION_LOCK=0xb1e93e6cu+4u*0x2cu,
    NATIVE_A8_LIST=0xb2362f10u, NATIVE_A8_SEEDED=0xb18648b0u, NATIVE_G9_ACTIVE=0xb238bfccu,
    NATIVE_MAX_SEEDED=64u,
    NATIVE_SLOT_BYTES=0x339800u, NATIVE_STOCK_ROWS=1088u,
    NATIVE_STOCK_UV=ENC_WIDTH*(NATIVE_STOCK_ROWS+4u),
    NATIVE_2K_PITCH=2080u, NATIVE_2K_ROWS=1392u,
    NATIVE_2K_UV=(NATIVE_2K_PITCH*(NATIVE_2K_ROWS+4u)+255u)&~255u,
    NATIVE_2K_SLOT=(NATIVE_2K_UV+NATIVE_2K_PITCH*(NATIVE_2K_ROWS/2u)+511u)&~511u,
    NATIVE_2K_WORKSPACE=3u*NATIVE_2K_PITCH*NATIVE_2K_ROWS*3u/2u+0x8000u
};
_Static_assert(NATIVE_STOCK_UV+ENC_WIDTH*(NATIVE_STOCK_ROWS/2u)<=NATIVE_SLOT_BYTES,
               "The native movie still must fit both slot sizes");
_Static_assert(NATIVE_SLOT_BYTES<=NATIVE_2K_SLOT,"Resizing must preserve the FHD frame");
enum {NATIVE_FRAME_OK,NATIVE_FRAME_ARENA,NATIVE_FRAME_DESCRIPTOR,NATIVE_FRAME_LAYOUT,
      NATIVE_FRAME_RANGE,NATIVE_FRAME_OWNER,NATIVE_FRAME_UV,NATIVE_FRAME_MAPPING};

static _Alignas(64) u8 native_graph_code[0x7c];
_Static_assert(LIVE_W==MIPU_WIDTH && LIVE_H==MIPU_HEIGHT,
               "The H.264 visible raster must match the ISP output");
_Static_assert(NATIVE_2K_PITCH==LIVE_PITCH && NATIVE_2K_ROWS==LIVE_ROWS &&
               NATIVE_2K_UV==LIVE_UV && NATIVE_2K_WORKSPACE==LIVE_WORK_BYTES &&
               LIVE_BYTES<=NATIVE_2K_SLOT,"Recorder and H.264 must share the same slot layout");

static u32 native_encoder_arena(u32 handle)
{
    const u32 index=handle&0xffffu;
    if ((handle>>16)!=NATIVE_REGION || index>=10u) return 0;
    const u32 arena=WORD(NATIVE_POOL_TABLE+4u*(index+1u));
    return known_ram(arena,20u) && WORD(arena)==handle ? arena : 0u;
}

static u32 native_frame_check(u32 desc,u32 arena)
{
    if (!arena) return NATIVE_FRAME_ARENA;
    if (!known_ram(desc,MIPU_PAYLOAD)) return NATIVE_FRAME_DESCRIPTOR;
    if (HALF(desc+0x18u)!=2u ||
        HALF(desc+0x1au)!=ENC_WIDTH || HALF(desc+0x1cu)!=ENC_WIDTH ||
        HALF(desc+0x1eu)!=ENC_WIDTH || HALF(desc+0x20u)!=NATIVE_STOCK_ROWS ||
        HALF(desc+0x22u)!=ENC_WIDTH || HALF(desc+0x24u)!=ENC_HEIGHT) return NATIVE_FRAME_LAYOUT;
    const u32 base=WORD(arena+4u), bytes=WORD(arena+8u), y=WORD(desc+0x2cu), owner=WORD(desc+4u);
    const u32 offset=y-base;
    if (bytes<NATIVE_SLOT_BYTES || base>0xffffffffu-bytes || y<base || offset>bytes-NATIVE_SLOT_BYTES ||
        offset%NATIVE_SLOT_BYTES || (y&511u)) return NATIVE_FRAME_RANGE;
    if (!known_ram(owner,8u) || WORD(owner)!=y || WORD(owner+4u)!=NATIVE_SLOT_BYTES) return NATIVE_FRAME_OWNER;
    if (WORD(desc+0x30u)!=y+NATIVE_STOCK_UV) return NATIVE_FRAME_UV;
    return z72_raw_identity_span(y,NATIVE_SLOT_BYTES) ? NATIVE_FRAME_OK : NATIVE_FRAME_MAPPING;
}

static int native_collect_slots(u32 list,u32 count,u32 arena,u32 seeded,u32 *descriptors)
{
    u32 cursor=WORD(list);
    for (u32 i=0;i<count;++i) {
        if (!known_ram(cursor,12u)) return 0;
        const u32 desc=CALL(0x1034fbe1u,u32,u32,u32 *)(list,&cursor);
        if (native_frame_check(desc,arena)!=NATIVE_FRAME_OK) return 0;
        const u32 index=WORD(desc+8u), address=WORD(desc+0x2cu);
        if (index>=seeded || descriptors[index] || address!=NATIVE_REGION_BASE+index*NATIVE_SLOT_BYTES ||
            WORD(desc+0xcu)!=address || WORD(desc+0x10u)) return 0;
        descriptors[index]=desc;
    }
    return !cursor;
}

/* Before G9 starts, the initial A8 descriptors still belong to the native
 * lists. Preserve their indexes and ownership while changing their spacing. */
static u32 native_pool_ready;

static void native_resize_slots(u32 work)
{
    const u32 handle=WORD(NATIVE_A8_HANDLE), arena=native_encoder_arena(handle);
    if (!arena || WORD(arena+4u)!=NATIVE_REGION_BASE) return;
    const u32 bytes=WORD(arena+8u), parent=WORD(NATIVE_POOL_TABLE);
    if (!known_ram(parent,8u) || WORD(parent)!=NATIVE_REGION_BASE || WORD(parent+4u)!=bytes ||
        bytes!=NATIVE_REGION_MIN || WORD(arena+0xcu)!=NATIVE_SLOT_BYTES || WORD(arena+0x10u)!=360u ||
        WORD(NATIVE_POOL_TABLE+0x2cu)!=1u || WORD(NATIVE_POOL_TABLE+0x34u) ||
        WORD(NATIVE_POOL_TABLE+0x30u)!=NATIVE_REGION_BASE+bytes) return;

    if (WORD(NATIVE_G9_ACTIVE) || WORD(PENDING_STOP)) return;
    const u32 seeded=WORD(NATIVE_A8_SEEDED), working=WORD(NATIVE_A8_LIST+0x58u), banked=WORD(NATIVE_A8_LIST+0x78u);
    const u32 current=WORD(work+0xa8u);
    if (seeded>NATIVE_MAX_SEEDED || WORD(NATIVE_A8_LIST) || WORD(NATIVE_A8_LIST+8u) ||
        WORD(NATIVE_A8_LIST+0x38u) || working>1u || banked>1u || WORD(NATIVE_A8_LIST+0x18u)!=seeded ||
        (working && CALL(0x1034fb2bu,u32,u32)(NATIVE_A8_LIST+0x50u)!=current) ||
        (banked && CALL(0x1034fb2bu,u32,u32)(NATIVE_A8_LIST+0x70u)!=current)) return;

    u32 descriptors[NATIVE_MAX_SEEDED];
    CALL(0x10361035u,void,u32 *,u32)(descriptors,sizeof(descriptors));
    if (!native_collect_slots(NATIVE_A8_LIST+0x10u,seeded,arena,seeded,descriptors)) return;
    if (current) {
        if (!known_ram(current,MIPU_PAYLOAD)) return;
        const u32 index=WORD(current+8u);
        if (index>=seeded || descriptors[index]!=current) return;
    }

    const u32 slots=(NATIVE_REGION_MIN-NATIVE_2K_WORKSPACE)/NATIVE_2K_SLOT;
    for (u32 i=0;i<seeded;++i) {
        const u32 desc=descriptors[i], address=NATIVE_REGION_BASE+i*NATIVE_2K_SLOT, owner=WORD(desc+4u);
        WORD(owner)=address;
        WORD(owner+4u)=NATIVE_2K_SLOT;
        WORD(desc+0xcu)=address;
        WORD(desc+0x2cu)=address;
        WORD(desc+0x30u)=address+NATIVE_STOCK_UV;
    }
    WORD(arena+0xcu)=NATIVE_2K_SLOT;
    WORD(arena+0x10u)=slots;
    __asm__ volatile("dmb sy" ::: "memory");
    store(&native_pool_ready,1u);
}

static void native_pool_prepare(u32 work)
{
    store(&native_pool_ready,0u);
    if (!CALL(0x10360f2fu,int,u32,u32)(NATIVE_POOL_LOCK,0u)) return;
    if (CALL(0x10360f2fu,int,u32,u32)(NATIVE_A8_LIST+4u,0u)) {
        if (!WORD(0xb18108d0u) && CALL(0x10360f2fu,int,u32,u32)(NATIVE_REGION_LOCK,0u)) {
            native_resize_slots(work);
            CALL(0x10360f13u,void,u32)(NATIVE_REGION_LOCK);
        }
        CALL(0x10360f13u,void,u32)(NATIVE_A8_LIST+4u);
    }
    CALL(0x10360f13u,void,u32)(NATIVE_POOL_LOCK);
}

/* The native A8 descriptor also supplies movie stills. Only the separate
 * recorder queue uses the full-width, padded H.264 layout. */
static __attribute__((used,noinline)) void native_writer_upload(const u32 *request,u32 work)
{
    if (load(&live_codec_active)) og_record_upload(request,work);
    else CALL(NATIVE_UPLOAD,void,const u32 *)(request);
}

static __attribute__((naked)) void native_writer_entry(void)
{
    __asm__ volatile("mov r1,r4\n b native_writer_upload\n");
}

static u32 native_writer_graph(u32 context)
{
    if (!load(&live_codec_active)) return CALL(NATIVE_GRAPH,u32,u32)(context);
    return CALL((u32)native_graph_code|1u,u32,u32)(context);
}

static int build_native_writer(void)
{
    if (copy_code(native_graph_code,NATIVE_GRAPH&~1u,0x64u,0xc22adcebu)) return 0;
    const u32 base=(u32)native_graph_code;
    write_call(base+0x3cu,base+0x6cu,0x10484bf9u);
    write_call(base+0x52u,base+0x74u,(u32)native_writer_entry);
    HALF(base+0x56u)=0x4a03u;
    HALF(base+0x5au)=0x4803u;
    WORD(base+0x64u)=WORD(0x1026a224u);
    WORD(base+0x68u)=WORD(0x1026a230u);
    clean_code(native_graph_code,sizeof(native_graph_code));
    sync_code();
    return 1;
}
