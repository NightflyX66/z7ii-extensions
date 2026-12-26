/* SPDX-License-Identifier: MIT */
/*
 * series_tag: give desktop NEFs the pixel-shift series MakerNote tags (0x51, 0x56, 0x5e)
 * the camera's capture writes, so that the in-camera merge gallery lists them as one
 * series. Host test tool for the emulator boot test; not camera code.
 *
 * The note is expanded by the camera's own nx_expand_note
 * (extensions/plugins/pixel_shift/pixel_shift_nef_note.h) and appended the way
 * pixel_nef_tag (extensions/plugins/pixel_shift/nef.c) does: the expanded note goes to
 * the end of the file, then the Exif MakerNote count and offset are switched to it. The
 * SDK reader (extensions/sdk/core/nef_file.c) is compiled with its firmware calls routed
 * to host stdio below. Only 4- and 16-frame series (no compatibility IFDs).
 *
 * usage: series_tag GROUP SHOTS FRAME1.NEF [FRAME2.NEF ...]   (files are changed in place)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nef_file.h"
#include "pixel_shift_nef_note.h"

typedef z72_u32 u32;
struct request { u32 kind; void *buffer; u32 capacity; };
static FILE *handle;
static const char *pending;

static void st_init(u32 *file,const char *path) { (void)file; pending=path; }
static u32 st_open(u32 *file,u32 mode,u32 flags)
{
    (void)mode; (void)flags;
    handle=fopen(pending,"r+b");
    if (!handle || fseek(handle,0,SEEK_END)) return 1;
    file[6]=(u32)ftell(handle);
    file[7]=0;
    return 0x043a0080u;
}
static u32 st_close(u32 *file) { (void)file; int bad=handle && fclose(handle); handle=0; return bad ? 1 : 0x043a0080u; }
static int st_seek(u32 *file,u32 off,u32 whence,u32 *pos)
{
    (void)file; (void)whence;
    if (fseek(handle,off,SEEK_SET)) return 0;
    *pos=off;
    return 1;
}
static u32 st_read(u32 *file,const struct request *r,u32 bytes,u32 *actual)
{ (void)file; *actual=(u32)fread(r->buffer,1,bytes,handle); return 0x043a0080u; }
static u32 st_write(u32 *file,const struct request *r,u32 bytes,u32 *actual)
{ (void)file; *actual=(u32)fwrite(r->buffer,1,bytes,handle); return 0x043a0080u; }
static void st_noop(void *p,u32 n) { (void)p; (void)n; }
static void *st_alloc(u32 n,u32 pool) { (void)pool; return calloc(1,n); }

void *harness_call(unsigned long a)
{
    switch (a) {
    case 0x104d3c01u: return (void *)st_init;
    case 0x104d3c05u: return (void *)st_open;
    case 0x104d3c91u: return (void *)st_close;
    case 0x104d3d91u: return (void *)st_seek;
    case 0x104d3d83u: return (void *)st_read;
    case 0x104d3d43u: return (void *)st_write;
    case 0x1034fa29u: case 0x1034f9edu: return (void *)st_noop;
    case 0x1034fe31u: return (void *)st_alloc;
    }
    fprintf(stderr,"series_tag: unexpected firmware call %#lx\n",a);
    exit(2);
}
unsigned harness_word(unsigned long a) { (void)a; return 0; }

static unsigned char nx_scan[NX_SCAN_BYTES];

/* pixel_nef_tag without the compatibility IFDs (8/32 frames) and the path lookup. */
static int tag(const char *path,u32 group,unsigned frame,unsigned shots)
{
    u32 file[10]={0};
    if (!nx_open(file,path)) return 1;
    int packed_raw=0;
    u32 where=0,bytes=0,root=0,patch=nx_find_note(nx_scan,file,&where,&bytes,&root,&packed_raw),end=file[6];
    u32 total=bytes+NX_EXTRA,offset=end+(end&1u);
    unsigned char *note=patch ? calloc(1,total+64) : 0;
    int ok=note && nx_read(file,where,note,bytes) && nx_expand_note(note,bytes,group,frame,shots,packed_raw);
    if (ok) {
        nx_scan[0]=0;
        ok=(end==offset || nx_write(file,end,nx_scan,1)) && nx_write(file,offset,note,total);
    }
    free(note);
    if (!nx_close(file) || !ok) return 2;
    if (!nx_open(file,path)) return 3;
    unsigned char ref[8];
    ok=file[6]==offset+total && nx_read(file,patch,ref,8) && nx_u32(ref)==bytes && nx_u32(ref+4)==where;
    nx_put(ref,total,4);
    nx_put(ref+4,offset,4);
    ok=ok && nx_write(file,patch,ref,8);
    return !nx_close(file) || !ok ? 4 : 0;
}

int main(int argc,char **argv)
{
    if (argc<4) {
        fprintf(stderr,"usage: series_tag GROUP SHOTS FRAME1.NEF [FRAME2.NEF ...]\n");
        return 2;
    }
    u32 group=(u32)strtoul(argv[1],0,0);
    unsigned shots=(unsigned)strtoul(argv[2],0,0);
    if (!group || (shots!=4 && shots!=16) || (unsigned)(argc-3)!=shots) {
        fprintf(stderr,"series_tag: GROUP must be non-zero, SHOTS 4 or 16 with that many files\n");
        return 2;
    }
    for (unsigned i=0;i<shots;++i) {
        int rc=tag(argv[3+i],group,i+1,shots);
        if (rc) {
            fprintf(stderr,"series_tag: %s: step %d failed (not an untagged Z 7II packed NEF?)\n",argv[3+i],rc);
            return 1;
        }
    }
    return 0;
}
