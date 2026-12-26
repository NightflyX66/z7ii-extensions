/* SPDX-License-Identifier: MIT */
#include "send_gatt_read.h"
#include "session.h"

#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))

enum { GATT_CONTEXT=0xb1379604u, GATT_CLIENT=GATT_CONTEXT+0xdcu };
enum { ATT_READ=0x0f08u, ATT_READ_BLOB=0x0f0au, ATT_QUEUED=2u, READ_TIMEOUT_MS=8000u };
typedef void (*gatt_event)(void *context,const u32 *event);
#define CLIENT_CALLBACK (*(gatt_event volatile *)(GATT_CLIENT+0x0cu))
#define ORIGINAL_CLIENT_CALLBACK ((gatt_event)0xb106ee5fu)

static unsigned char fragment[MTA_OFFER_BYTES];
static volatile u32 expected,complete,more;
static volatile int fragment_bytes;

static void read_complete(void *context,const u32 *event)
{
    if ((u32)context!=GATT_CONTEXT || !expected || event[0]!=expected) {
        ORIGINAL_CLIENT_CALLBACK(context,event);
        return;
    }
    if (complete) return;

    fragment_bytes=-1;
    more=0;
    if (!event[1]) {
        const u32 size=*(const unsigned short *)(GATT_CLIENT+0x2cu);
        const unsigned char *data=*(const unsigned char *const *)(GATT_CLIENT+0x30u);
        if (data && size<=sizeof(fragment)) {
            for (u32 i=0;i<size;++i) fragment[i]=data[i];
            fragment_bytes=(int)size;
            more=*(const u32 *)(GATT_CLIENT+0x34u)!=0;
        }
    }
    complete=1;
}

static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }

int mta_send_read_characteristic(unsigned short handle,unsigned char *out,u32 capacity,
                                 int (*active)(void *),void *context)
{
    if (!handle || !out || !capacity || capacity>MTA_OFFER_BYTES || !active || !active(context)) return -1;
    NATIVE(0xb101dedbu,void,void)();
    const int owned=CLIENT_CALLBACK==ORIGINAL_CLIENT_CALLBACK &&
        (*(const volatile u32 *)(GATT_CONTEXT+4u)&0x003f0038u)==0x20u;
    if (owned) CLIENT_CALLBACK=read_complete;
    NATIVE(0xb101dee7u,void,void)();
    if (!owned) return -1;

    int result=-1;
    u32 copied=0;
    const u32 started=tick();
    do {
        NATIVE(0xb101dedbu,void,void)();
        complete=0;
        expected=copied ? ATT_READ_BLOB : ATT_READ;
        *(volatile unsigned short *)(GATT_CLIENT+0x10u)=handle;
        *(volatile unsigned short *)(GATT_CLIENT+0x12u)=(unsigned short)copied;
        const u32 queued=NATIVE(copied ? 0xb1049cf3u : 0xb1049c97u,u32,u32)(GATT_CLIENT);
        NATIVE(0xb101dee7u,void,void)();
        if (queued!=ATT_QUEUED) break;
        while (!complete && active(context) && tick()-started<READ_TIMEOUT_MS)
            NATIVE(0xb10a5f68u,u32,u32)(10u);
        if (!complete || !active(context) || fragment_bytes<0 || (u32)fragment_bytes>capacity-copied) break;
        const u32 size=(u32)fragment_bytes;
        for (u32 i=0;i<size;++i) out[copied+i]=fragment[i];
        copied+=size;
        if (!more) {
            result=(int)copied;
            break;
        }
        if (!size || copied==capacity) break;
    } while (tick()-started<READ_TIMEOUT_MS);

    NATIVE(0xb101dedbu,void,void)();
    expected=0;
    if (CLIENT_CALLBACK==read_complete) CLIENT_CALLBACK=ORIGINAL_CLIENT_CALLBACK;
    NATIVE(0xb101dee7u,void,void)();
    mta_wipe(fragment,sizeof(fragment));
    if (result<0) mta_wipe(out,copied);
    return result;
}
