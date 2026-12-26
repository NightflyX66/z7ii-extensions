/* SPDX-License-Identifier: MIT */
#include "sound.h"
#include <stdint.h>
#include "card_read.h"
#include "shutter_input.h"

typedef z72_u32 u32;
#define NATIVE Z72_CARD_CALL
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define HALF(a) (*(volatile unsigned short *)(a))

enum {
    SOUND_START_SLOT=0xb18646c8u, SOUND_START_NATIVE=0x102611cbu,
    SOUND_PLAYING_START_SLOT=0xb18646d8u, SOUND_RETIRING_START_SLOT=0xb18646e8u,
    SOUND_PLAYING_STOP_SLOT=0xb18646e0u, SOUND_RETIRING_STOP_SLOT=0xb18646f0u,
    SOUND_POST_STOP=0x103746efu, SOUND_STOP_NATIVE=0x1026138fu,
    SOUND_MAILBOX=0xb18646acu, AUDIO_REPLY_EVENT=0xb18646b0u,
    SOUND_STATE=0xb18646b4u, SOUND_LEFT_STATE=SOUND_STATE+1, SOUND_CONTEXT=0xb21e2630u,
    PHOTO_NOTIFY_SLOT=0xb1864d5cu, PHOTO_NOTIFY_NATIVE=0x10321a4du,
    RAW_NOTIFY_SLOT=0xb1887e80u, RAW_NOTIFY_RETURN=0x10230058u,
    PHOTO_RAW_READY=0x041a000fu, DRIVE_MODE_NATIVE=0x104d1e8bu, SINGLE_RELEASE=1u,
    SHUTTER_FULL_NATIVE=0x1022aa5du, SHUTTER_UP_NATIVE=0x1022aa25u,
    PHOTO_INPUT_READY=0x041b0090u, SOUND_REQUEST=0x0419001eu,
    SOUND_FINISHED=0x04190023u,
    RATE=48000u, MAX_FRAMES=RATE, MAX_WAV=MAX_FRAMES*4+4096,
    EARLY_SLOTS=16
};

enum sound_source { SOUND_PHOTO_NOTICE, SOUND_CONFIRMED_PHOTO, SOUND_PREVIEW };

/* Publish immutable PCM only after the whole file has been validated. */
static const short *clips[SOUND_CLIP_COUNT];
static _Alignas(64) short playback_pcm[MAX_FRAMES*2];
static z72_u32 clip_bytes[SOUND_CLIP_COUNT],job_queued,pcm_playing,restart_clip,burst_state;
static enum sound_source restart_source;
static z72_u32 prepared_clip,prepared_volume,full_down;
static z72_u32 unavailable_clips;
static int sound_installed;
static _Alignas(8) unsigned long long early_sound[EARLY_SLOTS];

static z72_u32 le16(const unsigned char *p)
{
    return p[0]|((z72_u32)p[1]<<8);
}

static z72_u32 le32(const unsigned char *p)
{
    return le16(p)|(le16(p+2)<<16);
}

static void *audio_alloc(u32 bytes)
{
    void *owner=NATIVE(0x1034fe31u,void *,u32,u32)(bytes,0);
    return owner ? owner : NATIVE(0x1034fe31u,void *,u32,u32)(bytes,1);
}

static z72_u32 decode_wav(const unsigned char *wav,z72_u32 size,const short **clip)
{
    if (size<44 || size>MAX_WAV || le32(wav)!=0x46464952u ||
        le32(wav+4)!=size-8 || le32(wav+8)!=0x45564157u) return 0;
    z72_u32 channels=0, bytes=0;
    const unsigned char *samples=0;
    for (z72_u32 off=12; off<size;) {
        if (size-off<8) return 0;
        z72_u32 id=le32(wav+off), length=le32(wav+off+4);
        off+=8;
        if (length>size-off || (length&1u)>size-off-length) return 0;
        if (id==0x20746d66u) { /* fmt */
            if (channels || length<16 || le16(wav+off)!=1) return 0;
            channels=le16(wav+off+2);
            if ((channels!=1 && channels!=2) || le32(wav+off+4)!=RATE ||
                le32(wav+off+8)!=RATE*channels*2 || le16(wav+off+12)!=channels*2 ||
                le16(wav+off+14)!=16) return 0;
        } else if (id==0x61746164u) { /* data */
            if (samples) return 0;
            samples=wav+off;
            bytes=length;
        }
        off+=length+(length&1u);
    }
    if (!samples || !channels || !bytes || (bytes&(channels*2-1)) ||
        bytes>MAX_FRAMES*channels*2) return 0;
    z72_u32 frames=channels==2 ? bytes/4u : bytes/2u;
    short *pcm=audio_alloc(frames*4u);
    if (!pcm) return 0;
    for (z72_u32 i=0;i<frames;++i) {
        pcm[2u*i]=(short)le16(samples);
        pcm[2u*i+1u]=channels==2 ? (short)le16(samples+2) : pcm[2u*i];
        samples+=channels*2u;
    }
    *clip=pcm;
    return frames*4u;
}

