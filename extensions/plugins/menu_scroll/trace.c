/* SPDX-License-Identifier: MIT */
/* C 1.70 test builds only. Never hold a card handle between batches. */
#include "menu_scroll_trace.h"
#if Z72_MENU_SCROLL_TRACE
#include "diagnostics.h"
#include "extension_settings.h"
#include "features.h"
#include "native_task.h"
#include "nef_file.h"
#include "photo_capture_state.h"
#include "version.h"
#include "card_read.h"

typedef z72_u32 u32;
#define BYTE(a) (*(volatile unsigned char *)(a))
#define WORD(a) (*(volatile u32 *)(a))
#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_ACQUIRE)
#define STORE(v,n) __atomic_store_n(&(v),(n),__ATOMIC_RELEASE)

enum {
    ROWS=4096, BATCH=32768, MAX_LINE=192, MAX_BYTES=8*1024*1024,
    MISSING=0x043a0084u, MENU_STATE=0xb1824f0cu
};
enum { OFF=0, STARTING, RUNNING, UNAVAILABLE, LIMIT };
struct row {
    u32 time,session,lost;
    const char *tag;
    int fields[8];
};

static struct row queue[ROWS];
static u32 worker_state,writer,head,tail,dropped;
static u32 session,opened,heartbeat,last_motion;
static u32 saved,failures,save_ms,number;
static u32 next_number;
static _Alignas(64) char batch[BATCH];
static const char header[]="build,seq,ms,session,event,a,b,c,d,e,f,g,h,dropped\r\n";

static u32 tick(void) { return Z72_CARD_CALL(0x1062e59du,u32,void)(); }
static int in_menu(void)
{
    unsigned state=BYTE(MENU_STATE);
    return state>=1 && state<=3;
}

/* The input, menu and display tasks can preempt each other. Never spin
 * behind a preempted producer. Publish head only after the row is complete.
 * The consumer holds tail until the entire batch is safely closed. */
static void put(u32 ms,const char *tag,const int *fields)
{
    u32 n=LOAD(head);
    if (n-LOAD(tail)>=ROWS) {
        __atomic_fetch_add(&dropped,1,__ATOMIC_RELAXED);
        return;
    }
    struct row *r=&queue[n%ROWS];
    r->time=ms;
    r->session=session;
    r->tag=tag;
    r->lost=LOAD(dropped);
    for (int i=0;i<8;++i) r->fields[i]=fields ? fields[i] : 0;
    STORE(head,n+1);
}

void z72_scroll_trace_record(const char *tag,const int *fields)
{
    if (LOAD(worker_state)!=RUNNING) return;
    if (__atomic_exchange_n(&writer,1,__ATOMIC_ACQUIRE)) {
        if (tag) __atomic_fetch_add(&dropped,1,__ATOMIC_RELAXED);
        return;
    }
    int active=in_menu();
    if (active || LOAD(opened)) {
        u32 ms=tick();
        if (!LOAD(opened)) {
            ++session;
            heartbeat=ms;
            STORE(last_motion,ms);
            STORE(opened,1);
            put(ms,"OPEN",0);
        }
        if (!active) {
            put(ms,"CLOSE",0);
            STORE(opened,0);
        } else if (tag) {
            put(ms,tag,fields);
            STORE(last_motion,ms);
        } else if (ms-heartbeat>=1000) {
            heartbeat=ms;
            put(ms,"HEARTBEAT",(const int[8]){LOAD(head)-LOAD(tail),LOAD(saved),
                                              LOAD(save_ms),LOAD(failures)});
        }
    }
    STORE(writer,0);
}

/* Before the native touch queue and before display scaling. Record only
 * gesture classification and relative travel. A tap has no coordinates. */
void z72_scroll_trace_input(const u32 *event)
{
    if (!event || !in_menu()) return;
    const unsigned char *p=(const unsigned char *)event;
    const short *point=(const short *)(p+0x12),*start=(const short *)(p+0x28);
    int motion=(p[9]==2 || p[9]==3) && point[0]>=0 && point[0]<1024 && point[1]>=0 &&
               point[1]<682 && (point[0] || point[1]);
    SCROLL_TRACE("RAW",p[9],p[8],p[10],event[14]==1,
                 motion ? point[0]-start[0] : 0,motion ? start[1]-point[1] : 0,motion);
}

