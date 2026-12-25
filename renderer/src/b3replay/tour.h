// tour.h: B3_TOUR=<file> (tests): once a race is on screen the picture is taken from the places in the file, one after the other, in
// the renderer only (the game goes on and knows nothing of it): drawn as if the game's camera stood there. One line per place: "x y z  dx dy dz".
// B3_TOUR_SECONDS=<s> at each place (3.6). After the last place the look is switched (Device::switch_look) and all places come once
// more in the original look, unless B3_TOUR_ORIGINAL=0. Log: "[b3tour] new 3" when a place comes on screen, "[b3tour] speed new 3: .."
// with the frame times from 1.2 s after that to its end, "[b3tour] done". Not for a game somebody plays.
#ifndef B3REPLAY_TOUR_H
#define B3REPLAY_TOUR_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "capture.h"

namespace b3replay {

class Tour {
public:
    struct Place { float at[3], dir[3]; };

    Tour() {
        const char* path = std::getenv("B3_TOUR");
        if (!path || !*path) return;
        if (std::FILE* f = std::fopen(path, "r")) {
            Place p;
            while (std::fscanf(f, "%f %f %f %f %f %f", &p.at[0], &p.at[1], &p.at[2], &p.dir[0], &p.dir[1], &p.dir[2]) == 6) places_.push_back(p);
            std::fclose(f);
        }
        if (const char* s = std::getenv("B3_TOUR_SECONDS"); s && std::atof(s) > 1.5) seconds_ = std::atof(s);
        if (const char* s = std::getenv("B3_TOUR_ORIGINAL"); s && *s == '0') passes_ = 1;
        say("%zu places", places_.size());
    }

    bool on() const { return !places_.empty() && !done_; }

    // A race frame at `now` (ns) with the game's camera `game`: the camera of the current place. False: the game's own (not yet, or over).
    // switch_look() changes between the new and the original look
    template <class Switch>
    bool camera(std::uint64_t now, const Camera& game, Camera& out, Switch&& switch_look) {
        if (!on() || !game.valid) return false;
        if (!first_) first_ = now;
        const double t = double(now - first_) * 1e-9 - 4.0;   // the race's first four seconds: the track gets there
        if (t < 0) { last_ = now; return false; }
        if (!began_) { began_ = now; enter(); }
        const double here = double(now - began_) * 1e-9;
        if (here > 1.2 && last_) ms_.push_back(double(now - last_) * 1e-6);
        last_ = now;
        if (here >= seconds_ + (index_ == 0 ? 2.0 : 0.0)) {   // (the first place of a look has two seconds more)
            leave();
            if (++index_ == places_.size()) {
                index_ = 0;
                if (++pass_ >= passes_) { done_ = true; say("done"); return false; }
                switch_look();
            }
            began_ = now;
            enter();
        }
        out = game;
        const Place& p = places_[index_];
        float at[3] = {p.dir[0], p.dir[1], p.dir[2]};
        unit(at);
        float right[3] = {at[2], 0, -at[0]};   // (0, 1, 0) x at
        unit(right);
        const float up[3] = {at[1] * right[2] - at[2] * right[1], at[2] * right[0] - at[0] * right[2], at[0] * right[1] - at[1] * right[0]};
        for (int k = 0; k < 3; ++k) out.m.r[0][k] = right[k], out.m.r[1][k] = up[k], out.m.r[2][k] = at[k], out.m.r[3][k] = p.at[k];
        return true;
    }

private:
    static void unit(float* v) {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l > 0) for (int k = 0; k < 3; ++k) v[k] /= l;
    }
    template <class... A> static void say(const char* f, A... a) {
        std::printf("[b3tour] ");
        std::printf(f, a...);
        std::printf("\n");
        std::fflush(stdout);
    }
    const char* look() const { return pass_ == 0 ? "new" : "original"; }
    void enter() { ms_.clear(); say("%s %zu", look(), index_ + 1); }
    void leave() {
        if (ms_.empty()) return;
        std::sort(ms_.begin(), ms_.end());
        double sum = 0;
        for (double m : ms_) sum += m;
        say("speed %s %zu: %.1f fps, ms p50 %.1f p95 %.1f worst %.1f", look(), index_ + 1, 1000.0 * double(ms_.size()) / sum, ms_[ms_.size() / 2],
            ms_[ms_.size() * 95 / 100], ms_.back());
    }

    std::vector<Place> places_;
    std::vector<double> ms_;
    double seconds_ = 3.6;
    int passes_ = 2, pass_ = 0;
    std::size_t index_ = 0;
    std::uint64_t first_ = 0, began_ = 0, last_ = 0;
    bool done_ = false;
};

}  // namespace b3replay

#endif
