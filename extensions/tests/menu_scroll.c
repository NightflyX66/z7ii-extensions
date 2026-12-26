/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <limits.h>
#include "../plugins/menu_scroll/motion.h"
#include "../sdk/menu/menu_scroll_trace.h"

static void trace_disabled(void)
{
    /* A normal build must also skip trace-only clock and display reads. */
    int reads=0;
    SCROLL_TRACE("MOVE",++reads);
    assert(reads==0);
}

static void spare_rows(void)
{
    /* The post-commit notification precedes the return to idle. The
     * same event on a tap, or on another page, must drop the copy. */
    assert(scroll_keep_rows(0x2cc,1,1));
    assert(!scroll_keep_rows(0x2cc,0,1));
    assert(!scroll_keep_rows(0x2cc,1,0));
    for (unsigned event=0x250;event<=0x27d;++event)
        assert(!scroll_keep_rows(event,1,1));
    assert(scroll_spare_y(592,-1,416)<0);
    assert(scroll_spare_y(592,1185,416)<0);
    assert(scroll_spare_y(592,0,589)<0);
    assert(scroll_spare_y(683,0,416)<0);
    assert(scroll_spare_y(592,0,0)<0);
    for (int rows=64;rows<=480;++rows) {
        int height=(rows*682+240)/480;
        for (int y=0;y<=2*height;++y) {
            int start=scroll_spare_y(height,y,rows);
            assert(start>=0 && start+rows<=3*height);
            assert(start+rows+4<=y || start>=y+height+4);
        }
    }
}

static void gestures(void)
{
    struct scroll_drag drag={UINT_MAX-7,300,0};
    scroll_sample(&drag,295,UINT_MAX-4);
    assert(!drag.carry);
    scroll_sample(&drag,280,12);
    assert(scroll_release(&drag,12)==100);
    scroll_sample(&drag,250,32);
    assert(scroll_release(&drag,40)==125);
    assert(scroll_release(&drag,88)==62);
    assert(!scroll_release(&drag,120));
    scroll_sample(&drag,260,52);
    assert(scroll_release(&drag,52)==-50);
    scroll_sample(&drag,480,62);
    assert(scroll_release(&drag,62)==-185);
    scroll_sample(&drag,100,200);
    assert(!drag.carry);
    assert(scroll_flick(&drag,208,100,216,7)==200);
    assert(scroll_flick(&drag,208,100,-216,3)==-200);
    assert(!scroll_flick(&drag,208,100,216,3));
    assert(!scroll_flick(&drag,290,100,216,7));
    scroll_sample(&drag,99,220);
    assert(!scroll_release(&drag,220));

    /* A confirmed vertical flick may have no intervening timed sample. */
    assert(scroll_quick_flick(0,130,45,7,416)==288);
    assert(scroll_quick_flick(4,-130,45,3,416)==-288);
    assert(scroll_quick_flick(1,80,0,7,416)==200);
    assert(scroll_quick_flick(1,-80,3,3,416)==-200);
    assert(scroll_quick_flick(0,240,12,7,416)==SCROLL_MAX_CARRY);
    assert(scroll_quick_flick(0,24,1,7,416)==60);
    assert(!scroll_quick_flick(0,23,1,7,416));
    assert(!scroll_quick_flick(80,80,22,7,416));
    assert(!scroll_quick_flick(-200,80,22,7,416));
    assert(!scroll_quick_flick(0,80,22,3,416));
    assert(!scroll_quick_flick(0,-80,22,7,416));
    assert(!scroll_quick_flick(0,80,22,0,416));
    assert(!scroll_quick_flick(0,80,161,7,416));
    assert(!scroll_quick_flick(0,80,UINT_MAX,7,416));
    assert(scroll_quick_flick(0,360,200,7,416)==180);
    assert(scroll_quick_flick(0,360,561,7,416)==138);
    assert(scroll_quick_flick(0,200,200,7,312)==100);
    assert(scroll_quick_flick(0,200,200,7,416)==100);
    assert(!scroll_quick_flick(0,135,480,7,416));
}

static void layouts(void)
{
    struct scroll_rect rows[SCROLL_MAX_SLOTS];
    for (int i=0;i<SCROLL_MAX_SLOTS;++i)
        rows[i]=(struct scroll_rect){18,10+i*52,702,58+i*52};
    assert(!scroll_pitch(0,8) && !scroll_pitch(rows,1));
    for (int n=2;n<=SCROLL_MAX_SLOTS;++n) assert(scroll_pitch(rows,n)==52);
    assert(!scroll_pitch(rows,SCROLL_MAX_SLOTS+1));
    rows[1].x=72;
    assert(!scroll_pitch(rows,6));
    rows[1].x=18;
    rows[3].y+=52;
    rows[3].bottom+=52;
    assert(!scroll_pitch(rows,4));
    rows[0].right=rows[0].x;
    assert(!scroll_pitch(rows,2));
}

