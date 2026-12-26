/* SPDX-License-Identifier: MIT */
#include "platform.h"
#include "diagnostics.h"
#include "dual_host.h"
#ifdef Z72_CARD_LOADER
#include "host_version.h"
#include "menu.h"
#endif
#ifdef Z72_CARD_DUAL_PRIVATE
#include "card_slave.h"
#endif

#define HEADER Z72_HOST_HEADER
#define MAX_FILE Z72_HOST_MAX_FILE
#ifndef Z72_READ_CHUNK
#define Z72_READ_CHUNK 65536u
#endif
#ifndef Z72_DIRECT_IMAGE_READ
#define Z72_DIRECT_IMAGE_READ 0
#endif
enum { NO_CARD=1, NO_FILE, BAD_SIZE, ALLOC_FAILED, READ_FAILED, CLOSE_FAILED,
       BAD_HEADER, BAD_CRC, BAD_RELOC, MODULE_FAILED, LOADED };
enum { CFB_SLOT, SD_SLOT };

#ifdef Z72_CARD_LOADER
#define Z72_PRIVATE_LOADER_BASE 0xad000000u
#define Z72_PRIVATE_LOADER_END 0xae000000u
#define Z72_RTOS_HEAP_END 0xb5f00000u
#define MAX_MEMORY (Z72_PRIVATE_LOADER_END-Z72_PRIVATE_LOADER_BASE)

static u8 *private_scratch(void)
{
    const volatile u32 *page_table=(const volatile u32 *)0xb2b74000u;
    u32 ttbr0;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0" : "=r"(ttbr0));
    if ((ttbr0&0xffffc000u)!=(u32)page_table) return 0;
    if (*(const volatile u32 *)0xb18ad8d4u!=Z72_RTOS_HEAP_END) return 0;
    /* The 16 MiB image reservation is followed by aligned read staging. */
    for (u32 page=Z72_PRIVATE_LOADER_BASE>>20;page<=(Z72_PRIVATE_LOADER_END>>20);++page)
        if (page_table[page]!=((page<<20)|0x14426u)) return 0;
    return (u8 *)Z72_PRIVATE_LOADER_END;
}
#else
#define MAX_MEMORY Z72_HOST_MAX_MEMORY
#endif

#ifndef Z72_CARD_LOADER
static u32 mode(void) { return *(const volatile u8 *)0xb1818d28; }
struct state {
    u32 task[8];
    /* Preserve the observation fields and diagnostics offset used by existing probes. */
    u32 reserved_grid;
    u8 *image;
    u32 memory_size;
    u32 reserved_pending_grid;
    struct load_diagnostics diagnostics;
};
_Static_assert(__builtin_offsetof(struct state, diagnostics)==48, "Diagnostics offset");
#define ANCHOR ((volatile u32 *)0xb18aedb8)
static struct state *current(void)
{
    u32 p=ANCHOR[0];
    if(!p || (p^ANCHOR[1])!=~0u) return 0;
    return (struct state *)p;
}
static u32 grid_table(const u16 *table)
{
    (void)table;
    return 0;
}
static const struct z72_api api = {Z72_ABI, sizeof(api), Z72_TARGET, mode, grid_table};
#endif

static void copy(u8 *dst, const u8 *src, u32 size)
{
    for (u32 i=0; i<size; ++i) dst[i] = src[i];
}

#ifndef Z72_CARD_LOADER
static u8 *aligned_buffer(void *allocation)
{
    return (u8 *)(((u32)allocation+63)&~63u);
}
#endif

#ifndef Z72_CARD_LOADER
static void *timed_allocate(struct load_diagnostics *d, u32 size)
{
    u32 start=tick();
    void *allocation=allocate(size);
    d->allocate_ms+=tick()-start;
    return allocation;
}
#endif

