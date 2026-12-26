/* SPDX-License-Identifier: MIT */
enum {
    PIXEL_CAL_HUD_SLOT=1198, PIXEL_CAL_HUD_ID=0x2f1bu,
    PIXEL_CAL_HUD_ROOT=0xb202ce28u, PIXEL_CAL_HUD_POOL=0xb202ce20u,
    PIXEL_CAL_HUD_RESULT_MS=3000, PIXEL_SERIES_HUD_RESULT_MS=10000,
    PIXEL_SERIES_TEXT_UNITS=32
};
static z72_u32 pixel_cal_hud_text,pixel_cal_hud_finished_at,pixel_cal_hud_object;
/* Why a normal series stopped: text ID | shot<<8 | shots<<16. Zero after a complete series
 * or one the user ended. */
static z72_u32 pixel_series_failure;
static z72_u32 pixel_series_shown_at; /* GUI task: the failure whose text is on screen. */
static struct z72_menu_dynamic_text pixel_series_label={.rows=1,.units=PIXEL_SERIES_TEXT_UNITS};

static void pixel_series_failed(unsigned text,unsigned shot,unsigned shots)
{
    if (!pixel_series_failure) pixel_series_failure=text|(shot<<8)|(shots<<16);
}

static void pixel_series_hud_finish(void)
{
    z72_u32 failure=pixel_series_failure;
    if (!failure || z72_photo_powering_off()) return;
    PIXEL_STORE(pixel_cal_hud_finished_at,pixel_tick());
    PIXEL_STORE(pixel_cal_hud_text,failure&255u);
}

static int pixel_series_text(unsigned text)
{
    return text>=PIXEL_SERIES_START_TEXT && text<=PIXEL_SERIES_GROUP_TEXT;
}

static unsigned pixel_series_number(unsigned short *out,unsigned value)
{
    /* Shot numbers have at most two digits. */
    unsigned tens=0,used=0;
    while (value>=10) {
        value-=10;
        ++tens;
    }
    if (tens) out[used++]=(unsigned short)(u'0'+tens);
    out[used++]=(unsigned short)(u'0'+value);
    return used;
}

/* GUI task: write the message in the menu language and return its text ID. */
__attribute__((noinline)) static z72_u32 pixel_series_publish(unsigned text)
{
    z72_u32 failure=PIXEL_LOAD(pixel_series_failure);
    unsigned short message[PIXEL_SERIES_TEXT_UNITS+1];
    struct z72_menu_text_edit edit;
    z72_menu_text_begin(&edit,&pixel_series_label);
    const unsigned short *label=pixel_label(edit.language==8 ? 1u : edit.language==9 ? 2u : 0u,text);
    unsigned used=0;
    for (;*label && used+5<=PIXEL_SERIES_TEXT_UNITS;++label) {
        if (*label!=u'#') {
            message[used++]=*label;
            continue;
        }
        used+=pixel_series_number(message+used,(failure>>8)&63u);
        message[used++]=u'/';
        used+=pixel_series_number(message+used,(failure>>16)&63u);
    }
    message[used]=0;
    z72_u32 id=z72_menu_text_put(&edit,message);
    z72_menu_text_end(&edit);
    return id;
}

static void pixel_cal_hud_finish(unsigned result)
{
    if (z72_photo_powering_off()) {
        PIXEL_STORE(pixel_cal_hud_text,0);
        return;
    }
    PIXEL_STORE(pixel_cal_hud_finished_at,pixel_tick());
    PIXEL_STORE(pixel_cal_hud_text,PIXEL_CAL_ARMED_TEXT+result-1u);
}

/* Called by the live GUI task. The calibration worker only publishes a
 * text ID; the native LCD container owns the widget and its font cache. */
