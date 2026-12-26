/* SPDX-License-Identifier: MIT */
/* Post-capture Exif LensMake completion for a closed NEF.
 *
 * Method: the append-and-repoint scheme of pixel_nef_tag()
 * (plugins/pixel_shift/nef.c). The current Exif IFD is copied with the
 * filled LensMake entry, the copy and its new value are appended at end of
 * file, the file is closed and reopened, and
 * only then is the 4-byte ExifIFD pointer (IFD0 tag 0x8769) rewritten. Every
 * other Exif entry keeps pointing to its original bytes, including the Nikon
 * MakerNote, whose offsets are relative to its own TIFF header. An interrupted
 * append leaves the old pointer, so the file reads as before. */
#include "lens_exif.h"
#include "nef_file.h"
#include "card_read.h"
#include "lens_names.h"

enum {
    LX_MAKE=0xa433, LX_MODEL=0xa434, LX_EXIF=0x8769, LX_MODEL_TAG=0x110,
    LX_ASCII=2, LX_LONG=4, LX_TEXT=96, LX_OUT=NX_SCAN_BYTES+128
};

/* Reads invalidate whole cache lines, so every read target is 64-byte aligned
 * and sized in whole lines. Only the plugin worker (or the host harness) runs this. */
static _Alignas(64) unsigned char lx_scan[LX_OUT]; /* also verifies the complete append */
static _Alignas(64) unsigned char lx_text[128];
static _Alignas(64) unsigned char lx_word[64];
static _Alignas(64) unsigned char lx_out[LX_OUT];

static unsigned lx_length(const char *s)
{
    unsigned n=0;
    while (s[n]) ++n;
    return n;
}

static int lx_space(unsigned char c) { return c==' ' || c=='\t'; }

/* Read an ASCII entry into lx_text, NUL-terminated, trailing whitespace removed.
 * Returns the text length, or -1 when the entry is not readable ASCII. */
static int lx_read_text(z72_u32 *file,const unsigned char *entry)
{
    if (!entry || nx_u16(entry+2)!=LX_ASCII) return -1;
    z72_u32 count=nx_u32(entry+4),bytes=count<LX_TEXT ? count : LX_TEXT;
    if (count<=4) {
        for (unsigned i=0;i<bytes;++i) lx_text[i]=entry[8+i];
    } else {
        z72_u32 at=nx_u32(entry+8);
        if (at<8 || at>file[6] || bytes>file[6]-at || !nx_read(file,at,lx_text,bytes)) return -1;
    }
    unsigned n=0;
    while (n<bytes && lx_text[n]) ++n;
    if (n==bytes && count>bytes) return -1;
    while (n && lx_space(lx_text[n-1])) --n;
    lx_text[n]=0;
    return (int)n;
}

static unsigned char lx_fold(unsigned char c) { return c>='A' && c<='Z' ? (unsigned char)(c+32u) : c; }

const char *lens_exif_brand(const unsigned char *text)
{
    while (lx_space(*text)) ++text;
    for (unsigned i=0;i<sizeof(lens_exif_brands)/sizeof(lens_exif_brands[0]);++i) {
        const char *prefix=lens_exif_brands[i].prefix;
        unsigned n=0;
        while (prefix[n] && lx_fold(text[n])==lx_fold((unsigned char)prefix[n])) ++n;
        /* Require a token boundary so e.g. "SigmaX" cannot match "Sigma". */
        if (!prefix[n] && (!text[n] || lx_space(text[n]))) return lens_exif_brands[i].make;
    }
    return 0;
}

static void lx_set(unsigned char *ifd,unsigned tag,unsigned kind,z72_u32 count,z72_u32 value)
{
    unsigned char *entry=nx_entry(ifd,tag);
    if (!entry) {
        nx_insert_typed(ifd,tag,kind,count,value);
        return;
    }
    nx_put(entry+2,kind,2);
    nx_put(entry+4,count,4);
    nx_put(entry+8,value,4);
}

