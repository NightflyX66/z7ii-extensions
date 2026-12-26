/* SPDX-License-Identifier: MIT */
/* Decode a raw file with LibRaw and print an FNV-1a hash of the unpacked
 * sensor data plus the lens names LibRaw parsed. Host tool, not camera code. */
#include <stdio.h>
#include <stdint.h>
#include <libraw/libraw.h>

int main(int argc,char **argv)
{
    if (argc!=2) return 2;
    libraw_data_t *raw=libraw_init(0);
    if (!raw || libraw_open_file(raw,argv[1]) || libraw_unpack(raw)) { printf("libraw: failed\n"); return 1; }
    const libraw_rawdata_t *d=&raw->rawdata;
    if (!d->raw_image) { printf("libraw: no bayer image\n"); return 1; }
    uint64_t h=1469598103934665603ull;
    unsigned rows=d->sizes.raw_height,cols=d->sizes.raw_width,pitch=d->sizes.raw_pitch/2;
    for (unsigned y=0;y<rows;++y)
        for (unsigned x=0;x<cols;++x) {
            unsigned short v=d->raw_image[(size_t)y*pitch+x];
            h^=v&255u; h*=1099511628211ull; h^=v>>8; h*=1099511628211ull;
        }
    printf("libraw %ux%u hash=%016llx lensmake='%s' lens='%s'\n",cols,rows,(unsigned long long)h,
           raw->lens.LensMake,raw->lens.Lens);
    libraw_close(raw);
    return 0;
}
