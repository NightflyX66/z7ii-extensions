/* SPDX-License-Identifier: MIT */
enum {
    MERGE_JPEG_ROWS=16, MERGE_JPEG_BUFFER=0x8000,
    /* Six blocks, at most 16 Huffman bits plus 11 amplitude bits per
     * sample, with room for byte stuffing. */
    MERGE_JPEG_MCU_MAX=3072,
    /* The same without the stuffing. */
    MERGE_JPEG_RAW_MCU_MAX=6*64*27/8
};
_Static_assert(MERGE_WIDTH%MERGE_JPEG_ROWS==0 && MERGE_HEIGHT%MERGE_JPEG_ROWS==0,
               "The image contains only complete JPEG MCUs");

struct merge_jpeg_code { unsigned short bits; unsigned char length; };
struct merge_jpeg {
    struct merge_jpeg_code codes[2][2][256];
    unsigned reciprocal[2][64],width,rows,used,bits,available;
    int dc[3];
    _Alignas(64) unsigned char buffer[MERGE_JPEG_BUFFER];
    unsigned char rgb[];
};

static const unsigned char merge_jpeg_zigzag[64]={
    0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,
    12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63
};

#ifndef Z72_SUBJECT_AF_SLAVE
/* T.81 Annex K quantization tables scaled to quality 92, in scan order. */
static const unsigned char merge_jpeg_quant[2][65]={
    {0,3,2,2,2,2,2,3,2,2,2,3,3,3,3,4,6,
     4,4,4,4,4,8,6,6,5,6,9,8,10,10,9,8,
     9,9,10,12,15,12,10,11,14,11,9,9,13,17,13,14,
     15,16,16,17,16,10,12,18,19,18,16,19,15,16,16,16},
    {1,3,3,3,4,3,4,8,4,4,8,16,11,9,11,16,
     16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,
     16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,
     16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16}
};

/* T.81 Annex K Huffman tables. Each starts with its class/ID and counts. */
static const unsigned char merge_jpeg_dc[2][29]={
    {0x00,0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0,0,1,2,3,4,5,6,7,8,9,10,11},
    {0x01,0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,1,2,3,4,5,6,7,8,9,10,11}
};
static const unsigned char merge_jpeg_ac[2][179]={
    {0x10,0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125,
     0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
     0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
     0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
     0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
     0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
     0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
     0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
     0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
     0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
     0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
     0xf9,0xfa},
    {0x11,0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119,
     0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
     0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
     0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
     0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
     0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
     0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
     0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
     0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
     0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
     0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
     0xf9,0xfa}
};

static void merge_jpeg_data(struct merge_jpeg *jpeg,const unsigned char *data,unsigned size)
{
    for (unsigned i=0;i<size;++i) jpeg->buffer[jpeg->used++]=data[i];
}
#endif

static void merge_jpeg_marker(struct merge_jpeg *jpeg,unsigned marker)
{
    jpeg->buffer[jpeg->used++]=0xff;
    jpeg->buffer[jpeg->used++]=(unsigned char)marker;
}

#ifndef Z72_SUBJECT_AF_SLAVE
static void merge_jpeg_segment(struct merge_jpeg *jpeg,unsigned marker,
                               const unsigned char *data,unsigned size)
{
    merge_jpeg_marker(jpeg,marker);
    jpeg->buffer[jpeg->used++]=(unsigned char)((size+2)>>8);
    jpeg->buffer[jpeg->used++]=(unsigned char)(size+2);
    merge_jpeg_data(jpeg,data,size);
}

static void merge_jpeg_codes(struct merge_jpeg_code *codes,const unsigned char *table)
{
    unsigned code=0,index=17;
    for (unsigned length=1;length<=16;++length,code<<=1)
        for (unsigned i=0;i<table[length];++i)
            codes[table[index++]]=(struct merge_jpeg_code){(unsigned short)code++,(unsigned char)length};
}

