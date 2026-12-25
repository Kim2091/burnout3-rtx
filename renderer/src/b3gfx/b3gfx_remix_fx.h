// b3gfx Remix backend: the game's post effects as RemixFX effects (remix/remix-shaders/burnout3-rtx/*.remixfx.slang).
// Each frame the values the SDL renderer feeds its own post passes (FrameParams::bloom, ::blur, ::dblur) are published
// to Remix's game-state store with remixapi_SetGameValue; the effect files bind their parameters to these keys
// (`param.<id>.gameValue`), so the effects follow the game: the bloom's threshold, gains, intensity and carry-over,
// the boost (radial) and crash / camera (directional) zoom blurs, the sun corona and lens flare (FrameParams::
// sun_sprites) and the rain drops on the lens (FrameParams::drops). Keys:
//   __b3.bloom.on, .c, .k (k1 k2 k3), .intensity (x 0.6 when soft, as the SDL renderer), .soft,
//   .blend (new kept reset freeze: P = min(1, new Q + kept P), or Q, or P), .gain (the grade's brightness after the
//   effect: bloom_gain, 0.2 at night)
//   __b3.probe (tests: b3_bloom's stamp of the exposure and the share over the threshold, B3_REMIX_PROBE)
//   __b3.zoom.mode (0 off, 1 directional, 2 radial), .centre, .radius, .zoom0/1/2 (the three passes' zoom), .gain,
//   .colour, .amount, .flip
//   __b3.sun.on, .test (the sky test), .sheet (u0 v0 su sv: the route's corona sheet in sun_corona_atlas.png), .box,
//   .count, .rect<k> / .uv<k> / .rgb<k> (k < 13)
//   __b3.drops.count, .aspect, .d<k> (k < 24: centre uv, radius, alpha)
//   __b3.rain.count (0: none), .t, .eye, .at, .rel, .look (half height fall exposure), .look2 (min_len max_len width
//   level), .cam0..3 (Remix's camera: right / up with 1/tan, forward, eye), .m<k> (k < 34: the sheltered drops, 24 bits
//   a value): the falling rain (FrameParams::RainFx), drawn by b3_rain
//   __b3.stars.on, .level, .right, .up, .fwd (the camera sent to Remix), .moon (towards it, angular radius): the night's
//   stars (b3_stars)
// docs/remix-backend.md, "The game's post effects".
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

#include "b3gfx/b3gfx.h"
#include "remix/remix_c.h"

namespace b3gfx {

class RemixFxPublisher {
public:
    // Off (B3_REMIX_FX=0): nothing is published, the effects see no game values and stay off
    bool enabled = true;
    // The colour grade's brightness the tone mapper applies after the effects (__grade.brightness: the night's 0.2), so
    // the bloom's threshold sees the picture as it is shown (__b3.bloom.gain)
    float bloom_gain = 1.0f;
    // Tests (B3_REMIX_PROBE): b3_bloom stamps the exposure and the share over its threshold into the picture (__b3.probe)
    bool probe = false;

    // The falling rain's inputs (nullptr: none this frame) and the camera sent to Remix (right, up: xyz and 1 / tan;
    // forward; eye); `gain` scales the streaks' level (B3_REMIX_RAIN)
    void rain(const remixapi_Interface& api, const FrameParams::RainFx* r, const float cam[4][4], float gain) {
        if (!enabled || !api.SetGameValue) return;
        if (!r || r->count <= 0) {
            if (rain_sent_ != 0) set(api, "__b3.rain.count", "0");
            rain_sent_ = 0;
            return;
        }
        set(api, "__b3.rain.count", "%d", r->count);
        rain_sent_ = r->count;
        set(api, "__b3.rain.t", "%.5f", double(r->t));
        set(api, "__b3.rain.eye", "%.5f %.5f %.5f", double(r->eye[0]), double(r->eye[1]), double(r->eye[2]));
        set(api, "__b3.rain.at", "%.7f %.7f %.7f", double(r->at[0]), double(r->at[1]), double(r->at[2]));
        set(api, "__b3.rain.rel", "%.6f %.6f %.6f", double(r->rel[0]), double(r->rel[1]), double(r->rel[2]));
        set(api, "__b3.rain.look", "%.6f %.6f %.6f %.6f", double(r->half), double(r->height), double(r->fall), double(r->exposure));
        set(api, "__b3.rain.look2", "%.6f %.6f %.6f %.6f", double(r->min_len), double(r->max_len), double(r->width), double(r->level * gain));
        char key_name[32];
        for (int k = 0; k < 4; ++k) {
            std::snprintf(key_name, sizeof key_name, "__b3.rain.cam%d", k);
            set(api, key_name, "%.7f %.7f %.7f %.7f", double(cam[k][0]), double(cam[k][1]), double(cam[k][2]), double(cam[k][3]));
        }
        // the sheltered drops, 24 bits a value (a float holds them exactly): value j = bits 24 j .. 24 j + 23
        float m[kRainMaskValues] = {};
        for (int i = 0; i < std::min(r->count, kRainMaskValues * 24); ++i)
            if (std::size_t(i / 32) < r->sheltered.size() && (r->sheltered[std::size_t(i / 32)] >> (i % 32) & 1u))
                m[i / 24] += float(1u << (i % 24));
        for (int k = 0; k < kRainMaskValues / 4; ++k) {
            std::snprintf(key_name, sizeof key_name, "__b3.rain.m%d", k);
            set(api, key_name, "%.0f %.0f %.0f %.0f", double(m[4 * k]), double(m[4 * k + 1]), double(m[4 * k + 2]), double(m[4 * k + 3]));
        }
    }
    static constexpr int kRainMaskValues = 136;   // 34 float4: 3264 drops (RainLook::count 3200)

