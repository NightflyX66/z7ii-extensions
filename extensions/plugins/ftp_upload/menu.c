/* SPDX-License-Identifier: MIT */
#include "ftp.h"
#include "feature_labels.h"
#include "playback_i.h"
#include "setup_switch.h"

#define WORD Z72_SWITCH_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL Z72_SWITCH_CALL
enum { FTP_MENU_ROOT, FTP_MENU_FILES, FTP_MENU_SERVERS, FTP_MENU_STATUS, FTP_MENU_EDIT, FTP_MENU_OPTIONS,
       FTP_MENU_FOLDERS, FTP_MENU_CLEAR, FTP_MENU_TYPES, FTP_MENU_COUNT,
       FTP_MENU_BOOL=FTP_MENU_COUNT, FTP_MENU_INPUT };
enum { FTP_MENU_ID=0x2d80, FTP_FILE_ROW_ID=0x3000, FTP_BOOL_ID=0x2fc4, FTP_TYPE_ROW_ID=0x2fc8,
       FTP_PLAYBACK_ROW_ID=0x2ef0, FTP_FIRST_FOLDER=2, FTP_ROWS=8, FTP_FILE_ROWS=66, FTP_LABEL_UNITS=48,
       FTP_FORMAT_SLOT=280u, FTP_TYPE_ROWS=4 };
enum { FTP_ROOT_FILES, FTP_ROOT_SERVERS, FTP_ROOT_START, FTP_ROOT_STATUS, FTP_ROOT_AUTO,
       FTP_ROOT_TYPES, FTP_ROOT_OPTIONS, FTP_ROOT_ROWS };
enum { FTP_OPTIONS_FOLDER, FTP_OPTIONS_CLEAR, FTP_OPTIONS_OVERWRITE, FTP_OPTIONS_LARGE,
       FTP_OPTIONS_ROWS };
enum { FTP_OPT_AUTO, FTP_OPT_OVERWRITE, FTP_OPT_LARGE };
enum { LABEL_TITLE, LABEL_STATUS, LABEL_EDIT, LABEL_AUTO, LABEL_FORMAT, LABEL_OVERWRITE, LABEL_LARGE,
       LABEL_MARK, LABEL_COUNT };
static const u32 option_titles[]={
    [FTP_OPT_AUTO]=LABEL_AUTO,[FTP_OPT_OVERWRITE]=LABEL_OVERWRITE,[FTP_OPT_LARGE]=LABEL_LARGE
};

static struct {
    u32 header[6],title[24],rows[FTP_ROWS][7],maps[FTP_ROWS];
    u32 events[FTP_ROWS][ROTATION_EVENTS][4];
} ftp_pages[FTP_MENU_COUNT];
static struct setup_switch_menu boolean_choice;
static struct z72_menu_dynamic_text dynamic_rows={.rows=FTP_FILE_ROWS,.units=FTP_LABEL_UNITS};
static u32 ftp_file_rows[FTP_FILE_ROWS][7],ftp_file_maps[FTP_FILE_ROWS],ftp_file_events[ROTATION_EVENTS][4];
static u32 ftp_callbacks[5],ftp_view,ftp_focus,ftp_option,ftp_status_parent,ftp_edit_waiting,first_label;
static u32 edit_submitted,edit_prompt,option_save_failed,draft_types;
static z72_open_setup_choice open_page;
static struct ftp_config ftp_draft;
static struct { u32 id; char path[FTP_PHOTO_PATH_BYTES]; } ftp_photos[FTP_FILE_ROWS-2];
static struct dcim_folder ftp_folder_next,ftp_folders[FTP_FOLDERS],ftp_file_folder;
static u32 ftp_folder_count,ftp_folder_more,ftp_photo_count,ftp_more,ftp_files_older,ftp_file_id;
static u32 ftp_grid_done(int confirmed,int full);
static struct z72_photo_grid_edit ftp_marks[FTP_BATCH];
static struct z72_photo_grid_client ftp_grid={
    .marks=ftp_marks,.limit=FTP_BATCH,.title=FTP_WT7_UPLOAD_TEXT,.selectable=ftp_selectable,
    .marked=ftp_marked,.pending=ftp_pending,.apply=ftp_apply_marks,.done=ftp_grid_done
};

static int ftp_grid_owned(u32 header) { return z72_photo_grid_owns(header,&ftp_grid); }

static void ftp_grid_clear_marks(void)
{
    __atomic_store_n(&ftp_grid.count,0,__ATOMIC_RELEASE);
    ftp_grid.resume_image=0;
}

static const unsigned short *label(u32 language,u32 offset)
{
    static const unsigned short *const labels[][LABEL_COUNT]={
        {u"FTP upload",u"Transfer status",u"Edit FTP profile",u"Auto send",u"Transfer types",
         u"Overwrite if same name",u"Use 4 MiB buffer",u"Mark/unmark for FTP"},
        {u"FTP 上传",u"传输状态",u"编辑 FTP 配置",u"自动发送",u"传输类型",
         u"同名时重写",u"使用 4 MiB 内存",u"选择以 FTP 发送/取消"},
        {u"FTP 上傳",u"傳輸狀態",u"編輯 FTP 設定",u"自動傳送",u"傳輸類型",
         u"同名時覆寫",u"使用 4 MiB 記憶體",u"選擇以 FTP 傳送/取消"}
    };
    return labels[language][offset];
}

static int ftp_header_owned(u32 header)
{
    if (ftp_grid_owned(header) || header==(u32)ftp_keyboard_page().header ||
        header==(u32)boolean_choice.header) return 1;
    for (u32 i=0;i<FTP_MENU_COUNT;++i)
        if (header==(u32)ftp_pages[i].header) return 1;
    return 0;
}