static void merge_jpeg_header_sampling(struct merge_jpeg *jpeg,unsigned width,unsigned height,
                                       unsigned orientation,const struct merge_metadata *metadata,
                                       unsigned vertical)
{
    static const unsigned char prefix[]={
        0xff,0xd8,0xff,0xe1,(MERGE_HEADER_BYTES+8)>>8,(MERGE_HEADER_BYTES+8)&255,'E','x','i','f',0,0
    };
    unsigned char frame[]={8,height>>8,height&255,width>>8,width&255,3,1,0x20u|vertical,0,2,0x11,1,3,0x11,1};
    static const unsigned char scan[]={3,1,0,2,0x11,3,0x11,0,63,0};
    jpeg->width=width;
    jpeg->used=jpeg->rows=jpeg->bits=jpeg->available=0;
    jpeg->dc[0]=jpeg->dc[1]=jpeg->dc[2]=0;
    merge_jpeg_data(jpeg,prefix,sizeof(prefix));
    merge_jpeg_exif(jpeg->buffer+jpeg->used,width,height,orientation,metadata);
    jpeg->used+=MERGE_HEADER_BYTES;
    for (unsigned i=0;i<2;++i) {
        merge_jpeg_segment(jpeg,0xdb,merge_jpeg_quant[i],sizeof(merge_jpeg_quant[i]));
        for (unsigned k=0;k<64;++k) {
            /* Reciprocals of the quantizers including the DCT's factor of 8. */
            unsigned divisor=8*merge_jpeg_quant[i][1+k];
            jpeg->reciprocal[i][k]=merge_ratio((1u<<20)+divisor/2,divisor);
        }
    }
    merge_jpeg_segment(jpeg,0xc0,frame,sizeof(frame));
    for (unsigned i=0;i<2;++i) {
        merge_jpeg_codes(jpeg->codes[i][0],merge_jpeg_dc[i]);
        merge_jpeg_codes(jpeg->codes[i][1],merge_jpeg_ac[i]);
        merge_jpeg_segment(jpeg,0xc4,merge_jpeg_dc[i],sizeof(merge_jpeg_dc[i]));
        merge_jpeg_segment(jpeg,0xc4,merge_jpeg_ac[i],sizeof(merge_jpeg_ac[i]));
    }
    merge_jpeg_segment(jpeg,0xda,scan,sizeof(scan));
}

static inline void merge_jpeg_header(struct merge_jpeg *jpeg,unsigned width,unsigned height,
                                     unsigned orientation,const struct merge_metadata *metadata)
{
    merge_jpeg_header_sampling(jpeg,width,height,orientation,metadata,2);
}
#endif

/* Raw mode leaves out the zero byte after 0xff: the slave's second core encodes half of a row
 * of MCUs before the bit position of that half in the file is known. */
static inline __attribute__((always_inline))
void merge_jpeg_put(struct merge_jpeg *jpeg,unsigned value,unsigned length,int raw)
{
    unsigned bits=(jpeg->bits<<length)|value,available=jpeg->available+length;
    while (available>=8) {
        available-=8;
        unsigned byte=(bits>>available)&255;
        jpeg->buffer[jpeg->used++]=(unsigned char)byte;
        if (byte==255 && !raw) jpeg->buffer[jpeg->used++]=0;
    }
    jpeg->bits=bits;
    jpeg->available=available;
}

static inline void merge_jpeg_bits(struct merge_jpeg *jpeg,unsigned value,unsigned length)
{
    merge_jpeg_put(jpeg,value,length,0);
}

static inline __attribute__((always_inline))
void merge_jpeg_symbol(struct merge_jpeg *jpeg,struct merge_jpeg_code code,int raw)
{
    merge_jpeg_put(jpeg,code.bits,code.length,raw);
}

static inline __attribute__((always_inline))
void merge_jpeg_value(struct merge_jpeg *jpeg,const struct merge_jpeg_code *codes,
                      unsigned run,int value,int raw)
{
    unsigned magnitude=merge_abs(value);
    unsigned length=magnitude ? 32u-__builtin_clz(magnitude) : 0;
    merge_jpeg_symbol(jpeg,codes[(run<<4)+length],raw);
    if (length) {
        unsigned mask=(1u<<length)-1;
        merge_jpeg_put(jpeg,value<0 ? mask-magnitude : magnitude,length,raw);
    }
}

static inline __attribute__((always_inline)) unsigned merge_jpeg_halfwords(int low,int high)
{
    return (unsigned short)low|((unsigned)(unsigned short)high<<16);
}

static inline __attribute__((always_inline)) int merge_jpeg_dot(unsigned samples,unsigned coefficients,int sum)
{
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    return __builtin_arm_smlad(samples,coefficients,sum);
#else
    return sum+(short)samples*(short)coefficients+(short)(samples>>16)*(short)(coefficients>>16);
#endif
}

