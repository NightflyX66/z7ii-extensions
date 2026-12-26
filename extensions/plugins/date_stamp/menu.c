/* SPDX-License-Identifier: MIT */
#include "stamp.h"
#include "card_read.h"
#include "color_picker.h"
#include "extension_settings.h"
#include "features.h"
#include "menu_font.h"
#include "photo_menu.h"
#include "setup_switch.h"
#include "value_images.h"
#include "menu_glyphs.h"
#include "../live_lut/full_master.h"

typedef z72_u32 u32;
enum { FIRST_ROW=0x37d0u, ROOT_FIRST_ROW=0x37d8u, EDIT_FIRST_ROW=0x37e0u, OPTION_FIRST_ROW=0x37e8u,
       FIELD_STATUS_SLOT=262u, STATUS_SLOT=267u, STYLE_BYTES=512, LATIN_STYLE=4, MENU_ROWS=8 };
enum { ROOT_STYLE, ROOT_EDIT, ROOT_COUNT };
enum { FIELD_SIZE, FIELD_X, FIELD_Y, FIELD_MARGIN, FIELD_COLOR, FIELD_COUNT };
enum { RGB_MAX=0xffffffu };
enum {
    STYLE_LABEL=1+STAMP_CHOICES, EDIT_LABEL,
    SIZE_LABEL, X_LABEL, Y_LABEL, MARGIN_LABEL, COLOR_LABEL,
    P0, P1, P2, P3, P4, P5, P6, P10, P15, P25, P50, P75, P90, P100,
    R_LABEL, G_LABEL, B_LABEL, COLOR_HINT,
    MARKED_OFF, LABEL_COUNT=MARKED_OFF+STAMP_CHOICES
};
static const struct {
    uint8_t count,labels[MENU_ROWS-1];
} fields[FIELD_COLOR]={
    {6,{P1,P2,P3,P4,P5,P6}},
    {7,{P0,P10,P25,P50,P75,P90,P100}},
    {7,{P0,P10,P25,P50,P75,P90,P100}},
    {7,{P0,P1,P2,P3,P5,P10,P15}}
};
static const uint8_t percents[]={0,1,2,3,4,5,6,10,15,25,50,75,90,100};
/* R8 stored a palette index in the fifth layout nibble. */
static const u32 legacy_colors[]={0xff962bu,0xff4040u,0xffd600u,0xffffffu};

struct stamp_page {
    u32 header[6],title[24],rows[MENU_ROWS][7],maps[MENU_ROWS];
    u32 events[MENU_ROWS][ROTATION_EVENTS][4],callbacks[5];
};
static struct stamp_page root,choice,editor,options;
static struct z72_menu_page color_picker;
static u32 list_layout[2][4],text_base,root_focus,edit_field,choice_focus;
static z72_open_setup_choice open_choice;
static const struct z72_feature_setup menu;
static struct stamp_channel local;
static struct stamp_style base_style,selected_style;
static u32 selected,layout,base_color,master_ready,slave_ready,preview_ready;
static int saved_rgb=-1;

static int valid(u32 mode) { return mode<STAMP_CHOICES; }
static struct extension_settings_file config=Z72_EXTENSION_SETTINGS("STAMP",0x31504d53u,valid);

static u32 layout_row(u32 word,u32 field) { return (word>>(4u*field))&15u; }

static int valid_layout(u32 word)
{
    if (word>>(4u*FIELD_COUNT) ||
        layout_row(word,FIELD_COLOR)>sizeof(legacy_colors)/sizeof(*legacy_colors)) return 0;
    for (u32 field=0;field<FIELD_COLOR;++field)
        if (layout_row(word,field)>fields[field].count) return 0;
    return 1;
}

static struct extension_settings_file layout_config=Z72_EXTENSION_SETTINGS("STAMPLAY",0x314c5453u,valid_layout);
static int valid_rgb(u32 rgb) { return rgb<=RGB_MAX; }
static struct extension_settings_file rgb_config=Z72_EXTENSION_SETTINGS("STAMPRGB",0x31424752u,valid_rgb);

static u32 current_rgb(void)
{
    if (saved_rgb>=0) return (u32)saved_rgb;
    u32 row=layout_row(layout,FIELD_COLOR);
    return row ? legacy_colors[row-1] : base_color;
}

static uint8_t *field_value(struct stamp_style *style,u32 field)
{
    switch (field) {
    case FIELD_SIZE: return &style->size;
    case FIELD_X: return &style->horizontal;
    case FIELD_Y: return &style->vertical;
    default: return &style->margin;
    }
}

