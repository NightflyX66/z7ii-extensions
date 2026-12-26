/* SPDX-License-Identifier: MIT */
#include "stamp.h"

static const struct {
    const char *format;
    uint32_t color;
    uint8_t size,font;
} presets[]={
    [STAMP_DATE]={"'YY MM DD",0xff962bu,3,STAMP_SEGMENTS},
    [STAMP_DATE_TIME]={"'YY MM DD HH:mm",0xff962bu,3,STAMP_SEGMENTS},
    [STAMP_MINIMAL]={"YYYY-MM-DD",0xffffffu,2,STAMP_MONO},
    [STAMP_RECORD]={"YYYY.MM.DD  HH:mm:ss",0xffffffu,3,STAMP_MONO},
};

static int equal(const char *a,const char *b)
{
    while (*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}

static int prefix(const char *p,const char *word)
{
    while (*word && *word==*p) { ++p; ++word; }
    return !*word;
}

static unsigned piece_width(unsigned c)
{
    if (c==STAMP_YEAR) return 4;
    return c>=STAMP_YEAR_SHORT && c<=STAMP_SECOND ? 2 : 1;
}

static int format(const char *value,char *out)
{
    static const char *const fields[]={"YYYY","YY","MM","DD","HH","mm","ss"};
    unsigned count=0,width=0,has_field=0;
    while (*value) {
        if (count==STAMP_FORMAT_BYTES-1) return 0;
        unsigned field=0;
        while (field<sizeof(fields)/sizeof(*fields) && !prefix(value,fields[field])) ++field;
        if (field<sizeof(fields)/sizeof(*fields)) {
            out[count++]=(char)(field+1);
            width+=piece_width(field+1);
            value+=piece_width(field+1);
            has_field=1;
        } else {
            char c=*value++;
            if (c!=' ' && c!='-' && c!='.' && c!='/' && c!=':' && c!='\'') return 0;
            out[count++]=c;
            ++width;
        }
        if (width>28) return 0;
    }
    out[count]=0;
    return has_field;
}

/* The still JPEG LUT uses full-range Y and interleaved Cb, Cr. */
void z72_stamp_set_color(struct stamp_style *style,uint32_t rgb)
{
    int r=(rgb>>16)&255,g=(rgb>>8)&255,b=rgb&255;
    style->y=(77*r+150*g+29*b+128)>>8;
    style->cb=(32768-43*r-85*g+128*b+127)>>8;
    style->cr=(32768+128*r-107*g-21*b+127)>>8;
}

uint32_t z72_stamp_preset(unsigned choice,struct stamp_style *style)
{
    *style=(struct stamp_style){0};
    style->horizontal=style->vertical=100;
    style->margin=2;
    style->enabled=choice>=STAMP_DATE && choice<=STAMP_RECORD;
    if (!style->enabled) choice=STAMP_DATE_TIME;
    format(presets[choice].format,style->format);
    z72_stamp_set_color(style,presets[choice].color);
    style->size=presets[choice].size;
    style->font=presets[choice].font;
    style->opacity=255;
    return presets[choice].color;
}

static int percent(const char *text,unsigned low,unsigned high,uint8_t *out)
{
    unsigned n=0,digits=0;
    while (*text>='0' && *text<='9' && digits<3) { n=n*10+*text++-'0'; ++digits; }
    if (!digits || (*text && !equal(text,"%")) || n<low || n>high) return 0;
    *out=(uint8_t)n;
    return 1;
}

static int color(const char *text,uint32_t *value)
{
    if (*text++!='#') return 0;
    uint32_t rgb=0;
    for (unsigned i=0;i<6;++i) {
        unsigned c=(unsigned char)*text++;
        if (c>='0' && c<='9') c-='0';
        else if ((c|32u)>='a' && (c|32u)<='f') c=(c|32u)-'a'+10;
        else return 0;
        rgb=(rgb<<4)|c;
    }
    if (*text) return 0;
    *value=rgb;
    return 1;
}

static int option(const char *value,const char *const *names,unsigned count,uint8_t *out)
{
    for (unsigned i=0;i<count;++i) {
        if (equal(value,names[i])) { *out=(uint8_t)i; return 1; }
    }
    return 0;
}

static char *trim(char *first,char *last)
{
    while (first<last && (*first==' ' || *first=='\t')) ++first;
    while (last>first && (last[-1]==' ' || last[-1]=='\t' || last[-1]=='\r')) --last;
    *last=0;
    return first;
}

int z72_stamp_parse(char *text,struct stamp_style *out,uint32_t *rgb)
{
    static const char *const keys[]={"format","font","color","opacity","size","position","margin","glow"};
    static const char *const fonts[]={"seven-segment","mono"};
    static const char *const positions[]={"bottom-right","bottom-left","top-right","top-left"};
    static const char *const toggles[]={"off","on"};
    struct stamp_style style;
    uint32_t parsed_rgb=z72_stamp_preset(STAMP_DATE_TIME,&style);
    unsigned seen=0;
    if ((unsigned char)text[0]==0xef && (unsigned char)text[1]==0xbb &&
        (unsigned char)text[2]==0xbf) text+=3;
    while (*text) {
        char *end=text;
        while (*end && *end!='\n') ++end;
        char *next=*end ? end+1 : end;
        char *key=trim(text,end);
        text=next;
        if (!*key || *key=='#') continue;
        char *separator=key;
        while (*separator && *separator!='=') ++separator;
        if (!*separator) return 0;
        char *value=separator+1;
        end=value;
        while (*end) ++end;
        key=trim(key,separator);
        value=trim(value,end);
        unsigned field=0;
        while (field<sizeof(keys)/sizeof(*keys) && !equal(key,keys[field])) ++field;
        if (field==sizeof(keys)/sizeof(*keys) || (seen&(1u<<field))) return 0;
        seen|=1u<<field;
        uint8_t opacity,position;
        switch (field) {
        case 0: if (!format(value,style.format)) return 0; break;
        case 1: if (!option(value,fonts,2,&style.font)) return 0; break;
        case 2: if (!color(value,&parsed_rgb)) return 0; break;
        case 3:
            if (!percent(value,1,100,&opacity)) return 0;
            style.opacity=(opacity*255u+50u)/100u;
            break;
        case 4: if (!percent(value,1,6,&style.size)) return 0; break;
        case 5:
            if (!option(value,positions,4,&position)) return 0;
            style.horizontal=(position&1u) ? 0 : 100;
            style.vertical=(position&2u) ? 0 : 100;
            break;
        case 6: if (!percent(value,0,15,&style.margin)) return 0; break;
        case 7: if (!option(value,toggles,2,&style.glow)) return 0; break;
        }
    }
    if (!(seen&1u)) return 0;
    if (seen&(1u<<2)) z72_stamp_set_color(&style,parsed_rgb);
    *rgb=parsed_rgb;
    *out=style;
    return 1;
}
