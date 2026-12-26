/* SPDX-License-Identifier: MIT */
#include "feature_labels.h"
#include "features.h"
#include "menu_font.h"
#include "value_pictures.h"

typedef z72_u32 u32;
enum { LANGUAGES=36, STYLE_TEMPLATE=0x2cb, LATIN_STYLE=4 };
enum {
    ICON_ATLAS_ROOT=0xb18107acu, ICON_ATLAS_CAPACITY=0xb181079cu,
    /* C 1.70 live-view AF-area switching verified on camera at this total. */
    LIVE_VIEW_ICON_LIMIT=5683u
};

z72_u32 z72_feature_icon_limit(void)
{
    if (*(const volatile u32 *)ICON_ATLAS_ROOT!=Z72_FACTORY_ICON_TABLE) return 0;
    u32 capacity=*(const volatile u32 *)ICON_ATLAS_CAPACITY;
    return capacity<LIVE_VIEW_ICON_LIMIT ? capacity : LIVE_VIEW_ICON_LIMIT;
}

struct menu_text_tables {
    u32 *offset_tables[LANGUAGES];
    unsigned char *attributes[LANGUAGES];
    u32 storage[];
};

static struct menu_text_tables *published;

static struct z72_menu_dynamic_text *dynamic_block(u32 i)
{
    const struct z72_menu_resources *resources=z72_feature_registry[i]->resources;
    return resources ? resources->dynamic : 0;
}

static int resource_help(const struct z72_feature *feature,u32 label)
{
    const struct z72_feature_setup *setup=feature->setup;
    const struct z72_menu_resources *resources=feature->resources;
    u32 titles=setup ? (setup->label_count ? setup->label_count : 1u) : 0u;
    return resources && resources->help && label>=titles+resources->help;
}

static u32 style_source(const struct z72_feature *feature,u32 label,u32 style)
{
    const struct z72_feature_setup *setup=feature->setup;
    return style==Z72_LABEL_STYLE_HELP || (setup && setup->help && label==setup->help) ||
        resource_help(feature,label) ? Z72_HELP_STYLE_TEMPLATE : STYLE_TEMPLATE;
}

static u32 label_bytes(const unsigned short *text)
{
    u32 length=0;
    while (text[length]) ++length;
    return length*sizeof(*text);
}

