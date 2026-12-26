/* SPDX-License-Identifier: MIT */
#ifndef Z72_ANDROID_MTA_ENTROPY_H
#define Z72_ANDROID_MTA_ENTROPY_H

/* One LE Rand operation owned by the transfer worker. The controller may
 * complete a timed-out operation, so its node and callback outlive the call. */
struct mta_random_operation {
    void *next, *previous;
    volatile unsigned char command;
    unsigned char reserved[11];
    void *context;
    void (*complete)(void *,const unsigned char *);
};

static volatile unsigned char mta_random_data[8];
static volatile unsigned char mta_random_status;
static volatile unsigned char mta_random_done;
static volatile unsigned char mta_random_waiting;
static void mta_random_complete(void *context,const unsigned char *event);

static struct mta_random_operation mta_random_operation={
    .context=&mta_random_operation,.complete=mta_random_complete
};

_Static_assert(__builtin_offsetof(struct mta_random_operation,context)==0x14,"LE Rand context");
_Static_assert(__builtin_offsetof(struct mta_random_operation,complete)==0x18,"LE Rand callback");

static void mta_random_complete(void *context,const unsigned char *event)
{
    const u32 *words=(const u32 *)event;
    if (!mta_random_waiting || context!=&mta_random_operation || words[0]!=0x0e12u ||
        words[2]!=(u32)&mta_random_operation+0x0cu) return;
    mta_random_status=event[0x0c];
    for (u32 i=0;i<sizeof(mta_random_data);++i)
        mta_random_data[i]=mta_random_status ? 0 : event[0x1c+i];
    mta_random_done=1;
}

static int mta_get_entropy(unsigned char *data,u32 bytes)
{
    for (u32 offset=0;offset<bytes;) {
        if (!mta_entropy_active() || mta_random_operation.command) break;
        mta_random_done=0;
        mta_random_waiting=1;
        if (CALL(0xb103e6ffu,u32,void *)(&mta_random_operation)!=2u) break;
        const u32 deadline=tick();
        while (!mta_random_done && mta_entropy_active() && tick()-deadline<1000u) delay();
        mta_random_waiting=0;
        if (!mta_random_done || mta_random_status) break;
        for (u32 i=0;i<sizeof(mta_random_data);++i) {
            if (offset<bytes) data[offset++]=mta_random_data[i];
            mta_random_data[i]=0;
        }
        if (offset==bytes && mta_entropy_active()) return 1;
    }
    mta_random_waiting=0;
    for (u32 i=0;i<sizeof(mta_random_data);++i) mta_random_data[i]=0;
    mta_wipe(data,bytes);
    return 0;
}

#endif
