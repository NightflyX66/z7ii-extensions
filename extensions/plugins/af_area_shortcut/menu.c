/* SPDX-License-Identifier: MIT */
#include "shortcut.h"
#include "setup_switch.h"

typedef z72_u32 u32;
#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL Z72_SWITCH_CALL
enum { AF_MENU_CHOICE_ID=0x2f20, AF_CYCLE_ID=0x37a0, MAX_ROWS=Z72_AF_CHOICES+1 };
static u32 af_choice_button,cycle_draft;
static const struct z72_f2_action *editing=&af_action;
struct af_page {
    u32 header[6],title[24],rows[MAX_ROWS][7],maps[MAX_ROWS];
    u32 events[MAX_ROWS][ROTATION_EVENTS+1][4],callbacks[5];
};
static struct af_page af_choice,cycle;

static const unsigned short *shortcut_label(u32 language,u32 offset)
{
    static const unsigned short *const labels[][3]={
        {u"Cycle AF-area mode",u"Done",u"AF-area mode + AF-ON"},
        {u"循环切换 AF 区域模式",u"完成",u"AF 区域模式 + AF-ON"},
        {u"循環切換 AF 區域模式",u"完成",u"AF 區域模式 + AF-ON"}
    };
    return labels[language][offset];
}

static void bind(u32 first,u32 icon)
{
    (void)icon;
    af_cycle_action.title=first;
    af_hold_action.title=first+2;
}

const struct z72_menu_resources af_shortcut_resources={.labels=3,.label=shortcut_label,.bind=bind};

static void af_choice_init(const u32 *page)
{
    u32 target=editing->target(af_choice_button);
    u32 id=AF_MENU_CHOICE_ID+(target ? target-1 : 1);
    if (CALL(0x1063bf77u,u32,void)()!=1)
        CALL(0x10638983u,void,const u32 *,u32)(page,id);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,id,1);
}

static u32 open_choice(const struct z72_f2_action *action)
{
    u32 button=z72_f2_current_button();
    if (button>=Z72_F2_BUTTONS) return 1;
    af_choice_button=button;
    editing=action;
    af_choice.title[0]=action->title;
    return z72_setup_menu_open(af_choice.header,af_choice.callbacks);
}

static u32 af_menu_open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(&af_action);
}

static u32 hold_open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return open_choice(&af_hold_action);
}

static u32 af_choice_pick(u32 a,u32 b,u32 c,u32 d)
{
    u32 page=CALL(0x1063c2b3u,u32,void)();
    if (page!=ROTATION_PAGE || WORD(page+0x28)!=(u32)af_choice.header) return 1;
    u32 row=HALF(page+0x16)+HALF(page+0x18);
    u32 target=z72_photo_af_target(row);
    if (!target) return 1;
    return !z72_f2_assign(editing,af_choice_button,target,a,b,c,d);
}

static u32 checkmark(u32 target)
{
    return cycle_draft&af_cycle_bit(target) ? 0xd5u : 0xd6u;
}

static void cycle_init(const u32 *page)
{
    if (CALL(0x1063bf77u,u32,void)()!=1)
        CALL(0x10638983u,void,const u32 *,u32)(page,AF_CYCLE_ID);
}

static u32 cycle_open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    u32 button=z72_f2_current_button(),count=z72_photo_af_count();
    if (button>=Z72_F2_BUTTONS || !count) return 1;
    af_choice_button=button;
    cycle_draft=af_cycle_mask(button);
    if (!cycle_draft)
        for (u32 i=0;i<count;++i) cycle_draft|=af_cycle_bit(z72_photo_af_target(i));
    for (u32 i=0;i<count;++i) cycle.rows[i+1][5]=checkmark(z72_photo_af_target(i));
    return z72_setup_menu_open(cycle.header,cycle.callbacks);
}

static u32 cycle_pick(u32 a,u32 b,u32 c,u32 d)
{
    u32 page=CALL(0x1063c2b3u,u32,void)();
    if (page!=ROTATION_PAGE || WORD(page+0x28)!=(u32)cycle.header) return 1;
    u32 row=HALF(page+0x16)+HALF(page+0x18);
    /* Only Done writes the card or displaces another f2 assignment. */
    if (!row) return !cycle_draft || !z72_f2_assign(&af_cycle_action,af_choice_button,cycle_draft,a,b,c,d);
    u32 target=z72_photo_af_target(row-1);
    if (!target) return 1;
    u32 next=cycle_draft^af_cycle_bit(target);
    if (!next) return 1;
    cycle_draft=next;
    setup_set_row_status(page,&cycle.rows[row][5],row,checkmark(target));
    /* A highlighted row caches its status image. Redraw it now, including
     * on the second page, as Nikon's rating checkboxes do. */
    u32 highlight=CALL(0x10634623u,u32,u32,u32,u32)(WORD(page+0x24),1,row);
    if (highlight) {
        CALL(0x1063618bu,void,u32,u32)(highlight,1);
        CALL(0x1063ba3bu,void,u32,const u32 *,u32)(page,cycle.rows[row],row);
    }
    CALL(0x1061db49u,void,u32)(page);
    CALL(0x10635a8bu,void,u32,u32,u32)(0x106355a1u,3,7);
    return 0;
}

