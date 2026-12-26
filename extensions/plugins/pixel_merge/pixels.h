/* SPDX-License-Identifier: MIT */
#include "alignment.h"
#include "nef_unpack.h"

enum {
    MERGE_RAW_WIDTH=NX_RAW_WIDTH, MERGE_RAW_HEIGHT=NX_RAW_HEIGHT,
    MERGE_WIDTH=NX_IMAGE_WIDTH, MERGE_HEIGHT=NX_IMAGE_HEIGHT, MERGE_LEFT=NX_IMAGE_LEFT, MERGE_TOP=NX_IMAGE_TOP,
    MERGE_ROW_BYTES=NX_ROW_BYTES, MERGE_HALO=2,
    MERGE_INPUT_BYTES=(MERGE_ROW_BYTES*(MERGE_ROWS+MERGE_HALO)+63)&~63
};
_Static_assert(MERGE_LEFT>=1+MERGE_HALO && MERGE_LEFT+MERGE_WIDTH+MERGE_HALO<=MERGE_RAW_WIDTH &&
               MERGE_TOP>=MERGE_HALO && MERGE_TOP+MERGE_HEIGHT+2+MERGE_HALO<=MERGE_RAW_HEIGHT &&
               MERGE_HEIGHT%MERGE_ROWS==0,"Shifted merge bands stay inside the RAW strip");

/* A 16-pixel group occupies seven aligned words. The B and C frames
 * start one sample earlier, so the caller also provides the preceding
 * word. Its top 14 bits are sample 0, the first active column is sample 1.
 * Constant positions let the compiler fold every word offset and shift. */
static inline __attribute__((always_inline))
unsigned merge_sample14(const unsigned char *src,unsigned pos)
{
    unsigned bit=18u+14u*pos,shift=bit&31u;
    const unsigned char *p=src+4u*(bit>>5);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    unsigned sample=nx_packed_word(p)>>shift;
    if (shift>18u) sample|=nx_packed_word(p+4)<<(32u-shift);
#else
    p+=shift>>3;
    unsigned sample=(p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16)>>(shift&7u);
#endif
    return sample&0x3fffu;
}

/* The four grid positions supply two RGB pixels. Retain both greens
 * until final conversion. Even four full-scale greens fit in 16 bits. */
static inline __attribute__((always_inline))
void merge_quad_pair(unsigned short *restrict out,const unsigned char *a,const unsigned char *b,
                     const unsigned char *c,const unsigned char *d,unsigned x,unsigned step,int add)
{
    out+=x*step;
    unsigned r0=merge_sample14(a,x+1),g0=merge_sample14(b,x)+merge_sample14(d,x+1),b0=merge_sample14(c,x);
    unsigned r1=merge_sample14(b,x+1),g1=merge_sample14(a,x+2)+merge_sample14(c,x+1),b1=merge_sample14(d,x+2);
    if (add) {
        out[0]+=r0; out[1]+=g0; out[2]+=b0;
        out[step]+=r1; out[step+1]+=g1; out[step+2]+=b1;
    } else {
        out[0]=r0; out[1]=g0; out[2]=b0;
        out[step]=r1; out[step+1]=g1; out[step+2]=b1;
    }
}

static inline __attribute__((always_inline))
void merge_quad_line(unsigned short *restrict row,const unsigned char *a,const unsigned char *b,
                     const unsigned char *c,const unsigned char *d,unsigned step,int add)
{
    _Static_assert(MERGE_LEFT>=16 && MERGE_LEFT%16==0 && MERGE_WIDTH%16==0 && MERGE_ROW_BYTES%4==0,
                   "Packed group boundaries and preceding word");
    enum { START=MERGE_LEFT*14/8-4 };
    a+=START; b+=START; c+=START; d+=START;
    for (unsigned i=0;i<MERGE_WIDTH;i+=16) {
        unsigned short *out=row+i*step;
#define MERGE_PAIR(x) merge_quad_pair(out,a,b,c,d,x,step,add)
        MERGE_PAIR(0); MERGE_PAIR(2); MERGE_PAIR(4); MERGE_PAIR(6);
        MERGE_PAIR(8); MERGE_PAIR(10); MERGE_PAIR(12); MERGE_PAIR(14);
#undef MERGE_PAIR
        a+=28; b+=28; c+=28; d+=28;
    }
}

/* Both processors receive aligned packed rows. Reverse the order for
 * odd Bayer rows. Specialise the inner loop for the scale and cycle. */
static void merge_quad_row(unsigned short *out,const unsigned char *a,const unsigned char *b,
                           const unsigned char *c,const unsigned char *d,unsigned scale,int odd,int add)
{
    if (odd) {
        const unsigned char *t=a; a=d; d=t;
        t=b; b=c; c=t;
    }
    if (add) {
        if (scale==2) merge_quad_line(out,a,b,c,d,6,1);
        else merge_quad_line(out,a,b,c,d,3,1);
    } else {
        if (scale==2) merge_quad_line(out,a,b,c,d,6,0);
        else merge_quad_line(out,a,b,c,d,3,0);
    }
}

static inline __attribute__((always_inline))
unsigned short merge_srgb_sample(const unsigned short *lut,unsigned value)
{
    unsigned lo=lut[value>>8],hi=lut[(value>>8)+1];
    return (unsigned short)(lo+((hi-lo)*(value&255u)+128u)/256u);
}

