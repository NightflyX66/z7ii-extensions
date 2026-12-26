/* SPDX-License-Identifier: MIT */
#include "diagnostics.h"
#include "feature_labels.h"
#include "menu_font.h"
#include "menu_input.h"
#include "photo_grid.h"
#include "playback_i.h"
#include "setup_switch.h"
#include "send_main.h"
#include "send_outcome.h"
#include "glyphs.h"

#define CALL Z72_SWITCH_CALL
#define WORD Z72_SWITCH_WORD
enum { ROW=0x3090, I_ROW=0x2eec, ROWS=7, CHOICE_EVENTS=27 };
enum { SETUP_TITLE, TITLE, SCANNING, LINKING, WAITING, SENDING, RESTORING, OK, CANCELLED, NO_PHONE, NO_JPEG,
       RADIO_ERROR, BLE_ERROR, GROUP_ERROR, TRANSFER_ERROR, NO_CONFIRMATION, CANCEL, BACK, CHOOSE, LABELS };

static u32 labels,shown=SEND_DONE,shown_count,visible_page;
static u32 displayed_phase=SEND_DONE,timer_callbacks;
static int closing,in_setup,setup_home;
static z72_open_setup_choice open_setup_page;
static struct mta_send_peer shown_peers[MTA_SEND_PEERS];
static struct z72_menu_dynamic_text dynamic={.rows=MTA_SEND_PEERS,.units=24};
static struct {
    u32 header[6],widgets[5][8],rows[ROWS][7];
} pages[2];
static u32 maps[ROWS],callbacks[5],events[ROWS][CHOICE_EVENTS][4];
static u32 setup_maps[ROWS],setup_callbacks[5],setup_events[ROWS][ROTATION_EVENTS][4];
static u32 setup_titles[2][24];
static struct z72_photo_grid_edit batch_marks[MTA_SEND_FILES];
static u32 batch_ids[MTA_SEND_FILES],batch_count;
static u32 finish_grid(int confirmed,int full);

static int select_batch(const struct z72_photo_grid_edit *marks,u32 count)
{
    batch_count=0;
    for (u32 i=0;i<count;++i)
        if (marks[i].selected) batch_ids[batch_count++]=marks[i].id;
    return 1;
}

static struct z72_photo_grid_client batch_grid={
    .marks=batch_marks,.limit=MTA_SEND_FILES,.selectable=mta_photo_selectable,.apply=select_batch,.done=finish_grid
};

static const unsigned short *label(u32 language,u32 index)
{
    static const unsigned short *const text[][LABELS]={
        {u"Android transfer",u"Send to phone",u"Looking for phones...",u"Connecting...",u"Confirm on your phone",
         u"Sending originals...",u"Closing connection...",u"Send complete",u"Cancelled",u"No phone found",u"No JPEG available",
         u"Wireless unavailable",u"Bluetooth connection failed",u"Wi-Fi Direct failed",u"Transfer failed",
         u"Receipt not confirmed",u"Cancel",u"Back",u"Select photos"},
        {u"安卓互传",u"发送到手机",u"正在查找手机",u"正在连接",u"请在手机上确认",u"正在发送原图",
         u"正在断开连接",u"发送完成",u"已取消",u"未找到手机",u"没有可用的 JPEG",
         u"无线功能不可用",u"连接失败",u"无线直连失败",u"传输失败",
         u"未收到接收确认",u"取消",u"返回",u"选照片"},
        {u"安卓互傳",u"傳送到手機",u"正在尋找手機",u"正在連線",u"請在手機上確認",u"正在傳送原圖",
         u"正在中斷連線",u"傳送完成",u"已取消",u"找不到手機",u"沒有可用的 JPEG",
         u"無線功能無法使用",u"連線失敗",u"無線直連失敗",u"傳輸失敗",
         u"未收到接收確認",u"取消",u"返回",u"選照片"}
    };
    return text[language][index];
}

