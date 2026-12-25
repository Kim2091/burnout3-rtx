// b3replay trail_blend.h -- the skid marks' newest ends between two ticks (issue #23), header only: the frame building
// (view.cpp frame_at, live.cpp's extrapolated frame) and its test.
#ifndef B3REPLAY_TRAIL_BLEND_H
#define B3REPLAY_TRAIL_BLEND_H

#include <cstring>
#include <memory>
#include <vector>

#include "capture.h"

namespace b3replay {

// issue #23 (skid marks beside the wheels): a skid mark's newest end between two ticks, so it stays under the wheel of
// the interpolated (or extrapolated) car. CB3TrailEmitter::AddTrailSegment 0x2BCF60 either moves the newest point to
// the wheel's new contact (the segment runs straight on) or appends one; `a` and `b` are the same emitter at two
// consecutive ticks. Returns a's points with that end at t in (0, 1 + lead] between the two (position and time; the
// side vector of b), or null when b is not a's with its newest point moved or one point appended (a new trail, a full
// list): the caller keeps a tick's own.
inline std::shared_ptr<const TrailEmitter> trail_between(const TrailEmitter& a, const TrailEmitter& b, float t) {
    const int n = a.count;
    if (n < 1 || n > 16 || a.type != b.type || (b.count != n && b.count != n + 1)) return nullptr;
    const int keep = b.count == n ? n - 1 : n;   // the points both hold unchanged
    if (std::memcmp(a.pt, b.pt, sizeof a.pt[0] * std::size_t(keep)) != 0) return nullptr;
    auto e = std::make_shared<TrailEmitter>(a);
    const int k = b.count - 1;   // the moving end: moved (k = n - 1) or appended (k = n), from a's newest point
    for (int c = 0; c < 4; ++c) e->pt[k][c] = a.pt[n - 1][c] + (b.pt[k][c] - a.pt[n - 1][c]) * t;
    std::memcpy(e->dir[k], b.dir[k], sizeof e->dir[k]);
    if (k == n && n == 1) std::memcpy(e->dir[0], b.dir[0], sizeof e->dir[0]);   // (the second point sets the first's side)
    e->count = b.count;
    return e;
}

// Every emitter of `base` (the frame's tick's list) blended with its match (by guest address and type) in `other`:
// `base_first` (the usual frame, base = tick i) blends towards other = tick i + 1 by t; otherwise (the low latency
// mode's extrapolated frame, base = the newest tick) from other = the tick before, t past 1. Unmatched emitters as is.
inline void blend_trails(std::vector<std::shared_ptr<const TrailEmitter>>& base, const std::vector<std::shared_ptr<const TrailEmitter>>& other,
                        float t, bool base_first) {
    for (auto& e : base)
        for (const auto& o : other) {
            if (o->id != e->id || o->type != e->type) continue;
            if (o != e) {   // (an emitter unchanged between the ticks is the same shared object)
                auto m = base_first ? trail_between(*e, *o, t) : trail_between(*o, *e, t);
                if (m) e = std::move(m);
            }
            break;
        }
}

}  // namespace b3replay

#endif
