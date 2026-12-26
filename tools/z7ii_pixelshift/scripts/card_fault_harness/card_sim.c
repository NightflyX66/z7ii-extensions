/* SPDX-License-Identifier: MIT */
/* Card fault harness for the pixel_merge camera glue (output.c, advanced.h). Not camera code.
 *
 * output.c is compiled unchanged except that its firmware CALL macros resolve through
 * harness_call() to the stubs below. The stubs model the memory card as a host directory:
 * "B:\DIR\NAME" is CARD/B/DIR/NAME. Frames are B:\DCIM\100NZ7_2\DSC_0002.NEF and up
 * (usually read-only symlinks to a real NEF), the output goes to B:\Synthesis.
 *
 * Usage: card_sim FORMAT FRAMES CARD
 *   FORMAT: fast | adaptive (advanced DNG) | tif | nefx | jpeg | dng (legacy writers)
 * Env (all optional):
 *   FAULT_AT=n       the n-th card operation (1-based, see FAULT_TRACE) is faulted with
 *   FAULT_KIND=k     error   the operation fails once (I/O error)
 *                    short   a read or write moves half the bytes and reports success
 *                    remove  the card is removed: this and every later operation fails
 *                    power   power is lost before the operation: every file open for
 *                            writing is cut at a random length (FAULT_SEED) not above what
 *                            was written, then the process exits with status 75
 *   FAULT_FREE=bytes card free space; a write beyond it moves what fits and fails
 *                    (FAULT_FULL=short: reports success with a short count instead)
 *   FAULT_CANCEL=n   the n-th stop poll and every later one request a cancel
 *   FAULT_CANCEL_PERCENT=n   cancel at the next stop poll after progress reaches n
 *   HARNESS_POOL_FREE / HARNESS_POOL1_FREE=bytes  reported space in pool 0 / 1
 *   HARNESS_POOL1_FAIL=1      refuse allocations there even if the query succeeded
 *   HARNESS_HELPER=1          run a second CPU thread (0: offer work but never claim it)
 *   HARNESS_POLL_US=n         helper sleep between offers in microseconds (default 100)
 *   FAULT_TRACE=path write one line per card operation: index, kind, target, bytes, percent
 *   FAULT_TIMEOUT=s  watchdog (default 600 s): exit 76 with "HANG" when exceeded
 * Output: one line "status=... ops=... polls=... violations=... open_handles=..." on stdout.
 * violations counts every write-capable access (open for writing, create, rename, delete,
 * write) to a path under \DCIM\: it must stay 0. Exit status 0 unless the watchdog fires,
 * power is cut (75) or a violation or leaked handle is found (3). */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
/* Some SDK calls and the output writer declare the same firmware entry
 * with different pointer qualifiers. Give each a matching host prototype. */
static void *output_call(unsigned long address);
#define harness_call(address) output_call(address)
#include "pm/output.c"
#undef harness_call
#ifdef HARNESS_DUAL
void dual_finish(void);
#endif

typedef unsigned u32;
struct request { u32 kind; void *buffer; u32 capacity; };
enum { OP_ERROR=0x10000001u, HANDLES=64 };

static const char *card;
static unsigned long long ops,fault_at,polls,cancel_at,violations,free_bytes=~0ull;
static int fault_kind,full_short,removed;
static unsigned long long seed=0x9e3779b97f4a7c15ull;
static FILE *trace;
static unsigned last_percent,cancel_percent;
static struct { FILE *f; char path[512]; int writable; unsigned long long written; } handles[HANDLES];
enum { K_NONE, K_ERROR, K_SHORT, K_REMOVE, K_POWER };

static unsigned long long next_random(void)
{
    seed^=seed<<13; seed^=seed>>7; seed^=seed<<17;
    return seed;
}

static void host_path(const char *path,char *out,size_t size)
{
    /* "B:\DIR\NAME" -> CARD/B/DIR/NAME */
    size_t n=(size_t)snprintf(out,size,"%s/%c",card,path[0]);
    for (const char *p=path+2;*p && n+1<size;++p) out[n++]=*p=='\\' ? '/' : *p;
    out[n]=0;
}

static int in_dcim(const char *path) { return strstr(path,"\\DCIM\\")!=0; }

static void power_loss(void)
{
    /* Data not yet on the card is lost: each file open for writing keeps a random prefix. */
    for (int i=0;i<HANDLES;++i) {
        if (!handles[i].f || !handles[i].writable) continue;
        fflush(handles[i].f);
        unsigned long long keep=handles[i].written ? next_random()%(handles[i].written+1) : 0;
        if (ftruncate(fileno(handles[i].f),(off_t)keep)) perror("ftruncate");
        fprintf(stdout,"power_loss: %s cut at %llu of %llu bytes\n",handles[i].path,keep,handles[i].written);
    }
    printf("status=power ops=%llu polls=%llu violations=%llu\n",ops,polls,violations);
    fflush(stdout);
    _exit(75);
}

