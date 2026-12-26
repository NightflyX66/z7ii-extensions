/* SPDX-License-Identifier: MIT */
#include "pixel_shift.h"
#include "menu_font.h"
#include "photo_menu.h"
#include "setup_switch.h"
#include "menu_glyphs.h"
#include "value_images.h"
#include "value_pictures.h"
#include "../pixel_merge/entry.h"

typedef z72_u32 u32;
#define WORD PIXEL_WORD
#define CALL PIXEL_CALL

enum { ROOT, MODE, COUNT, DELAY, GAP, CALIBRATION, X_STEP, Y_STEP, VIEW_COUNT };
enum { ROW_ID=0x34a0u, ROW_COUNT=7, ROOT_MERGE_ROW=5 };
enum { COUNT_SLOT=290u, DELAY_SLOT, GAP_SLOT, X_SLOT, Y_SLOT };
static const struct {
    u32 layout,title,count,labels[ROW_COUNT];
} pages[VIEW_COUNT]={
    {0,PIXEL_TITLE,ROOT_MERGE_ROW+1,{PIXEL_MODE_TITLE,PIXEL_COUNT_TITLE,PIXEL_DELAY_TITLE,PIXEL_GAP_TITLE,PIXEL_CAL_TITLE}},
    {0x1187c510u,PIXEL_MODE_TITLE,3,{PIXEL_REPEAT_TEXT,PIXEL_ONE_TEXT,PIXEL_OFF_TEXT}},
    {0x1187c530u,PIXEL_COUNT_TITLE,4,{PIXEL_4_TEXT,PIXEL_8_TEXT,PIXEL_16_TEXT,PIXEL_32_TEXT}},
    {0x1187c550u,PIXEL_DELAY_TITLE,6,{PIXEL_OFF_TEXT,PIXEL_1S,PIXEL_2S,PIXEL_3S,PIXEL_5S,PIXEL_10S}},
    {0x1187c560u,PIXEL_GAP_TITLE,7,{PIXEL_0S,PIXEL_1S,PIXEL_2S,PIXEL_3S,PIXEL_5S,PIXEL_10S,PIXEL_OFF_TEXT}},
    {0,PIXEL_CAL_TITLE,4,{PIXEL_X_TITLE,PIXEL_Y_TITLE,PIXEL_CAL_START_TEXT,PIXEL_CAL_RESET_TEXT}},
    {0x1187c560u,PIXEL_X_TITLE,PIXEL_STEP_CHOICES,{0}},
    {0x1187c560u,PIXEL_Y_TITLE,PIXEL_STEP_CHOICES,{0}}
};
static struct {
    u32 header[6],title[24],rows[ROW_COUNT][7],maps[ROW_COUNT];
    u32 events[ROW_COUNT][ROTATION_EVENTS][4];
} views[VIEW_COUNT];
static u32 callbacks[5],root_layout[4],cal_layout[4];
static u32 view,root_row,cal_row,text_base,displayed_mode;
static z72_open_setup_choice open_page;

u32 pixel_text_id(unsigned label) { return text_base+label; }

static u32 status(void) { return pixel_setting(PIXEL_MODE)==PIXEL_OFF ? 0xd1u : 0xd2u; }

static u32 row_id(u32 page,u32 row) { return ROW_ID+page*8+row; }

/* Nikon's picture, or one composed from its letters; else the text slot. */
static void text_status(u32 *row,u32 slot,u32 image,const char *text)
{
    if (image) {
        z72_value_image(row,image);
        return;
    }
    if (!WORD(0xb20287b8u+12u*slot)) {
        row[4]=0x1001u;
        row[5]=0xd7u;
        return;
    }
    CALL(0x10636a07u,void,const char *,u32,u32)(text,slot,2);
    row[4]=0x1009u; /* Native right-column text widget. */
    row[5]=slot;
}

