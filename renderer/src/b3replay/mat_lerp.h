// mat_lerp.h -- the renderer's interpolation of a 3x4 matrix between two ticks (view.cpp's lerp(Mat34)): rotation by
// slerp, row lengths and translation linearly; a mirrored basis (busfix) kept mirrored. Header-only so the tests reach it
// without the renderer.
#ifndef B3REPLAY_MAT_LERP_H
#define B3REPLAY_MAT_LERP_H

#include <algorithm>
#include <cmath>

#include "capture.h"

namespace b3replay {

namespace mat_lerp_detail {

struct Quat { float x, y, z, w; };
inline Quat to_quat(const float r[3][3]) {   // rows of a rotation (row-vector convention)
    const float tr = r[0][0] + r[1][1] + r[2][2];
    Quat q;
    if (tr > 0) { const float s = std::sqrt(tr + 1.0f) * 2; q = {(r[1][2] - r[2][1]) / s, (r[2][0] - r[0][2]) / s, (r[0][1] - r[1][0]) / s, 0.25f * s}; }
    else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) { const float s = std::sqrt(1 + r[0][0] - r[1][1] - r[2][2]) * 2; q = {0.25f * s, (r[1][0] + r[0][1]) / s, (r[2][0] + r[0][2]) / s, (r[1][2] - r[2][1]) / s}; }
    else if (r[1][1] > r[2][2]) { const float s = std::sqrt(1 + r[1][1] - r[0][0] - r[2][2]) * 2; q = {(r[1][0] + r[0][1]) / s, 0.25f * s, (r[2][1] + r[1][2]) / s, (r[2][0] - r[0][2]) / s}; }
    else { const float s = std::sqrt(1 + r[2][2] - r[0][0] - r[1][1]) * 2; q = {(r[2][0] + r[0][2]) / s, (r[2][1] + r[1][2]) / s, 0.25f * s, (r[0][1] - r[1][0]) / s}; }
    return q;
}
inline void from_quat(Quat q, float r[3][3]) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n > 0) { q.x /= n; q.y /= n; q.z /= n; q.w /= n; }
    r[0][0] = 1 - 2 * (q.y * q.y + q.z * q.z); r[0][1] = 2 * (q.x * q.y + q.z * q.w);     r[0][2] = 2 * (q.x * q.z - q.y * q.w);
    r[1][0] = 2 * (q.x * q.y - q.z * q.w);     r[1][1] = 1 - 2 * (q.x * q.x + q.z * q.z); r[1][2] = 2 * (q.y * q.z + q.x * q.w);
    r[2][0] = 2 * (q.x * q.z + q.y * q.w);     r[2][1] = 2 * (q.y * q.z - q.x * q.w);     r[2][2] = 1 - 2 * (q.x * q.x + q.y * q.y);
}
}  // namespace mat_lerp_detail

// Rotation by slerp, row lengths (scale) and translation linearly. t in (1, 3] extrapolates along the same path (perf1,
// §33: the live view's frames past the newest tick, lat1's lead; before, t >= 1 returned b, so those frames held the
// newest tick's poses and the motion froze for part of every tick). Offline frames never pass t > 1.
inline Mat34 mat_lerp(const Mat34& a, const Mat34& b, float t) {
    if (t <= 0) return a;
    if (t == 1) return b;
    t = std::min(t, 3.0f);
    float ra[3][3], rb[3][3], la[3], lb[3];
    for (int i = 0; i < 3; ++i) {
        la[i] = std::sqrt(a.r[i][0] * a.r[i][0] + a.r[i][1] * a.r[i][1] + a.r[i][2] * a.r[i][2]);
        lb[i] = std::sqrt(b.r[i][0] * b.r[i][0] + b.r[i][1] * b.r[i][1] + b.r[i][2] * b.r[i][2]);
        for (int j = 0; j < 3; ++j) { ra[i][j] = la[i] > 0 ? a.r[i][j] / la[i] : 0; rb[i][j] = lb[i] > 0 ? b.r[i][j] / lb[i] : 0; }
    }
    // busfix: a mirrored basis (determinant < 0: the bus's wheels, HEVY CAR19) has no quaternion -- to_quat made a
    // wrong rotation of it, so the frames between ticks drew the wheels sideways. Its first row is negated for the slerp
    // and again after (the same mirror both ticks); a pair of mixed handedness is not interpolated (the nearer tick).
    const auto det3 = [](const float m[3][3]) {
        return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
               m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    };
    const bool ma = det3(ra) < 0, mb = det3(rb) < 0;
    if (ma != mb) return t < 0.5f ? a : b;
    if (ma)
        for (int j = 0; j < 3; ++j) { ra[0][j] = -ra[0][j]; rb[0][j] = -rb[0][j]; }
    using namespace mat_lerp_detail;
    Quat qa = to_quat(ra), qb = to_quat(rb);
    float d = qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w;
    if (d < 0) { qb = {-qb.x, -qb.y, -qb.z, -qb.w}; d = -d; }
    Quat q;
    if (d > 0.9995f) {
        q = {qa.x + (qb.x - qa.x) * t, qa.y + (qb.y - qa.y) * t, qa.z + (qb.z - qa.z) * t, qa.w + (qb.w - qa.w) * t};
    } else {
        const float th = std::acos(d), s = std::sin(th), wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
        q = {qa.x * wa + qb.x * wb, qa.y * wa + qb.y * wb, qa.z * wa + qb.z * wb, qa.w * wa + qb.w * wb};
    }
    Mat34 o;
    float r[3][3];
    from_quat(q, r);
    for (int i = 0; i < 3; ++i) {
        const float l = (la[i] + (lb[i] - la[i]) * t) * (ma && i == 0 ? -1.0f : 1.0f);   // (busfix: the mirror back)
        for (int j = 0; j < 3; ++j) o.r[i][j] = r[i][j] * l;
    }
    for (int j = 0; j < 3; ++j) o.r[3][j] = a.r[3][j] + (b.r[3][j] - a.r[3][j]) * t;
    return o;
}

}  // namespace b3replay

#endif
