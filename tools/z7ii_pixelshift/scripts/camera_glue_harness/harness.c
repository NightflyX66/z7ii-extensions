/* SPDX-License-Identifier: MIT */
/* Host harness for the camera glue (advanced.h) on real NEF files. Not camera code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pm/output.c"
#include "nef_io.h"

typedef unsigned u32;
struct request { u32 kind; void *buffer; u32 capacity; };
static const char *host_path; static double handles_size;          /* frame 0 (and by default every frame) */
static const char *frame_paths[64]; static unsigned frame_path_count;  /* optional NEF per frame 1.. */
static FILE *handles[64];
static uint64_t fnv=1469598103934665603ull, written, header_bytes_seen;
static unsigned writes, last_percent=~0u;
static int stop_flag; static unsigned deletes; static uint64_t bytes_read, opens, reads;

static void st_zero(void *p,u32 n){ memset(p,0,n); }
static void st_noop2(void *p,u32 n){ (void)p;(void)n; }
/* Pool sizes (HARNESS_POOL_FREE = pool 0, HARNESS_POOL1_FREE = pool 1) are only reported by
 * st_pool; allocations always succeed, but a request in pool 1 is counted. */
static unsigned pool1_allocs;
static void *st_alloc(u32 n,u32 pool){ if (pool==1u) ++pool1_allocs; return malloc(n); }
static void st_free(void *p){ free(p); }
static void st_sleep(u32 n){ (void)n; }
static u32 st_tick(void){ return (u32)(clock()/(CLOCKS_PER_SEC/1000)); }
static int st_pool(u32 id,u32 *info){ const char *e=getenv(id==2u ? "HARNESS_POOL1_FREE" : "HARNESS_POOL_FREE");
    if (!e) return 1; info[0]=0; info[1]=0; info[2]=info[3]=(u32)strtoul(e,0,0); return 0; }
/* Host file of frame f: argv NEF for frame 0, the extra NEFs for frames 1.. (the last one
 * repeats), or the frame 0 NEF for every frame when none are given. */
static const char *frame_path(u32 frame){
    if (!frame || !frame_path_count) return host_path;
    return frame_paths[(frame<=frame_path_count ? frame : frame_path_count)-1u];
}
static void st_init(u32 *file,const char *path){
    /* Known source paths: "?:\DCIM\..." ending in .NEF. Frame i has id i+1, st_image makes
     * that image i+2 and st_path names it DSC_<i+2>.NEF. */
    file[8]=strncmp(path+2,"\\DCIM\\",6)==0;
    const char *name=strrchr(path,'_');
    u32 n=name ? (u32)strtoul(name+1,0,10) : 0;
    file[9]=n>=2u ? n-2u : 0;
}
static u32 st_open(u32 *file,u32 mode,u32 flags){
    (void)mode;(void)flags;
    if (!file[8]) return 1;
    for (u32 i=1;i<64;++i) if (!handles[i]) {
        handles[i]=fopen(frame_path(file[9]),"rb");
        if (!handles[i]) return 1;
        fseek(handles[i],0,SEEK_END);
        file[6]=(u32)ftell(handles[i]); handles_size=file[6];
        fseek(handles[i],0,SEEK_SET);
        file[0]=i; file[7]=0; ++opens;
        return FS_OK;
    }
    return 1;
}
static u32 st_close(u32 *file){ if (file[0]&&handles[file[0]]) { fclose(handles[file[0]]); handles[file[0]]=0; } return FS_OK; }
static int st_seek(u32 *file,u32 off,u32 whence,u32 *pos){ (void)whence; if (fseek(handles[file[0]],off,SEEK_SET)) return 0; *pos=off; return 1; }
static u32 st_read(u32 *file,const struct request *r,u32 bytes,u32 *actual){
    *actual=(u32)fread(r->buffer,1,bytes,handles[file[0]]); bytes_read+=*actual; ++reads; return FS_OK; }
static u32 st_fwrite(u32 *file,const struct request *r,u32 bytes,u32 *actual){ (void)file;(void)r;(void)bytes;(void)actual; return 1; }
static void *st_image(u32 id){ return (void *)(uintptr_t)(id+1); }
static const char *st_path(void *image){
    static char p[64]; snprintf(p,sizeof p,"B:\\DCIM\\100NZ7_2\\DSC_%04u.NEF",(unsigned)(uintptr_t)image); return p; }
