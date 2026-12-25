// b3gfx Remix backend: one mod per track (docs/remix-backend.md, "Track mods").
//
// The runtime loads every mesh of a mod into the card's memory when it opens the mod, drawn or not, so the new ground, cliffs, mountains
// and rooms of all 18 tracks cannot lie in one mod. They lie in a mod of their own, whose mod.usda names only the layers of the track the
// game has loaded. The runtime watches that file and loads the mod again, in the background, when it changes.
//
// The folder (B3_REMIX_TRACK_MOD, default rtx-remix/mods/burnout3-rtx-track beside the game) holds
//   tracks.tsv     picture key (hex), tab, track: pictures of the game that only this one track has
//   <track>.usda   the layers of that track; none.usda: no track (menus, tracks without new ground)
//   mod.usda       a copy of one of them, written here
// Which track the game loads shows in the pictures it uploads: two different ones of the same track decide.
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace b3gfx {
namespace {

class RemixTracks {
public:
    using Log = std::function<void(const std::string&)>;
    static constexpr int kDeciding = 2;   // so many different pictures of one track

    // Before the runtime starts: reads the table and puts the mod at "no track" (or at `fixed`, for tests). False: no such mod
    bool start(const std::filesystem::path& folder, const char* fixed, Log log) {
        log_ = std::move(log);
        folder_ = folder;
        std::ifstream f(folder_ / "tracks.tsv");
        if (!f) return false;
        std::string line;
        while (std::getline(f, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            const std::size_t tab = line.find('\t');
            if (tab == std::string::npos || line[0] == '#') continue;
            char* end = nullptr;
            const std::uint64_t key = std::strtoull(line.c_str(), &end, 16);
            if (end == line.c_str() + tab && key) track_of_[key] = line.substr(tab + 1);
        }
        on_ = !track_of_.empty();
        fixed_ = fixed && *fixed;
        if (on_) select(fixed_ ? fixed : "none");
        return on_;
    }

    // a picture was uploaded (its key)
    void picture(std::uint64_t key) {
        if (!on_ || fixed_) return;
        const auto it = track_of_.find(key);
        if (it == track_of_.end()) return;
        auto& seen = seen_[it->second];
        seen.insert(key);
        if (int(seen.size()) >= kDeciding && it->second != now_) select(it->second);
    }

    // the game dropped everything it had loaded: the next track is found again. The mod stays as it is until then, so the same track
    // again (a restart, the next event there) costs nothing
    void cleared() { seen_.clear(); }

    const std::string& track() const { return now_; }
    // the track's files were replaced since the last call: the runtime loads them now
    bool take_changed() { return std::exchange(changed_, false); }

private:
    void select(const std::string& track) {
        now_ = track;
        std::error_code ec;
        std::filesystem::path from = folder_ / (track + ".usda");
        const bool have = std::filesystem::is_regular_file(from, ec);
        if (!have) from = folder_ / "none.usda";
        std::string text, old;
        if (!read(from, text)) { log_("track mod: " + from.string() + " is missing, the mod stays as it is"); return; }
        const std::filesystem::path to = folder_ / "mod.usda", tmp = folder_ / "mod.usda.new";
        if (read(to, old) && old == text) { log_("track mod: " + track + (have ? "" : " (no new ground)") + ", loaded already"); return; }
        {
            std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
            o << text;
            if (!o.flush()) { log_("track mod: cannot write " + tmp.string()); return; }
        }
        std::filesystem::rename(tmp, to, ec);   // in one step: the runtime never reads half a file
        if (ec) { log_("track mod: cannot replace " + to.string() + ": " + ec.message()); return; }
        changed_ = true;
        log_("track mod: " + track + (have ? "" : " (no new ground)"));
    }
    static bool read(const std::filesystem::path& p, std::string& out) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        return true;
    }

    Log log_;
    std::filesystem::path folder_;
    std::unordered_map<std::uint64_t, std::string> track_of_;
    std::unordered_map<std::string, std::unordered_set<std::uint64_t>> seen_;
    std::string now_;
    bool on_ = false, fixed_ = false, changed_ = false;
};

}  // namespace
}  // namespace b3gfx