/* IEC sRGB transfer function at the endpoints of 256 equal intervals. */
static const unsigned short merge_srgb[257]={
    0,3255,5552,7237,8618,9809,10867,11827,12710,13531,14300,15025,
    15713,16368,16995,17595,18173,18730,19269,19790,20295,20786,21263,21728,
    22181,22624,23056,23478,23892,24297,24694,25083,25465,25840,26209,26571,
    26927,27278,27623,27963,28298,28627,28953,29273,29590,29902,30210,30515,
    30815,31112,31406,31696,31983,32266,32547,32824,33099,33370,33639,33906,
    34169,34430,34689,34945,35199,35450,35699,35947,36191,36434,36675,36914,
    37151,37385,37619,37850,38079,38307,38533,38757,38980,39201,39420,39638,
    39854,40069,40282,40494,40705,40914,41122,41328,41533,41737,41939,42141,
    42341,42539,42737,42934,43129,43323,43516,43708,43899,44089,44277,44465,
    44652,44837,45022,45206,45388,45570,45751,45931,46110,46288,46465,46642,
    46817,46992,47166,47339,47511,47682,47853,48023,48192,48360,48527,48694,
    48860,49025,49190,49354,49517,49679,49841,50002,50162,50322,50481,50639,
    50797,50954,51111,51266,51422,51576,51730,51884,52036,52189,52340,52491,
    52642,52792,52941,53090,53238,53386,53533,53680,53826,53972,54117,54262,
    54406,54549,54693,54835,54977,55119,55260,55401,55541,55681,55820,55959,
    56098,56236,56373,56510,56647,56783,56919,57054,57189,57324,57458,57592,
    57725,57858,57990,58122,58254,58385,58516,58647,58777,58907,59036,59165,
    59294,59422,59550,59678,59805,59932,60058,60184,60310,60435,60561,60685,
    60810,60934,61058,61181,61304,61427,61549,61671,61793,61915,62036,62157,
    62277,62398,62518,62637,62757,62876,62994,63113,63231,63349,63466,63584,
    63701,63817,63934,64050,64166,64281,64397,64512,64626,64741,64855,64969,
    65083,65196,65309,65422,65535,
};

static unsigned merge_srgb_steps[256];

/* Call before the first merge_render of a job, while no other core renders. */
static void merge_render_prepare(void)
{
    for (unsigned i=0;i<256;++i)
        merge_srgb_steps[i]=merge_srgb[i]|((unsigned)(merge_srgb[i+1]-merge_srgb[i])<<16);
}

#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
/* Each entry holds the value in its low half and the step to the next value in its high half. */
static inline __attribute__((always_inline))
unsigned short merge_srgb_step(unsigned value)
{
    unsigned entry=merge_srgb_steps[value>>8],fraction=value&255u;
    int part;
    __asm__("smlatb %0, %1, %2, %3" : "=r"(part) : "r"(entry),"r"(fraction),"r"(128) : "cc");
    return (unsigned short)(entry+((unsigned)part>>8));
}

static inline __attribute__((always_inline))
unsigned merge_matrix_channel(unsigned rg,int b,int cr,int cg,int cb)
{
    unsigned coefficients=(unsigned short)cr|((unsigned)(unsigned short)cg<<16);
    /* Undo the signed halfword bias applied when packing R and G. */
    int blue=b*cb+32768*(cr+cg);
    int sum;
    unsigned value;
    __asm__("smlad %0, %1, %2, %3" : "=r"(sum) : "r"(rg),"r"(coefficients),"r"(blue) : "cc");
    __asm__("usat %0, #16, %1, asr #10" : "=r"(value) : "r"(sum) : "cc");
    return value;
}
#endif

/* Linear sRGB from white-balanced camera RGB, Q12. Derived by inverting
 * the row-normalized Z7 II XYZ-to-camera matrix with sRGB primaries.
 * https://github.com/LibRaw/LibRaw/blob/master/src/tables/colordata.cpp#L999 */
static void merge_render(unsigned short *band,unsigned pixels,unsigned repeated,
                         const unsigned black[3],const unsigned gain[3])
{
    for (unsigned i=0;i<pixels;++i,band+=3) {
        int r=(int)(band[0]>>repeated)-(int)black[0];
        int g=(int)(band[1]>>(1+repeated))-(int)black[1];
        int b=(int)(band[2]>>repeated)-(int)black[2];
        r=r>0 ? (r*(int)gain[0])>>10 : 0;
        g=g>0 ? (g*(int)gain[1])>>10 : 0;
        b=b>0 ? (b*(int)gain[2])>>10 : 0;
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
        /* Four times the corrected 14-bit white point is at most 65532. */
        unsigned rg=((unsigned)r|((unsigned)g<<16))^0x80008000u;
        band[0]=merge_srgb_step(merge_matrix_channel(rg,b,5220,-354,-770));
        band[1]=merge_srgb_step(merge_matrix_channel(rg,b,-444,5823,-1283));
        band[2]=merge_srgb_step(merge_matrix_channel(rg,b,22,-1445,5519));
#else
        static const short matrix[3][3]={
            {5220,-354,-770},{-444,5823,-1283},{22,-1445,5519}
        };
        for (unsigned c=0;c<3;++c) {
            int linear=(matrix[c][0]*r+matrix[c][1]*g+matrix[c][2]*b)>>10;
            unsigned value=linear>0 ? (unsigned)linear : 0;
            band[c]=value>=65536 ? 65535 : merge_srgb_sample(merge_srgb,value);
        }
#endif
    }
}
