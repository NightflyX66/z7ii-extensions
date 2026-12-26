/* SPDX-License-Identifier: MIT */
#include "skin.h"
#include "trace.h"

typedef uint32_t u32;
#define WORD(a) (*(const volatile u32 *)(a))
#define HALF(a) (*(const volatile unsigned short *)(a))

/* The existing JPEG callback serializes these consumers. The ticket cache
 * line remains main-owned, so replay protection lives in local memory. */
static u32 consumed[Z72_SKIN_TICKETS];

static u32 active_level(const struct z72_skin_peer *peer)
{
    z72_slave_peer_invalidate(&peer->level,sizeof(peer->level));
    return __atomic_load_n(&peer->level,__ATOMIC_ACQUIRE);
}

static int ram(u32 address,u32 size)
{
    return !(address&3u) && address>=0xc1000000u && address<=0xc8200000u-size;
}

void z72_skin_slave_skip(struct z72_skin_peer *peer,u32 request,enum z72_skin_result result)
{
    const u32 active=active_level(peer);
    if (!active || !ram(request,0x4bdcu)) return;
    const u32 owner=WORD(request+0xcu),frame=WORD(request);
    if (!ram(owner,0x4f8u) || frame!=WORD(owner)) return;
    z72_skin_record(&peer->trace,1,frame,active,0,result,0);
}

void z72_skin_slave_jpeg(struct z72_skin_peer *peer,u32 request,u32 owner,u32 settings,
                        const struct z72_skin_surface *image)
{
    const u32 active=active_level(peer);
    if (!active) return;
    const u32 sequence=WORD(request+0x4bc8u),token=WORD(request+0x4bd8u),frame=WORD(request);
    if (frame!=WORD(owner) || !token || !WORD(owner+0x2c8u)) goto no_match;

    const unsigned slot=sequence%Z72_SKIN_TICKETS;
    const volatile struct z72_skin_ticket *ticket=&peer->ticket[slot];
    z72_slave_peer_invalidate(ticket,sizeof(*ticket));
    const u32 revision=ticket->revision;
    if (!revision || (revision&1u) ||
        token!=ticket->token || sequence!=ticket->sequence || frame!=ticket->frame) goto no_match;
    const u32 strength=ticket->level,geometry=ticket->geometry,expected_faces=ticket->native_faces;
    z72_slave_peer_invalidate(ticket,sizeof(*ticket));
    if (revision!=ticket->revision || !strength || strength>=SKIN_LEVELS) goto no_match;
    if (consumed[slot]==revision) return;

    const u32 block=settings+0x1fc4u;
    if (geometry!=(HALF(block+6u)|((u32)HALF(block+8u)<<16)) || expected_faces!=WORD(block+0xcu)) goto no_match;
    struct z72_skin_faces faces;
    if (!z72_skin_read_faces(block,&faces) || !faces.count) goto no_match;
    consumed[slot]=revision;
    ++peer->stats.matched;
    peer->stats.last_sequence=sequence;
    peer->stats.last_faces=faces.count;
    z72_slave_peer_clean(&peer->stats,sizeof(peer->stats));
    const u32 count=faces.count;
    u32 elapsed;
    const enum z72_skin_result result=z72_skin_filter(image,&faces,strength,settings,0x10137cafu,&elapsed);
    z72_skin_record(&peer->trace,1,frame,strength,count,result,elapsed);
    return;

no_match:
    z72_skin_record(&peer->trace,1,frame,active,0,SKIN_NO_MATCH,0);
}
