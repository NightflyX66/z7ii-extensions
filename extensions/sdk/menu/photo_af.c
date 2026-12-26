/* SPDX-License-Identifier: MIT */
#include "photo_af.h"
#include "setup_switch.h"

typedef z72_u32 u32;
#define CALL Z72_SWITCH_CALL
#define WORD Z72_SWITCH_WORD
#define PAGE ((volatile u32 *)0xb2bb8eecu)
#define HEADER ((const u32 *)0xb185600cu)
#define CALLBACKS ((const u32 *)0x10967c84u)
enum { EVENTS=16, FIRST_ID=0x3500, I_AREA_ICONS=0xb182a174u };
static const struct z72_photo_af_area *extra[Z72_AF_MAX+1];
static const unsigned char order[Z72_AF_CHOICES]={
    Z72_AF_PINPOINT,Z72_AF_SINGLE,Z72_AF_DYNAMIC,Z72_AF_DYNAMIC_M,Z72_AF_SMALL,Z72_AF_LARGE,
    Z72_AF_C1,Z72_AF_C2,Z72_AF_TRACK,Z72_AF_AUTO
};
static u32 count,targets[Z72_AF_CHOICES];
static struct {
    u32 header[6],rows[Z72_AF_CHOICES][7],maps[Z72_AF_CHOICES],callbacks[5],events[Z72_AF_CHOICES][EVENTS][4];
} page;

static const z72_u32 stock_confirm[Z72_AF_NATIVE]={
    0x106a7b0d,0x106a7b17,0x106a7b21,0x106a7b2b,0x106a7b35,
    0x106a7b4f,0x106a7b69,0x106a7b83,0x106a7b9d,0x106a7bb7
};

int z72_photo_af_movie(void)
{
    /* The shooting mode and the native property bank can switch on different frames. */
    return WORD(0xb25519b8u) || CALL(0x1063c7d5u,u32,u32)(0x168c);
}

int z72_photo_af_live_ready(void)
{
    return WORD(0xb202f728u)==0xb1821b1cu && CALL(0x1052336bu,u32,void)();
}

const struct z72_photo_af_area *z72_photo_af_extension(u32 id)
{
    return id<=Z72_AF_MAX ? extra[id] : 0;
}

u32 z72_photo_af_count(void) { return count; }
u32 z72_photo_af_target(u32 row) { return row<count ? targets[row] : 0; }

u32 z72_photo_af_source_row(u32 row)
{
    u32 id=z72_photo_af_target(row);
    return !id ? 0 : extra[id] ? extra[id]->base_row : id-1;
}

/* Earlier button assignments encoded a subject in the area ID. Keep the
 * area and let the shared photo menu decide the subject, without rewriting CFGs. */
u32 z72_photo_af_legacy_target(u32 id)
{
    switch (id) {
    case 6: case 7: case 14: case 18: case 19: case 20: return Z72_AF_LARGE;
    case 9: case 10: case 15: case 16: case 17: case 21: return Z72_AF_AUTO;
    default: return id<=Z72_AF_MAX ? id : 0;
    }
}

u32 z72_photo_af_native_area(u32 id)
{
    if (id==Z72_AF_DYNAMIC_M) return 2;
    if (id==Z72_AF_AUTO || id==Z72_AF_TRACK) return 6;
    if (id==Z72_AF_C1 || id==Z72_AF_C2) return 4;
    return id-1;
}