static char *field_value(u32 field)
{
    if (!field) return ftp_draft.address;
    if (field==1) return ftp_draft.user;
    return field==2 ? ftp_draft.password : ftp_draft.folder;
}

static char *ftp_decimal(char *out,u32 n)
{
    char digits[10];
    u32 count=0;
    do { digits[count++]=(char)('0'+n%10u); n/=10u; } while (n);
    while (count) *out++=digits[--count];
    *out=0;
    return out;
}

struct ftp_row_text { struct z72_menu_text_edit edit; u32 translation; };

static unsigned short *ftp_wide(unsigned short *out,const unsigned short *in)
{
    while (*in) *out++=*in++;
    *out=0;
    return out;
}

static unsigned short *ftp_ascii(unsigned short *out,const char *in)
{
    while (*in) *out++=(unsigned char)*in++;
    *out=0;
    return out;
}

static unsigned short *ftp_number(unsigned short *out,u32 n)
{
    char text[11];
    ftp_decimal(text,n);
    return ftp_ascii(out,text);
}

static unsigned short *ftp_mib(unsigned short *out,u32 bytes)
{
    out=ftp_number(out,bytes>>20);
    *out++='.';
    return ftp_number(out,((bytes&0xfffffu)*10u)>>20);
}

static void ftp_label(struct ftp_row_text *output,u32 row,const unsigned short *label)
{
    int files=ftp_view==FTP_MENU_FILES;
    u32 *item=files ? ftp_file_rows[row] : ftp_pages[ftp_view].rows[row];
    item[0]=z72_menu_text_put(&output->edit,label);
    item[4]=files || ftp_view==FTP_MENU_CLEAR ? 0x1000u : 0x1001u;
    item[5]=files ? 0xffffu : 0xd7u;
}

static void set_switch(u32 row,int enabled)
{
    ftp_pages[ftp_view].rows[row][5]=enabled ? 0xd2u : 0xd1u;
}

static void right_text(u32 row,u32 slot,const char *value)
{
    if (!WORD(0xb20287b8u+12*slot)) return;
    CALL(0x10636a07u,void,const char *,u32,u32)(value,slot,2);
    ftp_pages[ftp_view].rows[row][4]=0x1009u;
    ftp_pages[ftp_view].rows[row][5]=slot;
}

