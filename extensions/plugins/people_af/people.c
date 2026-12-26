/* SPDX-License-Identifier: MIT */
#include "people.h"
#include "subject_af.h"
#include "subject_af_peer.h"
#include "subject_af_match.h"
#include "diagnostics.h"
#include "subject_af_face.h"
#include "people_twostage_infer.h"

typedef z72_u32 u32;
typedef uint16_t u16;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define WORD(a) (*(volatile u32 *)(a))
#define BYTE(a) (*(const volatile unsigned char *)(a))
#define LOAD(a) __atomic_load_n(&(a),__ATOMIC_ACQUIRE)
#define STORE(a,v) __atomic_store_n(&(a),(v),__ATOMIC_RELEASE)
#define INC(a) __atomic_add_fetch(&(a),1u,__ATOMIC_RELAXED)

enum {
    FLAG_EYES=0x40u, EYE_WORD=18u, EYE_STRIDE=5u,
    CAPTURE_MS=65u, MAX_AGE_MS=180u, PATCH_SIDE=5u, PATCH_BYTES=PATCH_SIDE*PATCH_SIDE
};
enum { SNAPSHOT_IDLE, SNAPSHOT_FILLING, SNAPSHOT_READY, SNAPSHOT_BUSY };
enum { SNAPSHOT_EVENT=1u };
struct people_sample {
    struct face_hit box;
    struct z72_subject_af_roi roi;
    int known_x,known_y;
    u32 epoch,focus,area,tick,is_face;
};
struct people_result {
    struct people_sample sample;
    struct eye_pair eyes;
    unsigned valid,mask,raw_mask;
    unsigned char patch[PATCH_BYTES];
};

/* The recognition task is the sole producer. It never waits for inference. */
static _Alignas(64) unsigned char pixels[FACE_IMAGE_WIDTH*FACE_IMAGE_HEIGHT];
static struct people_sample snapshot;
static struct people_result recent;
/* Protected by result_lock. The seed always belongs to the original detection. */
static struct subject_patch wide_seed;
static struct z72_subject_af_task task;
static u32 snapshot_event,snapshot_state,result_lock,last_tick,last_epoch;
static u32 single_frames,head_runs,peer_hits,head_boxes,eye_boxes;

static u32 property(u32 id) { return CALL(0x1063c7d5u,u32,u32)(id); }

static int current(u32 epoch)
{
    u32 focus=property(Z72_SUBJECT_AF_FOCUS);
    return epoch==people_af_enabled_epoch() && epoch && focus==snapshot.focus &&
        z72_face_area(focus,Z72_FACE_PEOPLE)==snapshot.area;
}

static int box_valid(const struct face_hit *b)
{
    return b->width>=16u && b->width<=128u && b->height>=2u && b->height<=192u &&
           b->x<FACE_IMAGE_WIDTH && b->y<FACE_IMAGE_HEIGHT;
}

static int abs_int(int x) { return x<0 ? -x : x; }

static int patch(const unsigned char *frame,const struct face_hit *box,unsigned char *output)
{
    int w=face_clamp(box->width,12,40),h=face_clamp(box->height,12,40);
    int left=face_clamp((int)box->x-w/2,0,FACE_IMAGE_WIDTH-w-1);
    int top=face_clamp((int)box->y-h/2,0,FACE_IMAGE_HEIGHT-h-1);
    int low=255,high=0;
    for (unsigned y=0;y<PATCH_SIDE;++y) {
        const unsigned char *row=frame+(top+(2*y+1)*h/(2*PATCH_SIDE))*FACE_IMAGE_WIDTH+left;
        for (unsigned x=0;x<PATCH_SIDE;++x) {
            unsigned at=(2*x+1)*w/(2*PATCH_SIDE);
            int value=(row[at]+row[at+1]+row[at+FACE_IMAGE_WIDTH]+row[at+1+FACE_IMAGE_WIDTH]+2)>>2;
            *output++=(unsigned char)value;
            if (value<low) low=value;
            if (value>high) high=value;
        }
    }
    return high-low>=20;
}

