/* SPDX-License-Identifier: MIT */

enum {
    MIPU_WIDTH=2058u, MIPU_PITCH=2064u, MIPU_STOCK_HEIGHT=1158u, MIPU_HEIGHT=1372u,
    MIPU_ARENA_SIZE=0x1a82a00u, MIPU_SLOTS=2u, MIPU_PAYLOAD=0x68u,
    MIPU_SUBMIT_SLOT=0xb2bd0e74u, MIPU_SUBMIT_NATIVE=0x1026903bu,
    MIPU_SUBMIT_COPY=0x19au, MIPU_SUBMIT_STUBS=0x560u,
    MIPU_GRAPH=0xb2363638u
};

static void mipu_update_graph(u32 graph,u32 config);

static const u32 mipu_submit_calls[][2]={
    {0x020u,0x10263a5bu}, {0x036u,0x103f6a83u}, {0x088u,0x10361117u},
    {0x092u,0x1026aa2bu}, {0x09eu,0x103610d3u}, {0x0ccu,0x103f6a83u},
    {0x0d6u,0x103f6bb3u}, {0x0f6u,0x10263afdu}, {0x128u,0x10268e7fu},
    {0x130u,(u32)mipu_update_graph},
    {0x13cu,0x102bdcd5u}, {0x184u,0x102be02du}
};
static _Alignas(64) u8 mipu_submit_code[MIPU_SUBMIT_STUBS+sizeof(mipu_submit_calls)+24u];
static u32 mipu_capture,mipu_active,mipu_base,isp_template_crop;
static u32 mipu_submit(u32 context);

enum {
    MIPU_WRITER_SLOT=0xb2bd08fcu, MIPU_WRITER_NATIVE=0x10268ba5u,
    MIPU_WRITER_BYTES=0x1c4u, MIPU_WRITER_STUBS=0x1c8u,
    MIPU_VIEW_TOP=((MIPU_HEIGHT-MIPU_STOCK_HEIGHT)/2u)&~31u
};
_Static_assert(!(MIPU_VIEW_TOP*MIPU_PITCH&511u),"Graph 9 reader bank alignment");
static const u32 mipu_writer_calls[][2]={
    {0x036u,0x103f6a71u}, {0x086u,0x10361117u}, {0x090u,0x1026aa2bu},
    {0x09au,0x103610d3u}, {0x0f2u,0x103f6a71u}, {0x0fcu,0x103f6bb3u},
    {0x114u,0x10263f99u}, {0x11cu,0x102c04c7u}, {0x14cu,0x102ccdcb},
    {0x15au,0x1026a993u}, {0x168u,0x102c05efu}, {0x1aau,0x102c05efu},
    {0x1beu,0x102c0531u}
};
static _Alignas(64) u8 mipu_writer_code[MIPU_WRITER_STUBS+sizeof(mipu_writer_calls)+16u];

static u32 mipu_slot_stride=MIPU_ARENA_SIZE, mipu_slot_count=MIPU_SLOTS;


static u32 mipu_record_pitch(void)
{
    return MIPU_PITCH;
}

static u32 mipu_record_uv(void)
{
    return MIPU_PITCH*MIPU_HEIGHT;
}

enum {
    MIPU_RING_BASE=0xdec7fc00u, MIPU_RING_STRIDE=(MIPU_ARENA_SIZE/2u)&~511u,
    MIPU_REGION=0x1au, MIPU_REGION_TABLE=0xb1e93ffcu+0x38u*MIPU_REGION,
    MIPU_REGION_HANDLE=0xb26b4cd0u, MIPU_SOURCE_POOL=0xb2362d40u
};
_Static_assert(2u*MIPU_PITCH*MIPU_HEIGHT<=MIPU_RING_STRIDE &&
               RAW_SLOT_COUNT*MIPU_RING_STRIDE<=MIPU_SLOTS*MIPU_ARENA_SIZE,
               "Four ISP surfaces must fit within the original reservation");
static u32 mipu_ring_hook;

