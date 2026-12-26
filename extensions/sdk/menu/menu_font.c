/* SPDX-License-Identifier: MIT */
#include "menu_font.h"
#include "features.h"
#include "feature_labels.h"

typedef z72_u32 u32;
enum { FACES=24, STYLES=18, LANGUAGES=36, HEADER=64,
       LATIN_STYLE=4, SMALL_SIZE=24, SMALL_STYLE=STYLES+Z72_FEATURE_COUNT };
#define FONT_ROOTS ((volatile u32 *)0xb1d60b58u)
#define FONT_CLASSES (*(volatile u32 *)0xb1d60b7cu)

static const void *faces[FACES+Z72_FEATURE_COUNT];
static u32 sizes[FACES+Z72_FEATURE_COUNT];
static const void *groups[STYLES+Z72_FEATURE_COUNT+1];
static unsigned char classes[STYLES+Z72_FEATURE_COUNT+1];
static unsigned char small_text[LANGUAGES][8],small_style=LATIN_STYLE;
static unsigned char languages[Z72_FEATURE_COUNT][LANGUAGES][8];

static void copy(void *dst,const void *src,u32 len)
{
    ((void *(*)(void *,const void *,u32))0x10360facu)(dst,src,len);
}

int z72_menu_fonts_ready(void)
{
    return FONT_ROOTS[0]==0x10c0bd80u && FONT_ROOTS[1]==0x10c0bde0u &&
           FONT_ROOTS[2]==0x10947290u && FONT_CLASSES==0x109472d8u;
}

static u32 face_bytes(const struct z72_menu_font *font)
{
    u32 bytes=HEADER+8+6*font->count+10+2*(font->count+1);
    for (u32 i=0;i<font->count;++i) bytes+=font->glyphs[i].bytes;
    return (bytes+3u)&~3u;
}

static const struct z72_menu_font *feature_font(const struct z72_feature *feature)
{
    if (feature->setup) return feature->setup->menu_font;
    return feature->resources ? feature->resources->menu_font : 0;
}

u32 z72_menu_fonts_bytes(void)
{
    u32 bytes=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_menu_font *font=feature_font(z72_feature_registry[i]);
        if (font) bytes+=face_bytes(font);
    }
    return bytes;
}

static void write16(unsigned char *p,u32 v) { p[0]=v; p[1]=v>>8; }
static void write32(unsigned char *p,u32 v) { write16(p,v); write16(p+2,v>>16); }

/* A native Unicode map followed by one run of 16-bit outline offsets. */
static void build_face(unsigned char *data,const struct z72_menu_font *font)
{
    const u32 count=font->count;
    unsigned char *map=data+HEADER,*index=map+8+6*count,*outlines=index+10+2*(count+1);
    copy(data,(const void *)0x109e2fe2u,HEADER);
    write32(data+0x28,HEADER);
    write32(data+0x2c,index-data);
    write32(data+0x30,outlines-data);
    for (u32 i=0x34;i<HEADER;i+=4) write32(data+i,0);
    write16(map,1); write32(map+2,6); write16(map+6,count);
    write16(index,1); write16(index+2,0); write32(index+4,0); write16(index+8,count+1);
    u32 offset=0;
    for (u32 i=0;i<count;++i) {
        const struct z72_menu_glyph *glyph=&font->glyphs[i];
        unsigned char *entry=map+8+6*i;
        write16(entry,glyph->character); write16(entry+2,i); write16(entry+4,i!=0);
        write16(index+10+2*i,offset);
        copy(outlines+offset,(const void *)glyph->address,glyph->bytes);
        offset+=glyph->bytes;
    }
    write16(index+10+2*count,offset);
}

void z72_menu_fonts_install(unsigned char *storage,unsigned char *styles)
{
    copy(faces,(const void *)FONT_ROOTS[0],FACES*sizeof(*faces));
    copy(sizes,(const void *)FONT_ROOTS[1],FACES*sizeof(*sizes));
    copy(groups,(const void *)FONT_ROOTS[2],STYLES*sizeof(*groups));
    copy(classes,(const void *)FONT_CLASSES,STYLES);
    u32 label=Z72_FIRST_FEATURE_LABEL,added=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_menu_font *font=feature_font(z72_feature_registry[i]);
        if (font) {
            u32 style=styles[label],size=face_bytes(font);
            build_face(storage,font);
            faces[FACES+added]=storage;
            sizes[FACES+added]=size;
            copy(languages[added],groups[style],sizeof(languages[added]));
            languages[added][8][0]=languages[added][9][0]=FACES+added;
            groups[STYLES+added]=languages[added];
            classes[STYLES+added]=classes[style];
            for (u32 n=0;n<font->label_count;++n)
                styles[label+font->labels[n]]=STYLES+added;
            storage+=size;
            ++added;
        }
        label+=z72_feature_label_count(i);
    }
    /* Use the stock Latin face for filenames. Localized menu faces can lack the underscore. */
    _Static_assert(SMALL_STYLE<256,"Styles are stored in one byte");
    copy(small_text,groups[LATIN_STYLE],sizeof(small_text));
    for (u32 i=0;i<LANGUAGES;++i) small_text[i][1]=SMALL_SIZE;
    groups[SMALL_STYLE]=small_text;
    classes[SMALL_STYLE]=classes[LATIN_STYLE];
    small_style=SMALL_STYLE;
    __asm__ volatile("dmb sy" ::: "memory");
    FONT_ROOTS[0]=(u32)faces;
    FONT_ROOTS[1]=(u32)sizes;
    FONT_ROOTS[2]=(u32)groups;
    FONT_CLASSES=(u32)classes;
}

unsigned char z72_menu_small_style(void) { return small_style; }
