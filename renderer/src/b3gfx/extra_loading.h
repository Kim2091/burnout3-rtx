// The new look of a track still loading (written by the Remix backend, read by the wait at the end of a loading screen,
// src/b3replay/inproc.cpp b3r_scene_wait). It is always false without the Remix backend.
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#pragma once

#include <atomic>
#include <cstdint>

namespace b3gfx {

inline std::atomic<bool>& extra_loading() {
    static std::atomic<bool> on{false};
    return on;
}

// When the track's files count as loaded. The runtime sees a changed file some frames after it was written, so its count of
// loading mods is 0 at first: the wait lasts until the count has been up and is 0 again, or until it did not go up for kStartMs.
class ExtraLoading {
public:
    static constexpr std::uint64_t kStartMs = 3000;
    void begin(std::uint64_t now_ms) { waiting_ = true; seen_ = false; since_ = now_ms; }
    // once a frame, with the runtime's count; returns whether something still loads
    bool step(std::uint64_t now_ms, std::uint32_t loading) {
        if (loading > 0) { seen_ = true; return true; }
        if (waiting_ && (seen_ || now_ms - since_ >= kStartMs)) waiting_ = false;
        return waiting_;
    }

private:
    bool waiting_ = false, seen_ = false;
    std::uint64_t since_ = 0;
};

}  // namespace b3gfx
