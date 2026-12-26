/* SPDX-License-Identifier: MIT */
#include "extension_settings_internal.h"
#include "card_read.h"
#include "host_version.h"

/* Fixed at module entry, before any feature can open a settings file. */
static char directory[sizeof("?:\\EXTENSIONS")];
static int startup_settings;
static z72_u32 startup_cfg_ms;
static z72_u32 startup_cfg_skipped;
static z72_u32 startup_user_ms;
static extension_settings_save_route save_route;
static enum { INDEX_NEW, INDEX_EMPTY, INDEX_READY, INDEX_FAILED } startup_index_state;
static int startup_missing(const char *stem);

static void extension_settings_use_drive(char drive,int startup)
{
    startup_settings=startup;
    startup_index_state=INDEX_NEW;
    directory[0]=0;
    if (drive!='A' && drive!='B') return;

    /* SD can be mounted on the other E6. Ask the file service that owns
     * the drive. C 1.70 rejects a long component before directory lookup,
     * so an empty exFAT card reports missing, not an invalid name. */
    enum { INVALID_NAME=0x80001001u };
    char path[]="?:\\EXTENSIONS";
    path[0]=drive;
    z72_u32 status=Z72_CARD_CALL(0x105bedc5u,z72_u32,const char *)(path);
    const char *tail=status==INVALID_NAME ? ":\\Z72EXT" : path+1;
    char *p=directory+1;
    while ((*p++=*tail++)) {}
    directory[0]=drive;
}

void extension_settings_init(void)
{
    int slot=z72_host_load_slot();
    extension_settings_use_drive(slot==Z72_LOAD_SLOT_CFB ? 'A' : slot==Z72_LOAD_SLOT_SD ? 'B' : 0,1);
}

void extension_settings_finish_startup(void)
{
    startup_settings=0;
}

z72_u32 extension_settings_startup_ms(void)
{
    return startup_cfg_ms;
}

z72_u32 extension_settings_startup_skipped(void) { return startup_cfg_skipped; }
z72_u32 extension_settings_startup_user_ms(void) { return startup_user_ms; }

void extension_settings_account_user_ms(z72_u32 elapsed)
{
    startup_user_ms+=elapsed;
    startup_cfg_ms+=elapsed;
}

char extension_settings_module_drive(void)
{
    return directory[0];
}

enum { SLOT_DIRECTORY_BYTES=sizeof(directory)+3u, SLOT_PATH_BYTES=Z72_SETTINGS_PATH_BYTES+3u };

static char *slot_directory(char *path,z72_u32 slot)
{
    char *p=path;
    for (const char *d=directory;*d;++d) *p++=*d;
    if (slot) {
        *p++='\\';
        *p++='U';
        *p++=(char)('0'+slot);
    }
    *p=0;
    return p;
}

static char *settings_path(char *path,const char *name,const char suffix[3],z72_u32 slot)
{
    char *p=slot_directory(path,slot);
    *p++='\\';
    char *filename=p;
    while (p-filename<8 && *name && *name!='.') *p++=*name++;
    *p++='.';
    for (int i=0;i<3;++i) *p++=suffix[i];
    *p=0;
    return filename;
}

char *extension_settings_path(char path[Z72_SETTINGS_PATH_BYTES],const char *name,const char suffix[3])
{
    return settings_path(path,name,suffix,0);
}

int extension_settings_record_valid(const struct extension_settings_file *settings,
                                    const z72_u32 *words,z72_u32 count,extension_record_valid valid)
{
    return valid ? valid(words,count) : count==1 && settings->valid && settings->valid(words[0]);
}

/* Magic, both copies of each word, and an EOF byte, rounded to cache lines. */
enum { RECORD_BUFFER_WORDS=(2u+2u*Z72_SETTINGS_RECORD_WORDS+15u)&~15u };

static z72_u32 read_record(const struct extension_settings_file *settings,const char *path,
                           z72_u32 capacity,extension_record_valid valid,z72_u32 *data)
{
    z72_u32 file[10];
    if (!card_open(file,path)) return 0;
    z72_u32 bytes=file[6], count=bytes/8;
    int read=!file[7] && count && count<=capacity && count<=Z72_SETTINGS_RECORD_WORDS &&
        bytes==4+8*count && card_read(file,data,RECORD_BUFFER_WORDS*sizeof(*data),bytes,1);
    if (!card_close(file) || !read || data[0]!=settings->magic) return 0;
    for (z72_u32 i=0;i<count;++i) {
        if (data[2+i*2]!=~data[1+i*2]) return 0;
        data[i]=data[1+i*2];
    }
    return extension_settings_record_valid(settings,data,count,valid) ? count : 0;
}

