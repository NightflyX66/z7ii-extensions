/* SPDX-License-Identifier: MIT */
#include "z72.h"
#include "inline_call.h"
#include "full_master.h"
#include "full_copy.h"
#include "film_grain.h"
#include "film_glow.h"
#include "slave_peer.h"
#ifdef Z72_SKIN_SOFTENING
#include "../skin_softening/skin.h"
#endif
#ifdef Z72_PHOTO_XPAN
#include "../photo_xpan/jpeg_crop.h"
#include "../photo_xpan/xpan.h"
#endif
#ifdef Z72_DATE_STAMP
#include "../date_stamp/stamp.h"
#endif

typedef z72_u32 u32;
#define WORD(a) (*(const volatile u32 *)(a))
#define HALF(a) (*(const volatile unsigned short *)(a))
#define BYTE(a) (*(const volatile unsigned char *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum { MAIN_JPEG=0x102b3363u, PAGE_TABLE=0xb2b74000u,
       MAX_WIDTH=8256, MAX_HEIGHT=5504, TILE_ROWS=32 };
enum { IDLE, QUEUED, WORKING, DONE };
enum { JPEG_IDLE, JPEG_PREPARING, JPEG_GRAINING, JPEG_GLOWING, NOTICE_SLEEP_MS=8, NOTICE_POLLS=6 };

struct luma_surface {
    u32 address,width,height,pitch;
    int cached;
#ifdef Z72_SKIN_SOFTENING
    u32 uv,uv_pitch;
    int cached_uv;
#endif
};
struct master_grain_tile {
    _Alignas(64) u32 state,width;
    struct film_grain grain;
    _Alignas(64) unsigned char data[TILE_ROWS*MAX_WIDTH];
};
static struct master_grain_tile tiles[2];
static struct film_glow glow_field;
static _Alignas(64) unsigned char scratch[MAX_WIDTH];
static u32 busy,notice_visible;
static enum z72_inline_result hook=Z72_INLINE_BUSY;

int full_master_grain_busy(void)
{
    u32 activity=__atomic_load_n(&busy,__ATOMIC_ACQUIRE);
    return activity==JPEG_GRAINING || activity==JPEG_GLOWING;
}

int full_master_glow_only(void) { return __atomic_load_n(&busy,__ATOMIC_ACQUIRE)==JPEG_GLOWING; }

void full_master_grain_notice_visible(void)
{
    if(full_master_grain_busy()) __atomic_store_n(&notice_visible,1,__ATOMIC_RELEASE);
}

static int identity_plane(u32 address,u32 bytes)
{
    if((address&63u) || address<0xb6000000u || address>0xffffffffu-bytes) return -1;
    int cached=0;
    for(u32 page=address>>20;page<=((address+bytes-1u)>>20);++page) {
        u32 entry=WORD(PAGE_TABLE+page*4u)^(page<<20);
        if(entry!=0x14422u && entry!=0x14426u) return -1;
        cached|=entry==0x14426u;
    }
    return cached;
}

static int main_luma(u32 request,struct luma_surface *surface)
{
    /* 0x102c7948 supplies the synchronous, full-size JPEG request on
     * the stock action's stack. Its first word points to the NV16 descriptor. */
    if((request&3u) || request<0xb1800000u || request>0xb5f00000u-0x2cu ||
       BYTE(request+0xcu) || WORD(request+0x28u)) return 0;
    u32 desc=WORD(request);
    if((desc&3u) || desc<0xb1800000u || desc>0xb5f00000u-0x1cu ||
       BYTE(desc)!=1u || HALF(desc+0xeu) || WORD(desc+0x10u)) return 0;
    u32 width=HALF(desc+0xau),height=HALF(desc+0xcu);
    u32 pitch=HALF(desc+2u),uv_pitch=HALF(desc+4u);
    if(!width || width>MAX_WIDTH || (width&1u) || !height || height>MAX_HEIGHT ||
       pitch<width || pitch>MAX_WIDTH+64u || uv_pitch<width || uv_pitch>MAX_WIDTH+64u) return 0;
    u32 ttbr,ctl;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0\n mrc p15,0,%1,c2,c0,2" : "=&r"(ttbr),"=&r"(ctl));
    if((ctl&0x80000007u) || (ttbr&0xffffc000u)!=PAGE_TABLE) return 0;
    u32 y=WORD(desc+0x14u),uv=WORD(desc+0x18u);
    u32 bytes=height*pitch,uv_bytes=height*uv_pitch;
    int cached=identity_plane(y,bytes);
    int cached_uv=identity_plane(uv,uv_bytes);
    if(cached<0 || cached_uv<0 || (y<uv+uv_bytes && uv<y+bytes) ||
       (cached && (pitch&31u))) return 0;
    *surface=(struct luma_surface){.address=y,.width=width,.height=height,.pitch=pitch,.cached=cached};
#ifdef Z72_SKIN_SOFTENING
    surface->uv=uv;
    surface->uv_pitch=uv_pitch;
    surface->cached_uv=cached_uv;
#endif
    return 1;
}

