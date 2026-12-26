/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stddef.h>
void dual_transfer(const volatile void *p,size_t bytes,int slave,int clean);
void *z72_slave_peer_alias(uint32_t address,uint32_t bytes);
#ifdef Z72_SUBJECT_AF_SLAVE
#define HOST_SLAVE 1
#else
#define HOST_SLAVE 0
#endif
#define z72_slave_peer_clean(p,n) dual_transfer((p),(n),HOST_SLAVE,1)
#define z72_slave_peer_invalidate(p,n) dual_transfer((p),(n),HOST_SLAVE,0)

/* Only these commands have a host implementation. */
enum { MG_PEER_CLOSE=3, MG_STREAM_OPEN=7, MG_STREAM_ALIGN, MG_STREAM_MERGE,
       MG_POST_OPEN, MG_POST_WORK, MG_PEER_OP_MASK=15 };
struct mg_stream_buffer;
unsigned host_stream_work(struct mg_stream_buffer *buffer,unsigned op);
