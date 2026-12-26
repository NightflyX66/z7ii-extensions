/* SPDX-License-Identifier: MIT */
#include "skin.h"
#include "slave_peer.h"
#include <stdint.h>

typedef uint32_t u32;
#define WORD(a) (*(const volatile u32 *)(a))
#define HALF(a) (*(const volatile unsigned short *)(a))

enum { FX_WIDTH=8256, FX_HEIGHT=5504, HALO=2 };
static _Alignas(64) unsigned char rows[2*HALO+1][FX_WIDTH];
static u32 filter_busy;

int z72_skin_read_faces(u32 block,struct z72_skin_faces *faces)
{
    faces->width=HALF(block+6u);
    faces->height=HALF(block+8u);
    faces->count=0;
    const u32 count=WORD(block+0xcu);
    if (faces->width<64 || faces->width>1920 || faces->height<64 || faces->height>1920 || count>16)
        return 0;
    for (u32 i=0;i<count && faces->count<Z72_SKIN_FACE_LIMIT;++i) {
        const u32 entry=block+0x10u+i*18u;
        const struct z72_skin_face face={HALF(entry),HALF(entry+2),HALF(entry+4),HALF(entry+6)};
        if (face.x<faces->width && face.y<faces->height && face.w>=16 && face.w<=faces->width &&
            face.h>=16 && face.h<=faces->height) faces->face[faces->count++]=face;
    }
    return 1;
}

static unsigned difference(unsigned a,unsigned b) { return a>b ? a-b : b-a; }

/* Nikon's 0x102c7ba6 uses this map when it copies the 0x1fc4 centers to
 * 0x1e94 for metadata. Apply it to the private copy before JPEG encoding. */
static void map_faces(struct z72_skin_faces *faces,u32 settings,u32 mapping)
{
    const uint16_t geometry[]={faces->width,faces->height};
    const u32 params[15]={[4]=1,[6]=settings+0x584u};
    void (*map)(const int32_t *,const uint16_t *,const uint16_t *,int32_t *,const u32 *)=(void *)mapping;
    unsigned count=0;
    for (unsigned i=0;i<faces->count;++i) {
        struct z72_skin_face face=faces->face[i];
        const int32_t input[]={(int32_t)(face.x*256u),(int32_t)(face.y*256u)};
        int32_t output[2];
        map(input,geometry,geometry,output,params);
        if (output[0]<0 || (u32)output[0]>=faces->width*256u ||
            output[1]<0 || (u32)output[1]>=faces->height*256u) continue;
        face.x=(u32)output[0]>>8;
        face.y=(u32)output[1]>>8;
        faces->face[count++]=face;
    }
    faces->count=count;
}

static unsigned divide(unsigned numerator,unsigned denominator)
{
    unsigned result;
    /* The EXPEED 6 Cortex-A7 supports integer division in Thumb state. */
    __asm__(".arch_extension idiv\n udiv %0,%1,%2" : "=r"(result) : "r"(numerator),"r"(denominator));
    return result;
}

struct span { unsigned left,right; };
struct region {
    struct span x;
    unsigned top,bottom;
    struct z72_skin_face face;
    unsigned scale_x;
};
struct row_face { unsigned x,w,scale_x,y2,lip; };

/* Regions are visited left to right. Merge before the pixel pass so a pixel
 * shared by two faces is blended once with the stronger of their weights. */
static unsigned merge_span(struct span *spans,unsigned count,struct span next)
{
    if (count && next.left<=spans[count-1].right) {
        if (next.right>spans[count-1].right) spans[count-1].right=next.right;
        return count;
    }
    spans[count]=next;
    return count+1;
}