u32 z72_photo_af_icon(u32 id)
{
    if (id==Z72_AF_DYNAMIC && extra[Z72_AF_DYNAMIC_M]) return extra[Z72_AF_DYNAMIC_M]->base_icon;
    if (id && id<=Z72_AF_NATIVE) return WORD(0x11824624u+(id-1)*28+20);
    return id<=Z72_AF_MAX && extra[id] ? extra[id]->icon : 0xd7u;
}
u32 z72_photo_af_outline(u32 foreground)
{
    for (u32 id=Z72_AF_C1;foreground && id<=Z72_AF_MAX;++id) {
        const struct z72_photo_af_area *area=extra[id];
        if (area && area->icon==foreground) return area->outline ? area->outline : foreground;
    }
    if (foreground && extra[Z72_AF_DYNAMIC_M] && foreground==extra[Z72_AF_DYNAMIC_M]->base_icon)
        return extra[Z72_AF_DYNAMIC_M]->base_outline;
    /* Plain native area masks are followed by their outlines. */
    return foreground ? foreground+1 : 0;
}
u32 z72_photo_af_name(u32 id)
{
    if (id==Z72_AF_DYNAMIC && extra[Z72_AF_DYNAMIC_M]) return extra[Z72_AF_DYNAMIC_M]->base_label;
    if (id && id<=Z72_AF_NATIVE) return WORD(0x11824624u+(id-1)*28);
    return id<=Z72_AF_MAX && extra[id] ? extra[id]->label : 0;
}

static int leave_others(u32 keep,int persist)
{
    for (u32 id=Z72_AF_C1;id<=Z72_AF_MAX;++id) {
        if (!extra[id] || (keep && extra[id]->leave==extra[keep]->leave)) continue;
        if (!extra[id]->leave(persist)) return 0;
    }
    return 1;
}

static int available(u32 id,const u32 *page)
{
    if (id==Z72_AF_DYNAMIC_M)
        return extra[id] && extra[id]->available() && available(Z72_AF_DYNAMIC,page);
    if (id==Z72_AF_PINPOINT || id==Z72_AF_DYNAMIC) {
        u32 focus=CALL(0x1063c7d5u,u32,u32)(0x56b);
        if (focus!=(id==Z72_AF_PINPOINT ? 1u : 2u)) return 0;
        return !CALL(0x10580591u,u32,u32,const u32 *)(id==Z72_AF_PINPOINT ? 0x45 : 0x46,page);
    }
    return !extra[id] || extra[id]->available();
}

int z72_photo_af_picker_available(void)
{
    if (!count || z72_photo_af_movie()) return 0;
    u32 focus=CALL(0x1063c7d5u,u32,u32)(0x56b);
    return focus==1 || focus==2;
}

u32 z72_photo_af_available_targets(u32 *ids)
{
    if (!z72_photo_af_picker_available()) return 0;
    u32 n=0;
    for (u32 r=0;r<count;++r)
        if (available(targets[r],0)) ids[n++]=targets[r];
    return n;
}

u32 z72_photo_af_selected_target(void)
{
    if (extra[Z72_AF_SMALL] && extra[Z72_AF_SMALL]->selected()) return Z72_AF_SMALL;
    for (u32 id=Z72_AF_C1;id<=Z72_AF_MAX;++id)
        if (extra[id] && extra[id]->selected()) return id;
    return 0;
}

u32 z72_photo_af_current(void)
{
    u32 id=z72_photo_af_selected_target();
    if (id) return id;
    u32 area=CALL(0x1063c7d5u,u32,u32)(0x56c);
    return area<=4 ? area+1 : area==6 ? Z72_AF_AUTO : Z72_AF_SINGLE;
}

u32 z72_photo_af_index(const u32 *ids,u32 n)
{
    u32 current=z72_photo_af_current(),fallback=0;
    for (u32 i=0;i<n;++i) {
        if (ids[i]==current) return i;
        if (ids[i]==Z72_AF_SINGLE) fallback=i;
    }
    return fallback;
}

/* The root i tile can read any of three rows for each of Wide L and Auto
 * while Nikon switches subject banks. Keep the whole family consistent.
 * The menu picker and f2 use different icons from the live HUD and i tile. */