static u32 completed_label(void)
{
    switch (mta_sender_outcome()) {
    case MTA_SEND_OK: return OK;
    case MTA_SEND_CANCELLED: return CANCELLED;
    case SEND_ERR_EMPTY:
    case SEND_ERR_EXPIRED: return NO_PHONE;
    case SEND_ERR_PHOTO: return NO_JPEG;
    case SEND_ERR_RADIO:
    case MTA_SEND_ENTROPY_FAILED:
    case MTA_SEND_STOP_FAILED: return RADIO_ERROR;
    case MTA_SEND_HANDSHAKE_FAILED:
    case SEND_ERR_BLE: return BLE_ERROR;
    case MTA_SEND_GROUP_FAILED:
    case MTA_SEND_LISTEN_FAILED: return GROUP_ERROR;
    case MTA_SEND_NO_CONFIRMATION: return NO_CONFIRMATION;
    default: return TRANSFER_ERROR;
    }
}

static void phone_text(unsigned short out[25],const struct mta_send_peer *p)
{
    u32 n=0,i=0;
    while (i<MTA_PEER_NAME_BYTES && p->name[i]) {
        const unsigned char c=(unsigned char)p->name[i++];
        u32 code=c;
        if (c>=0xc2u && c<=0xefu) {
            const u32 extra=c<0xe0u ? 1u : 2u;
            if (i+extra>MTA_PEER_NAME_BYTES) break;
            code=c&(extra==1u ? 31u : 15u);
            for (u32 j=0;j<extra;++j) {
                const unsigned char part=(unsigned char)p->name[i];
                if ((part&0xc0u)!=0x80u) { code=0; break; }
                ++i;
                code=(code<<6)|(part&63u);
            }
        } else if (c>=0x80u) continue;
        if (code>=0x20u && code!=0x7fu && (code<0xd800u || code>0xdfffu)) out[n++]=(unsigned short)code;
    }
    if (n) out[n++]=' ';
    static const char hex[]="0123456789ABCDEF";
    for (u32 j=0;j<2u;++j) {
        const u32 byte=p->address[j];
        out[n++]=(unsigned short)hex[byte>>4];
        out[n++]=(unsigned short)hex[byte&15u];
    }
    out[n]=0;
}

static struct z72_menu_page prepare_rows(u32 phase)
{
    static const unsigned char status[]={SCANNING,SCANNING,0,LINKING,WAITING,SENDING,RESTORING};
    shown=setup_home ? SEND_DONE : closing && phase!=SEND_DONE ? SEND_RESTORING : phase;
    shown_count=shown==SEND_PICK ? mta_sender_peers(shown_peers) : 0;
    if (shown_count>=ROWS) shown_count=ROWS-1u;
    visible_page^=1u;
    u32 (*rows)[7]=pages[visible_page].rows;
    u32 count=shown_count;
    if (count) {
        struct z72_menu_text_edit edit;
        z72_menu_text_begin(&edit,&dynamic);
        for (u32 i=0;i<count;++i) {
            unsigned short name[25];
            phone_text(name,&shown_peers[i]);
            rows[i][0]=z72_menu_text_put(&edit,name);
        }
        z72_menu_text_end(&edit);
    } else {
        rows[0][0]=labels+(setup_home ? CHOOSE : shown==SEND_DONE ? completed_label() : status[shown]);
        count=1;
    }
    rows[count++][0]=labels+(shown==SEND_DONE ? BACK : CANCEL);
    u32 *header=pages[visible_page].header;
    if (in_setup) {
        const u32 *stock=(const u32 *)Z72_SETUP_MENU;
        header[0]=stock[0];
        header[1]=stock[1];
        header[2]=(u32)setup_titles[visible_page];
        header[4]=(u32)setup_maps;
        header[5]=(count<<16)|count;
        return (struct z72_menu_page){header,setup_callbacks};
    }
    u32 (*widgets)[8]=pages[visible_page].widgets;
    header[0]=0x8808u;
    header[2]=(u32)widgets;
    header[4]=(u32)maps;
    header[1]=count>=5u ? 0x1187cb00u :
        count==4u ? 0x1187cad0u : count==3u ? 0x1187cac0u : 0x1187cab0u;
    const u32 rect=WORD(header[1]+4);
    const u32 first=WORD(rect)>>16,last=WORD(rect+(count-1u)*8u+4u)>>16;
    widgets[0][4]=((first-44u)<<16)|0x4eu;
    widgets[0][5]=((last+12u)<<16)|0x280u;
    widgets[1][4]=((first-46u)<<16)|0x4cu;
    widgets[1][5]=((last+14u)<<16)|0x282u;
    widgets[2][4]=((first-40u)<<16)|0x60u;
    widgets[2][5]=((first-2u)<<16)|0x270u;
    header[5]=(count<<16)|count;
    return (struct z72_menu_page){header,callbacks};
}