static void refresh_page(u32 page)
{
    if (page==ROOT) {
        static const char *const counts[]={"4","8","16","32"};
        const u32 count_images[]={z72_value_digit(4),z72_value_digit(8),
                                  Z72_VALUE_16,z72_value_picture_id(Z72_PICTURE_32)};
        static const char *const times[]={"0 s","1 s","2 s","3 s","5 s","10 s","OFF"};
        const u32 time_images[]={
            z72_value_picture_id(Z72_PICTURE_0S),Z72_VALUE_1S,Z72_VALUE_2S,Z72_VALUE_3S,Z72_VALUE_5S,Z72_VALUE_10S,Z72_VALUE_OFF
        };
        u32 count=pixel_setting(PIXEL_COUNT),delay=pixel_setting(PIXEL_DELAY),gap=pixel_setting(PIXEL_GAP);
        views[ROOT].rows[0][5]=status();
        text_status(views[ROOT].rows[1],COUNT_SLOT,count_images[count],counts[count]);
        text_status(views[ROOT].rows[2],DELAY_SLOT,delay ? time_images[delay] : Z72_VALUE_OFF,times[delay]);
        text_status(views[ROOT].rows[3],GAP_SLOT,time_images[gap],times[gap]);
    } else if (page==CALIBRATION) {
        static const char *const steps[]={"6","7","8","9","10","11","12","13","14"};
        const u32 step_images[]={z72_value_digit(6),z72_value_digit(7),z72_value_digit(8),z72_value_digit(9),Z72_VALUE_10,
            z72_value_picture_id(Z72_PICTURE_11),z72_value_picture_id(Z72_PICTURE_12),Z72_VALUE_13,
            z72_value_picture_id(Z72_PICTURE_14)};
        unsigned result=pixel_calibration_status();
        u32 x=PIXEL_X_MIN-6u+pixel_setting(PIXEL_X),y=PIXEL_Y_MIN-6u+pixel_setting(PIXEL_Y);
        views[CALIBRATION].title[0]=pixel_text_id(result ? PIXEL_CAL_ARMED_TEXT+result-1u : PIXEL_CAL_TITLE);
        text_status(views[CALIBRATION].rows[0],X_SLOT,step_images[x],steps[x]);
        text_status(views[CALIBRATION].rows[1],Y_SLOT,step_images[y],steps[y]);
    }
}

void pixel_refresh_menu(void)
{
    u32 mode=pixel_setting(PIXEL_MODE),previous=displayed_mode;
    if (mode==previous) return;
    displayed_mode=mode;
    z72_photo_menu_refresh_status(&pixel_shift_menu);
    views[ROOT].rows[0][5]=status();
    u32 header=WORD(ROTATION_PAGE+0x28);
    if (header==(u32)views[ROOT].header) {
        setup_set_row_status(ROTATION_PAGE,&views[ROOT].rows[0][5],0,status());
    } else if (header==(u32)views[MODE].header && WORD(ROTATION_PAGE+0x24)) {
        CALL(0x1063ac0du,void,u32,u32,u32)(ROTATION_PAGE,row_id(MODE,PIXEL_REPEAT-previous),0);
        CALL(0x1063ac0du,void,u32,u32,u32)(ROTATION_PAGE,row_id(MODE,PIXEL_REPEAT-mode),1);
    }
}

static void page_init(const u32 *page)
{
    u32 row;
    switch (view) {
    case ROOT: row=root_row; break;
    case MODE: row=PIXEL_REPEAT-pixel_setting(PIXEL_MODE); break;
    case CALIBRATION: row=cal_row; break;
    case X_STEP: row=pixel_setting(PIXEL_X); break;
    case Y_STEP: row=pixel_setting(PIXEL_Y); break;
    default: row=pixel_setting(view-MODE); break;
    }
    u32 id=row_id(view,row);
    if (CALL(0x1063bf77u,u32,void)()!=1)
        CALL(0x10638983u,void,const u32 *,u32)(page,id);
    if (view!=ROOT && view!=CALIBRATION)
        CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,id,1);
}

static u32 show(u32 next)
{
    u32 previous=view;
    refresh_page(next);
    view=next;
    u32 result=z72_setup_menu_show_child(views[previous].header,views[next].header,callbacks);
    if (result) view=previous;
    return result;
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    view=root_row=cal_row=0;
    refresh_page(ROOT);
    return open_page(views[ROOT].header,callbacks);
}

static u32 back(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    return show(view>=X_STEP ? CALIBRATION : ROOT);
}

