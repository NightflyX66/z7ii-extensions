/* SPDX-License-Identifier: MIT */
#ifndef Z72_MENU_SCROLL_MOTION_H
#define Z72_MENU_SCROLL_MOTION_H

/* Logical pixels in GuiMnu's 720 x 480 space. Positive reveals later rows.
 * Carry is the distance the finger would cover in another 100 ms. */
/* Largest scrollable viewport and longest menu in the C 1.70 list tables. */
enum { SCROLL_MAX_SLOTS=8, SCROLL_MAX_ITEMS=129, SCROLL_MAX_CARRY=320 };
struct scroll_rect { short x,y,right,bottom; };
struct scroll_drag {
    unsigned time;
    int y,carry;
};

static inline unsigned scroll_div(unsigned a,unsigned b)
{
#if defined(__arm__)
    unsigned q;
    __asm__(".arch_extension idiv\n\tudiv %0,%1,%2" : "=r"(q) : "r"(a),"r"(b));
    return q;
#else
    return a/b;
#endif
}

static inline int scroll_abs(int v) { return v<0 ? -v : v; }
static inline int scroll_clamp(int v,int lo,int hi) { return v<lo ? lo : v>hi ? hi : v; }

/* Put the unscaled rows at the far end of the three-screen bitmap.
 * Leave room for rounding between the LCD and logical coordinates. */
static inline int scroll_spare_y(int height,int crop,int rows)
{
    if (height<1 || height>682 || crop<0 || crop>2*height ||
        rows<=0 || rows+4>height) return -1;
    return crop<height ? 3*height-rows : 0;
}

/* C 1.70 also sends the row-change notification for taps. Only the
 * synchronous notification at the end of our own glide is harmless. */
enum { SCROLL_ROW_CHANGED=0x2cc };
static inline int scroll_keep_rows(unsigned event,int settling,int parked)
{
    return event==SCROLL_ROW_CHANGED && settling && parked;
}

/* C 1.70 adds two pixels above and below each row. A fixed label,
 * another column or a separator inside the list breaks this mapping. */
static inline int scroll_pitch(const struct scroll_rect *rows,int slots)
{
    if (!rows || slots<2 || slots>SCROLL_MAX_SLOTS) return 0;
    int pitch=rows->bottom-rows->y+4;
    if (pitch<32 || pitch>60 || rows->right<=rows->x) return 0;
    for (int i=1;i<slots;++i)
        if (rows[i].x!=rows->x || rows[i].right!=rows->right ||
            rows[i].y!=rows->y+i*pitch || rows[i].bottom!=rows->bottom+i*pitch) return 0;
    return pitch;
}

static inline void scroll_sample(struct scroll_drag *drag,int y,unsigned now)
{
    unsigned dt=now-drag->time;
    if (dt<6) return; /* Accumulate samples delivered in one GUI tick. */
    int dy=drag->y-y;
    drag->y=y;
    drag->time=now;
    if (dt>90) {
        drag->carry=0;
        return;
    }
    int speed=scroll_div(scroll_abs(dy)*100u,dt);
    if (speed>SCROLL_MAX_CARRY) speed=SCROLL_MAX_CARRY;
    if (dy<0) speed=-speed;
    if (drag->carry*speed>0 || !speed) speed=(drag->carry+speed)/2;
    drag->carry=speed;
}

static inline int scroll_decay(int carry,unsigned age)
{
    if (age>=88) return 0;
    if (age>24) carry=carry*(int)(88-age)/64;
    return scroll_abs(carry)<24 ? 0 : carry;
}

static inline int scroll_release(const struct scroll_drag *drag,unsigned now)
{
    return scroll_decay(drag->carry,now-drag->time);
}

static inline int scroll_vertical(int distance,unsigned direction)
{
    return distance>0 ? direction>=6 && direction<=8 : direction>=2 && direction<=4;
}