static int open_style(u32 file[10])
{
    if (!extension_settings_module_drive()) return 0;
    char path[sizeof("B:\\EXTENSIONS\\STAMPSTYLE.TXT")];
    char *name=extension_settings_path(path,"STAMPSTY","TXT");
    static const char long_name[]="STAMPSTYLE.TXT";
    static const char short_name[]="STAMPSTY.TXT";
    const char *names[]={long_name,short_name};
    for (unsigned i=0;i<2;++i) {
        const char *p=names[i];
        char *q=name;
        while ((*q++=*p++)) {}
        if (card_open(file,path)) return 1;
    }
    return 0;
}

static int load_style(struct stamp_style *style,u32 *rgb)
{
    u32 file[10];
    if (!open_style(file)) return 0;
    _Alignas(64) char data[STYLE_BYTES];
    u32 bytes=file[6];
    int read=!file[7] && bytes && bytes<sizeof(data) && card_read(file,data,sizeof(data),bytes,1);
    int closed=card_close(file);
    if (!read || !closed) return 0;
    for (u32 j=0;j<bytes;++j) if (!data[j]) return 0;
    data[bytes]=0;
    return z72_stamp_parse(data,style,rgb);
}

static int style_for(u32 mode,struct stamp_style *style,u32 *rgb)
{
    if (mode==STAMP_CUSTOM) return load_style(style,rgb);
    *rgb=z72_stamp_preset(mode,style);
    return 1;
}

int z72_stamp_master_snapshot(struct stamp_style *style)
{
    return z72_stamp_snapshot(&local,style,0);
}

static void update(void)
{
    if (!__atomic_load_n(&selected,__ATOMIC_ACQUIRE)) return;
    if (!__atomic_load_n(&master_ready,__ATOMIC_RELAXED))
        __atomic_store_n(&master_ready,full_master_grain_install(),__ATOMIC_RELAXED);
    if (!__atomic_load_n(&preview_ready,__ATOMIC_RELAXED))
        __atomic_store_n(&preview_ready,z72_stamp_master_preview_install(),__ATOMIC_RELAXED);
    if (!__atomic_load_n(&slave_ready,__ATOMIC_RELAXED) && z72_stamp_remote_ready()) {
        z72_stamp_remote_publish(&selected_style);
        __atomic_store_n(&slave_ready,1,__ATOMIC_RELAXED);
    }
}

static void publish_style(u32 mode)
{
    selected_style=base_style;
    for (u32 field=0;field<FIELD_COLOR;++field) {
        u32 row=layout_row(layout,field);
        if (row) *field_value(&selected_style,field)=percents[fields[field].labels[row-1]-P0];
    }
    z72_stamp_set_color(&selected_style,current_rgb());
    z72_stamp_publish(&local,&selected_style,0);
    if (__atomic_load_n(&slave_ready,__ATOMIC_RELAXED)) z72_stamp_remote_publish(&selected_style);
    __atomic_store_n(&selected,mode,__ATOMIC_RELEASE);
}

static void load(void)
{
    int saved_layout=extension_settings_select(&layout_config);
    layout=saved_layout<0 ? 0 : (u32)saved_layout;
    saved_rgb=extension_settings_select(&rgb_config);
    int mode=extension_settings_select(&config);
    if (mode<0 || !style_for((u32)mode,&base_style,&base_color)) {
        mode=STAMP_OFF;
        base_color=z72_stamp_preset(STAMP_OFF,&base_style);
    }
    publish_style((u32)mode);
}

static u32 status(void)
{
    return __atomic_load_n(&selected,__ATOMIC_ACQUIRE)==STAMP_OFF ? 0xd1u : 0xd7u;
}

static u32 status_slot(void)
{
    /* The photo menu draws the value inside an 80 px stock rectangle. */
    static const char *const names[]={"OFF","Date","D+T","ISO","Sec","TXT"};
    if (!Z72_SWITCH_WORD(0xb20287b8u+12u*STATUS_SLOT)) return 0;
    u32 mode=__atomic_load_n(&selected,__ATOMIC_ACQUIRE);
    Z72_SWITCH_CALL(0x10636a07u,void,const char *,u32,u32)(names[mode],STATUS_SLOT,2);
    return STATUS_SLOT;
}

static void prepare_page(struct stamp_page *page,u32 title,const uint8_t *labels,u32 count);

