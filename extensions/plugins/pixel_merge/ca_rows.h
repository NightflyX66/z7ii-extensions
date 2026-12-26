/* SPDX-License-Identifier: MIT */
enum {
    MERGE_CA_RADIUS_BITS=12, MERGE_CA_RADIUS_SIZE=1<<MERGE_CA_RADIUS_BITS,
    MERGE_CA_COEFFICIENT_ONE=1<<20, MERGE_CA_MAX_MARGIN=16
};

struct merge_ca_factors { short red,blue; };
struct merge_ca {
    unsigned width,height,stride,margin,capacity,scale;
    unsigned head,input_rows,output_rows,dense;
    int center_x,center_y;       /* Output coordinates in sixteenths of a pixel. */
    struct merge_ca_factors *factors;
    unsigned short *radius_x,*rows;
};

static inline int merge_ca_same(struct merge_ca_factors a,struct merge_ca_factors b)
{
    return a.red==b.red && a.blue==b.blue;
}

/* Call once the factor table is filled, on the processor that uses it. At native
 * resolution, steep profiles may have almost no repeated factors. */
static unsigned short merge_ca_run[MERGE_CA_RADIUS_SIZE];   /* number of factor changes up to a radius */

static void merge_ca_prepare(struct merge_ca *state)
{
    unsigned changes=0;
    merge_ca_run[0]=0;
    for (unsigned i=1;i<MERGE_CA_RADIUS_SIZE;++i) {
        changes+=!merge_ca_same(state->factors[i],state->factors[i-1]);
        merge_ca_run[i]=(unsigned short)changes;
    }
    state->dense=state->scale==1 && changes>3*MERGE_CA_RADIUS_SIZE/4;
}

static unsigned merge_ca_radius(int delta,unsigned scale)
{
    /* Q30 reciprocal of half the 8288 x 5520 RAW diagonal. */
    enum { INV_RADIUS=215655 };
    unsigned shift=18+(scale==2u);
    unsigned normalized=(unsigned)(((unsigned long long)merge_abs(delta)*INV_RADIUS+
                                    (1u<<(shift-1)))>>shift);
    return (normalized*normalized+(1u<<19))>>20;
}

static const unsigned short *merge_ca_source(const struct merge_ca *state,unsigned y)
{
    unsigned slot=state->head+state->capacity-(state->input_rows-y);
    if (slot>=state->capacity) slot-=state->capacity;
    return state->rows+slot*state->stride;
}

/* Convert the signed Q20 radial scale and Q4 distance into a Q8 coordinate. */
static inline __attribute__((always_inline))
unsigned merge_ca_coordinate(int pos,int delta,int factor,unsigned maximum)
{
    int source=pos+((factor*delta+32768)>>16);
    if (source<=0) return 0;
    return (unsigned)source>maximum ? maximum : (unsigned)source;
}

/* Interpolate a column without rounding, then interpolate horizontally.
 * Unsigned differences wrap modulo 2^32. The final Q16 value fits even
 * for 65535 at both ends, so this equals the two weighted sums exactly. */
static inline unsigned merge_ca_column(unsigned top,unsigned bottom,unsigned wy)
{
    return (top<<8)+wy*(bottom-top);
}

static inline unsigned short merge_ca_blend(unsigned left,unsigned right,unsigned wx)
{
    return (unsigned short)(((left<<8)+wx*(right-left)+32768u)>>16);
}

#if defined(__thumb2__) && defined(__ARM_FEATURE_DSP)
/* The loop of merge_ca_channel for an even, non-zero number of pixels. It needs twelve registers,
 * and the compiler spills some of them inside the loop. The samples have at most 15 bits. */
static inline unsigned merge_ca_pairs(const unsigned short **top,const unsigned short **bottom,
                                      unsigned short **out,unsigned n,unsigned weights,
                                      unsigned *offset,int step,unsigned left)
{
    const unsigned short *a=*top,*b=*bottom;
    unsigned short *o=*out;
    unsigned at=*offset,right,t,u;
#define MERGE_CA_PIXEL(left,right,load,store) \
        "ldrh %[t],[%[a],#" load "]\n\t" \
        "ldrh %[u],[%[b],#" load "]\n\t" \
        "smlabb %[" right "],%[t],%[w],%[half]\n\t" \
        "ubfx %[t],%[at],#16,#8\n\t" \
        "smlabt %[" right "],%[u],%[w],%[" right "]\n\t" \
        "add %[at],%[at],%[step]\n\t" \
        "sub %[u],%[" right "],%[" left "]\n\t" \
        "lsl %[" left "],%[" left "],#8\n\t" \
        "mla %[u],%[u],%[t],%[" left "]\n\t" \
        "lsr %[u],%[u],#16\n\t" \
        "strh %[u],[%[o],#" store "]\n\t"
    __asm__ volatile("1:\n\t"
        MERGE_CA_PIXEL("left","right","6","0")
        MERGE_CA_PIXEL("right","left","12","6")
        "add %[a],%[a],#12\n\t"
        "add %[b],%[b],#12\n\t"
        "add %[o],%[o],#12\n\t"
        "subs %[n],%[n],#2\n\t"
        "bne 1b"
        : [a]"+r"(a),[b]"+r"(b),[o]"+r"(o),[n]"+r"(n),[at]"+r"(at),[left]"+r"(left),
          [right]"=&r"(right),[t]"=&r"(t),[u]"=&r"(u)
        : [w]"r"(weights),[step]"r"(step),[half]"r"(128) : "cc","memory");
#undef MERGE_CA_PIXEL
    *top=a;
    *bottom=b;
    *out=o;
    *offset=at;
    return left;
}
#endif