static void ftp_labels(void)
{
    unsigned short text[FTP_LABEL_UNITS+1];
    struct ftp_status transfer;
    ftp_get_status(&transfer);
    struct ftp_row_text output;
    z72_menu_text_begin(&output.edit,&dynamic_rows);
    output.translation=output.edit.language==8 ? 1u : output.edit.language==9 ? 2u : 0u;
    u32 options=ftp_options(),ftp_profile=options&FTP_PROFILE_MASK;
    u32 ftp_edit_status=edit_submitted ? transfer.edit_state : edit_prompt;
#define FTP_TEXT(en,cn,tw) (output.translation==1 ? u##cn : output.translation==2 ? u##tw : u##en)
#define FTP_LABEL(row,en,cn,tw) ftp_label(&output,row,FTP_TEXT(en,cn,tw))
    u32 count=0,job=transfer.job;
    if (ftp_view==FTP_MENU_ROOT) {
        unsigned short *end=ftp_wide(text,FTP_TEXT("Select photos","选择影像","選擇影像"));
        u32 pending=transfer.pending;
        if (pending) ftp_number(ftp_wide(end,u"  "),pending);
        ftp_label(&output,FTP_ROOT_FILES,text);
        ftp_number(ftp_wide(text,FTP_TEXT("Network settings: ","网络设定：配置 ","網路設定：設定 ")),ftp_profile+1);
        ftp_label(&output,FTP_ROOT_SERVERS,text);
        FTP_LABEL(FTP_ROOT_START,"Start upload","开始上传","開始上傳");
        FTP_LABEL(FTP_ROOT_STATUS,"Transfer status","传输状态","傳輸狀態");
        ftp_label(&output,FTP_ROOT_AUTO,label(output.translation,LABEL_AUTO));
        ftp_label(&output,FTP_ROOT_TYPES,label(output.translation,LABEL_FORMAT));
        FTP_LABEL(FTP_ROOT_OPTIONS,"Options","选项","選項");
        set_switch(FTP_ROOT_AUTO,transfer.auto_enabled);
        u32 types=ftp_types(),selected=0;
        for (u32 i=0;i<FTP_TYPE_ROWS;++i) selected+=(types>>i)&1u;
        char types_status[]={(char)('0'+selected),'/','4',0};
        right_text(FTP_ROOT_TYPES,FTP_FORMAT_SLOT,types_status);
        count=FTP_ROOT_ROWS;
        if (transfer.auto_error) {
            FTP_LABEL(count,"Auto send unavailable","自动发送暂不可用","自動傳送暫無法使用");
            ++count;
        }
    } else if (ftp_view==FTP_MENU_FILES) {
        for (u32 i=0;i<ftp_photo_count;++i) {
            unsigned short *end=ftp_ascii(text,ftp_photos[i].path+8);
            if (job!=FTP_JOB_FOLDER_SEND && ftp_marked(ftp_photos[i].id)) ftp_wide(end,u" *");
            ftp_label(&output,count++,text);
        }
        if (ftp_more) { FTP_LABEL(count,"Older photos","更多照片","更多照片"); ++count; }
        if (ftp_files_older) { FTP_LABEL(count,"Newest photos","最新照片","最新照片"); ++count; }
        if (!ftp_photo_count && !ftp_files_older) {
            FTP_LABEL(count,"No matching images","没有匹配的影像","沒有符合的影像"); ++count;
        }
    } else if (ftp_view==FTP_MENU_OPTIONS) {
        FTP_LABEL(FTP_OPTIONS_FOLDER,"Send folder","发送文件夹","傳送檔案夾");
        FTP_LABEL(FTP_OPTIONS_CLEAR,"Deselect all?","取消全部选择？","取消全部選擇？");
        ftp_label(&output,FTP_OPTIONS_OVERWRITE,label(output.translation,LABEL_OVERWRITE));
        ftp_label(&output,FTP_OPTIONS_LARGE,label(output.translation,LABEL_LARGE));
        set_switch(FTP_OPTIONS_OVERWRITE,options&FTP_OVERWRITE);
        set_switch(FTP_OPTIONS_LARGE,options&FTP_LARGE);
        count=FTP_OPTIONS_ROWS;
        if (option_save_failed) {
            FTP_LABEL(count,"Save failed. Try again","保存失败，请重试","儲存失敗，請重試");
            ++count;
        } else if ((options&FTP_LARGE) && transfer.buffer_state==FTP_BUFFER_NO_MEMORY) {
            FTP_LABEL(count,"Out of memory for 4 MiB","4 MiB 内存不足","4 MiB 記憶體不足");
            ++count;
        }
    } else if (ftp_view==FTP_MENU_TYPES) {
        static const unsigned short *const names[]={u"JPEG",u"NEF",u"MOV",u"MP4"};
        for (u32 i=0;i<FTP_TYPE_ROWS;++i) {
            ftp_label(&output,i,names[i]);
            set_switch(i,draft_types&(1u<<i));
        }
        count=FTP_TYPE_ROWS+1;
        FTP_LABEL(FTP_TYPE_ROWS,"Save","保存","儲存");
        if (option_save_failed) {
            FTP_LABEL(count,"Save failed. Try again","保存失败，请重试","儲存失敗，請重試");
            ++count;
        }
    } else if (ftp_view==FTP_MENU_FOLDERS) {
        FTP_LABEL(0,"Newest folders","最新文件夹","最新檔案夾");
        if (ftp_folder_more) FTP_LABEL(1,"Older folders","更多文件夹","更多檔案夾");
        else if (ftp_folder_count) FTP_LABEL(1,"End of folder list","没有更多文件夹","沒有更多檔案夾");
        else FTP_LABEL(1,"No folders found","未找到文件夹","未找到檔案夾");
        count=FTP_FIRST_FOLDER;
        for (u32 i=0;i<ftp_folder_count;++i) {
            unsigned short *end=ftp_ascii(text,ftp_folders[i].card==DCIM_SD ? "SD / " : "CFexpress / ");
            ftp_number(ftp_wide(end,FTP_TEXT("Folder ","文件夹 ","檔案夾 ")),ftp_folders[i].number);
            ftp_label(&output,count++,text);
        }
    } else if (ftp_view==FTP_MENU_CLEAR) {
        FTP_LABEL(0,"No","否","否");
        FTP_LABEL(1,"Yes","是","是");
        count=2;
    } else if (ftp_view==FTP_MENU_SERVERS) {
        for (u32 i=0;i<FTP_CONFIGS;++i) {
            unsigned short *end=ftp_wide(ftp_number(ftp_wide(text,FTP_TEXT("Profile ","配置 ","設定 ")),i+1),u": ");
            end=ftp_ascii(end,ftp_profile_name(i));
            if (ftp_profile==i) ftp_wide(end,u" *");
            ftp_label(&output,i,text);
        }
        count=FTP_CONFIGS;
        if (job==FTP_JOB_NONE) {
            FTP_LABEL(3,"Edit active profile","编辑当前配置","編輯目前設定");
            ++count;
        }
    } else if (ftp_view==FTP_MENU_EDIT) {
        ftp_edit_waiting=job==FTP_JOB_CONFIG_SAVE;
        if (ftp_edit_waiting) {
            FTP_LABEL(0,"Saving profile","正在保存配置","正在儲存設定");
            FTP_LABEL(1,"Refresh","更新状态","重新整理狀態");
            count=2;
        } else {
            unsigned short *end=ftp_wide(text,FTP_TEXT("Server: ","服务器：","伺服器："));
            ftp_ascii(end,ftp_draft.address[0] ? ftp_draft.address : "--");
            ftp_label(&output,0,text);
            FTP_LABEL(1,"User name","用户名","使用者名稱");
            if (ftp_draft.password[0]) FTP_LABEL(2,"Password *","密码 *","密碼 *");
            else FTP_LABEL(2,"Password","密码","密碼");
            end=ftp_wide(text,FTP_TEXT("Destination folder: ","目标文件夹：","目的檔案夾："));
            if (ftp_draft.folder[0]) {
                for (const char *dir=ftp_draft.folder;*dir && end<text+FTP_LABEL_UNITS;++dir)
                    *end++=(unsigned char)*dir;
                *end=0;
            } else ftp_wide(end,FTP_TEXT("Login folder","登录目录","登入目錄"));
            ftp_label(&output,3,text);
            FTP_LABEL(4,"Save profile","保存配置","儲存設定");
            count=5;
            switch (ftp_edit_status) {
            case FTP_EDIT_NEW: FTP_LABEL(5,"Enter server and user name","请输入地址和用户名","請輸入位址和使用者名稱"); break;
            case FTP_EDIT_BAD_ADDRESS: FTP_LABEL(5,"Check IPv4:port","请检查 IPv4:端口","請檢查 IPv4:連接埠"); break;
            case FTP_EDIT_BAD_USER: FTP_LABEL(5,"Enter a user name","请输入用户名","請輸入使用者名稱"); break;
            case FTP_EDIT_SAVED: FTP_LABEL(5,"Profile saved","配置已保存","設定已儲存"); break;
            case FTP_EDIT_SAVE_FAILED: FTP_LABEL(5,"Save failed. Try again","保存失败，请重试","儲存失敗，請重試"); break;
            default: break;
            }
            if (ftp_edit_status!=FTP_EDIT_READY) ++count;
        }
    } else {
        static const unsigned short *const states[][3]={
            {u"Ready",u"准备上传",u"準備上傳"},
            {u"Check FTP config",u"请检查 FTP 配置",u"請檢查 FTP 設定"},
            {u"Cannot open photo",u"无法打开照片",u"無法開啟照片"},
            {u"Connecting to FTP server",u"正在连接 FTP 服务器",u"正在連線至 FTP 伺服器"},
            {u"Memory card read error",u"存储卡读取错误",u"記憶卡讀取錯誤"},
            {u"Timed out",u"传输超时",u"傳輸超時"},
            {u"Upload complete",u"上传完成",u"上傳完成"},
            {u"FTP upload failed",u"FTP 上传失败",u"FTP 上傳失敗"},
            {u"FTP unavailable",u"FTP 不可用",u"FTP 無法使用"},
            {u"Cancelled",u"已取消",u"已取消"},
            {u"Waiting for Wi-Fi",u"等待 Wi-Fi 连接",u"等待 Wi-Fi 連線"},
            {u"File is 4 GiB or larger",u"文件达到或超过 4 GiB",u"檔案達到或超過 4 GiB"}
        };
        const struct ftp_result *result=&transfer.result;
        u32 state=transfer.local,total=transfer.total,has=transfer.has_result;
        const unsigned short *status=states[state<=FTP_LOCAL_TOO_LARGE ? state : FTP_LOCAL_TASK][output.translation];
        if (state==FTP_LOCAL_BUSY && has && result->stage==FTP_WAIT_BUFFER)
            status=FTP_TEXT("Preparing 4 MiB buffer","准备 4 MiB 内存","準備 4 MiB 記憶體");
        if (transfer.discard || (ftp_transferring(job) && transfer.cancel))
            status=FTP_TEXT("Cancelling","正在取消","正在取消");
        else if (state==FTP_LOCAL_BUSY && has) {
            if (result->stage>=FTP_READ_CARD && result->stage<=FTP_FINISH) status=FTP_TEXT("Uploading","正在上传","正在上傳");
            else if (result->stage==FTP_WAIT_AP) status=states[FTP_LOCAL_WAIT_WIFI][output.translation];
        }
        ftp_label(&output,0,status);
        u32 sent=has ? result->sent : 0;
        u32 percent=0,kib=(total>>10)+!!(total&1023u),scaled=(sent>>10)*100u;
        if (total && sent>=total) percent=100;
        else if (kib) for (;scaled>=kib && percent<100;scaled-=kib) ++percent;
        unsigned short *end=ftp_wide(ftp_number(ftp_wide(text,FTP_TEXT("Progress: ","进度：","進度：")),percent),u"%");
        if (total>=1048576u) {
            end=ftp_mib(ftp_wide(end,u"  "),sent);
            ftp_wide(ftp_mib(ftp_wide(end,u"/"),total),u" MiB");
        }
        ftp_label(&output,1,text);
        end=ftp_wide(text,FTP_TEXT("FTP reply: ","FTP 回复码：","FTP 回覆碼："));
        if (has && result->reply) ftp_number(end,result->reply);
        else ftp_wide(end,u"--");
        ftp_label(&output,2,text);
        FTP_LABEL(3,"Refresh status","更新状态","重新整理狀態");
        u32 capacity=has ? result->send_buffer : 0;
        end=ftp_wide(text,FTP_TEXT("TCP buffer: ","TCP 发送容量：","TCP 傳送容量："));
        if (!capacity) ftp_wide(end,u"--");
        else if (capacity==4u*1024u*1024u) ftp_wide(end,u"4 MiB");
        else if (capacity%1024u==0) ftp_wide(ftp_number(end,capacity/1024u),u" KiB");
        else ftp_wide(ftp_number(end,capacity),u" B");
        ftp_label(&output,4,text);
        if (ftp_transferring(job)) {
            FTP_LABEL(5,"Cancel upload","取消上传","取消上傳");
        } else if (transfer.pending) FTP_LABEL(5,"Send pending photos","发送待传影像","傳送待傳影像");
        else FTP_LABEL(5,"Select photos","选择影像","選擇影像");
        ftp_number(ftp_wide(text,FTP_TEXT("Pending: ","待发送：","待傳送：")),transfer.pending+transfer.auto_count);
        ftp_label(&output,6,text);
        u32 dropped=transfer.auto_dropped;
        if (dropped || transfer.queue_full) {
            end=ftp_wide(text,FTP_TEXT("Queue full","待传已满","待傳已滿"));
            if (dropped) ftp_number(ftp_wide(end,u" / "),dropped);
        } else ftp_number(ftp_wide(text,FTP_TEXT("Sent: ","已发送：","已傳送：")),transfer.completed);
        ftp_label(&output,7,text);
        count=8;
    }
#undef FTP_LABEL
#undef FTP_TEXT
    z72_menu_text_end(&output.edit);
    u32 visible=count<FTP_ROWS ? count : FTP_ROWS;
    ftp_pages[ftp_view].header[5]=(visible<<16)|count;
    if (ftp_focus>=count) ftp_focus=0;
}

