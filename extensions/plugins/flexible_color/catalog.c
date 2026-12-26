/* SPDX-License-Identifier: MIT */
#include "flexible.h"
#include "flexible_cloud.h"
#include "np3_calibration.h"
#include "card_read.h"
#include "extension_settings.h"
#include "host_version.h"
#include "np3_sd_scan.h"
#include "slave_peer.h"
#include "../live_lut/full_master.h"
#define COLOR_CFG "COLORDEV"
#define LUT_CFG "LUT3D"

struct cloud_catalog_storage *cloud_catalog;
u32 cloud_profile_count,cloud_catalog_pending;
static unsigned char *cloud_file_data;
static char lut_directory[]="?:\\LUT\\";
static struct z72_np3_calibration_file *cloud_calibration;
static void *cloud_calibration_owner;

enum { CLOUD_SELECTION_WORDS=31, CLOUD_LUT_SELECTED=0x3154554cu, CLOUD_ISP_MAGIC=0x31505349u,
       CLOUD_ISP_BYTES=16+sizeof(struct z72_style_fixed) };
union cloud_selection_record {
    struct {
        u32 bytes,hash,slot;
        char filename[CLOUD_FILENAME];
        unsigned short reserved;
    } item;
    u32 words[CLOUD_SELECTION_WORDS];
};
_Static_assert(sizeof(union cloud_selection_record)==sizeof(u32)*CLOUD_SELECTION_WORDS,
               "Picture Control selection record");

static union cloud_selection_record saved,saved_lut;
static struct extension_settings_file color_settings=Z72_EXTENSION_SETTINGS(COLOR_CFG,0x3150435au,0);
static struct extension_settings_file lut_settings=Z72_EXTENSION_SETTINGS(LUT_CFG,0x31504749u,0);

static int cloud_valid_filename(const char *name,const char *suffix)
{
    u32 length=0;
    for(;length<CLOUD_FILENAME && name[length];++length) {
        unsigned char ch=(unsigned char)name[length];
        if(ch<' ' || ch>'~' || ch=='/' || ch=='\\' || ch==':') return 0;
    }
    return length>4 && length<CLOUD_FILENAME && name[length-4]=='.' &&
           (name[length-3]|32)==suffix[0] && (name[length-2]|32)==suffix[1] &&
           (name[length-1]|32)==suffix[2];
}

static int cloud_valid_selection(const u32 *words,u32 count)
{
    if(count!=CLOUD_SELECTION_WORDS) return 0;
    const union cloud_selection_record *record=(const void *)words;
    if(!record->item.bytes) {
        if(record->item.hash && record->item.hash!=CLOUD_LUT_SELECTED) return 0;
        for(u32 i=2;i<count;++i)
            if(words[i]) return 0;
        return 1;
    }
    return record->item.bytes>=8u && record->item.bytes<CLOUD_NP3_CAPACITY &&
           record->item.slot && record->item.slot<=CLOUD_CANDIDATES && !record->item.reserved &&
           cloud_valid_filename(record->item.filename,"np3");
}

static int cloud_valid_lut_selection(const u32 *words,u32 count)
{
    if(count!=CLOUD_SELECTION_WORDS) return 0;
    const union cloud_selection_record *record=(const void *)words;
    return record->item.bytes==CLOUD_ISP_BYTES && record->item.slot &&
           record->item.slot<=CLOUD_LUT_SLOTS && !record->item.reserved &&
           cloud_valid_filename(record->item.filename,"lut");
}

static u32 cloud_read_file(const char *path,void *buffer,u32 capacity)
{
    u32 file[10];
    if(!card_open(file,path)) return 0;
    u32 bytes=file[6];
    int read=!file[7] && bytes && bytes<capacity && card_read(file,buffer,(bytes+64u)&~63u,bytes,1);
    return card_close(file) && read ? bytes : 0;
}

