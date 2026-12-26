/* SPDX-License-Identifier: MIT */
#include "wide.h"
#include "setup_switch.h"

enum { WIDE_ROW_ID=0x2e20, WIDE_ROOT=0, WIDE_SIZE, WIDE_SUBJECT_VIEW,
       WIDE_VIEW_COUNT, WIDE_STOCK_EVENTS=ROTATION_EVENTS, WIDE_MAX_ROWS=WIDE_SUBJECT_COUNT,
       WIDE_PREVIEW_EDGES=4, WIDE_PREVIEW_HINT_ID=0x2e30, WIDE_PREVIEW_WIDGET_ID=0x2e31 };
static z72_u32 wide_subject_values[WIDE_MAX_ROWS]={1,2,0};
static z72_u32 wide_subject_count;
static struct {
    z72_u32 header[6],title[40],rows[WIDE_MAX_ROWS][7],maps[WIDE_MAX_ROWS];
    z72_u32 events[WIDE_MAX_ROWS][WIDE_STOCK_EVENTS+1][4];
} wide_views[WIDE_VIEW_COUNT];
static z72_u32 wide_callbacks[5],wide_layout[4],wide_view,wide_editing,wide_size_draft;
static const z72_u32 wide_size_row[]={72u|(388u<<16),702u|(436u<<16)};
static const z72_u32 wide_size_label[]={78u|(392u<<16),670u|(432u<<16)};
static const z72_u32 wide_size_layout[]={1,(z72_u32)wide_size_row,
    (z72_u32)wide_size_label,0x11874408u};

static void wide_preview_draw(z72_u32 widget)
{
    /* Erase and draw within one fixed menu widget. Moving the native line
     * widgets leaves their previous pixels in the menu surface. */
    CALL(0x10739c3bu,void,z72_u32)(widget);
    if (!WORD(widget+0x44)) return;
    z72_u32 origin=CALL(0x10739c47u,z72_u32,z72_u32)(widget);
    const z72_u32 *canvas=(const z72_u32 *)(widget+0x10);
    z72_u32 paint[2];
    CALL(0x1073b9f5u,void,z72_u32,z72_u32 *,z72_u32)(0,paint,1);
    CALL(0x1074c549u,void,const z72_u32 *,const z72_u32 *,z72_u32)(canvas,&origin,0);

    z72_u32 size=wide_size_draft;
    z72_u32 w=wide_af_scaled_extent(120,size&255u,432);
    z72_u32 h=wide_af_scaled_extent(80,size>>8,288);
    z72_u32 left=387-w/2,top=224-h/2,right=left+w,bottom=top+h;
    const z72_u32 edges[WIDE_PREVIEW_EDGES][2]={
        {left|(top<<16),right|((top+3)<<16)},
        {left|((bottom-3)<<16),right|(bottom<<16)},
        {left|(top<<16),(left+3)|(bottom<<16)},
        {(right-3)|(top<<16),right|(bottom<<16)}
    };
    for (z72_u32 i=0;i<WIDE_PREVIEW_EDGES;++i)
        CALL(0x1074c3cdu,void,const z72_u32 *,const z72_u32 *,const z72_u32 *,z72_u32)(
            edges[i],&origin,paint,0);
}

static z72_u32 wide_input_row_draw(z72_u32 widget)
{
    (void)widget;
    return 1;
}

static z72_u32 wide_preview_widget(z72_u32 scene)
{
    if (!scene) return 0;
    z72_u32 widget=CALL(0x10635cefu,z72_u32,z72_u32,z72_u32)(WIDE_PREVIEW_WIDGET_ID,scene);
    if (!widget || HALF(widget+4)!=6) return 0;
    return widget;
}

static z72_u32 wide_row_id(z72_u32 view,z72_u32 row)
{
    return WIDE_ROW_ID+view*4+row;
}

