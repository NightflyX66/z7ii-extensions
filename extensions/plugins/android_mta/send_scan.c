/* SPDX-License-Identifier: MIT */
#include "send_scan.h"

#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))

enum { ME_LE_ADV_REPORT=0x0e07, ADV_IND=0, SCAN_RESPONSE_TYPE=4, AD_BYTES=31 };
enum { ADV_ADDRESS_OFFSET=13, ADV_TYPE_OFFSET=28, ADV_LENGTH_OFFSET=29, ADV_DATA_OFFSET=30, ADV_RSSI_OFFSET=61 };

typedef void (*native_le_event)(void *context,const unsigned char *event);
#define BLE_EVENT (*(native_le_event volatile *)0xb136fa1cu)
#define ORIGINAL_EVENT ((native_le_event)0xb10349d9u)

struct scan_window { unsigned short interval,window; };
#define LE_SCAN_TYPE (*(volatile unsigned char *)0xb136fa84u)
#define LE_SCAN_NORMAL (*(volatile struct scan_window *)0xb136fa86u)
#define LE_SCAN_BACKGROUND (*(volatile struct scan_window *)0xb136fa90u)
#define LE_SCAN_CURRENT (*(const volatile struct scan_window *)0xb136fab4u)
#define LE_SCAN_LIST (*(const volatile u32 *)0xb136fa08u)

static struct mta_send_peer peers[MTA_SEND_PEERS];
static u32 peer_count;
static volatile u32 reports;
static int scan_owned;
static unsigned char saved_type;
static struct scan_window saved_normal,saved_background;

static int same_bytes(const unsigned char *a,const unsigned char *b,u32 bytes)
{
    for (u32 i=0;i<bytes;++i) if (a[i]!=b[i]) return 0;
    return 1;
}

static void record_advertisement(const unsigned char *event)
{
    static const unsigned char uuid[]={0x89,0x67,0x45,0x23,0x81,0,0,0x80,0,0x10,0,0,0x31,0x33,0,0};
    const unsigned char *address=event+ADV_ADDRESS_OFFSET;
    const unsigned char *data=event+ADV_DATA_OFFSET;
    const u32 type=event[ADV_TYPE_OFFSET], bytes=event[ADV_LENGTH_OFFSET];
    if ((type!=ADV_IND && type!=SCAN_RESPONSE_TYPE) || !bytes || bytes>AD_BYTES || address[6]>3u) return;

    int matched=0;
    const unsigned char *name=0;
    for (u32 i=0;i<bytes;) {
        const u32 length=data[i++];
        if (!length) break;
        if (length>bytes-i) return;
        if (type==ADV_IND && (data[i]==6u || data[i]==7u) && (length-1u)%sizeof(uuid)==0) {
            for (u32 offset=1;offset<length;offset+=sizeof(uuid))
                matched|=same_bytes(data+i+offset,uuid,sizeof(uuid));
        }
        if (type==SCAN_RESPONSE_TYPE && length==30u && data[i]==0x16u && data[i+1u]==0xffu && data[i+2u]==0xffu)
            name=data+i+13u;
        i+=length;
    }
    if (!matched && !name) return;

    u32 index=0;
    while (index<peer_count && !same_bytes(address,peers[index].address,sizeof(peers[index].address))) ++index;
    if (index==peer_count) {
        if (!matched || peer_count==MTA_SEND_PEERS) return;
        ++peer_count;
        for (u32 i=0;i<sizeof(peers[index].address);++i) peers[index].address[i]=address[i];
        peers[index].name[0]=0;
    }
    peers[index].rssi=(signed char)event[ADV_RSSI_OFFSET];
    if (name) {
        u32 i=0;
        while (i<MTA_PEER_NAME_BYTES && name[i]) {
            peers[index].name[i]=(char)name[i];
            ++i;
        }
        peers[index].name[i]=0;
    }
}

static void scan_event(void *context,const unsigned char *event)
{
    if (*(const u32 *)event==ME_LE_ADV_REPORT && !event[12]) {
        NATIVE(0xb101dedbu,void,void)();
        if (scan_owned) {
            ++reports;
            record_advertisement(event);
        }
        NATIVE(0xb101dee7u,void,void)();
    }
    ORIGINAL_EVENT(context,event);
}

int mta_send_scan_start(void)
{
    NATIVE(0xb101dedbu,void,void)();
    const int ready=!scan_owned && BLE_EVENT==ORIGINAL_EVENT && *(const volatile u32 *)0xb13673e0u &&
        LE_SCAN_LIST==0xb136fa08u;
    if (ready) {
        /* The native manager can select either profile during this scan.
         * Use its normal 30 ms continuous interval in both cases. */
        const struct scan_window continuous={0x30,0x30};
        saved_type=LE_SCAN_TYPE;
        saved_normal=LE_SCAN_NORMAL;
        saved_background=LE_SCAN_BACKGROUND;
        LE_SCAN_TYPE=1;
        LE_SCAN_NORMAL=continuous;
        LE_SCAN_BACKGROUND=continuous;
        peer_count=0;
        reports=0;
        scan_owned=1;
        BLE_EVENT=scan_event;
    }
    NATIVE(0xb101dee7u,void,void)();
    if (!ready) return 0;
    if (!NATIVE(0xb102fd67u,u32,void)()) return 1;
    mta_send_scan_stop();
    return 0;
}

u32 mta_send_scan_peers(struct mta_send_peer out[MTA_SEND_PEERS])
{
    NATIVE(0xb101dedbu,void,void)();
    const u32 count=peer_count;
    for (u32 i=0;i<count;++i) out[i]=peers[i];
    NATIVE(0xb101dee7u,void,void)();
    return count;
}

u32 mta_send_scan_reports(void) { return reports; }

u32 mta_send_scan_params(void)
{
    NATIVE(0xb101dedbu,void,void)();
    const struct scan_window current=LE_SCAN_CURRENT;
    NATIVE(0xb101dee7u,void,void)();
    return ((u32)current.interval<<16)|current.window;
}

int mta_send_scan_stop(void)
{
    if (!scan_owned) return 1;
    NATIVE(0xb101dedbu,void,void)();
    const int owned=BLE_EVENT==scan_event;
    const int registered=owned && NATIVE(0xb103aea5u,int,u32,u32)(0xb136fa08u,0xb1367450u);
    NATIVE(0xb101dee7u,void,void)();
    const int stopped=!registered || !NATIVE(0xb102fd95u,u32,void)();
    NATIVE(0xb101dedbu,void,void)();
    LE_SCAN_TYPE=saved_type;
    LE_SCAN_NORMAL=saved_normal;
    LE_SCAN_BACKGROUND=saved_background;
    if (BLE_EVENT==scan_event) BLE_EVENT=ORIGINAL_EVENT;
    scan_owned=0;
    NATIVE(0xb101dee7u,void,void)();
    return stopped;
}