static void windows(int slots)
{
    /* A throw in either direction keeps the same cursor slot if the
     * touched item left the view. Short drags keep the item itself. */
    assert(scroll_focus(0,3,19,8)==22);
    assert(scroll_focus(19,22,0,8)==3);
    assert(scroll_focus(0,3,2,8)==3);
    assert(scroll_focus(4,7,1,8)==7);
    for (int last=1;last<=SCROLL_MAX_ITEMS-slots;++last) {
        for (int top=0;top<=last;++top) {
            for (int slot=0;slot<slots;++slot) {
                int saved=scroll_focus(0,slot,top,slots);
                assert(saved>=top && saved<top+slots);
                assert(saved==(slot>=top ? slot : top+slot));
            }
            for (int focus=0;focus<last+slots;++focus) {
                int next=scroll_follow(top,focus,last,slots);
                assert(next>=0 && next<=last);
                assert(next<=focus && focus<next+slots);
                if (focus>=top && focus<top+slots) assert(next==top);
                if (focus==top-1) assert(next==top-1);
                if (focus==top+slots) assert(next==top+1);
            }
        }
        /* After a buffer switch the center can sit outside the list. */
        for (int top=-slots;top<=last+slots;++top) {
            int cursor=scroll_clamp(top-slots,0,last);
            for (int dir=-1;dir<=1;++dir) {
                struct scroll_strip strip=scroll_strip(top,last,dir,slots);
                assert(strip.top>=0 && strip.top<=last);
                assert(strip.skip>=0 && strip.skip+strip.rows<=slots);
                for (int row=0;row<strip.rows;++row) {
                    assert(strip.top+strip.skip+row==cursor);
                    ++cursor;
                }
            }
            assert(cursor==scroll_clamp(top+2*slots,0,last+slots));
        }
    }
}

static void long_swipes(void)
{
    struct scroll_sweep sweep={.y=464};
    scroll_moved(&sweep,340,35);
    scroll_moved(&sweep,68,131); /* Display work delayed the second sample. */
    assert(scroll_swipe(&sweep,0,10,396,416,140,140,0)==212);
    assert(scroll_swipe(&sweep,260,10,396,416,140,140,0)==260);
    assert(scroll_swipe(&sweep,-25,10,396,416,140,140,0)==-25);
    assert(!scroll_swipe(&sweep,0,400,396,416,140,140,0));
    assert(scroll_swipe(&sweep,0,0,396,416,580,140,0)==200);
    struct scroll_sweep single={.y=464};
    scroll_moved(&single,264,131);
    assert(scroll_swipe(&single,0,0,200,312,140,140,0)==107);
    assert(!scroll_swipe(&single,0,0,65,104,250,140,0));
    assert(!scroll_swipe(&single,0,0,200,416,500,140,0));
    assert(scroll_swipe(&single,0,0,200,416,500,140,1)==76);
    scroll_moved(&sweep,65,165); /* Unsustained motion after a stop. */
    assert(sweep.moved==131);
    assert(!scroll_swipe(&sweep,0,0,399,416,220,220,0));
    scroll_moved(&sweep,80,180);
    assert(!scroll_swipe(&sweep,0,0,384,416,186,186,0));
    scroll_moved(&sweep,35,195);
    assert(!scroll_swipe(&sweep,0,0,429,416,196,196,0));
    sweep=(struct scroll_sweep){.moved=UINT_MAX-90,.y=65};
    scroll_moved(&sweep,445,UINT_MAX-3);
    assert(scroll_swipe(&sweep,0,0,-380,416,95,4,0)==-300);
    assert(scroll_swipe(&sweep,0,0,-380,416,4,4,0)==-SCROLL_MAX_CARRY);
}