static inline int scroll_average(int distance,unsigned dt,unsigned direction)
{
    if (!dt || !scroll_vertical(distance,direction)) return 0;
    int speed=scroll_div(100u*scroll_abs(distance),dt);
    if (speed<24) return 0;
    if (speed>SCROLL_MAX_CARRY) speed=SCROLL_MAX_CARRY;
    return distance<0 ? -speed : speed;
}

/* A native flick can have just one movement sample after a long press.
 * Use its average speed only if the movement is fresh and the firmware
 * reports the same vertical direction. A held drag must stay at rest. */
static inline int scroll_flick(const struct scroll_drag *drag,unsigned now,
                               unsigned pressed,int distance,unsigned direction)
{
    unsigned dt=now-pressed;
    if (drag->carry || dt<6 || dt>240) return scroll_release(drag,now);
    return scroll_decay(scroll_average(distance,dt,direction),now-drag->time);
}

static inline int scroll_substantial(int distance,int span)
{
    return scroll_abs(distance)>=96 && 3*scroll_abs(distance)>=span;
}

/* Only for a native FLICK with no timed movement sample. A burst of
 * queued events can be dispatched in one tick. Bound its inferred speed
 * so a short swipe cannot turn into a full-speed throw. */
static inline int scroll_quick_flick(int dx,int distance,unsigned dt,unsigned direction,int span)
{
    int length=scroll_abs(distance);
    if (length<24 || scroll_abs(dx)>=length) return 0;
    /* With no intermediate samples only Nikon's FLICK can distinguish
     * resting before a swipe from a slow drag. Require a substantial move
     * before discounting any time spent at the starting point. */
    if (dt>160 && !scroll_substantial(distance,span)) return 0;
    return scroll_average(distance,dt<40 ? 40 : dt>260 ? 260 : dt,direction);
}

/* The press can precede actual motion by seconds. Keep a short history
 * of movement only. Sample time precedes the draw, while 'moved' is the
 * time the menu was ready for more input after that draw. */
enum { SCROLL_HISTORY=8 };
struct scroll_point { unsigned time; int y; };
struct scroll_sweep {
    unsigned moved,first_draw;
    int y,direction,reused;
    unsigned count;
    struct scroll_point history[SCROLL_HISTORY];
};

static inline int scroll_moved(struct scroll_sweep *s,int y,unsigned now)
{
    int dy=s->y-y;
    if (scroll_abs(dy)<8) return 0;
    int direction=dy>0 ? 1 : -1;
    if (!s->direction) s->direction=direction;
    else if (s->direction!=direction) s->direction=2; /* Reversed. */
    s->y=y;
    s->moved=now;
    s->history[s->count++ % SCROLL_HISTORY]=(struct scroll_point){now,y};
    return 1;
}

/* Estimate a lower bound on release speed over recent movement. One slow
 * redraw can separate two valid samples by more than 90 ms. A burst of
 * queued samples must not look like an instantaneous full-speed throw. */
static inline int scroll_recent(const struct scroll_sweep *s,unsigned age,unsigned minimum)
{
    if (s->count<2) return 0;
    struct scroll_point end=s->history[(s->count-1)%SCROLL_HISTORY],start=end;
    for (unsigned i=2;i<=s->count && i<=SCROLL_HISTORY;++i) {
        struct scroll_point point=s->history[(s->count-i)%SCROLL_HISTORY];
        if (end.time-point.time>160) break;
        start=point;
    }
    int distance=scroll_abs(start.y-end.y);
    unsigned dt=end.time-start.time;
    if (dt<minimum) dt=minimum;
    dt+=age>24 ? 24 : age;
    int speed=scroll_div(100u*distance,dt<80 ? 80 : dt);
    /* Fade the correction out for deliberate drags below 1000 px/s.
     * At 500 px/s or less, leave the single-sample estimate alone. */
    if (speed<100) speed=2*(speed-50);
    return scroll_clamp(speed,0,200);
}

/* A first redraw can make several drag samples arrive in a single GUI
 * tick. For a confirmed flick, allow a conservative 48 ms per interval
 * instead of treating the entire redraw as time spent moving the finger.
 * Keep the existing estimate for normally spaced samples and long drags. */