static u32 ftp_row_base(u32 view)
{
    if (view==FTP_MENU_FILES) return FTP_FILE_ROW_ID;
    if (view==FTP_MENU_TYPES) return FTP_TYPE_ROW_ID;
    return FTP_MENU_ID+view*16u;
}

static void ftp_page_init(const u32 *page)
{
    if (ftp_view==FTP_MENU_FILES) {
        CALL(0x106230f7u,void,u32)(0);
        CALL(0x106230fdu,void,u32)(0);
    }
    u32 id=ftp_row_base(ftp_view)+ftp_focus;
    if (CALL(0x1063bf77u,u32,void)()!=1)
        CALL(0x10638983u,void,const u32 *,u32)(page,id);
    CALL(0x1063ac0du,void,const u32 *,u32,u32)(page,id,1);
}

static void boolean_init(const u32 *page)
{
    setup_switch_page_init(page,first_label+option_titles[ftp_option],FTP_BOOL_ID+ftp_focus);
}

static struct z72_menu_page page_for(u32 view)
{
    if (view==FTP_MENU_INPUT) return ftp_keyboard_page();
    if (view==FTP_MENU_BOOL) return (struct z72_menu_page){boolean_choice.header,boolean_choice.callbacks};
    return (struct z72_menu_page){ftp_pages[view].header,ftp_callbacks};
}