static int read_block(u32 *file, u8 *buffer, u32 count, u32 eof, struct load_diagnostics *d)
{
    u32 capacity=count+eof, actual=0;
    u32 cache_size=(capacity+63)&~63u;
    struct { u32 kind; u8 *buffer; u32 capacity; } request={1,buffer,capacity};
    invalidate(buffer,cache_size);
    u32 start=tick();
    u32 result=FN(0x104d3d83,u32,u32 *,void *,u32,u32 *)(file,&request,capacity,&actual);
#ifdef Z72_DUAL_HOST
    if (!d) {
        invalidate(buffer,cache_size);
        return result==FS_OK && actual==count;
    }
#endif
    d->read_ms+=tick()-start;
    invalidate(buffer,cache_size);
    d->read_rc=result;
    ++d->read_calls;
    d->requested_bytes+=capacity;
    d->actual_bytes+=actual;
    if(capacity>d->max_request_bytes) d->max_request_bytes=capacity;
    if(result==FS_OK && actual==count) return 1;
    ++d->read_failures;
    d->failed_read_rc=result;
    d->failed_read_actual=actual;
    return 0;
}

static u32 checksum(struct load_diagnostics *d, u32 crc, const void *data, u32 size)
{
    u32 start=tick();
    /* C 1.70 reflected IEEE CRC-32 with zlib-compatible incremental state. */
    crc=FN(0x105ad2d3,u32,u32,const void *,u32)(crc,data,size);
    d->crc_ms+=tick()-start;
    return crc;
}

static void executable(u8 *image, u32 size)
{
    /* Clean modified data to PoU before publishing executable code. */
    u32 ctr;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 1" : "=r"(ctr));
    u32 line=((ctr>>16)&15u)==4 ? 64 : 32;
    for (u32 offset=0; offset<size; offset+=line) {
        u32 p=(u32)image+offset;
        __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" :: "r"(p) : "memory");
    }
    u32 zero=0;
    __asm__ volatile("dsb sy\n mcr p15, 0, %0, c7, c1, 0\n dsb sy\n isb sy"
                     :: "r"(zero) : "memory");
}

/* Stable observation points; they do not write firmware or emulator state. */
#ifndef Z72_CARD_LOADER
__attribute__((noinline)) u32 extension_call(u8 *image, u32 entry)
{
    return ((u32 (*)(const struct z72_api *))((u32)image + entry + 1))(&api);
}
__attribute__((noinline)) void extension_result(u32 status, void *image, u32 result)
{
    __asm__ volatile("" :: "r"(status), "r"(image), "r"(result) : "memory");
}
#endif

struct module {
    void *allocation;
    u8 *image;
    u32 image_size, memory_size, entry;
};

static int valid_header(const u32 *h, u32 size)
{
    u32 image=h[4], bss=h[5], entry=h[6], relocs=h[7];
    if(h[0]!=0x4d32375a || h[1]!=Z72_ABI || h[2]!=Z72_TARGET || h[3]!=size ||
       !image || image%64 || image>size-HEADER || bss>MAX_MEMORY-image ||
       entry%2 || entry>=image || relocs>(size-HEADER-image)/4 ||
       size!=HEADER+image+4*relocs) return 0;
    for(u32 i=9;i<16;++i) if(h[i]) return 0;
    return 1;
}

static u32 read_module(u32 *file, u8 *scratch, u32 size, struct module *m, struct load_diagnostics *d)
{
    if(!read_block(file,scratch,HEADER,0,d)) return READ_FAILED;
    u32 *h=(u32 *)scratch;
    if(!valid_header(h,size)) return BAD_HEADER;
    m->image_size=h[4];
    m->memory_size=h[4]+h[5];
    m->entry=h[6];
    u32 reloc_bytes=4*h[7], expected_crc=h[8];
    h[8]=0;
    u32 crc=checksum(d,0,scratch,HEADER);

#ifdef Z72_CARD_LOADER
    m->image=(u8 *)Z72_PRIVATE_LOADER_BASE;
#else
    m->allocation=timed_allocate(d,m->memory_size+63);
    if(!m->allocation) return ALLOC_FAILED;
    m->image=aligned_buffer(m->allocation);
    if(!m->image || (u32)m->image>~0u-m->memory_size) return ALLOC_FAILED;
#endif

    for(u32 offset=0;offset<m->image_size;) {
        u32 count=m->image_size-offset;
        if(count>Z72_READ_CHUNK) count=Z72_READ_CHUNK;
        u32 eof=!reloc_bytes && offset+count==m->image_size;
        u8 *dst=m->image+offset;
        /* Direct targets own whole cache lines. Route the EOF sentinel through scratch. */
        u8 *data=Z72_DIRECT_IMAGE_READ && !eof ? dst : scratch;
        if(!read_block(file,data,count,eof,d)) return READ_FAILED;
        crc=checksum(d,crc,data,count);
        if(data!=dst) {
            u32 start=tick();
            copy(dst,data,count);
            d->image_ms+=tick()-start;
        }
        offset+=count;
    }

    u32 previous=0, bad_reloc=0;
    for(u32 offset=0;offset<reloc_bytes;) {
        u32 count=reloc_bytes-offset;
        if(count>Z72_READ_CHUNK) count=Z72_READ_CHUNK;
        if(!read_block(file,scratch,count,offset+count==reloc_bytes,d)) return READ_FAILED;
        crc=checksum(d,crc,scratch,count);
        /* Relocate only private memory, and hash all original bytes even on a bad entry. */
        u32 start=tick();
        for(u32 i=0;!bad_reloc && i<count/4;++i) {
            u32 off=((const u32 *)scratch)[i];
            if(off%4 || off>m->image_size-4 || ((offset || i) && off<=previous)) {
                bad_reloc=1;
                break;
            }
            u32 *word=(u32 *)(m->image+off);
            if(*word>=m->memory_size) {
                bad_reloc=1;
                break;
            }
            *word+=(u32)m->image;
            previous=off;
        }
        d->reloc_ms+=tick()-start;
        offset+=count;
    }
    if(crc!=expected_crc) return BAD_CRC;
    return bad_reloc ? BAD_RELOC : 0;
}

