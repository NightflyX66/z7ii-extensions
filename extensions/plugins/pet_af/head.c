/* SPDX-License-Identifier: MIT */
/* Gen4 Unified Cat/Dog Two-Stage Pet AF inside the single pet_af slave plugin:
 *   Stage 1 (31,996 params, 3.18 M MACs): 8ch S8 (48x32) -> 12ch dense [body(5), head(4), small(3)]
 *     - Dual 55k big-teacher KD + anisotropic (log_w/log_h) + GIoU + COCO P1-P3 OHEM + Gamma/Noise aug
 *     - VAL AP50 0.5369 / R50@FPR5 30.8% | Blind FLW AP50 0.5208 / R50@FPR5 49.5% | Blind COCO P1-P3 FPR 1.0%
 *   Stage 2 (10,910 params, 0.76 M MACs): tight 48x48 ROI -> 24x24x4 unshuffle -> 10ch dual-eye
 *     - Trained on 22,197 native 48x48 bit-exact ROIs (CatFLW + DogFLW + CAT Dataset + AnimalWeb + OI7)
 *     - ALL med 4.28 px (<=5px 55.0%) | pos_mean +575.2 vs neg_mean -898.0 (1,473.2 Q9 LSB gap)
 *
 * Strict S1+S2 joint gating (never runs S2 unconditionally on full frame!).
 * Zero float, zero libm, zero heap, zero __aeabi_*.
 */
#include "subject_af_types.h"
#include "subject_af_peer.h"
#include "pet_twostage_infer.h"

static void pet_report_work(int32_t s1_q9, int32_t joint_q9, int32_t eye_l_q9, int32_t eye_r_q9,
                            int s1_pass, int accepted, int eye_ran, int eye_lock,
                            unsigned state, unsigned cx, unsigned cy)
{
#ifdef Z72_BIRD_S4
    struct z72_subject_af_work work = {
        .tag = Z72_PET_WORK_TAG,
        .rows = ((uint32_t)(uint16_t)(int16_t)s1_q9) |
                (((uint32_t)(uint16_t)(int16_t)joint_q9) << 16),
        .assisted = ((uint32_t)(uint16_t)(int16_t)eye_l_q9) |
                    (((uint32_t)(uint16_t)(int16_t)eye_r_q9) << 16),
        .core_mask = (s1_pass ? 1u : 0u) |
                     (accepted ? 2u : 0u) |
                     (eye_ran ? 4u : 0u) |
                     (eye_lock ? 8u : 0u) |
                     ((state & 3u) << 5),
        .target = ((uint32_t)(cx & 0xffffu)) | (((uint32_t)(cy & 0xffffu)) << 16),
    };
    z72_subject_af_report_work(&work);
#else
    (void)s1_q9; (void)joint_q9; (void)eye_l_q9; (void)eye_r_q9;
    (void)s1_pass; (void)accepted; (void)eye_ran; (void)eye_lock;
    (void)state; (void)cx; (void)cy;
#endif
}

int z72_pet_af_infer(const unsigned char *image, const struct z72_subject_af_roi *roi,
                     struct z72_subject_af_hit *hit)
{
    struct pet_ts_result res;
    int accepted = pet_ts_run(image, roi, &pet_ts_default_gates, &res);
    int eye_ran = (res.s2_eye_l_q9 > -32000 || res.s2_eye_r_q9 > -32000);
    int s1_pass = eye_ran || (res.s1_head_q9 >= pet_ts_default_gates.s1_head_roi_q9);

    if (!accepted) {
        pet_report_work(res.s1_head_q9, res.joint_q9, res.s2_eye_l_q9, res.s2_eye_r_q9,
                        s1_pass, 0, eye_ran, 0, 0u,
                        (unsigned)bird_ts_clamp(res.head_x, 0, PET_TS_FRAME_W - 1),
                        (unsigned)bird_ts_clamp(res.head_y, 0, PET_TS_FRAME_H - 1));
        return 0;
    }

    int32_t out_x = res.head_x;
    int32_t out_y = res.head_y;
    int32_t out_w = bird_ts_clamp(res.head_side, 16, 224);
    int32_t out_h = out_w;
    unsigned state = 1u;

    if (res.eye_lock) {
        int32_t mx = (res.eye_lx + res.eye_rx) >> 1;
        int32_t my = (res.eye_ly + res.eye_ry) >> 1;
        int32_t dx = res.eye_lx - res.eye_rx; if (dx < 0) dx = -dx;
        int32_t dy = res.eye_ly - res.eye_ry; if (dy < 0) dy = -dy;
        int32_t eye_span = dx > dy ? dx : dy;
        out_x = bird_ts_clamp(mx, 0, PET_TS_FRAME_W - 1);
        out_y = bird_ts_clamp(my, 0, PET_TS_FRAME_H - 1);
        out_w = bird_ts_clamp(eye_span > 16 ? eye_span : 16, 16, out_w);
        out_h = out_w;
        state = 2u;
    }

    if (!z72_subject_af_contains(roi, (unsigned)out_x, (unsigned)out_y)) {
        pet_report_work(res.s1_head_q9, res.joint_q9, res.s2_eye_l_q9, res.s2_eye_r_q9,
                        s1_pass, 0, eye_ran, res.eye_lock, 0u,
                        (unsigned)out_x, (unsigned)out_y);
        return 0;
    }

    pet_report_work(res.s1_head_q9, res.joint_q9, res.s2_eye_l_q9, res.s2_eye_r_q9,
                    s1_pass, 1, eye_ran, res.eye_lock, state,
                    (unsigned)out_x, (unsigned)out_y);

    *hit = (struct z72_subject_af_hit){
        z72_subject_af_fraction((unsigned)out_x, PET_TS_FRAME_W),
        z72_subject_af_fraction((unsigned)out_y, PET_TS_FRAME_H),
        z72_subject_af_fraction((unsigned)out_w, PET_TS_FRAME_W),
        z72_subject_af_fraction((unsigned)out_h, PET_TS_FRAME_H)
    };
    return 1;
}