u32 z72_photo_af_sync_icon(void)
{
    enum { DYNAMIC_ROW=2, WIDE_ROW=4, AUTO_ROW=7, ROWS=6 };
    static u32 saved[ROWS],saved_dynamic,bound;
    if (!count) return 0;
    int photo=!z72_photo_af_movie();
    if (!bound && !photo) return 0;
    volatile u32 *icons=(volatile u32 *)(I_AREA_ICONS+20*WIDE_ROW+8);
    volatile u32 *dynamic=(volatile u32 *)(I_AREA_ICONS+20*DYNAMIC_ROW+8);
    if (!bound) {
        saved_dynamic=*dynamic;
        for (u32 i=0;i<ROWS;++i) saved[i]=icons[5*i];
    }
    u32 id=photo ? z72_photo_af_current() : 0;
    /* S with a detector uses the L bank but keeps the S icon. */
    u32 wide=id==Z72_AF_SMALL ? WORD(I_AREA_ICONS+20*(Z72_AF_SMALL-1)+8) :
        id==Z72_AF_C1 || id==Z72_AF_C2 ? extra[id]->icon : saved[0];
    u32 automatic=id==Z72_AF_TRACK ? extra[id]->icon : saved[AUTO_ROW-WIDE_ROW];
    for (u32 i=0;i<ROWS;++i) {
        u32 value=!photo ? saved[i] : i<AUTO_ROW-WIDE_ROW ? wide : automatic;
        if (icons[5*i]!=value) icons[5*i]=value;
    }
    u32 style=photo && extra[Z72_AF_DYNAMIC_M] ?
        z72_photo_af_icon(id==Z72_AF_DYNAMIC_M ? id : Z72_AF_DYNAMIC) : saved_dynamic;
    if (*dynamic!=style) *dynamic=style;
    bound=photo;
    if (id==Z72_AF_LARGE || id==Z72_AF_C1 || id==Z72_AF_C2) return wide;
    if (id==Z72_AF_AUTO || id==Z72_AF_TRACK) return automatic;
    if (id==Z72_AF_DYNAMIC_M || id==Z72_AF_DYNAMIC) return style;
    return id ? WORD(I_AREA_ICONS+20*(id-1)+8) : 0;
}

static int select_area(u32 id,int persist)
{
    if (z72_photo_af_movie() || !id || id>Z72_AF_MAX || id!=z72_photo_af_legacy_target(id) ||
        (id>Z72_AF_NATIVE && !extra[id]) || !available(id,0)) return 0;
    int custom=extra[id] && (id!=Z72_AF_SMALL || af_detection_subject());
    if (!leave_others(custom ? id : 0,persist)) return 0;
    int ok;
    if (custom) ok=extra[id]->select(persist);
    else {
        u32 area=z72_photo_af_native_area(id);
        CALL(0x1063c7e1u,void,u32,u32)(0x56c,area);
        ok=CALL(0x1063c7d5u,u32,u32)(0x56c)==area;
    }
    z72_af_detection_update();
    z72_photo_af_sync_icon();
    return ok;
}

/* The GUI also handles explicit menu and dial choices while f2 is held.
 * A later deliberate selection supersedes the pending restore. */
static u32 revision;
u32 z72_photo_af_revision(void) { return revision; }

int z72_photo_af_select(u32 id)
{
    if (!select_area(id,1)) return 0;
    ++revision;
    return 1;
}

int z72_photo_af_temporary(u32 id) { return select_area(id,0); }

/* Bind confirmation to the displayed row, including a direct touch. */
#define PICK(n) static u32 pick##n(u32 a,u32 b,u32 c,u32 d) \
    { (void)a; (void)b; (void)c; (void)d; return !z72_photo_af_select(z72_photo_af_target(n)); }
PICK(0) PICK(1) PICK(2) PICK(3) PICK(4) PICK(5) PICK(6) PICK(7) PICK(8) PICK(9)
#undef PICK

static void page_init(const u32 *p)
{
    /* The native initializer checks removed subject-specific row IDs. */
    u32 selected=z72_photo_af_current();
    for (u32 r=0;r<count;++r) {
        u32 id=page.rows[r][6];
        CALL(0x1063ad1bu,void,const u32 *,u32,u32)(p,id,!available(targets[r],p));
        if (targets[r]!=selected) continue;
        if (CALL(0x1063bf77u,u32,void)()!=1) CALL(0x10638983u,void,const u32 *,u32)(p,id);
        CALL(0x1063ac0du,void,const u32 *,u32,u32)(p,id,1);
    }
}

