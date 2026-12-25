// b3gfx Remix backend: remodelled cars (docs/remix-backend.md, "Remodelled cars"). One file per car, <CAR>.b3car, in B3_REMIX_CARS
// (default: the folder remix-cars beside the game), its pictures in textures/ there. Written by car_pack.py;
// the layout below and that tool change together (kCarFileVersion).
//
// A file says which draws of the original car it replaces, by the content key of the draw (RemixDevice::mesh). Each new part belongs
// to one of these draws and lies in that draw's own space, so doors, bonnet, bumpers and wheels move as in the game. At rest a part is
// a plain mesh shared by every car of its kind. A dented one is drawn from a second mesh with the damage zones as bones, which the
// runtime bends on the graphics card: eight zones and one bone at rest, five influences a point (up to four zones and what is left of 1).
// The brake calipers are drawn with the wheel but do not turn with it.
//
// A car's body has about 75 parts, three to each material. While it is not dented, the parts that move as one (the same matrix: the body, each
// door) are drawn joined, one mesh a material: fewer overlapping boxes for every ray that passes the car. For that a frame's draws wait for
// finish(). A set of draws gets its joined meshes once it has been seen in kSettled frames in a row. Parts that can glow
// stay on their own (each lamp has its own light).
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "b3gfx_remix_paint.h"
#include "remix/remix_c.h"

namespace b3gfx {
namespace {

class RemixCars {
public:
    using Log = std::function<void(const std::string&)>;
    // what the backend knows about the draw
    struct Draw {
        std::uint64_t content = 0;     // the draw's content key
        std::uint64_t picture = 0;     // the hash of the car's picture in the game: its colour
        const float* model = nullptr;  // column-major
        const float (*zones)[16] = nullptr;   // the damage zones' matrices, column-major; null: not dented
        int zone_count = 0;
        float lamp = 0.0f;             // how brightly this draw's lamp glows (emissive intensity), 0: off
        remixapi_MaterialHandle own_paint = nullptr;   // for a colour the file does not know: the material made from the game's own picture
        const OwnPaint* own = nullptr; // the player's own paint (CAR PAINT); null: the game's colours
        bool new_bsdf = false;         // the runtime reads remixapi_MaterialInfoOpenPbrEXT
    };

    // reads the head of every file: which draws are replaced. False: no cars there
    bool start(const char* folder, Log log) {
        log_ = std::move(log);
        std::error_code ec;
        folder_ = std::filesystem::absolute(folder && *folder ? folder : "remix-cars", ec);
        if (!std::filesystem::is_directory(folder_, ec)) return false;
        std::vector<std::filesystem::path> files;
        for (const auto& f : std::filesystem::directory_iterator(folder_, ec))
            if (f.path().extension() == ".b3car") files.push_back(f.path());
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            Car c;
            c.file = f;
            if (!read(c, true)) { log_("car " + f.filename().string() + ": not readable, or another version of the file; left out"); continue; }
            for (std::size_t i = 0; i < c.draws.size(); ++i) draws_[c.draws[i].key].emplace_back(std::uint32_t(cars_.size()), std::uint32_t(i));
            for (const Colour& k : c.colours) pictures_.insert(k.picture);
            cars_.push_back(std::move(c));
        }
        log_("remodelled cars: " + std::to_string(cars_.size()) + " from " + folder_.string() + ", " + std::to_string(draws_.size()) + " draws replaced");
        return !cars_.empty();
    }
    bool any() const { return !cars_.empty(); }
    bool known(std::uint64_t content) const { return draws_.count(content) != 0; }
    bool known_colour(std::uint64_t picture) const { return pictures_.count(picture) != 0; }

    // draws the new parts in place of the original draw; false: the original has to be drawn (no such car, or it cannot be made)
    bool draw(remixapi_Interface& remix, const Draw& d) {
        const auto at = draws_.find(d.content);
        if (at == draws_.end()) return false;
        // Several cars can share one of the game's parts (wheels, the chassis of the trailers), each with a new one of its own: it belongs to the car that knows
        // the picture of this draw; without such a car to the one whose body came last.
        const Owner* owner = &at->second.front();
        if (at->second.size() > 1) {
            int best = 0;
            for (const Owner& o : at->second) {
                const Car& k = cars_[o.first];
                const bool picture = std::any_of(k.colours.begin(), k.colours.end(), [&](const Colour& q) { return q.picture == d.picture; });
                const int fit = 2 * picture + (o.first == body_car_);
                if (fit > best) { best = fit; owner = &o; }
            }
        }
        Car& c = cars_[owner->first];
        if (c.failed) return false;
        if (!c.loaded && !load(remix, c)) return false;
        const DrawKey& key = c.draws[owner->second];
        if (key.role == kNothing) return true;
        if (!key.wheel) { std::memcpy(body_, d.model, sizeof body_); body_car_ = owner->first; }
        const Colour* paint = nullptr;
        for (const Colour& k : c.colours) if (k.picture == d.picture) paint = &k;
        if (paint && d.own) paint = own_colour(remix, owner->first, *paint, *d.own);
        const bool dented = d.zones && d.zone_count > 0;
        if (join_ && !dented && !key.wheel && key.role == kOwn) wait(owner->first, d, paint, key.painted);
        else draw_parts(remix, c, key, d, d.model, paint);
        return true;
    }