static u32 pick(u32 row)
{
    if (row>=pages[view].count) return 1;
    if (view==ROOT) {
        root_row=row;
        if (row==ROOT_MERGE_ROW) return z72_pixel_merge_open(views[ROOT].header,callbacks);
        return show(MODE+row);
    }
    if (view==CALIBRATION) {
        cal_row=row;
        if (row<2) return show(X_STEP+row);
        return pixel_calibration_select(row==2) ? show(CALIBRATION) : 1;
    }
    u32 field=view>=X_STEP ? PIXEL_X+view-X_STEP : view-MODE;
    u32 value=view==MODE ? PIXEL_REPEAT-row : row;
    u32 previous=pixel_setting(field);
    if (view==MODE && value!=PIXEL_OFF && !pixel_start_tasks()) return 1;
    if (view!=MODE && pixel_running()) return 1;
    if (!pixel_save_setting(field,value)) return 1;
    if (field==PIXEL_COUNT && value!=previous) pixel_calibration_cancel();
    pixel_refresh_menu();
    return show(view>=X_STEP ? CALIBRATION : ROOT);
}

#define PICK(row) static u32 pick_##row(u32 a,u32 b,u32 c,u32 d) \
    { (void)a;(void)b;(void)c;(void)d; return pick(row); }
PICK(0) PICK(1) PICK(2) PICK(3) PICK(4) PICK(5) PICK(6)
#undef PICK

static struct z72_menu_page bind_page(u32 text,z72_open_setup_choice opener)
{
    const u32 *setup=(const u32 *)Z72_SETUP_MENU,*choice=(const u32 *)0xb18545fcu;
    const u32 *events=(const u32 *)WORD(choice[4]);
    const z72_menu_callback actions[]={pick_0,pick_1,pick_2,pick_3,pick_4,pick_5,pick_6};
    void *(*copy)(void *,const void *,u32)=(void *)0x10360facu;
    text_base=text;
    open_page=opener;
    copy(root_layout,(const void *)setup[1],sizeof(root_layout));
    copy(cal_layout,root_layout,sizeof(cal_layout));
    root_layout[0]=pages[ROOT].count;
    cal_layout[0]=pages[CALIBRATION].count;
    for (u32 i=0;i<VIEW_COUNT;++i) {
        int list=i==ROOT || i==CALIBRATION;
        const u32 *stock=list ? setup : choice;
        u32 *header=views[i].header,*title=views[i].title,count=pages[i].count;
        copy(header,stock,sizeof(views[i].header));
        copy(title,(const void *)choice[2],sizeof(views[i].title));
        if (count==ROW_COUNT) header[0]=setup[0]; /* The stock seven-row geometry. */
        header[1]=i==ROOT ? (u32)root_layout : i==CALIBRATION ? (u32)cal_layout : pages[i].layout;
        title[0]=pixel_text_id(pages[i].title);
        title[1]=1;
        header[2]=(u32)title;
        header[3]=(u32)views[i].rows;
        header[4]=(u32)views[i].maps;
        header[5]=(count<<16)|count;
        for (u32 row=0;row<count;++row) {
            u32 *item=views[i].rows[row];
            copy(item,(const void *)stock[3],sizeof(views[i].rows[row]));
            u32 label=i>=X_STEP ? PIXEL_STEP_6+row+(i==X_STEP ? PIXEL_X_MIN : PIXEL_Y_MIN)-6u :
                pages[i].labels[row];
            item[0]=i==ROOT && row==ROOT_MERGE_ROW ? z72_pixel_merge_label() : pixel_text_id(label);
            item[1]=item[2]=0xffffu;
            item[3]=0;
            item[4]=list ? 0x1001u : 0x1000u;
            item[5]=list ? 0xd7u : 0xffffu;
            item[6]=row_id(i,row);
            copy(views[i].events[row],events,sizeof(views[i].events[row]));
            views[i].maps[row]=(u32)views[i].events[row];
            for (u32 n=0;n<ROTATION_EVENTS;++n) {
                u32 *event=views[i].events[row][n];
                if (event[0]==0x257 || event[0]==0x25c || event[0]==0x27d || event[0]==0x252) {
                    event[1]=(u32)actions[row]; event[2]=0; event[3]=0x430;
                } else if (event[0]==0x256 || event[0]==0x271 || event[0]==0x2cf || event[0]==0x27f) {
                    event[1]=i ? (u32)back : 0; event[2]=0; event[3]=i ? 0x430 : 0x431;
                }
            }
        }
    }
    for (u32 i=1;i<5;++i) callbacks[i]=WORD(0x10969c14u+i*4u);
    callbacks[0]=(u32)page_init;
    return (struct z72_menu_page){views[ROOT].header,callbacks};
}