static inline __attribute__((always_inline))
void merge_jpeg_dct(short *b,unsigned stride,unsigned shift)
{
    /* Pair symmetric samples and use sqrt(2)*cos(k*pi/16) in Q11.
     * Keep two fractional bits between the horizontal and vertical passes. */
    const int c1=2841,c2=2676,c3=2408,c5=1609,c6=1108,c7=565;
    int s0=b[0]+b[7*stride],s1=b[stride]+b[6*stride];
    int s2=b[2*stride]+b[5*stride],s3=b[3*stride]+b[4*stride];
    int d0=b[0]-b[7*stride],d1=b[stride]-b[6*stride];
    int d2=b[2*stride]-b[5*stride],d3=b[3*stride]-b[4*stride];
    int even=s0+s3,odd=s1+s2,u=s0-s3,v=s1-s2,round=1<<(shift-1);
    /* The first pass starts with 8-bit samples centered at zero and
     * leaves at most 4096 in magnitude. Both passes fit signed halfwords. */
    unsigned uv=merge_jpeg_halfwords(u,v);
    unsigned d01=merge_jpeg_halfwords(d0,d1),d23=merge_jpeg_halfwords(d2,d3);
    b[0]=(short)(((even+odd)*2048+round)>>shift);
    b[4*stride]=(short)(((even-odd)*2048+round)>>shift);
    b[2*stride]=(short)(merge_jpeg_dot(uv,merge_jpeg_halfwords(c2,c6),round)>>shift);
    b[6*stride]=(short)(merge_jpeg_dot(uv,merge_jpeg_halfwords(c6,-c2),round)>>shift);
    b[stride]=(short)(merge_jpeg_dot(d23,merge_jpeg_halfwords(c5,c7),
                       merge_jpeg_dot(d01,merge_jpeg_halfwords(c1,c3),round))>>shift);
    b[3*stride]=(short)(merge_jpeg_dot(d23,merge_jpeg_halfwords(-c1,-c5),
                         merge_jpeg_dot(d01,merge_jpeg_halfwords(c3,-c7),round))>>shift);
    b[5*stride]=(short)(merge_jpeg_dot(d23,merge_jpeg_halfwords(c7,c3),
                         merge_jpeg_dot(d01,merge_jpeg_halfwords(c5,-c1),round))>>shift);
    b[7*stride]=(short)(merge_jpeg_dot(d23,merge_jpeg_halfwords(c3,-c1),
                         merge_jpeg_dot(d01,merge_jpeg_halfwords(c7,-c5),round))>>shift);
}

static inline int merge_jpeg_quantize(int coefficient,unsigned reciprocal)
{
    int value=(int)((merge_abs(coefficient)*reciprocal+(1u<<19))>>20);
    return coefficient<0 ? -value : value;
}

static void merge_jpeg_transform(short block[64])
{
    for (unsigned i=0;i<8;++i) merge_jpeg_dct(block+8*i,1,9);
    for (unsigned i=0;i<8;++i) merge_jpeg_dct(block+i,8,13);
}

static inline __attribute__((always_inline))
void merge_jpeg_code_block(struct merge_jpeg *jpeg,short block[64],unsigned channel,int raw)
{
    unsigned table=channel!=0;
    const struct merge_jpeg_code *ac=jpeg->codes[table][1];
    const unsigned *quant=jpeg->reciprocal[table];
    merge_jpeg_transform(block);
    int dc=merge_jpeg_quantize(block[0],quant[0]);
    merge_jpeg_value(jpeg,jpeg->codes[table][0],0,dc-jpeg->dc[channel],raw);
    jpeg->dc[channel]=dc;
    unsigned run=0;
    for (unsigned k=1;k<64;++k) {
        int value=merge_jpeg_quantize(block[merge_jpeg_zigzag[k]],quant[k]);
        if (!value) {
            ++run;
            continue;
        }
        while (run>=16) {
            merge_jpeg_symbol(jpeg,ac[0xf0],raw);
            run-=16;
        }
        merge_jpeg_value(jpeg,ac,run,value,raw);
        run=0;
    }
    if (run) merge_jpeg_symbol(jpeg,ac[0],raw);
}

static void merge_jpeg_block(struct merge_jpeg *jpeg,short block[64],unsigned channel)
{
    merge_jpeg_code_block(jpeg,block,channel,0);
}

static inline short merge_jpeg_luma(const unsigned char *pixel)
{
    return (short)(((77*pixel[0]+150*pixel[1]+29*pixel[2]+128)>>8)-128);
}