static void init_page(const u32 *page)
{
    if (CALL(0x1063bf77u,u32,void)()!=1)
        CALL(0x10638983u,void,const u32 *,u32)(page,ROW);
}

static void init_setup(const u32 *page)
{
    init_page(page);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,ROW,1);
}

static int menu_active(void)
{
    const u32 choice=in_setup ? ROTATION_PAGE : z72_playback_i_choice_address();
    const u32 current=WORD(choice+0x28);
    return (current==(u32)pages[0].header || current==(u32)pages[1].header) &&
        CALL(0x1063c2b3u,u32,void)()==choice;
}

static u32 show(u32 phase,int redraw)
{
    const u32 page=visible_page,previous=shown,count=shown_count;
    const struct z72_menu_page next=prepare_rows(phase);
    u32 result;
    if (in_setup && redraw) {
        const u32 *parent=(const u32 *)WORD(ROTATION_PAGE+0x28);
        if (z72_photo_grid_owns((u32)parent,&batch_grid)) z72_photo_grid_leave();
        result=z72_setup_menu_try_child(parent,next.header,next.callbacks);
    } else if (in_setup) result=open_setup_page(next.header,next.callbacks);
    else result=redraw ? z72_playback_i_refresh(next) : z72_playback_i_open(next);
    if (result) {
        visible_page=page;
        shown=previous;
        shown_count=count;
    } else __atomic_store_n(&displayed_phase,shown,__ATOMIC_RELEASE);
    return result;
}

static void refresh(void)
{
    const u32 phase=mta_sender_phase();
    if (!setup_home && menu_active() && shown!=phase && (!closing || phase==SEND_DONE)) show(phase,1);
}

static void menu_tick(void)
{
    __atomic_fetch_add(&timer_callbacks,1,__ATOMIC_RELAXED);
    if (!menu_active()) return;
    refresh();
    if (shown!=SEND_DONE) z72_menu_timer_schedule(200,menu_tick);
}

static u32 leave(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    z72_menu_timer_cancel(menu_tick);
    mta_sender_cancel();
    if (!in_setup) z72_playback_i_back(0);
    else if (setup_home) CALL(0x1063ab75u,void,u32,u32)(2,0x1edu);
    else {
        setup_home=1;
        if (show(SEND_DONE,1)) setup_home=0;
    }
    return 0;
}

static u32 close(u32 a,u32 b,u32 c,u32 d)
{
    z72_menu_timer_cancel(menu_tick);
    mta_sender_cancel();
    return z72_playback_i_close(a,b,c,d);
}

static u32 pick(u32 index)
{
    if (setup_home && !index) {
        if (mta_sender_phase()!=SEND_DONE) {
            setup_home=closing=0;
            const u32 result=show(mta_sender_phase(),1);
            if (!result) z72_menu_timer_schedule(200,menu_tick);
            else setup_home=1;
            return result;
        }
        batch_grid.count=batch_count=0;
        return !z72_photo_grid_open(&batch_grid,1,1);
    }
    if (index<shown_count && shown==SEND_PICK) mta_sender_select(index);
    else if (index==(shown_count ? shown_count : 1u)) {
        if (shown==SEND_DONE) return leave(0,0,0,0);
        mta_sender_cancel();
        closing=1;
        show(mta_sender_phase(),1);
    }
    return 0;
}