z72_u32 extension_settings_read_slot(struct extension_settings_file *settings,z72_u32 *words,
                                     z72_u32 capacity,extension_record_valid valid,z72_u32 slot)
{
    if (slot>Z72_SETTINGS_USER_SLOTS) return 0;
    settings->drive=directory[0];
    if (!settings->drive) return 0;
    /* User profiles are timed as a whole, including scanning and packing. */
    const int startup=startup_settings && !slot;
    z72_u32 start=startup ? Z72_CARD_CALL(0x1062e59du,z72_u32,void)() : 0;
    if (startup && startup_missing(settings->stem)) {
        startup_cfg_skipped+=2; /* Both CFG and BAK would have been probed. */
        startup_cfg_ms+=Z72_CARD_CALL(0x1062e59du,z72_u32,void)()-start;
        return 0;
    }
    _Alignas(64) z72_u32 data[RECORD_BUFFER_WORDS];
    char path[SLOT_PATH_BYTES];
    settings_path(path,settings->stem,"CFG",slot);
    z72_u32 count=read_record(settings,path,capacity,valid,data);
    if (!count) {
        settings_path(path,settings->stem,"BAK",slot);
        count=read_record(settings,path,capacity,valid,data);
    }
    for (z72_u32 i=0;i<count;++i) words[i]=data[i];
    if (startup) startup_cfg_ms+=Z72_CARD_CALL(0x1062e59du,z72_u32,void)()-start;
    return count;
}

z72_u32 extension_settings_load_record(struct extension_settings_file *settings,z72_u32 *words,
                                       z72_u32 capacity,extension_record_valid valid)
{
    return extension_settings_read_slot(settings,words,capacity,valid,0);
}

int extension_settings_select(struct extension_settings_file *settings)
{
    z72_u32 word;
    return extension_settings_load_record(settings,&word,1,0) ? (int)word : -1;
}

static int directory_exists(const char *path)
{
    return Z72_CARD_CALL(0x104d3ef1u,z72_u32,const char *)(path)!=0;
}

static int ensure_directory(const char *path)
{
    return directory_exists(path) ||
           Z72_CARD_CALL(0x104d3ea5u,z72_u32,const char *,z72_u32)(path,0x10u)==FS_OK ||
           directory_exists(path);
}

int extension_settings_directory_ready(char drive)
{
    return drive && drive==directory[0] && ensure_directory(directory);
}

int extension_settings_slot_exists(z72_u32 slot)
{
    if (!directory[0] || slot>Z72_SETTINGS_USER_SLOTS) return 0;
    char path[SLOT_DIRECTORY_BYTES];
    slot_directory(path,slot);
    return directory_exists(path);
}

enum { SCAN_BATCH=16, CFG_NAME_BYTES=sizeof("12345678.CFG"), FILE_MISSING=0x043a0084u };

int extension_settings_scan_slot(z72_u32 slot,directory_callback collect)
{
    if (!directory[0] || slot>Z72_SETTINGS_USER_SLOTS) return 0;
    char path[SLOT_PATH_BYTES];
    char *end=slot_directory(path,slot);
    *end++='\\';
    *end=0;
    z72_u32 status=Z72_CARD_CALL(0x104d3e93u,z72_u32,const char *,z72_u32,directory_callback,z72_u32)(
        path,0x27u,collect,0xf00u);
    /* A complete listing can end with FILE_MISSING. Callers must also
     * check that the callback received usable entries. */
    return status==FS_OK || status==FILE_MISSING;
}

/* Invalidate before changing a source even within the same FAT timestamp.
 * A failed delete is safe only when stat confirms the cache is absent. */
int extension_settings_discard_cache(z72_u32 slot)
{
    if (!directory[0] || !slot || slot>Z72_SETTINGS_USER_SLOTS) return 0;
    char path[SLOT_PATH_BYTES];
    settings_path(path,Z72_USER_CACHE_STEM,"CFG",slot);
    if (!Z72_CARD_CALL(0x105beb81u,z72_u32,const char *)(path)) return 1;
    static _Alignas(64) struct settings_directory_entry entry;
    z72_u32 status=Z72_CARD_CALL(0x104711ddu,z72_u32,const char *,void *)(path,&entry);
    return status && Z72_CARD_CALL(0x104d3a19u,z72_u32,z72_u32)(status)==FILE_MISSING;
}

/* At startup only, rule out absent pairs of files in the main folder.
 * A saved U slot normally has a complete set, so keep its direct reads.
 * The scanner must not perform any nested card operations. */