__attribute__((used,noinline)) static void mipu_seed_ring_work(u32 layout,u32 capture,u32 pool,u32 work)
{
    if (pool==MIPU_SOURCE_POOL && load(&og_active_choice)==OG_50 &&
        load(&state)==WIDE && !load(&og_stock_requested) &&
        known_ram(work,0x148u) && BYTE(work+0xdu)==RAW_TYPE && WORD(work+0x144u)==capture &&
        known_ram(capture,0x4d7u) && BYTE(capture)==1u && !BYTE(capture+1u) &&
        BYTE(capture+0x4d4u)==4u && BYTE(capture+0x4d5u)==1u &&
        BYTE(capture+0x4d6u)==og_active_rate()->sensor) {
        CALL(0x10298f65u,void,u32)(MIPU_REGION);
        const u32 handle=WORD(MIPU_REGION_HANDLE),index=handle&0xffffu;
        if ((handle>>16)==MIPU_REGION && index<10u &&
            WORD(MIPU_REGION_TABLE+4u*(index+1u))==layout-4u && known_ram(layout-4u,20u) &&
            WORD(layout-4u)==handle && WORD(layout)==MIPU_RING_BASE &&
            WORD(layout+4u)==MIPU_SLOTS*MIPU_ARENA_SIZE &&
            WORD(layout+8u)==MIPU_ARENA_SIZE && WORD(layout+12u)==MIPU_SLOTS &&
            !WORD(pool+0x18u) && !WORD(pool+0x38u) && !WORD(pool+0x58u) && !WORD(pool+0x78u)) {
            /* No ISP output descriptors exist yet. The native seeder reads
             * this count and obtains each address through the category owner. */
            WORD(layout+8u)=MIPU_RING_STRIDE;
            WORD(layout+12u)=RAW_SLOT_COUNT;
        }
        CALL(0x10298f51u,void,u32)(MIPU_REGION);
    }
    CALL(0x102cc557u,void,u32,u32,u32)(layout,capture,pool);
}

/* At 0x10265bd0, r4 is the native work object. Forward the original args. */
__attribute__((naked)) static void mipu_seed_ring(void)
{
    __asm__ volatile("mov r3,r4\n b mipu_seed_ring_work");
}

static void mipu_install_ring_seed(void)
{
    static const struct z72_inline_site site={
        .site=0x10265bd0u,.original=0xfcc1f066u,.continuation=0x4620211eu,.island=0x100ffd50u
    };
    if (load(&mipu_ring_hook)!=Z72_INLINE_READY)
        store(&mipu_ring_hook,z72_inline_call_install(&site,(u32)mipu_seed_ring));
}

static u32 mipu_arena(void)
{
    const u32 table=0xb1e93ffcu+0x38u*0x1au;
    for (u32 index=0;index<10u;++index) {
        const u32 arena=WORD(table+4u*(index+1u));
        if (!known_ram(arena,20u) || WORD(arena)!=(0x1a0000u|index) ||
            WORD(arena+8u)!=MIPU_SLOTS*MIPU_ARENA_SIZE) continue;
        const u32 base=WORD(arena+4u);
        const u32 stride=WORD(arena+12u), count=WORD(arena+16u);
        if (base<0xc0000000u || (base&0x1ffu) || base>0xffffffffu-MIPU_SLOTS*MIPU_ARENA_SIZE) continue;
        int valid=stride==MIPU_ARENA_SIZE && count==MIPU_SLOTS;
        valid|=base==MIPU_RING_BASE && stride==MIPU_RING_STRIDE && count==RAW_SLOT_COUNT &&
               load(&og_active_choice)==OG_50;
        if (!valid) continue;
        mipu_slot_stride=stride;
        mipu_slot_count=count;
        return base;
    }
    return 0;
}

/* Native MIPU buffers retain the Y base. Move UV beyond the new Y plane
 * and preserve the original two-row reference margin. */