    // The night's stars (b3_stars, night.frag's): on, the star level (FrameParams::Night::stars), the camera sent to
    // Remix (right, up: xyz and 1 / tan; forward) and the moon (towards it, the disc's angular radius; 0: no moon).
    // `level` <= 0: off (published once)
    void stars(const remixapi_Interface& api, float level, const float cam[4][4], const float moon[4]) {
        if (!enabled || !api.SetGameValue) return;
        const bool on = level > 0.0f;
        if (!on) {
            if (stars_sent_ != 0) set(api, "__b3.stars.on", "0");
            stars_sent_ = 0;
            return;
        }
        if (stars_sent_ != 1) set(api, "__b3.stars.on", "1");
        stars_sent_ = 1;
        set(api, "__b3.stars.level", "%.5f", double(level));
        set(api, "__b3.stars.right", "%.7f %.7f %.7f %.7f", double(cam[0][0]), double(cam[0][1]), double(cam[0][2]), double(cam[0][3]));
        set(api, "__b3.stars.up", "%.7f %.7f %.7f %.7f", double(cam[1][0]), double(cam[1][1]), double(cam[1][2]), double(cam[1][3]));
        set(api, "__b3.stars.fwd", "%.7f %.7f %.7f 0", double(cam[2][0]), double(cam[2][1]), double(cam[2][2]));
        set(api, "__b3.stars.moon", "%.6f %.6f %.6f %.6f", double(moon[0]), double(moon[1]), double(moon[2]), double(moon[3]));
    }

    // The corona sheets' places in sun_corona_atlas.png: texture key (the backend's TexEntry::hash) -> u0 v0 su sv.
    // Read from the atlas's .tsv (made with it from the disc at install time); returns the number of sheets.
    std::size_t load_sun_sheets(FILE* f) {
        sheets_.clear();
        if (!f) return 0;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            char* end = nullptr;
            const unsigned long long key = std::strtoull(line, &end, 16);
            Sheet s{};
            if (end == line || std::sscanf(end, "%f %f %f %f", &s.uv[0], &s.uv[1], &s.uv[2], &s.uv[3]) != 4) continue;   // (the header)
            sheets_[key] = s;
        }
        return sheets_.size();
    }

    // sun_key: the hash of the texture FrameParams::sun_texture names (0: none). Returns false when the game draws a
    // sun glare whose sheet is not in the atlas (it is then not shown).
    bool publish(const remixapi_Interface& api, const FrameParams& fp, std::uint64_t sun_key) {
        if (!enabled || !api.SetGameValue) return true;
        if (probe_sent_ != int(probe)) { set(api, "__b3.probe", "%d", probe ? 1 : 0); probe_sent_ = int(probe); }
        bloom(api, fp.bloom);
        zoom(api, fp);
        drops(api, fp.drops);
        return sun(api, fp, sun_key);
    }

private:
    struct Sheet { float uv[4]; };
    std::unordered_map<std::uint64_t, Sheet> sheets_;
    int drops_sent_ = -1, sun_sent_ = -1, rain_sent_ = -1, stars_sent_ = -1;   // the counts last published (0 is published once, then not again)
    int probe_sent_ = -1;
    bool bloom_valid_ = false;   // P has been written since the start (the SDL renderer's bp_valid)
    int still_frames_ = 0;       // frames in a row without a render of the game