/* A run of equal lens factors shares its two source rows and vertical weight.
 * The horizontal offset is linear in x. When the endpoints have the same
 * whole-pixel shift and both neighbours fit, the inner loop needs only its
 * fractional part. Clamp as usual at the edges or a change of shift. */
static void merge_ca_channel(const struct merge_ca *state,const unsigned short *const *rows,
                             unsigned first,unsigned y,unsigned start,unsigned end,
                             unsigned short *output,int factor,unsigned channel)
{
    int dy=(int)(16*y)-state->center_y;
    unsigned sy=merge_ca_coordinate((int)(y*256),dy,factor,(state->height-1)*256);
    const unsigned short *a=rows[(sy>>8)-first],*b=rows[((sy+255)>>8)-first];
    unsigned wy=sy&255u;
    int offset=factor*((int)(16*start)-state->center_x)+32768;
    int last=factor*((int)(16*(end-1))-state->center_x)+32768;
    int shift=offset>>24;
    if (!factor) {
        for (unsigned x=start;x<end;++x) output[3*x+channel]=a[3*x+channel];
    } else if (shift==(last>>24) && (int)start+shift>=0 && (int)end+shift<(int)state->width) {
        unsigned in=3*(unsigned)((int)start+shift)+channel;
        /* As merge_ca_column and merge_ca_blend, with the rounding term carried in the columns.
         * Two pixels at a time, so that no value has to be moved to the next one. */
        const unsigned wa=256u-wy;
        const int step=16*factor;
        unsigned n=end-start;
        const unsigned short *top=a+in,*bottom=b+in;
        unsigned short *out=output+3*start+channel;
        unsigned left=top[0]*wa+bottom[0]*wy+128u;
#if defined(__thumb2__) && defined(__ARM_FEATURE_DSP)
        if (n>=2) {
            unsigned at=(unsigned)offset;
            left=merge_ca_pairs(&top,&bottom,&out,n&~1u,wa|(wy<<16),&at,step,left);
            offset=(int)at;
            n&=1u;
        }
#endif
        for (;n>=2;n-=2,top+=6,bottom+=6,out+=6) {
            unsigned right=top[3]*wa+(bottom[3]*wy+128u);
            out[0]=(unsigned short)((left*256u+(((unsigned)offset>>16)&255u)*(right-left))>>16);
            offset+=step;
            left=top[6]*wa+(bottom[6]*wy+128u);
            out[3]=(unsigned short)((right*256u+(((unsigned)offset>>16)&255u)*(left-right))>>16);
            offset+=step;
        }
        if (n) {
            unsigned right=top[3]*wa+(bottom[3]*wy+128u);
            out[0]=(unsigned short)((left*256u+(((unsigned)offset>>16)&255u)*(right-left))>>16);
        }
    } else {
        for (unsigned x=start;x<end;++x) {
            int dx=(int)(16*x)-state->center_x;
            unsigned sx=merge_ca_coordinate((int)(x*256),dx,factor,(state->width-1)*256);
            unsigned l=3*(sx>>8)+channel,r=3*((sx+255)>>8)+channel;
            output[3*x+channel]=merge_ca_blend(merge_ca_column(a[l],b[l],wy),
                                               merge_ca_column(a[r],b[r],wy),sx&255u);
        }
    }
}

static inline unsigned merge_ca_run_at(const struct merge_ca *state,unsigned radius_y,unsigned x)
{
    unsigned r=state->radius_x[x]+radius_y;
    return merge_ca_run[r<MERGE_CA_RADIUS_SIZE ? r : MERGE_CA_RADIUS_SIZE-1];
}

/* End of the pixels after x with the same factors. Up to `limit` the radius only grows or only
 * shrinks, so equal ends mean that everything between them is equal too. */
