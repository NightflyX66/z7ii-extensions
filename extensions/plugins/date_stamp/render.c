/* SPDX-License-Identifier: MIT */
#include "stamp.h"
#include "../../sdk/abi/slave_peer.h"
#include "../photo_xpan/jpeg_crop.h"

typedef uint32_t u32;
typedef unsigned char byte;
#define WORD(a) (*(const volatile u32 *)(a))

#ifdef Z72_STAMP_SLAVE
enum { CONTEXT_START=0xc1000000u, CONTEXT_END=0xc8200000u,
       PLANE_START=0xc8000000u, PAGE_TABLE=0xc18e4000u,JPEG_MODE=0x10135ac1u,
       BACKUP_ALLOC=0x10069db9u,BACKUP_FREE=0x10069e07u };
#else
enum { CONTEXT_START=0xb1800000u, CONTEXT_END=0xb5f00000u,
       PLANE_START=0xb6000000u, PAGE_TABLE=0xb2b74000u,JPEG_MODE=0x103ad5c1u,
       BACKUP_ALLOC=0x1034fe31u,BACKUP_FREE=0x1034fe7fu };
#endif

enum { COLS=8, ROWS=12, TEXT_MAX=28, BACKUP_BYTES=512*1024,
       PREVIEW_BACKUP_BYTES=128*1024,PREVIEWS=3 };
static u32 occupied,preview_busy;

struct stamp_plan {
    u32 left,top,right,bottom,origin_x,origin_y,columns,step,unit,orientation;
    byte dots[TEXT_MAX][ROWS];
};

static u32 backup_plane_bytes(const struct stamp_plan *plan)
{
    return (plan->right-plan->left)*(plan->bottom-plan->top);
}

/* The backup is CPU-only and lives through one synchronous encode. */
static byte *backup_alloc(u32 plane_bytes)
{
    byte *(*alloc)(u32,u32)=(void *)BACKUP_ALLOC;
    byte *data=alloc(2u*plane_bytes,0);
    return data ? data : alloc(2u*plane_bytes,1);
}

static void backup_free(byte *data)
{
    ((void (*)(void *))BACKUP_FREE)(data);
}

void z72_stamp_publish(struct stamp_channel *channel,const struct stamp_style *style,int remote)
{
    union { struct stamp_style style; u32 words[12]; } data={.words={0}};
    data.style=*style;
    u32 generation=__atomic_load_n(&channel->generation,__ATOMIC_RELAXED);
    __atomic_store_n(&channel->generation,generation+1,__ATOMIC_RELEASE);
    const byte *second_line=(const byte *)channel+32;
    if (remote) z72_slave_peer_clean(second_line,32);
    else __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (unsigned i=0;i<12;++i) __atomic_store_n(&channel->payload[i],data.words[i],__ATOMIC_RELAXED);
    if (remote) z72_slave_peer_clean(channel,32);
    __atomic_store_n(&channel->generation,generation+2,__ATOMIC_RELEASE);
    if (remote) z72_slave_peer_clean(second_line,32);
}

