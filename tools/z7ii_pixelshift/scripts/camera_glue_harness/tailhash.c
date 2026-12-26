/* SPDX-License-Identifier: MIT */
/* Hash the last N bytes of stdin (FNV-1a 64): DNG pixel data without the header.
 * With a second argument, also write the header (everything before those N bytes, at most
 * 1 MiB) to that file. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
enum { HEAD_MAX = 1 << 20 };
int main(int c,char**v){ size_t n=strtoull(v[1],0,10); unsigned char *b=malloc(n), *head=malloc(HEAD_MAX); size_t total=0;
 static unsigned char buf[1<<16]; size_t k;
 while((k=fread(buf,1,sizeof buf,stdin))>0){ for(size_t i=0;i<k;i++){ b[(total+i)%n]=buf[i]; if(total+i<HEAD_MAX) head[total+i]=buf[i]; } total+=k; }
 uint64_t h=1469598103934665603ull; for(size_t i=0;i<n;i++){ h^=b[(total+i)%n]; h*=1099511628211ull; }
 printf("total=%zu header=%zu pixel_fnv=%016llx\n",total,total-n,(unsigned long long)h);
 if(c>2 && total>=n && total-n<=HEAD_MAX){ FILE *f=fopen(v[2],"wb"); if(f){ fwrite(head,1,total-n,f); fclose(f); } }
 return 0; }