    // after the last draw of a frame: the cars that waited
    void finish(remixapi_Interface& remix) {
        ++frame_;
        bool made = false;   // (one set a frame: a big one takes a few ms)
        for (std::size_t g = 0; g < waiting_; ++g) {
            Group& w = groups_[g];
            Car& c = cars_[w.car];
            // (the game sorts a car's panels by their distance from the camera: the same draws in another order are the same set)
            std::sort(w.draws.begin(), w.draws.end(), [](const Draw& a, const Draw& b) { return a.content < b.content; });
            std::uint64_t set = mix(&w.car, sizeof w.car);
            for (const Draw& d : w.draws) set = mix(&d.content, sizeof d.content, set);
            Joined& j = joined_[set];
            if (j.last != frame_) { j.seen = j.last + 1 == frame_ ? j.seen + 1 : 1; j.last = frame_; }
            if (!j.ready && !made && j.seen >= kSettled) { join(remix, c, w, set, j); made = true; }
            if (!j.ready) {
                for (const Draw& d : w.draws) draw_parts(remix, c, {d.content, kOwn, false, false}, d, w.model, w.paint);
                continue;
            }
            for (const JoinedPart& p : j.parts)
                draw_mesh(remix, p.mesh, own_material(remix, c, p.material, w.paint, w.own_paint, p.lamp == kNoLamp ? 0.0f : w.draws[p.lamp].lamp, w.draws.front().new_bsdf), w.model, nullptr);
            joined_count_ += unsigned(j.parts.size());
        }
        waiting_ = 0;
        forget_colours(remix);
    }
    void set_join(bool on) { join_ = on; }

    // this frame's parts, and how many of them were bent (then 0)
    std::pair<unsigned, unsigned> take_counts() { const auto r = std::make_pair(drawn_, bent_); drawn_ = bent_ = 0; return r; }
    unsigned take_joined() { return std::exchange(joined_count_, 0u); }   // how many of them were joined ones

    void release(remixapi_Interface& remix) {
        for (Car& c : cars_) {
            for (Part& p : c.parts)
                for (remixapi_MeshHandle* h : {&p.still, &p.bending}) if (*h) { remix.DestroyMesh(*h); *h = nullptr; }
            c.points.clear();
            c.points.shrink_to_fit();
            c.corners.clear();
            c.corners.shrink_to_fit();
            c.parts.clear();
            c.loaded = false;
        }
        for (auto& kv : joined_) for (JoinedPart& p : kv.second.parts) if (p.lamp == kNoLamp) remix.DestroyMesh(p.mesh);   // (a lamp's is its part's)
        joined_.clear();
        waiting_ = 0;
        for (auto& kv : made_) if (kv.second) remix.DestroyMaterial(kv.second);
        made_.clear();
        for (auto& kv : own_) for (remixapi_TextureHandle t : kv.second->textures) if (t) remix.DestroyTexture(t);
        own_.clear();
        shown_.clear();
    }

private:
    static constexpr std::uint32_t kCarFileVersion = 1;
    static constexpr int kBones = 9, kInfluences = 5;   // (bone 8: at rest)
    enum : std::uint32_t { kOpaque = 0, kGlass = 1, kPaint = 2 };      // Material::kind
    enum : std::uint32_t { kLit = 1, kBlend = 2, kDull = 4 };          // Material::flags: glows when its lamp is on; blended by the alpha of its colour picture (spinning rotor discs); paint without lacquer and flakes (containers)
    enum : std::uint32_t { kOwn = 0, kBlurredWheel = 1, kNothing = 2 };  // DrawKey::role

    // the file, as car_pack.py writes it (little endian, packed)
#pragma pack(push, 1)
    struct FileHead { char magic[4]; std::uint32_t version; char name[32]; std::uint32_t materials, colours, draws, parts, points, corners; };
    struct FileMaterial { char name[32]; std::uint32_t kind, flags; float colour[3], rough, metal, coat, coat_rough; char albedo[64], rough_map[64], metal_map[64], normal[64]; };
    struct FileColour { std::uint64_t picture; float edge[3]; char albedo[64], metal_map[64], normal[64]; };
    struct FileDraw { std::uint64_t key; std::uint32_t role; };
    struct FilePart { std::uint64_t key; std::uint32_t material, side, wheel, zoned, first_point, points, first_corner, corners; };
    struct FilePoint { float p[3], n[3], t[2]; std::uint8_t zone[4]; float share[4]; };
#pragma pack(pop)
    static_assert(sizeof(FileHead) == 64 && sizeof(FileMaterial) == 324 && sizeof(FileColour) == 212 && sizeof(FileDraw) == 12 && sizeof(FilePart) == 40 &&
                  sizeof(FilePoint) == 52);