static struct z72_menu_page prepare_view(u32 view,u32 row)
{
    ftp_view=view;
    ftp_focus=row;
    if (view==FTP_MENU_BOOL) boolean_choice.title[0]=first_label+option_titles[ftp_option];
    else if (view!=FTP_MENU_INPUT) ftp_labels();
    return page_for(view);
}

static u32 ftp_show(u32 view,u32 row)
{
    u32 previous=WORD(ROTATION_PAGE+0x28),old_view=ftp_view,old_row=ftp_focus;
    if (!ftp_header_owned(previous)) return 1;
    if (ftp_grid_owned(previous)) z72_photo_grid_leave();
    struct z72_menu_page page=prepare_view(view,row);
    u32 result=z72_setup_menu_show_child((const u32 *)previous,page.header,page.callbacks);
    if (result) { ftp_view=old_view; ftp_focus=old_row; }
    return result;
}

static u32 ftp_grid_done(int confirmed,int full)
{
    (void)confirmed;
    ftp_status_parent=FTP_MENU_ROOT;
    return full ? ftp_show(FTP_MENU_STATUS,3) : ftp_show(FTP_MENU_ROOT,FTP_ROOT_FILES);
}

void ftp_keyboard_done(u32 field,const char *value)
{
    if (value) {
        char *out=field_value(field);
        while ((*out++=*value++)) {}
        edit_prompt=FTP_EDIT_READY;
        edit_submitted=0;
    }
    ftp_show(FTP_MENU_EDIT,field);
}

static void ftp_scan_photos(int reset)
{
    if (reset) {
        ftp_file_folder=(struct dcim_folder){DCIM_SD,DCIM_FOLDER_START};
        ftp_file_id=0;
    }
    ftp_photo_count=0;
    u32 formats=ftp_catalog_formats();
    for (u32 tries=0;formats && tries<3u*(FTP_FILE_ROWS-2);++tries) {
        struct dcim_folder previous=ftp_file_folder;
        u32 id=ftp_file_id;
        if (!id && !dcim_previous_card_folder(&ftp_file_folder)) break;
        ftp_file_id=dcim_find_media(ftp_file_folder.card,ftp_file_folder.number,id,1,0,formats);
        char path[FTP_PHOTO_PATH_BYTES];
        if (!ftp_file_id || !ftp_photo_path(ftp_file_id,path)) continue;
        if (ftp_photo_count==FTP_FILE_ROWS-2) {
            ftp_file_folder=previous;
            ftp_file_id=id;
            break;
        }
        ftp_photos[ftp_photo_count].id=ftp_file_id;
        for (u32 i=0;i<sizeof(path);++i) {
            ftp_photos[ftp_photo_count].path[i]=path[i];
            if (!path[i]) break;
        }
        ++ftp_photo_count;
    }
    ftp_more=formats && ftp_file_folder.number>=100;
    ftp_files_older=!reset;
}

static u32 ftp_open_files(void)
{
    if (ftp_current_job()!=FTP_JOB_NONE) return ftp_show(FTP_MENU_STATUS,3);
    if (z72_photo_grid_open(&ftp_grid,ftp_catalog_formats(),ftp_types()!=FTP_TYPES_ALL)) return 0;
    ftp_scan_photos(1);
    u32 focus=0;
    for (u32 i=0;i<ftp_photo_count;++i)
        if (ftp_marked(ftp_photos[i].id)) { focus=i; break; }
    return ftp_show(FTP_MENU_FILES,focus);
}

static void ftp_scan_folders(int reset)
{
    struct dcim_folder folder=reset ? (struct dcim_folder){DCIM_SD,DCIM_FOLDER_START} : ftp_folder_next;
    ftp_folder_count=0;
    while (ftp_folder_count<FTP_FOLDERS && dcim_previous_card_folder(&folder))
        ftp_folders[ftp_folder_count++]=folder;
    ftp_folder_more=ftp_folder_count==FTP_FOLDERS;
    if (ftp_folder_count) ftp_folder_next=ftp_folders[ftp_folder_count-1];
}