#define PICK(n) static u32 pick_##n(u32 a,u32 b,u32 c,u32 d) \
    { (void)a; (void)b; (void)c; (void)d; return pick(n); }
PICK(0) PICK(1) PICK(2) PICK(3) PICK(4) PICK(5) PICK(6)
#undef PICK

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    closing=0;
    in_setup=setup_home=0;
    const u32 id=mta_playback_id(),phase=mta_sender_phase();
    const u32 result=show(phase==SEND_DONE ? SEND_STARTING : phase,0);
    if (!result) {
        if (phase==SEND_DONE) {
            __atomic_store_n(&timer_callbacks,0,__ATOMIC_RELAXED);
            if (!mta_sender_start(id)) refresh();
        }
        if (shown!=SEND_DONE) z72_menu_timer_schedule(200,menu_tick);
    }
    return result;
}

static u32 open_setup(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    const u32 phase=mta_sender_phase();
    in_setup=1;
    setup_home=phase==SEND_DONE;
    closing=0;
    const u32 result=show(phase,0);
    if (!result && !setup_home) z72_menu_timer_schedule(200,menu_tick);
    return result;
}

static u32 finish_grid(int confirmed,int full)
{
    if (!confirmed || full || !batch_count) return show(SEND_DONE,1);
    setup_home=closing=0;
    const u32 result=show(SEND_STARTING,1);
    if (result) {
        setup_home=1;
        return result;
    }
    __atomic_store_n(&timer_callbacks,0,__ATOMIC_RELAXED);
    if (!mta_sender_start_batch(batch_ids,batch_count)) refresh();
    if (shown!=SEND_DONE) z72_menu_timer_schedule(200,menu_tick);
    return 0;
}

static struct z72_menu_page first_page(void) { return (struct z72_menu_page){pages[0].header,callbacks}; }
static struct z72_playback_i_row row={.id=I_ROW,.open=open};
static const struct z72_playback_i_menu playback_i={.rows=&row,.count=1,.first_page=first_page};
static int input_active(void) { return z72_photo_grid_input.active() || menu_active(); }

static u32 route_input(u32 event,u32 message,u32 c,u32 d,z72_menu_input_fn native)
{
    return z72_photo_grid_input.active() ? z72_photo_grid_input.route(event,message,c,d,native) :
        native(event,message,c,d);
}

static const struct z72_menu_input_client input={.active=input_active,.after=refresh,.route=route_input};

