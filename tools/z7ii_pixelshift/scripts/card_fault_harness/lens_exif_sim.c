/* SPDX-License-Identifier: MIT */
/* Power-loss and malformed-file harness for plugins/lens_exif/rewrite.c. Not camera code.
 * rewrite.c and sdk/core/nef_file.c are compiled unchanged; their firmware CALL macros
 * resolve through harness_call() to an in-memory card file below.
 *
 * Usage:
 *   lens_exif_sim power NEF
 *     NEF needs a recognized brand in LensModel and an empty or missing LensMake.
 *     First the rewrite's stop poll (power-off) is raised before each write: nothing may be
 *     committed. Then, for every write of a clean rewrite and every cut model, power is
 *     lost during that write; the file left on the card is classified and the rewrite is
 *     run again on it (the next power-on). Cut models:
 *       before   nothing of the write reaches the card
 *       half     the first half of the bytes reaches the card
 *       after    every byte reaches the card, the call never returns
 *       oldsize  as after, but the directory entry keeps the old file size (append lost)
 *       sector   every 512-byte sector the write touches is left erased (0xff): the worst
 *                case of a card that loses a sector being programmed
 *     A line is "ok" when the file reads with the old or the new tags and the next rewrite
 *     succeeds, "RISK" when only a cut model that is not sector-atomic (half, sector) damages
 *     the file, and "FAIL" when any byte outside the written sectors changes, the raw data
 *     changes, or a sector-atomic cut (before, after, oldsize) leaves a damaged file.
 *     LX_DUMP_DIR=dir writes every damaged file there (85 MB each) for LibRaw / exiftool.
 *   lens_exif_sim fuzz NEF [ITERATIONS [SEED]]   (default 2000 iterations, seed 1;
 *     inputs that fail a check are saved as fuzz_fail_N.bin in the current directory)
 *     Mutates the IFD0/Exif region (counts, types, offsets, tag ids, next pointers, size)
 *     of the first MiB of NEF and runs the rewrite on each mutant (build with ASan/UBSan).
 *     Checks: no access outside the file, no byte below the old size changes except the
 *     4-byte Exif pointer in IFD0, and a "written" result reads back through the new pointer.
 * Exit status 0 when every check holds. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "harness.h"
#include "nef_file.h"
#include "lens_exif.h"
#include "lens_names.h"

typedef unsigned u32;
struct request { u32 kind; void *buffer; u32 capacity; };
#define FS_OK 0x043a0080u
enum { SECTOR=512 };

static unsigned char *disk;
static size_t disk_size,disk_capacity;
static int is_open,open_rw;
static size_t position;
static unsigned writes,cut_at,cut_model,bad_access,stop_after,stop_polls;
/* The rewrite's stop poll (power-off on the camera): stop from the stop_after-th poll on. */
static int stop_poll(void) { return ++stop_polls>=stop_after; }
static jmp_buf power_off;
enum { CUT_BEFORE, CUT_HALF, CUT_AFTER, CUT_OLDSIZE, CUT_SECTOR, CUT_MODELS };
static const char *const cut_names[CUT_MODELS]={"before","half","after","oldsize","sector"};

static void reserve(size_t bytes)
{
    if (bytes<=disk_capacity) return;
    size_t cap=bytes+(bytes>>3)+4096;
    disk=realloc(disk,cap);
    if (!disk) { perror("realloc"); exit(2); }
    disk_capacity=cap;
}