/* Use the same capture guards as menu screenshots. The only destination
 * for this test is the SD card that supplied the running module. */
static int can_write(void)
{
    if (extension_settings_module_drive()!='B' || z72_photo_powering_off() ||
        WORD(0xb25519b8u) || WORD(0xb18698e8u) || z72_photo_capture_owned(0)) return 0;
    if (z72_photo_capture_idle()) return 1;
    return in_menu() && BYTE(0xb23f6a80u)==4 && !BYTE(0xb23f6a81u) &&
        !BYTE(0xb1869364u) && !BYTE(0xb1869365u) && !BYTE(0xb186936bu) &&
        !WORD(0xb18693a8u) && !WORD(0xb18693acu);
}

static char *text(char *out,const char *s)
{
    while (*s) *out++=*s++;
    return out;
}

static char *column(char *out,u32 n)
{
    char digits[10];
    unsigned count=0;
    do {
        digits[count++]=(char)('0'+n%10);
        n/=10;
    } while (n);
    while (count) *out++=digits[--count];
    *out++=',';
    return out;
}

static char *format(char *p,const struct row *r,u32 seq)
{
    p=text(p,Z72_MODULE_VERSION ",");
    p=column(p,seq);
    p=column(p,r->time);
    p=column(p,r->session);
    p=text(p,r->tag);
    *p++=',';
    for (int i=0;i<8;++i) {
        int value=r->fields[i];
        if (value<0) *p++='-';
        p=column(p,value<0 ? 0u-(u32)value : (u32)value);
    }
    p=column(p,r->lost);
    p[-1]='\r';
    *p++='\n';
    return p;
}

static u32 status(const char *path)
{
    u32 file[10]={0};
    Z72_CARD_CALL(0x104d3c01u,void,u32 *,const char *)(file,path);
    u32 result=Z72_CARD_CALL(0x104d3c05u,u32,u32 *,u32,u32)(file,0,0);
    if (result==FS_OK && !card_close(file)) return 0;
    return result;
}

static char path[Z72_SETTINGS_PATH_BYTES];
static u32 file_size;
static _Alignas(64) char prefix[128],check[128];
static u32 prefix_size;

static void make_path(char *out,u32 index,const char *ext)
{
    char *p=extension_settings_path(out,"Z72SC000",ext);
    for (int j=7;j>=5;--j) {
        p[j]=(char)('0'+index%10);
        index/=10;
    }
}

/* A fresh boot always reserves a new name. Skip interrupted writes too. */
static int create_file(u32 bytes)
{
    char temp[Z72_SETTINGS_PATH_BYTES];
    if (!extension_settings_directory_ready('B')) return 0;
    for (;next_number<1000;++next_number) {
        if (!can_write()) return 0;
        make_path(path,next_number,"CSV");
        make_path(temp,next_number,"TMP");
        u32 st=status(path);
        if (st==FS_OK) continue;
        if (st!=MISSING) return 0;
        st=status(temp);
        if (st==FS_OK) continue;
        if (st!=MISSING || !can_write()) return 0;
        int file=Z72_CARD_CALL(0x105beb2bu,int,const char *,u32)(temp,0);
        if (file<0) return 0;
        u32 actual=0;
        struct { u32 kind; char *data; u32 capacity; } request={1,batch,bytes};
        publish(batch,(bytes+63u)&~63u);
        u32 error=Z72_CARD_CALL(0x105bea79u,u32,int,void *,u32,u32 *)(file,&request,bytes,&actual);
        u32 closed=Z72_CARD_CALL(0x105be9ddu,u32,int)(file);
        if (error || actual!=bytes || closed || !can_write() || status(path)!=MISSING ||
            Z72_CARD_CALL(0x105beb5bu,u32,const char *,const char *)(temp,path)) return 0;
        prefix_size=bytes<sizeof(prefix) ? bytes : sizeof(prefix);
        for (unsigned i=0;i<prefix_size;++i) prefix[i]=batch[i];
        file_size=bytes;
        STORE(number,next_number++);
        return 1;
    }
    STORE(worker_state,LIMIT);
    return 0;
}

