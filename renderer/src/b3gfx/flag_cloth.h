// flag_cloth.h: the waving flags of the Remix backend: one sheet of cloth moved by bones, in place of the game's flat quad with its
// cycle of ten pictures (docs/remix-backend.md, "Flags"). Only the shape and its movement; the drawing is in b3gfx_remix.cpp.
//
// The sheet at rest is the unit square: x along the flag from the pole (0..1), y down the pole (0..1), z 0, normal +z. Its bones stand
// in kRows rows of kColumns; pose() puts them on a wave that runs from the pole to the free end. The wave turns the cloth's
// direction and the places follow by adding up pieces of the same length, so the cloth bends and never stretches. Weights are
// smoothed: the sheet has no kink at a bone.
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace b3gfx {

struct FlagCloth {
    static constexpr int kColumns = 10, kRows = 3, kBones = kColumns * kRows, kInfluences = 4;
    static constexpr int kAcross = 45, kDown = 16;   // faces
    // The share of the quad's edges that is cloth (the pictures have an empty border at the end and below)
    static constexpr float kLength = 0.97f, kHeight = 0.83f;

    struct Quad { float top[3], along[3], down[3]; };   // the pole's top corner; the edges from there along the flag and down the pole
    struct Bone { float m[3][4]; };
    struct Point { float pos[3], normal[3], uv[2], weight[kInfluences]; std::uint32_t bone[kInfluences]; };

    static void sheet(std::vector<Point>& points, std::vector<std::uint32_t>& corners) {
        points.clear();
        corners.clear();
        const auto place = [](float t, int bones, int& first) {   // the two bones beside t, the second one's smoothed share
            const float x = t * float(bones - 1);
            first = std::min(int(x), bones - 2);
            const float u = x - float(first);
            return u * u * (3.0f - 2.0f * u);
        };
        for (int j = 0; j <= kDown; ++j)
            for (int i = 0; i <= kAcross; ++i) {
                const float s = float(i) / kAcross, v = float(j) / kDown;
                int c = 0, r = 0;
                const float a = place(s, kColumns, c), b = place(v, kRows, r);
                Point p = {{s, v, 0}, {0, 0, 1}, {s, v}, {(1 - a) * (1 - b), a * (1 - b), (1 - a) * b, a * b},
                           {std::uint32_t(r * kColumns + c), std::uint32_t(r * kColumns + c + 1), std::uint32_t((r + 1) * kColumns + c),
                            std::uint32_t((r + 1) * kColumns + c + 1)}};
                points.push_back(p);
            }
        for (int j = 0; j < kDown; ++j)
            for (int i = 0; i < kAcross; ++i) {
                const std::uint32_t a = std::uint32_t(j * (kAcross + 1) + i), b = a + 1, c = a + kAcross + 1, d = c + 1;
                for (std::uint32_t k : {a, b, c, c, b, d}) corners.push_back(k);
            }
    }

    // The bones at `time` (s), relative to the quad's top corner. `seed` (0..1): flags beside each other do not move alike
    static void pose(const Quad& q, float time, float seed, Bone out[kBones]) {
        const float length = std::max(size(q.along), 1e-3f) * kLength;
        float a[3], d[3], n[3];
        for (int c = 0; c < 3; ++c) { a[c] = q.along[c] * kLength / length; d[c] = q.down[c] * kHeight; }
        cross(a, d, n);
        unit(n);
        // a flag that hangs from a slanted pole moves little, one that flies from an upright pole a lot
        const float level = std::sqrt(std::max(0.0f, 1.0f - a[1] * a[1]));
        const float strength = 0.16f + 0.40f * level * level;
        // the waves run at the wind's speed: slow on a large flag, quick on a small one
        const float waves = 1.30f, rate = 4.2f * waves / length;
        const float gust = 1.0f + 0.22f * std::sin(0.61f * time + 6.28f * seed) + 0.12f * std::sin(1.37f * time + 17.0f * seed);
        const auto turn = [&](float s, int row) {
            const float v = float(row) / (kRows - 1), tau = 6.2831853f;
            const float hold = 1.0f - std::exp(-4.5f * s);   // sewn to the pole: straight there
            const float w1 = std::sin(tau * (waves * s - rate * time + seed - 0.16f * v));
            const float w2 = std::sin(tau * (2.3f * waves * s - 1.7f * rate * time + 2.7f * seed + 0.31f * v));
            return strength * gust * hold * (w1 * (0.90f + 0.20f * v) + 0.38f * w2);
        };
        float p[kRows][kColumns][3], t[kRows][kColumns][3];
        const float piece = length / (kColumns - 1);
        for (int r = 0; r < kRows; ++r) {
            float was = turn(0.0f, r);
            for (int c = 0; c < kColumns; ++c) {
                const float now = turn(float(c) / (kColumns - 1), r), mid = 0.5f * (was + now);
                for (int k = 0; k < 3; ++k) {
                    t[r][c][k] = std::cos(now) * a[k] + std::sin(now) * n[k];
                    p[r][c][k] = c ? p[r][c - 1][k] + piece * (std::cos(mid) * a[k] + std::sin(mid) * n[k]) : d[k] * float(r) / (kRows - 1);
                }
                was = now;
            }
        }
        for (int r = 0; r < kRows; ++r)
            for (int c = 0; c < kColumns; ++c) {
                const int up = std::max(r - 1, 0), low = std::min(r + 1, kRows - 1);
                float x[3], y[3], z[3];
                for (int k = 0; k < 3; ++k) {
                    x[k] = t[r][c][k] * length;
                    y[k] = (p[low][c][k] - p[up][c][k]) * float(kRows - 1) / float(low - up);
                }
                cross(x, y, z);
                unit(z);
                Bone& b = out[r * kColumns + c];
                const float s = float(c) / (kColumns - 1), v = float(r) / (kRows - 1);
                for (int k = 0; k < 3; ++k) {
                    b.m[k][0] = x[k];
                    b.m[k][1] = y[k];
                    b.m[k][2] = z[k];
                    b.m[k][3] = p[r][c][k] - s * x[k] - v * y[k];
                }
            }
    }

private:
    static float size(const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
    static void unit(float* v) { const float l = std::max(size(v), 1e-9f); for (int k = 0; k < 3; ++k) v[k] /= l; }
    static void cross(const float* a, const float* b, float* o) {
        o[0] = a[1] * b[2] - a[2] * b[1];
        o[1] = a[2] * b[0] - a[0] * b[2];
        o[2] = a[0] * b[1] - a[1] * b[0];
    }
};

}  // namespace b3gfx