int z72_stamp_snapshot(const struct stamp_channel *channel,struct stamp_style *style,int remote)
{
    union { struct stamp_style style; u32 words[12]; } data;
    if (remote) z72_slave_peer_invalidate(channel,sizeof(*channel));
    u32 generation=__atomic_load_n(&channel->generation,__ATOMIC_ACQUIRE);
    if (!generation || (generation&1u)) return 0;
    for (unsigned i=0;i<12;++i) data.words[i]=__atomic_load_n(&channel->payload[i],__ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (remote) z72_slave_peer_invalidate(channel,sizeof(*channel));
    if (generation!=__atomic_load_n(&channel->generation,__ATOMIC_RELAXED) || !data.style.enabled) return 0;
    *style=data.style;
    return 1;
}

static int date_text(const byte *date,const struct stamp_style *style,char text[TEXT_MAX])
{
    static const byte days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    u32 year=date[0]|((u32)date[1]<<8),month=date[2],day=date[3];
    if (year<2000 || year>2099 || !month || month>12 || !day ||
        day>days[month-1]+(u32)(month==2 && !(year&3u)) ||
        date[4]>23 || date[5]>59 || date[6]>59) return 0;
    const u32 values[]={year,year%100,month,day,date[4],date[5],date[6]};
    unsigned n=0;
    for (unsigned i=0;i<STAMP_FORMAT_BYTES && style->format[i];++i) {
        unsigned field=(byte)style->format[i];
        unsigned count=field==STAMP_YEAR ? 4 : field<=STAMP_SECOND ? 2 : 1;
        if (n+count>TEXT_MAX) return 0;
        if (count==1) text[n]=(char)field;
        else {
            u32 value=values[field-1];
            for (unsigned j=count;j;--j) {
                text[n+j-1]=(char)('0'+value%10);
                value/=10;
            }
        }
        n+=count;
    }
    return (int)n;
}

static void glyph(byte rows[ROWS],char ch,u32 font)
{
    static const byte segments[]={0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f};
    static const byte mono[10][7]={
        {14,17,19,21,25,17,14},{4,6,4,4,4,4,14},{14,17,16,8,4,2,31},
        {15,16,16,14,16,16,15},{8,12,10,9,31,8,8},{31,1,1,15,16,16,15},
        {14,1,1,15,17,17,14},{31,16,8,4,2,2,2},{14,17,17,14,17,17,14},
        {14,17,17,30,16,16,14}
    };
    for (unsigned i=0;i<ROWS;++i) rows[i]=0;
    if (ch>='0' && ch<='9') {
        unsigned digit=ch-'0';
        if (font==STAMP_MONO) {
            for (unsigned i=0;i<7;++i) rows[i+2]=mono[digit][i]<<1;
        } else {
            unsigned on=segments[digit];
            if (on&1u) rows[1]=0x3c;
            if (on&0x40u) rows[5]=0x3c;
            if (on&8u) rows[9]=0x3c;
            for (unsigned i=2;i<=4;++i) rows[i]=(on&0x20u ? 0x06 : 0)|(on&2u ? 0x60 : 0);
            for (unsigned i=6;i<=8;++i) rows[i]=(on&0x10u ? 0x06 : 0)|(on&4u ? 0x60 : 0);
        }
    } else if (ch==':' || ch=='.') {
        rows[8]=0x18;
        if (ch==':') rows[4]=0x18;
    } else if (ch=='-') rows[5]=0x3c;
    else if (ch=='\'') rows[1]=rows[2]=0x30;
    else if (ch=='/') for (unsigned i=0;i<8;++i) rows[i+1]=1u<<(6u-i/2u);
}

static __attribute__((target("hwdiv"))) int plan_stamp(struct stamp_plan *p,
    const struct z72_xpan_nv16 *s,const struct stamp_style *style,const byte *date,u32 orientation,int preview)
{
    char text[TEXT_MAX];
    int count=date_text(date,style,text);
    if (!count || orientation>2 || !style->size || style->size>6 || style->margin>15 ||
        style->horizontal>100 || style->vertical>100) return 0;
    u32 w=orientation ? s->height : s->width;
    u32 h=orientation ? s->width : s->height;
    u32 span=w<h ? w : h;
    u32 margin=span*style->margin/100u;
    u32 unit=(span*style->size+500u)/1000u;
    if (preview && !unit) unit=1;
    u32 columns=(u32)count*COLS,dx=columns*unit,dy=ROWS*unit;
    /* Keep the two backups bounded even for a long format on XPAN or portrait. */
    while (unit && (dx+margin*2>w || dy+margin*2>h || (dx+2)*(dy+2)>BACKUP_BYTES)) {
        --unit;
        dx=columns*unit;
        dy=ROWS*unit;
    }
    if (!unit) return 0;
    u32 x=margin+((w-2*margin-dx)*style->horizontal+50u)/100u;
    u32 y=margin+((h-2*margin-dy)*style->vertical+50u)/100u;
    p->origin_x=x;
    p->origin_y=y;
    p->orientation=orientation;
    if (orientation==1) {
        p->left=s->width-y-dy; p->right=s->width-y;
        p->top=x; p->bottom=x+dx;
    } else if (orientation==2) {
        p->left=y; p->right=y+dy;
        p->top=s->height-x-dx; p->bottom=s->height-x;
    } else {
        p->left=x; p->right=x+dx;
        p->top=y; p->bottom=y+dy;
    }
    p->left&=~1u;
    p->right=(p->right+1u)&~1u;
    p->columns=columns;
    p->unit=unit;
    p->step=65536u/unit;
    for (int i=0;i<count;++i) glyph(p->dots[i],text[i],style->font);
    return 1;
}

static inline unsigned dot(const struct stamp_plan *p,u32 x,u32 y)
{
    if (x>=p->columns || y>=ROWS) return 0;
    return (p->dots[x/COLS][y]>>(x%COLS))&1u;
}

static unsigned alpha(const struct stamp_plan *p,u32 x,u32 y)
{
    u32 gx=(x*p->step+128u)>>8,gy=(y*p->step+128u)>>8;
    u32 col=gx>>8,row=gy>>8,fx=gx&255u,fy=gy&255u;
    u32 a=dot(p,col,row)*(256-fx)+dot(p,col+1,row)*fx;
    u32 b=dot(p,col,row+1)*(256-fx)+dot(p,col+1,row+1)*fx;
    return (a*(256-fy)+b*fy)>>8;
}

static unsigned blend(unsigned a,unsigned b,unsigned weight)
{
    return (a*(256u-weight)+b*weight+128u)>>8;
}

static void paint(const struct z72_xpan_nv16 *s,const struct stamp_plan *p,
                  const struct stamp_style *style,byte *y,byte *uv,u32 row)
{
    for (u32 x=p->left;x<p->right;x+=2) {
        unsigned both=0;
        for (u32 i=0;i<2;++i) {
            u32 u=x+i,v=row;
            if (p->orientation==1) { u=row; v=s->width-1u-x-i; }
            if (p->orientation==2) { u=s->height-1u-row; v=x+i; }
            u-=p->origin_x;
            v-=p->origin_y;
            if (u>=p->columns*p->unit || v>=ROWS*p->unit) continue;
            unsigned core=alpha(p,u,v)*style->opacity/255u;
            if (style->glow) {
                u32 distance=p->unit;
                unsigned glow=alpha(p,u+distance,v)+alpha(p,u-distance,v)+
                              alpha(p,u,v+distance)+alpha(p,u,v-distance);
                glow=glow*style->opacity/4096u;
                if (y[x+i]<235) y[x+i]=(byte)blend(y[x+i],235,glow);
                both+=glow;
            }
            y[x+i]=(byte)blend(y[x+i],style->y,core);
            both+=core;
        }
        unsigned weight=both>512u ? 256u : both/2u;
        uv[x]=(byte)blend(uv[x],style->cb,weight);
        uv[x+1]=(byte)blend(uv[x+1],style->cr,weight);
    }
}

static int plane(u32 address,u32 bytes)
{
    if ((address&63u) || address<PLANE_START || address>UINT32_MAX-bytes) return -1;
    int cached=0;
    for (u32 page=address>>20;page<=(address+bytes-1u)>>20;++page) {
        u32 type=WORD(PAGE_TABLE+page*4u)^(page<<20);
        if (type!=0x14422u && type!=0x14426u) return -1;
        cached|=type==0x14426u;
    }
    return cached;
}

struct stamp_surface {
    struct z72_xpan_nv16 shape;
    u32 ybytes,uvbytes;
    int cy,cuv;
};

static int overlaps(u32 a,u32 bytes_a,u32 b,u32 bytes_b)
{
    return a<b+bytes_b && b<a+bytes_a;
}

static int surface(struct stamp_surface *out,const struct z72_xpan_nv16 *s)
{
    if (s->format!=1 || s->offset || s->extra || !s->width || s->width>8256 || (s->width&1u) ||
        !s->height || s->height>5504 || s->pitch_y<s->width || s->pitch_uv<s->width ||
        s->pitch_y>8320 || s->pitch_uv>8320) return 0;
    /* A cropped last row does not own the source pitch tail. */
    u32 ybytes=(s->height-1u)*s->pitch_y+s->width,uvbytes=(s->height-1u)*s->pitch_uv+s->width;
    int cy=plane(s->y,ybytes),cuv=plane(s->uv,uvbytes);
    if (cy<0 || cuv<0 || (cy && (s->pitch_y&31u)) || (cuv && (s->pitch_uv&31u)) ||
        overlaps(s->y,ybytes,s->uv,uvbytes)) return 0;
    out->shape=*s;
    out->ybytes=ybytes;
    out->uvbytes=uvbytes;
    out->cy=cy;
    out->cuv=cuv;
    return 1;
}

static int table_ready(void)
{
    u32 ttbr,ctl;
    __asm__ volatile("mrc p15,0,%0,c2,c0,0\n mrc p15,0,%1,c2,c0,2" : "=&r"(ttbr),"=&r"(ctl));
    return !(ctl&0x80000007u) && (ttbr&0xffffc000u)==PAGE_TABLE;
}

static void cache_row(byte *address,u32 bytes,int clean)
{
    u32 lead=(u32)address&31u;
    if (clean) z72_slave_peer_clean(address-lead,bytes+lead);
    else z72_slave_peer_invalidate(address-lead,bytes+lead);
}

static void copy(byte *to,const byte *from,u32 count)
{
    for (u32 i=0;i<count;++i) to[i]=from[i];
}

static void transfer(const struct stamp_surface *image,const struct stamp_plan *p,
                     const struct stamp_style *style,byte *saved_y,byte *saved_uv,int restore)
{
    const struct z72_xpan_nv16 *s=&image->shape;
    u32 width=p->right-p->left,offset=0;
    for (u32 row=p->top;row<p->bottom;++row,offset+=width) {
        byte *y=(void *)(s->y+row*s->pitch_y),*uv=(void *)(s->uv+row*s->pitch_uv);
        if (image->cy) cache_row(y+p->left,width,0);
        if (image->cuv) cache_row(uv+p->left,width,0);
        if (restore) {
            copy(y+p->left,saved_y+offset,width);
            copy(uv+p->left,saved_uv+offset,width);
        } else {
            copy(saved_y+offset,y+p->left,width);
            copy(saved_uv+offset,uv+p->left,width);
            paint(s,p,style,y,uv,row);
        }
        if (image->cy) cache_row(y+p->left,width,1);
        if (image->cuv) cache_row(uv+p->left,width,1);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

uint32_t z72_stamp_encode(u32 request,void *context)
{
    struct stamp_jpeg *job=context;
    u32 (*encode)(u32)=(void *)job->encoder;
    if (!job->style.enabled || !z72_xpan_jpeg_ram(request,0x30,CONTEXT_START,CONTEXT_END) ||
        !z72_xpan_jpeg_ram(job->owner,0x4f8,CONTEXT_START,CONTEXT_END) ||
        (WORD(request+0xc)&255u) || WORD(request+0x28)) return encode(request);
    u32 source=WORD(request),meta=WORD(job->owner+0x4f4);
    if (!z72_xpan_jpeg_ram(source,sizeof(struct z72_xpan_nv16),CONTEXT_START,CONTEXT_END) ||
        !z72_xpan_jpeg_ram(meta,0x286b,CONTEXT_START,CONTEXT_END) || !table_ready()) return encode(request);
    struct stamp_surface image;
    if (!surface(&image,(const void *)source)) return encode(request);
    struct stamp_plan p;
    const byte *data=(const void *)meta;
    if (!plan_stamp(&p,&image.shape,&job->style,data+0x2864,data[0x2855],0) ||
        __atomic_exchange_n(&occupied,1,__ATOMIC_ACQUIRE)) return encode(request);
    u32 bytes=backup_plane_bytes(&p);
    byte *backup=backup_alloc(bytes);
    if (!backup) {
        __atomic_store_n(&occupied,0,__ATOMIC_RELEASE);
        return encode(request);
    }
    transfer(&image,&p,&job->style,backup,backup+bytes,0);
    u32 result=encode(request);
    transfer(&image,&p,&job->style,backup,backup+bytes,1);
    backup_free(backup);
    __atomic_store_n(&occupied,0,__ATOMIC_RELEASE);
    return result;
}

static int intersects(const struct stamp_surface *a,const struct stamp_surface *b)
{
    return overlaps(a->shape.y,a->ybytes,b->shape.y,b->ybytes) ||
           overlaps(a->shape.y,a->ybytes,b->shape.uv,b->uvbytes) ||
           overlaps(a->shape.uv,a->uvbytes,b->shape.y,b->ybytes) ||
           overlaps(a->shape.uv,a->uvbytes,b->shape.uv,b->uvbytes);
}

struct preview_patch {
    struct stamp_surface image;
    struct stamp_plan plan;
    u32 offset;
};
static struct preview_patch patches[PREVIEWS];

uint32_t z72_stamp_encode_previews(u32 request,u32 (*native)(u32),const struct stamp_style *style)
{
    static const byte descriptor[]={0x14,0x30,0x4c};
    if (!z72_xpan_jpeg_ram(request,0x10,CONTEXT_START,CONTEXT_END)) return native(request);
    u32 owner=WORD(request+0xc);
    if (!z72_xpan_jpeg_ram(owner,0x4f8,CONTEXT_START,CONTEXT_END)) return native(request);
    u32 previews=WORD(owner+0x418),meta=WORD(owner+0x4f4);
    if (!z72_xpan_jpeg_ram(previews,0x68,CONTEXT_START,CONTEXT_END) ||
        !z72_xpan_jpeg_ram(meta,0x286b,CONTEXT_START,CONTEXT_END) ||
        !((int (*)(u32))JPEG_MODE)(meta+0x200) || !table_ready() ||
        __atomic_exchange_n(&preview_busy,1,__ATOMIC_ACQUIRE)) return native(request);

    /* The native action synchronously encodes all ready preview planes. One
     * plane can feed both file types, so apply it once and undo it on return. */
    const byte *data=(const void *)meta;
    u32 count=0,used=0;
    for (unsigned i=0;i<PREVIEWS;++i) {
        const struct z72_xpan_nv16 *s=(const void *)(previews+descriptor[i]);
        struct preview_patch *patch=&patches[count];
        if (WORD(previews+8u+4u*i)!=1 || s->width>1920u || s->height>1280u ||
            !surface(&patch->image,s) || !plan_stamp(&patch->plan,s,style,data+0x2864,data[0x2855],1)) continue;
        u32 previous=0;
        while (previous<count && !intersects(&patch->image,&patches[previous].image)) ++previous;
        u32 bytes=backup_plane_bytes(&patch->plan);
        if (previous<count || bytes>PREVIEW_BACKUP_BYTES-used) continue;
        patch->offset=used;
        used+=bytes;
        ++count;
    }
    byte *backup=used ? backup_alloc(used) : 0;
    if (!backup) {
        __atomic_store_n(&preview_busy,0,__ATOMIC_RELEASE);
        return native(request);
    }
    for (u32 i=0;i<count;++i) {
        const struct preview_patch *patch=&patches[i];
        transfer(&patch->image,&patch->plan,style,backup+patch->offset,
                 backup+used+patch->offset,0);
    }
    u32 result=native(request);
    for (u32 i=0;i<count;++i) {
        const struct preview_patch *patch=&patches[i];
        transfer(&patch->image,&patch->plan,style,backup+patch->offset,
                 backup+used+patch->offset,1);
    }
    backup_free(backup);
    __atomic_store_n(&preview_busy,0,__ATOMIC_RELEASE);
    return result;
}