static void cloud_read_calibration(char drive)
{
    char path[]="?:\\Z72NPCAL.BIN";
    path[0]=drive;
    u32 file[10];
    if(!card_open(file,path)) return;

    u32 bytes=file[6];
    void *owner=0;
    struct z72_np3_calibration_file *data=0;
    int read=0;
    if(!file[7] && bytes<=UINT32_MAX-127u && z72_cal_size_valid(bytes)) {
        /* Include the EOF probe and alignment padding for the native read. */
        u32 capacity=(bytes+64u)&~63u;
        owner=FN(0x1034fe31u,void *,u32,u32)(capacity+63u,0);
        if(owner) {
            data=(void *)(((u32)owner+63u)&~63u);
            read=card_read(file,data,capacity,bytes,1);
        }
    }
    if(card_close(file) && read && z72_cal_count(data,bytes)) {
        cloud_calibration_owner=owner;
        cloud_calibration=data;
    } else if(owner) {
        FN(0x1034fe7fu,void,void *)(owner);
    }
}

void *cloud_allocate_storage(void)
{
    /* Use the same native heap and 64-byte alignment as the SD loader. */
    struct cloud_storage {
        _Alignas(64) unsigned char file_data[CLOUD_NP3_CAPACITY];
        struct cloud_style_storage style;
        struct cloud_catalog_storage catalog;
    };
    void *owner=FN(0x1034fe31u,void *,u32,u32)(sizeof(struct cloud_storage)+63u,0);
    if(!owner) return 0;
    struct cloud_storage *storage=(void *)(((u32)owner+63u)&~63u);
    /* Entries are filled by the scanner. Only the cache flags and table
     * state need initialization before the first native callback. */
    for(u32 i=0;i<CLOUD_BOOT_INDEX;++i) storage->catalog.style_prepared[i]=0;
    unsigned char *states=(void *)storage->style.states;
    for(u32 i=0;i<sizeof(storage->style.states);++i) states[i]=0;
    cloud_file_data=storage->file_data;
    cloud_style=&storage->style;
    cloud_catalog=&storage->catalog;
    cloud_filenames=storage->catalog.filenames;
    return owner;
}

void cloud_discard_storage(void *owner)
{
    FN(0x1034fe7fu,void,void *)(owner);
    if(cloud_calibration_owner)
        FN(0x1034fe7fu,void,void *)(cloud_calibration_owner);
    cloud_calibration_owner=0;
    cloud_style=0;
    cloud_catalog=0;
    cloud_file_data=0;
    cloud_calibration=0;
    cloud_filenames=0;
}

u32 cloud_prepare_style(u32 index)
{
    u32 slot=index-1u;
    if(cloud_catalog->profiles[slot].profile.base!=Z72_NP3_FLEXIBLE_BASE ||
       __atomic_load_n(&cloud_catalog->style_prepared[slot],__ATOMIC_ACQUIRE))
        return 0;
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    u32 failed=0;
    if(!cloud_catalog->style_prepared[slot]) {
        failed=z72_cloud_prepare(&cloud_catalog->profiles[slot].profile,&cloud_catalog->profiles[slot].style);
        if(!failed) {
            if(cloud_calibration) {
                const struct z72_np3_calibration *record=z72_cal_find(cloud_calibration,
                    cloud_catalog->profiles[slot].file_bytes,cloud_catalog->profiles[slot].file_hash);
                if(record)
                    z72_cal_apply(&cloud_catalog->profiles[slot].style,record);
            }
            __atomic_store_n(&cloud_catalog->style_prepared[slot],1,__ATOMIC_RELEASE);
        }
    }
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    return failed;
}

static int cloud_load_native(const char *path,const struct z72_np3_flexible *parsed,
                             struct cloud_profile *profile)
{
    /* The first 0x54 bytes of the candidate are the native descriptor input. */
    u32 imported[0x2a4/sizeof(u32)];
    if(FN(0x10360f19u,u32,u32)(0xb188b2e4u)!=1) return 0;
    FN(0x10361035u,void,void *,u32)(imported,sizeof(imported));
    u32 ok=FN(0x103d7eebu,u32,const char *,void *)(path,imported);
    FN(0x10360f13u,void,u32)(0xb188b2e4u);
    if(ok!=1 || (imported[20]&0xffffu)!=parsed->base || !imported[21]) return 0;
    const char *name=(const char *)imported;
    for(u32 i=0;i<sizeof(profile->native.name);++i)
        if(name[i]!=parsed->name[i]) return 0;