    using Material = FileMaterial;
    using Colour = FileColour;
    struct DrawKey { std::uint64_t key; std::uint32_t role; bool wheel, painted; };   // painted: one of its parts has the car's paint
    struct Part {
        std::uint64_t key = 0;
        std::uint32_t material = 0, side = 0, first_point = 0, points = 0, first_corner = 0, corners = 0;
        bool wheel = false, zoned = false, still_failed = false, bending_failed = false;
        remixapi_MeshHandle still = nullptr, bending = nullptr;
    };
    struct Car {
        std::filesystem::path file;
        std::string name;
        std::vector<Material> materials;
        std::vector<Colour> colours;
        std::vector<DrawKey> draws;
        std::vector<Part> parts;
        std::vector<FilePoint> points;
        std::vector<std::uint32_t> corners;
        bool loaded = false, failed = false;
    };
    // the draws of one car with one matrix, waiting for the end of the frame (their Draw::model is not used). paint, own_paint: of its painted draws
    struct Group { std::uint32_t car = 0; bool painted = false; const Colour* paint = nullptr; remixapi_MaterialHandle own_paint = nullptr; float model[16] = {}; std::vector<Draw> draws; };
    // a car in a paint of the player's own (b3gfx_remix_paint.h): made on a worker, until then the car shows the paint it had
    struct Own {
        Colour colour{};   // picture: this paint's key; albedo, metal_map: the textures' hashes as text; normal: the car's
        int finish = 0;
        bool ready = false, failed = false;
        std::uint64_t last = 0;   // the frame that used it last
        std::future<OwnPaintPictures> work;
        remixapi_TextureHandle textures[2] = {};
        std::vector<std::uint64_t> materials;   // keys in made_
    };
    struct JoinedPart { std::uint32_t material, lamp; remixapi_MeshHandle mesh; };   // lamp: the place in the group of the draw whose light it has (kNoLamp: it cannot glow)
    static constexpr std::uint32_t kNoLamp = ~0u;
    struct Joined { unsigned seen = 0; std::uint64_t last = 0; bool ready = false; std::vector<JoinedPart> parts; };
    static constexpr unsigned kSettled = 20;

    // FNV-1a 64, as the backend's other keys
    static std::uint64_t mix(const void* data, std::size_t n, std::uint64_t h = 0xcbf29ce484222325ull) {
        const auto* p = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
        return h;
    }
    template <class T> static bool take(std::FILE* f, std::vector<T>& v, std::uint32_t n) {
        v.resize(n);
        return n == 0 || std::fread(v.data(), sizeof(T), n, f) == n;
    }
    static bool text_ok(const char* s, std::size_t n) { return std::memchr(s, 0, n) != nullptr; }