static u32 mipu_stock_slot(u32 descriptor,u32 base)
{
    if (!base || HALF(descriptor+0x18u)!=2u ||
        HALF(descriptor+0x1au)!=MIPU_PITCH || HALF(descriptor+0x1cu)!=MIPU_PITCH ||
        HALF(descriptor+0x1eu)!=MIPU_WIDTH || HALF(descriptor+0x22u)!=MIPU_WIDTH ||
        HALF(descriptor+0x20u)!=MIPU_STOCK_HEIGHT || HALF(descriptor+0x24u)!=MIPU_STOCK_HEIGHT ||
        HALF(descriptor+0x3eu)!=MIPU_STOCK_HEIGHT-2u) return 0;
    const u32 y=WORD(descriptor+0x2cu);
    if (WORD(descriptor+0x30u)!=y+MIPU_PITCH*MIPU_STOCK_HEIGHT) return 0;
    for (u32 i=0;i<mipu_slot_count;++i)
        if (y==base+i*mipu_slot_stride) return 1u<<i;
    return 0u;
}

static void mipu_expand(u32 descriptor)
{
    HALF(descriptor+0x20u)=MIPU_HEIGHT;
    HALF(descriptor+0x24u)=MIPU_HEIGHT;
    HALF(descriptor+0x3eu)=MIPU_HEIGHT-2u;
    WORD(descriptor+0x30u)=WORD(descriptor+0x2cu)+mipu_record_uv();
}

static u32 mipu_expand_banks(u32 first,u32 base)
{
    u32 mask=0;
    for (u32 i=0;i<RAW_SLOT_COUNT;++i) {
        const u32 slot=mipu_stock_slot(first+i*MIPU_PAYLOAD,base);
        if (!slot) return 0;
        mask|=slot;
    }
    if (mask==(1u<<mipu_slot_count)-1u)
        for (u32 i=0;i<RAW_SLOT_COUNT;++i) mipu_expand(first+i*MIPU_PAYLOAD);
    return mask;
}

static void mipu_prepare(u32 config,u32 capture)
{
    _Static_assert(2u*MIPU_PITCH*MIPU_HEIGHT<=MIPU_ARENA_SIZE,"Both MIPU planes must fit one slot");
    const u32 route=BYTE(config+0x378u);
    /* Type 0x0a writes through the four inline descriptors at +0x1ac.
     * The alternative writer uses an independent pointer list. */
    if (WORD(config+0x370u) || (route!=1u && route!=2u) ||
        WORD(config+4u)!=4u || WORD(MIPU_SUBMIT_SLOT)!=(u32)mipu_submit) return;
    const u32 base=mipu_arena();
    if (!base) return;
    mipu_base=base;
    if (mipu_expand_banks(config+0x1acu,base)!=(1u<<mipu_slot_count)-1u) {
        return;
    }
    mipu_capture=capture;
    store(&mipu_active,1u);
}

static int mipu_capture_matches(u32 capture)
{
    return capture==mipu_capture || (isp_fx_hd_capture(capture) &&
        BYTE(capture+0x2794u)==isp_template_crop && !BYTE(capture+0x2795u));
}


static int mipu_work(u32 work)
{
    if (!load(&mipu_active) || !known_ram(work,0x148u) || BYTE(work+0xdu)!=RAW_TYPE) return 0;
    const u32 capture=WORD(work+0x144u);
    if (capture==mipu_capture) return 1;
    /* 0x102600bc copies the capture pointer from the individual work
     * request. Confirm the native profile and arena before using a copy
     * of the startup capture parameters. */
    const u32 desc=WORD(work+0x94u);
    return load(&raw_kept) && !WORD(PENDING_STOP) && mipu_capture_matches(capture) &&
        known_ram(desc,MIPU_PAYLOAD) && mipu_stock_slot(desc,mipu_base);
}


/* The factory rebuilds this table in 0x1026405a before 0x102c05ee programs
 * the four writer banks. Match it to the layout already used by graph 9. */