static void refresh_root(void)
{
    u32 *item=root.rows[ROOT_STYLE];
    u32 slot=status_slot();
    if (slot) {
        item[4]=0x1009u;
        item[5]=slot;
    } else z72_value_image(item,status());
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    root_focus=ROOT_STYLE;
    refresh_root();
    return open_choice(root.header,root.callbacks);
}

static u32 show_choice(void)
{
    u32 file[10];
    int has_style=open_style(file);
    if (has_style) card_close(file);
    u32 count=has_style ? STAMP_CHOICES : STAMP_CUSTOM;
    prepare_page(&choice,STYLE_LABEL,0,count);
    u32 mode=__atomic_load_n(&selected,__ATOMIC_ACQUIRE);
    choice_focus=mode<count ? mode : STAMP_OFF;
    if (mode<count) choice.rows[mode][0]=text_base+MARKED_OFF+mode;
    return z72_setup_menu_show_child(root.header,choice.header,choice.callbacks);
}

static u32 pick_format(u32 mode)
{
    struct stamp_style style;
    u32 rgb;
    if (!style_for(mode,&style,&rgb) || !extension_settings_save(&config,mode)) return 1;
    base_style=style;
    base_color=rgb;
    publish_style(mode);
    z72_photo_menu_refresh_status(&menu);
    update();
    return 0;
}

static u32 option_focus(void)
{
    int current=*field_value(&selected_style,edit_field);
    u32 best=0;
    int distance=101;
    for (u32 row=0;row<fields[edit_field].count;++row) {
        int delta=current-percents[fields[edit_field].labels[row]-P0];
        if (delta<0) delta=-delta;
        if (delta<distance) {
            best=row;
            distance=delta;
        }
    }
    return best;
}

static void init(const u32 *page)
{
    if (page[10]==(u32)root.header)
        setup_switch_page_init(page,root.title[0],ROOT_FIRST_ROW+root_focus);
    else if (page[10]==(u32)editor.header)
        setup_switch_page_init(page,editor.title[0],EDIT_FIRST_ROW+edit_field);
    else if (page[10]==(u32)options.header)
        setup_switch_page_init(page,options.title[0],OPTION_FIRST_ROW+option_focus());
    else setup_switch_page_init(page,choice.title[0],FIRST_ROW+choice_focus);
}

static char *decimal(char *text,u32 value)
{
    if (value>=100) *text++=(char)('0'+value/100);
    if (value>=10) *text++=(char)('0'+(value/10)%10);
    *text++=(char)('0'+value%10);
    return text;
}

static void field_text(u32 field,char text[8])
{
    if (field==FIELD_COLOR) {
        z72_stamp_rgb_text(current_rgb(),text);
        return;
    }
    text=decimal(text,*field_value(&selected_style,field));
    *text++='%';
    *text=0;
}

static void set_row_value(u32 *item,u32 slot,const char *text)
{
    if (!Z72_SWITCH_WORD(0xb20287b8u+12u*slot)) {
        z72_value_image(item,Z72_VALUE_NONE);
        return;
    }
    Z72_SWITCH_CALL(0x10636a07u,void,const char *,u32,u32)(text,slot,2);
    item[4]=0x1009u;
    item[5]=slot;
}

static u32 show_editor(const u32 *previous)
{
    for (u32 field=0;field<FIELD_COUNT;++field) {
        char text[8];
        field_text(field,text);
        set_row_value(editor.rows[field],FIELD_STATUS_SLOT+field,text);
    }
    return z72_setup_menu_show_child(previous,editor.header,editor.callbacks);
}

static u32 show_root(const u32 *previous)
{
    refresh_root();
    return z72_setup_menu_show_child(previous,root.header,root.callbacks);
}

static u32 back(u32 a,u32 b,u32 c,u32 d)
{
    (void)a; (void)b; (void)c; (void)d;
    u32 header=Z72_SWITCH_WORD(ROTATION_PAGE+0x28);
    if (header==(u32)options.header) return show_editor(options.header);
    if (header==(u32)choice.header) return show_root(choice.header);
    if (header==(u32)editor.header) return show_root(editor.header);
    return 1;
}

static u32 finish_color(u32 rgb,int save)
{
    if (Z72_SWITCH_WORD(ROTATION_PAGE+0x28)!=(u32)color_picker.header) return 1;
    if (save && (int)rgb!=saved_rgb) {
        if (!extension_settings_save(&rgb_config,rgb)) return 1;
        saved_rgb=(int)rgb;
        publish_style(__atomic_load_n(&selected,__ATOMIC_ACQUIRE));
    }
    return show_editor(color_picker.header);
}

