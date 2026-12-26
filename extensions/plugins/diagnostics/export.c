/* SPDX-License-Identifier: MIT */
#include "diagnostics.h"
#include "slave_peer.h"
#include "exception.h"
#include "extension_settings.h"
#include "user_settings.h"
#include "features.h"
#include "glyphs.h"
#include "host_version.h"
#include "menu_font.h"
#include "menu_input.h"
#include "setup_switch.h"
#include "version.h"

typedef z72_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    LOG_BYTES=16*1024,
    FILE_OK=0x043a0080u, FILE_MISSING=0x043a0084u,
    ICON_OK=0x84u, ICON_DASHES=0xd7u, MENU_STATE=0xb1824f0cu
};

struct z72_diagnostic_log {
    _Alignas(64) char bytes[LOG_BYTES];
    u32 size;
    int overflow;
};

static struct z72_diagnostic_log log;
static const struct z72_feature_setup setup;
static int feedback_visible;
extern const struct z72_diagnostics_source z72_boot_diagnostics;

static void append(struct z72_diagnostic_log *out,const char *text)
{
    while (*text && out->size<sizeof(out->bytes)) out->bytes[out->size++]=*text++;
    if (*text) out->overflow=1;
}

void z72_diagnostics_text(struct z72_diagnostic_log *out,const char *key,const char *value)
{
    append(out,key);
    append(out,"=");
    append(out,value);
    append(out,"\r\n");
}

void z72_diagnostics_u32(struct z72_diagnostic_log *out,const char *key,u32 value)
{
    char text[11];
    char *digit=text+sizeof(text)-1;
    *digit=0;
    do {
        *--digit=(char)('0'+value%10);
        value/=10;
    } while (value);
    z72_diagnostics_text(out,key,digit);
}

static void collect_log(char drive)
{
    log.size=0;
    log.overflow=0;
    char slot[]={drive,':',0};
    const unsigned short *native_host=z72_host_version_label();
    char host[32];
    u32 i=0;
    while (i<sizeof(host)-1 && native_host[i]) {
        host[i]=(char)native_host[i];
        ++i;
    }
    host[i]=0;
    z72_diagnostics_u32(&log,"log_version",1);
    z72_diagnostics_text(&log,"module_version",Z72_MODULE_VERSION);
    z72_diagnostics_text(&log,"host",host);
    z72_diagnostics_text(&log,"export_volume",slot);
    z72_diagnostics_u32(&log,"startup_cfg_ms",extension_settings_startup_ms());
    z72_diagnostics_u32(&log,"startup_cfg_skipped",extension_settings_startup_skipped());
    z72_diagnostics_u32(&log,"startup_cfg_user_ms",extension_settings_startup_user_ms());
    z72_diagnostics_u32(&log,"startup_u_cached",z72_user_cache_hits());
    z72_diagnostics_u32(&log,"startup_u_built",z72_user_cache_built());
    for (i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_diagnostics_source *source=z72_feature_registry[i]->diagnostics;
        if (!source) continue;
        append(&log,"\r\n[");
        append(&log,source->section);
        append(&log,"]\r\n");
        source->collect(&log);
    }
}

static u32 file_status(const char *path)
{
    u32 file[10]={0};
    CALL(0x104d3c01u,void,u32 *,const char *)(file,path);
    u32 status=CALL(0x104d3c05u,u32,u32 *,u32,u32)(file,0,0);
    if (status==FILE_OK) CALL(0x104d3c91u,u32,u32 *)(file);
    return status;
}

struct export_file {
    const volatile unsigned char *data;
    u32 size;
    char path[Z72_SETTINGS_PATH_BYTES],temp[Z72_SETTINGS_PATH_BYTES];
};

static const volatile unsigned char *slave_exception(void)
{
    if (z72_host_detect()!=Z72_HOST_R5) return 0;
    const volatile struct z72_isp_peer_directory *peer=(const void *)z72_slave_peer_image();
    if (!peer) return 0;
    z72_slave_peer_invalidate(peer,sizeof(*peer));
    if (peer->marker!=ISP_PEER_DIRECTORY_MAGIC || peer->exception_magic!=EXCEPTION_MAGIC) return 0;
    const volatile unsigned char *data=z72_slave_peer_alias((u32)peer->exception,EXCEPTION_BYTES);
    u32 offset=(u32)data-(u32)peer;
    if (!data || offset<64 || offset>Z72_SLAVE_MAX_IMAGE-EXCEPTION_BYTES) return 0;
    z72_slave_peer_invalidate(data,64);
    if (data[0]==0x1b) z72_slave_peer_invalidate(data+64,EXCEPTION_BYTES-64);
    return data;
}

static void collect_exception(struct export_file *file,const char *key,
                              const volatile unsigned char *data)
{
    int complete;
    u32 size=exception_length(data,&complete);
    const char *state=!data ? "unavailable" : !size ? "none" :
                      complete ? "present" : "incomplete";
    z72_diagnostics_text(&log,key,state);
    if (complete || size>1u) {
        file->data=data;
        file->size=size;
        if (!complete)
            z72_diagnostics_u32(&log,key[0]=='m' ? "master_partial_bytes" : "slave_partial_bytes",size);
    }
}