static int smooth(const struct z72_skin_surface *image,const struct z72_skin_faces *shot,u32 strength)
{
    struct region regions[Z72_SKIN_FACE_LIMIT];
    unsigned count=0,top=FX_HEIGHT-HALO,bottom=HALO;
    for (u32 i=0;i<shot->count;++i) {
        const struct z72_skin_face *src=&shot->face[i];
        struct region region;
        struct z72_skin_face *face=&region.face;
        face->x=divide(src->x*FX_WIDTH,shot->width);
        face->y=divide(src->y*FX_HEIGHT,shot->height);
        /* Radii of the feathered mask are smaller than half the native box. */
        face->w=divide(src->w*FX_WIDTH*2u,shot->width*5u);
        face->h=divide(src->h*FX_HEIGHT*2u,shot->height*5u);
        region.scale_x=divide(1u<<20,face->w);
        region.x.left=face->x>face->w+HALO ? face->x-face->w : HALO;
        region.top=face->y>face->h+HALO ? face->y-face->h : HALO;
        region.x.right=face->x+face->w<FX_WIDTH-HALO ? face->x+face->w : FX_WIDTH-HALO;
        region.bottom=face->y+face->h<FX_HEIGHT-HALO ? face->y+face->h : FX_HEIGHT-HALO;
        if (region.x.left>=region.x.right || region.top>=region.bottom) continue;
        if (region.top<top) top=region.top;
        if (region.bottom>bottom) bottom=region.bottom;
        unsigned pos=count++;
        while (pos && regions[pos-1].x.left>region.x.left) {
            regions[pos]=regions[pos-1];
            --pos;
        }
        regions[pos]=region;
    }
    if (!count) return 0;

    static const unsigned gain[]={0,11,21,32};
    unsigned changed=0;
    for (unsigned y=top-HALO;y<bottom+HALO;++y) {
        unsigned char *line=image->y+y*image->pitch_y;
        unsigned char *copy=rows[y%(2*HALO+1)];
        struct span spans[Z72_SKIN_FACE_LIMIT];
        unsigned copies=0;
        /* Save original luma for the current and neighboring output rows. */
        for (unsigned i=0;i<count;++i) {
            const struct region *region=&regions[i];
            if (y<region->top-HALO || y>=region->bottom+HALO) continue;
            const struct span halo={region->x.left-HALO,region->x.right+HALO};
            copies=merge_span(spans,copies,halo);
        }
        if (copies && image->cached_y) z72_slave_peer_invalidate(line,FX_WIDTH);
        for (unsigned i=0;i<copies;++i)
            for (unsigned x=spans[i].left;x<spans[i].right;++x) copy[x]=line[x];
        if (y<top+HALO) continue;

        const unsigned cy=y-HALO;
        struct row_face active[Z72_SKIN_FACE_LIMIT];
        unsigned spans_count=0,active_count=0;
        for (unsigned i=0;i<count;++i) {
            const struct region *region=&regions[i];
            const struct z72_skin_face *face=&region->face;
            const unsigned dy=difference(cy,face->y);
            if (dy>=face->h || (cy<=face->y && dy<face->h/2u)) continue;
            const unsigned normal=divide(dy*64u,face->h);
            const unsigned lip=cy>face->y+face->h/3u ? face->w/2u : 0;
            active[active_count++]=(struct row_face){face->x,face->w,region->scale_x,normal*normal,lip};
            spans_count=merge_span(spans,spans_count,region->x);
        }
        if (!spans_count) continue;
        unsigned char *dst=image->y+cy*image->pitch_y;
        const unsigned char *uv=image->uv+cy*image->pitch_uv;
        const unsigned char *center=rows[cy%(2*HALO+1)];
        const unsigned char *above=rows[(cy-HALO)%(2*HALO+1)];
        if (image->cached_uv) z72_slave_peer_invalidate(uv,FX_WIDTH);
        unsigned row_changed=0;
        for (unsigned span=0;span<spans_count;++span) {
            for (unsigned x=spans[span].left;x<spans[span].right;++x) {
                const unsigned cb=uv[x&~1u],cr=uv[x|1u],p=center[x];
                if (cb<78 || cb>134 || cr<132 || cr>180 || p<32 || p>238) continue;
                unsigned weight=0;
                for (unsigned i=0;i<active_count;++i) {
                    const struct row_face *face=&active[i];
                    const unsigned dx=difference(x,face->x);
                    if (dx>=face->w || dx<face->lip) continue;
                    const unsigned normal=(dx*face->scale_x)>>14;
                    const unsigned radius=face->y2+normal*normal;
                    const unsigned feather=radius<4096u ? (4096u-radius)/64u : 0;
                    if (feather>weight) weight=feather;
                }
                if (!weight) continue;
                const unsigned a=above[x],b=copy[x],c=center[x-HALO],d=center[x+HALO];
                if (difference(a,p)>18 || difference(b,p)>18 || difference(c,p)>18 || difference(d,p)>18) continue;
                const unsigned avg=(a+b+c+d+2u)/4u;
                const unsigned blend=(difference(avg,p)*weight*gain[strength]+1024u)/2048u;
                if (!blend) continue;
                dst[x]=(unsigned char)(avg>=p ? p+blend : p-blend);
                row_changed=1;
            }
        }
        if (row_changed && image->cached_y) z72_slave_peer_clean(dst,FX_WIDTH);
        changed|=row_changed;
    }
    if (changed) __asm__ volatile("dsb sy" ::: "memory");
    return changed!=0;
}

static inline u32 ticks(void)
{
    u32 low,high;
    __asm__ volatile("isb\n mrrc p15,0,%0,%1,c14" : "=&r"(low),"=&r"(high) :: "memory");
    return low;
}

enum z72_skin_result z72_skin_filter(const struct z72_skin_surface *image,struct z72_skin_faces *faces,
                                    u32 strength,u32 settings,u32 mapping,u32 *elapsed_us)
{
    *elapsed_us=0;
    if (!strength || strength>=SKIN_LEVELS || !faces->count) return SKIN_NO_MATCH;
    if (!image || image->width!=FX_WIDTH || image->height!=FX_HEIGHT ||
        difference(faces->width*FX_HEIGHT,faces->height*FX_WIDTH)>faces->height*FX_WIDTH/50u)
        return SKIN_UNSUPPORTED;
    if (__atomic_exchange_n(&filter_busy,1u,__ATOMIC_ACQUIRE)) return SKIN_BUSY;
    const u32 start=ticks();
    if (mapping) map_faces(faces,settings,mapping);
    const int changed=faces->count && smooth(image,faces,strength);
    /* C 1.70 uses a 48 MHz physical counter on both E6 processors. */
    *elapsed_us=(ticks()-start)/48u;
    __atomic_store_n(&filter_busy,0u,__ATOMIC_RELEASE);
    return changed ? SKIN_APPLIED : SKIN_NO_CHANGE;
}
