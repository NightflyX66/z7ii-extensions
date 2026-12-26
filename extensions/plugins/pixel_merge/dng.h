/* SPDX-License-Identifier: MIT */
/* This product includes DNG technology under license by Adobe. */
enum { MERGE_DNG_HEADER=2048, MERGE_DNG_EXIF=352, MERGE_DNG_VALUES=608, MERGE_DNG_ROWS=128 };

static void merge_dng_header(unsigned char *header,unsigned scale,const struct merge_color *color,
                             const struct merge_metadata *metadata)
{
    enum { MAX_STRIPS=(2*MERGE_HEIGHT+MERGE_DNG_ROWS-1)/MERGE_DNG_ROWS };
    _Static_assert(14+24*12<=MERGE_DNG_EXIF &&
                   MERGE_DNG_EXIF+6+META_FIELDS*12<=MERGE_DNG_VALUES,
                   "DNG directories fit");
    _Static_assert(MERGE_DNG_VALUES+MAX_STRIPS*8+512<=MERGE_DNG_HEADER,
                   "DNG tag values fit");
    static const unsigned char bits[]={16,0,16,0,16,0};
    static const unsigned char model[]="Nikon Z 7II";
    /* The same still-image profile is used by the Z7 II video DNG exporter. */
    static const short matrix[]={13705,-6004,-1400,-5464,13568,2062,-940,1706,7618};
    unsigned width=MERGE_WIDTH*scale,height=MERGE_HEIGHT*scale;
    unsigned strips=(height+MERGE_DNG_ROWS-1)/MERGE_DNG_ROWS,stride=width*6;
    unsigned offsets=MERGE_DNG_VALUES,byte_counts=offsets+4*strips,values=byte_counts+4*strips;
    struct merge_tiff_ifd image={header,8,10,&values};
    struct merge_tiff_ifd exif={header,MERGE_DNG_EXIF,MERGE_DNG_EXIF+2,&values};
    for (unsigned i=0;i<MERGE_DNG_HEADER;++i) header[i]=0;
    for (unsigned i=0;i<strips;++i) {
        unsigned row=i*MERGE_DNG_ROWS,rows=height-row;
        if (rows>MERGE_DNG_ROWS) rows=MERGE_DNG_ROWS;
        nx_put(header+offsets+4*i,MERGE_DNG_HEADER+row*stride,4);
        nx_put(header+byte_counts+4*i,rows*stride,4);
    }
    nx_put(header,0x002a4949u,4);
    nx_put(header+4,image.start,4);
    merge_tiff_tag(&image,254,4,1,0);
    merge_tiff_tag(&image,256,4,1,width);
    merge_tiff_tag(&image,257,4,1,height);
    merge_tiff_tag(&image,258,3,3,merge_tiff_data(&image,bits,sizeof(bits)));
    merge_tiff_tag(&image,259,3,1,1);
    merge_tiff_tag(&image,262,3,1,34892); /* LinearRaw */
    merge_tiff_metadata_fields(&image,metadata,META_MAKE,META_EXPOSURE);
    merge_tiff_tag(&image,273,4,strips,offsets);
    merge_tiff_tag(&image,274,3,1,color->orientation);
    merge_tiff_tag(&image,277,3,1,3);
    merge_tiff_tag(&image,278,4,1,MERGE_DNG_ROWS);
    merge_tiff_tag(&image,279,4,strips,byte_counts);
    merge_tiff_tag(&image,284,3,1,1);
    merge_tiff_tag(&image,0x8769,4,1,exif.start);
    merge_tiff_tag(&image,50706,1,4,0x0401); /* DNG 1.4.0.0 */
    merge_tiff_tag(&image,50707,1,4,0x0101); /* Compatible with DNG 1.1.0.0 */
    merge_tiff_tag(&image,50708,2,sizeof(model),merge_tiff_data(&image,model,sizeof(model)));
    merge_tiff_tag(&image,50714,3,3,values);
    for (unsigned c=0;c<3;++c) nx_put(header+values+2*c,4*color->black[c],2);
    values+=6;
    merge_tiff_tag(&image,50717,3,3,values);
    for (unsigned c=0;c<3;++c) nx_put(header+values+2*c,4*16383u,2);
    values+=6;
    merge_tiff_tag(&image,50721,10,9,values);
    for (unsigned i=0;i<9;++i,values+=8) {
        nx_put(header+values,(unsigned)matrix[i],4);
        nx_put(header+values+4,10000,4);
    }
    merge_tiff_tag(&image,50728,5,3,values);
    for (unsigned c=0;c<3;++c,values+=8) {
        nx_put(header+values,color->wb[1],4);
        nx_put(header+values+4,color->wb[c],4);
    }
    merge_tiff_tag(&image,50778,3,1,21); /* D65 */
    merge_tiff_finish(&image);
    merge_exif(&exif,metadata,0,0,0);
}

#include "dng_pixels.h"