/* Store an ASCII value: inline when it fits in four bytes, else at *cursor.
 * Returns 0 when the value would not fit in lx_out. */
static int lx_text_entry(unsigned char *ifd,unsigned tag,const char *s,z72_u32 base,z72_u32 *cursor)
{
    z72_u32 count=lx_length(s)+1;
    if (count<=4) {
        lx_set(ifd,tag,LX_ASCII,count,0);
        unsigned char *entry=nx_entry(ifd,tag);
        for (unsigned i=0;i<count;++i) entry[8+i]=(unsigned char)s[i];
        return 1;
    }
    if (count>LX_TEXT || *cursor+count+1u>LX_OUT) return 0;
    lx_set(ifd,tag,LX_ASCII,count,base+*cursor);
    for (unsigned i=0;i<count;++i) lx_out[*cursor+i]=(unsigned char)s[i];
    *cursor+=count+(count&1u); /* TIFF value offsets are word aligned. */
    return 1;
}
/* Allow alignment of the directory and a word followed by the longest supported ASCII value. */
_Static_assert(LX_OUT>=3+NX_SCAN_BYTES+3+LX_TEXT+1,"lx_out holds the largest appended block");

struct lx_plan {
    z72_u32 end,exif,pointer,offset,total,entries;
};

/* Read pass (read-only handle). Builds the appended block in lx_out. */
static enum lens_exif_result lx_prepare(z72_u32 *file,struct lx_plan *plan)
{
    z72_u32 size=file[6];
    if (file[7] || size<NX_SCAN_BYTES || size>0x7ff00000u ||
        !nx_read(file,0,lx_word,8) || nx_u32(lx_word)!=0x002a4949u) return LENS_EXIF_LAYOUT;
    z72_u32 root=nx_u32(lx_word+4);
    if (root<8 || !nx_directory(lx_scan,file,root)) return LENS_EXIF_LAYOUT;
    unsigned char *model=nx_entry(lx_scan,LX_MODEL_TAG),*exif=nx_entry(lx_scan,LX_EXIF);
    if (!nx_match(model,LX_ASCII,12) || !nx_match(exif,LX_LONG,1)) return LENS_EXIF_LAYOUT;
    plan->pointer=root+(z72_u32)(exif-lx_scan)+8;
    /* The commit is one 4-byte write. Inside one 512-byte sector it is one sector write for
     * the file system; across a boundary a power loss could keep half of the new pointer. */
    if ((plan->pointer&511u)>508u) return LENS_EXIF_LAYOUT;
    plan->exif=nx_u32(exif+8);
    z72_u32 model_at=nx_u32(model+8);
    if (model_at>size-12 || !nx_read(file,model_at,lx_word,12) ||
        !nx_equal(lx_word,(const unsigned char *)"NIKON Z 7_2",12) ||
        plan->exif<8 || !nx_directory(lx_scan,file,plan->exif)) return LENS_EXIF_LAYOUT;

    const unsigned char *make=nx_entry(lx_scan,LX_MAKE);
    if (make) {
        int n=lx_read_text(file,make);
        if (n<0) return LENS_EXIF_LAYOUT;
        if (n) return LENS_EXIF_CURRENT;
    }
    if (lx_read_text(file,nx_entry(lx_scan,LX_MODEL))<=0) return LENS_EXIF_OTHER;
    const char *brand=lens_exif_brand(lx_text);
    if (!brand) return LENS_EXIF_OTHER;

