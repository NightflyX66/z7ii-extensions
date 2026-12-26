/* SPDX-License-Identifier: MIT */
#include "wide.h"
#include "subject_icons.h"
#include "photo_af.h"
#include "photo_menu.h"
#include "subject_af.h"
#include "extension_settings.h"

/* Detection belongs to the photo profile, not to the current AF rectangle.
 * 0/1/2 use Nikon's native Off/People/Animals subtypes. Higher IDs match
 * the existing WIDEAF subject encoding and never go into a Nikon property. */
enum { INHERIT=WIDE_SUBJECT_COUNT };
static const struct wide_subject_provider *providers[WIDE_SUBJECT_COUNT];
static const struct wide_subject_provider *active;
static u32 selected,active_area,retry_after;
static int inherit;

int wide_register_subject(unsigned id,const struct wide_subject_provider *provider)
{
    if (id<WIDE_SUBJECT_BIRDS || id>=WIDE_SUBJECT_COUNT || providers[id] ||
        !provider || !provider->prepare || !provider->detector) return 0;
    providers[id]=provider;
    return 1;
}

const struct wide_subject_provider *wide_subject_provider(unsigned id)
{
    return id<WIDE_SUBJECT_COUNT ? providers[id] : 0;
}

static u32 property(u32 id) { return CALL(0x1063c7d5u,u32,u32)(id); }
static int valid(u32 id) { return id<=INHERIT; }
static struct extension_settings_file file=Z72_EXTENSION_SETTINGS("AFDETECT",0x31444641u,valid);
static const u32 defaults[]={INHERIT};

static void stop_detection(void)
{
    if (active) z72_subject_af_set(active->detector,0);
    active=0;
    active_area=0;
}

static int restore(const u32 *words,u32 count)
{
    (void)count;
    stop_detection();
    retry_after=0;
    inherit=words[0]==INHERIT;
    selected=inherit ? 0 : words[0];
    return 1;
}
static const struct extension_settings_profile profiles[]={
    {.file=&file,.defaults=defaults,.count=1,.restore=restore},
    {0}
};

u32 af_detection_subject(void) { return selected; }

static u32 legacy_subject(u32 area)
{
    if (area==Z72_SUBJECT_AF_WIDE) {
        u32 preset=wide_legacy_subject();
        if (preset!=INHERIT) return preset;
    }
    if (area!=Z72_SUBJECT_AF_AUTO && area!=Z72_SUBJECT_AF_WIDE) return 0;
    u32 native=property(area==Z72_SUBJECT_AF_WIDE ? Z72_SUBJECT_AF_WIDE_SUBJECT : Z72_SUBJECT_AF_AUTO_SUBJECT);
    if (native==Z72_SUBJECT_AF_BACKING)
        for (u32 id=WIDE_SUBJECT_BIRDS;id<WIDE_SUBJECT_COUNT;++id)
            if (providers[id] && providers[id]->legacy_area==area) return id;
    return native<=2 ? native : 0;
}

static int set_subject(u32 area,u32 id)
{
    const struct wide_subject_provider *next=wide_subject_provider(id);
    u32 prop=area==Z72_SUBJECT_AF_WIDE ? Z72_SUBJECT_AF_WIDE_SUBJECT : Z72_SUBJECT_AF_AUTO_SUBJECT;
    u32 backing=next ? Z72_SUBJECT_AF_BACKING : id;
    if (active && (active!=next || area!=active_area)) stop_detection();
    if (next && !active && !next->prepare()) return 0;
    if (property(prop)!=backing) {
        CALL(0x1063c7e1u,void,u32,u32)(prop,backing);
        if (property(prop)!=backing) return 0;
    }
    if (next && !active) {
        z72_subject_af_set(next->detector,area);
        active=next;
        active_area=area;
    }
    return 1;
}