static void copy_bytes(unsigned char *to,const unsigned char *from,u32 width)
{
    if(!(((u32)to|(u32)from|width)&31u)) full_copy_aligned(to,from,width);
    else CALL(0x10360facu,void,void *,const void *,u32)(to,from,width);
}

static void transfer(const struct luma_surface *s,u32 first,unsigned char *tile,int commit)
{
    u32 bytes=s->width*TILE_ROWS;
    if(s->width==s->pitch && !s->cached) {
        unsigned char *y=(void *)(s->address+first*s->pitch);
        copy_bytes(commit ? y : tile,commit ? tile : y,bytes);
        return;
    }
    for(u32 i=0;i<TILE_ROWS;++i) {
        unsigned char *y=(void *)(s->address+(first+i)*s->pitch);
        unsigned char *row=tile+i*s->width;
        if(s->cached) z72_slave_peer_invalidate(y,s->width);
        copy_bytes(commit ? y : row,commit ? row : y,s->width);
        if(commit && s->cached) z72_slave_peer_clean(y,s->width);
    }
}

static void grain_rows(const struct luma_surface *s,struct film_grain grain,u32 first,u32 end)
{
    for(u32 row=first;row<end;++row) {
        unsigned char *y=(void *)(s->address+row*s->pitch);
        if(s->cached) z72_slave_peer_invalidate(y,s->width);
        copy_bytes(scratch,y,s->width);
        film_grain_row(scratch,s->width,film_grain_offset(grain,row));
        copy_bytes(y,scratch,s->width);
        if(s->cached) z72_slave_peer_clean(y,s->width);
    }
}

int full_master_grain_worker(unsigned index)
{
    struct master_grain_tile *tile=&tiles[index];
    u32 queued=QUEUED;
    if(!__atomic_compare_exchange_n(&tile->state,&queued,WORKING,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))
        return 0;
    full_tile_sync(tile->data,tile->width*TILE_ROWS,0);
    film_grain_tile(tile->data,tile->width,TILE_ROWS,tile->grain);
    full_tile_sync(tile->data,tile->width*TILE_ROWS,1);
    __atomic_store_n(&tile->state,DONE,__ATOMIC_RELEASE);
    return 1;
}

static void commit_tile(const struct luma_surface *s,struct master_grain_tile *tile,u32 first)
{
    full_tile_sync(tile->data,tile->width*TILE_ROWS,0);
    transfer(s,first,tile->data,1);
    __atomic_store_n(&tile->state,IDLE,__ATOMIC_RELEASE);
}

