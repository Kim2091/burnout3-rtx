// chase_box.h -- fovtraffic (1.4.1): a vehicle's box as the chase camera meets it (View::apply_fov, drawn only).
// The box is the vehicle data's +0xE80 / +0xE90 (capture.h Vehicle::Shadow sup / inf: model space, the whole body; the
// shadow's box), placed by the vehicle's matrix (Vehicle::main).
#ifndef B3REPLAY_CHASE_BOX_H
#define B3REPLAY_CHASE_BOX_H

#include <algorithm>
#include <cmath>

#include "capture.h"

namespace b3replay {

// The distance along unit direction `dir` from `eye` to vehicle `v`'s box, negative from inside it; false without a
// box (a size not positive or over 40 m on an axis) or when the line misses it / it is behind the eye
inline bool box_entry(const Vehicle& v, const float eye[3], const float dir[3], float& t) {
    const float* sup = v.shadow.sup;
    const float* inf = v.shadow.inf;
    for (int a = 0; a < 3; ++a)
        if (!(sup[a] > inf[a]) || sup[a] - inf[a] > 40.0f) return false;
    float tmin = -1e30f, tmax = 1e30f;
    for (int a = 0; a < 3; ++a) {
        const float* ax = v.main.r[a];
        const float l2 = ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2];
        if (!(l2 > 1e-6f)) return false;
        const float o = ((eye[0] - v.main.r[3][0]) * ax[0] + (eye[1] - v.main.r[3][1]) * ax[1] + (eye[2] - v.main.r[3][2]) * ax[2]) / l2;
        const float d = (dir[0] * ax[0] + dir[1] * ax[1] + dir[2] * ax[2]) / l2;
        if (std::fabs(d) < 1e-6f) {
            if (o < inf[a] || o > sup[a]) return false;
            continue;
        }
        float t0 = (inf[a] - o) / d, t1 = (sup[a] - o) / d;
        if (t0 > t1) std::swap(t0, t1);
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
    }
    if (!(tmax >= tmin) || tmax < 0.0f) return false;
    t = tmin;
    return true;
}

// How far a chase camera's eye moves back along its view `at` (unit) to be `gap` from the chased vehicle's box: 0 when it
// already is (a race car's chase eye: metres behind its box) or without a box. A traffic vehicle drives with its donor's
// camera: a larger one (the motorhome, 12 m, with the Delivery Truck's) had the eye at its rear face, the rear clipped away
inline float chase_eye_back(const Vehicle& v, const float eye[3], const float at[3], float gap) {
    float t = 0.0f;
    return box_entry(v, eye, at, t) && t < gap ? gap - t : 0.0f;
}

// tallcam (1.4.1): how far a chase camera's eye is raised to be `gap` above the driven vehicle's box top (vehicle data
// +0xE80 / +0xE90: its roof objects too, the taxi's sign), in the vehicle's own up: 0 when it already is or without a box.
// Applied only to a vehicle driving with a borrowed camera (a traffic vehicle's, its donor's; a heavyweight's) whose
// eye sits on or under its roof (measured: the taxi 0.07 m above, a big rig 0.83 m under; a race car's 0.40 m above)
inline float roof_lift(const Vehicle& v, const float eye[3], float gap) {
    const float* sup = v.shadow.sup;
    const float* inf = v.shadow.inf;
    if (!(sup[1] > inf[1]) || sup[1] - inf[1] > 40.0f) return 0.0f;
    const float* ax = v.main.r[1];
    const float l2 = ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2];
    if (!(l2 > 1e-6f)) return 0.0f;
    const float y = ((eye[0] - v.main.r[3][0]) * ax[0] + (eye[1] - v.main.r[3][1]) * ax[1] + (eye[2] - v.main.r[3][2]) * ax[2]) / l2;
    return std::max(0.0f, sup[1] + gap - y);
}

}  // namespace b3replay

#endif
