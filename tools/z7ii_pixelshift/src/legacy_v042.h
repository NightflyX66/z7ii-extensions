/* SPDX-License-Identifier: MIT */
/* The alignment and accumulation of the in-camera merge as of v0.42.0, unchanged: alignment.h
 * and the merge part of pixels.h from extensions/plugins/pixel_merge. The camera no longer
 * applies the shift measured here (docs/advanced-pixel-shift/PRIOR_ART.md, F23); the `legacy`
 * mode keeps it as the baseline of RESULTS.md. */
enum {
    MERGE_RAW_WIDTH=NX_RAW_WIDTH, MERGE_RAW_HEIGHT=NX_RAW_HEIGHT,
    MERGE_WIDTH=NX_IMAGE_WIDTH, MERGE_HEIGHT=NX_IMAGE_HEIGHT, MERGE_LEFT=NX_IMAGE_LEFT, MERGE_TOP=NX_IMAGE_TOP,
    MERGE_ROW_BYTES=NX_ROW_BYTES, MERGE_ROWS=8, MERGE_HALO=2,
    MERGE_INPUT_BYTES=(MERGE_ROW_BYTES*(MERGE_ROWS+MERGE_HALO)+63)&~63
};
enum {
    MERGE_SHIFT_ONE=16, MERGE_SHIFT_LIMIT=8,
    MERGE_PROBE_BANDS=64, MERGE_PROBE_TILES=8, MERGE_PROBE_POINTS=32,
    MERGE_PROBE_SAMPLES=MERGE_PROBE_POINTS*MERGE_PROBE_BANDS*2
};

struct merge_offset { int x,y; };
struct merge_alignment {
    int x,y;                      /* Integer source coordinates relative to the output band. */
    int fx,fy;                    /* Remaining source offset in sixteenths of a RAW pixel. */
    unsigned subx,suby;           /* Output phase on the doubled grid. */
};

static struct merge_alignment merge_nominal(unsigned frame,unsigned scale)
{
    static const unsigned char x[]={0,1,1,0}, y[]={0,0,1,1};
    unsigned phase=scale==2 ? (frame>>2)&3u : 0;
    /* In the RAW, the image moves left for a positive X command and down
     * for a positive Y command. A half-Y step uses the next source row
     * to land on the positive half-row of the output grid. */
    return (struct merge_alignment){-(int)x[frame&3u],(int)(y[frame&3u]+y[phase]),
                                    0,0,x[phase],y[phase]};
}

static struct merge_offset merge_nominal_offset(const struct merge_alignment *plan)
{
    return (struct merge_offset){plan->x*MERGE_SHIFT_ONE-(int)plan->subx*8,
                                 plan->y*MERGE_SHIFT_ONE-(int)plan->suby*8};
}

static unsigned merge_abs(int value)
{
    return (unsigned)(value<0 ? -value : value);
}

static int merge_near(struct merge_offset a,struct merge_offset b,unsigned limit)
{
    return merge_abs(a.x-b.x)<=limit && merge_abs(a.y-b.y)<=limit;
}

/* The probe compares the same green phase in every RAW. Gradients and
 * differences are in linear sensor values, before white balance. */
struct merge_probe_point { short value,gx,gy; };

static struct merge_probe_point merge_probe_point(const unsigned short *p)
{
    return (struct merge_probe_point){(short)*p,(short)((int)p[2]-p[-2]),
                                     (short)((int)p[2*MERGE_RAW_WIDTH]-p[-2*MERGE_RAW_WIDTH])};
}

struct merge_probe_fit {
    long long xx,xy,yy,xd,yd;
    int x,y,d;
};

static void merge_probe_band(const unsigned short *raw,struct merge_probe_point *reference,
                             struct merge_probe_fit *fit)
{
    for (unsigned row=2;row<=4;row+=2) {
        const unsigned short *p=raw+row*MERGE_RAW_WIDTH+MERGE_LEFT+17;
        for (unsigned tile=0;tile<MERGE_PROBE_TILES;++tile) {
            for (unsigned n=0;n<MERGE_PROBE_POINTS;++n,p+=32,++reference) {
                struct merge_probe_point point=merge_probe_point(p);
                if (!fit) {
                    *reference=point;
                    continue;
                }
                int gx=(point.gx+reference->gx)>>3;
                int gy=(point.gy+reference->gy)>>3;
                int d=reference->value-point.value;
                fit[tile].xx+=gx*gx;
                fit[tile].xy+=gx*gy;
                fit[tile].yy+=gy*gy;
                fit[tile].xd+=gx*d;
                fit[tile].yd+=gy*d;
                fit[tile].x+=gx;
                fit[tile].y+=gy;
                fit[tile].d+=d;
            }
        }
    }
}

static int merge_fit_shift(long long numerator,long long denominator,unsigned units_per_pixel)
{
    /* Round to the requested pixel units without a runtime divider. */
    unsigned value=0;
    long long target=(numerator<0 ? -numerator : numerator)*units_per_pixel+denominator/2;
    for (unsigned bit=2*units_per_pixel;bit;bit>>=1)
        if (denominator*(value|bit)<=target) value|=bit;
    return numerator<0 ? -(int)value : (int)value;
}