/* Count one card operation and decide its fault: 0 = none, else K_*. */
static int card_op(const char *kind,const char *target,unsigned long long bytes)
{
    ++ops;
    if (trace) fprintf(trace,"%llu %s %s %llu %u\n",ops,kind,target ? target : "-",bytes,last_percent);
    if (ops>200000000ull) { fprintf(stderr,"HANG: operation limit\n"); printf("status=hang\n"); _exit(76); }
    if (removed) return K_REMOVE;
    if (ops!=fault_at) return K_NONE;
    if (fault_kind==K_POWER) power_loss();
    if (fault_kind==K_REMOVE) removed=1;
    return fault_kind;
}

static const char *handle_target(u32 h) { return h<HANDLES && handles[h].f ? handles[h].path : "?"; }

static int open_handle(const char *path,const char *mode,int writable)
{
    for (int i=1;i<HANDLES;++i) if (!handles[i].f) {
        char host[512];
        host_path(path,host,sizeof host);
        handles[i].f=fopen(host,mode);
        if (!handles[i].f) return -1;
        snprintf(handles[i].path,sizeof handles[i].path,"%s",path);
        handles[i].writable=writable;
        handles[i].written=0;
        return i;
    }
    return -1;
}

static void close_handle(u32 h) { if (h<HANDLES && handles[h].f) { fclose(handles[h].f); handles[h].f=0; } }

/* Writes with the free space limit. Returns the bytes stored. */
static unsigned long long store(u32 h,const void *data,unsigned long long bytes)
{
    unsigned long long n=bytes<=free_bytes ? bytes : free_bytes;
    n=fwrite(data,1,(size_t)n,handles[h].f);
    free_bytes-=n;
    handles[h].written+=n;
    return n;
}

/* --- nx_* card file calls (sdk/core/nef_file.c, sdk/storage/card_read.h) --- */
static char init_paths[HANDLES][128];
static unsigned init_next;
static void st_init(u32 *file,const char *path)
{
    /* file[9] names the path slot; the native call fills a 10-word handle. */
    unsigned slot=init_next++%HANDLES;
    snprintf(init_paths[slot],sizeof init_paths[slot],"%s",path);
    file[9]=slot;
}
static u32 st_open(u32 *file,u32 mode,u32 flags)
{
    (void)flags;
    const char *path=init_paths[file[9]%HANDLES];
    int f=card_op(mode==2 ? "open_rw" : "open",path,0);
    if (mode!=0 && in_dcim(path)) ++violations;
    if (f) return 1;
    int h=open_handle(path,mode==2 ? "r+b" : "rb",mode!=0);
    if (h<0) return 1;
    fseek(handles[h].f,0,SEEK_END);
    file[0]=(u32)h; file[6]=(u32)ftell(handles[h].f); file[7]=0;
    fseek(handles[h].f,0,SEEK_SET);
    return FS_OK;
}
static u32 st_close(u32 *file)
{
    int f=card_op("close",handle_target(file[0]),0);
    close_handle(file[0]);   /* the handle is released even when the close reports an error */
    file[0]=0;
    return f ? 1 : FS_OK;
}
static int st_seek(u32 *file,u32 off,u32 whence,u32 *pos)
{
    (void)whence;
    if (card_op("seek",handle_target(file[0]),off)) return 0;
    if (file[0]>=HANDLES || !handles[file[0]].f || fseek(handles[file[0]].f,off,SEEK_SET)) return 0;
    *pos=off;
    return 1;
}
static u32 st_read(u32 *file,const void *request,u32 bytes,u32 *actual)
{
    const struct request *r=request;
    int f=card_op("read",handle_target(file[0]),bytes);
    *actual=0;
    if (f==K_ERROR || f==K_REMOVE) return OP_ERROR;
    if (file[0]>=HANDLES || !handles[file[0]].f) return OP_ERROR;
    u32 want=f==K_SHORT ? bytes/2 : bytes;
    *actual=(u32)fread(r->buffer,1,want,handles[file[0]].f);
    return FS_OK;
}
static u32 st_fwrite(u32 *file,const void *request,u32 bytes,u32 *actual)
{
    const struct request *r=request;
    const char *target=handle_target(file[0]);
    int f=card_op("write_at",target,bytes);
    if (in_dcim(target)) ++violations;
    *actual=0;
    if (f==K_ERROR || f==K_REMOVE) return OP_ERROR;
    if (file[0]>=HANDLES || !handles[file[0]].f || !handles[file[0]].writable) return OP_ERROR;
    u32 want=f==K_SHORT ? bytes/2 : bytes;
    *actual=(u32)store(file[0],r->buffer,want);
    return *actual==want || full_short ? FS_OK : OP_ERROR;
}