static z72_u32 read_sound(const char *path,const short **clip,struct sound_preload_timing *timing)
{
    z72_u32 file[10];
    z72_u32 start=timing ? NATIVE(0x1062e59du,z72_u32,void)() : 0;
    z72_u32 size=0;
    void *owner=0;
    unsigned char *wav=0;
    if (card_open(file,path)) {
        z72_u32 bytes=file[6];
        if (!file[7] && bytes>=44 && bytes<=MAX_WAV) {
            z72_u32 capacity=(bytes+64u)&~63u; /* Include the EOF sentinel. */
            owner=audio_alloc(capacity+63u);
            if (owner) {
                wav=(void *)(((uintptr_t)owner+63u)&~(uintptr_t)63u);
                if (card_read(file,wav,capacity,bytes,1)) size=bytes;
            }
        }
        if (!card_close(file)) size=0;
    }
    if (timing) {
        ++timing->attempts;
        timing->read_ms+=NATIVE(0x1062e59du,z72_u32,void)()-start;
    }
    z72_u32 decoded=size ? decode_wav(wav,size,clip) : 0;
    if (owner) NATIVE(0x1034fe7fu,void,void *)(owner);
    return decoded;
}

/* C 1.70 native SoundService start job. Only the mailbox envelope is allocated
 * by the native sender. The service copies the record before starting PCM. */
struct sound_record {
    z72_u32 play, tone, alternate, alternate_tone, right, right_tone, repeats;
    z72_u32 type;
    void (*done)(z72_u32,const void *);
};
struct sound_job {
    const struct sound_record *record;
    void (*release)(z72_u32,struct sound_job *);
    z72_u32 status;
    enum sound_source source;
    unsigned long long photo_key;
    z72_u32 clip,volume,burst,restart;
};

static unsigned long long photo_key(z72_u32 owner)
{
    if ((owner&3u) || owner<0xb1800000u || owner>0xb5effffcu) return 0;
    z72_u32 sequence=WORD(owner);
    return sequence ? ((unsigned long long)owner<<32)|sequence : 0;
}

static unsigned long long *early_slot(unsigned long long key)
{
    return &early_sound[(z72_u32)key%EARLY_SLOTS];
}

static z72_u32 silent_photo(void)
{
    return !WORD(0xb25519b8u) && NATIVE(0x1063c7d5u,z72_u32,z72_u32)(0x057a)==1;
}

static int sound_allowed(enum sound_source source)
{
    return source==SOUND_PREVIEW || (silent_photo() &&
        (source==SOUND_CONFIRMED_PHOTO || !z72_photo_sound_owned()));
}