/* Append only to our own current file at its exact prior EOF. If the
 * card changed or a write was interrupted, resume in a fresh numbered CSV. */
static int append_file(u32 bytes)
{
    u32 file[10]={0};
    if (!nx_open(file,path)) return 0;
    int ok=file[6]==file_size && !file[7] && nx_read(file,0,check,prefix_size);
    for (unsigned i=0;ok && i<prefix_size;++i) ok=check[i]==prefix[i];
    if (ok) ok=can_write() && nx_write(file,file_size,batch,bytes);
    if (!nx_close(file) || !ok) return 0;
    file_size+=bytes;
    return 1;
}

static void flush(void)
{
    u32 start=LOAD(tail),end=LOAD(head),n=start;
    char *out=batch;
    if (!file_size) out=text(out,header);
    while (n!=end && (u32)(out-batch)<=BATCH-MAX_LINE) {
        out=format(out,&queue[n%ROWS],n);
        ++n;
    }
    u32 bytes=out-batch;
    if (bytes>MAX_BYTES-LOAD(saved)) {
        STORE(worker_state,LIMIT);
        return;
    }
    u32 begin=tick();
    if (file_size ? append_file(bytes) : create_file(bytes)) {
        STORE(saved,LOAD(saved)+bytes);
        STORE(tail,n);
    } else {
        file_size=0;
        __atomic_fetch_add(&failures,1,__ATOMIC_RELAXED);
    }
    STORE(save_ms,tick()-begin);
}

static void worker(void *unused)
{
    (void)unused;
    u32 last_save=tick();
    for (;;) {
        if (LOAD(worker_state)==LIMIT) {
            Z72_CARD_CALL(0x103dc539u,void,u32)(1000);
            continue;
        }
        z72_scroll_trace_record(0,0);
        int open=LOAD(opened);
        int moving=open && z72_scroll_trace_display();
        u32 ms=tick(),pending=LOAD(head)-LOAD(tail);
        if (!pending) last_save=ms;
        /* Prefer a break between gestures. Bound the wait during continuous
         * swiping, and drain the remainder immediately on menu exit. */
        if (pending && LOAD(worker_state)==RUNNING && (!open || pending>=ROWS/2 ||
            ms-last_save>=4000 || (ms-last_save>=1500 && ms-LOAD(last_motion)>=200)) &&
            can_write()) {
            u32 before=LOAD(failures);
            flush();
            last_save=tick();
            if (before!=LOAD(failures)) {
                Z72_CARD_CALL(0x103dc539u,void,u32)(1000);
                continue;
            }
        }
        Z72_CARD_CALL(0x103dc539u,void,u32)(moving ? 16 : open || pending ? 40 : 100);
    }
}

void z72_scroll_trace_start(void)
{
    static _Alignas(4) unsigned char descriptor[28];
    static u32 control[8];
    if (LOAD(worker_state)!=OFF || extension_settings_module_drive()!='B') return;
    STORE(worker_state,STARTING);
    const unsigned char *original=z72_native_task_template();
    int ok=original && z72_native_task_start(original,descriptor,control,worker,1);
    STORE(worker_state,ok ? RUNNING : UNAVAILABLE);
}

void z72_scroll_trace_collect(struct z72_diagnostic_log *log)
{
    z72_diagnostics_u32(log,"trace_state",LOAD(worker_state));
    z72_diagnostics_u32(log,"trace_file",LOAD(number));
    z72_diagnostics_u32(log,"trace_bytes",LOAD(saved));
    z72_diagnostics_u32(log,"trace_dropped",LOAD(dropped));
    z72_diagnostics_u32(log,"trace_errors",LOAD(failures));
    z72_diagnostics_u32(log,"trace_save_ms",LOAD(save_ms));
}
#endif