static struct z72_menu_page prepare(struct af_page *view,int multi)
{
    const u32 *stock=(const u32 *)Z72_SETUP_MENU,*native_af=(const u32 *)0xb185600cu;
    const u32 *events=(const u32 *)WORD(0x118111bcu);
    for (u32 i=0;i<6;++i) view->header[i]=stock[i];
    for (u32 i=0;i<24;++i) view->title[i]=WORD(WORD(0xb18545fcu+8)+i*4);
    view->title[0]=multi ? af_cycle_action.title : af_action.title;
    view->title[1]=1;
    view->header[2]=(u32)view->title;
    view->header[3]=(u32)view->rows;
    view->header[4]=(u32)view->maps;
    u32 count=z72_photo_af_count()+multi;
    view->header[5]=0x80000|count;
    u32 pick=multi ? (u32)cycle_pick : (u32)af_choice_pick;
    for (u32 row=0;row<count;++row) {
        int done=multi && !row;
        u32 target=done ? 0 : z72_photo_af_target(row-multi);
        u32 source=multi ? stock[3] : native_af[3]+z72_photo_af_source_row(row)*28;
        u32 *item=view->rows[row];
        for (u32 i=0;i<7;++i) item[i]=WORD(source+i*4);
        item[0]=done ? af_cycle_action.title+1 : z72_photo_af_name(target);
        item[1]=item[2]=0xffff;
        if (multi) item[3]=0;
        item[4]=done ? 0x1000 : 0x1001;
        item[5]=done ? 0xffff : multi ? checkmark(target) : z72_photo_af_icon(target);
        item[6]=multi ? AF_CYCLE_ID+row : AF_MENU_CHOICE_ID+target-1;
        u32 destination=multi && !done ? 0x430 : 0x431;
        for (u32 i=0;i<ROTATION_EVENTS;++i) {
            u32 *entry=view->events[row][i];
            for (u32 col=0;col<4;++col) entry[col]=events[i*4+col];
            u32 ev=entry[0];
            if (ev==0x257 || ev==0x25c || ev==0x27d) {
                entry[1]=pick; entry[2]=0; entry[3]=destination;
            }
            if (ev==0x252 || ev==0x27f) { entry[1]=entry[2]=0; entry[3]=0x430; }
        }
        z72_f2_add_right(view->events[row],ROTATION_EVENTS,pick,destination);
        view->maps[row]=(u32)view->events[row];
    }
    for (u32 i=0;i<5;++i) view->callbacks[i]=WORD(0x10969c14u+i*4);
    view->callbacks[0]=multi ? (u32)cycle_init : (u32)af_choice_init;
    return (struct z72_menu_page){view->header,view->callbacks};
}

static struct z72_menu_page af_choice_prepare(void) { return prepare(&af_choice,0); }
static struct z72_menu_page cycle_prepare(void) { return prepare(&cycle,1); }
static u32 hold_name(u32 target) { (void)target; return af_hold_action.title; }
static u32 cycle_icon(u32 mask) { (void)mask; return 0xd5u; }
static u32 cycle_name(u32 mask) { (void)mask; return af_cycle_action.title; }

struct z72_f2_action af_cycle_action={
    .prepare_choice=cycle_prepare,.open=cycle_open,.target=af_cycle_mask,.save=af_cycle_save,
    .icon=cycle_icon,.name=cycle_name
};

const struct z72_f2_action af_action={
    .title=0x22a,.prepare_choice=af_choice_prepare,.open=af_menu_open,.target=af_shortcut_target,.save=af_shortcut_save,
    .icon=z72_photo_af_icon,.name=z72_photo_af_name,.next=&af_hold_action
};

struct z72_f2_action af_hold_action={
    .open=hold_open,.target=af_hold_target,.save=af_hold_save,
    .icon=z72_photo_af_icon,.name=hold_name,.next=&af_cycle_action
};