static inline void merge_jpeg_mcu_samples(short blocks[6][64],const unsigned char *start,unsigned stride)
{
    for (unsigned y=0;y<8;++y) {
        const unsigned char *top=start+2*y*stride,*bottom=top+stride;
        for (unsigned x=0;x<8;++x,top+=6,bottom+=6) {
            unsigned block=(y>>2)*2+(x>>2),index=(y&3)*16+(x&3)*2;
            blocks[block][index]=merge_jpeg_luma(top);
            blocks[block][index+1]=merge_jpeg_luma(top+3);
            blocks[block][index+8]=merge_jpeg_luma(bottom);
            blocks[block][index+9]=merge_jpeg_luma(bottom+3);
            int r=top[0]+top[3]+bottom[0]+bottom[3];
            int g=top[1]+top[4]+bottom[1]+bottom[4];
            int b=top[2]+top[5]+bottom[2]+bottom[5];
            blocks[4][8*y+x]=(short)((-43*r-85*g+128*b+511)>>10);
            blocks[5][8*y+x]=(short)((128*r-107*g-21*b+511)>>10);
        }
    }
}

static inline void merge_jpeg_mcu(struct merge_jpeg *jpeg,const unsigned char *start,unsigned stride)
{
    short blocks[6][64];
    merge_jpeg_mcu_samples(blocks,start,stride);
    for (unsigned i=0;i<4;++i) merge_jpeg_block(jpeg,blocks[i],0);
    merge_jpeg_block(jpeg,blocks[4],1);
    merge_jpeg_block(jpeg,blocks[5],2);
}

static int merge_jpeg_flush(int file,struct merge_jpeg *jpeg)
{
    if (!merge_write(file,jpeg->buffer,jpeg->used)) return 0;
    jpeg->used=0;
    return 1;
}

#ifdef Z72_SUBJECT_AF_SLAVE
static void merge_jpeg_raw_block(struct merge_jpeg *jpeg,short block[64],unsigned channel)
{
    merge_jpeg_code_block(jpeg,block,channel,1);
}

static void merge_jpeg_raw_mcu(struct merge_jpeg *jpeg,const unsigned char *start,unsigned stride)
{
    short blocks[6][64];
    merge_jpeg_mcu_samples(blocks,start,stride);
    for (unsigned i=0;i<4;++i) merge_jpeg_raw_block(jpeg,blocks[i],0);
    merge_jpeg_raw_block(jpeg,blocks[4],1);
    merge_jpeg_raw_block(jpeg,blocks[5],2);
}

/* The DC values that the encoder has after this MCU: its last luma block and both chroma. */
static void merge_jpeg_predict(struct merge_jpeg *jpeg,const unsigned char *start,unsigned stride)
{
    short blocks[6][64];
    merge_jpeg_mcu_samples(blocks,start,stride);
    for (unsigned c=0;c<3;++c) {
        merge_jpeg_transform(blocks[3+c]);
        jpeg->dc[c]=merge_jpeg_quantize(blocks[3+c][0],jpeg->reciprocal[c!=0][0]);
    }
}
#else
static inline unsigned merge_jpeg_band(int file,struct merge_jpeg *jpeg,const unsigned short *band,
                               unsigned rows,int (*stop_requested)(void),z72_u32 *write_ms)
{
    unsigned stride=jpeg->width*3;
    while (rows) {
        unsigned take=MERGE_JPEG_ROWS-jpeg->rows;
        if (take>rows) take=rows;
        unsigned char *dest=jpeg->rgb+jpeg->rows*stride;
        for (unsigned i=0;i<take*stride;++i) dest[i]=(unsigned char)(band[i]>>8);
        band+=take*stride;
        jpeg->rows+=take;
        rows-=take;
        if (jpeg->rows<MERGE_JPEG_ROWS) break;
        for (unsigned x=0;x<stride;x+=16*3) {
            merge_jpeg_mcu(jpeg,jpeg->rgb+x,stride);
            if (jpeg->used>MERGE_JPEG_BUFFER-MERGE_JPEG_MCU_MAX) {
                if (stop_requested()) return MERGE_CANCELLED;
                z72_u32 start=write_ms ? merge_tick() : 0;
                int written=merge_jpeg_flush(file,jpeg);
                if (write_ms) *write_ms+=merge_tick()-start;
                if (!written) return MERGE_OUTPUT_ERROR;
            }
        }
        jpeg->rows=0;
    }
    return 0;
}
#endif

static int merge_jpeg_finish(int file,struct merge_jpeg *jpeg)
{
    if (jpeg->rows) return 0;
    if (jpeg->available) {
        unsigned padding=8-jpeg->available;
        merge_jpeg_bits(jpeg,(1u<<padding)-1,padding);
    }
    merge_jpeg_marker(jpeg,0xd9);
    return merge_jpeg_flush(file,jpeg);
}