static void st_release(void *image){ (void)image; }
static int st_create(const char *path,u32 mode){ (void)path;(void)mode; return 5; }
static u32 st_write(int file,const struct request *r,u32 chunk,u32 *actual){
    (void)file;
    const unsigned char *b=r->buffer;
    if (writes++==0) {
        header_bytes_seen=chunk;
        const char *out=getenv("HARNESS_HEADER_OUT");   /* optional: save the DNG header */
        FILE *f=out ? fopen(out,"wb") : 0;
        if (f) { fwrite(b,1,chunk,f); fclose(f); }
    }
    else for (u32 i=0;i<chunk;++i) { fnv^=b[i]; fnv*=1099511628211ull; }
    written+=chunk; *actual=chunk; return 0; }
static u32 st_zero_ret(void){ return 0; }
static int st_dir(const char *d){ (void)d; return 0; }

void *harness_call(unsigned long a)
{
    switch (a) {
    case 0x10361035u: return (void *)st_zero;
    case 0x1034f9edu: case 0x1034fa29u: return (void *)st_noop2;
    case 0x1034fe31u: return (void *)st_alloc;
    case 0x1034fe7fu: return (void *)st_free;
    case 0x103dc539u: return (void *)st_sleep;
    case 0x1062e59du: return (void *)st_tick;
    case 0x10104788u: return (void *)st_pool;
    case 0x104d3c01u: return (void *)st_init;
    case 0x104d3c05u: return (void *)st_open;
    case 0x104d3c91u: return (void *)st_close;
    case 0x104d3d91u: return (void *)st_seek;
    case 0x104d3d83u: return (void *)st_read;
    case 0x104d3d43u: return (void *)st_fwrite;
    case 0x1063ea8bu: return (void *)st_image;
    case 0x10567f61u: return (void *)st_path;
    case 0x1056788bu: return (void *)st_release;
    case 0x105beb2bu: return (void *)st_create;
    case 0x105bea79u: return (void *)st_write;
    case 0x105beb81u: ++deletes; return (void *)st_zero_ret;
    case 0x105be9ddu: case 0x105beb5bu: case 0x105bec39u: return (void *)st_zero_ret;
    case 0x105bedc5u: return (void *)st_dir;
    }
    fprintf(stderr,"unstubbed firmware call %#lx\n",a); abort();
}
/* Pool ids: WORD(0xb1f7cbac) = pool 0 (id 1), WORD(0xb1f7cbac + 20) = pool 1 (id 2), each
 * present only when its HARNESS_POOL*_FREE variable is set. */
unsigned harness_word(unsigned long a)
{
    if (a==0xb1f7cbacul+20ul) return getenv("HARNESS_POOL1_FREE") ? 2 : 0;
    return getenv("HARNESS_POOL_FREE") ? 1 : 0;
}

static int stop(void){ return stop_flag; }

static void progress(unsigned p){ if (p!=last_percent) { last_percent=p; fprintf(stderr,"%u ",p); }
    const char *e=getenv("HARNESS_CANCEL_AT"); if (e && p>=(unsigned)atoi(e)) stop_flag=1; }