static u32 mipu_rebind_writer(u32 work,u32 count,u32 config)
{
    const u32 ok=CALL(0x1026405bu,u32,u32,u32,u32)(work,count,config);
    if (ok && count==RAW_SLOT_COUNT && config==ISP_CONTEXT+4u && og_standby_frame_work(work)) {
        if (!og_standby_configure_isp(ISP_CONTEXT,work,0)) store(&og_standby_ready,0u);
        return ok;
    }
    if (!ok || count!=RAW_SLOT_COUNT || config!=ISP_CONTEXT+4u || WORD(config)!=count ||
        !load(&mipu_active) || !load(&raw_kept) || WORD(PENDING_STOP) || !profile() ||
        !known_ram(work,0x148u) || BYTE(work+0xdu)!=RAW_TYPE ||
        !mipu_capture_matches(WORD(work+0x144u))) return ok;

    mipu_expand_banks(config+0x1a8u,mipu_base);
    return ok;
}

static u32 mipu_writer(u32 context)
{
    if (og_standby_frame_work(WORD(context+0xcu)))
        return CALL((u32)mipu_writer_code|1u,u32,u32)(context);
    if (!load(&mipu_active) || !load(&raw_kept))
        return CALL(MIPU_WRITER_NATIVE,u32,u32)(context);
    return CALL((u32)mipu_writer_code|1u,u32,u32)(context);
}

static int build_mipu_writer(void)
{
    if (copy_code(mipu_writer_code,MIPU_WRITER_NATIVE&~1u,MIPU_WRITER_BYTES,0x76d99df2u)) return 0;
    const u32 base=(u32)mipu_writer_code;
    u32 stub=base+MIPU_WRITER_STUBS;
    for (u32 i=0;i<sizeof(mipu_writer_calls)/sizeof(mipu_writer_calls[0]);++i,stub+=8u)
        write_call(base+mipu_writer_calls[i][0],stub,mipu_writer_calls[i][1]);
    write_call(base+0x178u,stub,(u32)mipu_rebind_writer);
    write_stub(stub+8u,0x10268837u);
    const u32 exit=base+MIPU_WRITER_BYTES;
    HALF(exit)=(unsigned short)(0xe000u|((stub+8u-exit-4u)>>1));
    clean_code(mipu_writer_code,sizeof(mipu_writer_code));
    sync_code();
    return 1;
}

#include "open_gate_native_writer.h"


static void mipu_graph_copy(u32 work,u32 config,u32 count)
{
    if (config==MIPU_GRAPH && og_standby_frame_work(work)) {
        og_standby_graph(config,count);
        return;
    }
    if (config!=MIPU_GRAPH || !mipu_work(work)) return;
    for (u32 i=0;i<count;++i) {
        if (!mipu_stock_slot(config+0x14u+i*MIPU_PAYLOAD,mipu_base)) {
            return;
        }
    }
    /* Graph 9 feeds the native A8 movie still. Keep its stock strip plan,
     * 1158-row input and FHD output. Only move the reader's Y and UV bases
     * into the expanded ISP frame, keeping Y on a 512-byte bank boundary.
     * The recorder reads the full frame from the untouched work+0x94. */
    for (u32 i=0;i<count;++i) {
        const u32 input=config+0x14u+i*MIPU_PAYLOAD, y=WORD(input+0x2cu);
        WORD(input+0x2cu)=y+MIPU_VIEW_TOP*MIPU_PITCH;
        WORD(input+0x30u)=y+mipu_record_uv()+(MIPU_VIEW_TOP/2u)*MIPU_PITCH;
    }
}

static u32 mipu_copy_banks(u32 work,u32 count,u32 config)
{
    const u32 ok=CALL(0x10263dbbu,u32,u32,u32,u32)(work,count,config);
    if (ok && count && count<=4u) mipu_graph_copy(work,config,count);
    return ok;
}

static void mipu_copy_current(u32 work,u32 config)
{
    CALL(0x10268f71u,void,u32,u32)(work,config);
    mipu_graph_copy(work,config,1u);
}