static void paused_starts(void)
{
    /* The same two moves should coast whether or not the finger rested
     * on the screen first. Neither a hold at the end nor a slow walk
     * through the same rows should pick up momentum. */
    for (int sign=-1;sign<=1;sign+=2) {
        for (unsigned pause=0;pause<=1200;pause+=100) {
            int start=sign>0 ? 464 : 68;
            struct scroll_sweep s={.y=start};
            unsigned t=UINT_MAX-112+pause;
            scroll_moved(&s,start-sign*85,t);
            scroll_moved(&s,start-sign*250,t+93);
            assert(scroll_swipe(&s,0,3,sign*250,416,155+pause,t+107,0)==sign*154);
            assert(!scroll_swipe(&s,0,3,sign*250,416,250+pause,t+202,0));
            assert(!scroll_swipe(&s,0,270,sign*250,416,155+pause,t+107,0));
            assert(!scroll_moved(&s,start-sign*252,t+199));
            assert(!scroll_swipe(&s,0,0,sign*252,416,250+pause,t+202,1));
            scroll_moved(&s,start-sign*182,t+210);
            assert(!scroll_swipe(&s,0,0,sign*182,416,268+pause,t+220,1));
        }
    }
    struct scroll_sweep s={.y=460};
    for (int i=1;i<=12;++i) scroll_moved(&s,460-16*i,30*i);
    assert(!scroll_swipe(&s,0,0,192,416,365,365,0));
    scroll_moved(&s,100,450);
    assert(scroll_swipe(&s,0,0,360,416,460,460,0)>90);

    /* Late first redraw. The last sample was delivered before the UI
     * became available again, so only the actual pause counts. */
    s=(struct scroll_sweep){.y=464};
    scroll_moved(&s,380,540);
    scroll_moved(&s,185,642);
    s.moved=733;
    assert(scroll_swipe(&s,0,0,279,416,743,743,0)>145);
    assert(!scroll_swipe(&s,0,0,279,416,840,840,0));
    /* A single extra millisecond of idle time cannot cut the glide. */
    for (int flick=0;flick<=1;++flick) {
        int prev=scroll_swipe(&s,0,0,279,416,733,733,flick);
        for (unsigned age=1;age<=100;++age) {
            int speed=scroll_swipe(&s,0,0,279,416,733+age,733+age,flick);
            assert(speed<=prev);
            assert(prev*prev/64-speed*speed/64<24);
            prev=speed;
        }
        assert(!prev);
    }

    assert(scroll_start(204,34,52,160,139).end==743);
    assert(scroll_start(800,34,52,-160,-139).end==261);
    assert(scroll_start(204,34,52,160,-139).end==604);
    assert(scroll_start(204,34,52,0,139).end==204);
    assert(scroll_start(204,40,52,320,139).end==1804);
}

static void queued_flicks(void)
{
    /* Setup trace. In both cases two moves were waiting as the GUI
     * finished drawing. Preserve the ordinary estimate on a plain lift. */
    for (int sign=-1;sign<=1;sign+=2) {
        struct scroll_sweep s={.y=250,.first_draw=89};
        scroll_moved(&s,250-sign*52,66);
        scroll_moved(&s,250-sign*109,156);
        scroll_moved(&s,250-sign*168,156);
        assert(scroll_swipe(&s,sign*67,65,sign*168,416,182,182,1)==sign*116);
        assert(scroll_swipe(&s,sign*67,65,sign*168,416,182,182,0)==sign*97);
        assert(!scroll_swipe(&s,0,65,sign*168,416,244,244,1));
        assert(!scroll_swipe(&s,0,175,sign*168,416,182,182,1));
        scroll_moved(&s,250-sign*130,164);
        assert(!scroll_swipe(&s,0,20,sign*130,416,182,182,1));

        s=(struct scroll_sweep){.y=250,.first_draw=128};
        scroll_moved(&s,250-sign*46,67);
        scroll_moved(&s,250-sign*98,195);
        scroll_moved(&s,250-sign*161,195);
        assert(scroll_swipe(&s,sign*80,63,sign*161,416,200,200,1)==sign*102);
        s.first_draw=0;
        assert(scroll_swipe(&s,sign*80,63,sign*161,416,200,200,1)==sign*80);

        s=(struct scroll_sweep){.y=250,.first_draw=120};
        scroll_moved(&s,250-sign*57,33);
        s.moved=153;
        assert(scroll_swipe(&s,0,0,sign*57,416,153,153,1)==sign*30);
        assert(!scroll_swipe(&s,0,0,sign*57,416,153,153,0));
        assert(!scroll_swipe(&s,0,0,sign*57,416,253,253,1));
    }
}