/* Compare adv_read_rows (camera glue) with the desktop nef_io reader. */
static int read_test(unsigned frames)
{
    z72_u32 ids[PIXEL_MAX_SHOTS]; for (unsigned i=0;i<frames;++i) ids[i]=i+1;
    struct merge_color color; struct merge_metadata metadata; struct merge_ca_profile profile;
    unsigned st=merge_prepare(ids,frames,&color,&metadata,&profile,stop,progress);
    if (st) { printf("merge_prepare %#x\n",st); return 1; }
    printf("\npacked=%u black4=%u %u %u %u wb=%u %u %u pos_valid=%u\n",merge_sources[0].packed,
           color.black4[0],color.black4[1],color.black4[2],color.black4[3],color.wb[0],color.wb[1],color.wb[2],
           merge_sources[0].position_valid);
    memset(&adv,0,sizeof adv); adv.count=frames;
    adv.input=aligned_alloc(64,MERGE_INPUT_BYTES);
    adv.checkpoints=calloc(frames*ADV_CHECKPOINTS,sizeof(struct merge_lossless));
    for (unsigned i=0;i<frames;++i) { adv.checkpoints[i*ADV_CHECKPOINTS]=merge_sources[i].compressed; adv.valid[i]=1; }
    merge_huffman(&merge_codes);
    nef_meta meta; char err[256];
    if (nef_read_meta(host_path,&meta,err,sizeof err)) { printf("nef_read_meta: %s\n",err); return 1; }
    nef_reader *r=nef_open(host_path,&meta,err,sizeof err);
    if (!r) { printf("nef_open: %s\n",err); return 1; }
    const unsigned W=MERGE_RAW_WIDTH; enum { MAXR=200 };
    uint16_t *a=malloc((size_t)MAXR*W*2),*b=malloc((size_t)MAXR*W*2);
    /* pattern: like ps_align (forward chunks) then ps_merge (overlapping bands with halos,
     * edges outside the strip), interleaving frames, plus random jumps. */
    unsigned calls=0,bad=0; srand(1);
    for (int pass=0;pass<3;++pass) {
        for (int y=-12;y<MERGE_RAW_HEIGHT+12;) {
            unsigned rows;
            int y0;
            if (pass==0) { y0=y; rows=64; y+=64; }
            else if (pass==1) { y0=y-20; rows=104; y+=64; }
            else { y0=rand()%(MERGE_RAW_HEIGHT+40)-20; rows=1+rand()%MAXR; y+=97; }
            if (rows>MAXR) rows=MAXR;
            unsigned f=(unsigned)(calls%frames);
            if (adv_read_rows(&adv,f,y0,rows,a)) { printf("adv_read_rows failed f=%u y0=%d rows=%u status=%#x\n",f,y0,rows,adv.status); return 1; }
            if (nef_read_rows(r,y0,rows,b)) { printf("nef_read_rows failed\n"); return 1; }
            if (memcmp(a,b,(size_t)rows*W*2)) { if (bad++<5) printf("MISMATCH f=%u y0=%d rows=%u\n",f,y0,rows); }
            ++calls;
        }
    }
    printf("read_test: %u calls, %u mismatches, checkpoints frame0=%u\n",calls,bad,adv.valid[0]);
    merge_close_sources(frames);
    return bad!=0;
}

int main(int argc,char **argv)
{
    if (argc<4) { fprintf(stderr,"usage: harness read|fast|adaptive|dng|tif|jpeg FRAMES NEF [NEF_1 ...]\n"
                                  "  NEF_1 ...: NEFs for frames 1.. (the last one repeats); default NEF\n"); return 2; }
    host_path=argv[3];
    for (int i=4;i<argc && frame_path_count<64;++i) frame_paths[frame_path_count++]=argv[i];
    unsigned frames=(unsigned)atoi(argv[2]);
    if (!strcmp(argv[1],"read")) return read_test(frames);
    unsigned format=!strcmp(argv[1],"fast") ? MERGE_DNG_FAST :
                    !strcmp(argv[1],"dng") ? MERGE_DNG :                       /* dng = legacy writer */
                    !strcmp(argv[1],"tif") ? MERGE_TIFF :
                    !strcmp(argv[1],"jpeg") ? MERGE_JPEG : MERGE_DNG_ADAPTIVE;
    z72_u32 ids[PIXEL_MAX_SHOTS]; for (unsigned i=0;i<frames;++i) ids[i]=i+1;
    unsigned ca=99,used=99; time_t t0=time(0);
    unsigned st=merge_write_image(ids,frames,stop,&ca,&used,format,progress,0);
    printf("\nstatus=%#x ca=%u used=%u/%u header=%llu written=%llu pixel_fnv=%016llx band_rows=%u arena=%zu seconds=%ld deletes=%u pool1=%u\n",
           st,ca,used,frames,(unsigned long long)header_bytes_seen,(unsigned long long)written,(unsigned long long)fnv,
           adv_params.band_rows,ps_job_memory(&adv_params,frames,adv_info),(long)(time(0)-t0),deletes,pool1_allocs);
    printf("io: opens=%llu reads=%llu bytes_read=%llu (%.2f x frames*file)\n",(unsigned long long)opens,(unsigned long long)reads,(unsigned long long)bytes_read,(double)bytes_read/((double)frames*handles_size));
    return st!=0;
}
void __aeabi_memcpy4(void *d,const void *s,unsigned n){ memcpy(d,s,n); }