enum { STARTUP_SCAN_LIMIT=256, STEM_BITS=2048 };
static z72_u32 startup_stems[STEM_BITS/32],startup_entries;

/* Index the first 8 characters regardless of suffix. A collision, a backup
 * or even a matching temporary file keeps both normal read attempts. */
static z72_u32 stem_bit(const char *name,const unsigned short *wide)
{
    z72_u32 hash=0;
    for (z72_u32 i=0;i<8;++i) {
        z72_u32 c=wide ? wide[i] : (unsigned char)name[i];
        if (!c || c=='.') return i ? hash%STEM_BITS : STEM_BITS;
        if (c>127 || !name_char((unsigned char)c)) return STEM_BITS;
        hash=hash*31+(c|32u);
    }
    return hash%STEM_BITS;
}

static z72_u32 collect_startup_stems(const struct settings_directory_entry *entries,z72_u32 count)
{
    if (startup_index_state==INDEX_FAILED || !entries || count>STARTUP_SCAN_LIMIT-startup_entries)
        goto uncertain;
    startup_entries+=count;
    for (z72_u32 i=0;i<count;++i) {
        const struct settings_directory_entry *entry=&entries[i];
        if (entry->attributes&0x18u) continue;
        if (!entry->alias[0] && !entry->name[0]) goto uncertain;
        for (int wide=0;wide<=1;++wide) {
            if (wide ? !entry->name[0] : !entry->alias[0]) continue;
            z72_u32 bit=stem_bit(entry->alias,wide ? entry->name : 0);
            if (bit==STEM_BITS) goto uncertain;
            startup_stems[bit/32]|=1u<<(bit%32);
            startup_index_state=INDEX_READY;
        }
    }
    return 0;
uncertain:
    startup_index_state=INDEX_FAILED;
    return 1;
}

static int startup_missing(const char *stem)
{
    if (startup_index_state==INDEX_NEW) {
        startup_entries=0;
        startup_index_state=INDEX_EMPTY;
        if (!extension_settings_scan_slot(0,collect_startup_stems)) startup_index_state=INDEX_FAILED;
    }
    if (startup_index_state!=INDEX_READY) return 0;
    z72_u32 bit=stem_bit(stem,0);
    return bit<STEM_BITS && !(startup_stems[bit/32]&(1u<<(bit%32)));
}

/* The file service runs the callback while scanning. Delete only after it returns. */
static struct {
    char names[SCAN_BATCH][CFG_NAME_BYTES];
    z72_u32 count;
    int primary;
} reset_scan;

static z72_u32 collect_settings_files(const struct settings_directory_entry *entries,z72_u32 count)
{
    for (z72_u32 i=0;i<count && reset_scan.count<SCAN_BATCH;++i) {
        const struct settings_directory_entry *entry=&entries[i];
        if (entry->attributes&0x18u) continue;
        char *name=reset_scan.names[reset_scan.count];
        z72_u32 n=0;
        for (;n<CFG_NAME_BYTES;++n) {
            z72_u32 ch=entry->name[0] ? entry->name[n] : (unsigned char)entry->alias[n];
            if (ch && (ch>127 || (ch!='.' && !name_char((unsigned char)ch)))) {
                n=CFG_NAME_BYTES;
                break;
            }
            name[n]=(char)ch;
            if (!ch) break;
        }
        if (n<5 || n==CFG_NAME_BYTES || name[n-4]!='.' || !name_char((unsigned char)name[0])) continue;
        const char *suffix=&name[n-3];
        int a=suffix[0]|32,b=suffix[1]|32,c=suffix[2]|32;
        int cfg=a=='c' && b=='f' && c=='g';
        int backup=a=='b' && b=='a' && c=='k';
        int temp=a=='t' && b=='m' && c=='p';
        if (reset_scan.primary ? cfg : (backup || temp)) ++reset_scan.count;
    }
    return reset_scan.count==SCAN_BATCH;
}

static int remove_slot_files(char *path,char *filename,int primary)
{
    do {
        reset_scan.count=0;
        reset_scan.primary=primary;
        *filename=0;
        z72_u32 status=Z72_CARD_CALL(0x104d3e93u,z72_u32,const char *,z72_u32,directory_callback,z72_u32)(
            path,0x27u,collect_settings_files,0xf00u);
        if (status!=FS_OK && status!=FILE_MISSING) return 0;
        int ok=1;
        for (z72_u32 i=0;i<reset_scan.count;++i) {
            const char *name=reset_scan.names[i];
            for (char *p=filename;(*p=*name);++p,++name) {}
            if (Z72_CARD_CALL(0x105beb81u,z72_u32,const char *)(path)) ok=0;
        }
        if (!ok) return 0;
    } while (reset_scan.count==SCAN_BATCH);
    return 1;
}