static int same_patch(const unsigned char *image,const struct people_result *result)
{
    unsigned char probe[PATCH_BYTES];
    if (!patch(image,&result->sample.box,probe)) return 0;
    unsigned error=0;
    for (unsigned i=0;i<PATCH_BYTES;++i) error+=abs_int((int)probe[i]-result->patch[i]);
    return error<=12*PATCH_BYTES;
}

static void seed_wide(const struct face_hit *box)
{
    wide_seed.x=(int)box->x;
    wide_seed.y=(int)box->y;
    wide_seed.side=face_clamp(box->width,16,40);
    if (!subject_patch_sample(pixels,wide_seed.x,wide_seed.y,wide_seed.side,wide_seed.pixels))
        wide_seed.side=0;
}

static int clamp_box(int x,int y,struct face_hit *box)
{
    if (x<0 || x>=FACE_IMAGE_WIDTH || y<0 || y>=FACE_IMAGE_HEIGHT) return 0;
    unsigned ux=(unsigned)x,uy=(unsigned)y;
    unsigned max_w=2u*(ux<FACE_IMAGE_WIDTH-1u-ux ? ux : FACE_IMAGE_WIDTH-1u-ux);
    unsigned max_h=2u*(uy<FACE_IMAGE_HEIGHT-1u-uy ? uy : FACE_IMAGE_HEIGHT-1u-uy);
    if (box->width>max_w) box->width=max_w;
    if (box->height>max_h) box->height=max_h;
    box->x=ux;
    box->y=uy;
    return box_valid(box);
}

static int locate(const unsigned char *image,const struct people_result *result,
                  struct face_hit *box,int *dx,int *dy)
{
    const struct people_sample *from=&result->sample;
    struct subject_patch_match m;
    *box=from->box;
    /* The camera owns the position of a native face. Only shift supplemental boxes. */
    if (from->is_face || from->area!=Z72_SUBJECT_AF_WIDE || !wide_seed.side ||
        !subject_patch_track(image,&wide_seed,0,0,0,8,&m)) return same_patch(image,result);
    if (!clamp_box(m.x,m.y,box) || !z72_subject_af_contains(&from->roi,box->x,box->y)) return 0;
    *dx=m.x-wide_seed.x;
    *dy=m.y-wide_seed.y;
    return 1;
}

struct portrait_duration { u32 runs,total,max; };
static struct portrait_duration detection,localization;
static u32 local_frames;

static void measure(struct portrait_duration *duration,u32 start)
{
    u32 elapsed=z72_subject_af_tick()-start;
    INC(duration->runs);
    STORE(duration->total,LOAD(duration->total)+elapsed);
    if (elapsed>LOAD(duration->max)) STORE(duration->max,elapsed);
}

/* Sample raw luma to compute the two-tier low-light gain curve. */
static unsigned portrait_scene_mean(const unsigned char *raw)
{
    unsigned sum=0;
    for (unsigned y=8;y<256;y+=16)
        for (unsigned x=8;x<384;x+=16) sum+=raw[y*384+x];
    return sum/384u;
}

static unsigned portrait_gain(unsigned mean)
{
    if (!mean || mean>=80u) return 256u;
    if (mean<=29u) {
        unsigned gain=z72_subject_af_div(96u*256u,mean);
        return gain>1280u ? 1280u : gain;
    }
    return z72_subject_af_div(80u*256u,mean);
}

static const unsigned char *portrait_input(const unsigned char *raw,unsigned gain)
{
    static _Alignas(64) unsigned char corrected[384*256];
    if (gain==256) return raw;
    unsigned char curve[256];
    /* Keep the top of the curve monotone so bright faces retain detail. */
    unsigned knee=z72_subject_af_div(192u*256u,gain);
    unsigned slope=z72_subject_af_div(63u*65536u,255u-knee);
    for (unsigned i=0;i<256;++i)
        curve[i]=i<=knee ? (i*gain+128)>>8 : 192+(((i-knee)*slope+32768)>>16);
    for (unsigned i=0;i<sizeof(corrected);++i) corrected[i]=curve[raw[i]];
    return corrected;
}