static inline int scroll_queued(const struct scroll_sweep *s,int distance,unsigned elapsed,int burst)
{
    if (s->first_draw<64 || s->first_draw>220 || !s->count || s->count>SCROLL_HISTORY)
        return 0;
    if (s->count==1) {
        if (scroll_abs(distance)<48 || elapsed<s->first_draw || elapsed>220) return 0;
        return scroll_clamp(scroll_div(100u*scroll_abs(distance),elapsed),0,60);
    }
    if (s->count<3) return 0;
    struct scroll_point start=s->history[0],end=s->history[s->count-1];
    if (!burst && end.time-start.time-s->first_draw>6) return 0;
    int speed=scroll_div(100u*scroll_abs(end.y-start.y),48*(s->count-1));
    return scroll_clamp(speed,0,140);
}

static inline int scroll_swipe(const struct scroll_sweep *s,int carry,int dx,int distance,
                               int span,unsigned elapsed,unsigned now,int flick)
{
    unsigned age=now-s->moved;
    if (age>=88 || scroll_abs(dx)>=scroll_abs(distance) ||
        s->direction!=(distance>0 ? 1 : -1) || carry*distance<0) return carry;
    /* A faster restore can split a single batch of flick samples over
     * two GUI ticks. A tiny interval between those ticks is a poor
     * velocity estimate. Use the whole burst over the typical uncached
     * startup interval. Only adjust the estimate, never delay a frame. */
    enum { START_MS=120 };
    int burst=0;
    if (s->reused && flick && s->count>=3 && s->count<=4 && s->first_draw>=64 &&
        s->first_draw<START_MS-6 && s->history[1].time-s->history[0].time-s->first_draw<=6) {
        unsigned dt=s->history[s->count-1].time-s->history[0].time;
        if (dt<START_MS) {
            unsigned gap=START_MS-dt;
            /* Retain the normal stop at 88 ms even after a fast restore. */
            if (age>56) gap=gap*(88-age)/32;
            if (gap>age) elapsed+=gap-age;
            age=age>gap ? age-gap : 0;
            int mean=elapsed && elapsed<=240 ? scroll_div(100u*scroll_abs(distance),elapsed) : 0;
            if (mean>SCROLL_MAX_CARRY) mean=SCROLL_MAX_CARRY;
            carry=scroll_decay(distance>0 ? mean : -mean,age);
            burst=1;
        }
    }
    int speed=scroll_recent(s,age,burst ? START_MS : 0);
    /* Preserve the full-swipe estimate when the entire stroke was fast.
     * A lone move after a long press needs a confirmed vertical flick. */
    if (elapsed<=260 && 8*scroll_abs(distance)>=5*span) {
        int mean=scroll_div(75u*scroll_abs(distance),elapsed<40 ? 40 : elapsed);
        if (mean>speed) speed=mean;
    }
    if (flick && scroll_substantial(distance,span)) {
        int minimum=scroll_div(100u*scroll_abs(distance),260);
        if (minimum>speed) speed=minimum;
    }
    if (flick) {
        int estimate=scroll_queued(s,distance,elapsed,burst);
        if (estimate>speed) speed=scroll_clamp(estimate,speed,speed+30);
    }
    speed=scroll_decay(scroll_clamp(speed,0,SCROLL_MAX_CARRY),age);
    if (scroll_abs(carry)>=speed) return carry;
    return distance>0 ? speed : -speed;
}

/* Follow the measured movement immediately, up to one row. In particular
 * a drag back across a partial row can already use the preceding slot. */
static inline int scroll_first_frame(int resume,int dy,int top,int last,int pitch)
{
    int step=scroll_clamp(dy,-pitch,pitch);
    return scroll_clamp(resume+step,-top*pitch,(last-top)*pitch);
}

/* All offsets are absolute logical pixels in the visible list. */
struct scroll_glide { int start,end,duration; };

/* Advance in small steps even when a display callback is late. */
static inline unsigned scroll_tick(unsigned dt) { return dt>48 ? 48 : dt; }