    static void set(const remixapi_Interface& api, const char* key, const char* fmt, ...) __attribute__((format(printf, 3, 4))) {
        char buf[160];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        api.SetGameValue(key, buf);
    }

    // As the SDL renderer's bloom_chain: over `renders` renders P keeps keep^n and takes Q x (1 - keep^n) / (1 - keep);
    // no render since the last frame and no reset: P stays (freeze); a restart, a reset (mode 1) or no P yet: P = Q.
    // A pause is different from the game, which keeps P for as long as it lasts: here the tail lamps are far brighter than
    // the picture, and P held their red trails behind the menu. After kStill frames without a render P goes on as if the
    // still picture were drawn again and again, so the trails fade and the glow of what is in the picture stays.
    void bloom(const remixapi_Interface& api, const FrameParams::Bloom& bl) {
        const bool on = bl.on && bl.intensity > 0;
        set(api, "__b3.bloom.on", "%d", on ? 1 : 0);
        if (!on) return;
        constexpr float kSoft = 0.6f;   // b3gfx_sdl.cpp kBloomSoft
        set(api, "__b3.bloom.c", "%.6f", double(bl.c));
        set(api, "__b3.bloom.k", "%.6f %.6f %.6f", double(bl.k1), double(bl.k2), double(bl.k3));
        set(api, "__b3.bloom.intensity", "%.6f", double(bl.soft ? bl.intensity * kSoft : bl.intensity));
        set(api, "__b3.bloom.soft", "%d", bl.soft ? 1 : 0);
        set(api, "__b3.bloom.gain", "%.4f", double(bloom_gain));
        if (bl.restart) bloom_valid_ = false;
        constexpr int kStill = 12;   // more frames than ever lie between two renders of the running game
        const bool none = bl.mode == 2 || bl.renders <= 0;
        still_frames_ = none ? std::min(still_frames_ + 1, kStill + 1) : 0;
        const bool still = still_frames_ > kStill;
        const float n = still ? 1.0f : std::max(0.0f, bl.renders);
        const float keep = std::clamp(bl.keep, 0.0f, 0.9999f);
        const float kn = std::pow(keep, n > 0 ? n : 1.0f);
        const float w = keep < 0.9999f ? (1.0f - kn) / (1.0f - keep) : n;
        const bool reset = bl.mode == 1 || !bloom_valid_;
        const bool freeze = !reset && !still && none;
        set(api, "__b3.bloom.blend", "%.6f %.6f %d %d", double(reset ? 1.0f : w), double(reset ? 0.0f : kn), reset ? 1 : 0, freeze ? 1 : 0);
        bloom_valid_ = true;
    }

    // As the SDL renderer's zoom_blur: the directional blur when its amount is above 0 (BlurOut s, BlurIn 1 / s^2,
    // BlurOut s^4), else the radial one (BlurOut z, z^2, z^4; gain 136/128, the mask)
    static void zoom(const remixapi_Interface& api, const FrameParams& fp) {
        float zoom[3][2] = {{1, 1}, {1, 1}, {1, 1}};
        if (fp.dblur.amount > 0) {
            float sx = fp.dblur.zoom[0], sy = fp.dblur.zoom[1];
            for (int k = 0; k < 3; ++k) {
                zoom[k][0] = k == 1 ? 1.0f / sx : sx;
                zoom[k][1] = k == 1 ? 1.0f / sy : sy;
                sx *= sx;
                sy *= sy;
            }
            set(api, "__b3.zoom.mode", "1");
            set(api, "__b3.zoom.centre", "%.6f %.6f", double(fp.dblur.centre[0]), double(fp.dblur.centre[1]));
            set(api, "__b3.zoom.radius", "1 1");
            set(api, "__b3.zoom.gain", "1");
            set(api, "__b3.zoom.colour", "1");
            set(api, "__b3.zoom.amount", "%.6f", double(std::min(fp.dblur.amount, 1.0f)));
            set(api, "__b3.zoom.flip", "0");
        } else if (fp.blur.amount > 0 && fp.blur.mask != kNone) {
            float zx = fp.blur.uv_scale[0], zy = fp.blur.uv_scale[1];
            for (int k = 0; k < 3; ++k) { zoom[k][0] = zx; zoom[k][1] = zy; zx *= zx; zy *= zy; }
            set(api, "__b3.zoom.mode", "2");
            set(api, "__b3.zoom.centre", "%.6f %.6f", double(fp.blur.centre[0]), double(fp.blur.centre[1]));
            set(api, "__b3.zoom.radius", "%.6f %.6f", double(fp.blur.radius[0]), double(fp.blur.radius[1]));
            set(api, "__b3.zoom.gain", "%.6f", double(136.0f / 128.0f));
            set(api, "__b3.zoom.colour", "%.6f", double(fp.blur.colour));
            set(api, "__b3.zoom.amount", "%.6f", double(fp.blur.amount));
            set(api, "__b3.zoom.flip", "%d", fp.blur.flip ? 1 : 0);
        } else {
            set(api, "__b3.zoom.mode", "0");
            set(api, "__b3.zoom.amount", "0");
            return;
        }
        set(api, "__b3.zoom.zoom0", "%.6f %.6f", double(zoom[0][0]), double(zoom[0][1]));
        set(api, "__b3.zoom.zoom1", "%.6f %.6f", double(zoom[1][0]), double(zoom[1][1]));
        set(api, "__b3.zoom.zoom2", "%.6f %.6f", double(zoom[2][0]), double(zoom[2][1]));
    }