/* --- output file calls (create 0x105beb2b, write 0x105bea79, close 0x105be9dd,
 *     rename 0x105beb5b, delete 0x105beb81, directory lookup 0x105bedc5, mkdir 0x105bec39) --- */
static int st_create(const char *path,u32 mode)
{
    (void)mode;
    if (in_dcim(path)) ++violations;
    if (card_op("create",path,0)) return -1;
    /* Assumed: create truncates an existing file (the glue never creates over one). */
    return open_handle(path,"w+b",1);
}
static u32 st_write(int file,const void *request,u32 chunk,u32 *actual)
{
    const struct request *r=request;
    const char *target=handle_target((u32)file);
    int f=card_op("write",target,chunk);
    if (in_dcim(target)) ++violations;
    *actual=0;
    if (f==K_ERROR || f==K_REMOVE) return 1;
    if (file<=0 || file>=HANDLES || !handles[file].f) return 1;
    u32 want=f==K_SHORT ? chunk/2 : chunk;
    *actual=(u32)store((u32)file,r->buffer,want);
    return *actual==want || full_short ? 0 : 1;
}
static u32 st_fclose(int file)
{
    int f=card_op("close_out",handle_target((u32)file),0);
    close_handle((u32)file);
    return f ? 1 : 0;
}
static u32 st_rename(const char *from,const char *to)
{
    if (in_dcim(from) || in_dcim(to)) ++violations;
    if (card_op("rename",from,0)) return 1;
    char a[512],b[512];
    struct stat st;
    host_path(from,a,sizeof a);
    host_path(to,b,sizeof b);
    if (stat(b,&st)==0) return 1;   /* FAT rename does not replace an existing name */
    return rename(a,b) ? 1 : 0;
}
static u32 st_delete(const char *path)
{
    if (in_dcim(path)) ++violations;
    if (card_op("delete",path,0)) return 1;
    char a[512];
    host_path(path,a,sizeof a);
    return unlink(a) ? 1 : 0;
}
static int st_lookup(const char *dir)
{
    if (card_op("lookup",dir,0)) return 1;
    char a[512];
    struct stat st;
    host_path(dir,a,sizeof a);
    return stat(a,&st)==0 && S_ISDIR(st.st_mode) ? 0 : 1;
}
static int st_mkdir(const char *dir,u32 mode)
{
    (void)mode;
    if (card_op("mkdir",dir,0)) return 1;
    char a[512];
    host_path(dir,a,sizeof a);
    return mkdir(a,0755) ? 1 : 0;
}

/* --- memory, cache, time, image catalogue --- */
static void st_zero(void *p,u32 n){ memset(p,0,n); }
static void st_noop2(void *p,u32 n){ (void)p;(void)n; }
static void st_clean(const void *p,u32 n){ (void)p;(void)n; }
static void *st_alloc(u32 n,u32 pool)
{
    if (pool==1u && getenv("HARNESS_POOL1_FAIL")) return 0;
    return malloc(n);
}
static void st_free(void *p){ free(p); }
static void st_sleep(u32 n){ (void)n; }
/* The camera compares elapsed time. Process CPU time counts the work
 * of concurrent helpers twice and would bias both scheduling trials. */
static u32 st_tick(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (u32)t.tv_sec*1000u+(u32)(t.tv_nsec/1000000);
}
static int st_pool(u32 id,u32 *info)
{
    const char *space=getenv(id==2u ? "HARNESS_POOL1_FREE" : "HARNESS_POOL_FREE");
    if (!space) return 1;
    info[0]=info[1]=0;
    info[2]=info[3]=(u32)strtoul(space,0,0);
    return 0;
}
static void *st_image(u32 id){ return (void *)(uintptr_t)(id+1); }
static const char *st_path(void *image){
    static char p[64]; snprintf(p,sizeof p,"B:\\DCIM\\100NZ7_2\\DSC_%04u.NEF",(unsigned)(uintptr_t)image); return p; }
static void st_release(void *image){ (void)image; }

