/* SPDX-License-Identifier: MIT */
#include "subject_af_peer.h"
#include "people_twostage_infer.h"

__attribute__((visibility("hidden"))) int z72_people_af_infer(
    const unsigned char *pixels, const struct z72_subject_af_roi *roi, struct z72_subject_af_hit *hit)
{
    struct face_hit box;
    struct eye_pair eyes;
    unsigned eye_mask = 0u;
    if (!people_twostage_detect(pixels, roi, &box, &eyes, &eye_mask)) return 0;
#ifdef Z72_BIRD_S4
    struct z72_subject_af_work work;
    work.tag = PEOPLE_TS_TAG;
    work.rows = ((uint32_t)eyes.p[0].x & 0x3ffu) | (((uint32_t)eyes.p[0].y & 0x1ffu) << 10u);
    work.assisted = ((uint32_t)eyes.p[1].x & 0x3ffu) | (((uint32_t)eyes.p[1].y & 0x1ffu) << 10u);
    work.core_mask = 1u;
    work.target = eye_mask & 3u;
    z72_subject_af_report_work(&work);
#endif
    *hit = (struct z72_subject_af_hit){
        z72_subject_af_fraction(box.x, 384), z72_subject_af_fraction(box.y, 256),
        z72_subject_af_fraction(box.width, 384), z72_subject_af_fraction(box.height, 256)
    };
    return 1;
}
