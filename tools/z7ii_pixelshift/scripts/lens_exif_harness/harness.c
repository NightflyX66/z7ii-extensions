/* SPDX-License-Identifier: MIT */
/* Host harness for plugins/lens_exif/rewrite.c. Not camera code.
 * rewrite.c and sdk/core/nef_file.c are compiled unchanged except that their
 * firmware CALL macros resolve through harness_call() to the stdio stubs below.
 *
 * Usage: harness rewrite FILE        run lens_exif_rewrite on FILE (in place)
 *        harness note FILE           print nx_find_note() (the MakerNote locator
 *                                    used by pixel_shift and pixel_merge)
 * Env:   HARNESS_FAIL_WRITE=n        the n-th write call stores half its bytes and fails
 *        HARNESS_FAIL_OPEN=n         the n-th open call fails
 *        HARNESS_BAD_APPEND=1        append succeeds but loses a byte of the last string
 *        HARNESS_STOP_OPEN=n         stop requested as the n-th handle opens */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "harness.h"
#include "nef_file.h"
#include "lens_exif.h"

typedef unsigned u32;
struct request { u32 kind; void *buffer; u32 capacity; };
#define FS_OK 0x043a0080u
static const char *host_path;
static FILE *handle;
static unsigned opens,writes,fail_open,fail_write,stop_open;
static int stop_requested(void) { return stop_open && opens>=stop_open; }

static void st_cache(void *p,u32 n) { (void)p; (void)n; }
static void st_init(u32 *file,const char *path) { (void)path; file[8]=1; }
static u32 st_open(u32 *file,u32 mode,u32 flags)
{
    (void)flags;
    if (++opens==fail_open || handle) return 1;
    handle=fopen(host_path,mode==2 ? "r+b" : "rb");
    if (!handle) return 1;
    fseek(handle,0,SEEK_END);
    file[0]=1; file[6]=(u32)ftell(handle); file[7]=0;
    fseek(handle,0,SEEK_SET);
    return FS_OK;
}
static u32 st_close(u32 *file) { (void)file; if (handle) fclose(handle); handle=0; return FS_OK; }
static int st_seek(u32 *file,u32 offset,u32 whence,u32 *position)
{
    (void)file; (void)whence;
    if (!handle || fseek(handle,offset,SEEK_SET)) return 0;
    *position=offset;
    return 1;
}
static u32 st_read(u32 *file,const void *request,u32 bytes,u32 *actual)
{
    const struct request *r=request;
    (void)file;
    *actual=(u32)fread(r->buffer,1,bytes,handle);
    return FS_OK;
}
static u32 st_write(u32 *file,const void *request,u32 bytes,u32 *actual)
{
    const struct request *r=request;
    (void)file;
    if (++writes==fail_write) {
        *actual=(u32)fwrite(r->buffer,1,bytes/2,handle);
        return 1;
    }
    *actual=(u32)fwrite(r->buffer,1,bytes,handle);
    if (writes==1 && bytes>4 && getenv("HARNESS_BAD_APPEND")) {
        /* The card reports the expected length and an intact directory. */
        fseek(handle,-4,SEEK_CUR);
        fputc('?',handle);
    }
    return fflush(handle) ? 1 : FS_OK;
}

void *harness_call(unsigned long a)
{
    switch (a) {
    case 0x1034f9edu: case 0x1034fa29u: return (void *)st_cache;
    case 0x104d3c01u: return (void *)st_init;
    case 0x104d3c05u: return (void *)st_open;
    case 0x104d3c91u: return (void *)st_close;
    case 0x104d3d91u: return (void *)st_seek;
    case 0x104d3d83u: return (void *)st_read;
    case 0x104d3d43u: return (void *)st_write;
    }
    fprintf(stderr,"harness: unexpected firmware call 0x%lx\n",a);
    abort();
}
unsigned harness_word(unsigned long a) { fprintf(stderr,"harness: word 0x%lx\n",a); abort(); }

static const char *names[LENS_EXIF_RESULTS]={
    "written","current","other","layout","open","changed","append","reopen","commit","stopped","memory"
};

int main(int argc,char **argv)
{
    if (argc!=3) { fprintf(stderr,"usage: harness rewrite|note FILE\n"); return 2; }
    host_path=argv[2];
    if (getenv("HARNESS_FAIL_OPEN")) fail_open=(unsigned)atoi(getenv("HARNESS_FAIL_OPEN"));
    if (getenv("HARNESS_FAIL_WRITE")) fail_write=(unsigned)atoi(getenv("HARNESS_FAIL_WRITE"));
    if (getenv("HARNESS_STOP_OPEN")) stop_open=(unsigned)atoi(getenv("HARNESS_STOP_OPEN"));
    const char *path="B:\\DCIM\\100NZ7_2\\DSC_0001.NEF";
    if (!strcmp(argv[1],"rewrite")) {
        enum lens_exif_result result=lens_exif_rewrite(path,stop_requested);
        printf("result=%s opens=%u writes=%u\n",names[result],opens,writes);
        return 0;
    }
    if (!strcmp(argv[1],"note")) {
        static _Alignas(64) unsigned char scan[NX_SCAN_BYTES];
        z72_u32 file[10]={0},where=0,bytes=0,root=0;
        int packed=0;
        if (!nx_open(file,path)) return 1;
        z72_u32 patch=nx_find_note(scan,file,&where,&bytes,&root,&packed);
        nx_close(file);
        printf("note patch=%s where=%u bytes=%u root=%u packed=%d\n",patch ? "found" : "none",where,bytes,root,packed);
        return 0;
    }
    return 2;
}