    // head_only: names and draws; else everything, every number checked against the file's own sizes
    static bool read(Car& c, bool head_only) {
        std::FILE* f = _wfopen(c.file.c_str(), L"rb");
        if (!f) return false;
        const std::unique_ptr<std::FILE, int (*)(std::FILE*)> closer(f, &std::fclose);
        FileHead h;
        if (std::fread(&h, sizeof h, 1, f) != 1 || std::memcmp(h.magic, "B3CR", 4) != 0 || h.version != kCarFileVersion || !text_ok(h.name, sizeof h.name)) return false;
        if (h.materials > 1000 || h.colours > 100 || h.draws > 1000 || h.parts > 5000 || h.points > 5000000 || h.corners > 20000000) return false;
        std::vector<FileDraw> draws;
        if (!take(f, c.materials, h.materials) || !take(f, c.colours, h.colours) || !take(f, draws, h.draws)) return false;
        for (const Material& m : c.materials)
            if (m.kind > kPaint || !text_ok(m.name, 32) || !text_ok(m.albedo, 64) || !text_ok(m.rough_map, 64) || !text_ok(m.metal_map, 64) || !text_ok(m.normal, 64)) return false;
        for (const Colour& k : c.colours) if (!text_ok(k.albedo, 64) || !text_ok(k.metal_map, 64) || !text_ok(k.normal, 64)) return false;
        c.name = h.name;
        std::vector<FilePart> parts;
        if (!take(f, parts, h.parts)) return false;
        c.draws.clear();
        for (const FileDraw& d : draws) {
            if (d.role > kNothing) return false;
            bool wheel = d.role != kOwn;
            bool painted = false;
            for (const FilePart& p : parts)
                if (p.key == d.key) {
                    wheel = wheel || p.wheel;
                    painted = painted || (p.material < c.materials.size() && c.materials[p.material].kind == kPaint);
                }
            c.draws.push_back({d.key, d.role, wheel, painted});
        }
        if (head_only) return true;
        c.parts.clear();
        for (const FilePart& p : parts) {
            if (p.material >= h.materials || p.side > 2 || p.points == 0 || p.corners % 3 != 0 || std::uint64_t(p.first_point) + p.points > h.points ||
                std::uint64_t(p.first_corner) + p.corners > h.corners) return false;
            Part q;
            q.key = p.key; q.material = p.material; q.side = p.side; q.wheel = p.wheel != 0; q.zoned = p.zoned != 0;
            q.first_point = p.first_point; q.points = p.points; q.first_corner = p.first_corner; q.corners = p.corners;
            c.parts.push_back(q);
        }
        if (!take(f, c.points, h.points) || !take(f, c.corners, h.corners)) return false;
        for (const Part& p : c.parts)
            for (std::uint32_t i = 0; i < p.corners; ++i) if (c.corners[p.first_corner + i] >= p.points) return false;
        return true;
    }
    void wait(std::uint32_t car, const Draw& d, const Colour* paint, bool painted) {
        Group* at = nullptr;
        for (std::size_t g = waiting_; g-- > 0 && !at;) {
            Group& w = groups_[g];
            if (w.car == car && std::memcmp(w.model, d.model, sizeof w.model) == 0 && (!painted || !w.painted || (w.paint == paint && w.own_paint == d.own_paint))) at = &w;
        }
        if (!at) {
            if (waiting_ == groups_.size()) groups_.emplace_back();
            at = &groups_[waiting_++];
            at->car = car;
            at->painted = false;
            at->paint = nullptr;
            at->own_paint = nullptr;
            std::memcpy(at->model, d.model, sizeof at->model);
            at->draws.clear();
        }
        if (painted && !at->painted) { at->painted = true; at->paint = paint; at->own_paint = d.own_paint; }
        at->draws.push_back(d);
    }
    void join(remixapi_Interface& remix, const Car& c, const Group& w, std::uint64_t set, Joined& j) {
        std::vector<std::vector<std::uint32_t>> of(c.materials.size());
        for (std::uint32_t k = 0; k < w.draws.size(); ++k)
            for (std::uint32_t i = 0; i < c.parts.size(); ++i) {
                const Part& p = c.parts[i];
                if (p.key != w.draws[k].content || !p.still) continue;
                if (c.materials[p.material].flags & kLit) j.parts.push_back({p.material, k, p.still});
                else of[p.material].push_back(i);
            }
        for (std::uint32_t m = 0; m < of.size(); ++m)
            if (!of[m].empty())
                if (const remixapi_MeshHandle h = make_mesh(remix, c, of[m], false, mix(&m, sizeof m, set))) j.parts.push_back({m, kNoLamp, h});
        j.ready = true;
    }

