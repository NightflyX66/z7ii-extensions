/* SPDX-License-Identifier: MIT */
#include "entry.h"
#include "feature_labels.h"
#include "features.h"
#include "gallery.h"
#include "menu_font.h"
#include "menu_input.h"
#include "pixel_merge.h"
#include "setup_switch.h"

enum {
    MERGE_MENU_GROUPS, MERGE_MENU_FORMAT, MERGE_MENU_PROGRESS, MERGE_MENU_PAGES,
    MERGE_MENU_CANVAS=0x2ef0, MERGE_MENU_LABEL=0x2ef1, MERGE_MENU_STATUS=0x2ef7,
    MERGE_MENU_PREV=0x2ef8, MERGE_MENU_NEXT=0x2ef9, MERGE_MENU_PERCENT=0x2efa,
    MERGE_MENU_ROW=0x2efb, MERGE_MENU_CANCEL=0x2eff,
    MERGE_MENU_FORMAT_ROWS=MERGE_FORMAT_END-MERGE_TIFF,
    MERGE_MENU_EVENTS=16, MERGE_TEXT_UNITS=16,
    MERGE_CANCEL_X=132, MERGE_CANCEL_Y=318, MERGE_CANCEL_W=504, MERGE_CANCEL_H=52
};

enum merge_label {
    MERGE_TITLE, MERGE_SCAN, MERGE_NO_GROUPS, MERGE_FORMAT_TITLE,
    MERGE_TIF_LABEL, MERGE_NEFX_LABEL, MERGE_NEFX_UNAVAILABLE, MERGE_READ,
    MERGE_ALIGN, MERGE_RENDER, MERGE_SAVE, MERGE_CANCELLING,
    MERGE_SAVED, MERGE_NO_CA, MERGE_FAILED, MERGE_CANCELLED_LABEL,
    MERGE_PREVIOUS, MERGE_NEXT, MERGE_BLANK, MERGE_JPEG_LABEL,
    MERGE_DNG_LABEL, MERGE_CANCEL, MERGE_DNG_FAST_LABEL, MERGE_DNG_ADAPTIVE_LABEL,
    MERGE_NOT_ALIGNED, MERGE_SAVED_PARTIAL,
    MERGE_NO_MEMORY, MERGE_CARD_READ, MERGE_SERIES_DIFFER, MERGE_SAVED_DISPLACED,
    MERGE_LABEL_COUNT,
    MERGE_HELP=MERGE_LABEL_COUNT /* One help page per output format, in menu row order. */
};

static unsigned first_label;
static struct merge_gallery gallery;
static struct z72_menu_page parent;
static struct {
    z72_u32 header[6],title[13][8],rows[MERGE_MENU_FORMAT_ROWS][7],maps[MERGE_MENU_FORMAT_ROWS];
    z72_u32 events[MERGE_MENU_FORMAT_ROWS][MERGE_MENU_EVENTS][4];
} merge_menus[MERGE_MENU_PAGES];
static z72_u32 merge_menu_callbacks[5],merge_menu_view,merge_menu_seen,merge_menu_focus;
static z72_u32 merge_menu_refresh_pending;
static unsigned selected_group;

#define LOAD(value) __atomic_load_n(&(value),__ATOMIC_ACQUIRE)
#define STORE(value,next) __atomic_store_n(&(value),(next),__ATOMIC_RELEASE)

static unsigned text(unsigned label) { return first_label+label; }

z72_u32 z72_pixel_merge_label(void) { return text(MERGE_TITLE); }