static u32 pick(u32 row)
{
    u32 header=Z72_SWITCH_WORD(ROTATION_PAGE+0x28);
    if (header==(u32)root.header && row<ROOT_COUNT) {
        root_focus=row;
        if (row==ROOT_STYLE) return show_choice();
        edit_field=FIELD_SIZE;
        return show_editor(root.header);
    }
    if (header==(u32)choice.header && row<(choice.header[5]&0xffffu))
        return pick_format(row) ? 1 : show_root(choice.header);
    if (header==(u32)editor.header && row<FIELD_COUNT) {
        edit_field=row;
        if (row==FIELD_COLOR) {
            z72_stamp_color_picker_begin(current_rgb());
            return z72_setup_menu_show_child(editor.header,color_picker.header,color_picker.callbacks);
        }
        prepare_page(&options,SIZE_LABEL+row,fields[row].labels,fields[row].count);
        return z72_setup_menu_show_child(editor.header,options.header,options.callbacks);
    }
    if (header!=(u32)options.header || edit_field>=FIELD_COLOR || row>=fields[edit_field].count) return 1;
    u32 shift=4u*edit_field;
    u32 next=(layout&~(15u<<shift))|((row+1u)<<shift);
    if (next!=layout) {
        if (!extension_settings_save(&layout_config,next)) return 1;
        layout=next;
        publish_style(__atomic_load_n(&selected,__ATOMIC_ACQUIRE));
    }
    return show_editor(options.header);
}

#define STAMP_PICK(row) static u32 pick_##row(u32 a,u32 b,u32 c,u32 d) \
{ (void)a; (void)b; (void)c; (void)d; return pick(row); }
STAMP_PICK(0) STAMP_PICK(1) STAMP_PICK(2) STAMP_PICK(3)
STAMP_PICK(4) STAMP_PICK(5) STAMP_PICK(6) STAMP_PICK(7)
#undef STAMP_PICK

static void prepare_page(struct stamp_page *page,u32 title,const uint8_t *labels,u32 count)
{
    static const z72_menu_callback actions[]={pick_0,pick_1,pick_2,pick_3,pick_4,pick_5,pick_6,pick_7};
    static const u32 layouts[]={0x1187c540u,0x1187c550u,0x1187c560u,0x1187c570u};
    const u32 *stock=(const u32 *)0xb18545fcu,*setup=(const u32 *)Z72_SETUP_MENU;
    const u32 *stock_events=(const u32 *)Z72_SWITCH_WORD(stock[4]);
    void (*copy)(void *,const void *,u32)=Z72_SWITCH_CALL(0x10360facu,void,void *,const void *,u32);
    const int home=page==&root,edit=page==&editor,list=home || edit;
    const u32 first_row=home ? ROOT_FIRST_ROW : edit ? EDIT_FIRST_ROW :
                        page==&choice ? FIRST_ROW : OPTION_FIRST_ROW;
    copy(page->header,list ? setup : stock,sizeof(page->header));
    copy(page->title,(const void *)stock[2],sizeof(page->title));
    copy(page->callbacks,(const void *)0x10969c14u,sizeof(page->callbacks));
    page->title[0]=text_base+title;
    page->title[1]=1;
    if (list) {
        u32 *layout=list_layout[edit];
        copy(layout,(const void *)setup[1],sizeof(list_layout[0]));
        layout[0]=count;
        page->header[1]=(u32)layout;
    } else {
        page->header[1]=layouts[count-5u];
    }
    page->header[2]=(u32)page->title;
    page->header[3]=(u32)page->rows;
    page->header[4]=(u32)page->maps;
    page->header[5]=(count<<16)|count;
    page->callbacks[0]=(u32)init;
    for (u32 row=0;row<count;++row) {
        u32 *item=page->rows[row];
        copy(item,(const void *)(list ? setup[3] : stock[3]),sizeof(page->rows[row]));
        item[0]=text_base+(labels ? labels[row] : row+1u);
        item[1]=item[2]=0xffffu;
        item[3]=0;
        item[4]=edit ? Z72_VALUE_KIND_IMAGE : 0x1000u;
        item[5]=edit ? Z72_VALUE_NONE : 0xffffu;
        item[6]=first_row+row;
        page->maps[row]=(u32)page->events[row];
        copy(page->events[row],stock_events,sizeof(page->events[row]));
        for (u32 i=0;i<ROTATION_EVENTS;++i) {
            u32 *event=page->events[row][i];
            const u32 key=event[0];
            if (key==0x257 || key==0x25c || key==0x27d || (key==0x252 && page!=&choice)) {
                event[1]=(u32)actions[row];
                event[2]=0;
                event[3]=0x430u;
            } else if (key==0x256 || key==0x271 || key==0x2cf || key==0x27f) {
                event[1]=home ? 0 : (u32)back;
                event[2]=0;
                event[3]=home ? 0x431u : 0x430u;
            } else if (key==0x252) {
                event[1]=event[2]=0;
                event[3]=0x430u;
            }
        }
    }
}