static int apply_detection(u32 area,u32 id)
{
    if ((area!=Z72_SUBJECT_AF_WIDE && area!=Z72_SUBJECT_AF_AUTO) ||
        !z72_subject_af_focus_supported(property(Z72_SUBJECT_AF_FOCUS))) {
        stop_detection();
        return 1;
    }
    /* Tracking uses the native Auto-area bank but owns the reticle. Never
     * feed it a detector's backing People subtype. W (Q) returns to Auto. */
    if (area==Z72_SUBJECT_AF_AUTO && z72_photo_af_selected_target()==Z72_AF_TRACK) id=0;
    if (id>=WIDE_SUBJECT_BIRDS && !wide_subject_provider(id)) id=0;
    return set_subject(area,id);
}

void z72_af_detection_update(void)
{
    if (z72_photo_af_movie()) {
        stop_detection();
        return;
    }
    u32 area=property(Z72_SUBJECT_AF_AREA);
    if (inherit) {
        selected=legacy_subject(area);
        inherit=0;
        z72_photo_menu_refresh_status(&af_detection_menu);
    }
    /* A busy worker or unavailable property must not restart a detector
     * on every live-view frame. Retry from a neutral backing subtype. */
    if (retry_after && (int)(z72_subject_af_tick()-retry_after)<0) return;
    retry_after=0;
    if (!apply_detection(area,selected)) {
        stop_detection();
        set_subject(area,0);
        retry_after=z72_subject_af_tick()+1000u;
    }
}

static u32 native_subject_icons;
static void bind_icons(u32 first,u32 icon)
{
    (void)first;
    native_subject_icons=icon;
}
static const struct z72_icon_resource images[]={
    {0,sizeof(people_badge),{0,0},people_badge},
    {0,sizeof(animal_badge),{0,0},animal_badge}
};
static const struct z72_menu_resources resources={.icons=2,.images=images,.bind=bind_icons};

u32 af_detection_badge(u32 id)
{
    if (!id || id>=WIDE_SUBJECT_COUNT) return 0;
    if (id<WIDE_SUBJECT_BIRDS) return native_subject_icons+id-1;
    return providers[id] ? providers[id]->icon : 0;
}

u32 z72_af_detection_icon(void)
{
    /* A saved preference can outlive a compatible area. Show only a detector
     * actually routed to this AF bank, never its People backing subtype. */
    if (!selected || z72_photo_af_movie() ||
        !z72_subject_af_focus_supported(property(Z72_SUBJECT_AF_FOCUS))) return 0;
    u32 area=property(Z72_SUBJECT_AF_AREA);
    if (area!=Z72_SUBJECT_AF_WIDE && area!=Z72_SUBJECT_AF_AUTO) return 0;
    if (area==Z72_SUBJECT_AF_AUTO && z72_photo_af_selected_target()==Z72_AF_TRACK) return 0;
    u32 sub=property(area==Z72_SUBJECT_AF_WIDE ? Z72_SUBJECT_AF_WIDE_SUBJECT : Z72_SUBJECT_AF_AUTO_SUBJECT);
    if (selected<WIDE_SUBJECT_BIRDS)
        return sub==selected && !active ? native_subject_icons+selected-1 : 0;
    return sub==Z72_SUBJECT_AF_BACKING && active && active_area==area &&
           active==wide_subject_provider(selected) ? active->icon : 0;
}

int af_detection_save(u32 id)
{
    if (id>=WIDE_SUBJECT_COUNT || (id>=WIDE_SUBJECT_BIRDS && !providers[id])) return 0;
    retry_after=0;
    int photo=!z72_photo_af_movie();
    if (photo && !wide_small_subject(id)) return 0;
    if ((photo && !apply_detection(property(Z72_SUBJECT_AF_AREA),id)) ||
        !extension_settings_save(&file,id)) {
        if (photo) wide_small_subject(selected);
        z72_af_detection_update();
        return 0;
    }
    selected=id;
    inherit=0;
    z72_photo_af_sync_icon();
    z72_photo_menu_refresh_status(&af_detection_menu);
    return 1;
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_af_detection={
    .setup=&af_detection_menu,.resources=&resources,.settings_profiles=profiles,.update_live=z72_af_detection_update
};