/* Help for the ? key on the output formats, with Nikon-style explicit line breaks. */
static const unsigned short *const help_text[][MERGE_MENU_FORMAT_ROWS]={
    {
        u"Saves a 16-bit TIFF picture that\n"
        u"most photo editors can open.\n"
        u"The recorded white balance is\n"
        u"applied. Lateral color aberration\n"
        u"is corrected when lens data is\n"
        u"available.\n"
        u"Choose it to edit the picture\n"
        u"without a raw converter.",
        u"Saves a NEFX file, the format NX\n"
        u"Studio uses for merged pictures.\n"
        u"Develop it in NX Studio like a\n"
        u"NEF (RAW) picture and export it\n"
        u"from there.\n"
        u"Requires 14-bit uncompressed NEF\n"
        u"(RAW) pictures.",
        u"Saves a full-size 8-bit JPEG in\n"
        u"sRGB, ready to view or share.\n"
        u"It has the smallest file size and\n"
        u"leaves the least room for later\n"
        u"editing.",
        u"Saves a 16-bit linear DNG for raw\n"
        u"converters that support DNG.\n"
        u"White balance can be changed\n"
        u"later.\n"
        u"Each shot is placed at its planned\n"
        u"sensor position. Use a tripod and\n"
        u"a still subject.",
        u"Saves a linear DNG. The position of\n"
        u"each shot is measured in the\n"
        u"picture, so small camera movement\n"
        u"between shots is corrected.\n"
        u"Shots that cannot be aligned are\n"
        u"left out.\n"
        u"Subject movement is not corrected.\n"
        u"Merging takes longer than with DNG.",
        u"Saves a linear DNG. Shots are\n"
        u"aligned area by area and areas\n"
        u"where the subject moved are\n"
        u"detected to reduce double edges.\n"
        u"Try it when leaves, water or people\n"
        u"moved during the series.\n"
        u"This is the slowest format: merging\n"
        u"can take several minutes.",
    },
    {
        u"保存为16位TIFF照片，大多数图像\n"
        u"编辑软件均可打开。\n"
        u"已应用拍摄时的白平衡。有可用的\n"
        u"镜头数据时，将校正色差。\n"
        u"适用于不使用RAW处理软件进行编\n"
        u"辑的情况。",
        u"保存为NEFX文件，即NX Studio用\n"
        u"于合成照片的格式。\n"
        u"可在NX Studio中进行调整和导出，\n"
        u"方法与NEF(RAW)照片相同。\n"
        u"需要14位未压缩的NEF(RAW)照片。",
        u"保存为全尺寸8位sRGB JPEG照片，\n"
        u"可直接查看或共享。\n"
        u"文件大小最小，但以后可编辑的范\n"
        u"围也最小。",
        u"保存为16位线性DNG文件，适用于\n"
        u"支持DNG的RAW处理软件。\n"
        u"以后仍可更改白平衡。\n"
        u"每张照片均按预定的传感器位置合\n"
        u"成。请固定照相机，拍摄静止的主\n"
        u"体。",
        u"保存为线性DNG文件。根据图像测量\n"
        u"每张照片的位置，可校正拍摄之间\n"
        u"照相机的轻微移动。\n"
        u"无法对齐的照片不会用于合成。\n"
        u"无法校正主体的移动。\n"
        u"所需时间比DNG长。",
        u"保存为线性DNG文件。分区域对齐照\n"
        u"片，并检测主体移动的区域，以减\n"
        u"少重影。\n"
        u"适用于拍摄期间水面或人物有移动\n"
        u"的情况。\n"
        u"这是最慢的格式，合成可能需要数\n"
        u"分钟。",
    },
    {
        u"儲存為16位元TIFF相片，大多數影\n"
        u"像編輯軟體均可開啟。\n"
        u"已套用拍攝時的白平衡。有可用的\n"
        u"鏡頭資料時，將校正色差。\n"
        u"適用於不使用RAW處理軟體進行編\n"
        u"輯的情況。",
        u"儲存為NEFX檔案，即NX Studio用\n"
        u"於合成相片的格式。\n"
        u"可在NX Studio中進行調整和輸出，\n"
        u"方法與NEF(RAW)相片相同。\n"
        u"需要14位元未壓縮的NEF(RAW)相\n"
        u"片。",
        u"儲存為全尺寸8位元sRGB JPEG相\n"
        u"片，可直接檢視或分享。\n"
        u"檔案大小最小，但以後可編輯的範\n"
        u"圍也最小。",
        u"儲存為16位元線性DNG檔案，適用\n"
        u"於支援DNG的RAW處理軟體。\n"
        u"以後仍可變更白平衡。\n"
        u"每張相片均按預定的感應器位置合\n"
        u"成。請固定相機並拍攝靜止的主體。",
        u"儲存為線性DNG檔案。根據影像測量\n"
        u"每張相片的位置，可校正拍攝之間\n"
        u"相機的輕微移動。\n"
        u"無法對位的相片不會用於合成。\n"
        u"無法校正主體的移動。\n"
        u"所需時間比DNG長。",
        u"儲存為線性DNG檔案。分區域對位相\n"
        u"片，並偵測主體移動的區域，以減\n"
        u"少重影。\n"
        u"適用於拍攝期間水面或人物有移動\n"
        u"的情況。\n"
        u"這是最慢的格式，合成可能需要數\n"
        u"分鐘。",
    }
};

static const unsigned short *label(z72_u32 language,z72_u32 index)
{
    static const unsigned short *const labels[][MERGE_LABEL_COUNT]={
        {
            u"In-camera merge",u"Reading photo sets",u"No complete photo sets",u"Output format",
            u"TIF",u"NEFX",u"NEFX needs uncompressed",u"Checking originals",
            u"Aligning frames",u"Merging and writing",u"Saving file",u"Cancelling",
            u"Saved to memory card",u"Saved without lens CA",u"Merge failed",u"Cancelled",
            u"Previous page",u"Next page",u"",u"JPEG",
            u"DNG",u"Cancel",
            u"DNG advanced: fast",u"DNG advanced: adaptive",
            u"Frames not aligned, not saved",u"Saved, not all frames aligned",
            u"Not enough memory",u"Memory card read error",u"Shooting settings differ",
            u"Saved, some frames misplaced",
        },
        {
            u"机内合成",u"正在读取照片组",u"没有完整的照片组",u"输出格式",
            u"TIF",u"NEFX",u"NEFX 需要未压缩原片",u"正在检查原片",
            u"正在对齐照片",u"正在合成和写卡",u"正在保存文件",u"正在取消",
            u"已保存到存储卡",u"已保存，未校正镜头色差",u"合成失败",u"已取消",
            u"上一页",u"下一页",u"",u"JPEG",
            u"DNG",u"取消",
            u"DNG advanced: fast",u"DNG advanced: adaptive",
            u"照片未对齐，未保存",u"已保存，有照片未对齐",
            u"内存不足",u"存储卡读取错误",u"照片拍摄设定不同",
            u"已保存，部分照片位置有误",
        },
        {
            u"機內合成",u"正在讀取相片組",u"沒有完整的相片組",u"輸出格式",
            u"TIF",u"NEFX",u"NEFX 需要未壓縮原始檔",u"正在檢查原始檔",
            u"相片對位中",u"正在合成和寫卡",u"正在儲存檔案",u"正在取消",
            u"已儲存到記憶卡",u"已儲存，未校正鏡頭色差",u"合成失敗",u"已取消",
            u"上一頁",u"下一頁",u"",u"JPEG",
            u"DNG",u"取消",
            u"DNG advanced: fast",u"DNG advanced: adaptive",
            u"相片未對位，未儲存",u"已儲存，有相片未對位",
            u"記憶體不足",u"記憶卡讀取錯誤",u"相片拍攝設定不同",
            u"已儲存，部分相片位置有誤",
        }
    };
    return index<MERGE_HELP ? labels[language][index] : help_text[language][index-MERGE_HELP];
}