static void *output_call(unsigned long a)
{
    if (a==0x1034f9edu) return (void *)st_clean;
    return harness_call(a);
}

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
    case 0x105be9ddu: return (void *)st_fclose;
    case 0x105beb5bu: return (void *)st_rename;
    case 0x105beb81u: return (void *)st_delete;
    case 0x105bedc5u: return (void *)st_lookup;
    case 0x105bec39u: return (void *)st_mkdir;
    }
    fprintf(stderr,"unstubbed firmware call %#lx\n",a); abort();
}
unsigned harness_word(unsigned long a)
{
    if (a==0xb1f7cbacul+20ul && getenv("HARNESS_POOL1_FREE")) return 2u;
    return a==0xb1f7cbacul && getenv("HARNESS_POOL_FREE") ? 1u : 0u;
}

static int stop(void)
{
    ++polls;
    return (cancel_at && polls>=cancel_at) || (cancel_percent && last_percent>=cancel_percent);
}
static void progress(unsigned p) { last_percent=p; }
static void watchdog(int sig) { (void)sig; static const char m[]="\nHANG: watchdog\nstatus=hang\n"; write(1,m,sizeof m-1); _exit(76); }

static unsigned long long env_u64(const char *name,unsigned long long fallback)
{
    const char *e=getenv(name);
    return e && *e ? strtoull(e,0,0) : fallback;
}

static _Alignas(64) ps_assist queue;
static unsigned finished,assisted;

static void *assist_worker(void *unused)
{
    (void)unused;
    unsigned delay=(unsigned)env_u64("HARNESS_POLL_US",100);
    while (!__atomic_load_n(&finished,__ATOMIC_ACQUIRE)) {
        assisted+=ps_assist_try(&queue);
        if (delay) usleep(delay);
    }
    return 0;
}

int main(int argc,char **argv)
{
    if (argc!=4) { fprintf(stderr,"usage: card_sim fast|adaptive|tif|nefx|jpeg|dng FRAMES CARD\n"); return 2; }
    static const char *const names[]={"tif","nefx","jpeg","dng","fast","adaptive"};
    unsigned format=0;
    for (unsigned i=0;i<6;++i) if (!strcmp(argv[1],names[i])) format=MERGE_TIFF+i;
    unsigned frames=(unsigned)atoi(argv[2]);
    card=argv[3];
    if (!format || frames<1 || frames>PIXEL_MAX_SHOTS) { fprintf(stderr,"bad arguments\n"); return 2; }
    fault_at=env_u64("FAULT_AT",0);
    const char *kind=getenv("FAULT_KIND");
    fault_kind=!kind ? K_NONE : !strcmp(kind,"error") ? K_ERROR : !strcmp(kind,"short") ? K_SHORT :
               !strcmp(kind,"remove") ? K_REMOVE : !strcmp(kind,"power") ? K_POWER : K_NONE;
    free_bytes=env_u64("FAULT_FREE",~0ull);
    full_short=getenv("FAULT_FULL") && !strcmp(getenv("FAULT_FULL"),"short");
    cancel_at=env_u64("FAULT_CANCEL",0);
    cancel_percent=(unsigned)env_u64("FAULT_CANCEL_PERCENT",0);
    seed^=env_u64("FAULT_SEED",1)*0x2545f4914f6cdd1dull;
    if (getenv("FAULT_TRACE")) trace=fopen(getenv("FAULT_TRACE"),"w");
    signal(SIGALRM,watchdog);
    alarm((unsigned)env_u64("FAULT_TIMEOUT",600));

    z72_u32 ids[PIXEL_MAX_SHOTS];
    for (unsigned i=0;i<frames;++i) ids[i]=i+1;
    unsigned ca=99,used=99;
    pthread_t worker;
    int helper=env_u64("HARNESS_HELPER",0)!=0;
    if (helper && pthread_create(&worker,0,assist_worker,0)) return 2;
    unsigned st=merge_write_image(ids,frames,stop,&ca,&used,format,progress,
                                  getenv("HARNESS_HELPER") ? &queue : 0);
    if (ps_assist_state(&queue)>=PS_READY) abort();
#ifdef HARNESS_DUAL
    dual_finish();
#endif
    if (helper) {
        __atomic_store_n(&finished,1,__ATOMIC_RELEASE);
        pthread_join(worker,0);
    }
    unsigned leaked=0;
    for (int i=0;i<HANDLES;++i) if (handles[i].f) { ++leaked; fprintf(stderr,"leaked handle %s\n",handles[i].path); }
    printf("status=%#x ca=%u used=%u/%u ops=%llu polls=%llu violations=%llu open_handles=%u assisted=%u\n",
           st,ca,used,frames,ops,polls,violations,leaked,assisted);
    if (trace) fclose(trace);
    return violations || leaked ? 3 : 0;
}
void __aeabi_memcpy4(void *d,const void *s,unsigned n){ memcpy(d,s,n); }
