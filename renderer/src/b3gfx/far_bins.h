// nightdist: the night far tier's lamps split into screen-space batches for the beam pass (remaster-features §35.11).
// Each lamp's pool covers a box (the lamp's x / z +- its reach, from the lamp down by its reach); its projection's
// screen rectangle (pixels) bins it. A region is halved along its longer side, each half keeping the lamps that touch
// it, while the halves cost less than the region (pixels shaded per draw of `per_draw` lamps -- the beam shader's
// uniform slots -- plus each draw's own cost); then its list is cut into draws of `per_draw`. Each batch's scissor is its region cut to the
// union of its lamps' rectangles, so the batches' scissors never overlap (no pixel is lit twice by one lamp), and a
// pixel pays only for the lamps whose pools can reach it. Header-only: tests/test_night_lights.cpp checks it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace b3gfx::farbins {

struct Rect { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };   // [x0, x1) x [y0, y1), pixels
inline bool empty(const Rect& r) { return r.x1 <= r.x0 || r.y1 <= r.y0; }
inline Rect cut(const Rect& a, const Rect& b) { return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)}; }

struct Batch {
    Rect scissor;
    std::vector<int> ids;   // indices into the lamps given, nearest first (the order given)
};

// The screen rectangle of a pool's box: the lamp at `pos`, the box x / z +- r, y from pos.y - r to pos.y + 0.5 (the
// lamp's own head), through `vp` (column-major, clip space y up) onto a w x h target. The part of the box in front of
// the eye (w >= 0.05: its edges cut there) bounds it. Empty: off the target or wholly behind the eye.
inline Rect pool_rect(const float pos[3], float r, const float vp[16], int w, int h) {
    constexpr float kNear = 0.05f;
    float cx[8], cy[8], cw[8];
    for (int c = 0; c < 8; ++c) {
        const float p[3] = {pos[0] + ((c & 1) ? r : -r), pos[1] + ((c & 2) ? 0.5f : -r), pos[2] + ((c & 4) ? r : -r)};
        cx[c] = vp[0] * p[0] + vp[4] * p[1] + vp[8] * p[2] + vp[12];
        cy[c] = vp[1] * p[0] + vp[5] * p[1] + vp[9] * p[2] + vp[13];
        cw[c] = vp[3] * p[0] + vp[7] * p[1] + vp[11] * p[2] + vp[15];
    }
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    const float big = 1e6f;
    const auto add = [&](float x, float y, float wv) {
        const float sx = std::clamp((x / wv * 0.5f + 0.5f) * float(w), -big, big), sy = std::clamp((0.5f - y / wv * 0.5f) * float(h), -big, big);
        x0 = std::min(x0, sx); x1 = std::max(x1, sx);
        y0 = std::min(y0, sy); y1 = std::max(y1, sy);
    };
    for (int c = 0; c < 8; ++c) {
        if (cw[c] >= kNear) add(cx[c], cy[c], cw[c]);
        for (int b = 1; b < 8; b <<= 1) {   // the box's edges from this corner, cut where they cross w = kNear
            const int d = c | b;
            if (d == c || ((cw[c] >= kNear) == (cw[d] >= kNear))) continue;
            const float t = (kNear - cw[c]) / (cw[d] - cw[c]);
            add(cx[c] + t * (cx[d] - cx[c]), cy[c] + t * (cy[d] - cy[c]), kNear);
        }
    }
    if (!(x1 >= x0)) return {};
    const Rect r2{int(std::floor(x0)) - 1, int(std::floor(y0)) - 1, int(std::ceil(x1)) + 2, int(std::ceil(y1)) + 2};
    return cut(r2, Rect{0, 0, w, h});
}