static u32 ftp_choose_folder(u32 row)
{
    if (row<FTP_FIRST_FOLDER) {
        if (row && !ftp_folder_more) return 1;
        ftp_scan_folders(!row);
        return ftp_show(FTP_MENU_FOLDERS,ftp_folder_count ? FTP_FIRST_FOLDER : 0);
    }
    if (row-FTP_FIRST_FOLDER>=ftp_folder_count) return 1;
    ftp_send_folder_request(ftp_folders[row-FTP_FIRST_FOLDER]);
    ftp_status_parent=FTP_MENU_FOLDERS;
    return ftp_show(FTP_MENU_STATUS,3);
}

static u32 ftp_edit_choose(u32 row)
{
    if (ftp_edit_waiting) return ftp_show(FTP_MENU_EDIT,0);
    if (row<4)
        return ftp_keyboard_begin(row,field_value(row)) ? ftp_show(FTP_MENU_INPUT,0) : 1;
    if (row!=4) return 1;
    edit_submitted=0;
    if (!ftp_address_valid(ftp_draft.address)) edit_prompt=FTP_EDIT_BAD_ADDRESS;
    else if (!ftp_draft.user[0]) edit_prompt=FTP_EDIT_BAD_USER;
    else if (!ftp_save_draft(&ftp_draft)) edit_prompt=FTP_EDIT_SAVE_FAILED;
    else edit_submitted=1;
    return ftp_show(FTP_MENU_EDIT,4);
}

static u32 ftp_return_from_switch(void)
{
    if (ftp_option==FTP_OPT_AUTO) return ftp_show(FTP_MENU_ROOT,FTP_ROOT_AUTO);
    return ftp_show(FTP_MENU_OPTIONS,ftp_option==FTP_OPT_OVERWRITE ? FTP_OPTIONS_OVERWRITE :
                    FTP_OPTIONS_LARGE);
}

static u32 confirm_option(u32 row)
{
    int saved;
    switch (ftp_option) {
    case FTP_OPT_AUTO:
        ftp_set_auto(!row);
        saved=1; /* Availability is reported by the service status. */
        break;
    case FTP_OPT_OVERWRITE:
    {
        u32 options=ftp_options();
        saved=ftp_save_options((options&~(u32)FTP_OVERWRITE)|(row ? 0 : FTP_OVERWRITE));
        break;
    }
    default: saved=ftp_set_large(!row); break;
    }
    option_save_failed=!saved;
    return ftp_return_from_switch();
}

static u32 option_on(u32 a,u32 b,u32 c,u32 d)
{ (void)a;(void)b;(void)c;(void)d; return confirm_option(0); }
static u32 option_off(u32 a,u32 b,u32 c,u32 d)
{ (void)a;(void)b;(void)c;(void)d; return confirm_option(1); }

static u32 ftp_open_switch(u32 option)
{
    u32 options=ftp_options();
    ftp_option=option;
    int enabled=option==FTP_OPT_AUTO ? ftp_auto_enabled() :
        option==FTP_OPT_OVERWRITE ? (options&FTP_OVERWRITE)!=0 : (options&FTP_LARGE)!=0;
    return ftp_show(FTP_MENU_BOOL,!enabled);
}

static u32 ftp_choose_type(u32 row)
{
    if (row<FTP_TYPE_ROWS) {
        draft_types^=1u<<row;
        option_save_failed=0;
        return ftp_show(FTP_MENU_TYPES,row);
    }
    if (row!=FTP_TYPE_ROWS) return 1;
    if (draft_types!=ftp_types()) {
        if (!ftp_set_types(draft_types)) {
            option_save_failed=1;
            return ftp_show(FTP_MENU_TYPES,row);
        }
        ftp_grid_clear_marks();
    }
    option_save_failed=0;
    return ftp_show(FTP_MENU_ROOT,FTP_ROOT_TYPES);
}

static u32 ftp_choose(u32 row)
{
    u32 job=ftp_current_job(),options=ftp_options();
    switch (ftp_view) {
    case FTP_MENU_ROOT:
        if (row==FTP_ROOT_FILES) return ftp_open_files();
        if (row==FTP_ROOT_SERVERS) return ftp_show(FTP_MENU_SERVERS,options&FTP_PROFILE_MASK);
        if (row==FTP_ROOT_AUTO) return ftp_open_switch(FTP_OPT_AUTO);
        if (row==FTP_ROOT_TYPES) {
            draft_types=ftp_types();
            option_save_failed=0;
            return ftp_show(FTP_MENU_TYPES,0);
        }
        if (row==FTP_ROOT_OPTIONS) {
            option_save_failed=0;
            return ftp_show(FTP_MENU_OPTIONS,FTP_OPTIONS_FOLDER);
        }
        if (row==FTP_ROOT_START) {
            if (!ftp_pending()) return ftp_open_files();
            ftp_start_job(FTP_JOB_UPLOAD);
        } else if (row!=FTP_ROOT_STATUS) return 1;
        ftp_status_parent=FTP_MENU_ROOT;
        return ftp_show(FTP_MENU_STATUS,3);
    case FTP_MENU_STATUS:
        if (row==5) {
            if (ftp_transferring(job)) ftp_cancel_upload();
            else if (job==FTP_JOB_NONE) {
                if (ftp_pending()) ftp_start_job(FTP_JOB_UPLOAD);
                else return ftp_open_files();
            }
        }
        return ftp_show(FTP_MENU_STATUS,3);
    case FTP_MENU_OPTIONS:
        if (row==FTP_OPTIONS_FOLDER) {
            ftp_scan_folders(1);
            return ftp_show(FTP_MENU_FOLDERS,ftp_folder_count ? FTP_FIRST_FOLDER : 0);
        }
        if (row==FTP_OPTIONS_CLEAR) return ftp_show(FTP_MENU_CLEAR,0);
        if (row==FTP_OPTIONS_OVERWRITE) return ftp_open_switch(FTP_OPT_OVERWRITE);
        if (row==FTP_OPTIONS_LARGE) return ftp_open_switch(FTP_OPT_LARGE);
        return 1;
    case FTP_MENU_TYPES:
        return ftp_choose_type(row);
    case FTP_MENU_CLEAR:
        if (row==0) return ftp_show(FTP_MENU_OPTIONS,FTP_OPTIONS_CLEAR);
        ftp_grid_clear_marks();
        ftp_clear_uploads();
        ftp_status_parent=FTP_MENU_OPTIONS;
        return ftp_show(FTP_MENU_STATUS,3);
    default: break;
    }
    if (job!=FTP_JOB_NONE) return ftp_show(ftp_view,row);
    if (ftp_view==FTP_MENU_FOLDERS) return ftp_choose_folder(row);
    if (ftp_view==FTP_MENU_SERVERS) {
        if (row==FTP_CONFIGS) {
            int found=ftp_read_draft(&ftp_draft);
            if (found<0) return 1;
            if (!found) ftp_draft=(struct ftp_config){0};
            edit_prompt=found ? FTP_EDIT_READY : FTP_EDIT_NEW;
            edit_submitted=0;
            return ftp_show(FTP_MENU_EDIT,0);
        }
        if (row>=FTP_CONFIGS || !ftp_save_options((options&~(u32)FTP_PROFILE_MASK)|row)) return 1;
        return ftp_show(FTP_MENU_ROOT,FTP_ROOT_SERVERS);
    }
    if (ftp_view==FTP_MENU_EDIT) return ftp_edit_choose(row);
    return 1;
}