static int find_person(struct people_sample *job,const unsigned char *input,
                       struct eye_pair *eyes,unsigned *eye_mask,int *have_eyes)
{
    struct z72_subject_af_hit hit;
    *have_eyes=0;
    *eye_mask=0;
    INC(head_runs);
    int found=z72_subject_af_peer_infer(Z72_SUBJECT_AF_PEOPLE,input,&job->roi,job->epoch,current,&hit);
    if (found<0) {
        INC(local_frames);
        if (!current(job->epoch)) return 0;
        *have_eyes=1;
        return people_twostage_detect(input,&job->roi,&job->box,eyes,eye_mask);
    }
    if (!found) return 0;
    struct z72_subject_af_box r;
    if (!z72_subject_af_make_box(&hit,FACE_IMAGE_WIDTH,FACE_IMAGE_HEIGHT,&r)) return 0;
    job->box=(struct face_hit){r.x,r.y,r.width,r.height,0};
    INC(peer_hits);
#ifdef Z72_BIRD_S4
    const struct z72_subject_af_work *work=z72_subject_af_people_work();
    if (work->tag==PEOPLE_TS_TAG) {
        *eye_mask=work->target&3u;
        eyes->p[0]=(struct eye_point){(int)(work->rows&0x3ffu),(int)((work->rows>>10u)&0x1ffu),0};
        eyes->p[1]=(struct eye_point){(int)(work->assisted&0x3ffu),(int)((work->assisted>>10u)&0x1ffu),0};
        *have_eyes=1;
    }
#endif
    return 1;
}

static void portrait_refresh(struct people_result *next)
{
    struct people_sample *job=&next->sample;
    unsigned mean=portrait_scene_mean(pixels);
    const unsigned char *input=portrait_input(pixels,portrait_gain(mean));
    int have_eyes=0;
    if (!job->is_face) {
        u32 start=z72_subject_af_tick();
        int found=find_person(job,input,&next->eyes,&next->raw_mask,&have_eyes);
        measure(&detection,start);
        if (!found || !current(job->epoch) || z72_subject_af_tick()-job->tick>MAX_AGE_MS) return;
    }
    struct face_hit *box=&job->box;
    if (!box_valid(box) || !z72_subject_af_contains(&job->roi,box->x,box->y) ||
        !patch(pixels,box,next->patch)) return;
    if (!have_eyes) {
        u32 start=z72_subject_af_tick();
        next->raw_mask=people_twostage_eyes(input,box,&next->eyes);
        measure(&localization,start);
    }
    if (job->is_face) {
        next->mask=people_twostage_filter_known(&next->eyes,next->raw_mask,(int)box->width,
                                                job->known_x,job->known_y);
        next->valid=next->mask!=0;
    } else {
        next->mask=next->raw_mask;
        next->valid=1;
    }
}

static void refresh_stats(struct z72_diagnostic_log *log)
{
    z72_diagnostics_text(log,"model","people_twostage");
    z72_diagnostics_u32(log,"local_runs",LOAD(local_frames));
    u32 n=LOAD(detection.runs);
    z72_diagnostics_u32(log,"detect_avg_ms",n ? z72_subject_af_div(LOAD(detection.total),n) : 0);
    z72_diagnostics_u32(log,"detect_max_ms",LOAD(detection.max));
    n=LOAD(localization.runs);
    z72_diagnostics_u32(log,"eye_runs",n);
    z72_diagnostics_u32(log,"eye_avg_ms",n ? z72_subject_af_div(LOAD(localization.total),n) : 0);
    z72_diagnostics_u32(log,"eye_max_ms",LOAD(localization.max));
}