static void bind_labels(z72_u32 first,z72_u32 icon)
{
    (void)icon;
    first_label=first;
}

static struct z72_menu_dynamic_text dynamic_text={.rows=MERGE_GALLERY_TILES,.units=MERGE_TEXT_UNITS};

const struct z72_menu_resources pixel_merge_resources={
    .labels=MERGE_HELP+MERGE_MENU_FORMAT_ROWS,.label=label,.bind=bind_labels,.dynamic=&dynamic_text,.help=MERGE_HELP
};

static int merge_menu_header(z72_u32 header)
{
    for (unsigned i=0;i<MERGE_MENU_PAGES;++i)
        if (header==(z72_u32)merge_menus[i].header) return 1;
    return 0;
}

int merge_menu_current(void)
{
    return BYTE(0xb1824f0cu)-1u<3u && merge_menu_header(WORD(ROTATION_PAGE+0x28));
}

int merge_menu_holds_shutter(void)
{
    return merge_menu_current() && WORD(ROTATION_PAGE+0x28)==(z72_u32)merge_menus[MERGE_MENU_PROGRESS].header;
}

static int merge_menu_active(unsigned view)
{
    return merge_menu_current() && WORD(ROTATION_PAGE+0x28)==(z72_u32)merge_menus[view].header &&
        CALL(0x1063c2b3u,z72_u32,void)()==ROTATION_PAGE;
}

static z72_u32 merge_menu_xy(unsigned x,unsigned y) { return x|(y<<16); }

static void merge_menu_fill(unsigned x,unsigned y,unsigned w,unsigned h,z72_u32 color,z72_u32 origin)
{
    z72_u32 rect[]={merge_menu_xy(x,y),merge_menu_xy(x+w,y+h)},paint[]={2,color};
    CALL(0x1074c3cdu,void,const z72_u32 *,const z72_u32 *,const z72_u32 *,z72_u32)(
        rect,&origin,paint,0);
}

static void merge_menu_thumbnail(const unsigned char *pixels,unsigned x,unsigned y)
{
    z72_u32 image[23];
    CALL(0x10361035u,void,void *,z72_u32)(image,sizeof(image));
    image[1]=1;
    image[2]=(z72_u32)pixels;
    image[5]=merge_menu_xy(MERGE_THUMB_W,MERGE_THUMB_H);
    image[6]=merge_menu_xy(x,y);
    image[7]=merge_menu_xy(x+160,y+120);
    image[16]=360;
    image[19]=MERGE_THUMB_W;
    image[20]=MERGE_THUMB_H;
    CALL(0x10739985u,void,void)();
    CALL(0x105aa2dbu,void,const z72_u32 *)(image);
    CALL(0x105a8b47u,void,void)();
    CALL(0x10739989u,void,void)();
}

static int merge_menu_cancellable(const struct merge_status *state)
{
    return !state->cancel && (state->state==MERGE_WRITING || state->state==MERGE_STARTING);
}

static void merge_menu_draw(z72_u32 widget)
{
    CALL(0x10739c3bu,void,z72_u32)(widget);
    if (!WORD(widget+0x44)) return;
    z72_u32 origin=CALL(0x10739c47u,z72_u32,z72_u32)(widget);
    CALL(0x1074c549u,void,const z72_u32 *,const z72_u32 *,z72_u32)(
        (const z72_u32 *)(widget+0x10),&origin,0);
    if (merge_menu_view==MERGE_MENU_PROGRESS) {
        struct merge_status state=merge_get_status();
        unsigned percent=state.percent;
        merge_menu_fill(132,203,504,30,0xa8a8a8ffu,origin);
        merge_menu_fill(134,205,500,26,0x262626ffu,origin);
        if (percent) merge_menu_fill(134,205,5*percent,26,0xf4c95affu,origin);
        if (merge_menu_cancellable(&state)) {
            merge_menu_fill(MERGE_CANCEL_X,MERGE_CANCEL_Y,MERGE_CANCEL_W,MERGE_CANCEL_H,0xf4c95affu,origin);
            merge_menu_fill(MERGE_CANCEL_X+3,MERGE_CANCEL_Y+3,MERGE_CANCEL_W-6,MERGE_CANCEL_H-6,0x000000ffu,origin);
        }
    } else if (merge_get_status().state==MERGE_IDLE) {
        for (unsigned i=0;i<gallery.count;++i) {
            unsigned x=92+i%Z72_PHOTO_GRID_COLUMNS*200,y=88+i/Z72_PHOTO_GRID_COLUMNS*154;
            merge_menu_fill(x,y,184,126,i==merge_menu_focus ? 0xf4c95affu : 0x656565ffu,origin);
            merge_menu_fill(x+2,y+2,180,122,0x222222ffu,origin);
            if (gallery.groups[i].thumbnail)
                merge_menu_thumbnail(gallery.pixels[i],x+12,y+3);
        }
    }
}