    const Colour* own_colour(remixapi_Interface& remix, std::uint32_t car, const Colour& base, const OwnPaint& p) {
        const int mode = p.mode & ~OwnPaint::kRims;
        if (!mode) return &base;
        std::uint64_t key = mix(&mode, sizeof mode, mix(&base.picture, sizeof base.picture, mix("own paint", 9)));
        if (mode & OwnPaint::kRecolour) { key = mix(p.main, sizeof p.main, key); key = mix(p.second, sizeof p.second, key); }
        if (mode & OwnPaint::kDecals) key = mix(p.decal, sizeof p.decal, key);
        const auto shown = [&]() -> const Colour* {   // meanwhile
            const auto s = shown_.find(car);
            if (s == shown_.end()) return &base;
            const auto o = own_.find(s->second);
            if (o == own_.end() || !o->second->ready) return &base;
            o->second->last = frame_;
            return &o->second->colour;
        };
        auto at = own_.find(key);
        if (at == own_.end()) {
            for (const auto& kv : own_) if (!kv.second->ready && !kv.second->failed) return shown();   // one at a time (a colour being dragged)
            auto o = std::make_unique<Own>();
            o->colour = base;
            o->colour.picture = key;
            o->finish = mode & OwnPaint::kFinish;
            const std::filesystem::path pictures = folder_ / L"textures";
            o->work = std::async(std::launch::async, [p, albedo = pictures / base.albedo, metal = *base.metal_map ? pictures / base.metal_map : std::filesystem::path()] {
                std::vector<std::uint8_t> a, m;
                int w = 0, h = 0, mw = 0, mh = 0;
                if (!read_car_dds(albedo, w, h, a)) return OwnPaintPictures{};
                if (!metal.empty() && (!read_car_dds(metal, mw, mh, m) || mw != w || mh != h)) m.clear();
                return make_own_paint(p, std::move(a), w, h, m);
            });
            at = own_.emplace(key, std::move(o)).first;
        }
        Own& o = *at->second;
        o.last = frame_;
        if (o.failed) return &base;
        if (!o.ready) {
            if (o.work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return shown();
            const OwnPaintPictures made = o.work.get();
            o.failed = !made.ok;
            for (int i = 0; i < 2 && !o.failed; ++i) {
                const std::vector<std::uint8_t>& pixels = i ? made.metal : made.albedo;
                remixapi_TextureInfo ti = {};
                ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
                ti.hash = mix(&i, sizeof i, key);
                ti.width = std::uint32_t(made.size_w);
                ti.height = std::uint32_t(made.size_h);
                ti.depth = 1;
                ti.mipLevels = std::uint32_t(made.levels);
                ti.format = i ? REMIXAPI_FORMAT_R8G8B8A8_UNORM : REMIXAPI_FORMAT_R8G8B8A8_SRGB;
                ti.data = pixels.data();
                ti.dataSize = pixels.size();
                o.failed = remix.CreateTexture(&ti, &o.textures[i]) != REMIXAPI_ERROR_CODE_SUCCESS;
                char* name = i ? o.colour.metal_map : o.colour.albedo;
                std::snprintf(name, sizeof o.colour.albedo, "0x%016llX", static_cast<unsigned long long>(ti.hash));
            }
            log_("car " + cars_[car].name + ": the player's own paint " + (o.failed ? "cannot be made, the game's colour stays" : "made") + ", " + std::to_string(made.size_w) + " texels wide");
            if (o.failed) return &base;
            std::memcpy(o.colour.edge, made.edge, sizeof o.colour.edge);
            o.ready = true;
        }
        shown_[car] = key;
        return &o.colour;
    }
    // own paints that no frame needed for a while (at most kOwnKept stay)
    void forget_colours(remixapi_Interface& remix) {
        for (auto it = own_.begin(); it != own_.end() && own_.size() > kOwnKept;) {
            Own& o = *it->second;
            if ((!o.ready && !o.failed) || o.last + 240 > frame_) { ++it; continue; }
            for (const std::uint64_t key : o.materials)
                if (const auto m = made_.find(key); m != made_.end()) { if (m->second) remix.DestroyMaterial(m->second); made_.erase(m); }
            for (remixapi_TextureHandle t : o.textures) if (t) remix.DestroyTexture(t);
            it = own_.erase(it);
        }
    }
    // a wheel's rim in the colour the player gave it
    static bool rim(const Material& m) {
        for (const char* n : {"alloy", "lip", "cast", "tchrome"}) if (!std::strcmp(m.name, n)) return true;
        return false;
    }
    remixapi_MaterialHandle rim_material(remixapi_Interface& remix, const Car& c, std::uint32_t index, const float colour[3], bool new_bsdf) {
        const OwnPaint::Look l = OwnPaint::look(colour);
        const std::uint32_t rgb = std::uint32_t(l.rgb[0] * 255.0f + 0.5f) << 16 | std::uint32_t(l.rgb[1] * 255.0f + 0.5f) << 8 | std::uint32_t(l.rgb[2] * 255.0f + 0.5f);
        const std::uint64_t key = mix(&rgb, sizeof rgb, mix(&index, sizeof index, mix(c.name.data(), c.name.size(), mix("b3car rim", 9))));
        if (const auto known = made_.find(key); known != made_.end()) return known->second;
        Material m = c.materials[index];
        *m.albedo = *m.metal_map = *m.rough_map = 0;
        for (int k = 0; k < 3; ++k) m.colour[k] = l.rgb[k];
        m.metal = l.metal;
        m.rough = 0.35f;
        m.coat = 1.0f;
        m.coat_rough = 0.05f;
        return make_material(remix, c, m, key, nullptr, 0, new_bsdf);
    }

    // the parts of one draw, each on its own
    void draw_parts(remixapi_Interface& remix, Car& c, const DrawKey& key, const Draw& d, const float* model, const Colour* paint) {
        const bool dented = d.zones && d.zone_count > 0;
        remixapi_Transform bones[kBones];
        if (dented)
            for (int z = 0; z < kBones; ++z)
                for (int r = 0; r < 3; ++r)
                    for (int k = 0; k < 4; ++k) bones[z].matrix[r][k] = z < std::min(d.zone_count, kBones - 1) ? d.zones[z][k * 4 + r] : r == k ? 1.0f : 0.0f;
        for (std::uint32_t i = 0; i < c.parts.size(); ++i) {
            Part& p = c.parts[i];
            if (key.role == kBlurredWheel ? !p.wheel : p.key != key.key) continue;
            float m[16];
            if (p.side) {
                bool turned = false;
                still_frame(model, m, turned);
                if (turned != (p.side == 2)) continue;   // (the wheels of one side have frames turned by half a turn: they take side 2, a mirrored caliper)
            } else {
                std::memcpy(m, model, sizeof m);
            }
            const bool bend = dented && p.zoned;
            remixapi_MeshHandle& mesh = bend ? p.bending : p.still;
            if (!mesh && !(bend ? p.bending_failed : p.still_failed)) {
                mesh = make_mesh(remix, c, {i}, bend, part_tag(c, i, bend));
                if (!mesh) (bend ? p.bending_failed : p.still_failed) = true;
            }
            const bool tinted = d.own && (d.own->mode & OwnPaint::kRims) && p.wheel && rim(c.materials[p.material]);
            draw_mesh(remix, mesh, tinted ? rim_material(remix, c, p.material, d.own->rim, d.new_bsdf) : own_material(remix, c, p.material, paint, d.own_paint, d.lamp, d.new_bsdf), m, bend ? bones : nullptr);
        }
    }
    remixapi_MaterialHandle own_material(remixapi_Interface& remix, const Car& c, std::uint32_t index, const Colour* paint, remixapi_MaterialHandle own_paint, float lamp, bool new_bsdf) {
        const Material& m = c.materials[index];
        if (m.kind == kPaint) return paint ? material(remix, c, index, paint, 0.0f, new_bsdf) : own_paint;
        return material(remix, c, index, nullptr, (m.flags & kLit) ? lamp : 0.0f, new_bsdf);
    }
    void draw_mesh(remixapi_Interface& remix, remixapi_MeshHandle mesh, remixapi_MaterialHandle own, const float* m, const remixapi_Transform* bones) {
        if (!mesh || !own) return;
        remixapi_InstanceInfo ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = mesh;
        ii.doubleSided = 1;
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 4; ++k) ii.transform.matrix[r][k] = m[k * 4 + r];
        remixapi_InstanceInfoMaterialOverrideEXT mo = {};
        mo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
        mo.material = own;
        remixapi_InstanceInfoBoneTransformsEXT bt = {};
        bt.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT;
        bt.boneTransforms_values = bones;
        bt.boneTransforms_count = kBones;
        if (bones) mo.pNext = &bt;
        ii.pNext = &mo;
        remix.DrawInstance(&ii);
        ++drawn_;
        bent_ += bones != nullptr;
    }