namespace detail {
inline Rect union_of(const std::vector<Rect>& rects, const std::vector<int>& ids, const Rect& region) {
    Rect u{1 << 30, 1 << 30, -(1 << 30), -(1 << 30)};
    for (int i : ids) {
        const Rect& r = rects[std::size_t(i)];
        u = {std::min(u.x0, r.x0), std::min(u.y0, r.y0), std::max(u.x1, r.x1), std::max(u.y1, r.y1)};
    }
    return cut(region, u);
}
inline double area(const Rect& r) { return empty(r) ? 0.0 : double(r.x1 - r.x0) * double(r.y1 - r.y0); }
// a region's cost drawn as it is: its draws of per_draw lamps, each shading the region and paying the draw's overhead
inline double leaf_cost(double a, std::size_t n, int per_draw, double draw_px) {
    const double draws = double((n + std::size_t(per_draw) - 1) / std::size_t(per_draw));
    return draws * (a + draw_px);
}
inline void split(const std::vector<Rect>& rects, const std::vector<int>& ids, Rect region, int per_draw, double draw_px, int depth,
                  std::vector<Batch>& out) {
    if (ids.empty() || empty(region)) return;
    region = union_of(rects, ids, region);   // the region cut to its lamps' union
    if (empty(region)) return;
    const int w = region.x1 - region.x0, h = region.y1 - region.y0;
    // halved along the longer side when the halves, drawn as they are, cost less than the region (fewer pixels each draw
    // shades, or fewer draws where the lamps part) -- not where every lamp reaches both halves
    std::vector<int> in[2];
    Rect half[2] = {region, region};
    bool halve = depth < 12 && (w >= 32 || h >= 32);
    if (halve) {
        if (w >= h) half[0].x1 = half[1].x0 = region.x0 + w / 2;
        else half[0].y1 = half[1].y0 = region.y0 + h / 2;
        for (int k = 0; k < 2; ++k)
            for (int i : ids)
                if (!empty(cut(rects[std::size_t(i)], half[k]))) in[k].push_back(i);
        double c = 0;
        for (int k = 0; k < 2; ++k)
            if (!in[k].empty()) c += leaf_cost(area(union_of(rects, in[k], half[k])), in[k].size(), per_draw, draw_px);
        halve = c < leaf_cost(area(region), ids.size(), per_draw, draw_px);
    }
    if (!halve) {
        for (std::size_t k = 0; k < ids.size(); k += std::size_t(per_draw)) {
            Batch b;
            b.scissor = region;
            b.ids.assign(ids.begin() + std::ptrdiff_t(k), ids.begin() + std::ptrdiff_t(std::min(ids.size(), k + std::size_t(per_draw))));
            out.push_back(std::move(b));
        }
        return;
    }
    for (int k = 0; k < 2; ++k) split(rects, in[k], half[k], per_draw, draw_px, depth + 1, out);
}
}  // namespace detail

// `rects`: each lamp's pool_rect; the lamps with an empty one are left out (and, with `first` >= 0, those from `first`
// on). The batches, in no particular order.
// `draw_px`: a draw's own cost in pixels shaded (the uniforms pushed, the draw issued), against which a split is weighed
constexpr double kDrawPx = 32768.0;
inline std::vector<Batch> bin(const std::vector<Rect>& rects, int w, int h, int per_draw, int first = -1, double draw_px = kDrawPx) {
    std::vector<Batch> out;
    if (per_draw <= 0 || w <= 0 || h <= 0) return out;
    std::vector<int> ids;
    const std::size_t n = first >= 0 ? std::min(rects.size(), std::size_t(first)) : rects.size();
    for (std::size_t i = 0; i < n; ++i)
        if (!empty(rects[i])) ids.push_back(int(i));
    detail::split(rects, ids, Rect{0, 0, w, h}, per_draw, draw_px, 0, out);
    return out;
}

// The pixels the batches shade in all (a scissor once per draw)
inline double shaded(const std::vector<Batch>& b) {
    double a = 0;
    for (const Batch& x : b) a += detail::area(x.scissor);
    return a;
}
// The far tier's cost, in pixels: those shaded and each draw's own (kDrawPx)
inline double cost(const std::vector<Batch>& b) { return shaded(b) + kDrawPx * double(b.size()); }

// The cost bound: how many of the lamps (nearest first) to draw so that their batches cost at most `budget` pixels
// (cost(): where many lamps' pools overlap -- a car park, a lit tunnel ahead -- every region takes one draw per 32 of
// them). The largest such prefix (all of them when they fit; by bisection, the cost growing with the lamps); its
// batches in `out`.
inline int budget_prefix(const std::vector<Rect>& rects, int w, int h, int per_draw, double budget, std::vector<Batch>& out) {
    const int n = int(rects.size());
    out = bin(rects, w, h, per_draw, n);
    if (cost(out) <= budget) return n;
    int lo = 0, hi = n;   // shaded(lo) <= budget < shaded(hi)
    std::vector<Batch> best;
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        std::vector<Batch> b = bin(rects, w, h, per_draw, mid);
        if (cost(b) <= budget) { lo = mid; best = std::move(b); }
        else hi = mid;
    }
    out = std::move(best);
    return lo;
}

}  // namespace b3gfx::farbins