static void wide_page_init(const z72_u32 *page)
{
    z72_u32 row=0,choice=wide_view==WIDE_SUBJECT_VIEW;
    if (wide_view==WIDE_SIZE) {
        /* Keep native selection and navigation active on the backing row.
         * Only the separate, fixed preview widget paints the frame. */
        z72_u32 id=wide_row_id(WIDE_SIZE,0);
        CALL(0x10638983u,void,const z72_u32 *,z72_u32)(page,id);
        z72_u32 row=CALL(0x10634623u,z72_u32,z72_u32,z72_u32,z72_u32)(page[9],1,0);
        if (row && WORD(row)==id && HALF(row+4)==15 && WORD(row+0x4c)==0x10710a4du)
            WORD(row+0x4c)=(z72_u32)wide_input_row_draw;
        z72_u32 widget=wide_preview_widget(page[3]);
        if (widget && WORD(widget+0x4c)==0x106eefb3u)
            WORD(widget+0x4c)=(z72_u32)wide_preview_draw;
        return;
    }
    if (wide_view==WIDE_ROOT) row=wide_editing;
    if (wide_view==WIDE_SUBJECT_VIEW)
        for (z72_u32 i=0;i<wide_subject_count;++i)
            if (wide_subject_values[i]==af_detection_subject()) row=i;
    z72_u32 id=wide_row_id(wide_view,row);
    if (CALL(0x1063bf77u,z72_u32,void)()!=1)
        CALL(0x10638983u,void,const z72_u32 *,z72_u32)(page,id);
    if (choice)
        CALL(0x1063ac0du,void,const z72_u32 *,z72_u32,z72_u32)(page,id,1);
}

static z72_open_setup_choice open_page;
static u32 first_label;

u32 af_detection_label(u32 subject)
{
    if (subject>=WIDE_SUBJECT_COUNT) return 0xd7u;
    if (subject<WIDE_SUBJECT_BIRDS) return first_label+(subject ? TEXT_PEOPLE+subject-1 : TEXT_OFF);
    const struct wide_subject_provider *provider=wide_subject_provider(subject);
    return provider ? provider->label : 0xd7u;
}

static u32 wide_show(u32 view)
{
    u32 previous=wide_view;
    wide_views[WIDE_SIZE].title[0]=first_label+TEXT_C1+wide_editing;
    wide_view=view;
    u32 result=z72_setup_menu_show_child(wide_views[previous].header,wide_views[view].header,wide_callbacks);
    if (result) wide_view=previous;
    return result;
}

static z72_u32 wide_open(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (WORD(ROTATION_PAGE+0x24)) return 1;
    wide_editing=0;
    wide_view=WIDE_ROOT;
    return open_page(wide_views[WIDE_ROOT].header,wide_callbacks);
}

static z72_u32 wide_back(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    return wide_show(WIDE_ROOT);
}

static z72_u32 wide_pick(z72_u32 row)
{
    if (wide_view==WIDE_SUBJECT_VIEW)
        return row>=wide_subject_count || !af_detection_save(wide_subject_values[row]);
    if (wide_view==WIDE_ROOT) {
        wide_editing=row;
        wide_size_draft=wide_size(row);
        return wide_show(WIDE_SIZE);
    }
    if (!wide_save_size(wide_editing,wide_size_draft)) return 1;
    return wide_show(WIDE_ROOT);
}

#define WIDE_PICK(row) \
    static z72_u32 wide_pick##row(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d) \
    { (void)a; (void)b; (void)c; (void)d; return wide_pick(row); }
WIDE_PICK(0)
WIDE_PICK(1)
WIDE_PICK(2)
WIDE_PICK(3)
WIDE_PICK(4)
WIDE_PICK(5)
WIDE_PICK(6)
#undef WIDE_PICK

static z72_u32 wide_size_adjust(z72_u32 shift,int direction)
{
    if (wide_view!=WIDE_SIZE || WORD(ROTATION_PAGE+0x28)!=(z72_u32)wide_views[WIDE_SIZE].header) return 1;
    z72_u32 before=wide_size_draft;
    int value=(int)((before>>shift)&255u)+direction;
    if (value>=(int)WIDE_MIN && value<=(int)WIDE_MAX) {
        wide_size_draft=(before&~(255u<<shift))|((z72_u32)value<<shift);
        z72_u32 widget=wide_preview_widget(WORD(ROTATION_PAGE+0x0c));
        if (widget) {
            CALL(0x1063618bu,void,z72_u32,z72_u32)(widget,1);
            CALL(0x1063618bu,void,z72_u32,z72_u32)(WORD(widget+0x48),1);
            /* Draw the dirty widgets before presenting the menu, as stock navigation does. */
            CALL(0x1061db49u,void,z72_u32)(ROTATION_PAGE);
            CALL(0x10635a8bu,void,z72_u32,z72_u32,z72_u32)(0x106355a1u,3,7);
        }
    }
    return 0;
}

