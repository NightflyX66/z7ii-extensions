/* SPDX-License-Identifier: MIT */
#include "send_wire.h"
#include "send_tls.h"
#include <string.h>

enum { HEADER_BYTES=512, CONTROL_BYTES=512, TAR_BLOCK=512 };

static int send_text(br_sslio_context *io,const char *text) { return !br_sslio_write_all(io,text,strlen(text)); }

static int begins(const char *text,const char *prefix)
{
    while (*prefix) if (*text++!=*prefix++) return 0;
    return 1;
}

static char lower(char ch) { return ch>='A' && ch<='Z' ? (char)(ch+32) : ch; }

static int equals_ci(const char *text,const char *value)
{
    while (*value) if (lower(*text++)!=lower(*value++)) return 0;
    return !*text;
}

static char *append(char *out,const char *text)
{
    while (*text) *out++=*text++;
    *out=0;
    return out;
}

static char *decimal(char *out,u32 value)
{
    char digits[10];
    u32 length=0;
    do {
        digits[length++]=(char)('0'+value%10u);
        value/=10u;
    } while (value);
    while (length) *out++=digits[--length];
    *out=0;
    return out;
}

static int ascii_name(const char *text,u32 capacity,int filename)
{
    for (u32 i=0;i<capacity;++i) {
        const char ch=text[i];
        if (!ch) return i && (filename || i==capacity-1u);
        if ((ch>='0' && ch<='9') || (ch>='A' && ch<='Z') || (ch>='a' && ch<='z') ||
            (filename && (ch=='_' || ch=='-' || (ch=='.' && i)))) continue;
        return 0;
    }
    return 0;
}

static u32 batch_bytes(const struct mta_send_batch *batch)
{
    if (!batch->count || batch->count>MTA_SEND_FILES ||
        !ascii_name(batch->task,sizeof(batch->task),0) || !ascii_name(batch->sender,sizeof(batch->sender),0))
        return 0;
    u32 total=0;
    for (u32 i=0;i<batch->count;++i) {
        const struct mta_send_file *file=&batch->files[i];
        if (file->bytes<4u || file->bytes>MTA_SEND_MAX_BYTES || !ascii_name(file->name,sizeof(file->name),1))
            return 0;
        total+=file->bytes;
    }
    return total;
}

static int line(br_sslio_context *io,char out[HEADER_BYTES])
{
    for (u32 i=0;i+1u<HEADER_BYTES;++i) {
        unsigned char ch;
        if (br_sslio_read_all(io,&ch,1)) return 0;
        if (ch=='\r') {
            if (br_sslio_read_all(io,&ch,1) || ch!='\n') return 0;
            out[i]=0;
            return 1;
        }
        if (ch<32u && ch!='\t') return 0;
        out[i]=(char)ch;
    }
    return 0;
}

static char *header(char *text,const char *name)
{
    while (*name) if (lower(*text++)!=*name++) return 0;
    if (*text++!=':') return 0;
    while (*text==' ' || *text=='\t') ++text;
    char *end=text+strlen(text);
    while (end>text && (end[-1]==' ' || end[-1]=='\t')) *--end=0;
    return text;
}

static int token(const char *list,const char *value)
{
    while (*list) {
        while (*list==' ' || *list=='\t') ++list;
        const char *start=list,*check=value;
        while (*check && lower(*list)==*check) { ++list; ++check; }
        if (!*check) {
            while (*list==' ' || *list=='\t') ++list;
            if (!*list || *list==',') return 1;
        }
        list=start;
        while (*list && *list!=',') ++list;
        if (*list) ++list;
    }
    return 0;
}

static void websocket_accept(char out[29],const char key[24])
{
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char guid[]="258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    br_sha1_context hash;
    unsigned char digest[20];
    br_sha1_init(&hash);
    br_sha1_update(&hash,key,24);
    br_sha1_update(&hash,guid,sizeof(guid)-1u);
    br_sha1_out(&hash,digest);
    for (u32 i=0;i<sizeof(digest);i+=3u) {
        const u32 left=sizeof(digest)-i;
        const u32 value=(u32)digest[i]<<16 | (u32)digest[i+1u]<<8 | (left>2u ? digest[i+2u] : 0);
        *out++=alphabet[value>>18];
        *out++=alphabet[(value>>12)&63u];
        *out++=alphabet[(value>>6)&63u];
        *out++=left>2u ? alphabet[value&63u] : '=';
    }
    *out=0;
}

static int upgrade(br_sslio_context *io)
{
    char text[HEADER_BYTES],key[24],accept[29];
    if (!line(io,text) || !equals_ci(text,"GET /websocket HTTP/1.1")) return 0;
    u32 fields=0;
    for (u32 i=0;i<32u;++i) {
        if (!line(io,text)) return 0;
        if (!text[0]) {
            if (fields!=15u) return 0;
            websocket_accept(accept,key);
            return send_text(io,"HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\n"
                "Upgrade: websocket\r\nSec-WebSocket-Accept: ") && send_text(io,accept) &&
                send_text(io,"\r\n\r\n") && !br_sslio_flush(io);
        }
        const char *value=header(text,"sec-websocket-key");
        if (value) {
            if ((fields&1u) || strlen(value)!=sizeof(key) || value[22]!='=' || value[23]!='=') return 0;
            memcpy(key,value,sizeof(key));
            fields|=1u;
        }
        value=header(text,"sec-websocket-version");
        if (value && equals_ci(value,"13")) fields|=2u;
        value=header(text,"connection");
        if (value && token(value,"upgrade")) fields|=4u;
        value=header(text,"upgrade");
        if (value && equals_ci(value,"websocket")) fields|=8u;
    }
    return 0;
}