    // As the SDL renderer's draw_sun: the sprites over the frame, faded by the sky share of fp.sun_box when the test is on
    bool sun(const remixapi_Interface& api, const FrameParams& fp, std::uint64_t key) {
        const auto it = fp.sun_sprites.empty() ? sheets_.end() : sheets_.find(key);
        const int n = it == sheets_.end() ? 0 : int(std::min<std::size_t>(fp.sun_sprites.size(), 13));
        if (n == 0) {
            if (sun_sent_ != 0) { set(api, "__b3.sun.on", "0"); set(api, "__b3.sun.count", "0"); }
            sun_sent_ = 0;
            return fp.sun_sprites.empty();
        }
        const Sheet& sh = it->second;
        set(api, "__b3.sun.on", "1");
        set(api, "__b3.sun.test", "%d", fp.sun_occlusion ? 1 : 0);
        set(api, "__b3.sun.sheet", "%.7f %.7f %.7f %.7f", double(sh.uv[0]), double(sh.uv[1]), double(sh.uv[2]), double(sh.uv[3]));
        const float* b = fp.sun_box;
        set(api, "__b3.sun.box", "%.6f %.6f %.6f %.6f", double(b[0]), double(b[1]), double(b[2]), double(b[3]));
        set(api, "__b3.sun.count", "%d", n);
        char key_name[32];
        for (int k = 0; k < n; ++k) {
            const FrameParams::SunSprite& s = fp.sun_sprites[std::size_t(k)];
            std::snprintf(key_name, sizeof key_name, "__b3.sun.rect%d", k);
            set(api, key_name, "%.6f %.6f %.6f %.6f", double(s.rect[0]), double(s.rect[1]), double(s.rect[2]), double(s.rect[3]));
            std::snprintf(key_name, sizeof key_name, "__b3.sun.uv%d", k);
            set(api, key_name, "%.7f %.7f %.7f %.7f", double(s.uv[0]), double(s.uv[1]), double(s.uv[2]), double(s.uv[3]));
            std::snprintf(key_name, sizeof key_name, "__b3.sun.rgb%d", k);
            set(api, key_name, "%.6f %.6f %.6f 0", double(s.rgb[0]), double(s.rgb[1]), double(s.rgb[2]));
        }
        sun_sent_ = n;
        return true;
    }

    // As the SDL renderer's lens drops pass (weather, rain)
    void drops(const remixapi_Interface& api, const FrameParams::Drops& d) {
        const int n = std::clamp(d.count, 0, FrameParams::Drops::kMax);
        if (n == 0 && drops_sent_ == 0) return;
        set(api, "__b3.drops.count", "%d", n);
        drops_sent_ = n;
        if (n == 0) return;
        set(api, "__b3.drops.aspect", "%.6f", double(d.aspect));
        char key_name[32];
        for (int k = 0; k < n; ++k) {
            std::snprintf(key_name, sizeof key_name, "__b3.drops.d%d", k);
            set(api, key_name, "%.6f %.6f %.6f %.6f", double(d.drop[k][0]), double(d.drop[k][1]), double(d.drop[k][2]), double(d.drop[k][3]));
        }
    }
};

}  // namespace b3gfx
