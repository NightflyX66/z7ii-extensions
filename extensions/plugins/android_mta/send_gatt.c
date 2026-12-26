/* SPDX-License-Identifier: MIT */
#include "send_gatt.h"
#include "send_gatt_read.h"
#include "session.h"

#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))
typedef void (*ble_event)(u32,u32,u32);
#define BLE_EVENT (*(ble_event volatile *)0xb13673e4u)
/* The BLE service registers this dispatcher here. It calls the IPC listener
 * through 0xb1367558, which remains owned by the firmware. */
#define STOCK_EVENT ((ble_event)0xb102fc49u)
enum { GATT=0xb1379604u, CONNECTION=GATT+0x24u, CMGR_LINKS=0xb136f9f8u };
#define FLAGS (*(volatile u32 *)(GATT+4u))
#define CONNECT_QUEUE (*(const volatile u32 *)CMGR_LINKS)
#define CONNECT_PROFILE (*(volatile struct connect_scan *)0xb136fa68u)
#define CONNECT_TIMING (*(const volatile unsigned short (*)[6])0xb136faa6u)
#define FILTER_POLICY (*(volatile unsigned char *)0xb136fa9cu)
#define SELECTIVE_SCAN (*(volatile unsigned char *)0xb136fb16u)

enum { CLIENT_ACTIVE=4, LINK_PENDING=8, CONNECTED=0x20, CONNECTING=0x18,
       BUSY=0x003f0038, QUEUED=2, DIRECT_CONNECT=3, LINK_TIMEOUT=8000 };
enum { LINK=0x2200, UNLINK, SERVICE, CHARACTERISTIC, READ, WRITE };
enum { FIND_SERVICE=2, FIND_STATUS, FIND_GROUP };
enum { ATT_NOT_FOUND=0x0a, NATIVE_NOT_FOUND=0x0d };

struct connect_scan {
    unsigned char mode,pad;
    unsigned short interval,slow_interval,window;
    u32 timeout;
    unsigned short background_interval,background_window;
    u32 background_timeout;
};
struct connect_params {
    struct connect_scan scan;
    unsigned short minimum,maximum,supervision,latency,event_minimum,event_maximum;
};

static struct connect_scan saved_scan;
static unsigned char saved_filter,saved_selective;
static int configured_link;

static unsigned char peer_address[7],write_data[MTA_OFFER_BYTES];
static unsigned short bounds[2],status_handle,group_handle;
static volatile unsigned short first,last;
static volatile u32 expected,result,done;
static int (*still_active)(void *);
static int owns_link;

static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }
static void pause(void) { NATIVE(0xb10a5f68u,u32,u32)(10u); }

static void receive_event(u32 event,u32 data,u32 app)
{
    if (app || event<LINK || event>WRITE) {
        STOCK_EVENT(event,data,app);
        return;
    }
    if (event==UNLINK && expected!=UNLINK) {
        result=data ? data : 1u;
        done=1;
    } else if (event==expected && !done) {
        const u32 *words=(const u32 *)data;
        result=event==WRITE || event==UNLINK ? data : data ? words[0] : 1u;
        if (!result && (event==SERVICE || event==CHARACTERISTIC)) {
            const unsigned short *handles=(const unsigned short *)(data+4u);
            first=handles[0];
            last=handles[1];
        }
        done=1;
    }
}

static void expect(u32 event)
{
    NATIVE(0xb101dedbu,void,void)();
    done=0;
    result=MTA_PENDING;
    first=last=0;
    expected=event;
    NATIVE(0xb101dee7u,void,void)();
}

static int wait_event(u32 queued,void *context,u32 timeout)
{
    if (queued!=QUEUED && queued) return 0;
    const u32 start=tick();
    while (!done && still_active(context) && tick()-start<timeout) pause();
    return done && !result && still_active(context);
}

static u32 connect_peer(void)
{
    /* Keep the same readiness and serialization checks as GATT Connect. */
    NATIVE(0xb101dfe1u,void,void)();
    if (!NATIVE(0xb1030663u,int,void)()) return 0x16;
    NATIVE(0xb101dedbu,void,void)();
    u32 status=NATIVE(0xb10307f3u,u32,void)();
    if (!status && CONNECT_QUEUE!=CMGR_LINKS) status=0x0b;
    if (!status) {
        /* CMGR mode 3 issues LE Create Connection for the selected address.
         * The stock GATT wrapper selects mode 1, using the filter accept list. */
        const struct connect_params direct={
            {DIRECT_CONNECT,0,0x30,0x30,0x30,LINK_TIMEOUT,0x30,0x30,LINK_TIMEOUT},
            CONNECT_TIMING[0],CONNECT_TIMING[1],CONNECT_TIMING[3],
            CONNECT_TIMING[2],CONNECT_TIMING[4],CONNECT_TIMING[5]
        };
        saved_scan=CONNECT_PROFILE;
        saved_filter=FILTER_POLICY;
        saved_selective=SELECTIVE_SCAN;
        status=NATIVE(0xb1035859u,u32,u32,const struct connect_params *)(CONNECTION,&direct);
        if (!status) {
            configured_link=1;
            const u32 was_active=FLAGS&CLIENT_ACTIVE;
            FLAGS|=CLIENT_ACTIVE;
            *(const unsigned char *volatile *)(GATT+0x20u)=peer_address;
            status=NATIVE(0xb1036a57u,u32,u32,const void *)(CONNECTION,peer_address);
            if (status==QUEUED) FLAGS|=LINK_PENDING;
            else if (!status) status=NATIVE(0xb106f7cfu,u32,u32,u32)(GATT,0);
            else if (!was_active) FLAGS&=~CLIENT_ACTIVE;
        }
    }
    NATIVE(0xb101dee7u,void,void)();
    return status;
}

