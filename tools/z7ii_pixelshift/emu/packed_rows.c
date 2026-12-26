/* SPDX-License-Identifier: MIT */
/* Measure exactly the part common to the two chips. This target is
 * independent of the card, scheduler, lens correction and output format. */
#include "burst_job.h"
#include "pixel_merge.h"
#include "pixels.h"

static _Alignas(64) unsigned char input[8][MERGE_ROW_BYTES];
static _Alignas(64) unsigned short raw[4][MERGE_RAW_WIDTH];
static _Alignas(64) unsigned short reference[6*MERGE_WIDTH],actual[6*MERGE_WIDTH];

static inline __attribute__((always_inline))
void original_row(unsigned short *restrict row,const unsigned short *a,const unsigned short *b,
                  const unsigned short *c,const unsigned short *d,unsigned step,int add)
{
    for (unsigned x=0;x<MERGE_WIDTH;x+=2) {
        unsigned short *out=row+x*step;
        if (add) {
            out[0]+=a[x]; out[1]+=b[x]+d[x]; out[2]+=c[x];
            out[step]+=b[x+1]; out[step+1]+=a[x+1]+c[x+1]; out[step+2]+=d[x+1];
        } else {
            out[0]=a[x]; out[1]=b[x]+d[x]; out[2]=c[x];
            out[step]=b[x+1]; out[step+1]=a[x+1]+c[x+1]; out[step+2]=d[x+1];
        }
    }
}

/* As in 906b77e, first decode four full rows and specialize both
 * accumulation modes outside the inner loop. */
static __attribute__((noinline)) void staged(unsigned short *row,unsigned scale,int odd,int add)
{
    for (unsigned f=0;f<4;++f) nx_unpack_packed_rows(raw[f],input[4*add+f],1);
    const unsigned short *a=raw[odd ? 3 : 0]+MERGE_LEFT;
    const unsigned short *b=raw[odd ? 2 : 1]+MERGE_LEFT-1;
    const unsigned short *c=raw[odd ? 1 : 2]+MERGE_LEFT-1;
    const unsigned short *d=raw[odd ? 0 : 3]+MERGE_LEFT;
    if (add) original_row(row,a,b,c,d,3*scale,1);
    else original_row(row,a,b,c,d,3*scale,0);
}

static __attribute__((noinline)) void fused(unsigned short *row,unsigned scale,int odd,int add)
{
    unsigned j=4*add;
    merge_quad_row(row,input[j],input[j+1],input[j+2],input[j+3],scale,odd,add);
}

static void number(const emu_plat *p,const char *name,unsigned value)
{
    char s[11];
    unsigned i=10;
    s[i]=0;
    do { s[--i]=(char)('0'+value%10); value/=10; } while (value);
    p->puts(name);
    p->puts(s+i);
}

int emu_run_all(const emu_plat *p,uint8_t *mem,size_t len)
{
    (void)mem;
    (void)len;
    if (!p->ticks || !p->ticks_per_s) return 1;
    unsigned seed=154971;
    for (unsigned i=0;i<sizeof(input);++i) {
        seed=seed*1664525u+1013904223u;
        ((unsigned char *)input)[i]=(unsigned char)(seed>>24);
    }
    for (unsigned scale=1;scale<=2;++scale)
        for (int odd=0;odd<=1;++odd)
            for (int add=0;add<=1;++add) {
                unsigned start=3*(scale-1);
                uint64_t t0=p->ticks();
                staged(reference+start,scale,odd,add);
                uint64_t t1=p->ticks();
                fused(actual+start,scale,odd,add);
                uint64_t t2=p->ticks();
                for (unsigned x=0;x<6*MERGE_WIDTH;++x)
                    if (actual[x]!=reference[x]) { number(p,"DIFF index=",x); return 1; }
                number(p,"ROW scale=",scale);
                number(p," odd=",odd);
                number(p," add=",add);
                number(p," freq=",p->ticks_per_s);
                number(p," staged_ticks=",(unsigned)(t1-t0));
                number(p," fused_ticks=",(unsigned)(t2-t1));
                p->puts("\n");
            }
    p->puts("RESULT ok\n");
    return 0;
}
