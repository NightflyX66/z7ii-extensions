/* SPDX-License-Identifier: MIT */
#ifndef Z72_USER_PROFILE_CACHE_H
#define Z72_USER_PROFILE_CACHE_H

/* Private to user_settings.c. The individual CFGs remain authoritative.
 * Only one-word settings fit this version. Any other schema falls back to
 * the ordinary reader. Bit i means a saved value, distinct from inheritance. */
enum { CACHE_HEADER=2, CACHE_LIMIT=Z72_SETTINGS_RECORD_WORDS-CACHE_HEADER-1 };
static struct extension_settings_file packed=Z72_EXTENSION_SETTINGS(Z72_USER_CACHE_STEM,0x3155435au,0);
static u32 cache_hits,cache_built;
static struct {
    u32 stamps[CACHE_LIMIT],mask,entries;
    int failed,exists;
} listing;

u32 z72_user_cache_hits(void) { return cache_hits; }
u32 z72_user_cache_built(void) { return cache_built; }

/* Parse only unambiguous ASCII 8.3 entries. A long name and its alias must
 * agree if both are present. No profile derives its identity from ordering. */
static u32 cache_name(const struct settings_directory_entry *entry,char name[13])
{
    for (u32 i=0;i<13;++i) {
        u32 ch=entry->name[0] ? entry->name[i] : (unsigned char)entry->alias[i];
        if (ch>='a' && ch<='z') ch-=32;
        if (entry->name[0] && entry->alias[0]) {
            u32 alias=(unsigned char)entry->alias[i];
            if (alias>='a' && alias<='z') alias-=32;
            if (alias!=ch) return 0;
        }
        if (!ch) {
            if (i<=4 || name[i-4]!='.') return 0;
            name[i-4]=0;
            return i-3;
        }
        if (ch>127) return 0;
        name[i]=(char)ch;
    }
    return 0;
}

/* C 1.70 reports FAT date/time at 0x210 and file size at 0x218.
 * Ignore padding, the access date and directory order. Never open a file
 * from this callback. Source backups or temporary files require recovery. */
static u32 collect_slot_files(const struct settings_directory_entry *entries,u32 count)
{
    if (!entries || listing.failed || count>128-listing.entries) goto uncertain;
    listing.entries+=count;
    for (u32 i=0;i<count;++i) {
        const struct settings_directory_entry *entry=&entries[i];
        if (entry->attributes&0x18u) continue;
        char name[13];
        u32 suffix=cache_name(entry,name);
        if (!suffix) goto uncertain;
        for (u32 k=0;k<suffix-1;++k) if (name[k]=='.') goto uncertain;
        int cache=same_stem(name,packed.stem);
        const char *ext=name+suffix;
        /* An interrupted pack is never read. A new pack replaces its TMP. */
        if (cache && ext[0]=='T' && ext[1]=='M' && ext[2]=='P') continue;
        if (ext[0]!='C' || ext[1]!='F' || ext[2]!='G') goto uncertain;
        if (cache) {
            if (listing.exists) goto uncertain;
            listing.exists=1;
            continue;
        }
        u32 j=0;
        while (j<profile_count && !same_stem(name,profiles[j].profile->file->stem)) ++j;
        if (j==profile_count) continue; /* e.g. PETAF from older versions */
        const unsigned char *p=entry->remainder;
        u32 stamp=p[1]|(p[2]<<8)|(p[3]<<16)|((u32)p[4]<<24);
        if (!(stamp&0xffffu) || p[9]!=12 || (listing.mask&(1u<<j))) goto uncertain;
        for (u32 k=10;k<17;++k) if (p[k]) goto uncertain;
        listing.mask|=1u<<j;
        listing.stamps[j]=stamp;
    }
    return 0;
uncertain:
    listing.failed=1;
    return 1;
}

static u32 mix_word(u32 hash,u32 value)
{
    for (u32 i=0;i<4;++i,value>>=8) hash=(hash^(value&255u))*16777619u;
    return hash;
}

static u32 slot_signature(u32 slot)
{
    u32 hash=mix_word(2166136261u,slot);
    for (u32 i=0;i<profile_count;++i) {
        const struct extension_settings_file *f=profiles[i].profile->file;
        for (u32 j=0;j<sizeof(f->stem);++j) hash=(hash^(unsigned char)f->stem[j])*16777619u;
        hash=mix_word(hash,f->magic);
        hash=mix_word(hash,listing.mask&(1u<<i) ? listing.stamps[i] : 0);
    }
    return hash;
}

static u32 cache_checksum(const u32 *words,u32 count)
{
    u32 hash=2166136261u;
    for (u32 i=0;i<count;++i) hash=mix_word(hash,words[i]);
    return hash;
}

static int cache_valid(const u32 *words,u32 count)
{
    if (count!=CACHE_HEADER+profile_count+1 || words[1]!=listing.mask ||
        words[count-1]!=cache_checksum(words,count-1)) return 0;
    for (u32 i=0;i<profile_count;++i)
        if ((listing.mask&(1u<<i)) && !record_valid(profiles[i].profile,words+CACHE_HEADER+i,1)) return 0;
    return 1;
}

static int index_profiles(u32 slot)
{
    if (profile_count>CACHE_LIMIT) return 0;
    for (u32 i=0;i<profile_count;++i)
        if (profiles[i].profile->count!=1 || same_stem(packed.stem,profiles[i].profile->file->stem)) return 0;
    listing.mask=listing.entries=0;
    listing.exists=listing.failed=0;
    if (!extension_settings_scan_slot(slot,collect_slot_files) || listing.failed) return 0;
    if (!listing.exists) cache_present&=~(1u<<(slot-1));
    return listing.mask!=0;
}

static void load_user_slot(u32 slot)
{
    const u32 bit=1u<<(slot-1);
    cache_present|=bit; /* also invalidate on edit if enumeration failed */
    int indexed=index_profiles(slot);
    u32 signature=indexed ? slot_signature(slot) : 0;
    u32 words[Z72_SETTINGS_RECORD_WORDS];
    packed.drive=extension_settings_module_drive();
    if (indexed && listing.exists &&
        extension_settings_read_slot(&packed,words,Z72_SETTINGS_RECORD_WORDS,cache_valid,slot) &&
        words[0]==signature) {
        /* Publish only after validating the complete slot. */
        for (u32 i=0;i<profile_count;++i) {
            struct record *r=&profiles[i].saved[slot];
            r->count=(listing.mask>>i)&1u;
            if (r->count) r->words[0]=words[CACHE_HEADER+i];
        }
        cache_hits|=bit;
        return;
    }
    for (u32 i=0;i<profile_count;++i) {
        const struct extension_settings_profile *p=profiles[i].profile;
        struct record *r=&profiles[i].saved[slot];
        r->count=extension_settings_read_slot(p->file,r->words,p->count,p->valid,slot);
        if (indexed) {
            if (r->count!=((listing.mask>>i)&1u)) indexed=0;
            else words[CACHE_HEADER+i]=r->count ? r->words[0] : 0;
        }
    }
    /* A failed cache write never changes the loaded settings. */
    if (!indexed || !invalidate_cache(slot)) return;
    words[0]=signature;
    words[1]=listing.mask;
    u32 end=CACHE_HEADER+profile_count;
    words[end]=cache_checksum(words,end);
    if (extension_settings_write_slot(&packed,words,end+1,cache_valid,slot)) {
        cache_present|=bit;
        cache_built|=bit;
    }
}
#endif