/* Help text for the ? key, with Nikon-style explicit line breaks. */
static const unsigned short *const help_text[][1]={
    {
        u"Take a series of NEF (RAW) pictures\n"
        u"while the image sensor moves between\n"
        u"shots, then merge them into one\n"
        u"picture with more detail. Suited to\n"
        u"still subjects such as landscapes and\n"
        u"buildings.\n"
        u"Mount the camera on a tripod and use\n"
        u"FX image area and L size NEF (RAW).\n"
        u"Choose a mode, number of shots, start\n"
        u"delay and shot interval, then press\n"
        u"the shutter-release button all the\n"
        u"way once.\n"
        u"On (continuous): shoot series until\n"
        u"Off is chosen.\n"
        u"On (single set): end after one\n"
        u"series.\n"
        u"Subject movement or changing light\n"
        u"spoils the result. Merge the series\n"
        u"with In-camera merge or in NX Studio.",
    },
    {
        u"在拍摄之间移动图像传感器，连续\n"
        u"拍摄一组NEF(RAW)照片，然后合成\n"
        u"为一张细节更多的照片。适用于风\n"
        u"景和建筑等静止的主体。\n"
        u"请固定照相机，使用FX图像区域和\n"
        u"L尺寸NEF(RAW)。选择模式、拍摄\n"
        u"张数、开始拍摄延迟和拍摄间隔，\n"
        u"然后完全按下一次快门释放按钮。\n"
        u"开启(连续)：持续拍摄，直到选择\n"
        u"关闭。\n"
        u"开启(单组)：拍摄一组后结束。\n"
        u"主体移动或光线变化会影响效果。\n"
        u"可使用机内合成或在NX Studio中\n"
        u"合成。",
    },
    {
        u"在拍攝之間移動影像感應器，連續\n"
        u"拍攝一組NEF(RAW)照片，然後合成\n"
        u"為一張細節更多的照片。適用於風\n"
        u"景等靜止的主體。\n"
        u"請固定相機，使用FX影像區域和L\n"
        u"尺寸NEF(RAW)。選擇模式、拍攝張\n"
        u"數、開始拍攝延遲和拍攝間隔，然\n"
        u"後完全按下一次快門。\n"
        u"開啟(連續)：持續拍攝，直到選擇\n"
        u"關閉。\n"
        u"開啟(單組)：拍攝一組後結束。\n"
        u"主體移動或光線變化會影響效果。\n"
        u"可使用機內合成或在NX Studio中\n"
        u"合成。",
    },
};