static int frame(br_sslio_context *io,unsigned opcode,const void *payload,u32 bytes)
{
    unsigned char h[4]={(unsigned char)(0x80u|opcode),(unsigned char)bytes,bytes>>8,bytes&255u};
    const u32 header_bytes=bytes<126u ? 2u : 4u;
    if (bytes>=126u) h[1]=126;
    return !br_sslio_write_all(io,h,header_bytes) && (!bytes || !br_sslio_write_all(io,payload,bytes)) &&
        !br_sslio_flush(io);
}

static int read_text(br_sslio_context *io,char text[CONTROL_BYTES])
{
    u32 used=0;
    int continuation=0;
    for (u32 i=0;i<16u;++i) {
        unsigned char h[2],mask[4],aux[125];
        if (br_sslio_read_all(io,h,2) || !(h[1]&0x80u) || (h[0]&0x70u)) return 0;
        const unsigned op=h[0]&15u,final=h[0]&0x80u;
        u32 length=h[1]&0x7fu;
        if (op>=8u && (!final || op>10u || length>125u)) return 0;
        if (length==127u) return 0;
        if (length==126u) {
            if (br_sslio_read_all(io,h,2)) return 0;
            length=(u32)h[0]*256u+h[1];
        }
        if (length>=CONTROL_BYTES-used || br_sslio_read_all(io,mask,4)) return 0;
        unsigned char *body=op>=8u ? aux : (unsigned char *)text+used;
        if (length && br_sslio_read_all(io,body,length)) return 0;
        for (u32 p=0;p<length;++p) body[p]^=mask[p&3u];
        if (op>=8u) {
            if (op==8u || (op==9u && !frame(io,10u,body,length))) return 0;
            continue;
        }
        if (op!=(continuation ? 0u : 1u)) return 0;
        for (u32 p=0;p<length;++p) if (!body[p]) return 0;
        used+=length;
        if (final) { text[used]=0; return 1; }
        continuation=1;
    }
    return 0;
}

static int send_action(br_sslio_context *io,const char *text) { return frame(io,1u,text,(u32)strlen(text)); }

static const char *spaces(const char *text)
{
    while (*text==' ' || *text=='\t' || *text=='\r' || *text=='\n') ++text;
    return text;
}

static int negotiated_v1(const char *text)
{
    if (*spaces(text)!='{') return 0;
    for (const char *p=text;*p;++p) {
        if (!begins(p,"\"version\"")) continue;
        p=spaces(p+9);
        if (*p++!=':') return 0;
        p=spaces(p);
        if (*p++!='1') return 0;
        p=spaces(p);
        return *p==',' || *p=='}';
    }
    return 0;
}

int mta_send_invite(br_sslio_context *control,const struct mta_send_batch *batch)
{
    char text[CONTROL_BYTES];
    static const char version[]="action:0:versionNegotiation?{\"version\":1,\"versions\":[1]}";
    static const char ack_version[]="ack:0:versionNegotiation?";
    static const char ack_offer[]="ack:1:sendRequest";
    const u32 total=batch_bytes(batch);
    if (!total || !upgrade(control) || !send_action(control,version) ||
        !read_text(control,text) || !begins(text,ack_version) ||
        !negotiated_v1(text+sizeof(ack_version)-1u)) return 0;
    char *p=append(text,"action:1:sendRequest?{\"taskId\":\"");
    p=append(p,batch->task);
    p=append(append(p,"\",\"id\":\""),batch->task);
    p=append(append(p,"\",\"senderId\":\""),batch->sender);
    p=append(append(p,"\",\"senderName\":\"Nikon Z7II\",\"fileName\":\""),batch->files[0].name);
    p=decimal(append(p,"\",\"mimeType\":\"image/jpeg\",\"fileCount\":"),batch->count);
    p=decimal(append(p,",\"totalSize\":"),total);
    append(p,"}");
    return send_action(control,text) && read_text(control,text) && begins(text,ack_offer) &&
        (!text[sizeof(ack_offer)-1u] || text[sizeof(ack_offer)-1u]=='?');
}

static void octal(unsigned char *out,u32 width,u32 value)
{
    while (width) { out[--width]=(unsigned char)('0'+(value&7u)); value>>=3; }
}