static inline unsigned merge_ca_run_end(const struct merge_ca *state,unsigned radius_y,unsigned x,unsigned limit)
{
    unsigned run=merge_ca_run_at(state,radius_y,x);
    while (x+16<limit && merge_ca_run_at(state,radius_y,x+16)==run) x+=16;
    do ++x; while (x<limit && merge_ca_run_at(state,radius_y,x)==run);
    return x;
}

static inline struct merge_ca_factors merge_ca_pair(const struct merge_ca *state,unsigned radius_y,unsigned x)
{
    unsigned r=state->radius_x[x]+radius_y;
    return state->factors[r<MERGE_CA_RADIUS_SIZE ? r : MERGE_CA_RADIUS_SIZE-1];
}

/* A steep profile can change factors at every pixel. Interpolate single
 * pixels directly without setting up a run for each colour. */
static inline __attribute__((always_inline))
unsigned short merge_ca_single(const struct merge_ca *state,const unsigned short *const *rows,
                                unsigned first,unsigned x,unsigned y,int factor,unsigned channel)
{
    int dx=(int)(16*x)-state->center_x,dy=(int)(16*y)-state->center_y;
    unsigned sx=merge_ca_coordinate((int)(x*256),dx,factor,(state->width-1)*256);
    unsigned sy=merge_ca_coordinate((int)(y*256),dy,factor,(state->height-1)*256);
    unsigned l=3*(sx>>8)+channel,r=3*((sx+255)>>8)+channel;
    const unsigned short *a=rows[(sy>>8)-first],*b=rows[((sy+255)>>8)-first];
    return merge_ca_blend(merge_ca_column(a[l],b[l],sy&255u),
                          merge_ca_column(a[r],b[r],sy&255u),sx&255u);
}

/* Only reads the state, so that two cores can correct different rows. */
static void merge_ca_row(const struct merge_ca *state,unsigned y,unsigned short *output)
{
    unsigned margin=state->margin;
    unsigned first=y>margin ? y-margin : 0;
    unsigned last=y+margin;
    if (last>=state->height) last=state->height-1;
    const unsigned short *rows[2*MERGE_CA_MAX_MARGIN*2+1];
    for (unsigned i=first;i<=last;++i) rows[i-first]=merge_ca_source(state,i);
    const unsigned short *green=rows[y-first]+1;
    unsigned radius_y=merge_ca_radius((int)(16*y)-state->center_y,state->scale);
    if (state->dense) {
        for (unsigned x=0;x<state->width;++x) {
            struct merge_ca_factors pair=merge_ca_pair(state,radius_y,x);
            output[3*x]=merge_ca_single(state,rows,first,x,y,pair.red,0);
            output[3*x+1]=green[3*x];
            output[3*x+2]=merge_ca_single(state,rows,first,x,y,pair.blue,2);
        }
        return;
    }
    /* The radius shrinks up to the optical centre and grows after it. */
    unsigned middle=state->center_x>0 ? ((unsigned)state->center_x+15u)>>4 : 0;
    if (middle>state->width) middle=state->width;
    for (unsigned x=0;x<state->width;) {
        unsigned start=x;
        struct merge_ca_factors pair=merge_ca_pair(state,radius_y,x);
        x=merge_ca_run_end(state,radius_y,x,x<middle ? middle : state->width);
        unsigned i=start;
        for (;i+4<=x;i+=4) {
            const unsigned short *from=green+3*i;
            unsigned short *to=output+3*i+1;
            unsigned g0=from[0],g1=from[3],g2=from[6],g3=from[9];
            to[0]=(unsigned short)g0; to[3]=(unsigned short)g1;
            to[6]=(unsigned short)g2; to[9]=(unsigned short)g3;
        }
        for (;i<x;++i) output[3*i+1]=green[3*i];
        merge_ca_channel(state,rows,first,y,start,x,output,pair.red,0);
        merge_ca_channel(state,rows,first,y,start,x,output,pair.blue,2);
    }
}

#ifndef Z72_SUBJECT_AF_SLAVE
/* Reuse the accumulated band for corrected output. Each output row replaces
 * a row already saved in the ring. Empty input drains one output band. */
static unsigned merge_ca_band(struct merge_ca *state,unsigned short *band,unsigned input)
{
    unsigned output=0,stride=state->stride;
    if (!input) {
        unsigned capacity=MERGE_ROWS*state->scale;
        while (output<capacity && state->output_rows<state->height) {
            merge_ca_row(state,state->output_rows++,band+output*stride);
            ++output;
        }
        return output;
    }
    for (unsigned i=0;i<input;++i) {
        __aeabi_memcpy4(state->rows+state->head*stride,band+i*stride,stride*2);
        if (++state->head==state->capacity) state->head=0;
        if (++state->input_rows>state->output_rows+state->margin) {
            merge_ca_row(state,state->output_rows++,band+output*stride);
            ++output;
        }
    }
    return output;
}
#endif
