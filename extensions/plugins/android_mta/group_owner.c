/* SPDX-License-Identifier: MIT */
#include "group_owner.h"
#include "send_ipc.h"
#include "wireless_aux.h"

#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))
#define WORD(address) (*(volatile u32 *)(address))
#define BYTE(address) (*(volatile unsigned char *)(address))

enum { BEACON=1, PROBE_RESPONSE=2, ASSOCIATION_RESPONSE=4, ALL_FRAMES=7 };
enum { AP_INITIALIZED=1, AP_READY=2, AP_ASSOCIATED=3, AP_PROFILE_BYTES=128 };
#define AP_STATE WORD(0xb12007f0u)

struct ap_profile {
    unsigned char channel, reserved0[3];
    u32 security;
    char ssid[36], passphrase[68];
    unsigned char ip[4], mask[4], first_lease[4];
    unsigned char dhcp, disable_ht, channel_selection, reserved1;
};
_Static_assert(sizeof(struct ap_profile)==AP_PROFILE_BYTES,"C 1.70 AP config size");
_Static_assert(__builtin_offsetof(struct ap_profile,passphrase)==0x2c,"C 1.70 AP passphrase ABI");
_Static_assert(__builtin_offsetof(struct ap_profile,dhcp)==0x7c,"C 1.70 AP DHCP ABI");

static int copy_credential(char *out,u32 capacity,const char *in,u32 input_capacity,u32 minimum)
{
    u32 length=0;
    while (length<input_capacity && in[length]) {
        const unsigned char ch=(unsigned char)in[length];
        if (length+1u>=capacity || ch<32u || ch>126u) return 0;
        out[length++]=(char)ch;
    }
    return length<input_capacity && length>=minimum;
}