#define WIDE_ADJUST(name,shift,direction) \
    static z72_u32 name(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d) \
    { (void)a; (void)b; (void)c; (void)d; return wide_size_adjust(shift,direction); }
WIDE_ADJUST(wide_left,0,-1)
WIDE_ADJUST(wide_right,0,1)
WIDE_ADJUST(wide_up,8,1)
WIDE_ADJUST(wide_down,8,-1)
#undef WIDE_ADJUST

static struct z72_menu_page prepare(u32 label,z72_open_setup_choice opener)
{
    first_label=label;
    open_page=opener;
    const z72_u32 *setup=(const z72_u32 *)Z72_SETUP_MENU;
    const z72_u32 *stock=(const z72_u32 *)0xb18545fcu;
    const z72_u32 *events=(const z72_u32 *)WORD(stock[4]);

    static const unsigned char subjects[]={
        WIDE_SUBJECT_BIRDS,WIDE_SUBJECT_VEHICLE,WIDE_SUBJECT_AIRCRAFT,WIDE_SUBJECT_USB
    };
    wide_subject_count=2;
    for (unsigned i=0;i<sizeof(subjects);++i)
        if (wide_subject_provider(subjects[i])) wide_subject_values[wide_subject_count++]=subjects[i];
    wide_subject_values[wide_subject_count++]=0;
    const u32 counts[]={2,1,wide_subject_count};
    const u32 titles[]={label+TEXT_ROOT,label+TEXT_C1,0};
    const u32 labels[]={label+TEXT_C1,0,0};
    const z72_menu_callback picks[]={wide_pick0,wide_pick1,wide_pick2,wide_pick3,wide_pick4,wide_pick5,wide_pick6};
    _Static_assert(sizeof(picks)/sizeof(*picks)==WIDE_MAX_ROWS,"One action per detection option");
    for (z72_u32 i=1;i<4;++i) wide_layout[i]=WORD(setup[1]+4*i);
    wide_layout[0]=2;
    for (z72_u32 view=0;view<WIDE_VIEW_COUNT;++view) {
        z72_u32 choice=view==WIDE_SUBJECT_VIEW;
        z72_u32 nested=view==WIDE_SIZE;
        z72_u32 *header=wide_views[view].header;
        const z72_u32 *source=choice ? stock : setup;
        for (z72_u32 i=0;i<6;++i) header[i]=source[i];
        header[1]=choice ? setup[1] :
            (z72_u32)(view==WIDE_SIZE ? wide_size_layout : wide_layout);
        for (z72_u32 i=0;i<24;++i) wide_views[view].title[i]=WORD(stock[2]+4*i);
        wide_views[view].title[0]=titles[view];
        wide_views[view].title[1]=1;
        if (view==WIDE_SIZE) {
            z72_u32 *hint=&wide_views[view].title[16];
            for (z72_u32 i=0;i<8;++i) hint[i]=wide_views[view].title[i];
            hint[0]=label+TEXT_DONE;
            hint[4]=78u|(388u<<16);
            hint[5]=694u|(436u<<16);
            hint[7]=WIDE_PREVIEW_HINT_ID<<16;
            z72_u32 *preview=&wide_views[view].title[24];
            preview[1]=6;
            preview[4]=161u|(70u<<16);
            preview[5]=613u|(378u<<16);
            preview[6]=1;
            preview[7]=(WIDE_PREVIEW_WIDGET_ID<<16)|1;
        }
        header[2]=(z72_u32)wide_views[view].title;
        header[3]=(z72_u32)wide_views[view].rows;
        header[4]=(z72_u32)wide_views[view].maps;
        header[5]=(counts[view]<<16)|counts[view];
        if (choice) header[5]=(setup[5]&0xffff0000u)|counts[view];
        for (z72_u32 row=0;row<counts[view];++row) {
            z72_u32 *item=wide_views[view].rows[row];
            for (z72_u32 i=0;i<7;++i) item[i]=WORD(source[3]+i*4);
            if (choice) {
                u32 id=wide_subject_values[row];
                item[0]=af_detection_label(id);
            } else item[0]=labels[view]+row;
            item[1]=item[2]=0xffffu;
            item[3]=0;
            item[4]=choice || view==WIDE_SIZE ? 0x1000u : 0x1001u;
            item[5]=choice || view==WIDE_SIZE ? 0xffffu : 0xd7u;
            item[6]=wide_row_id(view,row);
            for (z72_u32 i=0;i<=WIDE_STOCK_EVENTS;++i) {
                z72_u32 *map=wide_views[view].events[row][i];
                z72_u32 index=i==WIDE_STOCK_EVENTS ? WIDE_STOCK_EVENTS-1 : i;
                for (z72_u32 j=0;j<4;++j) map[j]=events[index*4+j];
                /* Keep both native Left entries for top-level lists. Insert
                 * alternate Right before the sentinel, as in f2. */
                if (i==WIDE_STOCK_EVENTS-1) map[0]=0x270;
                if (map[0]==0x257 || map[0]==0x270 || map[0]==0x25c || map[0]==0x27d ||
                    (nested && (map[0]==0x24f || map[0]==0x252))) {
                    map[1]=(z72_u32)picks[row]; map[2]=0; map[3]=choice ? 0x431 : 0x430;
                }
                if (!nested && (map[0]==0x252 || map[0]==0x27f)) {
                    map[1]=map[2]=0; map[3]=0x430;
                }
                if (nested && (map[0]==0x2cf || map[0]==0x27f)) {
                    map[1]=(z72_u32)wide_back; map[2]=0; map[3]=0x430;
                }
                if (view==WIDE_SIZE) {
                    z72_menu_callback adjust=0;
                    switch (map[0]) {
                    case 0x256: case 0x271: adjust=wide_left; break;
                    case 0x257: case 0x270: adjust=wide_right; break;
                    case 0x254: case 0x26e: adjust=wide_up; break;
                    case 0x255: case 0x26f: adjust=wide_down; break;
                    }
                    if (adjust) {
                        map[1]=(z72_u32)adjust; map[2]=0; map[3]=0x430;
                    } else if (map[0]==0x25c || map[0]==0x27d) {
                        map[1]=0;
                    }
                }
            }
            wide_views[view].maps[row]=(z72_u32)wide_views[view].events[row];
        }
    }
    for (z72_u32 i=1;i<5;++i) wide_callbacks[i]=WORD(0x10969c14u+i*4);
    wide_callbacks[0]=(z72_u32)wide_page_init;
    return (struct z72_menu_page){wide_views[WIDE_ROOT].header,wide_callbacks};
}