    bool load(remixapi_Interface& remix, Car& c) {
        if (!read(c, false)) {
            c.failed = true;
            log_("car " + c.name + ": the file is damaged; the original is drawn");
            return false;
        }
        c.loaded = true;
        // everything that shows at rest at once, so nothing appears one by one while the car drives
        for (std::size_t i = 0; i < c.parts.size(); ++i) {
            c.parts[i].still = make_mesh(remix, c, {std::uint32_t(i)}, false, part_tag(c, i, false));
            c.parts[i].still_failed = !c.parts[i].still;
        }
        log_("car " + c.name + ": " + std::to_string(c.parts.size()) + " parts, " + std::to_string(c.corners.size() / 3) + " triangles, " + std::to_string(c.colours.size()) + " colours");
        return true;
    }

    static std::uint64_t part_tag(const Car& c, std::size_t part, bool bend) {
        const std::uint64_t tag = std::uint64_t(part) << 1 | (bend ? 1u : 0u);
        return mix(&tag, sizeof tag, mix(c.name.data(), c.name.size(), mix("b3car", 5)));
    }
    // one mesh of these parts (of one material)
    remixapi_MeshHandle make_mesh(remixapi_Interface& remix, const Car& c, const std::vector<std::uint32_t>& parts, bool bend, std::uint64_t hash) {
        std::vector<remixapi_HardcodedVertex> v;
        std::vector<std::uint32_t> idx, bone;
        std::vector<float> weight;
        std::size_t points = 0, corners = 0;
        for (const std::uint32_t i : parts) { points += c.parts[i].points; corners += c.parts[i].corners; }
        v.reserve(points);
        idx.reserve(corners);
        if (bend) { weight.reserve(points * kInfluences); bone.reserve(points * kInfluences); }
        for (const std::uint32_t part : parts) {
            const Part& p = c.parts[part];
            const std::uint32_t base = std::uint32_t(v.size());
            for (std::uint32_t i = 0; i < p.points; ++i) {
                const FilePoint& s = c.points[p.first_point + i];
                remixapi_HardcodedVertex q = {};
                std::memcpy(q.position, s.p, sizeof s.p);
                std::memcpy(q.normal, s.n, sizeof s.n);
                std::memcpy(q.texcoord, s.t, sizeof s.t);
                q.color = 0xFFFFFFFFu;
                v.push_back(q);
                if (!bend) continue;
                float rest = 1.0f;
                for (int k = 0; k < 4; ++k) {
                    const float w = std::clamp(s.share[k], 0.0f, 1.0f);
                    weight.push_back(w);
                    bone.push_back(std::min<std::uint32_t>(s.zone[k], kBones - 1));
                    rest -= w;
                }
                weight.push_back(std::max(rest, 0.0f));   // (the runtime works the last one out itself)
                bone.push_back(kBones - 1);
            }
            // the file's front faces are counter-clockwise, Remix's the other way
            for (std::uint32_t t = 0; t + 2 < p.corners; t += 3)
                for (const std::uint32_t k : {t, t + 2, t + 1}) idx.push_back(base + c.corners[p.first_corner + k]);
        }
        remixapi_MeshInfoSurfaceTriangles surf = {};
        surf.vertices_values = v.data();
        surf.vertices_count = v.size();
        surf.indices_values = idx.data();
        surf.indices_count = idx.size();
        if (bend) {
            surf.skinning_hasvalue = 1;
            surf.skinning_value.bonesPerVertex = kInfluences;
            surf.skinning_value.blendWeights_values = weight.data();
            surf.skinning_value.blendWeights_count = std::uint32_t(weight.size());
            surf.skinning_value.blendIndices_values = bone.data();
            surf.skinning_value.blendIndices_count = std::uint32_t(bone.size());
        }
        remixapi_MeshInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
        mi.hash = hash;
        mi.surfaces_values = &surf;
        mi.surfaces_count = 1;
        remixapi_MeshHandle h = nullptr;
        const remixapi_ErrorCode e = remix.CreateMesh(&mi, &h);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (fails_++ < 5) log_("car " + c.name + ": CreateMesh failed (error " + std::to_string(int(e)) + ") for part " + std::to_string(parts.front()));
            return nullptr;
        }
        return h;
    }