static int unicast(const unsigned char mac[6])
{
    return !(mac[0]&1u) && (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
}

static u32 group_frequency(void)
{
    unsigned short chanspec=0;
    /* This native getter returns the primary channel even at 40/80 MHz. */
    if (NATIVE(0xb10b2b93u,u32,unsigned short *)(&chanspec)) return 0;
    const u32 channel=chanspec&255u,band=chanspec&0xc000u;
    if (band==0xc000u && channel>=32u && channel<=177u) return 5000u+5u*channel;
    if (!band && channel>=1u && channel<=14u) return channel==14u ? 2484u : 2407u+5u*channel;
    return 0;
}

static int group_ie(const struct mta_group_owner *owner,u32 frame,int add)
{
    static const char name[]="Nikon Z7II";
    /* Wi-Fi Alliance P2P attribute numbers. Device Capability is empty
     * because this group uses a single pre-provisioned client. */
    unsigned char ie[52]={0xdd,0,0x50,0x6f,0x9a,0x09};
    u32 length=6;
    if (frame==ASSOCIATION_RESPONSE) {
        ie[length++]=0;
        ie[length++]=1;
        ie[length++]=0;
        ie[length++]=0;
    } else {
        ie[length++]=2;
        ie[length++]=2;
        ie[length++]=0;
        ie[length++]=0;
        ie[length++]=1;
        ie[length++]=frame==BEACON ? 3 : 13;
        ie[length++]=frame==BEACON ? 6 : 17u+4u+sizeof(name)-1u;
        ie[length++]=0;
        for (u32 i=0;i<sizeof(owner->address);++i) ie[length++]=owner->address[i];
        if (frame==PROBE_RESPONSE) {
            /* WSC primary device type 7-0050F204-1, digital still camera. */
            static const unsigned char device[]={0,0, 0,7,0,0x50,0xf2,4,0,1, 0,
                                                 0x10,0x11,0,sizeof(name)-1u};
            for (u32 i=0;i<sizeof(device);++i) ie[length++]=device[i];
            for (u32 i=0;i<sizeof(name)-1u;++i) ie[length++]=(unsigned char)name[i];
        }
    }
    ie[1]=(unsigned char)(length-2u);
    return !NATIVE(0xb10bfd49u,int,const void *,u32,u32,u32,u32,u32)(ie,length,frame,0,0,(u32)add);
}

int mta_go_stop(struct mta_group_owner *owner)
{
    if (!owner->owned) return 1;
    for (u32 frame=BEACON;frame<=ASSOCIATION_RESPONSE;frame<<=1)
        if ((owner->attributes&frame) && group_ie(owner,frame,0)) owner->attributes&=(unsigned char)~frame;
    u32 request[2]={0,0};
    if (owner->ap_requested) NATIVE(0xb1071a7du,u32,u32,u32 *)(0,request);
    if (owner->initialized_here) NATIVE(0xb10715fbu,u32,u32,u32 *)(0,request);
    if (AP_STATE!=(owner->initialized_here ? 0u : AP_INITIALIZED) ||
        (!owner->initialized_here && owner->attributes)) return 0;
    WORD(0xb1200808u)=owner->country;
    WORD(0xb120080cu)=owner->revision;
    BYTE(0xb12007ecu)=owner->country_flag;
    mta_wipe(owner,sizeof(*owner));
    return 1;
}

int mta_go_start(struct mta_group_owner *owner,const struct mta_group *group,int pairing_ap,
                 volatile struct mta_send_job_report *report)
{
    const u32 entry=AP_STATE;
    report->ap_entry_state=entry;
    if (owner->owned || (entry && !(entry==AP_INITIALIZED && pairing_ap)) ||
        WORD(0xb1200820u) || WORD(0xb1200844u)) return 0;
    static const unsigned char prefix[]="DIRECT-";
    for (u32 i=0;i<sizeof(prefix)-1u;++i) if ((unsigned char)group->ssid[i]!=prefix[i]) return 0;
    struct ap_profile profile;
    mta_wipe(&profile,sizeof(profile));
    if (!copy_credential(profile.ssid,33,group->ssid,sizeof(group->ssid),9) ||
        !copy_credential(profile.passphrase,64,group->passphrase,sizeof(group->passphrase),8)) {
        mta_wipe(&profile,sizeof(profile));
        return 0;
    }
    profile.channel=MTA_GO_CHANNEL;
    profile.security=1;
    profile.ip[0]=192;
    profile.ip[1]=168;
    profile.ip[2]=49;
    profile.ip[3]=1;
    for (u32 i=0;i<4u;++i) {
        profile.mask[i]=i<3u ? 255 : 0;
        profile.first_lease[i]=profile.ip[i];
    }
    profile.first_lease[3]=2;
    profile.dhcp=1;
    owner->country=WORD(0xb1200808u);
    owner->revision=WORD(0xb120080cu);
    owner->country_flag=BYTE(0xb12007ecu);
    owner->owned=1;
    u32 request[2]={0,1};
    if (!entry) {
        owner->initialized_here=1;
        NATIVE(0xb107149du,u32,u32,u32 *)(0,request);
    }
    const u32 initialized=AP_STATE;
    report->ap_init_state=initialized;
    if (initialized==AP_INITIALIZED) {
        request[1]=(u32)&profile;
        owner->ap_requested=1;
        /* Apply the same region and bandwidth preferences as the stock AP.
         * The shared service dispatcher is only for the normal hotspot. */
        z72_wifi_aux_ap(0,request);
    }
    mta_wipe(&profile,sizeof(profile));
    const u32 state=AP_STATE;
    report->ap_group_state=state;
    if ((state==AP_READY || state==AP_ASSOCIATED) &&
        !NATIVE(0xb10bfa97u,int,void *,u32,u32,u32)(owner->address,0,0,0) && unicast(owner->address)) {
        owner->frequency=group_frequency();
        if (!owner->frequency) return 0;
        report->frequency_mhz=owner->frequency;
        for (u32 frame=BEACON;frame<=ASSOCIATION_RESPONSE;frame<<=1) {
            if (!group_ie(owner,frame,1)) break;
            owner->attributes|=(unsigned char)frame;
        }
        if (owner->attributes==ALL_FRAMES) return 1;
    }
    return 0;
}