static struct z72_menu_page bind(u32 text,z72_open_setup_choice opener)
{
    static const uint8_t root_labels[]={STYLE_LABEL,EDIT_LABEL};
    static const uint8_t editor_labels[]={SIZE_LABEL,X_LABEL,Y_LABEL,MARGIN_LABEL,COLOR_LABEL};
    text_base=text;
    open_choice=opener;
    prepare_page(&root,0,root_labels,ROOT_COUNT);
    prepare_page(&editor,EDIT_LABEL,editor_labels,FIELD_COUNT);
    color_picker=z72_stamp_color_picker_prepare(text+COLOR_LABEL,text+R_LABEL,text+G_LABEL,
                                                text+B_LABEL,text+COLOR_HINT,finish_color);
    return (struct z72_menu_page){root.header,root.callbacks};
}

static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const titles[]={u"Date stamp",u"日期水印",u"日期浮水印"};
    static const unsigned short *const off[]={u"Off",u"关闭",u"關閉"};
    static const unsigned short *const formats[]={u"Stamp style",u"水印样式",u"水印樣式"};
    static const unsigned short *const examples[]={
        u"'06 01 02",u"'06 01 02 15:04",u"2006-01-02",u"2006.01.02  15:04:05",u"STAMPSTYLE.TXT"
    };
    static const unsigned short *const edit[][6]={
        {u"Edit stamp",u"Size",u"Horizontal position",u"Vertical position",u"Margin",u"Color"},
        {u"编辑水印",u"大小",u"水平位置",u"垂直位置",u"边距",u"颜色"},
        {u"編輯水印",u"大小",u"水平位置",u"垂直位置",u"邊距",u"色彩"}
    };
    static const unsigned short *const percentages[]={
        u"0%",u"1%",u"2%",u"3%",u"4%",u"5%",u"6%",u"10%",u"15%",u"25%",u"50%",u"75%",u"90%",u"100%"
    };
    static const unsigned short *const channels[]={u"R",u"G",u"B"};
    static const unsigned short *const color_hint[]={
        u"X  Grid / B     OK  Save",u"X  网格 / B     OK  保存",u"X  網格 / B     OK  確定"
    };
    static const unsigned short *const marked_off[]={u"* Off",u"*关闭",u"*關閉"};
    static const unsigned short *const marked_examples[]={
        u"* '06 01 02",u"* '06 01 02 15:04",u"* 2006-01-02",u"* 2006.01.02  15:04:05",u"* STAMPSTYLE.TXT"
    };
    if (language>=3) language=0;
    if (!offset) return titles[language];
    if (offset==1) return off[language];
    if (offset<STYLE_LABEL) return examples[offset-2];
    if (offset==STYLE_LABEL) return formats[language];
    if (offset<P0) return edit[language][offset-EDIT_LABEL];
    if (offset<=P100) return percentages[offset-P0];
    if (offset<COLOR_HINT) return channels[offset-R_LABEL];
    if (offset==COLOR_HINT) return color_hint[language];
    if (offset==MARKED_OFF) return marked_off[language];
    return marked_examples[offset-MARKED_OFF-1];
}

static const unsigned char label_styles[LABEL_COUNT]={
    [2 ... STYLE_LABEL-1]=LATIN_STYLE,
    [P0 ... B_LABEL]=LATIN_STYLE,
    [MARKED_OFF+1 ... LABEL_COUNT-1]=LATIN_STYLE
};

static const unsigned short font_labels[]={STYLE_LABEL,MARKED_OFF};
static const struct z72_menu_font font={
    stamp_glyphs,sizeof(stamp_glyphs)/sizeof(*stamp_glyphs),font_labels,sizeof(font_labels)/sizeof(*font_labels)
};

static const struct z72_feature_setup menu={
    .group=Z72_PHOTO_GROUP,.label_count=LABEL_COUNT,.label=label,.open=open,
    .label_styles=label_styles,.menu_font=&font,.value=status,.value_text_slot=status_slot,.bind_page=bind
};

const struct z72_feature z72_date_stamp={
    .setup=&menu,.load_settings=load,.update_live=update,.after_live_idle=update
};