static int ready(void)
{
    if (PAGE[0]!=0x00a80002u || PAGE[1]!=0xb2bb7238u ||
        PAGE[4]!=(z72_u32)CALLBACKS || PAGE[9] ||
        PAGE[10]!=(z72_u32)HEADER ||
        CALLBACKS[0]!=0x106a7a39u ||
        HEADER[0]!=0x1000u || HEADER[1]!=0x1187c570u ||
        HEADER[2]!=0x1181c988u || HEADER[3]!=0x11824624u ||
        HEADER[4]!=0x11873198u || HEADER[5]!=0x8000au) return 0;
    const z72_u32 *maps=(const z72_u32 *)HEADER[4];
    for (z72_u32 row=0;row<Z72_AF_NATIVE;++row) {
        if (maps[row]!=0x1185f5d4u+row*0x100u) return 0;
        const z72_u32 (*events)[4]=(const z72_u32 (*)[4])maps[row];
        if (events[6][0]!=0x257 || events[11][0]!=0x27d ||
            events[6][1]!=stock_confirm[row] || events[11][1]!=stock_confirm[row] ||
            events[6][2] || events[11][2] || events[6][3]!=0x431 || events[11][3]!=0x431 ||
            events[EVENTS-1][0]!=0x31a) return 0;
    }
    return 1;
}

int z72_photo_af_prepare(void)
{
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_photo_af_area *area=z72_feature_registry[i]->photo_af;
        for (;area && area->target;++area) {
            u32 id=area->target;
            if ((id<=Z72_AF_NATIVE && id!=Z72_AF_SMALL) || id>Z72_AF_MAX || extra[id] || area->base_row>=Z72_AF_NATIVE) return 0;
            extra[id]=area;
        }
    }
    for (u32 r=0;r<Z72_AF_CHOICES;++r)
        if (order[r]<=Z72_AF_NATIVE || extra[order[r]]) targets[count++]=order[r];
    if (!ready() || !z72_photo_af_hud_ready() ||
        WORD(0x116cb574u)!=I_AREA_ICONS || WORD(0x116cb578u)!=Z72_AF_NATIVE) return 0;
    static const z72_menu_callback actions[]={pick0,pick1,pick2,pick3,pick4,pick5,pick6,pick7,pick8,pick9};
    _Static_assert(sizeof(actions)/sizeof(*actions)==Z72_AF_CHOICES,"One action per photo AF row");
    void *(*copy)(void *,const void *,u32)=(void *)0x10360facu;
    copy(page.header,HEADER,sizeof(page.header));
    copy(page.callbacks,CALLBACKS,sizeof(page.callbacks));
    page.callbacks[0]=(u32)page_init;
    for (u32 r=0;r<count;++r) {
        const struct z72_photo_af_area *area=extra[targets[r]];
        u32 source=z72_photo_af_source_row(r);
        copy(page.rows[r],(const u32 *)HEADER[3]+source*7,sizeof(page.rows[r]));
        copy(page.events[r],(const void *)WORD(HEADER[4]+4*source),sizeof(page.events[r]));
        if (targets[r]==Z72_AF_DYNAMIC) {
            page.rows[r][0]=z72_photo_af_name(Z72_AF_DYNAMIC);
            page.rows[r][5]=z72_photo_af_icon(Z72_AF_DYNAMIC);
        }
        if (area && targets[r]>Z72_AF_NATIVE) {
            page.rows[r][0]=area->label;
            page.rows[r][5]=area->icon;
            page.rows[r][6]=FIRST_ID+area->target;
        }
        page.events[r][6][1]=page.events[r][11][1]=(u32)actions[r];
        page.maps[r]=(u32)page.events[r];
    }
    page.header[3]=(u32)page.rows;
    page.header[4]=(u32)page.maps;
    page.header[5]=0x80000u|count;
    return 1;
}

void z72_photo_af_publish(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
    PAGE[4]=(u32)page.callbacks;
    PAGE[10]=(u32)page.header;
}