static void restored_flicks(void)
{
    /* Queue three samples around a restore, then let the fourth arrive
     * a few milliseconds later. Compare with a single redraw batch. */
    for (int sign=-1;sign<=1;sign+=2) {
        unsigned t=UINT_MAX-62;
        struct scroll_sweep old={.y=240,.first_draw=120};
        struct scroll_sweep fast={.y=240,.first_draw=80,.reused=1};
        int moves[]={32,75,139,196};
        unsigned dt[]={0,80,80,97};
        for (int k=0;k<4;++k) {
            int y=240-sign*moves[k];
            scroll_moved(&old,y,t+(k ? 120 : 0));
            scroll_moved(&fast,y,t+dt[k]);
            if (k<2) continue;
            int speed=scroll_swipe(&old,sign*(moves[k]*100/186),2,sign*moves[k],416,186,t+120,1);
            assert(speed*sign>0);
            assert(scroll_swipe(&fast,sign*220,2,sign*moves[k],416,186,t+120,1)==speed);
            assert(scroll_swipe(&fast,sign*220,2,sign*moves[k],416,186,t+120,0)==sign*220);
            assert(!scroll_swipe(&fast,0,2,sign*moves[k],416,300,fast.moved+88,1));
            int previous=INT_MAX;
            for (unsigned i=0;i<=88;++i) {
                int v=sign*scroll_swipe(&fast,0,2,sign*moves[k],416,66+dt[k]+i,fast.moved+i,1);
                assert(v>=0 && v<=previous);
                previous=v;
            }
            assert(!previous);
        }
        scroll_moved(&fast,240-sign*165,t+105);
        assert(!scroll_swipe(&fast,0,0,sign*165,416,186,t+120,1));
        fast=(struct scroll_sweep){.y=240+sign*220,.first_draw=72,.reused=1};
        scroll_moved(&fast,240+sign*121,t);
        scroll_moved(&fast,240-sign*39,t+72);
        scroll_moved(&fast,240-sign*220,t+74);
        assert(scroll_swipe(&fast,sign*150,2,sign*440,416,74,t+74,1)==sign*SCROLL_MAX_CARRY);
    }
}

static void end_stops(int slots)
{
    for (int last=1;last<=SCROLL_MAX_ITEMS-slots;++last) {
        for (int speed=0;speed<=SCROLL_MAX_CARRY;++speed) {
            struct scroll_glide first=scroll_start(0,last,52,-speed,0);
            struct scroll_glide final=scroll_start(last*52,last,52,speed,0);
            for (unsigned t=0;t<1200;t+=17) {
                assert(scroll_position(&first,t)==0);
                assert(scroll_position(&final,t)==last*52);
            }
        }
    }
}

static void scrollbar(int slots)
{
    assert(scroll_thumb(416,1,12,8)==370);  /* 8 of 9 */
    assert(scroll_thumb(416,2,12,8)==333);  /* 8 of 10 */
    assert(scroll_thumb(416,4,12,8)==277);  /* 8 of 12 */
    assert(scroll_thumb(416,8,12,8)==208);  /* 8 of 16 */
    assert(scroll_thumb(416,39,12,8)==71);  /* 8 of 47 */
    assert(scroll_thumb(416,120,32,8)==32); /* native minimum */
    for (int track=128;track<=480;++track) {
        int prev=track;
        for (int last=1;last<=SCROLL_MAX_ITEMS-slots;++last) {
            int length=scroll_thumb(track,last,0,slots);
            int total=last+slots;
            assert(length>0 && length<=prev && length<track);
            assert(2*scroll_abs(length*total-slots*track)<=total);
            prev=length;
        }
    }
}

static void moving_thumb(int slots)
{
    int height=74*slots;
    for (int last=1;last<=SCROLL_MAX_ITEMS-slots;++last) {
        int travel=height-scroll_thumb(height,last,12,slots);
        assert(scroll_thumb_top(0,height,height,slots,last,travel)==0);
        assert(scroll_thumb_top(last,height,height,slots,last,travel)==travel);
        for (int origin=0;origin<=last;++origin) {
            int current=scroll_thumb_top(origin,height,height,slots,last,travel);
            /* A recenter during a glide must leave the thumb still. */
            assert(scroll_thumb_top(origin-slots,2*height,height,slots,last,travel)==current);
            assert(scroll_thumb_top(origin+slots,0,height,slots,last,travel)==current);
            int prev=-1;
            for (int y=0;y<=2*height;y+=7) {
                int pixel=scroll_thumb_top(origin,y,height,slots,last,travel);
                assert(pixel>=prev && pixel<=travel);
                prev=pixel;
            }
        }
    }
}