static z72_u32 merge_menu_widget(z72_u32 scene,unsigned id)
{
    return scene ? CALL(0x10635cefu,z72_u32,z72_u32,z72_u32)(id,scene) : 0;
}

static void merge_menu_touch_widget(z72_u32 widget,z72_u32 value) { (void)widget; (void)value; }

static void merge_menu_init(const z72_u32 *page)
{
    merge_menu_seen=~0u;
    if (merge_menu_view==MERGE_MENU_FORMAT) {
        z72_u32 id=MERGE_MENU_ROW;
        if (CALL(0x1063bf77u,z72_u32,void)()!=1)
            CALL(0x10638983u,void,const z72_u32 *,z72_u32)(page,id);
        CALL(0x1063ac0du,void,const z72_u32 *,z72_u32,z72_u32)(page,id,1);
        return;
    }
    z72_u32 canvas=merge_menu_widget(page[3],MERGE_MENU_CANVAS);
    if (!canvas || *(const volatile unsigned short *)(canvas+4)!=6 ||
        WORD(canvas+0x4c)!=0x106eefb3u) return;
    CALL(0x1062262fu,void,z72_u32,void (*)(z72_u32,z72_u32))(canvas,merge_menu_touch_widget);
    CALL(0x106232efu,void,z72_u32,z72_u32,z72_u32,z72_u32)(canvas,0x05cb02cbu,0,0);
    *(volatile z72_u32 *)(canvas+0xcc)=0;
    *(volatile z72_u32 *)(canvas+0x4c)=(z72_u32)merge_menu_draw;
}

static int merge_menu_show(unsigned view)
{
    const z72_u32 *previous=(const z72_u32 *)WORD(ROTATION_PAGE+0x28);
    if (previous!=parent.header && !merge_menu_header((z72_u32)previous)) return 0;
    unsigned old_view=merge_menu_view;
    if (view==MERGE_MENU_GROUPS && old_view==MERGE_MENU_PROGRESS) merge_refresh_timers();
    merge_menu_view=view;
    merge_menu_seen=~0u;
    if (!z72_setup_menu_try_child(previous,merge_menus[view].header,merge_menu_callbacks)) return 1;
    merge_menu_view=old_view;
    return 0;
}

static void merge_menu_text(z72_u32 scene,unsigned widget,unsigned text,unsigned kind)
{
    z72_u32 object=merge_menu_widget(scene,widget);
    if (object) {
        CALL(0x106361c9u,void,z72_u32,z72_u32,z72_u32)(object,text,kind);
        CALL(0x1063618bu,void,z72_u32,z72_u32)(object,1);
    }
}

/* Set names and the percentage are resource text. These pages do not draw the native text slots. */
static unsigned merge_menu_text_put(struct z72_menu_text_edit *edit,const char *value)
{
    unsigned short wide[MERGE_TEXT_UNITS+1];
    unsigned length=0;
    for (;length<MERGE_TEXT_UNITS && value[length];++length) wide[length]=(unsigned char)value[length];
    wide[length]=0;
    return z72_menu_text_put(edit,wide);
}

static void merge_menu_redraw(z72_u32 canvas)
{
    CALL(0x1063618bu,void,z72_u32,z72_u32)(canvas,1);
    CALL(0x1063618bu,void,z72_u32,z72_u32)(WORD(canvas+0x48),1);
    CALL(0x1061db49u,void,z72_u32)(ROTATION_PAGE);
    CALL(0x10635a8bu,void,z72_u32,z72_u32,z72_u32)(0x106355a1u,3,7);
}

