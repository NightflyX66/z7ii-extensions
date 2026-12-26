/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_AF_PICKER_H
#define Z72_PHOTO_AF_PICKER_H
#include "photo_af.h"

/* Reuse the same filtered area list and global subject preference as f2.
 * Native subject-specific targets never enter the area row. */
enum { AF_COLUMNS=4,AF_STRIDE=AF_COLUMNS+2,AF_TILES=2*AF_STRIDE };
static const unsigned char af_subjects[]={1,2,3,5,4,6,0};
enum { AF_SUBJECTS=sizeof(af_subjects),AF_OFF=AF_SUBJECTS-1 };

struct af_picker {
    z72_u32 area_count,subject_count,area,subject,row;
    z72_u32 original_area,original_subject,draft;
    z72_u32 areas[Z72_AF_CHOICES];
    unsigned char subjects[AF_SUBJECTS];
};

static void af_picker_area(struct af_picker *p,z72_u32 index)
{
    z72_u32 id=p->areas[index];
    int compatible=id==Z72_AF_SMALL || id==Z72_AF_LARGE || id==Z72_AF_C1 ||
                   id==Z72_AF_C2 || id==Z72_AF_AUTO;
    p->area=index;
    p->subject_count=0;
    p->subject=AF_SUBJECTS;
    for (z72_u32 i=0;i<AF_SUBJECTS;++i) {
        if (i!=AF_OFF && (!compatible || !af_detection_badge(af_subjects[i]))) continue;
        if (af_subjects[i]==p->draft || (i==AF_OFF && p->subject==AF_SUBJECTS))
            p->subject=p->subject_count;
        p->subjects[p->subject_count++]=i;
    }
}

static int af_picker_open(struct af_picker *p)
{
    p->area_count=z72_photo_af_available_targets(p->areas);
    if (!p->area_count) return 0;
    p->row=0;
    p->draft=af_detection_subject();
    af_picker_area(p,z72_photo_af_index(p->areas,p->area_count));
    p->original_area=p->area;
    p->original_subject=p->subjects[p->subject];
    return 1;
}

static void af_picker_choose(struct af_picker *p,z72_u32 row,z72_u32 index)
{
    p->row=row;
    if (!row) af_picker_area(p,index);
    else if (p->subject_count>1) {
        p->subject=index;
        p->draft=af_subjects[p->subjects[index]];
    }
}

static void af_picker_step(struct af_picker *p,z72_u32 row,int right)
{
    z72_u32 index=row ? p->subject : p->area;
    z72_u32 count=row ? p->subject_count : p->area_count;
    if (right) index=index+1<count ? index+1 : 0;
    else index=index ? index-1 : count-1;
    af_picker_choose(p,row,index);
}

static int af_picker_apply(const struct af_picker *p)
{
    z72_u32 previous=z72_photo_af_current();
    if (!z72_photo_af_select(p->areas[p->area])) return 0;
    /* A locked row suspends detection without clearing the stored preference. */
    if (p->subject_count==1 || af_detection_subject()==p->draft || af_detection_save(p->draft)) return 1;
    z72_photo_af_select(previous);
    return 0;
}
#endif