static void responsiveness(void)
{
    /* A hold needs no settle. Resume through a partial row without
     * requiring the lower neighbor after it has left the viewport. */
    assert(scroll_first_frame(30,-46,42,46,52)==-16);
    assert(scroll_first_frame(26,-42,24,46,52)==-16);
    assert(scroll_first_frame(20,-20,38,46,52)==0);
    assert(scroll_first_frame(24,-12,38,46,52)==12);
    struct scroll_glide held=scroll_start(112,39,52,0,0);
    struct scroll_glide small=scroll_start(80,39,52,100,0);
    struct scroll_glide large=scroll_start(260,39,52,320,0);
    assert(held.end==112 && held.duration==0);
    assert(small.end==236 && small.duration==360);
    assert(large.end==1860 && large.duration==900);
    assert(scroll_position(&large,16)>large.start);
    for (unsigned refresh=16;refresh<=68;++refresh) {
        unsigned elapsed=0;
        while (scroll_position(&large,elapsed)!=large.end) {
            assert(scroll_tick(refresh)==(refresh>48 ? 48 : refresh));
            elapsed+=scroll_tick(refresh);
            assert(elapsed<=900+refresh);
        }
    }
    assert(scroll_tick(UINT_MAX)==48);
}

static void free_stops(int slots)
{
    for (int pitch=32;pitch<=60;++pitch) {
        int span=pitch*slots;
        for (int offset=0;offset<pitch;++offset) {
            int pos=span+offset;
            for (int dy=-450;dy<=450;++dy) {
                int first=scroll_first_frame(offset,dy,slots,18,pitch);
                assert(scroll_abs(first-offset)<=pitch);
                assert(scroll_abs(first-offset)<=scroll_abs(dy));
                assert((first-offset)*dy>=0);
                assert(scroll_first_frame(offset,dy,0,18,pitch)>=0);
                assert(scroll_first_frame(0,dy,18,18,pitch)<=0);
            }
            struct scroll_glide held=scroll_start(pos,18,pitch,0,0);
            assert(scroll_position(&held,0)==pos && scroll_position(&held,1000)==pos);
            for (int step=offset+1;step<=span;step+=7) {
                int forward=scroll_cache_row(pos,pos+step,pitch,1)*pitch;
                int backward=scroll_cache_row(pos,pos-step,pitch,-1)*pitch;
                if (pos+step>=span+pitch)
                    assert(forward>pos && forward<=pos+step && forward-pos<=pitch);
                assert(backward<=pos && backward>=pos-step && pos-backward<=pitch);
            }
            for (int y=60;y<60+span;++y) {
                int mapped=y;
                int shift=scroll_tap(&mapped,60+span,pitch,offset);
                assert(mapped>=60 && mapped<60+span);
                assert(shift==(y+offset>=60+span));
                assert(mapped+shift*pitch==y+offset);
            }
        }
    }
}

static void trajectories(void)
{
    const int pitch=52,last=39;
    assert(scroll_start(104,last,pitch,300,0).end>3*8*pitch);
    assert(scroll_start(1820,last,pitch,-300,0).end==414);
    assert(scroll_start(180,last,pitch,-320,0).end==0);
    assert(scroll_start(800,last,pitch,320,0).end==last*pitch);
    for (int height=32;height<=60;height+=2) {
        for (int pos=0;pos<=last*height;pos+=17) {
            int prev=0;
            for (int v=-SCROLL_MAX_CARRY;v<=SCROLL_MAX_CARRY;++v) {
                struct scroll_glide g=scroll_start(pos,last,height,v,0);
                assert(g.end>=prev && g.end<=last*height);
                assert(g.end==scroll_clamp(pos+v*scroll_abs(v)/64,0,last*height));
                assert(g.end==pos ? !g.duration : g.duration>=70 && g.duration<=900);
                prev=g.end;
                assert(scroll_position(&g,0)==pos);
                int previous=pos;
                for (int ms=17;ms<g.duration;ms+=17) {
                    int next=scroll_position(&g,ms);
                    if (pos<=g.end) assert(previous<=next && next<=g.end);
                    else assert(previous>=next && next>=g.end);
                    previous=next;
                }
                assert(scroll_position(&g,g.duration)==g.end);
                assert(scroll_position(&g,UINT_MAX)==g.end);
            }
        }
    }
}

int main(void)
{
    trace_disabled();
    spare_rows();
    gestures();
    long_swipes();
    paused_starts();
    queued_flicks();
    restored_flicks();
    layouts();
    for (int slots=2;slots<=SCROLL_MAX_SLOTS;++slots) {
        windows(slots);
        end_stops(slots);
        scrollbar(slots);
        moving_thumb(slots);
        free_stops(slots);
    }
    responsiveness();
    trajectories();
    return 0;
}