static int write_log(int file,const struct export_file *source)
{
    /* Card I/O needs local cacheable RAM, including for Flash and peer data. */
    static _Alignas(64) unsigned char chunk[4096];
    for (u32 offset=0;offset<source->size;) {
        u32 size=source->size-offset;
        u32 actual=0;
        const void *data;
        if (source->data==(const volatile unsigned char *)log.bytes) {
            if (size>65536u) size=65536u;
            data=log.bytes+offset;
        } else {
            if (size>sizeof(chunk)) size=sizeof(chunk);
            for (u32 i=0;i<size;++i) chunk[i]=source->data[offset+i];
            data=chunk;
        }
        struct { u32 kind; const void *data; u32 capacity; } request={1,data,size};
        CALL(0x1034f9edu,void,const void *,u32)(data,(size+63u)&~63u);
        if (CALL(0x105bea79u,u32,int,void *,u32,u32 *)(file,&request,size,&actual) || actual!=size)
            return 0;
        offset+=size;
    }
    return 1;
}

static int save_log(char drive)
{
    struct export_file files[3]={0};
    static const char *const names[]={"Z72DG000","EXMAS000","EXSLA000"};
    append(&log,"\r\n[exception]\r\n");
    collect_exception(&files[1],"master",(const volatile unsigned char *)0x12960000u);
    collect_exception(&files[2],"slave",slave_exception());
    if (log.overflow || !extension_settings_directory_ready(drive)) return 0;
    files[0].data=(const volatile unsigned char *)log.bytes;
    files[0].size=log.size;
    for (u32 i=0;i<1000;++i) {
        u32 j=0;
        for (;j<3;++j) {
            /* A previous interrupted export may have left only a sidecar. */
            char *digits=extension_settings_path(files[j].path,names[j],"LOG")+5;
            char *temp_digits=extension_settings_path(files[j].temp,names[j],"TMP")+5;
            digits[0]=temp_digits[0]=(char)('0'+i/100);
            digits[1]=temp_digits[1]=(char)('0'+i/10%10);
            digits[2]=temp_digits[2]=(char)('0'+i%10);
            u32 status=file_status(files[j].path);
            if (status==FILE_OK) break;
            if (status!=FILE_MISSING) return 0;
            status=file_status(files[j].temp);
            if (status==FILE_OK) break;
            if (status!=FILE_MISSING) return 0;
        }
        if (j<3) continue;

        /* Publish the diagnostic index last, after both optional records. */
        for (j=3;j>0;--j) {
            struct export_file *out=&files[j-1];
            if (!out->size) continue;
            int file=CALL(0x105beb2bu,int,const char *,u32)(out->temp,0);
            if (file<0) return 0;
            int wrote=write_log(file,out);
            u32 closed=CALL(0x105be9ddu,u32,int)(file);
            if (!wrote || closed || CALL(0x105beb5bu,u32,const char *,const char *)(out->temp,out->path)) {
                CALL(0x105beb81u,u32,const char *)(out->temp);
                return 0;
            }
        }
        return 1;
    }
    return 0;
}

static int feedback_active(void)
{
    return feedback_visible && CALL(0x1063c2b3u,u32,void)()==SETUP_PAGE;
}

static void reset_feedback_on_leave(void)
{
    if (*(const volatile unsigned char *)MENU_STATE==1 && feedback_active()) return;
    feedback_visible=0;
    z72_setup_menu_refresh_status(&setup);
}

static const struct z72_menu_input_client menu_input={
    .active=feedback_active,.after=reset_feedback_on_leave
};

static u32 export_log(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    feedback_visible=0;
    z72_setup_menu_refresh_status(&setup);
    char drive=extension_settings_module_drive();
    int saved=0;
    if (drive=='A' || drive=='B') {
        collect_log(drive);
        saved=save_log(drive);
    }
    feedback_visible=saved;
    /* Native confirmation redraws the row from its descriptor. */
    z72_setup_menu_refresh_status(&setup);
    return 0;
}

static u32 status(void) { return feedback_visible ? ICON_OK : ICON_DASHES; }

static struct z72_menu_page bind(u32 first,z72_open_setup_choice opener)
{
    (void)first; (void)opener;
    return (struct z72_menu_page){0};
}

/* Stock C 1.70 outline addresses, with supplemental glyphs for 匯 and 志. */
static const struct z72_menu_glyph glyphs[]={
    {0x0000,207,0x109f3a34u},
    {0x51fa,128,0x109fc719u},
    {0x532f,sizeof(diagnostics_u532f),(u32)diagnostics_u532f},
    {0x5bfc,235,0x109fe697u},
    {0x5fd7,sizeof(diagnostics_u5fd7),(u32)diagnostics_u5fd7},
    {0x65e5,91,0x10a176b4u},
    {0x8a18,322,0x109a1e60u},
    {0x9304,547,0x109c49abu},
};
static const unsigned short font_labels[]={0};
static const struct z72_menu_font font={
    glyphs,sizeof(glyphs)/sizeof(*glyphs),font_labels,sizeof(font_labels)/sizeof(*font_labels)
};

static const struct z72_feature_setup setup={
    .group=Z72_SETUP_BOTTOM_GROUP,.labels={u"Export log",u"导出日志",u"匯出記錄"},
    .open=export_log,.value=status,.bind_page=bind,.menu_font=&font
};
__attribute__((visibility("hidden"))) const struct z72_feature z72_diagnostics={
    .setup=&setup,.menu_input=&menu_input,.diagnostics=&z72_boot_diagnostics
};
