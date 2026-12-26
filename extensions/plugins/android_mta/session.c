/* SPDX-License-Identifier: MIT */
#include "session.h"
#include "bearssl.h"

static const unsigned char p256_spki[] = {
    0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
    0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,
};
static const char base64[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const unsigned char credential_iv[]="010203040506";

void mta_wipe(void *data,u32 bytes)
{
    volatile unsigned char *p=data;
    while (bytes--) *p++=0;
}

static void copy(unsigned char *out,const unsigned char *data,u32 bytes)
{
    while (bytes--) *out++=*data++;
}

static char *base64_encode(char *out,const unsigned char *data,u32 length)
{
    for (u32 i=0;i<length;i+=3u) {
        const u32 left=length-i;
        const u32 n=(u32)data[i]<<16 | (left>1u ? (u32)data[i+1]<<8 : 0) | (left>2u ? data[i+2] : 0);
        *out++=base64[n>>18];
        *out++=base64[(n>>12)&63u];
        *out++=left>1u ? base64[(n>>6)&63u] : '=';
        *out++=left>2u ? base64[n&63u] : '=';
    }
    return out;
}

static int base64_digit(unsigned char c)
{
    for (int i=0;i<64;++i) if (c==(unsigned char)base64[i]) return i;
    return -1;
}

static u32 base64_decode(unsigned char *out,u32 capacity,const unsigned char *data,u32 length)
{
    u32 count=0,value=0,bits=0,encoded=0,padding=0;
    for (u32 i=0;i<length;++i) {
        unsigned char c=data[i];
        if (c=='\\' && i+1u<length && data[i+1u]=='/') c=data[++i];
        ++encoded;
        if (c=='=') { ++padding; continue; }
        const int digit=base64_digit(c);
        if (padding || digit<0) return 0;
        value=(value<<6)|(u32)digit;
        bits+=6;
        if (bits>=8) {
            bits-=8;
            if (count==capacity) return 0;
            out[count++]=(unsigned char)(value>>bits);
        }
    }
    if ((encoded&3u) || padding>2u || bits!=2u*padding || (value&((1u<<bits)-1u))) return 0;
    return count;
}

int mta_identity_create(struct mta_identity *identity,const unsigned char seed[MTA_ENTROPY_BYTES])
{
    static const char start[]="{\"state\":0,\"key\":\"";
    static const char end[]="\",\"mac\":\"02:00:00:00:00:00\"}";
    const br_ec_impl *ec=&br_ec_p256_m31;
    br_hmac_drbg_context random;
    br_ec_private_key secret;
    unsigned char spki[sizeof(p256_spki)+65];
    mta_identity_clear(identity);
    br_hmac_drbg_init(&random,&br_sha256_vtable,seed,MTA_ENTROPY_BYTES);
    const size_t private_bytes=br_ec_keygen(&random.vtable,ec,&secret,identity->secret,BR_EC_secp256r1);
    mta_wipe(&random,sizeof(random));
    if (private_bytes!=sizeof(identity->secret) ||
        br_ec_compute_pub(ec,0,spki+sizeof(p256_spki),&secret)!=65) {
        mta_identity_clear(identity);
        return 0;
    }
    copy(spki,p256_spki,sizeof(p256_spki));
    copy((unsigned char *)identity->status,(const unsigned char *)start,sizeof(start)-1u);
    char *tail=base64_encode(identity->status+sizeof(start)-1u,spki,sizeof(spki));
    copy((unsigned char *)tail,(const unsigned char *)end,sizeof(end));
    identity->status_bytes=(u32)(tail-identity->status)+sizeof(end)-1u;
    return 1;
}

void mta_identity_clear(struct mta_identity *identity) { mta_wipe(identity,sizeof(*identity)); }

struct slice { const unsigned char *data; u32 length; };
struct offer { struct slice ssid,psk,peer; u32 port; };

static int space(unsigned char c) { return c==' ' || c=='\n' || c=='\r' || c=='\t'; }

static void skip_space(const unsigned char **at,const unsigned char *end)
{
    while (*at<end && space(**at)) ++*at;
}

static struct slice quoted(const unsigned char **at,const unsigned char *end)
{
    struct slice s={0,0};
    if (*at==end || **at!='"') return s;
    const unsigned char *start=++*at;
    while (*at<end && **at!='"') {
        if (**at<32u) return s;
        if (*(*at)++=='\\') {
            if (*at==end || **at<32u) return s;
            ++*at;
        }
    }
    if (*at==end) return s;
    s.data=start;
    s.length=(u32)(*at-start);
    ++*at;
    return s;
}

static int equal(struct slice s,const char *literal)
{
    u32 i=0;
    while (i<s.length && literal[i] && s.data[i]==(unsigned char)literal[i]) ++i;
    return i==s.length && !literal[i];
}

static int decode_offer(const unsigned char *at,u32 length,struct offer *offer)
{
    const unsigned char *end=at+length;
    skip_space(&at,end);
    if (at==end || *at++!='{') return 0;
    for (;;) {
        skip_space(&at,end);
        const struct slice name=quoted(&at,end);
        if (!name.length) return 0;
        skip_space(&at,end);
        if (at==end || *at++!=':') return 0;
        skip_space(&at,end);
        if (at==end) return 0;
        struct slice *dst=equal(name,"ssid") ? &offer->ssid : equal(name,"psk") ? &offer->psk :
            equal(name,"key") ? &offer->peer : 0;
        if (dst) {
            if (dst->data) return 0;
            *dst=quoted(&at,end);
            if (!dst->length) return 0;
        } else if (equal(name,"port")) {
            if (offer->port) return 0;
            while (at<end && *at>='0' && *at<='9') {
                offer->port=10u*offer->port+(*at++-'0');
                if (offer->port>65535u) return 0;
            }
            if (!offer->port) return 0;
        } else if (*at=='"') {
            if (!quoted(&at,end).data) return 0;
        } else {
            /* Mi Share's remaining members are identifiers, integers and null. */
            const unsigned char *start=at;
            while (at<end && (*at=='-' || (*at>='0' && *at<='9'))) ++at;
            if (at==start) {
                if ((u32)(end-at)<4u || !equal((struct slice){at,4},"null")) return 0;
                at+=4;
            }
        }
        skip_space(&at,end);
        if (at==end) return 0;
        if (*at=='}') {
            ++at;
            skip_space(&at,end);
            return at==end;
        }
        if (*at++!=',') return 0;
    }
}

static int session_keys(const struct mta_identity *identity,struct slice public_key,br_aes_ct_ctr_keys *keys)
{
    unsigned char peer[sizeof(p256_spki)+65];
    if (!identity->status_bytes || !public_key.length ||
        base64_decode(peer,sizeof(peer),public_key.data,public_key.length)!=sizeof(peer)) return 0;
    for (u32 i=0;i<sizeof(p256_spki);++i) if (peer[i]!=p256_spki[i]) return 0;
    const br_ec_impl *ec=&br_ec_p256_m31;
    unsigned char *point=peer+sizeof(p256_spki);
    if (!ec->mul(point,65,identity->secret,sizeof(identity->secret),BR_EC_secp256r1)) {
        mta_wipe(peer,sizeof(peer));
        return 0;
    }
    br_aes_ct_ctr_init(keys,point+1,MTA_SECRET_BYTES);
    mta_wipe(peer,sizeof(peer));
    return 1;
}

static int decrypt_text(const br_aes_ct_ctr_keys *keys,char *text,u32 capacity,struct slice input,u32 minimum)
{
    const u32 length=base64_decode((unsigned char *)text,capacity-1u,input.data,input.length);
    if (length<minimum) return 0;
    br_aes_ct_ctr_run(keys,credential_iv,0x30373038u,text,length);
    for (u32 i=0;i<length;++i)
        if ((unsigned char)text[i]<32u || text[i]==127) return 0;
    text[length]=0;
    return 1;
}

int mta_group_open(const struct mta_identity *identity,const unsigned char *data,u32 length,
                   struct mta_group *group)
{
    struct offer offer={{0,0},{0,0},{0,0},0};
    br_aes_ct_ctr_keys keys;
    mta_wipe(group,sizeof(*group));
    if (!decode_offer(data,length,&offer) || !offer.ssid.length || !offer.psk.length || !offer.port ||
        !session_keys(identity,offer.peer,&keys)) return 0;
    const int valid=decrypt_text(&keys,group->ssid,sizeof(group->ssid),offer.ssid,1) &&
        decrypt_text(&keys,group->passphrase,sizeof(group->passphrase),offer.psk,8);
    mta_wipe(&keys,sizeof(keys));
    if (valid) group->port=offer.port;
    else mta_wipe(group,sizeof(*group));
    return valid;
}

static char *append(char *out,const char *text)
{
    while (*text) *out++=*text++;
    return out;
}

static char *decimal(char *out,u32 number)
{
    char digits[5];
    u32 n=0;
    do {
        digits[n++]=(char)('0'+number%10u);
        number/=10u;
    } while (number);
    while (n) *out++=digits[--n];
    return out;
}

static u32 credential_length(const char *text,u32 capacity)
{
    for (u32 i=0;i<capacity;++i) {
        if (!text[i]) return i;
        if ((unsigned char)text[i]<32u || (unsigned char)text[i]>126u) return 0;
    }
    return 0;
}

static char *encrypted(char *out,const br_aes_ct_ctr_keys *keys,const char *text,u32 length)
{
    unsigned char buffer[63];
    copy(buffer,(const unsigned char *)text,length);
    br_aes_ct_ctr_run(keys,credential_iv,0x30373038u,buffer,length);
    char *end=base64_encode(out,buffer,length);
    mta_wipe(buffer,sizeof(buffer));
    return end;
}

u32 mta_group_seal(const struct mta_identity *identity,const unsigned char *status,u32 status_length,
                  const struct mta_group *group,const unsigned char mac[6],u32 frequency,
                  const char id[MTA_SENDER_ID_BYTES],char output[MTA_OFFER_BYTES])
{
    static const char hex[]="0123456789abcdef";
    struct offer remote={{0,0},{0,0},{0,0},0},local={{0,0},{0,0},{0,0},0};
    br_aes_ct_ctr_keys keys;
    const u32 ssid=credential_length(group->ssid,sizeof(group->ssid));
    const u32 psk=credential_length(group->passphrase,sizeof(group->passphrase));
    if (!ssid || psk<8u || !group->port || group->port>65535u || frequency<2412u || frequency>7125u ||
        !status_length || status_length>MTA_OFFER_BYTES || (mac[0]&1u) ||
        !(mac[0]|mac[1]|mac[2]|mac[3]|mac[4]|mac[5])) return 0;
    for (u32 i=0;i<MTA_SENDER_ID_BYTES;++i) {
        const char ch=id[i];
        if (!((ch>='0' && ch<='9') || (ch>='A' && ch<='Z') || (ch>='a' && ch<='z'))) return 0;
    }
    if (!decode_offer(status,status_length,&remote) ||
        !decode_offer((const unsigned char *)identity->status,identity->status_bytes,&local) ||
        local.peer.length!=124u || !session_keys(identity,remote.peer,&keys)) return 0;
    char address[17];
    for (u32 i=0;i<6u;++i) {
        address[3u*i]=hex[mac[i]>>4];
        address[3u*i+1u]=hex[mac[i]&15u];
        if (i!=5u) address[3u*i+2u]=':';
    }
    char *out=append(output,"{\"id\":\"");
    for (u32 i=0;i<MTA_SENDER_ID_BYTES;++i) *out++=id[i];
    out=encrypted(append(out,"\",\"mac\":\""),&keys,address,sizeof(address));
    out=decimal(append(out,"\",\"port\":"),group->port);
    out=decimal(append(out,",\"freq\":"),frequency);
    out=encrypted(append(out,",\"ssid\":\""),&keys,group->ssid,ssid);
    out=encrypted(append(out,"\",\"psk\":\""),&keys,group->passphrase,psk);
    out=append(out,"\",\"key\":\"");
    copy((unsigned char *)out,local.peer.data,local.peer.length);
    out=append(out+local.peer.length,"\"}");
    *out=0;
    mta_wipe(&keys,sizeof(keys));
    return (u32)(out-output);
}