static void merge_menu_update(void)
{
    unsigned view=merge_menu_view;
    if (!merge_menu_active(view)) {
        STORE(merge_menu_refresh_pending,0);
        merge_set_cancel(1);
        return;
    }
    if (view==MERGE_MENU_FORMAT) return;
    struct merge_status state=merge_get_status();
    if (view==MERGE_MENU_PROGRESS && state.cancel && state.state==MERGE_IDLE) {
        /* A request that came too late leaves a saved file or an error to report. */
        if (state.result==MERGE_CANCELLED) {
            if (!merge_menu_show(MERGE_MENU_GROUPS)) return;
            view=MERGE_MENU_GROUPS;
        }
        merge_set_cancel(0);
        state.cancel=0;
    }
    z72_u32 key=view==MERGE_MENU_GROUPS ? (state.state<<16)|merge_menu_focus :
        (state.state<<16)|(state.cancel<<8)|state.percent;
    if (key==merge_menu_seen || CALL(0x106355a1u,z72_u32,void)()) return;
    z72_u32 scene=WORD(ROTATION_PAGE+0x0c),canvas=merge_menu_widget(scene,MERGE_MENU_CANVAS);
    if (!canvas || WORD(canvas+0x4c)!=(z72_u32)merge_menu_draw) return;
    if (view==MERGE_MENU_PROGRESS && state.state==MERGE_IDLE) merge_refresh_timers();
    unsigned status=MERGE_BLANK;
    struct z72_menu_text_edit edit;
    dynamic_text.latin_style=view==MERGE_MENU_GROUPS ? z72_menu_small_style() : 0;
    z72_menu_text_begin(&edit,&dynamic_text);
    if (view==MERGE_MENU_GROUPS) {
        int scanning=state.state==MERGE_SCANNING || state.state==MERGE_STARTING;
        if (scanning) status=MERGE_SCAN;
        else if (!gallery.count) status=MERGE_NO_GROUPS;
        for (unsigned i=0;i<MERGE_GALLERY_TILES;++i)
            merge_menu_text(scene,MERGE_MENU_LABEL+i,
                            merge_menu_text_put(&edit,!scanning && i<gallery.count ? gallery.groups[i].label : ""),1);
        merge_menu_text(scene,MERGE_MENU_PREV,text(!scanning && gallery.page->previous ?
            MERGE_PREVIOUS : MERGE_BLANK),1);
        merge_menu_text(scene,MERGE_MENU_NEXT,text(!scanning && gallery.count==MERGE_GALLERY_TILES ?
            MERGE_NEXT : MERGE_BLANK),1);
    } else {
        int merging=state.state==MERGE_WRITING || state.state==MERGE_STARTING;
        merge_menu_text(scene,MERGE_MENU_CANCEL,text(merge_menu_cancellable(&state) ? MERGE_CANCEL : MERGE_BLANK),1);
        if (state.cancel) status=MERGE_CANCELLING;
        else if (merging)
            status=state.percent<5 ? MERGE_READ : state.percent<25 ? MERGE_ALIGN :
                state.percent<98 ? MERGE_RENDER : MERGE_SAVE;
        else if (state.result==MERGE_CANCELLED) status=MERGE_CANCELLED_LABEL;
        else if (state.result==MERGE_ALIGN_ERROR) status=MERGE_NOT_ALIGNED;
        else if (state.result==MERGE_MEMORY_ERROR) status=MERGE_NO_MEMORY;
        else if (state.result==MERGE_FILE_ERROR) status=MERGE_CARD_READ;
        else if (state.result==MERGE_SERIES_ERROR) status=MERGE_SERIES_DIFFER;
        else if (state.result) status=MERGE_FAILED;
        else if (state.used<state.frames)
            status=state.ca==MERGE_CA_NOT_USED ? MERGE_SAVED_PARTIAL : MERGE_SAVED_DISPLACED;
        else status=state.ca==MERGE_CA_APPLIED || state.ca==MERGE_CA_NOT_USED ? MERGE_SAVED : MERGE_NO_CA;
        /* After an alignment shortfall the second line shows "used/frames" instead of the
         * percentage (both at most 32). */
        int count=!merging && !state.cancel && (status==MERGE_NOT_ALIGNED ||
            status==MERGE_SAVED_PARTIAL || status==MERGE_SAVED_DISPLACED);
        unsigned first=count ? state.used : state.percent;
        char percentage[8],*end=percentage;
        if (first>=100) *end++=(char)('0'+first/100%10);
        if (first>=10) *end++=(char)('0'+first/10%10);
        *end++=(char)('0'+first%10);
        if (count) {
            *end++='/';
            if (state.frames>=10) *end++=(char)('0'+state.frames/10%10);
            *end++=(char)('0'+state.frames%10);
        } else *end++='%';
        *end=0;
        merge_menu_text(scene,MERGE_MENU_PERCENT,merge_menu_text_put(&edit,percentage),1);
    }
    z72_menu_text_end(&edit);
    merge_menu_text(scene,MERGE_MENU_STATUS,text(status),1);
    merge_menu_seen=key;
    merge_menu_redraw(canvas);
    if (state.state==MERGE_IDLE) STORE(merge_menu_refresh_pending,0);
}

void merge_menu_wake(void)
{
    if (LOAD(merge_menu_refresh_pending) && BYTE(0xb1824f0cu)==1 && merge_menu_current()) {
        /* Wake GuiMnu event 3. Widget updates remain on the native menu task. */
        z72_u32 event=CALL(0x10634031u,z72_u32,void)();
        CALL(0x10634089u,void,z72_u32,z72_u32)(event,2);
    }
}

static int merge_menu_consume(z72_u32 event,z72_u32 message)
{
    if (event!=3 || !message || WORD(message) || !merge_menu_active(MERGE_MENU_PROGRESS)) return 0;
    z72_u32 packet[17];
    z72_u32 input=CALL(0x1053c3f3u,z72_u32,z72_u32,z72_u32,z72_u32 *)(0,0,packet);
    /* Let OK, MENU and the native touch path reach the stock menu. */
    if (input==0xb4 || input==0x50 || input==0x1b || input==0x1c) return 0;
    CALL(0x1053c285u,z72_u32,z72_u32,z72_u32,z72_u32 *)(message,0,packet);
    CALL(0x10633e3fu,void,z72_u32)(0);
    WORD(message)=0;
    return 1;
}

static void merge_menu_after_input(void)
{
    if (!merge_menu_current()) {
        STORE(merge_menu_refresh_pending,0);
        merge_set_cancel(1);
    } else if (LOAD(merge_menu_refresh_pending) || merge_menu_holds_shutter()) {
        merge_menu_update();
    }
}

const struct z72_menu_input_client pixel_merge_input={
    .active=merge_menu_current,.consume=merge_menu_consume,.after=merge_menu_after_input
};