#ifdef Z72_CARD_LOADER
static u32 load(const char *path,const struct z72_api *parent_api,struct load_diagnostics *d)
{
#else
static u32 load(u32 index, u8 **retained, u32 *module_result, struct load_diagnostics *d)
{
    const char *path=index==SD_SLOT ? "B:\\Z72APP.BIN" : "A:\\Z72APP.BIN";
    d->slot=index;
#endif
    ++d->attempts;
    d->file_bytes=d->read_rc=d->close_rc=0;
    u32 file[10];
    for(u32 i=0;i<10;++i) ((volatile u32 *)file)[i]=0;
    FN(0x104d3c01, void, u32 *, const char *)(file,path);
    u32 start=tick();
    d->open_rc=FN(0x104d3c05, u32, u32 *, u32, u32)(file, 0, 0);
    d->open_ms+=tick()-start;
    if (d->open_rc!=FS_OK) {
        ++d->open_failures;
        return NO_FILE;
    }
    u32 size=file[6], status=BAD_SIZE;
    d->file_bytes=size;
    void *scratch=0;
    struct module m={0};
    if (!file[7] && size>=HEADER+2 && size<=MAX_FILE) {
#ifdef Z72_CARD_LOADER
        scratch=private_scratch();
        status=scratch ? read_module(file,scratch,size,&m,d) : ALLOC_FAILED;
#else
        scratch=timed_allocate(d,Z72_READ_CHUNK+64+63);
        status=scratch ? read_module(file,aligned_buffer(scratch),size,&m,d) : ALLOC_FAILED;
#endif
    }
    start=tick();
    d->close_rc=FN(0x104d3c91,u32,u32 *)(file);
    d->close_ms+=tick()-start;
    if(d->close_rc!=FS_OK) {
        ++d->close_failures;
        status=CLOSE_FAILED;
    }
#ifndef Z72_CARD_LOADER
    if(scratch) release(scratch);
#endif
    if(status) {
        if(m.allocation) release(m.allocation);
        return status;
    }
    start=tick();
    for(u32 i=m.image_size;i<m.memory_size;++i) m.image[i]=0;
    d->bss_ms+=tick()-start;
    start=tick();
    executable(m.image,m.memory_size);
    d->cache_ms+=tick()-start;
    start=tick();
#ifdef Z72_CARD_LOADER
    d->module_result=((u32 (*)(const struct z72_api *))((u32)m.image+m.entry+1))(parent_api);
    d->entry_ms+=tick()-start;
    return d->module_result ? MODULE_FAILED : LOADED;
#else
    *module_result=extension_call(m.image,m.entry);
    d->entry_ms+=tick()-start;
    if(*module_result) {
        /* An ABI 1 entry can fail after registering callbacks outside the host. */
        d->retained_failed_image=(u32)m.image;
        return MODULE_FAILED;
    }
    __asm__ volatile("dmb sy" ::: "memory");
    struct state *s=current();
    s->image=m.image;
    s->memory_size=m.memory_size;
    /* The module and its BSS remain valid until power-off. No hot unload. */
    *retained=m.image;
    return LOADED;
#endif
}

#ifdef Z72_CARD_LOADER
static struct z72_menu_storage failure_menu;

#ifdef Z72_CARD_DUAL_PRIVATE
__attribute__((used,section(".z72_peer"),aligned(64)))
static struct z72_card_slave_file slave_file={.magic=Z72_CARD_SLAVE_MAGIC};

static u32 stage_slave(u32 slot,struct load_diagnostics *d)
{
    u8 *scratch=private_scratch();
    const volatile struct z72_slave_state *state=(const void *)Z72_SLAVE_ALIASED(Z72_SLAVE_STATE);
    const volatile u32 *slave_table=(const void *)Z72_SLAVE_ALIASED(Z72_SLAVE_PRIVATE_TABLE);
    if (!scratch ||
        !z72_card_slave_sections((const volatile u32 *)0xb2b74000u,Z72_SLAVE_ALIASED(Z72_SLAVE_PRIVATE_BASE)))
        return ALLOC_FAILED;
    for (u32 wait=0;;++wait) {
        z72_invalidate_from_poc(state,sizeof(*state));
        if (state->request==Z72_SLAVE_AVAILABLE) break;
        if (wait==100u) return NO_CARD;
        delay(10);
    }
    if (!z72_card_slave_sections(slave_table,Z72_SLAVE_PRIVATE_BASE)) return ALLOC_FAILED;

    u32 file[10];
    for (u32 i=0;i<10;++i) ((volatile u32 *)file)[i]=0;
    const char *path=slot==SD_SLOT ? "B:\\Z72SMAIN.BIN" : "A:\\Z72SMAIN.BIN";
    FN(0x104d3c01,void,u32 *,const char *)(file,path);
    if (FN(0x104d3c05,u32,u32 *,u32,u32)(file,0,0)!=FS_OK) return NO_FILE;
    const u32 size=file[6];
    u32 status=BAD_SIZE;
    if (!file[7] && size>=HEADER+64u && size<=MAX_FILE) {
        const u32 stage=z72_card_stage_address(size);
        u8 *destination=(void *)Z72_SLAVE_ALIASED(stage);
        status=0;
        for (u32 offset=0;offset<size;) {
            u32 count=size-offset;
            if (count>Z72_READ_CHUNK) count=Z72_READ_CHUNK;
            if (!read_block(file,scratch,count,offset+count==size,d)) {
                status=READ_FAILED;
                break;
            }
            copy(destination+offset,scratch,count);
            z72_clean_to_poc(destination+offset,count);
            offset+=count;
        }
        if (!status) slave_file.address=stage;
    }
    if (FN(0x104d3c91,u32,u32 *)(file)!=FS_OK) return CLOSE_FAILED;
    if (status) return status;
    slave_file.slot=slot;
    slave_file.bytes=size;
    z72_clean_to_poc(&slave_file,sizeof(slave_file));
    return 0;
}
#endif

static u32 show_failure(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return 0;
}

static void show_load_failure(const char *label)
{
    const struct z72_menu_row row={label,show_failure,0xd7};
    if (!z72_menu_prepare_groups(&failure_menu,&row,1,1))
        z72_menu_publish_rows(&failure_menu,1);
}

u32 z72_main(const struct z72_api *parent_api)
{
    if (parent_api->abi!=Z72_ABI || parent_api->size<sizeof(*parent_api) ||
       parent_api->target!=Z72_TARGET || z72_host_detect()!=Z72_HOST_R5) return BAD_HEADER;
    const int slot=z72_r4_load_slot();
    if (slot==Z72_LOAD_SLOT_UNKNOWN) return NO_CARD;
    const char *path=slot==Z72_LOAD_SLOT_SD ? "B:\\Z72MAIN.BIN" : "A:\\Z72MAIN.BIN";
    struct load_diagnostics diagnostics;
    for (u32 i=0;i<sizeof(diagnostics)/4u;++i) ((volatile u32 *)&diagnostics)[i]=0;
#ifdef Z72_CARD_DUAL_PRIVATE
    u32 slave_status=stage_slave(slot,&diagnostics);
    for (u32 retry=0;slave_status==READ_FAILED && retry<2;++retry) {
        delay(100);
        slave_status=stage_slave(slot,&diagnostics);
    }
    if (slave_status) {
        const char *label=slave_status==NO_FILE ? "Dual RAM: need Z72SMAIN.BIN" :
            slave_status==NO_CARD ? "Dual RAM: slave loader not ready" :
            slave_status==ALLOC_FAILED ? "Dual RAM: mapping mismatch" : "Dual RAM: slave file failed";
        show_load_failure(label);
        return slave_status;
    }
#endif
    u32 status=load(path,parent_api,&diagnostics);
    for (u32 retry=0;status==READ_FAILED && retry<2;++retry) {
        delay(100);
        status=load(path,parent_api,&diagnostics);
    }
    /* R5 starts the companion on the selected card after this entry returns zero. */
    if (status==LOADED) return 0;
    if (status!=MODULE_FAILED) {
        const char *label=status==NO_FILE ? "AD loader: need Z72MAIN.BIN" :
            status==ALLOC_FAILED ? "AD loader: mapping mismatch" : "AD loader: file invalid";
        show_load_failure(label);
    }
    return status;
}
#else
static int slot_ready(u32 index)
{
    void *slot=FN(0x10509395,void *,u32)(index);
    u32 ready=0,answered=0;
    return slot && FN(0x10495c1d,u32,void *,u32,u32 *,u32 *)(slot,0,&ready,&answered)==FS_OK && ready;
}

#ifdef Z72_DUAL_HOST
static const struct z72_slave_state *const slave_state =
    (const void *)(Z72_PEER_BASE + Z72_SLAVE_STATE - 0xc0000000u);

static u8 *slave_destination(u32 request, u32 size)
{
    for (u32 attempt=0; attempt<200; ++attempt) {
        z72_invalidate_from_poc(slave_state,sizeof(*slave_state));
        if (slave_state->request==request) {
            int status=slave_state->status;
            if (status==Z72_SLAVE_RECEIVING) {
                __asm__ volatile("dmb sy" ::: "memory");
                u32 address=slave_state->image;
                if ((address&63) || address<0xc0000000u || address>0xd0000000u-size)
                    return 0;
                return (u8 *)(Z72_PEER_BASE+address-0xc0000000u);
            }
            if (status>0) return 0;
        }
        delay(10);
    }
    return 0;
}

static int copy_slave_file(u32 *file, u8 *destination, u8 *scratch,
                           const struct z72_slave_transfer *transfer)
{
    copy(destination,transfer->header,HEADER);
    z72_clean_to_poc(destination,HEADER);
    for (u32 offset=HEADER; offset<transfer->file_size;) {
        u32 count=transfer->file_size-offset;
        if (count>Z72_READ_CHUNK) count=Z72_READ_CHUNK;
        if (!read_block(file,scratch,count,offset+count==transfer->file_size,0)) return 0;
        copy(destination+offset,scratch,count);
        z72_clean_to_poc(destination+offset,count);
        offset+=count;
    }
    return 1;
}

static void start_slave_module(u32 slot)
{
    z72_invalidate_from_poc(slave_state,sizeof(*slave_state));
    if (slave_state->request!=Z72_SLAVE_AVAILABLE) return;

    u32 file[10];
    for (u32 i=0;i<10;++i) ((volatile u32 *)file)[i]=0;
    FN(0x104d3c01, void, u32 *, const char *)(file, slot==SD_SLOT ? "B:\\Z72SLV.BIN" : "A:\\Z72SLV.BIN");
    if (FN(0x104d3c05,u32,u32 *,u32,u32)(file,0,0)!=FS_OK) return;

    void *allocation=0, *scratch_allocation=0;
    struct z72_slave_transfer *transfer=0;
    int sent=0, copied=0;
    u32 size=file[6];
    if (!file[7] && size>=HEADER+64 && size<=MAX_FILE) {
        allocation=allocate(sizeof(*transfer)+63);
        scratch_allocation=allocate(Z72_READ_CHUNK+64+63);
    }
    if (allocation && scratch_allocation) {
        transfer=(void *)aligned_buffer(allocation);
        u8 *scratch=aligned_buffer(scratch_allocation);
        u32 address=(u32)transfer;
        if (address>=0xb0000000u && address<=0xc0000000u-sizeof(*transfer) &&
            read_block(file,scratch,HEADER,0,0)) {
            transfer->result=Z72_TRANSFER_PENDING;
            transfer->file_size=size;
            transfer->slot=slot;
            copy(transfer->header,scratch,HEADER);
            z72_clean_to_poc(transfer,sizeof(*transfer));
            u32 request=Z72_PEER_BASE+address-0xb0000000u;
            sent=FN(0x10388667,int,u32,u32,u32,const u32 *)(8,Z72_SLAVE_REQUEST,4,&request);
            u8 *destination=sent ? slave_destination(request,size) : 0;
            if (destination) copied=copy_slave_file(file,destination,scratch,transfer);
        }
    }
    u32 closed=FN(0x104d3c91,u32,u32 *)(file);
    if (sent) {
        /* Keep the descriptor live for a late receiver until power-off. */
        transfer->result=copied && closed==FS_OK ? Z72_TRANSFER_DONE : Z72_TRANSFER_ABORTED;
        z72_clean_to_poc(transfer,32);
    } else if (allocation) {
        release(allocation);
    }
    if (scratch_allocation) release(scratch_allocation);
}
#endif

static void worker(void *task)
{
    (void)task;
    struct load_diagnostics *d=&current()->diagnostics;
    d->version=1;
    d->size=sizeof(*d);
    d->slot=SD_SLOT+1;
    d->started_ms=tick();
    u32 status=NO_CARD, result=0;
    u32 app_seen=0, retry_read=0;
    u8 *image=0;
    for(u32 attempt=0;attempt<100;++attempt) {
        ++d->polls;
        const volatile u8 *app=(const volatile u8 *)0xb1811e40;
        if(app[0]==1 && app[16]==3 && app[24]==2) {
            if(!app_seen) {
                app_seen=1;
                d->app_wait_ms=tick()-d->started_ms;
            }
            /* Give the existing SD module first choice among ready slots. */
            for(int index=SD_SLOT;index>=CFB_SLOT;--index) {
                if(!slot_ready(index)) continue;
                if(!d->attempts) d->card_wait_ms=tick()-d->started_ms-d->app_wait_ms;
                d->read_retries+=retry_read;
                retry_read=0;
                status=load(index,&image,&result,d);
                if(status==READ_FAILED) retry_read=1;
                if(status!=NO_FILE) break;
            }
            /* READ_FAILED is retryable only after the file closed successfully. */
            if(status!=NO_CARD && status!=NO_FILE && status!=READ_FAILED) break;
        }
        delay(100);
    }
    d->elapsed_ms=tick()-d->started_ms;
    if(!app_seen) d->app_wait_ms=d->elapsed_ms;
    if(!d->attempts) d->card_wait_ms=d->elapsed_ms-d->app_wait_ms;
    d->module_result=result;
    __asm__ volatile("dmb sy" ::: "memory");
    d->status=status;
    extension_result(status,image,result);
#ifdef Z72_DUAL_HOST
    if (status==LOADED) start_slave_module(d->slot);
#endif
    /* Native tk_ext_tsk makes this task dormant; its stack is kept until reboot. */
    for(;;) FN(0x101045f1,void,void)();
}

/* Called once by the original AUTOOP initialization, without changing inputs. */
void extension_boot(void)
{
    FN(0x104e0695,void,void)();
    if(current()) return;
    struct state *s=allocate(sizeof(*s));
    if(!s) return;
    for(u32 i=0;i<sizeof(*s)/4;++i) ((volatile u32 *)s)[i]=0;
    _Alignas(4) u8 descriptor[28];
    const u8 *original=FN(0x103d3dff,const u8 *,u32)(0x10005);
    copy(descriptor,original,sizeof(descriptor));
    descriptor[0]=1;
    *(u32 *)(descriptor+8)=8192;
    *(u16 *)(descriptor+26)=0;
    FN(0x103dc46b,int,void *,void (*)(void *),void *)(s,worker,descriptor);
    if((int)s->task[0]<=0) { release(s); return; }
    ANCHOR[0]=(u32)s;
    ANCHOR[1]=~(u32)s;
    __asm__ volatile("dmb sy" ::: "memory");
    FN(0x103606df,int,void *)(s);
}
#endif