int extension_settings_clear_slot(z72_u32 slot)
{
    if (!directory[0] || !slot || slot>Z72_SETTINGS_USER_SLOTS) return 0;
    char path[SLOT_PATH_BYTES];
    char *end=slot_directory(path,slot);
    if (!directory_exists(path)) return 1;
    *end++='\\';
    /* Remove backups first so a deleted CFG cannot come back through recovery. */
    return remove_slot_files(path,end,0) && remove_slot_files(path,end,1);
}

int extension_settings_write_slot(const struct extension_settings_file *settings,const z72_u32 *words,
                                  z72_u32 count,extension_record_valid valid,z72_u32 slot)
{
    if (startup_settings && !slot) startup_index_state=INDEX_FAILED;
    if (slot>Z72_SETTINGS_USER_SLOTS || !count || count>Z72_SETTINGS_RECORD_WORDS ||
        !extension_settings_record_valid(settings,words,count,valid) ||
        !extension_settings_directory_ready(settings->drive)) return 0;
    if (slot) {
        char dir[SLOT_DIRECTORY_BYTES];
        slot_directory(dir,slot);
        if (!ensure_directory(dir)) return 0;
    }
    char path[SLOT_PATH_BYTES],temp[SLOT_PATH_BYTES],backup[SLOT_PATH_BYTES];
    settings_path(path,settings->stem,"CFG",slot);
    settings_path(temp,settings->stem,"TMP",slot);
    settings_path(backup,settings->stem,"BAK",slot);
    _Alignas(64) z72_u32 data[RECORD_BUFFER_WORDS];
    data[0]=settings->magic;
    for (z72_u32 i=0;i<count;++i) {
        data[1+2*i]=words[i];
        data[2+2*i]=~words[i];
    }
    const z72_u32 bytes=4+8*count;
    int handle=Z72_CARD_CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0);
    if (handle<0) return 0;
    z72_u32 actual=0;
    struct { z72_u32 kind; void *buffer; z72_u32 capacity; } request={1,data,bytes};
    publish(data,sizeof(data));
    z72_u32 wrote=Z72_CARD_CALL(0x105bea79u,z72_u32,int,void *,z72_u32,z72_u32 *)(handle,&request,bytes,&actual);
    z72_u32 closed=Z72_CARD_CALL(0x105be9ddu,z72_u32,int)(handle);
    z72_u32 (*remove_file)(const char *)=Z72_CARD_CALL(0x105beb81u,z72_u32,const char *);
    z72_u32 (*rename_file)(const char *,const char *)=Z72_CARD_CALL(0x105beb5bu,z72_u32,const char *,const char *);
    if (wrote || closed || actual!=bytes || read_record(settings,temp,count,valid,data)!=count) goto failed;

    for (z72_u32 i=0;i<count;++i) if (data[i]!=words[i]) goto failed;

    z72_u32 file[10];
    int backed_up=0;
    if (card_open(file,path)) {
        if (!card_close(file)) goto failed;
        if (card_open(file,backup)) {
            if (!card_close(file)) goto failed;
            /* Retain a valid backup when the previous primary was damaged. */
            if (!read_record(settings,path,Z72_SETTINGS_RECORD_WORDS,valid,data) &&
                 read_record(settings,backup,Z72_SETTINGS_RECORD_WORDS,valid,data)) {
                if (remove_file(path)) goto failed;
            } else {
                if (remove_file(backup) || rename_file(path,backup)) goto failed;
                backed_up=1;
            }
        } else {
            if (rename_file(path,backup)) goto failed;
            backed_up=1;
        }
    }
    if (!rename_file(temp,path)) {
        remove_file(backup);
        return 1;
    }
    if (backed_up) rename_file(backup,path);
failed:
    remove_file(temp);
    return 0;
}

void extension_settings_route_saves(extension_settings_save_route route) { save_route=route; }

int extension_settings_save_record(const struct extension_settings_file *settings,const z72_u32 *words,
                                   z72_u32 count,extension_record_valid valid)
{
    int result=save_route ? save_route(settings,words,count,valid) : -1;
    return result>=0 ? result : extension_settings_write_slot(settings,words,count,valid,0);
}

int extension_settings_save(const struct extension_settings_file *settings,z72_u32 value)
{
    return extension_settings_save_record(settings,&value,1,0);
}