static u32 pick_file(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    if (CALL(0x1063c2b3u,u32,void)()!=ROTATION_PAGE ||
        WORD(ROTATION_PAGE+0x28)!=(u32)ftp_pages[FTP_MENU_FILES].header ||
        ftp_current_job()!=FTP_JOB_NONE) return 1;
    u32 row=HALF(ROTATION_PAGE+0x16)+HALF(ROTATION_PAGE+0x18);
    if (row<ftp_photo_count) {
        if (!ftp_toggle_photo(ftp_photos[row].id)) {
            struct ftp_status status;
            ftp_get_status(&status);
            if (status.queue_full) {
                ftp_status_parent=FTP_MENU_FILES;
                return ftp_show(FTP_MENU_STATUS,3);
            }
        }
        return ftp_show(FTP_MENU_FILES,row);
    }
    if (ftp_more && row==ftp_photo_count) { ftp_scan_photos(0); return ftp_show(FTP_MENU_FILES,0); }
    if (ftp_files_older && row==ftp_photo_count+ftp_more) { ftp_scan_photos(1); return ftp_show(FTP_MENU_FILES,0); }
    return 1;
}

#define FTP_PICK(n) static u32 pick_##n(u32 a,u32 b,u32 c,u32 d) \
{ (void)a;(void)b;(void)c;(void)d;return ftp_choose(n); }
FTP_PICK(0) FTP_PICK(1) FTP_PICK(2) FTP_PICK(3)
FTP_PICK(4) FTP_PICK(5) FTP_PICK(6) FTP_PICK(7)
#undef FTP_PICK

static u32 back(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    if (ftp_view==FTP_MENU_EDIT) {
        if (ftp_current_job()==FTP_JOB_CONFIG_SAVE) return ftp_show(FTP_MENU_EDIT,0);
        for (u32 i=0;i<sizeof(ftp_draft.password);++i) ((volatile char *)ftp_draft.password)[i]=0;
        return ftp_show(FTP_MENU_SERVERS,FTP_CONFIGS);
    }
    if (ftp_view==FTP_MENU_TYPES) {
        option_save_failed=0;
        return ftp_show(FTP_MENU_ROOT,FTP_ROOT_TYPES);
    }
    if (ftp_view==FTP_MENU_BOOL) return ftp_return_from_switch();
    if (ftp_view==FTP_MENU_FOLDERS || ftp_view==FTP_MENU_CLEAR)
        return ftp_show(FTP_MENU_OPTIONS,ftp_view==FTP_MENU_FOLDERS ? FTP_OPTIONS_FOLDER :
                        FTP_OPTIONS_CLEAR);
    if (ftp_view==FTP_MENU_STATUS && ftp_status_parent!=FTP_MENU_ROOT)
        return ftp_show(ftp_status_parent,ftp_status_parent==FTP_MENU_OPTIONS ? FTP_OPTIONS_CLEAR : 0);
    if (ftp_view==FTP_MENU_FILES) return ftp_show(FTP_MENU_ROOT,FTP_ROOT_FILES);
    if (ftp_view==FTP_MENU_SERVERS) return ftp_show(FTP_MENU_ROOT,FTP_ROOT_SERVERS);
    if (ftp_view==FTP_MENU_OPTIONS) return ftp_show(FTP_MENU_ROOT,FTP_ROOT_OPTIONS);
    return ftp_show(FTP_MENU_ROOT,FTP_ROOT_STATUS);
}

static u32 open(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    struct z72_menu_page page=prepare_view(FTP_MENU_ROOT,ftp_transferring(ftp_current_job()) ?
                                           FTP_ROOT_STATUS : FTP_ROOT_FILES);
    return open_page(page.header,page.callbacks);
}

static int holds_wifi(void)
{
    return ftp_transferring(ftp_current_job()) || ftp_auto_enabled() ||
        (WORD(ROTATION_PAGE)==2 && WORD(ROTATION_PAGE+0x24) && ftp_header_owned(WORD(ROTATION_PAGE+0x28)));
}