int z72_feature_labels_install(void)
{
    volatile u32 *roots=(volatile u32 *)0xb1d60b68u;
    const unsigned char *const *texts=(const unsigned char *const *)0x116bd1c0u;
    const unsigned char *styles=(const unsigned char *)0x1107cb04u;
    const u32 *const *offsets=(const u32 *const *)0x116bd130u;
    const unsigned char *const *attrs=(const unsigned char *const *)0x116bd250u;
    if (roots[0]!=(u32)texts || roots[1]!=(u32)styles ||
        roots[2]!=(u32)offsets || roots[3]!=(u32)attrs) return 0;

    u32 total=Z72_FIRST_FEATURE_LABEL;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) total+=z72_feature_label_count(i);
    const u32 static_end=total;
    u32 dynamic_bytes=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        struct z72_menu_dynamic_text *block=dynamic_block(i);
        if (!block) continue;
        if (total==static_end) ++total;
        block->first=total;
        total+=block->rows+1;
        dynamic_bytes+=block->rows*block->units*sizeof(unsigned short);
    }
    u32 offset_bytes=LANGUAGES*(total+1u)*sizeof(u32);
    u32 table_bytes=sizeof(struct menu_text_tables)+offset_bytes+(1u+LANGUAGES)*total;
    table_bytes=(table_bytes+1u)&~1u; /* UTF-16 text follows the attribute tables. */
    /* Share the menu service lifetime/allocation with the native icon atlas. */
    u32 icons=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_menu_resources *r=z72_feature_registry[i]->resources;
        if (r) icons+=r->icons;
    }
    icons+=z72_value_picture_resources.icons;
    if (icons && (*(const volatile u32 *)ICON_ATLAS_ROOT!=Z72_FACTORY_ICON_TABLE ||
        *(const volatile u32 *)ICON_ATLAS_CAPACITY<Z72_FACTORY_ICON_COUNT+icons)) return 0;
    u32 bytes=table_bytes;
    for (u32 lang=0;lang<LANGUAGES;++lang) {
        for (u32 i=0;i<Z72_FEATURE_COUNT;++i)
            for (u32 n=0;n<z72_feature_label_count(i);++n)
                bytes+=label_bytes(z72_feature_setup_label(i,lang,n));
    }
    const u32 dynamic_offset=bytes;
    bytes+=dynamic_bytes;
    const u32 atlas_offset=(bytes+3u)&~3u;
    if (icons) bytes=atlas_offset+(Z72_FACTORY_ICON_COUNT+icons)*sizeof(struct z72_icon_resource);
    const u32 font_offset=(bytes+3u)&~3u;
    const u32 font_bytes=z72_menu_fonts_bytes();
    if (font_bytes) {
        if (!z72_menu_fonts_ready()) return 0;
        bytes=font_offset+font_bytes;
    }
    struct menu_text_tables *tables=((void *(*)(u32,u32))0x1034fe31u)(bytes,0);
    if (!tables) return 0;
    void *(*copy)(void *,const void *,u32)=(void *)0x10360facu;
    unsigned char *style=(unsigned char *)tables->storage+offset_bytes;
    unsigned char *text=(unsigned char *)tables+table_bytes;
    copy(style,styles,Z72_FACTORY_LABEL_COUNT);
    u32 style_id=Z72_FACTORY_LABEL_COUNT;
    style[style_id++]=styles[STYLE_TEMPLATE];
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature_setup *setup=z72_feature_registry[i]->setup;
        for (u32 n=0;n<z72_feature_label_count(i);++n) {
            u32 selected=setup && setup->label_styles && n<setup->label_count ? setup->label_styles[n] : 0;
            u32 template=style_source(z72_feature_registry[i],n,selected);
            style[style_id++]=template==Z72_HELP_STYLE_TEMPLATE || !selected ? styles[template] : selected;
        }
    }
    for (;style_id<total;++style_id) style[style_id]=styles[STYLE_TEMPLATE];
    for (u32 lang=0;lang<LANGUAGES;++lang) {
        u32 *index=tables->offset_tables[lang]=tables->storage+lang*(total+1u);
        unsigned char *attr=tables->attributes[lang]=style+(1u+lang)*total;
        copy(index,offsets[lang],(Z72_FACTORY_LABEL_COUNT+1u)*sizeof(u32));
        copy(attr,attrs[lang],Z72_FACTORY_LABEL_COUNT);
        attr[Z72_FACTORY_LABEL_COUNT]=attrs[lang][STYLE_TEMPLATE];
        u32 id=Z72_FIRST_FEATURE_LABEL;
        for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
            const struct z72_feature_setup *setup=z72_feature_registry[i]->setup;
            for (u32 n=0;n<z72_feature_label_count(i);++n,++id) {
                const unsigned short *label=z72_feature_setup_label(i,lang,n);
                u32 length=label_bytes(label);
                index[id]=(u32)text-(u32)texts[lang];
                copy(text,label,length);
                text+=length;
                u32 selected=setup && setup->label_styles && n<setup->label_count ? setup->label_styles[n] : 0;
                attr[id]=attrs[lang][style_source(z72_feature_registry[i],n,selected)];
            }
        }
        const u32 end=(u32)text-(u32)texts[lang];
        for (;id<total;++id) {
            index[id]=end;
            attr[id]=attrs[lang][STYLE_TEMPLATE];
        }
        index[total]=end;
    }
    unsigned short *buffer=(void *)((unsigned char *)tables+dynamic_offset);
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        struct z72_menu_dynamic_text *block=dynamic_block(i);
        if (!block) continue;
        block->storage=buffer;
        buffer+=block->rows*block->units;
    }
    if (icons) {
        struct z72_icon_resource *atlas=(void *)((unsigned char *)tables+atlas_offset);
        u32 id=Z72_FACTORY_ICON_COUNT;
        copy(atlas,(const void *)Z72_FACTORY_ICON_TABLE,id*sizeof(*atlas));
        for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
            const struct z72_menu_resources *r=z72_feature_registry[i]->resources;
            if (r && r->icons) {
                copy(atlas+id,r->images,r->icons*sizeof(*atlas));
                id+=r->icons;
            }
        }
        if (z72_value_picture_resources.icons)
            copy(atlas+id,z72_value_picture_resources.images,z72_value_picture_resources.icons*sizeof(*atlas));
        __atomic_store_n((volatile u32 *)ICON_ATLAS_ROOT,(u32)atlas,__ATOMIC_RELEASE);
    }
    if (font_bytes) z72_menu_fonts_install((unsigned char *)tables+font_offset,style);
    /* Both table generations contain identical factory entries. The published
     * allocation is owned by the menu service until the next power cycle. */
    __asm__ volatile("dmb sy" ::: "memory");
    roots[1]=(u32)style;
    roots[2]=(u32)tables->offset_tables;
    roots[3]=(u32)tables->attributes;
    published=tables;
    __asm__ volatile("dmb sy" ::: "memory");
    return 1;
}

void z72_menu_text_begin(struct z72_menu_text_edit *edit,struct z72_menu_dynamic_text *block)
{
    u32 language=((u32 (*)(void))0x1073b8a1u)();
    if (language>=LANGUAGES) language=1;
    const u32 *texts=(const u32 *)0x116bd1c0u;
    *edit=(struct z72_menu_text_edit){
        .block=block,.offsets=published->offset_tables[language]+block->first,
        .base=(u32)block->storage-texts[language],.language=language
    };
}

u32 z72_menu_text_put(struct z72_menu_text_edit *edit,const unsigned short *label)
{
    struct z72_menu_dynamic_text *block=edit->block;
    u32 row=edit->row;
    if (row>=block->rows) return block->first+block->rows;
    u32 length=0,latin=1;
    edit->offsets[row]=edit->base+2*edit->used;
    while (length<block->units && label[length]) {
        latin&=label[length]<128u;
        block->storage[edit->used++]=label[length++];
    }
    unsigned char *styles=(unsigned char *)(*(volatile u32 *)0xb1d60b6cu);
    unsigned char latin_style=block->latin_style ? block->latin_style : LATIN_STYLE;
    styles[block->first+row]=latin ? latin_style : ((const unsigned char *)0x1107cb04u)[STYLE_TEMPLATE];
    ++edit->row;
    return block->first+row;
}

void z72_menu_text_end(struct z72_menu_text_edit *edit)
{
    for (u32 row=edit->row;row<=edit->block->rows;++row)
        edit->offsets[row]=edit->base+2*edit->used;
}