static void st_cache(void *p,u32 n) { (void)p; (void)n; }
static void st_init(u32 *file,const char *path) { (void)path; file[8]=1; }
static u32 st_open(u32 *file,u32 mode,u32 flags)
{
    (void)flags;
    if (is_open) return 1;
    is_open=1; open_rw=mode==2; position=0;
    file[0]=1; file[6]=(u32)disk_size; file[7]=0;
    return FS_OK;
}
static u32 st_close(u32 *file) { (void)file; is_open=0; return FS_OK; }
static int st_seek(u32 *file,u32 offset,u32 whence,u32 *out)
{
    (void)file; (void)whence;
    if (!is_open) return 0;
    if (offset>disk_size) { ++bad_access; return 0; }   /* the rewrite never seeks past EOF */
    position=offset; *out=offset;
    return 1;
}
static u32 st_read(u32 *file,const void *request,u32 bytes,u32 *actual)
{
    const struct request *r=request;
    (void)file;
    if (!is_open) return 1;
    size_t n=position<disk_size ? disk_size-position : 0;
    if (n>bytes) n=bytes;
    if (n<bytes) ++bad_access;   /* every read of the rewrite is bounds-checked first */
    memcpy(r->buffer,disk+position,n);
    position+=n; *actual=(u32)n;
    return FS_OK;
}
static void put(size_t at,const void *data,size_t n)
{
    reserve(at+n);
    if (at>disk_size) memset(disk+disk_size,0,at-disk_size);
    memcpy(disk+at,data,n);
    if (at+n>disk_size) disk_size=at+n;
}
static u32 st_write(u32 *file,const void *request,u32 bytes,u32 *actual)
{
    const struct request *r=request;
    (void)file;
    if (!is_open || !open_rw) return 1;
    if (++writes==cut_at) {
        size_t old_size=disk_size;
        switch (cut_model) {
        case CUT_BEFORE: break;
        case CUT_HALF: put(position,r->buffer,bytes/2); break;
        case CUT_AFTER: put(position,r->buffer,bytes); break;
        case CUT_OLDSIZE: put(position,r->buffer,bytes); disk_size=old_size; break;
        case CUT_SECTOR: {
            size_t first=position/SECTOR*SECTOR,last=(position+bytes+SECTOR-1)/SECTOR*SECTOR;
            reserve(last);
            if (last>disk_size) { memset(disk+disk_size,0,last-disk_size); disk_size=position+bytes; }
            memset(disk+first,0xff,(last<disk_size ? last : disk_size)-first);
            break;
        }
        }
        longjmp(power_off,1);
    }
    put(position,r->buffer,bytes);
    position+=bytes; *actual=bytes;
    return FS_OK;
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

static const char *const names[LENS_EXIF_RESULTS]={
    "written","current","other","layout","open","changed","append","reopen","commit","stopped","memory"
};
static const char *const card_path="B:\\DCIM\\100NZ7_2\\DSC_0001.NEF";

static unsigned u16at(const unsigned char *b,size_t size,size_t at) { return at+2<=size ? nx_u16(b+at) : 0; }
static u32 u32at(const unsigned char *b,size_t size,size_t at) { return at+4<=size ? nx_u32(b+at) : 0; }

/* Exif IFD offset from IFD0 tag 0x8769, or 0. */
static u32 exif_pointer(const unsigned char *b,size_t size,size_t *where)
{
    u32 root=u32at(b,size,4);
    unsigned n=u16at(b,size,root);
    for (unsigned i=0;i<n && i<512;++i) {
        size_t e=root+2+12u*i;
        if (e+12>size) return 0;
        if (u16at(b,size,e)==0x8769) { if (where) *where=e+8; return u32at(b,size,e+8); }
    }
    return 0;
}

/* LensMake text through the Exif IFD at exif, or "" when missing or unreadable. */
static void lens_make(const unsigned char *b,size_t size,u32 exif,char *out,size_t cap)
{
    out[0]=0;
    if (exif<8 || exif+2>size) return;
    unsigned n=u16at(b,size,exif);
    if (exif+2+12ull*n+4>size || n>1000) return;
    for (unsigned i=0;i<n;++i) {
        size_t e=exif+2+12u*i;
        if (u16at(b,size,e)!=0xa433 || u16at(b,size,e+2)!=2) continue;
        u32 count=u32at(b,size,e+4),at=count<=4 ? (u32)(e+8) : u32at(b,size,e+8);
        if (count>=cap || at+(size_t)count>size) return;
        memcpy(out,b+at,count); out[count]=0;
        return;
    }
}

/* nx_find_note on the current disk: the MakerNote / raw locator of pixel_shift and pixel_merge. */
static int note_ok(void)
{
    static _Alignas(64) unsigned char scan[NX_SCAN_BYTES];
    z72_u32 file[10]={0},where=0,bytes=0,root=0;
    int packed=0;
    if (!nx_open(file,card_path)) return 0;
    z72_u32 found=nx_find_note(scan,file,&where,&bytes,&root,&packed);
    nx_close(file);
    return found!=0;
}

static enum lens_exif_result run_rewrite(void)
{
    is_open=0;
    return lens_exif_rewrite(card_path,stop_after ? stop_poll : 0);
}

static int power_mode(const char *path)
{
    FILE *f=fopen(path,"rb");
    if (!f) { perror(path); return 2; }
    fseek(f,0,SEEK_END); size_t size=(size_t)ftell(f); fseek(f,0,SEEK_SET);
    unsigned char *original=malloc(size);
    if (!original || fread(original,1,size,f)!=size) { perror("read"); return 2; }
    fclose(f);

    /* Clean run: number of writes and the result to expect. */
    reserve(size); memcpy(disk,original,size); disk_size=size; writes=0; cut_at=0;
    enum lens_exif_result clean=run_rewrite();
    unsigned total=writes;
    size_t pointer_at=0; u32 old_exif=exif_pointer(original,size,&pointer_at);
    u32 new_exif=exif_pointer(disk,disk_size,0);
    char want_brand[128]; lens_make(disk,disk_size,new_exif,want_brand,sizeof want_brand);
    char old_brand[128]; lens_make(original,size,old_exif,old_brand,sizeof old_brand);
    printf("clean: result=%s writes=%u size %zu -> %zu, Exif pointer at %zu (sector %zu): %u -> %u, LensMake '%s' -> '%s'\n",
           names[clean],total,size,disk_size,pointer_at,pointer_at/SECTOR,old_exif,new_exif,old_brand,want_brand);
    if (clean!=LENS_EXIF_WRITTEN) { printf("FAIL: the clean run must write\n"); return 1; }

    unsigned failures=0,risks=0;
    /* Power-off signalled before the append (poll 1) and before the pointer write (poll 2). */
    for (stop_after=1;stop_after<=2;++stop_after) {
        reserve(size); memcpy(disk,original,size); disk_size=size; writes=0; stop_polls=0;
        enum lens_exif_result r=run_rewrite();
        int same=disk_size>=size && !memcmp(disk,original,size);
        int ok=r==LENS_EXIF_STOPPED && same && writes==stop_after-1u;
        failures+=!ok;
        printf("%s power-off at stop poll %u: result=%s, writes %u, bytes below old EOF %s, size %zu\n",
               ok ? "ok  " : "FAIL",stop_after,names[r],writes,same ? "unchanged" : "CHANGED",disk_size);
    }
    stop_after=0;
    for (unsigned k=1;k<=total;++k) {
        for (unsigned m=0;m<CUT_MODELS;++m) {
            reserve(size); memcpy(disk,original,size); disk_size=size;
            writes=0; cut_at=k; cut_model=m; bad_access=0;
            enum lens_exif_result result=LENS_EXIF_RESULTS;
            if (!setjmp(power_off)) result=run_rewrite();
            cut_at=0; is_open=0;
            /* What the next power-on finds. */
            size_t changed_low=0,changed=0;
            for (size_t i=0;i<size && i<disk_size;++i) if (disk[i]!=original[i]) { if (!changed++) changed_low=i; }
            /* Bytes that may change: the pointer; with a sector-granular cut also the rest of
             * its sector and the old last sector, which an append rewrites when the old size is
             * not a multiple of 512 (the raw strip ends there: last sensor row, masked border). */
            size_t tail=size/SECTOR*SECTOR,psector=pointer_at/SECTOR*SECTOR;
            size_t changed_outside=0,changed_tail=0,changed_other=0;
            for (size_t i=0;i<size && i<disk_size;++i) {
                if (disk[i]==original[i] || (i>=pointer_at && i<pointer_at+4)) continue;
                ++changed_outside;
                if (i>=tail) ++changed_tail;
                else if (i<psector || i>=psector+SECTOR) ++changed_other;
            }
            u32 exif=exif_pointer(disk,disk_size,0);
            char brand[128]; lens_make(disk,disk_size,exif,brand,sizeof brand);
            int note=note_ok();
            /* Raw data below the old last sector. */
            int raw_same=disk_size>=size && !memcmp(disk+65536,original+65536,tail-65536);
            const char *state=!note && exif!=old_exif && exif!=new_exif && u32at(disk,disk_size,4)==u32at(original,size,4) ?
                "Exif pointer mixed (IFD0 and raw data intact; the MakerNote is no longer found)" :
                !note ? "IFD0 LOST (raw data intact, NEF parsers refuse the file)" :
                exif==old_exif && !strcmp(brand,old_brand) ? "old tags" :
                exif==new_exif && !strcmp(brand,want_brand) ? "new tags" : "other tags";
            const char *dump=getenv("LX_DUMP_DIR");
            if (dump && (!note || changed_tail)) {
                /* The file as the next power-on finds it, for LibRaw / exiftool checks. */
                char name[512]; snprintf(name,sizeof name,"%s/cut_w%u_%s.NEF",dump,k,cut_names[m]);
                FILE *o=fopen(name,"wb"); if (o) { fwrite(disk,1,disk_size,o); fclose(o); }
            }
            enum lens_exif_result retry=run_rewrite();
            u32 exif2=exif_pointer(disk,disk_size,0);
            char brand2[128]; lens_make(disk,disk_size,exif2,brand2,sizeof brand2);
            int recovered=note_ok() && !strcmp(brand2,want_brand);
            int atomic=m==CUT_BEFORE || m==CUT_AFTER || m==CUT_OLDSIZE;
            int bad=bad_access || !raw_same || changed_other ||
                (atomic && (changed_outside || !note || !recovered ||
                            ((exif!=old_exif || strcmp(brand,old_brand)) &&
                             (exif!=new_exif || strcmp(brand,want_brand)))));
            int risk=!bad && (!note || changed_tail || !recovered);
            failures+=(unsigned)bad;
            risks+=(unsigned)risk;
            printf("%s write %u/%u cut %-7s: %s; changed below old EOF %zu byte(s) from %zu (old last sector %zu, "
                   "pointer sector %zu); raw below the last sector %s; next power-on retry=%s -> %s\n",
                   bad ? "FAIL" : risk ? "RISK" : "ok  ",k,total,cut_names[m],state,changed,changed ? changed_low : 0,
                   changed_tail,changed_outside-changed_tail-changed_other,raw_same ? "same" : "CHANGED",names[retry],
                   recovered ? "new tags, file valid" : note_ok() ? "not recovered (file still parses)" : "not recovered");
            (void)result;
        }
    }
    printf("power: %u failure(s), %u risk(s) (cut models that can lose a sector)\n",failures,risks);
    free(original);
    return failures!=0;
}

static unsigned long long rng=88172645463325252ull;
static u32 rnd(void) { rng^=rng<<13; rng^=rng>>7; rng^=rng<<17; return (u32)rng; }

static void put32(unsigned char *b,size_t at,u32 v) { nx_put(b+at,v,4); }
static void put16(unsigned char *b,size_t at,u32 v) { nx_put(b+at,v,2); }

static int fuzz_mode(const char *path,unsigned iterations,unsigned seed)
{
    FILE *f=fopen(path,"rb");
    if (!f) { perror(path); return 2; }
    size_t base_size=1u<<20;
    unsigned char *base=malloc(base_size);
    base_size=fread(base,1,base_size,f);
    fclose(f);
    rng^=(unsigned long long)seed*0x9e3779b97f4a7c15ull;
    u32 root=nx_u32(base+4);
    size_t ptr_at=0; u32 exif=exif_pointer(base,base_size,&ptr_at);
    if (!exif) { printf("fuzz: no Exif IFD in %s\n",path); return 2; }
    unsigned root_n=nx_u16(base+root),exif_n=nx_u16(base+exif);
    unsigned counts[LENS_EXIF_RESULTS]={0},failures=0;
    unsigned char *mutant=malloc(base_size);
    for (unsigned it=0;it<iterations;++it) {
        memcpy(mutant,base,base_size);
        size_t size=base_size;
        unsigned edits=1+rnd()%4;
        for (unsigned e=0;e<edits;++e) {
            unsigned which=rnd()%14;
            size_t re=root+2+12u*(rnd()%(root_n+1)),xe=exif+2+12u*(rnd()%(exif_n+1));
            switch (which) {
            case 0: put16(mutant,root,rnd()%2 ? rnd()&0xffff : root_n+rnd()%8); break;   /* IFD0 count */
            case 1: put16(mutant,exif,rnd()%2 ? rnd()&0xffff : exif_n+rnd()%8); break;   /* Exif count */
            case 2: put32(mutant,ptr_at,rnd()%3 ? rnd()%(u32)(size+64) : rnd()); break;  /* Exif pointer */
            case 3: put16(mutant,xe+2,rnd()%14); break;                                  /* Exif entry type */
            case 4: put32(mutant,xe+4,rnd()%2 ? rnd() : rnd()%300); break;               /* Exif entry count */
            case 5: put32(mutant,xe+8,rnd()%2 ? rnd() : (u32)(size-rnd()%64)); break;    /* Exif value offset */
            case 6: put16(mutant,xe,rnd()%2 ? 0xa434+rnd()%3-1 : rnd()&0xffff); break;   /* Exif tag id */
            case 7: put16(mutant,re,rnd()&0xffff); break;                                /* IFD0 tag id */
            case 8: put32(mutant,re+8,rnd()); break;                                     /* IFD0 value */
            case 9: put32(mutant,exif+2+12u*exif_n,rnd()%2 ? rnd() : (u32)size-rnd()%8); break; /* next IFD */
            case 10: size=NX_SCAN_BYTES+rnd()%(u32)(base_size-NX_SCAN_BYTES); break;      /* truncated */
            case 11: size=base_size-rnd()%4; break;                                     /* odd size */
            case 12: mutant[rnd()%65536]^=(unsigned char)(1u<<(rnd()%8)); break;          /* bit flip */
            case 13: put32(mutant,4,rnd()%3 ? rnd()%4096 : rnd()); break;                 /* IFD0 offset */
            }
        }
        reserve(size+8192); memcpy(disk,mutant,size); disk_size=size;
        writes=0; cut_at=0; bad_access=0;
        enum lens_exif_result r=run_rewrite();
        ++counts[r];
        /* Bytes below the old size: only the 4-byte Exif pointer may change. */
        size_t diff=0,first=0;
        for (size_t i=0;i<size;++i) if (disk[i]!=mutant[i]) { if (!diff++) first=i; }
        int bad=bad_access!=0;
        if (r==LENS_EXIF_WRITTEN) {
            u32 ex=exif_pointer(disk,disk_size,0);
            char brand[128]; lens_make(disk,disk_size,ex,brand,sizeof brand);
            int known=0;
            for (unsigned i=0;i<sizeof lens_exif_brands/sizeof *lens_exif_brands;++i)
                if (!strcmp(brand,lens_exif_brands[i].make)) known=1;
            if (diff>4 || (diff && (first<8 || disk_size<=size)) || ex<size || !known) bad=1;
        } else if (diff || disk_size!=size) {
            /* Only the failure results that leave the pointer untouched are allowed here. */
            bad=1;
        }
        if (bad) {
            ++failures;
            if (failures<=10) {
                char name[64]; snprintf(name,sizeof name,"fuzz_fail_%u.bin",it);
                FILE *o=fopen(name,"wb"); if (o) { fwrite(mutant,1,size,o); fclose(o); }
                printf("FAIL iteration %u: result=%s diff=%zu first=%zu size %zu -> %zu bad_access=%u (input %s)\n",
                       it,names[r],diff,first,size,disk_size,bad_access,name);
            }
        }
    }
    printf("fuzz: %u iterations, seed %u:",iterations,seed);
    for (unsigned i=0;i<LENS_EXIF_RESULTS;++i) if (counts[i]) printf(" %s=%u",names[i],counts[i]);
    printf(", %u failure(s)\n",failures);
    free(mutant); free(base);
    return failures!=0;
}

int main(int argc,char **argv)
{
    if (argc>=3 && !strcmp(argv[1],"power")) return power_mode(argv[2]);
    if (argc>=3 && !strcmp(argv[1],"fuzz"))
        return fuzz_mode(argv[2],argc>3 ? (unsigned)atoi(argv[3]) : 2000,argc>4 ? (unsigned)atoi(argv[4]) : 1);
    fprintf(stderr,"usage: lens_exif_sim power NEF | fuzz NEF [ITERATIONS [SEED]]\n");
    return 2;
}