__attribute__((noinline)) static void pixel_cal_hud_update(z72_u32 output_before)
{
    if (z72_photo_powering_off()) return;
    z72_u32 text=PIXEL_LOAD(pixel_cal_hud_text);
    int series=pixel_series_text(text);
    if (text && text<PIXEL_HUD_PREPARE && pixel_tick()-PIXEL_LOAD(pixel_cal_hud_finished_at)>=
            (series ? PIXEL_SERIES_HUD_RESULT_MS : PIXEL_CAL_HUD_RESULT_MS)) text=0;
    /* A saved mode can start a series after the menu text failed to load. */
    if (series && !pixel_series_label.storage) text=0;
    if (!text && !pixel_cal_hud_object) return;

    z72_u32 pool=WORD(PIXEL_CAL_HUD_POOL);
    if (!pixel_ram_range(pool,12) || (unsigned short)HALF(pool+4)<=PIXEL_CAL_HUD_SLOT) {
        pixel_cal_hud_object=0;
        return;
    }
    z72_u32 slots=WORD(pool+8);
    if (!pixel_ram_range(slots,4*(PIXEL_CAL_HUD_SLOT+1u))) {
        pixel_cal_hud_object=0;
        return;
    }
    z72_u32 object=WORD(slots+4*PIXEL_CAL_HUD_SLOT);
    if (object && (object!=pixel_cal_hud_object || !pixel_ram_range(object,0x140u) ||
                   WORD(object)!=PIXEL_CAL_HUD_ID || WORD(object+0x48)!=PIXEL_CAL_HUD_ROOT)) {
        pixel_cal_hud_object=0;
        return;
    }
    if (output_before!=Z72_LCD_OUTPUT || (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)!=Z72_LCD_OUTPUT) return;
    if (!pixel_hud_visible()) text=0;
    if (!object && !text) return;
    unsigned label=text;
    if (text) text=series ? pixel_series_label.first : pixel_text_id(text);
    if (object && !WORD(object+0x44) && !!WORD(object+0x28)==!!text &&
        (!text || WORD(object+8)==text) &&
        (!text || !series || pixel_series_shown_at==PIXEL_LOAD(pixel_cal_hud_finished_at))) return;
    if (z72_display_work_pending() || !CALL(0x1052336bu,z72_u32,void)()) return;
    if (text && series) {
        pixel_series_shown_at=PIXEL_LOAD(pixel_cal_hud_finished_at);
        text=pixel_series_publish(label);
    }

    if (!object) {
        object=CALL(0x10634623u,z72_u32,z72_u32,z72_u32,z72_u32)(pool,0,PIXEL_CAL_HUD_SLOT);
        if (!object) return;
        pixel_cal_hud_object=object;
        WORD(object)=PIXEL_CAL_HUD_ID;
        HALF(object+4)=2;
        WORD(object+8)=text;
        WORD(object+0xc)=1; /* Read-only ID in the localized text table. */
        WORD(object+0x98)=WORD(object+0x10)=180u|(70u<<16);
        WORD(object+0x9c)=WORD(object+0x14)=540u|(104u<<16);
        WORD(object+0x18)=0; /* Centered native text. */
        WORD(object+0x28)=0;
        WORD(object+0x2c)=1;
        WORD(object+0x34)=0x1000;
        WORD(object+0x38)=1;
        /* Transparent RGBA makes the stock text painter clear its rectangle
         * before changing text or hiding. Background flag 0x1000 skips it. */
        WORD(object+0x3c)=2;
        WORD(object+0x40)=0;
        WORD(object+0x48)=PIXEL_CAL_HUD_ROOT;
        CALL(0x1065101bu,void,z72_u32)(object);
        CALL(0x1065109bu,z72_u32,z72_u32,z72_u32)(object,1);
        CALL(0x10635cebu,z72_u32,z72_u32,z72_u32)(PIXEL_CAL_HUD_ROOT,object);
    }
    if (text) CALL(0x106361c9u,z72_u32,z72_u32,z72_u32,z72_u32)(object,text,1);
    CALL(0x106361b7u,z72_u32,z72_u32,z72_u32)(object,text!=0);
    if (!z72_photo_powering_off() && CALL(0x1052273fu,z72_u32,void)() &&
        !z72_photo_powering_off() && !z72_display_work_pending() &&
        (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)==Z72_LCD_OUTPUT && pixel_hud_visible())
        CALL(0x105218bbu,void,void)();
}