    unsigned count=nx_u16(lx_scan);
    unsigned inserts=!make;
    z72_u32 next=nx_u32(lx_scan+2+NX_ENTRY*count);
    /* The new directory must still fit nx_directory on subsequent reads. */
    if (next>=size || 6+NX_ENTRY*(count+inserts)>NX_SCAN_BYTES) return LENS_EXIF_LAYOUT;
    /* Word-align the appended IFD. */
    z72_u32 pad=(4u-(size&3u))&3u,ifd_at=pad;
    plan->end=size;
    plan->offset=size+pad;
    plan->entries=count+inserts;
    for (unsigned i=0;i<LX_OUT;++i) lx_out[i]=0;
    unsigned char *ifd=lx_out+ifd_at;
    for (unsigned i=0;i<2+NX_ENTRY*count;++i) ifd[i]=lx_scan[i];
    /* ifd_at makes the IFD's file offset a multiple of four; keep data aligned to the file. */
    z72_u32 cursor=ifd_at+((6+NX_ENTRY*plan->entries+3u)&~3u);
    z72_u32 base=plan->end; /* File offset of lx_out[0]. */
    if (!lx_text_entry(ifd,LX_MAKE,brand,base,&cursor)) return LENS_EXIF_LAYOUT;
    if (nx_u16(ifd)!=plan->entries) return LENS_EXIF_LAYOUT;
    nx_put(ifd+2+NX_ENTRY*plan->entries,next,4);
    plan->total=cursor;
    return LENS_EXIF_WRITTEN;
}

static int lx_pointer_is(z72_u32 *file,z72_u32 at,z72_u32 value)
{
    return nx_read(file,at,lx_word,4) && nx_u32(lx_word)==value;
}

static int lx_pointer_write(z72_u32 *file,z72_u32 at,z72_u32 value)
{
    nx_put(lx_word,value,4);
    return nx_write(file,at,lx_word,4);
}

enum lens_exif_result lens_exif_rewrite(const char *path,int (*stop)(void))
{
    z72_u32 file[10];
    struct lx_plan plan;
    /* Skip populated brands and unrecognized models using a read-only handle. */
    if (!card_open(file,path)) return LENS_EXIF_OPEN;
    enum lens_exif_result result=lx_prepare(file,&plan);
    if (!card_close(file) && result==LENS_EXIF_WRITTEN) return LENS_EXIF_OPEN;
    if (result!=LENS_EXIF_WRITTEN) return result;
    for (unsigned i=0;i<10;++i) file[i]=0;
    if (!nx_open(file,path)) return LENS_EXIF_OPEN;
    result=LENS_EXIF_CHANGED;
    if (!file[7] && file[6]==plan.end && lx_pointer_is(file,plan.pointer,plan.exif)) {
        /* Opening and reading the file can take time. Check for power-off immediately
         * before touching the last sector, which can contain raw samples. */
        if (stop && stop()) result=LENS_EXIF_STOPPED;
        else result=nx_write(file,plan.end,lx_out,plan.total) ? LENS_EXIF_WRITTEN : LENS_EXIF_APPEND;
    }
    /* Close before changing the pointer and confirm the physical extent. */
    if (!nx_close(file) && result==LENS_EXIF_WRITTEN) result=LENS_EXIF_APPEND;
    if (result!=LENS_EXIF_WRITTEN) return result;

    for (unsigned i=0;i<10;++i) file[i]=0;
    if (!nx_open(file,path)) return LENS_EXIF_REOPEN;
    result=LENS_EXIF_REOPEN;
    /* Verify the appended directory and brand before publishing the copy. */
    if (!file[7] && file[6]==plan.end+plan.total && lx_pointer_is(file,plan.pointer,plan.exif) &&
        nx_read(file,plan.end,lx_scan,plan.total) && nx_equal(lx_scan,lx_out,plan.total)) {
        result=LENS_EXIF_COMMIT;
        /* The pointer write rewrites the file's first sector (TIFF header and IFD0): a sector
         * lost there makes the NEF unreadable, so it is not started during power-off. */
        if (stop && stop()) result=LENS_EXIF_STOPPED;
        else if (lx_pointer_write(file,plan.pointer,plan.offset) && lx_pointer_is(file,plan.pointer,plan.offset))
            result=LENS_EXIF_WRITTEN;
        else lx_pointer_write(file,plan.pointer,plan.exif);
    }
    if (!nx_close(file) && result==LENS_EXIF_WRITTEN) result=LENS_EXIF_COMMIT;
    return result;
}
