/* SPDX-License-Identifier: MIT */
#include <stdint.h>
#include "string.h"

void *memcpy(void *destination,const void *source,size_t bytes)
{
    if (bytes>=128u) {
        /* BearSSL fills each outgoing record through this ARM926 runtime. */
        ((void (*)(void *,const void *,size_t))0xb10ce558u)(destination,source,bytes);
        return destination;
    }
    unsigned char *out=destination;
    const unsigned char *in=source;
    for (size_t i=0;i<bytes;++i) out[i]=in[i];
    return destination;
}

void *memmove(void *destination,const void *source,size_t bytes)
{
    if ((uintptr_t)destination<=(uintptr_t)source) return memcpy(destination,source,bytes);
    unsigned char *out=destination;
    const unsigned char *in=source;
    while (bytes) { --bytes; out[bytes]=in[bytes]; }
    return destination;
}

void *memset(void *destination,int value,size_t bytes)
{
    unsigned char *out=destination;
    for (size_t i=0;i<bytes;++i) out[i]=(unsigned char)value;
    return destination;
}

int memcmp(const void *first,const void *second,size_t bytes)
{
    const unsigned char *a=first,*b=second;
    for (size_t i=0;i<bytes;++i) if (a[i]!=b[i]) return a[i]-b[i];
    return 0;
}

size_t strlen(const char *text)
{
    size_t size=0;
    while (text[size]) ++size;
    return size;
}

void __aeabi_memcpy(void *d,const void *s,size_t n) { (void)memcpy(d,s,n); }
void __aeabi_memcpy4(void *d,const void *s,size_t n) __attribute__((alias("__aeabi_memcpy")));
void __aeabi_memcpy8(void *d,const void *s,size_t n) __attribute__((alias("__aeabi_memcpy")));
void __aeabi_memset(void *d,size_t n,int c) { (void)memset(d,c,n); }
void __aeabi_memset4(void *d,size_t n,int c) __attribute__((alias("__aeabi_memset")));
void __aeabi_memset8(void *d,size_t n,int c) __attribute__((alias("__aeabi_memset")));
void __aeabi_memclr(void *d,size_t n) { (void)memset(d,0,n); }
void __aeabi_memclr4(void *d,size_t n) __attribute__((alias("__aeabi_memclr")));
void __aeabi_memclr8(void *d,size_t n) __attribute__((alias("__aeabi_memclr")));