#define STEP_LABELS u"6",u"7",u"8",u"9",u"10",u"11",u"12",u"13",u"14"
static const unsigned short *label(u32 language,u32 index)
{
    static const unsigned short *const labels[][PIXEL_LABEL_COUNT]={
        {
            u"Pixel shift shooting",u"Pixel shift mode",u"Number of shots",u"Start delay",u"Shot interval",
            u"On (continuous)",u"On (single set)",u"Off",u"4 shots",u"8 shots",u"16 shots",u"32 shots",
            u"0 s",u"1 s",u"2 s",u"3 s",u"5 s",u"10 s",
            u"Shift calibration",u"X half-step",u"Y half-step",STEP_LABELS,
            u"Calibrate current shot count",u"Disable current calibration",u"Exit menu and press shutter",
            u"Calibrating…",u"Grid calibration saved",u"Calibration capture failed",u"RAW alignment unreliable",
            u"Grid did not converge",u"Calibration save failed",u"Calibration disabled",u"Calibration canceled",
            u"Calibration CSV failed",u"Grid saved, CSV failed",u"Restore settings failed",
            u"Not started: camera busy",u"Shot #: camera busy",u"Shot #: sensor error",u"Shot #: not saved",
            u"Saved, photos not grouped",
            u"Preparing calibration",u"Cal. 1/4 Shooting",u"Cal. 1/4 Analyzing",u"Cal. 2/4 Shooting",
            u"Cal. 2/4 Analyzing",u"Cal. 3/4 Shooting",u"Cal. 3/4 Analyzing",u"Cal. 4/4 Shooting",
            u"Cal. 4/4 Analyzing",u"Saving calibration log"
        },
        {
            u"像素变化拍摄",u"像素变化拍摄模式",u"拍摄张数",u"开始拍摄延迟",u"拍摄间隔",
            u"开启（连续）",u"开启（单组）",u"关闭",u"4 张",u"8 张",u"16 张",u"32 张",
            u"0 秒",u"1 秒",u"2 秒",u"3 秒",u"5 秒",u"10 秒",
            u"位移标定",u"X 半格位移",u"Y 半格位移",STEP_LABELS,
            u"自动标定当前张数",u"停用当前张数标定",u"请回到取景并按快门",
            u"正在标定…",u"网格标定已保存",u"标定拍摄失败",u"RAW 配准可信度不足",
            u"多轮标定未通过",u"标定保存失败",u"已停用当前张数标定",u"标定已取消",
            u"标定 CSV 写入失败",u"标定已保存，CSV 写入失败",u"拍摄设置恢复失败",
            u"未开始拍摄：照相机未准备完成",u"第 # 张：照相机未准备完成",u"第 # 张：传感器未就位",u"第 # 张：未能保存",
            u"照片已保存，但未能编组",
            u"准备自动标定",u"标定 1/4 拍摄中",u"标定 1/4 分析中",u"标定 2/4 拍摄中",
            u"标定 2/4 分析中",u"标定 3/4 拍摄中",u"标定 3/4 分析中",u"标定 4/4 拍摄中",
            u"标定 4/4 分析中",u"正在写入标定记录"
        },
        {
            u"像素變化拍攝",u"像素變化拍攝模式",u"拍攝張數",u"開始拍攝延遲",u"拍攝間隔",
            u"開啟（連續）",u"開啟（單組）",u"關閉",u"4 張",u"8 張",u"16 張",u"32 張",
            u"0 秒",u"1 秒",u"2 秒",u"3 秒",u"5 秒",u"10 秒",
            u"位移標定",u"X 半格位移",u"Y 半格位移",STEP_LABELS,
            u"自動標定目前張數",u"停用目前張數標定",u"請回到取景並按快門",
            u"正在標定…",u"網格標定已儲存",u"標定拍攝失敗",u"RAW 配準可信度不足",
            u"多輪標定未通過",u"標定儲存失敗",u"已停用目前張數標定",u"標定已取消",
            u"標定 CSV 寫入失敗",u"標定已儲存，CSV 寫入失敗",u"拍攝設定恢復失敗",
            u"未開始拍攝：相機未準備完成",u"第 # 張：相機未準備完成",u"第 # 張：感應器未就位",u"第 # 張：未能儲存",
            u"相片已儲存，但未能編組",
            u"準備自動標定",u"標定 1/4 拍攝中",u"標定 1/4 分析中",u"標定 2/4 拍攝中",
            u"標定 2/4 分析中",u"標定 3/4 拍攝中",u"標定 3/4 分析中",u"標定 4/4 拍攝中",
            u"標定 4/4 分析中",u"正在寫入標定記錄"
        }
    };
    if (index==PIXEL_LABEL_COUNT) return help_text[language][0];
    return labels[language][index];
}

const unsigned short *pixel_label(u32 translation,unsigned index) { return label(translation,index); }

static const unsigned short font_labels[]={
    PIXEL_Y_TITLE,PIXEL_CAL_RUNNING_TEXT,PIXEL_CAL_FIT_TEXT,
    PIXEL_HUD_ANALYZE,PIXEL_HUD_ANALYZE+2,PIXEL_HUD_ANALYZE+4,PIXEL_HUD_ANALYZE+6
};
static const struct z72_menu_font font={
    glyphs,sizeof(glyphs)/sizeof(*glyphs),font_labels,sizeof(font_labels)/sizeof(*font_labels)
};

const struct z72_feature_setup pixel_shift_menu={
    .group=Z72_PHOTO_GROUP,.label_count=PIXEL_LABEL_COUNT+1,.label=label,.open=open,.value=status,
    .bind_page=bind_page,.menu_font=&font,.help=PIXEL_LABEL_COUNT
};