static void master_grain(const struct luma_surface *s,struct film_grain grain,u32 workers)
{
    u32 mpidr;
    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(mpidr));
    workers&=~(1u<<(mpidr&1u));
    /* Only the encoder task touches the camera surface and writeback.
     * A late worker can complete only into its private tile. */
    u32 pending[2]={0,0},first=0,end=s->height;
    for(unsigned i=0;i<2;++i) {
        if(__atomic_load_n(&tiles[i].state,__ATOMIC_ACQUIRE)==DONE)
            __atomic_store_n(&tiles[i].state,IDLE,__ATOMIC_RELEASE);
    }
    while(first<end) {
        for(unsigned i=0;i<2;++i) {
            if(!(workers&(1u<<i))) continue;
            struct master_grain_tile *tile=&tiles[i];
            u32 state=__atomic_load_n(&tile->state,__ATOMIC_ACQUIRE);
            if(state==DONE && pending[i]) {
                commit_tile(s,tile,pending[i]);
                pending[i]=0;
                state=IDLE;
            }
            if(state==IDLE && end-first>=3*TILE_ROWS) {
                end-=TILE_ROWS;
                transfer(s,end,tile->data,0);
                tile->width=s->width;
                tile->grain=film_grain_offset(grain,end);
                full_tile_sync(tile->data,s->width*TILE_ROWS,1);
                pending[i]=end;
                __atomic_store_n(&tile->state,QUEUED,__ATOMIC_RELEASE);
            }
        }
        u32 n=end-first<8u ? end-first : 8u;
        grain_rows(s,grain,first,first+n);
        first+=n;
    }
    for(unsigned i=0;i<2;++i) {
        if(!pending[i]) continue;
        struct master_grain_tile *tile=&tiles[i];
        if(__atomic_load_n(&tile->state,__ATOMIC_ACQUIRE)==DONE) {
            commit_tile(s,tile,pending[i]);
        } else {
            u32 queued=QUEUED;
            __atomic_compare_exchange_n(&tile->state,&queued,IDLE,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
            grain_rows(s,grain,pending[i],pending[i]+TILE_ROWS);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static __attribute__((used)) u32 master_jpeg(u32 request,u32 owner)
{
#ifdef Z72_SKIN_SOFTENING
    if(z72_skin_level()) {
        struct luma_surface surface;
        if(main_luma(request,&surface)) {
            const struct z72_skin_surface image={(void *)surface.address,(const void *)surface.uv,
                surface.width,surface.height,surface.pitch,surface.uv_pitch,surface.cached,surface.cached_uv};
            z72_skin_jpeg(owner,&image);
        } else z72_skin_jpeg(owner,0);
    }
#endif
    u32 packed=full_master_grain_settings();
    u32 idle=JPEG_IDLE;
    if(packed && __atomic_compare_exchange_n(&busy,&idle,JPEG_PREPARING,0,
                                             __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
        struct luma_surface surface;
        if(main_luma(request,&surface)) {
            u32 level=packed&255u;
            struct glow_settings glow=glow_unpack(packed);
            __atomic_store_n(&notice_visible,0,__ATOMIC_RELAXED);
            __atomic_store_n(&busy,level ? JPEG_GRAINING : JPEG_GLOWING,__ATOMIC_RELEASE);
            /* Give the GUI a chance to run before the master encoder fills
             * its core with grain work. Always proceed if a native panel
             * keeps the notice hidden or the GUI does not get a turn. */
            u32 polls=0;
            for(;polls<NOTICE_POLLS && !__atomic_load_n(&notice_visible,__ATOMIC_ACQUIRE);++polls)
                CALL(0x103dc539u,void,u32)(NOTICE_SLEEP_MS);
            if(glow.mode)
                film_glow_apply(&glow_field,(void *)surface.address,surface.width,surface.height,
                                surface.pitch,surface.cached,glow,scratch,copy_bytes,
                                z72_slave_peer_invalidate,z72_slave_peer_clean);
            if(level) {
                static u32 serial;
                u32 amplitude=(2u<<level)-1u;
                struct film_grain grain={(++serial*0x85ebca6bu)|1u,amplitude*0x01010101u,
                                         0,(packed>>8)&255u,(packed>>16)&255u};
                master_grain(&surface,grain,(packed>>24)&3u);
            }
            __asm__ volatile("dsb sy" ::: "memory");
        }
        __atomic_store_n(&busy,JPEG_IDLE,__ATOMIC_RELEASE);
    }
#ifdef Z72_PHOTO_XPAN
    const u32 area=z72_xpan_capture_area();
#ifdef Z72_DATE_STAMP
    struct stamp_jpeg stamp;
    stamp.encoder=MAIN_JPEG;
    stamp.owner=owner;
    if (z72_stamp_master_snapshot(&stamp.style))
        return z72_xpan_crop_jpeg(request,z72_stamp_encode,&stamp,0xb1800000u,0xb5f00000u,area);
#endif
    if (area)
        return z72_xpan_crop_jpeg(request,z72_native_jpeg_encode,(void *)MAIN_JPEG,0xb1800000u,0xb5f00000u,area);
#endif
    (void)owner;
    return CALL(MAIN_JPEG,u32,u32)(request);
}

/* The native full JPEG action retains its per-photo owner in r4. */
static __attribute__((naked)) void master_jpeg_entry(void)
{
    __asm__ volatile("mov r1,r4\n b master_jpeg");
}

int full_master_grain_install(void)
{
    static const struct z72_inline_site site={
        .site=0x102c7948u,.original=0xfd0bf7ebu,.continuation=0x141cf8d4u,.island=0x100ffd30u
    };
    if(hook==Z72_INLINE_BUSY) hook=z72_inline_call_install(&site,(u32)master_jpeg_entry);
    return hook==Z72_INLINE_READY;
}