    for(u32 index=0;index<28u;++index) {
        const unsigned short *definition=FN(0x103d7013u,const unsigned short *,u32)(index);
        if(definition && *definition==parsed->base) {
            z72_style_copy(&profile->native,imported,sizeof(profile->native));
            profile->native_index=index;
            return 1;
        }
    }
    return 0;
}

static u32 cloud_load_entry(const char *path,u32 index)
{
    struct z72_np3_flexible *parsed=&cloud_catalog->scan_profile;
    u32 bytes=cloud_read_file(path,cloud_file_data,CLOUD_NP3_CAPACITY);
    if(bytes<8u || z72_np3_parse(cloud_file_data,bytes,parsed,CLOUD_PC_RED,1)!=Z72_NP3_OK ||
       !cloud_english_name(parsed->name))
        return 0;
    u32 file_hash=z72_np3_hash(cloud_file_data,bytes);
    if(index==CLOUD_BOOT_INDEX-1u && (bytes!=saved.item.bytes || file_hash!=saved.item.hash))
        return 0;
    struct cloud_profile *profile=&cloud_catalog->profiles[index];
    struct cloud_pc_record *native=&profile->native;
    profile->native_curve=0;
    if(parsed->is_legacy || parsed->base==CLOUD_PC_RED) {
        if((!parsed->is_legacy && parsed->has_curve) || !cloud_load_native(path,parsed,profile))
            return 0;
        /* The same pair enables a curve in the stock descriptor builder. */
        if(parsed->is_legacy && native->parameters[6]==1 && native->parameters[7]==1) {
            if(!parsed->has_curve || !cloud_legacy_curves_ready) return 0;
            for(u32 i=0;i<Z72_NP3_CURVE_KNOTS;++i)
                if(parsed->curve[i]>32767u) return 0;
            profile->native_curve=profile->profile.curve_header;
        }
    } else {
        if(!z72_cloud_profile_supported(parsed))
            return 0;
        if(FN(0x103d72d1u,u32,u32,struct cloud_pc_record *)(0,native)!=1 ||
           native->base!=CLOUD_PC_AUTO)
            return 0;
        profile->native_index=0;
    }
    z72_style_copy(native->name,parsed->name,sizeof(native->name));
    native->named=1;
    z72_style_copy(&profile->profile,parsed,sizeof(*parsed));
    profile->file_bytes=bytes;
    profile->file_hash=file_hash;
    profile->lut_slot=0;
    profile->chroma=z72_cloud_chroma_mode(parsed);
    return 1;
}

static u32 cloud_load_candidate(const char *path)
{
    u32 index=cloud_profile_count;
    if(!cloud_load_entry(path,index))
        return 0;
    z72_style_copy(cloud_catalog->profile_filenames[index],path+sizeof(cloud_directory)-1u,CLOUD_FILENAME);
    ++cloud_profile_count;
    return 1;
}