static void merge_menu_scan_page(int step)
{
    if (!merge_reserve()) return;
    struct merge_gallery_page *target=step<0 ? gallery.page->previous : gallery.page->next;
    if (!target && step>0 && gallery.count==MERGE_GALLERY_TILES) {
        target=CALL(0x1034fe31u,void *,z72_u32,z72_u32)(sizeof(*target),0);
        if (target) {
            __aeabi_memcpy4(&target->start,&gallery.next,sizeof(target->start));
            target->previous=gallery.page;
            target->next=0;
            gallery.page->next=target;
        }
    }
    if (!target) {
        merge_unreserve();
        return;
    }
    gallery.page=target;
    merge_menu_focus=0;
    merge_scan(&gallery);
    STORE(merge_menu_refresh_pending,1);
    merge_menu_update();
}

z72_u32 z72_pixel_merge_open(const z72_u32 *header,const z72_u32 *callbacks)
{
    if (!merge_reserve()) return 1;
    parent=(struct z72_menu_page){header,callbacks};
    merge_gallery_reset(&gallery);
    merge_menu_focus=0;
    if (!merge_menu_show(MERGE_MENU_GROUPS)) {
        merge_unreserve();
        return 1;
    }
    merge_scan(&gallery);
    STORE(merge_menu_refresh_pending,1);
    merge_menu_update();
    return 0;
}

static void merge_menu_move(int shift)
{
    if (!merge_menu_active(MERGE_MENU_GROUPS) || merge_get_status().state!=MERGE_IDLE) return;
    int target=(int)merge_menu_focus+shift;
    if (target<0 && shift==-1) merge_menu_scan_page(-1);
    else if (target>=(int)gallery.count && shift==1) merge_menu_scan_page(1);
    else if (target>=0 && target<(int)gallery.count) {
        merge_menu_focus=(unsigned)target;
        merge_menu_update();
    }
}

static z72_u32 merge_menu_choose_group(void)
{
    if (!merge_menu_active(MERGE_MENU_GROUPS) || merge_get_status().state!=MERGE_IDLE ||
        merge_menu_focus>=gallery.count) return 1;
    selected_group=merge_menu_focus;
    merge_menus[MERGE_MENU_FORMAT].rows[1][0]=gallery.groups[merge_menu_focus].packed ?
        text(MERGE_NEFX_LABEL) : text(MERGE_NEFX_UNAVAILABLE);
    return !merge_menu_show(MERGE_MENU_FORMAT);
}

static void merge_menu_touch(void)
{
    z72_u32 touch=0,widget=0;
    CALL(0x10623521u,void,z72_u32 *,z72_u32 *)(&touch,&widget);
    if (merge_get_status().state!=MERGE_IDLE || !touch || BYTE(touch+8)!=1 ||
        widget!=merge_menu_widget(WORD(ROTATION_PAGE+0x0c),MERGE_MENU_CANVAS)) return;
    unsigned x=*(const volatile unsigned short *)(touch+0x12),y=*(const volatile unsigned short *)(touch+0x14);
    if (y>=427) {
        if (x<230) merge_menu_scan_page(-1);
        else if (x>=520) merge_menu_scan_page(1);
        return;
    }
    if (x<92 || x>=676 || y<88 || y>=368) return;
    unsigned i=(y-88)/154*Z72_PHOTO_GRID_COLUMNS+(x-92)/200;
    if ((x-92)%200>=184 || (y-88)%154>=150 || i>=gallery.count) return;
    merge_menu_focus=i;
    merge_menu_choose_group();
}

static void merge_menu_cancel(void)
{
    struct merge_status state=merge_get_status();
    if (!merge_menu_active(MERGE_MENU_PROGRESS) || !merge_menu_cancellable(&state)) return;
    merge_set_cancel(1);
    merge_menu_update();
}

static void merge_menu_touch_cancel(void)
{
    z72_u32 touch=0,widget=0;
    CALL(0x10623521u,void,z72_u32 *,z72_u32 *)(&touch,&widget);
    if (!touch || BYTE(touch+8)!=1 ||
        widget!=merge_menu_widget(WORD(ROTATION_PAGE+0x0c),MERGE_MENU_CANVAS)) return;
    unsigned x=*(const volatile unsigned short *)(touch+0x12),y=*(const volatile unsigned short *)(touch+0x14);
    if (x-MERGE_CANCEL_X<MERGE_CANCEL_W && y-MERGE_CANCEL_Y<MERGE_CANCEL_H) merge_menu_cancel();
}

static z72_u32 merge_menu_start(unsigned format)
{
    const struct merge_group *group=&gallery.groups[selected_group];
    if (!merge_menu_active(MERGE_MENU_FORMAT) || (format==MERGE_NEFX && !group->packed) ||
        !merge_reserve()) return 1;
    if (!merge_menu_show(MERGE_MENU_PROGRESS)) {
        merge_unreserve();
        return 1;
    }
    merge_output(group,format);
    STORE(merge_menu_refresh_pending,1);
    merge_menu_update();
    return 0;
}

static z72_u32 merge_menu_return(void)
{
    if (merge_menu_view==MERGE_MENU_GROUPS) {
        z72_u32 result=z72_setup_menu_try_child(merge_menus[MERGE_MENU_GROUPS].header,
                                               parent.header,parent.callbacks);
        if (!result) {
            merge_set_cancel(1);
            STORE(merge_menu_refresh_pending,0);
        }
        return result;
    }
    if (merge_menu_view==MERGE_MENU_PROGRESS && merge_get_status().state==MERGE_WRITING) {
        merge_set_cancel(1);
        merge_menu_update();
        return 0;
    }
    merge_set_cancel(0);
    if (!merge_menu_show(MERGE_MENU_GROUPS)) return 1;
    STORE(merge_menu_refresh_pending,1);
    merge_menu_update();
    return 0;
}