static const unsigned short *text(u32 language,u32 offset)
{
    static const unsigned short *const labels[][TEXT_COUNT]={
        {u"Custom wide-area AF",u"Wide-area AF (C1)",u"Wide-area AF (C2)",
         u"People",u"Animals",u"OFF",u"MENU Done"},
        {u"自定义宽区域 AF",u"宽区域 AF（C1）",u"宽区域 AF（C2）",
         u"人物",u"动物",u"关闭",u"MENU 完成"},
        {u"自訂寬區域 AF",u"寬區域 AF（C1）",u"寬區域 AF（C2）",
         u"人物",u"動物",u"關閉",u"MENU 完成"}
    };
    return labels[language][offset];
}

static u32 status(void) { return 0xd7u; }

const struct z72_feature_setup wide_menu={
    .group=Z72_PHOTO_GROUP,.label_count=TEXT_COUNT,.label=text,.open=wide_open,.value=status,.bind_page=prepare
};

static u32 detection_status(void)
{
    /* The combined Wide-L/subject icon would imply an area selection. */
    return af_detection_subject() ? 0xd2u : 0xd1u;
}

static u32 detection_open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (WORD(ROTATION_PAGE+0x24)) return 1;
    wide_view=WIDE_SUBJECT_VIEW;
    return open_page(wide_views[wide_view].header,wide_callbacks);
}

/* The wide-area editor above constructs the common choice page first. */
static struct z72_menu_page detection_bind(u32 label,z72_open_setup_choice opener)
{
    open_page=opener;
    wide_views[WIDE_SUBJECT_VIEW].title[0]=label;
    return (struct z72_menu_page){wide_views[WIDE_SUBJECT_VIEW].header,wide_callbacks};
}

const struct z72_feature_setup af_detection_menu={
    .group=Z72_PHOTO_GROUP,.labels={u"AF Detection options",u"AF 主体识别选项",u"AF 主體偵測選項"},
    .open=detection_open,.value=detection_status,.bind_page=detection_bind
};