static u32 cloud_load_lut(const char *path)
{
    const char *filename=path;
    for(const char *p=path;*p;++p)
        if(*p=='\\') filename=p+1;
    if(!cloud_valid_filename(filename,"lut") ||
       cloud_read_file(path,cloud_file_data,CLOUD_NP3_CAPACITY)!=CLOUD_ISP_BYTES) return 0;
    const u32 *header=(const void *)cloud_file_data;
    const struct z72_style_fixed *style=(const void *)(cloud_file_data+16);
    if(header[0]!=CLOUD_ISP_MAGIC || header[2] || header[3] ||
       header[1]!=z72_np3_hash(cloud_file_data+16,sizeof(*style)) || !z72_style_valid(style))
        return 0;
    for(u32 i=0;i<6;++i)
        for(u32 j=0;j<32;++j)
            if(style->cpxs_delta[i][j]<-128 || style->cpxs_delta[i][j]>128) return 0;

    u32 index=cloud_profile_count;
    struct cloud_profile *profile=&cloud_catalog->profiles[index];
    if(FN(0x103d72d1u,u32,u32,struct cloud_pc_record *)(1,&profile->native)!=1 ||
       profile->native.base!=CLOUD_PC_STANDARD) return 0;
    profile->native_index=1;
    profile->native_curve=0;
    u32 length=0;
    while(filename[length]) ++length;
    u32 max=sizeof(profile->native.name)-1u;
    length=length-4u<max ? length-4u : max;
    for(u32 i=0;i<sizeof(profile->profile.name);++i)
        profile->profile.name[i]=i<length ? filename[i] : 0;
    if(!cloud_english_name(profile->profile.name)) return 0;
    profile->profile.base=CLOUD_PC_STANDARD;
    z72_style_copy(profile->native.name,profile->profile.name,sizeof(profile->native.name));
    profile->native.named=1;
    z72_style_copy(&profile->style,style,sizeof(*style));
    profile->file_bytes=CLOUD_ISP_BYTES;
    profile->file_hash=z72_np3_hash(cloud_file_data,CLOUD_ISP_BYTES);
    if(!full_available(filename)) return 0;
    profile->chroma=Z72_STYLE_CHROMA_NORMAL;
    profile->lut_slot=index && cloud_catalog->profiles[index-1u].lut_slot ?
        cloud_catalog->profiles[index-1u].lut_slot+1u : 1u;
    char *name=cloud_catalog->profile_filenames[index];
    u32 n=0;
    for(;filename[n];++n) name[n]=filename[n];
    for(;n<CLOUD_FILENAME;++n) name[n]=0;
    __atomic_store_n(&cloud_catalog->style_prepared[index],1,__ATOMIC_RELEASE);
    ++cloud_profile_count;
    return 1;
}

static int cloud_same_filename(const char *a,const char *b)
{
    for(;*a && *a==*b;++a,++b) {}
    return *a==*b;
}

u32 cloud_catalog_match(void)
{
    int lut=saved.item.hash==CLOUD_LUT_SELECTED && !saved.item.bytes;
    const union cloud_selection_record *selection=lut ? &saved_lut : &saved;
    u32 first=0;
    for(u32 i=0;i<cloud_profile_count;++i) {
        const struct cloud_profile *profile=&cloud_catalog->profiles[i];
        const char *filename=cloud_catalog->profile_filenames[i];
        if((!!profile->lut_slot)==lut && profile->file_bytes==selection->item.bytes &&
           profile->file_hash==selection->item.hash) {
            if(cloud_same_filename(filename,selection->item.filename))
                return i+1u;
            /* Different JPEG tables may share an identical ISP preview. */
            if(!lut && !first) first=i+1u;
        }
    }
    return first;
}

u32 cloud_lut_slot(u32 index)
{
    return index && index<=cloud_profile_count ? cloud_catalog->profiles[index-1u].lut_slot : 0u;
}

u32 cloud_profile_number(u32 index)
{
    u32 lut=cloud_lut_slot(index);
    return lut ? lut : index==CLOUD_BOOT_INDEX ? saved.item.slot : index;
}

static int cloud_save_record(const struct extension_settings_file *settings,extension_record_valid valid,
                             union cloud_selection_record *previous,const union cloud_selection_record *next)
{
    if(next->item.bytes==previous->item.bytes && next->item.hash==previous->item.hash &&
       next->item.slot==previous->item.slot && cloud_same_filename(next->item.filename,previous->item.filename))
        return 1;
    if(!extension_settings_save_record(settings,next->words,CLOUD_SELECTION_WORDS,valid)) return 0;
    z72_style_copy(previous,next,sizeof(*previous));
    return 1;
}