static void bind(u32 first,u32 first_icon)
{
    (void)first_icon;
    labels=first-LABELS;
    row.text=labels+TITLE;
    const u32 *stock=(const u32 *)0xb18545fcu;
    const u32 *stock_row=(const u32 *)stock[3];
    const u32 *stock_events=(const u32 *)0x1189fce4u;
    static const z72_menu_callback actions[]={pick_0,pick_1,pick_2,pick_3,pick_4,pick_5,pick_6};
    for (u32 page=0;page<2;++page) {
        u32 *header=pages[page].header;
        u32 (*widgets)[8]=pages[page].widgets;
        header[0]=0x8808u;
        header[2]=(u32)widgets;
        header[3]=(u32)pages[page].rows;
        header[4]=(u32)maps;
        CALL(0x10360facu,void *,void *,const void *,u32)(widgets,(const void *)0x118940b0u,sizeof(pages[page].widgets));
        CALL(0x10360facu,void *,void *,const void *,u32)(widgets[3],(const void *)0x117cd008u,32);
        widgets[2][0]=labels+TITLE;
        for (u32 i=0;i<ROWS;++i) {
            u32 *item=pages[page].rows[i];
            for (u32 j=0;j<7;++j) item[j]=stock_row[j];
            item[1]=item[2]=item[5]=0xffffu;
            item[3]=0;
            item[4]=0x1000u;
            item[6]=ROW+i;
        }
    }
    for (u32 i=0;i<ROWS;++i) {
        maps[i]=(u32)events[i];
        for (u32 j=0;j<CHOICE_EVENTS;++j) {
            u32 *event=events[i][j];
            const u32 base=j==26u ? 25u : j;
            for (u32 k=0;k<4;++k) event[k]=stock_events[base*4u+k];
            if (j==25u) event[0]=0x27fu;
            if (event[1]==0x10723aebu) event[1]=(u32)close;
            switch (event[0]) {
            case 0x257: case 0x25c: case 0x27d: case 0x270:
                event[1]=(u32)actions[i]; event[2]=0; event[3]=0x4a; break;
            case 0x256: case 0x271: case 0x252: case 0x27f:
                event[1]=(u32)leave; event[2]=0; event[3]=0x4a; break;
            }
        }
    }
    callbacks[0]=(u32)init_page;
    callbacks[1]=0x10703273u;
    callbacks[2]=0x1074fb7du;
    callbacks[3]=0x10703275u;

    const u32 *setting_events=(const u32 *)WORD(0x118111bcu);
    for (u32 row=0;row<ROWS;++row) {
        setup_maps[row]=(u32)setup_events[row];
        for (u32 i=0;i<ROTATION_EVENTS;++i) {
            u32 *event=setup_events[row][i];
            for (u32 col=0;col<4;++col) event[col]=setting_events[i*4u+col];
            switch (event[0]) {
            case 0x257: case 0x25c: case 0x27d: case 0x252:
                event[1]=(u32)actions[row]; event[2]=0; event[3]=0x430; break;
            case 0x256: case 0x271: case 0x2cf: case 0x27f:
                event[1]=(u32)leave; event[2]=0; event[3]=0x430; break;
            }
        }
    }
    for (u32 page=0;page<2;++page) {
        const u32 *title=(const u32 *)stock[2];
        for (u32 i=0;i<24;++i) setup_titles[page][i]=title[i];
        setup_titles[page][0]=labels+SETUP_TITLE;
        setup_titles[page][1]=1;
    }
    for (u32 i=1;i<5;++i) setup_callbacks[i]=WORD(0x10969c14u+4u*i);
    setup_callbacks[0]=(u32)init_setup;
    batch_grid.title=labels+CHOOSE;
    z72_photo_grid_prepare();
}

static struct z72_menu_page bind_setup(u32 text,z72_open_setup_choice opener)
{
    (void)text;
    open_setup_page=opener;
    in_setup=setup_home=1;
    return prepare_rows(SEND_DONE);
}

static u32 setup_value(void) { return 0xd7u; }