static u32 mark_playback(u32 a,u32 b,u32 c,u32 d)
{
    (void)a;(void)b;(void)c;(void)d;
    u32 id=CALL(0x1063c7d5u,u32,u32)(0x3b10);
    return !ftp_toggle_photo(id);
}

static struct z72_playback_i_row i_row={.id=FTP_PLAYBACK_ROW_ID,.open=mark_playback};
static const struct z72_playback_i_menu i_menu={.rows=&i_row,.count=1};

static void bind_resources(u32 first,u32 first_icon)
{
    (void)first_icon;
    i_row.text=first-LABEL_COUNT+LABEL_MARK;
}

static const struct z72_menu_resources menu_resources={.bind=bind_resources,.dynamic=&dynamic_rows};

static void prepare_events(u32 events[][4],u32 present,z72_menu_callback pick)
{
    const u32 *stock=(const u32 *)WORD(0x118111bcu);
    for (u32 i=0;i<ROTATION_EVENTS;++i) {
        u32 *event=events[i];
        for (u32 col=0;col<4;++col) event[col]=stock[i*4+col];
        u32 code=event[0];
        if (code==0x257 || code==0x25c || code==0x27d || code==0x252) {
            event[1]=(u32)pick; event[2]=0; event[3]=0x430;
        }
        if (code==0x256 || code==0x271 || code==0x2cf || code==0x27f) {
            event[1]=present ? (u32)back : 0; event[2]=0; event[3]=present ? 0x430 : 0x431;
        }
    }
}

static struct z72_menu_page bind_page(u32 text,z72_open_setup_choice opener)
{
    const u32 *setup=(const u32 *)Z72_SETUP_MENU;
    const u32 *stock=(const u32 *)setup[3];
    const u32 *title=(const u32 *)WORD(0xb18545fcu+8);
    const u32 titles[]={text+LABEL_TITLE,FTP_SELECT_PHOTOS_TEXT,0x478,text+LABEL_STATUS,
                        text+LABEL_EDIT,0x492,0x30c,0x30d,text+LABEL_FORMAT};
    static const z72_menu_callback actions[]={pick_0,pick_1,pick_2,pick_3,pick_4,pick_5,pick_6,pick_7};
    first_label=text;
    open_page=opener;
    ftp_keyboard_prepare();
    z72_photo_grid_prepare();
    for (u32 view=0;view<FTP_MENU_COUNT;++view) {
        for (u32 i=0;i<6;++i) ftp_pages[view].header[i]=setup[i];
        for (u32 i=0;i<24;++i) ftp_pages[view].title[i]=title[i];
        ftp_pages[view].title[0]=titles[view];
        ftp_pages[view].title[1]=1;
        ftp_pages[view].header[2]=(u32)ftp_pages[view].title;
        ftp_pages[view].header[3]=(u32)(view==FTP_MENU_FILES ? ftp_file_rows : ftp_pages[view].rows);
        ftp_pages[view].header[4]=(u32)(view==FTP_MENU_FILES ? ftp_file_maps : ftp_pages[view].maps);
        if (view==FTP_MENU_FILES) continue;
        for (u32 row=0;row<FTP_ROWS;++row) {
            u32 *item=ftp_pages[view].rows[row];
            for (u32 i=0;i<7;++i) item[i]=stock[i];
            item[1]=item[2]=0xffffu; item[3]=0; item[6]=ftp_row_base(view)+row;
            ftp_pages[view].maps[row]=(u32)ftp_pages[view].events[row];
            prepare_events(ftp_pages[view].events[row],view,actions[row]);
        }
    }
    for (u32 row=0;row<FTP_FILE_ROWS;++row) {
        u32 *item=ftp_file_rows[row];
        for (u32 i=0;i<7;++i) item[i]=stock[i];
        item[1]=item[2]=item[5]=0xffffu; item[3]=0; item[6]=FTP_FILE_ROW_ID+row;
        ftp_file_maps[row]=(u32)ftp_file_events;
    }
    prepare_events(ftp_file_events,FTP_MENU_FILES,pick_file);
    for (u32 i=1;i<5;++i) ftp_callbacks[i]=WORD(0x10969c14u+4*i);
    ftp_callbacks[0]=(u32)ftp_page_init;
    const z72_menu_callback toggle[]={option_on,option_off};
    setup_switch_prepare(&boolean_choice,FTP_BOOL_ID,toggle,boolean_init);
    boolean_choice.title[1]=1;
    for (u32 row=0;row<2;++row)
        for (u32 i=0;i<ROTATION_EVENTS;++i) {
            u32 *event=boolean_choice.events[row][i];
            if (event[0]==0x256 || event[0]==0x271 || event[0]==0x2cf || event[0]==0x27f) {
                event[1]=(u32)back; event[2]=0; event[3]=0x430;
            }
        }
    return page_for(FTP_MENU_ROOT);
}

static u32 root_status(void) { return 0xd7u; }

static const struct z72_feature_setup setup={
    .group=Z72_SETUP_GROUP,.label_count=LABEL_COUNT,.label=label,.open=open,
    .value=root_status,.bind_page=bind_page
};

__attribute__((visibility("hidden"))) const struct z72_feature z72_ftp_upload={
    .prepare_hooks=ftp_service_prepare,.load_settings=ftp_load_settings,.install_hooks=ftp_service_install,
    .setup=&setup,.resources=&menu_resources,.playback=&z72_photo_grid_catalog,.playback_i=&i_menu,
    .menu_input=&z72_photo_grid_input,
    .photo_events=&ftp_photo_events,.holds_wifi=holds_wifi
};
