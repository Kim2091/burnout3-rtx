// b3gfx Remix backend: draws that do not change, registered once (docs/remix-backend.md, "Standing draws").
//
// The game sends the whole track again every frame, some 2,500 draws, and with a mod's new ground, trees and rooms in their place the
// runtime handles some 20,000 parts for them, every frame, on one thread: that thread then sets the frame rate, not the graphics card.
// The runtime can keep draws ("retained instances"): a kept draw is described once and after that only shown or hidden.
//
// Here a draw is its whole description: mesh, material, place, sides, categories, colours and blending. The table looks each one up:
//   known                    nothing is sent; it stays as it is
//   new, at the track's own origin        kept from this frame on (the pieces of the track)
//   new, placed by a matrix  sent as before until it has stood still for kSettle frames, then kept (signs, lamps, cones: what a car can
//                            knock over makes a new description every frame while it moves, and none of those is kept)
// A kept draw the game does not send is hidden, and forgotten after kForget frames. The kept ones do not depend on the camera.
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#pragma once

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "remix/remix_c.h"

namespace b3gfx {
namespace {

class RemixStatic {
public:
    struct Api {
        PFN_remixapi_CreateRetainedInstances create = nullptr;
        PFN_remixapi_UpdateRetainedInstances update = nullptr;
        PFN_remixapi_DestroyRetainedInstances destroy = nullptr;
        PFN_remixapi_DrawRetainedInstances draw = nullptr;
    };
    static constexpr std::uint32_t kSettle = 8;        // frames
    static constexpr std::uint32_t kForget = 3600;     // frames the game has not sent it

    // False: the runtime cannot keep draws; then every draw goes the old way
    bool start(const Api& api) {
        api_ = api;
        return able_ = api_.create && api_.update && api_.destroy && api_.draw;
    }
    bool able() const { return able_; }

    void begin() { ++frame_; }

    // True: the table shows this draw. False: the caller sends it. `placed`: it has a matrix of its own
    bool take(const remixapi_InstanceInfo& ii, const remixapi_InstanceInfoBlendEXT& bl, remixapi_MaterialHandle material, bool placed) {
        if (!able_) return false;
        Rec r;
        describe(ii, bl, material, r);
        for (;;) {
            const auto [it, first] = slots_.try_emplace(r);
            Slot& s = it->second;
            if (!first && s.frame == frame_) { ++r.copy; continue; }   // the same draw twice in one frame: a second entry
            s.stood = !first && s.frame + 1 == frame_ ? s.stood + 1 : 0;
            s.frame = frame_;
            if (s.refused) return false;
            if (s.handle) return true;
            if (placed && s.stood < kSettle) return false;
            fresh_.push_back(&*it);
            return true;
        }
    }

    // After the frame's draws: registers the new ones, shows and hides, draws what is kept
    void end(const remixapi_Interface& remix) {
        if (!able_) return;
        if (!fresh_.empty()) {
            const std::size_t n = fresh_.size();
            std::vector<remixapi_InstanceInfo> infos(n);
            std::vector<remixapi_InstanceInfoBlendEXT> blends(n);
            std::vector<remixapi_InstanceInfoMaterialOverrideEXT> mats(n);
            std::vector<std::uint64_t> handles(n, 0);
            for (std::size_t i = 0; i < n; ++i) build(fresh_[i]->first, infos[i], blends[i], mats[i]);
            const bool all = api_.create(infos.data(), std::uint32_t(n), handles.data()) == REMIXAPI_ERROR_CODE_SUCCESS;
            for (std::size_t i = 0; i < n; ++i) {
                Slot& s = fresh_[i]->second;
                // (nothing is made when one of them is wrong: then one by one, and the wrong ones the old way from now on)
                if (!all && api_.create(&infos[i], 1, &handles[i]) != REMIXAPI_ERROR_CODE_SUCCESS) handles[i] = 0;
                s.handle = handles[i];
                s.shown = true;
                if (s.handle) { ++made_; continue; }
                s.refused = true;
                ++refused_;
                remix.DrawInstance(&infos[i]);
            }
            fresh_.clear();
        }
        changes_.clear();
        gone_.clear();
        kept_ = shown_ = 0;
        for (auto it = slots_.begin(); it != slots_.end();) {
            Slot& s = it->second;
            const bool now = s.frame == frame_;
            if (!s.handle ? !now : frame_ - s.frame > kForget) {
                if (s.handle) gone_.push_back(s.handle);
                it = slots_.erase(it);
                continue;
            }
            if (s.handle) {
                ++kept_;
                shown_ += now;
                if (now != s.shown) {
                    remixapi_RetainedInstanceUpdate u = {};
                    u.handle = s.handle;
                    u.flags = REMIXAPI_RETAINED_UPDATE_VISIBILITY;
                    u.visible = now ? 1 : 0;
                    changes_.push_back(u);
                    s.shown = now;
                }
            }
            ++it;
        }
        changed_ += unsigned(changes_.size());
        if (!changes_.empty()) api_.update(changes_.data(), std::uint32_t(changes_.size()));
        if (!gone_.empty()) api_.destroy(gone_.data(), std::uint32_t(gone_.size()));
        if (kept_) api_.draw(nullptr);
    }