static void mipu_update_graph(u32 graph,u32 config)
{
    const u32 reader=OG_STANDBY_READER_DMA;
    if (graph!=6u || config!=MIPU_GRAPH-4u || !load(&return_attempt) ||
        HALF(reader+0x34u)!=OG_STANDBY_ISP_STOCK || !og_standby_frame_work(WORD(config+0x7e8u))) {
        CALL(0x102bdc21u,void,u32,u32)(graph,config);
        return;
    }

    /* 0x102bdc20 locks this graph around 0x102bd33e. Its online update
     * publishes the output endpoints but leaves the input DMA geometry set
     * by graph startup. Refresh it before publishing the new LCD endpoint. */
    const u32 runtime=OG_STANDBY_GRAPH_STATE, lock=runtime+8u;
    CALL(0x103d5919u,void,u32)(lock);
    if (WORD(runtime+4u)) {
        const u32 nodes=OG_STANDBY_GRAPH_NODES, input=MIPU_GRAPH+0x14u;
        const u32 writer=WORD(ISP_COMMON_PTR+0x24u);
        const u32 rows=known_ram(writer,4u) ? HALF(writer+2u) : 0u;
        if (rows==OG_STANDBY_ISP_H && WORD(runtime+0x88u)==nodes && WORD(nodes+0xcu)==reader &&
            BYTE(nodes+1u)<16u && HALF(reader+0x32u)==OG_STANDBY_ISP_W &&
            HALF(reader+0x34u)==OG_STANDBY_ISP_STOCK &&
            WORD(reader+0x14u)==OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_STOCK &&
            HALF(input+0x24u)==OG_STANDBY_ISP_H &&
            WORD(input+0x30u)-WORD(input+0x2cu)==OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_H) {
            HALF(reader+0x34u)=OG_STANDBY_ISP_H;
            WORD(reader+0x14u)=OG_STANDBY_ISP_PITCH*OG_STANDBY_ISP_H;
            CALL(0x102e1d69u,void,u32)(nodes);
        }
        CALL(0x102bd33fu,void,u32)(config);
    }
    CALL(0x103d58fbu,void,u32)(lock);
}

static u32 mipu_submit(u32 context)
{
    if (og_standby_frame_work(WORD(context+0xcu)))
        return CALL((u32)(mipu_submit_code+2)|1u,u32,u32)(context);
    if (!load(&mipu_active) || !mipu_work(WORD(context+0xcu)))
        return CALL(MIPU_SUBMIT_NATIVE,u32,u32)(context);
    return CALL((u32)(mipu_submit_code+2)|1u,u32,u32)(context);
}

static int build_mipu_submit(void)
{
    if (WORD(0x10269590u)!=CAPTURE_TYPE || WORD(0x10269594u)!=MIPU_GRAPH-4u ||
        copy_code(mipu_submit_code+2,MIPU_SUBMIT_NATIVE&~1u,MIPU_SUBMIT_COPY,0x9c8a8193u)) return 0;
    const u32 entry=(u32)(mipu_submit_code+2);
    WORD((u32)mipu_submit_code+0x558u)=CAPTURE_TYPE;
    WORD((u32)mipu_submit_code+0x55cu)=MIPU_GRAPH-4u;
    u32 stub=(u32)mipu_submit_code+MIPU_SUBMIT_STUBS;
    for (u32 i=0;i<sizeof(mipu_submit_calls)/sizeof(mipu_submit_calls[0]);++i,stub+=8u)
        write_call(entry+mipu_submit_calls[i][0],stub,mipu_submit_calls[i][1]);
    write_call(entry+0x0eau,stub,(u32)mipu_copy_current);
    write_call(entry+0x16eu,stub+8u,(u32)mipu_copy_banks);
    write_stub(stub+16u,0x10268d69u);
    const u32 exit=entry+0x18eu;
    HALF(exit)=(unsigned short)(0xe000u|((stub+16u-exit-4u)>>1));
    clean_code(mipu_submit_code,sizeof(mipu_submit_code));
    sync_code();
    return 1;
}

static void mipu_retire(void)
{
    store(&mipu_active,0u);
}