#define MERGE_ACTION(name,action) \
    static z72_u32 name(z72_u32 a,z72_u32 b,z72_u32 c,z72_u32 d) \
    { (void)a; (void)b; (void)c; (void)d; action; }
MERGE_ACTION(merge_menu_left,merge_menu_move(-1); return 0)
MERGE_ACTION(merge_menu_right,merge_menu_move(1); return 0)
MERGE_ACTION(merge_menu_up,merge_menu_move(-3); return 0)
MERGE_ACTION(merge_menu_down,merge_menu_move(3); return 0)
MERGE_ACTION(merge_menu_pick,return merge_menu_choose_group())
MERGE_ACTION(merge_menu_tap,merge_menu_touch(); return 0)
MERGE_ACTION(merge_menu_stop,merge_menu_cancel(); return 0)
MERGE_ACTION(merge_menu_stop_tap,merge_menu_touch_cancel(); return 0)
MERGE_ACTION(merge_menu_tif,return merge_menu_start(MERGE_TIFF))
MERGE_ACTION(merge_menu_nefx,return merge_menu_start(MERGE_NEFX))
MERGE_ACTION(merge_menu_jpeg,return merge_menu_start(MERGE_JPEG))
MERGE_ACTION(merge_menu_dng,return merge_menu_start(MERGE_DNG))
MERGE_ACTION(merge_menu_dng_fast,return merge_menu_start(MERGE_DNG_FAST))
MERGE_ACTION(merge_menu_dng_adaptive,return merge_menu_start(MERGE_DNG_ADAPTIVE))
MERGE_ACTION(merge_menu_back,return merge_menu_return())
#undef MERGE_ACTION

static void merge_menu_title(z72_u32 *widget,unsigned id,unsigned text,unsigned type,
                             z72_u32 begin,z72_u32 end)
{
    __aeabi_memcpy4(widget,(const void *)Z72_PHOTO_GRID_WIDGETS,8*sizeof(*widget));
    widget[0]=text;
    widget[1]=type;
    widget[4]=begin;
    widget[5]=end;
    widget[7]=id<<16;
}

