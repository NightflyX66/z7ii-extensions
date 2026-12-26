/* SPDX-License-Identifier: MIT */
#include "subject_af_types.h"
#ifndef Z72_SUBJECT_AF_SLAVE
#include "vehicle_af.h"
#endif
#include "vehicle_model.h"

int z72_vehicle_af_infer(const unsigned char *frame, const struct z72_subject_af_roi *roi,
                         struct z72_subject_af_hit *hit)
{
    struct vehicle_box pick = vehicle_propose(frame, roi->left, roi->top, roi->right, roi->bottom);
    if (pick.score < VEHICLE_GATE_Q9 || pick.width < 2u || pick.height < 2u) return 0;
    *hit = (struct z72_subject_af_hit){
        z72_subject_af_fraction(pick.x, VEHICLE_FRAME_W),
        z72_subject_af_fraction(pick.y, VEHICLE_FRAME_H),
        z72_subject_af_fraction((unsigned)bird_ts_clamp((int)pick.width, 2, VEHICLE_FRAME_W - 1), VEHICLE_FRAME_W),
        z72_subject_af_fraction((unsigned)bird_ts_clamp((int)pick.height, 2, VEHICLE_FRAME_H - 1), VEHICLE_FRAME_H)
    };
    return 1;
}

#ifndef Z72_SUBJECT_AF_SLAVE
static int vehicle_detect(const unsigned char *frame, const struct z72_subject_af_roi *roi,
                          z72_u32 epoch, struct z72_subject_af_hit *hit)
{
    return z72_vehicle_af_infer(frame, roi, hit) && z72_subject_af_current(epoch);
}

const struct z72_subject_af_detector vehicle_detector = {
    .detect = vehicle_detect, .preview_candidates = 1,
    .max_patch = 32, .candidate_limit = 44, .fresh_fallback = 130, .peer_model = Z72_SUBJECT_AF_VEHICLE
};
#endif
