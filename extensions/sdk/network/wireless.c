/* SPDX-License-Identifier: MIT */
#include "wireless.h"
#include "wireless_aux_blob.h"
#include "tcp_send_buffer.h"

typedef z72_u32 u32;
#define WORD(a) (*(volatile u32 *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

/* AP and STA commands use separate cached lines on ARM926. Initialization
 * and both disconnect routes sit on the AP line. */
static const struct { u32 address,command,original,offset; } routes[]={
    {0xb10d65f4u,3,0xb107182bu,WIFI_AUX_AP_OFFSET},
    {0xb10d664cu,14,0xb107225fu,WIFI_AUX_STA_OFFSET},
    {0xb10d65e4u,1,0xb107149du,WIFI_AUX_INIT_OFFSET},
    {0xb10d65ecu,2,0xb10715fbu,WIFI_AUX_RADIO_STOP_OFFSET},
    {0xb10d65fcu,4,0xb1071a7du,WIFI_AUX_AP_STOP_OFFSET}
};
enum { WIFI_AUX_BYTES=(WIFI_AUX_IMAGE_BYTES+WIFI_AUX_BSS_BYTES+63u)&~63u };
static unsigned char *wifi_aux;
static u32 installed;

int z72_wireless_available(void)
{
    return __atomic_load_n(&installed,__ATOMIC_ACQUIRE);
}

void *z72_wireless_shared(u32 offset)
{
    return z72_wireless_available() && offset<WIFI_AUX_BYTES ? wifi_aux+offset : 0;
}

static void publish(u32 offset,u32 value)
{
    if (!wifi_aux) return;
    volatile u32 *word=(volatile u32 *)(wifi_aux+offset);
    *word=value;
    CALL(0x1034f9edu,void,volatile void *,u32)(word,sizeof(*word));
}

void z72_wireless_set_options(u32 options) { publish(WIFI_AUX_CONTROL_OFFSET,options); }

static int invalidate_routes(void)
{
    u32 request[4]={routes[0].address&~31u,32,0,0};
    u32 ap=CALL(0x104ba045u,u32,u32,u32,void *,u32)(1,0,request,1);
    request[0]=routes[1].address&~31u;
    u32 sta=CALL(0x104ba045u,u32,u32,u32,void *,u32)(1,0,request,1);
    return !ap && !sta;
}

static unsigned char *allocate_wireless_image(void)
{
    /* ARM926 executes and reads from shared RAM, including when the main
     * module itself runs from the independent memory window. */
    for (u32 pool=0;pool<2u;++pool) {
        void *raw=CALL(0x1034fe31u,void *,u32,u32)(WIFI_AUX_BYTES+63u,pool);
        if (!raw) continue;
        const u32 address=((u32)raw+63u)&~63u;
        if (address>=TCP_SHARED_RAM_MIN && address<=TCP_SHARED_RAM_END-WIFI_AUX_BYTES)
            return (unsigned char *)address;
        CALL(0x1034fe7fu,void,void *)(raw);
    }
    return 0;
}

int z72_wireless_install(u32 fallback,u32 options)
{
    if (!CALL(0x104a1385u,u32,void)()) return 0;
    const u32 count=sizeof(routes)/sizeof(*routes);
    for (u32 i=0;i<count;++i)
        if (WORD(routes[i].address-4)!=routes[i].command ||
            WORD(routes[i].address)!=routes[i].original) return 0;
    /* Once an address is published, an in-flight callback may still hold it. */
    if (!wifi_aux) wifi_aux=allocate_wireless_image();
    if (!wifi_aux) return 0;
    for (u32 i=0;i<WIFI_AUX_IMAGE_BYTES;++i) wifi_aux[i]=wifi_aux_blob[i];
    for (u32 i=WIFI_AUX_IMAGE_BYTES;i<WIFI_AUX_BYTES;++i) wifi_aux[i]=0;
    for (u32 i=0;i<WIFI_AUX_RELOCATION_COUNT;++i)
        *(u32 *)(wifi_aux+wifi_aux_relocations[i])+=(u32)wifi_aux;
    WORD((u32)wifi_aux+WIFI_AUX_CONTROL_OFFSET)=fallback;
    CALL(0x1034f9edu,void,void *,u32)(wifi_aux,WIFI_AUX_BYTES);
    for (u32 i=0;i<count;++i) WORD(routes[i].address)=((u32)wifi_aux+routes[i].offset)|1u;
    __asm__ volatile("dsb sy" ::: "memory");
    if (!invalidate_routes()) {
        for (u32 i=0;i<count;++i) WORD(routes[i].address)=routes[i].original;
        __asm__ volatile("dsb sy" ::: "memory");
        invalidate_routes();
        return 0;
    }
    z72_wireless_set_options(options);
    publish(WIFI_AUX_ENABLE_OFFSET,1);
    __atomic_store_n(&installed,1,__ATOMIC_RELEASE);
    return 1;
}