static int tar_header(br_sslio_context *socket,const struct mta_send_file *file,u32 index)
{
    unsigned char block[TAR_BLOCK]={0};
    append(append(decimal((char *)block,index),"/"),file->name);
    octal(block+100,7,0644);
    octal(block+108,7,0);
    octal(block+116,7,0);
    octal(block+124,11,file->bytes);
    octal(block+136,11,0);
    memset(block+148,' ',8);
    block[156]='0';
    memcpy(block+257,"ustar",5);
    block[263]=block[264]='0';
    u32 checksum=0;
    for (u32 i=0;i<sizeof(block);++i) checksum+=block[i];
    octal(block+148,6,checksum);
    block[154]=0;
    return !br_sslio_write_all(socket,block,sizeof(block));
}

static u32 tar_pad(u32 bytes) { return (TAR_BLOCK-bytes%TAR_BLOCK)%TAR_BLOCK; }

static int send_tar(br_sslio_context *socket,const struct mta_send_batch *batch,
                    mta_photo_read read,mta_photo_consumed consumed,void *context)
{
    static const unsigned char padding[TAR_BLOCK];
    for (u32 i=0;i<batch->count;++i) {
        const struct mta_send_file *file=&batch->files[i];
        if (!tar_header(socket,file,i)) return 0;
        for (u32 left=file->bytes;left;) {
            const u32 bytes=left<MTA_SEND_CHUNK ? left : MTA_SEND_CHUNK;
            const u32 *checks=0;
            const void *buffer=read(context,&checks);
            if (!buffer || !mta_sender_tls_write_photo(socket,buffer,bytes,checks)) return 0;
            consumed(context,bytes);
            left-=bytes;
        }
        const u32 pad=tar_pad(file->bytes);
        if (pad && br_sslio_write_all(socket,padding,pad)) return 0;
    }
    return !br_sslio_write_all(socket,padding,sizeof(padding)) &&
        !br_sslio_write_all(socket,padding,sizeof(padding)) && !br_sslio_flush(socket);
}

int mta_send_download(br_sslio_context *socket,const struct mta_send_batch *batch,
                      mta_photo_read read,mta_photo_consumed consumed,void *context)
{
    char request[HEADER_BYTES],expected[64],size[11];
    u32 total=batch_bytes(batch);
    if (!total) return 0;
    append(append(append(expected,"GET /download?taskId="),batch->task)," HTTP/1.1");
    if (!line(socket,request) || !begins(request,expected) || request[strlen(expected)]) return 0;
    int wants_tar=0;
    for (u32 i=0;i<32u;++i) {
        if (!line(socket,request)) return 0;
        if (!request[0]) {
            for (u32 j=0;j<batch->count;++j) total+=TAR_BLOCK+tar_pad(batch->files[j].bytes);
            decimal(size,total+2u*TAR_BLOCK);
            /* Start the TAR stream on a fresh record so its 512-byte blocks
             * keep JPEG input aligned with the TLS plaintext buffer. */
            return wants_tar && send_text(socket,"HTTP/1.1 200 OK\r\nContent-Type: application/x-tar\r\n"
                "Connection: close\r\nContent-Length: ") && send_text(socket,size) &&
                send_text(socket,"\r\n\r\n") && !br_sslio_flush(socket) &&
                send_tar(socket,batch,read,consumed,context);
        }
        const char *value=header(request,"content-type");
        if (value && equals_ci(value,"application/x-tar")) wants_tar=1;
    }
    return 0;
}

/* The handset sends a short status object after saving the file. Only a
 * matching task's numeric success signal completes the camera operation. */
int mta_send_confirmed(br_sslio_context *control,const struct mta_send_batch *batch)
{
    char text[CONTROL_BYTES],ack[32];
    if (!read_text(control,text) || !begins(text,"action:")) return 0;
    const char *p=text+7;
    while (*p>='0' && *p<='9') ++p;
    const u32 id_bytes=(u32)(p-(text+7));
    if (!id_bytes || id_bytes>10u || !begins(p,":status?{")) return 0;
    char *end=append(ack,"ack:");
    memcpy(end,text+7,id_bytes);
    append(end+id_bytes,":status?{}");
    p+=9;
    u32 fields=0;
    while (*p) {
        while (*p==' ' || *p=='\t' || *p==',') ++p;
        if (*p=='}') return fields==3u && !*spaces(p+1) && send_action(control,ack);
        if (*p++!='"') return 0;
        const char *key=p;
        while (*p && *p!='"') ++p;
        if (*p!='"') return 0;
        const u32 key_bytes=(u32)(p++-key);
        while (*p==' ' || *p=='\t') ++p;
        if (*p++!=':') return 0;
        while (*p==' ' || *p=='\t') ++p;
        if (key_bytes==6u && begins(key,"taskId")) {
            if ((fields&1u) || *p++!='"' || !begins(p,batch->task)) return 0;
            p+=MTA_SEND_TASK_BYTES;
            if (*p++!='"') return 0;
            fields|=1u;
        } else if (key_bytes==4u && begins(key,"type")) {
            if ((fields&2u) || *p++!='1') return 0;
            fields|=2u;
        } else if (*p=='"') {
            ++p;
            while (*p && *p!='"') { if (*p++=='\\' && *p) ++p; }
            if (*p++!='"') return 0;
        } else return 0;
        while (*p==' ' || *p=='\t') ++p;
        if (*p!=',' && *p!='}') return 0;
    }
    return 0;
}