    // Before the meshes go (another track), or to send everything the old way again
    void release() {
        gone_.clear();
        for (const auto& kv : slots_) if (kv.second.handle) gone_.push_back(kv.second.handle);
        if (!gone_.empty()) api_.destroy(gone_.data(), std::uint32_t(gone_.size()));
        slots_.clear();
        fresh_.clear();
        kept_ = shown_ = 0;
    }

    struct Counts { unsigned kept, shown, made, changed, refused; };
    // how many are kept and shown now; how many were made, shown or hidden and refused since the last call
    Counts take_counts() {
        const Counts c{kept_, shown_, made_, changed_, refused_};
        made_ = changed_ = refused_ = 0;
        return c;
    }

private:
    // the description without its pointers; no gaps between the fields: compared and hashed as bytes
    struct Rec {
        std::uint64_t mesh = 0, material = 0;
        std::uint32_t flags = 0, two_sided = 0, copy = 0;
        float at[12] = {};
        std::uint32_t blend[21] = {};
        bool operator==(const Rec& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
    };
    static_assert(sizeof(Rec) == 16 + 4 * (3 + 12 + 21));
    static_assert(sizeof(Rec) % 8 == 0);
    struct Hash {
        std::size_t operator()(const Rec& r) const {
            std::uint64_t w[sizeof(Rec) / 8], h = 0x9E3779B97F4A7C15ull;
            std::memcpy(w, &r, sizeof w);
            for (std::uint64_t x : w) { h = (h ^ x) * 0xFF51AFD7ED558CCDull; h ^= h >> 32; }
            return std::size_t(h);
        }
    };
    struct Slot {
        std::uint64_t handle = 0;
        std::uint32_t frame = 0, stood = 0;
        bool shown = false, refused = false;
    };

    // every field of the blend description in turn, both ways: what is left out here would not reach the runtime
    template <class B, class F>
    static void blend_fields(B& b, F&& f) {
        f(b.alphaTestEnabled); f(b.alphaTestReferenceValue); f(b.alphaTestCompareOp); f(b.alphaBlendEnabled); f(b.srcColorBlendFactor);
        f(b.dstColorBlendFactor); f(b.colorBlendOp); f(b.textureColorArg1Source); f(b.textureColorArg2Source); f(b.textureColorOperation);
        f(b.textureAlphaArg1Source); f(b.textureAlphaArg2Source); f(b.textureAlphaOperation); f(b.tFactor); f(b.isTextureFactorBlend);
        f(b.srcAlphaBlendFactor); f(b.dstAlphaBlendFactor); f(b.alphaBlendOp); f(b.writeMask); f(b.isVertexColorBakedLighting);
    }
    static void describe(const remixapi_InstanceInfo& ii, const remixapi_InstanceInfoBlendEXT& bl, remixapi_MaterialHandle material, Rec& r) {
        r.mesh = reinterpret_cast<std::uint64_t>(ii.mesh);
        r.material = reinterpret_cast<std::uint64_t>(material);
        r.flags = ii.categoryFlags;
        r.two_sided = ii.doubleSided;
        static_assert(sizeof ii.transform.matrix == sizeof r.at);
        std::memcpy(r.at, ii.transform.matrix, sizeof r.at);
        std::size_t n = 0;
        blend_fields(bl, [&](const auto& v) { r.blend[n++] = std::uint32_t(v); });
    }
    static void build(const Rec& r, remixapi_InstanceInfo& ii, remixapi_InstanceInfoBlendEXT& bl, remixapi_InstanceInfoMaterialOverrideEXT& mo) {
        ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.pNext = &mo;
        ii.categoryFlags = r.flags;
        ii.mesh = reinterpret_cast<remixapi_MeshHandle>(r.mesh);
        std::memcpy(ii.transform.matrix, r.at, sizeof r.at);
        ii.doubleSided = r.two_sided;
        mo = {};
        mo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
        mo.pNext = &bl;
        mo.material = reinterpret_cast<remixapi_MaterialHandle>(r.material);
        bl = {};
        bl.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT;
        std::size_t n = 0;
        blend_fields(bl, [&](auto& v) { v = static_cast<std::remove_reference_t<decltype(v)>>(r.blend[n++]); });
    }

    Api api_;
    bool able_ = false;
    std::uint32_t frame_ = 0;
    std::unordered_map<Rec, Slot, Hash> slots_;
    std::vector<std::pair<const Rec, Slot>*> fresh_;   // (an entry of the map does not move)
    std::vector<remixapi_RetainedInstanceUpdate> changes_;
    std::vector<std::uint64_t> gone_;
    unsigned kept_ = 0, shown_ = 0, made_ = 0, changed_ = 0, refused_ = 0;
};

}  // namespace
}  // namespace b3gfx
