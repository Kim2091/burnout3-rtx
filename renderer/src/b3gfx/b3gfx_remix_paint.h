// b3gfx Remix backend: the player's own paint (the CAR PAINT panel: CarParams::paint_mode) on the remodelled cars.
//
// A remodelled car has a colour picture and a metal map for each of the game's eight colours. For a colour of the player's own both are
// made again from those of the colour the game draws the car in: the texels of the main paint and of the second colour take the new
// colour at their own shade, so seams, dirt and shading stay; signs, rubber and lamps stay as they are, unless the player turns them off or
// colours them. Which texel is what: the game's paint map (b3asset/carpaint.h, the same layout, but only 256 texels wide) says where to look,
// the texel's own colour decides, so edges stay as sharp as the picture's.
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

#include "b3asset/bc.h"

namespace b3gfx {
namespace {

struct OwnPaint {
    enum : int { kRecolour = 1, kNoDecals = 2, kFinish = 12, kMetallic = 4, kPearl = 8, kChrome = 12, kDecals = 16, kRims = 32 };   // CarParams::paint_mode
    int mode = 0;
    float main[3] = {}, second[3] = {}, decal[3] = {}, rim[3] = {};   // as the player chose them, sRGB 0..1
    std::shared_ptr<const std::vector<std::uint8_t>> mask;            // RGBA8: R main paint, G second colour, B sign, A the shade under a sign / 2
    int mask_w = 0, mask_h = 0;

    static float lin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
    static float srgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }
    static float ramp(float v, float from, float to) { return std::clamp((v - from) / (to - from), 0.0f, 1.0f); }

