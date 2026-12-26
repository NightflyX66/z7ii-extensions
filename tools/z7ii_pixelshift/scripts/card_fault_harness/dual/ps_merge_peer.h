/* SPDX-License-Identifier: MIT */
/* Replace the native peer task and its startup code. The decoder, alignment,
 * merge, stream requests and helper calls are the camera implementations. */
#include "pixel_merge.h"
#include "post_peer.h"
#include "post_task.h"
#include "slave_peer.h"
#include "nef_unpack.h"
static unsigned mg_peer_counter(void) { return post_clock(); }
static void mg_peer_sleep(unsigned ticks) { (void)ticks; post_sleep(); }
#include "ps_merge_stream.h"

unsigned host_stream_work(struct mg_stream_buffer *buffer,unsigned op)
{
    return mg_stream_work(buffer,op);
}