static void people_worker(void *unused)
{
    (void)unused;
    for (;;) {
        if ((int)snapshot_event>0 &&
            CALL(0x10361117u,int,u32 *,u32,u32 *,u32)(&snapshot_event,SNAPSHOT_EVENT,0,UINT32_MAX)) {
            /* Clear the bit before releasing the slot for the next frame. */
            CALL(0x103610d3u,void,u32 *,u32)(&snapshot_event,SNAPSHOT_EVENT);
        } else {
            CALL(0x103dc539u,void,u32)(people_af_enabled_epoch() ? 5u : 60u);
        }
        u32 state=SNAPSHOT_READY;
        if (__atomic_compare_exchange_n(&snapshot_state,&state,SNAPSHOT_BUSY,0,
                                        __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            struct people_result next={0};
            next.sample=snapshot;
            struct people_sample *job=&next.sample;
            if (current(job->epoch) && z72_subject_af_tick()-job->tick<=MAX_AGE_MS) {
                portrait_refresh(&next);
                if (current(job->epoch) && !__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) {
                    if (next.valid && !job->is_face && job->area==Z72_SUBJECT_AF_WIDE) seed_wide(&job->box);
                    CALL(0x10360f44u,void,void *,const void *,u32)(&recent,&next,sizeof(recent));
                    STORE(result_lock,0);
                }
            }
            STORE(snapshot_state,SNAPSHOT_IDLE);
        }
    }
}

static void capture(const unsigned char *image,const struct people_sample *sample)
{
    u32 expected=SNAPSHOT_IDLE;
    if (!__atomic_compare_exchange_n(&snapshot_state,&expected,SNAPSHOT_FILLING,0,
                                     __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) return;
    if (last_epoch==sample->epoch && sample->tick-last_tick<CAPTURE_MS) {
        STORE(snapshot_state,SNAPSHOT_IDLE);
        return;
    }
    last_epoch=sample->epoch;
    last_tick=sample->tick;
    CALL(0x10360f44u,void,void *,const void *,u32)(&snapshot,sample,sizeof(snapshot));
    CALL(0x10360f44u,void,void *,const void *,u32)(pixels,image,sizeof(pixels));
    STORE(snapshot_state,SNAPSHOT_READY);
    if ((int)snapshot_event>0)
        CALL(0x103610cdu,void,u32 *,u32)(&snapshot_event,SNAPSHOT_EVENT);
}

static int has_eye(const volatile u16 *eye) { return eye[2]!=0 && eye[3]!=0; }

static u32 write_eyes(volatile u16 *entry,const struct eye_pair *eyes,u32 mask,u32 width,
                      const struct z72_subject_af_roi *roi)
{
    u32 added=0;
    for (unsigned i=0;i<2;++i) {
        if (!(mask&(1u<<i))) continue;
        volatile u16 *out=entry+EYE_WORD+i*EYE_STRIDE;
        if (has_eye(out)) {
            out=entry+EYE_WORD+(1u-i)*EYE_STRIDE;
            if (has_eye(out)) continue;
        }
        const struct eye_point *point=&eyes->p[i];
        if (!z72_subject_af_contains(roi,point->x,point->y)) continue;
        u32 side=(u32)face_clamp((int)(width*22u+50u)/100,4,28);
        unsigned edge_x=point->x<192 ? (unsigned)point->x : 383u-point->x;
        unsigned edge_y=point->y<128 ? (unsigned)point->y : 255u-point->y;
        unsigned max_side=2u*(edge_x<edge_y ? edge_x : edge_y);
        if (side>max_side) side=max_side;
        if (side<4u) continue;
        out[0]=(u16)point->x; out[1]=(u16)point->y;
        out[2]=(u16)side; out[3]=(u16)side; out[4]=650u;
        ++added;
    }
    return added;
}

static int same_roi(const struct z72_subject_af_roi *a,const struct z72_subject_af_roi *b)
{
    return a->left==b->left && a->top==b->top && a->right==b->right && a->bottom==b->bottom;
}

static void apply(u32 job,const unsigned char *image,const struct people_sample *sample,int eye_stage)
{
    if (__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return;
    const struct people_result *result=&recent;
    const struct people_sample *from=&result->sample;
    struct face_hit box;
    int dx=0,dy=0;
    if (!result->valid || from->epoch!=sample->epoch || from->focus!=sample->focus ||
        from->area!=sample->area || !same_roi(&from->roi,&sample->roi) ||
        from->is_face!=sample->is_face || sample->tick-from->tick>MAX_AGE_MS ||
        !locate(image,result,&box,&dx,&dy) || people_af_enabled_epoch()!=sample->epoch) {
        STORE(result_lock,0);
        return;
    }
    volatile u16 *entry=(volatile u16 *)(job+Z72_FACE_ENTRIES);
    unsigned mask=0,width=box.width;
    if (sample->is_face) {
        const struct face_hit *a=&from->box,*b=&sample->box;
        int tolerance=(int)b->width/8;
        if (eye_stage && abs_int((int)a->x-(int)b->x)<=tolerance &&
            abs_int((int)a->y-(int)b->y)<=tolerance && abs_int((int)a->width-(int)b->width)<=tolerance)
            mask=sample->known_x<0 ? (from->known_x<0 ? result->mask : 0) :
                people_twostage_filter_known(&result->eyes,result->raw_mask,(int)b->width,
                                             sample->known_x,sample->known_y);
        width=b->width;
    } else {
        z72_face_write(job,(int)box.x,(int)box.y,box.width,box.height);
        INC(head_boxes);
        if (eye_stage) mask=result->mask;
    }
    struct eye_pair eyes=result->eyes;
    int hw=((int)box.width-1)>>1,hh=((int)box.height-1)>>1;
    for (unsigned i=0;i<2;++i) {
        eyes.p[i].x+=dx;
        eyes.p[i].y+=dy;
        if (!sample->is_face && (mask&(1u<<i)) &&
            (abs_int(eyes.p[i].x-(int)box.x)>hw || abs_int(eyes.p[i].y-(int)box.y)>hh))
            mask&=~(1u<<i);
    }
    if (write_eyes(entry,&eyes,mask,width,&sample->roi)) {
        INC(eye_boxes);
        if (mask!=3 && sample->known_x<0) INC(single_frames);
    }
    if (!sample->is_face) WORD(job+Z72_FACE_COUNT)=1;
    STORE(result_lock,0);
}

static void people_supplement(u32 job,u32 focus,u32 area)
{
    u32 epoch=people_af_enabled_epoch();
    if (!epoch) return;
    u32 kind=WORD(WORD(job+0x0cu)+4u);
    if (kind!=0x200u && kind!=0x203u) return;
    u32 faces=WORD(job+Z72_FACE_COUNT);
    if (faces>1) return;
    int eye_stage=(BYTE(job+0x1cu)&FLAG_EYES)!=0;
    struct people_sample sample={.epoch=epoch,.focus=focus,.area=area,
                                 .tick=z72_subject_af_tick(),.is_face=faces,.known_x=-1,.known_y=-1};
    const unsigned char *image=z72_face_input(job,area,&sample.roi);
    if (!image) return;
    if (faces) {
        if (!eye_stage) return;
        const volatile u16 *entry=(const volatile u16 *)(job+Z72_FACE_ENTRIES);
        const volatile u16 *first=entry+EYE_WORD,*second=first+EYE_STRIDE;
        if ((entry[4]&255u) || (has_eye(first) && has_eye(second))) return;
        sample.box=(struct face_hit){entry[0],entry[1],entry[2],entry[3],0};
        if (!box_valid(&sample.box) || !z72_subject_af_contains(&sample.roi,sample.box.x,sample.box.y)) return;
        if (has_eye(first) || has_eye(second)) {
            const volatile u16 *known=has_eye(first) ? first : second;
            sample.known_x=known[0]; sample.known_y=known[1];
        }
    }
    apply(job,image,&sample,eye_stage);
    capture(image,&sample);
}

int people_af_ready(void)
{
    return z72_face_stage_ready(Z72_FACE_PEOPLE);
}

void people_af_install(void)
{
    CALL(0x10361083u,void,u32 *)(&snapshot_event);
    if (!z72_subject_af_start_task(&task,2u,people_worker)) return;
    z72_face_stage_register(Z72_FACE_PEOPLE,people_supplement);
}

static void collect(struct z72_diagnostic_log *log)
{
    refresh_stats(log);
    z72_diagnostics_u32(log,"enabled",!!people_af_enabled_epoch());
    z72_diagnostics_u32(log,"worker",LOAD(task.started));
    z72_diagnostics_u32(log,"head_runs",LOAD(head_runs));
    z72_diagnostics_u32(log,"peer_hits",LOAD(peer_hits));
    z72_diagnostics_u32(log,"head_frames",LOAD(head_boxes));
    z72_diagnostics_u32(log,"single_frames",LOAD(single_frames));
    z72_diagnostics_u32(log,"eye_frames",LOAD(eye_boxes));
}

const struct z72_diagnostics_source people_af_diagnostics={ "people_af", collect };