static int merge_fit_tile_scaled(const struct merge_probe_fit *fit,struct merge_offset *offset,
                                 unsigned units_per_pixel)
{
    /* Center the terms so small exposure differences do not look like motion. */
    long long xx=fit->xx-(long long)fit->x*fit->x/MERGE_PROBE_SAMPLES;
    long long xy=fit->xy-(long long)fit->x*fit->y/MERGE_PROBE_SAMPLES;
    long long yy=fit->yy-(long long)fit->y*fit->y/MERGE_PROBE_SAMPLES;
    long long xd=fit->xd-(long long)fit->x*fit->d/MERGE_PROBE_SAMPLES;
    long long yd=fit->yd-(long long)fit->y*fit->d/MERGE_PROBE_SAMPLES;
    if (xx<MERGE_PROBE_SAMPLES*16 || yy<MERGE_PROBE_SAMPLES*16) return 0;
    /* Bound the products in the two-variable solve. */
    while ((xx|yy|(xd<0 ? -xd : xd)|(yd<0 ? -yd : yd))>=1LL<<23) {
        xx>>=1; xy>>=1; yy>>=1; xd>>=1; yd>>=1;
    }
    long long det=xx*yy-xy*xy;
    if (!xx || !yy || det<=xx*yy/4) return 0;
    *offset=(struct merge_offset){merge_fit_shift(yy*xd-xy*yd,det,units_per_pixel),
                                  merge_fit_shift(xx*yd-xy*xd,det,units_per_pixel)};
    return 1;
}

static int merge_select_fit(const struct merge_probe_fit fit[MERGE_PROBE_TILES],
                            struct merge_offset nominal,struct merge_offset initial,
                            struct merge_offset *result)
{
    struct merge_offset offsets[MERGE_PROBE_TILES];
    unsigned count=0,best=1,best_distance=2*MERGE_SHIFT_LIMIT+1;
    for (unsigned i=0;i<MERGE_PROBE_TILES;++i) {
        struct merge_offset candidate;
        if (merge_fit_tile_scaled(fit+i,&candidate,MERGE_SHIFT_ONE) &&
            merge_near(candidate,nominal,MERGE_SHIFT_LIMIT) &&
            merge_near(candidate,initial,MERGE_SHIFT_LIMIT))
            offsets[count++]=candidate;
    }
    /* Pick the estimate with the most agreeing tiles. If support ties,
     * prefer the one closer to the NEF position. */
    for (unsigned i=0;i<count;++i) {
        unsigned support=0;
        for (unsigned j=0;j<count;++j) support+=merge_near(offsets[i],offsets[j],3);
        unsigned distance=merge_abs(offsets[i].x-initial.x)+merge_abs(offsets[i].y-initial.y);
        if (support>=2 && (support>best || (support==best && distance<best_distance))) {
            *result=offsets[i];
            best=support;
            best_distance=distance;
        }
    }
    return best>=2;
}

_Static_assert(MERGE_LEFT>=1+MERGE_HALO && MERGE_LEFT+MERGE_WIDTH+MERGE_HALO<=MERGE_RAW_WIDTH &&
               MERGE_TOP>=MERGE_HALO && MERGE_TOP+MERGE_HEIGHT+2+MERGE_HALO<=MERGE_RAW_HEIGHT &&
               MERGE_HEIGHT%MERGE_ROWS==0,"Shifted merge bands stay inside the RAW strip");

static inline unsigned merge_interpolate(const unsigned short *p,int xstep,int ystep,
                                         unsigned a,unsigned b,unsigned c,unsigned d)
{
    return (a*p[0]+b*p[xstep]+c*p[ystep]+d*p[ystep+xstep]+512)>>10;
}

static void merge_accumulate(unsigned short *band,const unsigned short *pixels,
                             const struct merge_alignment *plan,unsigned scale)
{
    static const unsigned char channels[2][2]={{0,1},{1,2}};
    unsigned xphase=(unsigned)plan->x&1u, yphase=(unsigned)plan->y&1u;
    unsigned wx=merge_abs(plan->fx),wy=merge_abs(plan->fy);
    /* Neighbors are two RAW pixels apart, on the same Bayer color. */
    int xstep=wx ? (plan->fx<0 ? -MERGE_HALO : MERGE_HALO) : 0;
    int ystep=wy ? (plan->fy<0 ? -MERGE_HALO : MERGE_HALO)*MERGE_RAW_WIDTH : 0;
    unsigned a=(32-wx)*(32-wy),b=wx*(32-wy),c=(32-wx)*wy,d=wx*wy;
    unsigned step=3*scale,stride=MERGE_WIDTH*step;

    for (unsigned y=0;y<MERGE_ROWS;++y) {
        const unsigned short *row=pixels+y*MERGE_RAW_WIDTH+MERGE_LEFT+plan->x;
        unsigned short *pixel=band+(y*scale+plan->suby)*stride+3*plan->subx;
        const unsigned char *cfa=channels[(y+yphase)&1u];
        unsigned first=cfa[xphase],second=step+cfa[xphase^1u];
        if (!wx && !wy) {
            for (unsigned x=0;x<MERGE_WIDTH;x+=2,pixel+=2*step) {
                pixel[first]+=row[x];
                pixel[second]+=row[x+1];
            }
        } else {
            for (unsigned x=0;x<MERGE_WIDTH;x+=2,pixel+=2*step) {
                pixel[first]+=(unsigned short)merge_interpolate(row+x,xstep,ystep,a,b,c,d);
                pixel[second]+=(unsigned short)merge_interpolate(row+x+1,xstep,ystep,a,b,c,d);
            }
        }
    }
}
