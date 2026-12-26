/* SPDX-License-Identifier: MIT */
#include "send_peer.h"
#include "slave_peer.h"

struct mta_tls_peer_mailbox mta_tls_slave_mailbox;

void mta_tls_slave_init(void)
{
    /* Publish both owners' zeroed control lines before the host exposes the directory. */
    z72_slave_peer_clean(&mta_tls_slave_mailbox,
                         __builtin_offsetof(struct mta_tls_peer_mailbox,record.data));
}

int mta_tls_slave_service(void)
{
    static unsigned int last;
    z72_slave_peer_invalidate(&mta_tls_slave_mailbox.session,64);
    const unsigned int session=mta_tls_slave_mailbox.session;
    /* Finish a published request even if the master has already fallen back. */
    mta_tls_process_record(&mta_tls_slave_mailbox.record,&last);
    if (session && mta_tls_slave_mailbox.acknowledged!=session) {
        mta_tls_slave_mailbox.acknowledged=session;
        z72_slave_peer_clean(&mta_tls_slave_mailbox.acknowledged,64);
    }
    return session!=0;
}