    // What a colour becomes: its reflectance (linear) and how much of it is metal. The rule of the cars' own colours: metal flakes under
    // lacquer, but black and white are pigment
    struct Look { float rgb[3]; float metal; };
    static Look look(const float c[3]) {
        const float hi = std::max({c[0], c[1], c[2]}), lo = std::min({c[0], c[1], c[2]});
        const float colourful = ramp(hi > 0.0f ? 1.0f - lo / hi : 0.0f, 0.12f, 0.30f), grey = ramp(hi, 0.20f, 0.35f) * (1.0f - ramp(hi, 0.80f, 0.92f));
        Look l;
        for (int k = 0; k < 3; ++k) l.rgb[k] = 0.75f * lin(std::clamp(c[k], 0.0f, 1.0f));
        l.metal = grey + (1.0f - grey) * colourful;
        return l;
    }
};

// The two pictures of a car in the player's paint, every level back to back, RGBA8
struct OwnPaintPictures {
    bool ok = false;
    int size_w = 0, size_h = 0, levels = 0;
    std::vector<std::uint8_t> albedo, metal;
    float edge[3] = {0.4f, 0.4f, 0.4f};
};

// The top level of a DDS file with a DX10 header: BC7 (98, 99) to RGBA8, BC4 (80) to the red channel of RGBA8
inline bool read_car_dds(const std::filesystem::path& file, int& w, int& h, std::vector<std::uint8_t>& out) {
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> f(_wfopen(file.c_str(), L"rb"), &std::fclose);
    std::uint8_t head[148];
    if (!f || std::fread(head, sizeof head, 1, f.get()) != 1 || std::memcmp(head, "DDS ", 4) != 0 || std::memcmp(head + 84, "DX10", 4) != 0) return false;
    std::uint32_t hh, ww, format;
    std::memcpy(&hh, head + 12, 4);
    std::memcpy(&ww, head + 16, 4);
    std::memcpy(&format, head + 128, 4);
    if (!ww || !hh || ww > 8192 || hh > 8192 || ww % 4 || hh % 4 || (format != 80 && format != 98 && format != 99)) return false;
    w = int(ww);
    h = int(hh);
    const std::size_t block = format == 80 ? 8 : 16;
    std::vector<std::uint8_t> data(std::size_t(ww / 4) * (hh / 4) * block);
    if (std::fread(data.data(), 1, data.size(), f.get()) != data.size()) return false;
    out.resize(std::size_t(ww) * hh * 4);
    if (format != 80) {
        b3asset::bc_decode(b3asset::kBC7, data.data(), w, h, out.data());
        return true;
    }
    for (std::uint32_t by = 0; by < hh / 4; ++by)
        for (std::uint32_t bx = 0; bx < ww / 4; ++bx) {
            const std::uint8_t* b = &data[(std::size_t(by) * (ww / 4) + bx) * 8];
            int v[8] = {b[0], b[1]};
            if (v[0] > v[1]) for (int i = 1; i < 7; ++i) v[i + 1] = ((7 - i) * v[0] + i * v[1] + 3) / 7;
            else {
                for (int i = 1; i < 5; ++i) v[i + 1] = ((5 - i) * v[0] + i * v[1] + 2) / 5;
                v[6] = 0;
                v[7] = 255;
            }
            std::uint64_t bits = 0;
            for (int i = 0; i < 6; ++i) bits |= std::uint64_t(b[2 + i]) << (8 * i);
            for (std::uint32_t i = 0; i < 16; ++i, bits >>= 3) {
                std::uint8_t* p = &out[(std::size_t(by * 4 + i / 4) * ww + bx * 4 + i % 4) * 4];
                p[0] = p[1] = p[2] = std::uint8_t(v[bits & 7]);
                p[3] = 255;
            }
        }
    return true;
}

// (on a worker) `albedo` is the car's colour picture, RGBA8 sRGB, `metal` its metal map (empty: none)
inline OwnPaintPictures make_own_paint(const OwnPaint& p, std::vector<std::uint8_t> albedo, int w, int h, const std::vector<std::uint8_t>& metal) {
    OwnPaintPictures out;
    if (!p.mask || p.mask_w <= 0 || p.mask_h <= 0 || p.mask->size() < std::size_t(p.mask_w) * std::size_t(p.mask_h) * 4) return out;
    const std::vector<std::uint8_t>& mask = *p.mask;
    std::array<float, 256> to_lin;
    for (int i = 0; i < 256; ++i) to_lin[std::size_t(i)] = OwnPaint::lin(float(i) / 255.0f);
    std::vector<std::uint8_t> to_srgb(4096);
    for (int i = 0; i < 4096; ++i) to_srgb[std::size_t(i)] = std::uint8_t(OwnPaint::srgb(float(i) / 4095.0f) * 255.0f + 0.5f);
    auto level = [&](float v) { return to_srgb[std::size_t(std::clamp(v, 0.0f, 1.0f) * 4095.0f + 0.5f)]; };
    // The paint map gives small letters and numbers to the second colour as well. That one is for areas only: what is narrower than
    // 2 * kWide + 1 texels of the map and lies in other paint is a sign (texels without any paint, round a part, do not count).
    constexpr int kWide = 4;
    const std::size_t mw = std::size_t(p.mask_w), mh = std::size_t(p.mask_h);
    std::vector<std::uint8_t> wide(mw * mh), area(mw * mh);
    auto reach = [&](std::size_t x, std::size_t y, auto&& each) {
        for (std::size_t v = y > kWide ? y - kWide : 0; v <= std::min(mh - 1, y + kWide); ++v)
            for (std::size_t u = x > kWide ? x - kWide : 0; u <= std::min(mw - 1, x + kWide); ++u) each(v * mw + u);
    };
    for (std::size_t y = 0; y < mh; ++y)
        for (std::size_t x = 0; x < mw; ++x) {
            if (mask[(y * mw + x) * 4 + 1] < 128) continue;
            bool all = true;
            reach(x, y, [&](std::size_t n) { const std::uint8_t* q = &mask[n * 4]; all = all && (q[1] >= 128 || q[0] + q[1] + q[2] < 32); });
            wide[y * mw + x] = all;
        }
    for (std::size_t y = 0; y < mh; ++y)
        for (std::size_t x = 0; x < mw; ++x) {
            if (!mask[(y * mw + x) * 4 + 1]) continue;
            bool any = false;
            reach(x, y, [&](std::size_t n) { any = any || wide[n]; });
            if (any) area[y * mw + x] = mask[(y * mw + x) * 4 + 1];
        }
    // the picture's own main and second colour: the median of the texels that the paint map gives to them alone
    auto middle = [&](int channel, float c[3]) {
        std::array<std::array<std::uint32_t, 256>, 3> count{};
        std::uint32_t n = 0;
        for (int y = 0; y < p.mask_h; ++y)
            for (int x = 0; x < p.mask_w; ++x) {
                const std::size_t in = std::size_t(y) * mw + std::size_t(x);
                if ((channel ? area[in] : mask[in * 4]) < 250) continue;
                const int px = std::min(w - 1, (2 * x + 1) * w / (2 * p.mask_w)), py = std::min(h - 1, (2 * y + 1) * h / (2 * p.mask_h));
                const std::uint8_t* t = &albedo[(std::size_t(py) * std::size_t(w) + std::size_t(px)) * 4];
                for (std::size_t k = 0; k < 3; ++k) ++count[k][t[k]];
                ++n;
            }
        if (n < 64) return false;
        for (std::size_t k = 0; k < 3; ++k) {
            std::uint32_t sum = 0;
            int v = 0;
            while (v < 255 && (sum += count[k][std::size_t(v)]) * 2 < n) ++v;
            c[k] = float(std::max(v, 1));
        }
        return true;
    };
    float own[2][3] = {};
    if (!middle(0, own[0])) return out;
    const bool two = middle(1, own[1]);
    // how much a texel is this colour, at any shade of it
    auto alike = [](const std::uint8_t* t, const float c[3]) {
        const float cc = c[0] * c[0] + c[1] * c[1] + c[2] * c[2], s = (t[0] * c[0] + t[1] * c[1] + t[2] * c[2]) / cc;
        float off = 0.0f;
        for (int k = 0; k < 3; ++k) off = std::max(off, std::abs(float(t[k]) - s * c[k]));
        return (1.0f - OwnPaint::ramp(off, 14.0f, 34.0f)) * OwnPaint::ramp(s, 0.12f, 0.30f) * (1.0f - OwnPaint::ramp(s, 1.6f, 1.9f));
    };
    const float ref = to_lin[std::size_t(std::max({own[0][0], own[0][1], own[0][2]}))];
    OwnPaint::Look to[2] = {OwnPaint::look(p.main), OwnPaint::look(p.second)};
    const OwnPaint::Look sign = OwnPaint::look(p.decal);
    const int finish = p.mode & OwnPaint::kFinish;
    const bool recolour = p.mode & OwnPaint::kRecolour;
    if (!recolour)
        for (int i = 0; i < 2; ++i) for (int k = 0; k < 3; ++k) to[i].rgb[k] = to_lin[std::size_t(own[i][k])];
    for (OwnPaint::Look& l : to) {
        const float top = std::max({l.rgb[0], l.rgb[1], l.rgb[2], 0.01f});
        if (finish == OwnPaint::kMetallic) l.metal = 1.0f;
        if (finish == OwnPaint::kPearl) l.metal = 0.6f;
        if (finish == OwnPaint::kChrome) { l.metal = 1.0f; for (float& c : l.rgb) c = 0.9f * (0.7f + 0.3f * c / top); }
    }
    const bool own_metal = finish != 0 || recolour;   // else the metal stays the car's own
    std::vector<std::uint8_t> met(albedo.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t at = (std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4;
            // the paint map between its texels
            const float mx = (float(x) + 0.5f) * float(p.mask_w) / float(w) - 0.5f, my = (float(y) + 0.5f) * float(p.mask_h) / float(h) - 0.5f;
            const int x0 = int(std::floor(mx)), y0 = int(std::floor(my));
            const float fx = mx - float(x0), fy = my - float(y0);
            float m[4] = {}, second = 0.0f;
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const std::size_t in = std::size_t(std::clamp(y0 + j, 0, p.mask_h - 1)) * mw + std::size_t(std::clamp(x0 + i, 0, p.mask_w - 1));
                    const std::uint8_t* q = &mask[in * 4];
                    const float share = (i ? fx : 1.0f - fx) * (j ? fy : 1.0f - fy) / 255.0f;
                    for (int k = 0; k < 4; ++k) m[k] += share * q[k];
                    second += share * area[in];
                }
            std::uint8_t* t = &albedo[at];
            const float shade = to_lin[std::max({t[0], t[1], t[2]})] / ref;
            const float a = std::min(1.0f, 2.5f * m[0]) * alike(t, own[0]);
            const float b = two ? std::min(1.0f - a, std::min(1.0f, 2.5f * second) * alike(t, own[1])) : 0.0f;
            float rest = std::min(1.0f - a - b, std::min(1.0f, 2.0f * (m[1] + m[2])));   // signs, and second colours of another shade
            const float under = to_lin[std::size_t(std::clamp(2.0f * m[3] * std::max({own[0][0], own[0][1], own[0][2]}), 0.0f, 255.0f))] / ref;
            float c[3], metal_was = metal.empty() ? 0.0f : metal[at] / 255.0f, mm = metal_was;
            for (int k = 0; k < 3; ++k) {
                const float was = to_lin[t[k]];
                const float first = recolour || finish == OwnPaint::kChrome ? to[0].rgb[k] * shade : was, other = recolour || finish == OwnPaint::kChrome ? to[1].rgb[k] * shade : was;
                const float over = p.mode & OwnPaint::kNoDecals ? to[0].rgb[k] * under : p.mode & OwnPaint::kDecals ? sign.rgb[k] * shade : was;
                c[k] = a * first + b * other + rest * over + (1.0f - a - b - rest) * was;
            }
            if (own_metal) mm += a * (to[0].metal - metal_was) + b * (to[1].metal - metal_was);
            if (p.mode & OwnPaint::kNoDecals) mm += rest * ((own_metal ? to[0].metal : 1.0f) - metal_was);
            for (int k = 0; k < 3; ++k) t[k] = level(c[k]);
            const std::uint8_t mv = std::uint8_t(std::clamp(mm, 0.0f, 1.0f) * 255.0f + 0.5f);
            met[at] = met[at + 1] = met[at + 2] = mv;
            met[at + 3] = 255;
        }
    const float top = std::max({to[0].rgb[0], to[0].rgb[1], to[0].rgb[2], 0.01f});
    for (int k = 0; k < 3; ++k) out.edge[k] = 0.3f + 0.2f * to[0].rgb[k] / top;   // (as the cars' own: a panel darkens as it turns away)
    if (finish == OwnPaint::kPearl) for (int k = 0; k < 3; ++k) out.edge[k] = 0.45f + 0.55f * to[0].rgb[(k + 1) % 3] / top;   // the hue turns towards the edges
    if (finish == OwnPaint::kChrome) for (float& e : out.edge) e = 1.0f;
    // the smaller levels
    out.size_w = w;
    out.size_h = h;
    out.levels = 1;
    std::size_t from = 0;
    for (int lw = w, lh = h; lw > 1 || lh > 1; ++out.levels) {
        const int nw = std::max(1, lw / 2), nh = std::max(1, lh / 2);
        const std::size_t base = albedo.size();
        albedo.resize(base + std::size_t(nw) * std::size_t(nh) * 4);
        met.resize(albedo.size());
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
                for (std::size_t k = 0; k < 4; ++k) {
                    int s = 2, n = 2;
                    for (int j = 0; j < 2; ++j)
                        for (int i = 0; i < 2; ++i) {
                            const std::size_t q = from + (std::size_t(std::min(lh - 1, y * 2 + j)) * std::size_t(lw) + std::size_t(std::min(lw - 1, x * 2 + i))) * 4 + k;
                            s += albedo[q];
                            n += met[q];
                        }
                    const std::size_t d = base + (std::size_t(y) * std::size_t(nw) + std::size_t(x)) * 4 + k;
                    albedo[d] = std::uint8_t(s / 4);
                    met[d] = std::uint8_t(n / 4);
                }
        from = base;
        lw = nw;
        lh = nh;
    }
    out.albedo = std::move(albedo);
    out.metal = std::move(met);
    out.ok = true;
    return out;
}

}  // namespace
}  // namespace b3gfx