/* A cache switch must land on a whole row without passing the target.
 * The rest of the distance is drawn from the new cache. */
static inline int scroll_cache_row(int current,int next,int pitch,int direction)
{
    int bias=direction<0 ? pitch-1 : 0;
    int start=scroll_div(current+bias,pitch);
    int end=scroll_div(next+bias,pitch);
    return scroll_clamp(end,start-1,start+1);
}

static inline struct scroll_glide scroll_start(int pos,int last,int pitch,int carry,int tail)
{
    /* The last movement can arrive on the flick release itself. Include
     * it in the curve from the current viewport, without jumping on lift. */
    int travel=carry*scroll_abs(carry)/64; /* 3200 px/s^2 */
    if (tail*carry>0) travel+=tail;
    int limit=SCROLL_MAX_CARRY*SCROLL_MAX_CARRY/64;
    int end=scroll_clamp(pos+scroll_clamp(travel,-limit,limit),0,last*pitch);
    /* Round the distance only for timing. The viewport and scrollbar
     * keep the exact endpoint, even when it falls between rows. */
    int timed=(int)scroll_div(end+pitch/2,pitch)*pitch-pos;
    int duration=end==pos ? 0 : 90;
    if (duration && timed*carry>0)
        duration=scroll_clamp(scroll_div(200u*scroll_abs(timed),scroll_abs(carry)),70,900);
    return (struct scroll_glide){pos,end,duration};
}

static inline int scroll_position(const struct scroll_glide *g,unsigned elapsed)
{
    if (elapsed>=(unsigned)g->duration) return g->end;
    int left=g->duration-(int)elapsed,scale=g->duration*g->duration;
    /* At most 1600 px of throw over at most 900 ms. */
    int remaining=scroll_div(scroll_abs(g->end-g->start)*left*left+scale/2,scale);
    return g->end+(g->end<g->start ? remaining : -remaining);
}

/* A partial row at each edge adds one target. Rebase by one only for
 * a tap on the extra row at the bottom. */
static inline int scroll_tap(int *y,int bottom,int pitch,int offset)
{
    *y+=offset;
    if (*y<bottom) return 0;
    *y-=pitch;
    return 1;
}

static inline int scroll_follow(int top,int focus,int last,int slots)
{
    return scroll_clamp(scroll_clamp(top,focus-slots+1,focus),0,last);
}

/* "last" is the last possible top row. The whole list also includes
 * the rows still visible at that position. Round to the nearest pixel. */
static inline int scroll_thumb(int track,int last,int minimum,int slots)
{
    int total=last+slots;
    int length=scroll_div(track*slots+total/2,total);
    return scroll_clamp(length,minimum,track);
}

/* Convert the current LCD crop directly to track travel. The middle of
 * the three bitmap slots starts at 'origin'. A cache transfer changes
 * both origin and crop but leaves the absolute row position unchanged. */
static inline int scroll_thumb_top(int origin,int y,int height,int slots,int last,int travel)
{
    int range=last*height;
    int pos=scroll_clamp(origin*height+(y-height)*slots,0,range);
    return scroll_div(pos*travel+range/2,range);
}

/* Keep a keyboard cursor for Nikon even when no touch selection is shown.
 * If the old item left the view, remember its screen position. */
static inline int scroll_focus(int old_top,int focus,int top,int slots)
{
    if (focus>=top && focus<top+slots) return focus;
    return top+scroll_clamp(focus-old_top,0,slots-1);
}

/* Intersect a bitmap slot with the list. At either end, draw a full
 * window of real widgets but copy only the non-overlapping strip. */
struct scroll_strip { int top,skip,rows; };

static inline struct scroll_strip scroll_strip(int origin,int last,int direction,int slots)
{
    int start=origin+direction*slots;
    int top=scroll_clamp(start,0,last);
    int shift=scroll_clamp(start-top,-slots,slots);
    return (struct scroll_strip){top,shift>0 ? shift : 0,slots-scroll_abs(shift)};
}

#endif