static int find_uuid(u32 step,unsigned char id,void *context,volatile struct mta_send_gatt_report *report)
{
    const unsigned char uuid16[]={id,0x99};
    const unsigned char uuid128[]={0xfb,0x34,0x9b,0x5f,0x80,0,0,0x80,0,0x10,0,0,id,0x99,0,0};
    report->step=step;
    for (u32 size=2;;size=16) {
        const unsigned char *uuid=size==2 ? uuid16 : uuid128;
        expect(step==FIND_SERVICE ? SERVICE : CHARACTERISTIC);
        const u32 queued=step==FIND_SERVICE
            ? NATIVE(0xb102ffc9u,u32,u32,u32,const void *)(0,size,uuid)
            : NATIVE(0xb103001bu,u32,u32,const void *,u32,const void *)(0,bounds,size,uuid);
        report->submitted=queued;
        const int found=wait_event(queued,context,5000);
        report->completed=result;
        if (found) return 1;
        /* The native characteristic parser compares UUID width as well as value. */
        if (size==16 || !done || (result!=ATT_NOT_FOUND && result!=NATIVE_NOT_FOUND) ||
            (FLAGS&BUSY)!=CONNECTED || !still_active(context)) return 0;
    }
}

int mta_send_gatt_open(const unsigned char address[7],int (*active)(void *),void *context,
                      volatile struct mta_send_gatt_report *report)
{
    if (!active(context)) return 0;
    report->step=1;
    report->submitted=MTA_PENDING;
    report->completed=MTA_PENDING;
    NATIVE(0xb101dedbu,void,void)();
    report->blocked=(BLE_EVENT!=STOCK_EVENT ? 1u : 0u) | (FLAGS&BUSY ? 2u : 0u);
    const int available=!report->blocked;
    if (available) {
        BLE_EVENT=receive_event;
        owns_link=1;
    }
    NATIVE(0xb101dee7u,void,void)();
    if (!available) return 0;
    for (u32 i=0;i<sizeof(peer_address);++i) peer_address[i]=address[i];
    still_active=active;
    status_handle=group_handle=0;
    expect(LINK);
    const u32 queued=connect_peer();
    report->submitted=queued;
    const int connected=(!queued && (FLAGS&CONNECTED)) || wait_event(queued,context,LINK_TIMEOUT+3000u);
    report->completed=!queued && connected && !done ? 0 : result;
    if (!connected || !(FLAGS&CONNECTED) || !active(context)) return 0;

    if (!find_uuid(FIND_SERVICE,0x55,context,report) ||
        !first || last<=first) return 0;
    bounds[0]=first;
    bounds[1]=last;
    if (!find_uuid(FIND_STATUS,0x54,context,report) ||
        first<bounds[0] || last<=first || last>bounds[1]) return 0;
    status_handle=last;
    if (!find_uuid(FIND_GROUP,0x53,context,report) ||
        first<bounds[0] || last<=first || last>bounds[1]) return 0;
    group_handle=last;
    return group_handle!=status_handle;
}

int mta_send_gatt_status(void *context,unsigned char *data,u32 capacity)
{
    return mta_send_read_characteristic(status_handle,data,capacity,still_active,context);
}

int mta_send_gatt_group(void *context,const char *data,u32 bytes)
{
    if (!group_handle || !bytes || bytes>sizeof(write_data) || !still_active(context)) return 0;
    for (u32 i=0;i<bytes;++i) write_data[i]=(unsigned char)data[i];
    const unsigned short request[]={0,0,group_handle};
    expect(WRITE);
    return wait_event(NATIVE(0xb10300c3u,u32,u32,const void *,const void *,u32)
                      (0,request,write_data,bytes),context,12000);
}

int mta_send_gatt_close(volatile struct mta_send_gatt_report *report)
{
    if (!owns_link) return 1;
    const u32 start=tick();
    /* Let ATT attach to a link which completed as cancellation was requested. */
    while ((FLAGS&CONNECTING) && tick()-start<LINK_TIMEOUT+3000u) pause();
    const u32 unlink_start=tick();
    expect(UNLINK);
    while ((FLAGS&CONNECTED) && tick()-unlink_start<5000u) {
        report->close_submit=NATIVE(0xb102ff8bu,u32,u32)(0);
        if (report->close_submit==QUEUED) {
            while (!done && tick()-unlink_start<5000u) pause();
            break;
        }
        /* The native wrapper preserves the ATT queue's busy result. */
        if (report->close_submit!=0x0bu && report->close_submit!=0x22u) break;
        pause();
    }
    while ((FLAGS&(BUSY|CONNECTED)) && tick()-unlink_start<5000u) pause();
    NATIVE(0xb101dedbu,void,void)();
    report->close_flags=FLAGS;
    const int closed=!(FLAGS&(BUSY|CONNECTED)) && (!configured_link || CONNECT_QUEUE==CMGR_LINKS);
    if (configured_link && closed) {
        CONNECT_PROFILE=saved_scan;
        FILTER_POLICY=saved_filter;
        SELECTIVE_SCAN=saved_selective;
    }
    configured_link=0;
    if (BLE_EVENT==receive_event) BLE_EVENT=STOCK_EVENT;
    owns_link=0;
    expected=0;
    NATIVE(0xb101dee7u,void,void)();
    /* The stock radio teardown owns any timed-out write. Its buffer is static. */
    if (closed) mta_wipe(write_data,sizeof(write_data));
    return closed;
}