static void restore_burst(z72_u32 burst)
{
    if (!burst) return;
    z72_u32 consumed=burst-1;
    __atomic_compare_exchange_n(&burst_state,&consumed,burst,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

static void sound_done(z72_u32 event,const void *result);

static void release_sound_job(z72_u32 event,struct sound_job *job)
{
    (void)event;
    if (job->status) restore_burst(job->burst);
    __atomic_store_n(&job_queued,0,__ATOMIC_RELEASE);
}

static const struct sound_record pcm_record={1,31,0,0,0,0,1,18,sound_done};
static struct sound_job pcm_job={.record=&pcm_record,.release=release_sound_job};

static void prepare_pcm(z72_u32 clip,z72_u32 volume)
{
    if (prepared_clip==clip && prepared_volume==volume) return;
    /* Q8 gain keeps all five levels distinct without clipping full-scale WAVs. */
    static const int gains[SOUND_VOLUME_MAX]={64,102,154,205,256};
    const short *source=clips[clip-1];
    z72_u32 bytes=clip_bytes[clip-1];
    int gain=gains[volume-1];
    for (z72_u32 i=0;i<bytes/2;++i) playback_pcm[i]=(short)((source[i]*gain)/256);
    NATIVE(0x1034f9edu,void,void *,z72_u32)(playback_pcm,bytes);
    prepared_clip=clip;
    prepared_volume=volume;
}

static z72_u32 start_pcm(z72_u32 clip,z72_u32 volume,enum sound_source source,unsigned long long key)
{
    unsigned char speaker=0;
    NATIVE(0x1036f781u,z72_u32,unsigned char *)(&speaker);
    if (speaker!=1 || NATIVE(0x1036f867u,z72_u32,void)() || BYTE(SOUND_STATE)) return 0;
    if (sound_setting(SOUND_FILE)!=clip || !sound_allowed(source)) return 0;

    z72_u32 pcm_bytes=clip_bytes[clip-1];
    prepare_pcm(clip,volume);
    NATIVE(0x10360f44u,void,void *,const void *,z72_u32)(
        (void *)SOUND_CONTEXT,&pcm_record,sizeof(pcm_record));
    WORD(SOUND_STATE+4)=WORD(SOUND_STATE+12)=WORD(SOUND_STATE+16)=0;

    const z72_u32 format[]={0x01010502u,pcm_bytes,0};
    const z72_u32 tones[]={2,1,31,0,0,0,0,0};
    const z72_u32 data[]={(z72_u32)playback_pcm,pcm_bytes,1,0,0,0};
    const z72_u32 start[]={2,0x1026118du,0};
    if (NATIVE(0x10260cb5u,z72_u32,const z72_u32 *)(format)!=1 ||
        NATIVE(0x10260b4du,z72_u32,const z72_u32 *)(tones)!=1 ||
        NATIVE(0x10260e6bu,z72_u32,const z72_u32 *)(data)!=1 ||
        NATIVE(0x10260cfdu,z72_u32,const z72_u32 *)(start)!=1) return 0;
    BYTE(SOUND_LEFT_STATE)=1;
    /* The native right-channel flag is set only when a second playback
     * request is started. This stereo PCM clip uses one DMA stream. */
    BYTE(SOUND_STATE+2)=0;
    BYTE(SOUND_STATE)=1;
    if (key) __atomic_store_n(early_slot(key),key,__ATOMIC_RELEASE);
    __atomic_store_n(&pcm_playing,1,__ATOMIC_RELEASE);
    return 1;
}

static void sound_done(z72_u32 event,const void *result)
{
    if (event!=SOUND_FINISHED) return;
    __atomic_store_n(&pcm_playing,0,__ATOMIC_RELEASE);
    z72_u32 clip=restart_clip;
    restart_clip=0;
    if (clip && !((const z72_u32 *)result)[1] &&
        sound_setting(SOUND_BURST)==SOUND_BURST_RESTART)
        start_pcm(clip,sound_setting(SOUND_VOLUME),restart_source,0);
}

static z72_u32 sound_start(const z72_u32 *message)
{
    const struct sound_job *job=(const struct sound_job *)message[5];
    if (job!=&pcm_job)
        return NATIVE(SOUND_START_NATIVE,z72_u32,const z72_u32 *)(message);
    return start_pcm(job->clip,job->volume,job->source,job->photo_key);
}

static z72_u32 sound_restart(const z72_u32 *message)
{
    const struct sound_job *job=(const struct sound_job *)message[5];
    if (job!=&pcm_job || !job->restart ||
        !__atomic_load_n(&pcm_playing,__ATOMIC_ACQUIRE) ||
        sound_setting(SOUND_BURST)!=SOUND_BURST_RESTART ||
        sound_setting(SOUND_FILE)!=job->clip || !sound_allowed(job->source)) return 0;
    if (!restart_clip && BYTE(SOUND_LEFT_STATE)==1 && !NATIVE(SOUND_POST_STOP,z72_u32,void)())
        return 0;
    restart_clip=job->clip;
    restart_source=job->source;
    return 1;
}

static z72_u32 sound_stop(const z72_u32 *message)
{
    if (!__atomic_load_n(&pcm_playing,__ATOMIC_ACQUIRE))
        return NATIVE(SOUND_STOP_NATIVE,z72_u32,const z72_u32 *)(message);

    /* If EOF queued its own stop before the audio worker acknowledged ours,
     * SoundService sees both requests before the stop completion. */
    if (BYTE(SOUND_LEFT_STATE)==2) return 0;
    z72_u32 result=NATIVE(SOUND_STOP_NATIVE,z72_u32,const z72_u32 *)(message);
    if (!result) {
        BYTE(SOUND_LEFT_STATE)=1;
        restart_clip=0;
    }
    return result;
}

static void enqueue_sound(enum sound_source source,unsigned long long key,z72_u32 burst_mode)
{
    z72_u32 clip=sound_setting(SOUND_FILE);
    z72_u32 restart=burst_mode==SOUND_BURST_RESTART;
    z72_u32 playing=__atomic_load_n(&pcm_playing,__ATOMIC_ACQUIRE);
    if (!clip || ((BYTE(SOUND_STATE) || playing) && !(restart && playing)) ||
        !WORD(SOUND_MAILBOX) || !WORD(AUDIO_REPLY_EVENT) || !sound_allowed(source)) return;
    z72_u32 free=0;
    if (!__atomic_compare_exchange_n(&job_queued,&free,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return;

    z72_u32 burst=0;
    if (burst_mode==SOUND_BURST_FIRST) {
        burst=__atomic_load_n(&burst_state,__ATOMIC_ACQUIRE);
        if (!(burst&1u) || !__atomic_compare_exchange_n(&burst_state,&burst,burst-1,0,
                                                      __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            __atomic_store_n(&job_queued,0,__ATOMIC_RELEASE);
            return;
        }
    }
    pcm_job.status=0;
    pcm_job.source=source;
    pcm_job.photo_key=key;
    pcm_job.clip=clip;
    pcm_job.volume=sound_setting(SOUND_VOLUME);
    pcm_job.burst=burst;
    pcm_job.restart=restart;
    if (NATIVE(0x102b325du,z72_u32,z72_u32,struct sound_job *)(SOUND_REQUEST,&pcm_job)==1) return;
    restore_burst(burst);
    __atomic_store_n(&job_queued,0,__ATOMIC_RELEASE);
}

static z72_u32 burst_mode(z72_u32 drive)
{
    return drive==2 || drive==0x8010 || drive==0x8019 ?
        sound_setting(SOUND_BURST) : SOUND_BURST_EVERY;
}

static void confirmed_photo_sound(void)
{
    enqueue_sound(SOUND_CONFIRMED_PHOTO,0,burst_mode(NATIVE(DRIVE_MODE_NATIVE,z72_u32,void)()));
}

static void sound_shutter_event(z72_u32 fn)
{
    if (fn==SHUTTER_UP_NATIVE) full_down=0;
    else if (fn==SHUTTER_FULL_NATIVE && !full_down && sound_setting(SOUND_FILE)) {
        full_down=1;
        z72_u32 prior=__atomic_load_n(&burst_state,__ATOMIC_RELAXED);
        while (!__atomic_compare_exchange_n(&burst_state,&prior,(prior+2)|1u,0,
                                            __ATOMIC_RELEASE,__ATOMIC_RELAXED)) {}
    }
}

static z72_u32 photo_notify(z72_u32 event,z72_u32 argument,z72_u32 a2,z72_u32 a3)
{
    /* The RAW task supplies {flags, owner} at this call site. The later
     * image handoff identifies the same owner and sequence. */
    if (sound_setting(SOUND_FILE) && event==PHOTO_RAW_READY && argument &&
        ((z72_u32)__builtin_return_address(0)&~1u)==RAW_NOTIFY_RETURN &&
        silent_photo() && !z72_photo_sound_owned()) {
        z72_u32 owner=WORD(argument+4);
        unsigned long long key=photo_key(owner);
        if (key && __atomic_load_n(early_slot(key),__ATOMIC_ACQUIRE)!=key) {
            z72_u32 drive=NATIVE(DRIVE_MODE_NATIVE,z72_u32,void)();
            if (drive==SINGLE_RELEASE) enqueue_sound(SOUND_PHOTO_NOTICE,key,SOUND_BURST_EVERY);
            else if (burst_mode(drive)==SOUND_BURST_FIRST) {
                /* Associate already-suppressed RAW frames with their own
                 * handoffs, even when the next full press arrives first. */
                if (!(__atomic_load_n(&burst_state,__ATOMIC_ACQUIRE)&1u))
                    __atomic_store_n(early_slot(key),key,__ATOMIC_RELEASE);
                else enqueue_sound(SOUND_PHOTO_NOTICE,key,SOUND_BURST_FIRST);
            }
        }
    }
    if (event==PHOTO_INPUT_READY && argument) {
        unsigned long long key=photo_key(argument);
        unsigned long long expected=key;
        if ((!key || !__atomic_compare_exchange_n(early_slot(key),&expected,0,0,
                                                 __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) &&
            sound_setting(SOUND_FILE) && !z72_photo_sound_owned())
            enqueue_sound(SOUND_PHOTO_NOTICE,0,burst_mode(NATIVE(DRIVE_MODE_NATIVE,z72_u32,void)()));
    }
    return NATIVE(PHOTO_NOTIFY_NATIVE,z72_u32,z72_u32,z72_u32,z72_u32,z72_u32)(event,argument,a2,a3);
}

static u32 sound_ready(void)
{
    return WORD(PHOTO_NOTIFY_SLOT)==PHOTO_NOTIFY_NATIVE && WORD(SOUND_START_SLOT)==SOUND_START_NATIVE &&
        !WORD(SOUND_PLAYING_START_SLOT) && !WORD(SOUND_RETIRING_START_SLOT) &&
        WORD(SOUND_PLAYING_STOP_SLOT)==SOUND_STOP_NATIVE && WORD(SOUND_RETIRING_STOP_SLOT)==SOUND_STOP_NATIVE &&
        z72_shutter_input_ready() &&
        WORD(PHOTO_NOTIFY_NATIVE-1u)==0x4ff0e92du &&
        WORD(0x10260cb4u)==0xb08cb510u && WORD(0x102b325cu)==0x460cb570u &&
        (unsigned short)HALF(SOUND_POST_STOP-1u)==0xb570u;
}

int sound_available(z72_u32 clip)
{
    return clip>=1 && clip<=SOUND_CLIP_COUNT && __atomic_load_n(&clip_bytes[clip-1],__ATOMIC_ACQUIRE);
}

int sound_unavailable(z72_u32 clip)
{
    return clip>=1 && clip<=SOUND_CLIP_COUNT &&
        (__atomic_load_n(&unavailable_clips,__ATOMIC_ACQUIRE)&(1u<<(clip-1)));
}

/* Called by the settings restore or the menu. Audio only consumes
 * clips after publication, and a published clip stays cached until shutdown. */
int sound_load_clip(char drive,z72_u32 clip,struct sound_preload_timing *timing)
{
    static z72_u32 loading;
    if (!drive || clip<1 || clip>SOUND_CLIP_COUNT) return 0;
    if (sound_available(clip)) return 1;
    if (!sound_installed && !sound_ready()) return 0;
    if (__atomic_exchange_n(&loading,1,__ATOMIC_ACQUIRE)) return 0;
    char path[]="?:\\SHUTTER1.WAV";
    path[0]=drive;
    path[sizeof("?:\\SHUTTER")-1]=(char)('0'+clip);
    z72_u32 index=clip-1, bit=1u<<index;
    z72_u32 bytes=__atomic_load_n(&clip_bytes[index],__ATOMIC_ACQUIRE);
    if (!bytes) bytes=read_sound(path,&clips[index],timing);
    if (bytes) {
        __atomic_fetch_and(&unavailable_clips,~bit,__ATOMIC_RELEASE);
        __atomic_store_n(&clip_bytes[index],bytes,__ATOMIC_RELEASE);
    } else __atomic_fetch_or(&unavailable_clips,bit,__ATOMIC_RELEASE);
    __atomic_store_n(&loading,0,__ATOMIC_RELEASE);
    return bytes!=0;
}

void sound_preview(void)
{
    enqueue_sound(SOUND_PREVIEW,0,SOUND_BURST_EVERY);
}

static void sound_install(void)
{
    if (!sound_ready() || !z72_shutter_input_install()) return;
    WORD(SOUND_START_SLOT)=(z72_u32)sound_start;
    WORD(SOUND_PLAYING_START_SLOT)=WORD(SOUND_RETIRING_START_SLOT)=(z72_u32)sound_restart;
    WORD(SOUND_PLAYING_STOP_SLOT)=WORD(SOUND_RETIRING_STOP_SLOT)=(z72_u32)sound_stop;
    __asm__ volatile("dmb sy" ::: "memory");
    WORD(PHOTO_NOTIFY_SLOT)=(z72_u32)photo_notify;
    if (WORD(RAW_NOTIFY_SLOT)==PHOTO_NOTIFY_NATIVE && WORD(RAW_NOTIFY_RETURN-4u)==0x47904669u &&
        WORD(DRIVE_MODE_NATIVE+1u)==0x200841f0u)
        WORD(RAW_NOTIFY_SLOT)=(z72_u32)photo_notify;
    sound_installed=1;
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_shutter_sound={
    .setup=&sound_menu,.settings_profiles=sound_settings_profiles,.install_hooks=sound_install,
    .observe_shutter=sound_shutter_event,.play_photo_sound=confirmed_photo_sound,
    .diagnostics=&sound_diagnostics
};