    // the wheel's place and steering without its turning: its axle, and the body's up made square to it
    void still_frame(const float* wheel, float out[16], bool& turned) const {
        auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
        float x[3] = {wheel[0], wheel[1], wheel[2]};
        const float len = std::max(std::sqrt(dot(x, x)), 1e-6f);
        for (float& a : x) a /= len;
        turned = dot(x, body_) < 0.0f;
        float y[3];
        const float k = dot(x, body_ + 4);
        for (int i = 0; i < 3; ++i) y[i] = body_[4 + i] - k * x[i];
        const float ly = std::max(std::sqrt(dot(y, y)), 1e-6f);
        for (float& a : y) a /= ly;
        const float z[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
        const float ry = std::sqrt(dot(wheel + 4, wheel + 4)), rz = std::sqrt(dot(wheel + 8, wheel + 8));   // (the frame's own scale stays)
        for (int i = 0; i < 3; ++i) { out[i] = x[i] * len; out[4 + i] = y[i] * ry; out[8 + i] = z[i] * rz; out[12 + i] = wheel[12 + i]; }
        out[3] = out[7] = out[11] = 0.0f;
        out[15] = 1.0f;
    }

    remixapi_MaterialHandle material(remixapi_Interface& remix, const Car& c, std::uint32_t index, const Colour* paint, float lit, bool new_bsdf) {
        const Material& m = c.materials[index];
        const std::uint32_t level = std::uint32_t(std::lround(std::max(lit, 0.0f) * 64.0f));
        std::uint64_t key = mix(&index, sizeof index, mix(c.name.data(), c.name.size(), mix("b3car material", 14)));
        if (paint) key = mix(&paint->picture, sizeof paint->picture, key);
        key = mix(&level, sizeof level, key);
        const auto known = made_.find(key);
        if (known != made_.end()) return known->second;
        return make_material(remix, c, m, key, paint, level, new_bsdf);
    }
    remixapi_MaterialHandle make_material(remixapi_Interface& remix, const Car& c, const Material& m, std::uint64_t key, const Colour* paint, std::uint32_t level, bool new_bsdf) {
        const auto of = paint ? own_.find(paint->picture) : own_.end();
        const int finish = of != own_.end() ? of->second->finish : 0;
        if (of != own_.end()) of->second->materials.push_back(key);
        const bool lacquer = paint && !(m.flags & kDull);
        auto path = [&](const char* file) { return !*file ? std::wstring() : !std::strncmp(file, "0x", 2) ? std::wstring(file, file + std::strlen(file)) : (folder_ / L"textures" / file).wstring(); };
        const std::wstring albedo = path(paint ? paint->albedo : m.albedo), rough = paint ? std::wstring() : path(m.rough_map), metal = path(paint ? paint->metal_map : m.metal_map),
                           normal = path(paint ? paint->normal : m.normal);
        auto use = [](const std::wstring& s) { return s.empty() ? nullptr : s.c_str(); };
        remixapi_MaterialInfoOpaqueEXT opaque = {};
        opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
        opaque.roughnessTexture = use(rough);
        opaque.metallicTexture = use(metal);
        opaque.albedoConstant = {m.colour[0], m.colour[1], m.colour[2]};
        opaque.opacityConstant = 1.0f;
        opaque.roughnessConstant = !lacquer ? m.rough : finish == OwnPaint::kChrome ? 0.05f : finish == OwnPaint::kMetallic ? 0.28f : 0.38f;
        opaque.metallicConstant = paint ? 0.0f : m.metal;
        opaque.alphaTestType = 7;
        if (m.flags & kBlend) {
            opaque.blendType_hasvalue = 1;
            opaque.blendType_value = 0;   // (alpha)
        }
        remixapi_MaterialInfoOpaqueClearCoatEXT coat = {};
        remixapi_MaterialInfoOpenPbrEXT pbr = {};
        if (lacquer || m.coat > 0.0f) {
            coat.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT;
            coat.clearCoatWeight = lacquer ? 1.0f : m.coat;
            coat.clearCoatRoughness = lacquer ? 0.02f : m.coat_rough;
            opaque.pNext = &coat;
            if (new_bsdf) {
                pbr.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT;
                pbr.bodySize = 104;
                pbr.revision = 1;
                pbr.flags = REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF | REMIXAPI_OPEN_PBR_FLAG_COAT;
                pbr.coatColor = {1.0f, 1.0f, 1.0f};
                pbr.coatIor = lacquer ? 1.6f : 1.5f;
                if (lacquer) {
                    pbr.flags |= REMIXAPI_OPEN_PBR_FLAG_SPECULAR;
                    pbr.specularWeight = 1.0f;
                    pbr.specularColor = {paint->edge[0], paint->edge[1], paint->edge[2]};
                    pbr.specularIor = 1.5f;
                }
                pbr.pNext = opaque.pNext;
                opaque.pNext = &pbr;
            }
        }
        // glass and lenses: one thin sheet, coloured by what a single passage lets through (light through a lamp goes twice)
        remixapi_MaterialInfoTranslucentEXT glass = {};
        glass.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT;
        glass.transmittanceTexture = use(albedo);
        glass.refractiveIndex = 1.5f;
        glass.transmittanceColor = {m.colour[0], m.colour[1], m.colour[2]};
        glass.thinWallThickness_hasvalue = 1;
        glass.thinWallThickness_value = 0.005f;
        glass.transmittanceMeasurementDistance = glass.thinWallThickness_value;
        remixapi_MaterialInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
        mi.pNext = m.kind == kGlass ? static_cast<void*>(&glass) : static_cast<void*>(&opaque);
        mi.hash = key;
        mi.albedoTexture = m.kind == kGlass ? nullptr : use(albedo);
        mi.normalTexture = use(normal);
        if (level) {
            mi.emissiveIntensity = float(level) / 64.0f;
            mi.emissiveColorConstant = {1.0f, 0.93f, 0.82f};   // (a filament lamp; the lens in front of it gives the colour)
        }
        mi.spriteSheetRow = 1;
        mi.spriteSheetCol = 1;
        mi.filterMode = 1;
        mi.wrapModeU = 1;
        mi.wrapModeV = 1;
        remixapi_MaterialHandle h = nullptr;
        const remixapi_ErrorCode e = remix.CreateMaterial(&mi, &h);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (fails_++ < 5) log_("car " + c.name + ": CreateMaterial failed (error " + std::to_string(int(e)) + ") for " + m.name);
            h = nullptr;
        }
        return made_[key] = h;
    }