int cloud_save_selection(u32 index)
{
    if(index>cloud_profile_count) return 0;
    union cloud_selection_record next={0};
    if(index) {
        const struct cloud_profile *profile=&cloud_catalog->profiles[index-1u];
        next.item.bytes=profile->file_bytes;
        next.item.hash=profile->file_hash;
        next.item.slot=cloud_profile_number(index);
        z72_style_copy(next.item.filename,cloud_catalog->profile_filenames[index-1u],CLOUD_FILENAME);
        if(profile->lut_slot) {
            /* COLORDEV selects the family, while LUT3D owns the LUT choice.
             * Persist the destination first so a failed switch keeps the old selection. */
            if(!full_prepare(next.item.filename,profile->file_hash,profile->lut_slot)) return 0;
            int ok=cloud_save_record(&lut_settings,cloud_valid_lut_selection,&saved_lut,&next);
            next=(union cloud_selection_record){.item.hash=CLOUD_LUT_SELECTED};
            ok=ok && cloud_save_record(&color_settings,cloud_valid_selection,&saved,&next);
            full_finish(ok);
            return ok;
        }
    }
    return cloud_save_record(&color_settings,cloud_valid_selection,&saved,&next);
}

u32 cloud_scan_catalog(void)
{
    if(FN(0x104d3ef1u,u32,const char *)(cloud_directory) &&
       !cloud_scan(cloud_directory,"np3",CLOUD_CANDIDATES,cloud_load_candidate,0) &&
       cloud_catalog_pending) return 0;
    cloud_scan(lut_directory,"lut",CLOUD_LUT_SLOTS,cloud_load_lut,1);
    return 1;
}

static void cloud_wait_lut_slave(void)
{
    if(z72_host_detect()!=Z72_HOST_R5 || z72_slave_peer_image() ||
       !cloud_collect_files(lut_directory,"lut") || !cloud_file_count)
        return;

    /* R5 opens Z72SLV.BIN after starting the master. A catalog built before
     * the slave entry returns would reject every L slot for this boot. */
    for(u32 attempt=0;attempt<80 && !z72_slave_peer_image();++attempt)
        FN(0x103dc539u,void,u32)(50);
}

u32 cloud_scan_profiles(void)
{
    char drive=extension_settings_module_drive();
    if(!drive) return 0;
    cloud_directory[0]=drive;
    lut_directory[0]=drive;
    u32 (*directory_exists)(const char *)=FN(0x104d3ef1u,u32,const char *);
    u32 (*make_directory)(const char *,u32)=FN(0x104d3ea5u,u32,const char *,u32);
    if(!directory_exists(cloud_directory))
        make_directory(cloud_directory,0x10u);
    if(!directory_exists(lut_directory))
        make_directory(lut_directory,0x10u);

    cloud_read_calibration(drive);
    extension_settings_load_record(&color_settings,saved.words,CLOUD_SELECTION_WORDS,cloud_valid_selection);
    extension_settings_load_record(&lut_settings,saved_lut.words,CLOUD_SELECTION_WORDS,cloud_valid_lut_selection);
    cloud_wait_lut_slave();
    if(saved.item.bytes) {
        char path[sizeof(cloud_directory)+CLOUD_FILENAME-1u];
        z72_style_copy(path,cloud_directory,sizeof(cloud_directory)-1u);
        z72_style_copy(path+sizeof(cloud_directory)-1u,saved.item.filename,CLOUD_FILENAME);
        if(cloud_load_entry(path,CLOUD_BOOT_INDEX-1u) && !cloud_prepare_style(CLOUD_BOOT_INDEX)) {
            cloud_catalog_pending=1;
            return CLOUD_BOOT_INDEX;
        }
    }
    cloud_scan_catalog();
    u32 index=cloud_catalog_match();
    if(index && !cloud_prepare_style(index)) {
        return cloud_save_selection(index) ? index : 0;
    }
    return 0;
}