static const struct z72_menu_glyph glyphs[]={
    {0x0000,207,0x109f3a34u},
    {0x0020,14,0x109f3b03u},
    {0x0045,71,0x109f4777u},
    {0x0047,177,0x109f47fdu},
    {0x004a,80,0x109f491au},
    {0x0050,101,0x109f4b03u},
    {0x4e0a,70,0x10a1857bu},
    {0x4e0d,125,0x109f9a6bu},
    {0x4e2d,122,0x10a2b188u},
    {0x4e92,105,0x10b843a7u},
    {0x4f20,295,0x109fce76u},
    {0x4f7f,305,0x10a1998eu},
    {0x50b3,442,0x109b1df4u},
    {0x5230,282,0x109fe782u},
    {0x529f,246,0x10a045fdu},
    {0x5353,sizeof(mta_u5353),(u32)mta_u5353},
    {0x539f,273,0x10a274ccu},
    {0x53d1,342,0x10a00b62u},
    {0x53d6,329,0x10a1655cu},
    {0x53ef,138,0x10a0cfe1u},
    {0x56de,108,0x10a07818u},
    {0x56fe,288,0x10a1e849u},
    {0x5716,222,0x109b77b3u},
    {0x5728,191,0x10a285c0u},
    {0x5931,258,0x10a1955eu},
    {0x5b89,263,0x109f6cfdu},
    {0x5b8c,247,0x10a1ecbcu},
    {0x5c0b,343,0x109abfaeu},
    {0x5df2,154,0x10a25500u},
    {0x5f00,169,0x10a0cb93u},
    {0x6210,345,0x109fbd0cu},
    {0x624b,181,0x10a1a68fu},
    {0x627e,380,0x10a291d7u},
    {0x63a5,416,0x10a0a619u},
    {0x6536,292,0x10a1a56bu},
    {0x6557,329,0x10b96247u},
    {0x65ad,335,0x10a004a5u},
    {0x65b7,680,0x109c8593u},
    {0x65e0,204,0x10a1fde4u},
    {0x6709,213,0x10a26becu},
    {0x672a,190,0x10a1f7cdu},
    {0x673a,249,0x10a07eaau},
    {0x67e5,224,0x109fafedu},
    {0x6a5f,536,0x10b804d8u},
    {0x6b63,104,0x10a29f75u},
    {0x6c92,405,0x10993d87u},
    {0x6ca1,365,0x10a10f5fu},
    {0x6cd5,284,0x10a00cb8u},
    {0x6d88,313,0x10a21d7au},
    {0x7121,354,0x10b9ae38u},
    {0x7167,327,0x10a29353u},
    {0x7247,132,0x10a141ddu},
    {0x7528,199,0x10a26878u},
    {0x7684,272,0x109feb0cu},
    {0x76f4,187,0x10a2a353u},
    {0x786e,391,0x10a16c81u},
    {0x78ba,333,0x10b7e6edu},
    {0x7dda,445,0x10b8e6f4u},
    {0x7ebf,463,0x10a211b6u},
    {0x80fd,459,0x10a12eecu},
    {0x8a8d,436,0x10b95632u},
    {0x8acb,461,0x109c0223u},
    {0x8ba4,221,0x10a174ceu},
    {0x8bf7,309,0x10a1611bu},
    {0x8d25,335,0x109f73eau},
    {0x8f38,566,0x109c3d2au},
    {0x8f93,477,0x10a1ac36u},
    {0x8fd4,380,0x10a0116du},
    {0x8fde,320,0x10a0ec2cu},
    {0x9001,368,0x10a1bca2u},
    {0x9009,379,0x10a238f8u},
    {0x9023,338,0x10b9daf2u},
    {0x9078,584,0x109c4198u},
};
static const unsigned short font_labels[]={
    SETUP_TITLE,TITLE,SCANNING,LINKING,WAITING,SENDING,RESTORING,OK,CANCELLED,NO_PHONE,NO_JPEG,
    RADIO_ERROR,BLE_ERROR,GROUP_ERROR,TRANSFER_ERROR,NO_CONFIRMATION,CANCEL,BACK,CHOOSE
};
static const struct z72_menu_font font={
    glyphs,sizeof(glyphs)/sizeof(*glyphs),font_labels,sizeof(font_labels)/sizeof(*font_labels)
};
static const struct z72_menu_resources resources={
    .bind=bind,.dynamic=&dynamic
};
static const struct z72_feature_setup setup={
    .group=Z72_SETUP_GROUP,.label_count=LABELS,.label=label,.open=open_setup,
    .value=setup_value,.bind_page=bind_setup,.menu_font=&font
};
static void collect(struct z72_diagnostic_log *log)
{
    mta_sender_diagnostics(log);
    z72_diagnostics_u32(log,"menu_phase",__atomic_load_n(&displayed_phase,__ATOMIC_ACQUIRE));
    z72_diagnostics_u32(log,"menu_timer_callbacks",__atomic_load_n(&timer_callbacks,__ATOMIC_RELAXED));
}

static const struct z72_diagnostics_source diagnostics={.section="android_mta_send",.collect=collect};

__attribute__((visibility("hidden"))) const struct z72_feature z72_android_mta_send={
    .setup=&setup,.playback=&z72_photo_grid_catalog,.playback_i=&playback_i,
    .resources=&resources,.menu_input=&input,.diagnostics=&diagnostics,
    .holds_wifi=mta_sender_holds_wifi
};