    Log log_;
    std::filesystem::path folder_;
    std::vector<Car> cars_;
    using Owner = std::pair<std::uint32_t, std::uint32_t>;          // car, its draw
    std::unordered_map<std::uint64_t, std::vector<Owner>> draws_;   // content key -> the cars that have it (more than one: a wheel of the game that several cars share)
    std::uint32_t body_car_ = 0;   // the car whose body was drawn last
    std::unordered_map<std::uint64_t, remixapi_MaterialHandle> made_;
    float body_[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};   // the body drawn last (its wheels follow it)
    std::vector<Group> groups_;      // this frame's first waiting_ of them are in use
    std::size_t waiting_ = 0;
    std::unordered_map<std::uint64_t, Joined> joined_;   // by the car and its draws
    std::uint64_t frame_ = 0;
    bool join_ = true;
    unsigned drawn_ = 0, bent_ = 0, joined_count_ = 0;
    int fails_ = 0;
    static constexpr std::size_t kOwnKept = 4;
    std::unordered_map<std::uint64_t, std::unique_ptr<Own>> own_;   // the player's own paints, by their key
    std::unordered_map<std::uint32_t, std::uint64_t> shown_;        // car -> the own paint it showed last
    std::unordered_set<std::uint64_t> pictures_;                    // every colour the files know
};

}  // namespace
}  // namespace b3gfx