int merge_menu_prepare(void)
{
    const z72_u32 *modal=(const z72_u32 *)0xb1853fb4u,*choice=(const z72_u32 *)0xb18545fcu;
    if (modal[5]!=0x10001 || !modal[1] || !modal[3] || !choice[1]) return 0;
    const z72_u32 *back=(const z72_u32 *)(Z72_PHOTO_PREVIEW_WIDGETS+6*32);
    static const z72_u32 gallery_events[][4]={
        {0x24f,(z72_u32)merge_menu_back,0,0x430},
        {0x252,(z72_u32)merge_menu_back,0,0x430},
        {0x254,(z72_u32)merge_menu_up,0,0x430}, {0x255,(z72_u32)merge_menu_down,0,0x430},
        {0x256,(z72_u32)merge_menu_left,0,0x430}, {0x257,(z72_u32)merge_menu_right,0,0x430},
        {0x25c,(z72_u32)merge_menu_pick,0,0x430}, {0x26e,(z72_u32)merge_menu_up,0,0x430},
        {0x26f,(z72_u32)merge_menu_down,0,0x430}, {0x270,(z72_u32)merge_menu_right,0,0x430},
        {0x271,(z72_u32)merge_menu_left,0,0x430}, {0x27d,(z72_u32)merge_menu_pick,0,0x430},
        {0x2cb,(z72_u32)merge_menu_tap,0,0x430}, {0x2cf,(z72_u32)merge_menu_back,0,0x430},
        {0x31a,0,0,0x430}
    };
    static const z72_u32 progress_events[][4]={
        {0x24f,(z72_u32)merge_menu_back,0,0x430}, {0x25c,(z72_u32)merge_menu_stop,0,0x430},
        {0x27d,(z72_u32)merge_menu_stop,0,0x430}, {0x2cb,(z72_u32)merge_menu_stop_tap,0,0x430},
        {0x2cf,(z72_u32)merge_menu_back,0,0x430}, {0x31a,0,0,0x430}
    };
    static const unsigned formats[]={MERGE_TIF_LABEL,MERGE_NEFX_LABEL,MERGE_JPEG_LABEL,MERGE_DNG_LABEL,
                                     MERGE_DNG_FAST_LABEL,MERGE_DNG_ADAPTIVE_LABEL};
    static const z72_menu_callback actions[]={merge_menu_tif,merge_menu_nefx,merge_menu_jpeg,merge_menu_dng,
                                              merge_menu_dng_fast,merge_menu_dng_adaptive};
    _Static_assert(sizeof(formats)/sizeof(*formats)==MERGE_MENU_FORMAT_ROWS &&
                   sizeof(actions)/sizeof(*actions)==MERGE_MENU_FORMAT_ROWS,"One menu row per format");
    for (unsigned view=0;view<MERGE_MENU_PAGES;++view) {
        int format=view==MERGE_MENU_FORMAT;
        const z72_u32 *source=format ? choice : modal;
        z72_u32 *header=merge_menus[view].header;
        z72_u32 (*title)[8]=merge_menus[view].title;
        __aeabi_memcpy4(header,source,6*sizeof(*header));
        header[2]=(z72_u32)title;
        header[3]=(z72_u32)merge_menus[view].rows;
        header[4]=(z72_u32)merge_menus[view].maps;
        for (unsigned row=0;row<(format ? MERGE_MENU_FORMAT_ROWS : 1u);++row) {
            z72_u32 *item=merge_menus[view].rows[row];
            __aeabi_memcpy4(item,(const void *)source[3],7*sizeof(*item));
            item[6]=MERGE_MENU_ROW+row;
            merge_menus[view].maps[row]=(z72_u32)merge_menus[view].events[row];
            if (!format) continue;
            item[0]=text(formats[row]);
            item[1]=item[2]=item[5]=0xffff;
            item[3]=0;
            item[4]=0x1000;
            z72_u32 (*events)[4]=merge_menus[view].events[row];
            __aeabi_memcpy4(events,(const void *)WORD(choice[4]),MERGE_MENU_EVENTS*16u);
            for (unsigned i=0;i<MERGE_MENU_EVENTS;++i) {
                unsigned event=events[i][0];
                if (event==0x257 || event==0x25c || event==0x27d || event==0x270) {
                    events[i][1]=(z72_u32)actions[row];
                    events[i][2]=0; events[i][3]=0x430;
                } else if (event==0x24f || event==0x256 || event==0x271 || event==0x2cf) {
                    events[i][1]=(z72_u32)merge_menu_back;
                    events[i][2]=0; events[i][3]=0x430;
                }
            }
            z72_menu_help_bind(item,events,MERGE_MENU_EVENTS,MERGE_MENU_EVENTS,
                               text(MERGE_HELP+row),text(formats[row]));
        }
        if (format) {
            /* Six-row choice layout, as the six-row "Start delay" page in pixel_shift/menu.c. */
            header[1]=0x1187c550u;
            header[5]=(MERGE_MENU_FORMAT_ROWS<<16)|MERGE_MENU_FORMAT_ROWS;
            __aeabi_memcpy4(title,(const void *)choice[2],24*sizeof(z72_u32));
            title[0][0]=text(MERGE_FORMAT_TITLE);
            continue;
        }
        merge_menu_title(title[0],0x0a25,text(MERGE_TITLE),1,merge_menu_xy(78,8),merge_menu_xy(625,48));
        title[1][1]=6;
        title[1][4]=view==MERGE_MENU_GROUPS ? merge_menu_xy(72,78) : merge_menu_xy(72,190);
        title[1][5]=view==MERGE_MENU_GROUPS ? merge_menu_xy(694,475) : merge_menu_xy(694,MERGE_CANCEL_Y+MERGE_CANCEL_H);
        title[1][6]=1;
        title[1][7]=(MERGE_MENU_CANVAS<<16)|1;
        unsigned index=2;
        if (view==MERGE_MENU_GROUPS) {
            __aeabi_memcpy4(merge_menus[view].events[0],gallery_events,sizeof(gallery_events));
            for (unsigned i=0;i<MERGE_GALLERY_TILES;++i) {
                unsigned x=92+i%Z72_PHOTO_GRID_COLUMNS*200,y=214+i/Z72_PHOTO_GRID_COLUMNS*154;
                merge_menu_title(title[index++],MERGE_MENU_LABEL+i,text(MERGE_BLANK),
                                 1,merge_menu_xy(x+4,y),merge_menu_xy(x+184,y+27));
            }
            merge_menu_title(title[index++],MERGE_MENU_STATUS,text(MERGE_SCAN),1,
                             merge_menu_xy(120,396),merge_menu_xy(650,426));
            merge_menu_title(title[index++],MERGE_MENU_PREV,text(MERGE_BLANK),1,
                             merge_menu_xy(84,427),merge_menu_xy(242,471));
            merge_menu_title(title[index++],MERGE_MENU_NEXT,text(MERGE_BLANK),1,
                             merge_menu_xy(528,427),merge_menu_xy(689,471));
        } else {
            __aeabi_memcpy4(merge_menus[view].events[0],progress_events,sizeof(progress_events));
            merge_menu_title(title[index++],MERGE_MENU_STATUS,text(MERGE_READ),1,
                             merge_menu_xy(132,138),merge_menu_xy(639,182));
            merge_menu_title(title[index++],MERGE_MENU_PERCENT,text(MERGE_BLANK),1,
                             merge_menu_xy(132,255),merge_menu_xy(639,299));
            merge_menu_title(title[index++],MERGE_MENU_CANCEL,text(MERGE_CANCEL),1,
                             merge_menu_xy(MERGE_CANCEL_X+3,MERGE_CANCEL_Y+4),
                             merge_menu_xy(MERGE_CANCEL_X+MERGE_CANCEL_W-3,MERGE_CANCEL_Y+48));
            title[index-1][2]=0; /* Centered. */
        }
        __aeabi_memcpy4(title[index++],back,8*sizeof(z72_u32));
        title[index][6]=title[index][7]=1;
    }
    __aeabi_memcpy4(merge_menu_callbacks,(const void *)0x10969c14u,sizeof(merge_menu_callbacks));
    merge_menu_callbacks[0]=(z72_u32)merge_menu_init;
    return 1;
}
