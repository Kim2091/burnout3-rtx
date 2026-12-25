// b3gfx Remix backend (docs/remix-backend.md): the window's 3D picture path traced by an RTX Remix runtime (Remix Plus)
// through the Remix API, with no D3D9 device of the game's. Selected with B3_RENDERER=remix on Windows builds made
// with B3GFX_REMIX (tools/native/build_win_cross.py --remix); the SDL GPU renderer stays the default.
//
// How it works: RemixDevice wraps an ordinary SdlDevice created without a window (`inner_`). Every resource call goes to
// both: the inner device keeps the GPU copies the offscreen paths need (F12 screenshots, the car pages' pictures, the
// HUD's own drawing), and this device keeps a CPU copy of each buffer and texture. A window frame (draw_frame,
// draw_views) is sent to Remix instead: the camera from FrameParams::view_proj, one Remix mesh per distinct draw range
// (vertex buffer, index buffer, first index, index count; created once, keyed by the content of that range, so the key
// is the same in every run and on every load of the route, and a UV scroll -- a separate DrawItem field -- never
// changes it), one Remix texture and material per game texture (keyed by its texels; the raster name, when the scene
// gives one, is its asset name), one per-frame instance per DrawItem with its own model matrix. Remix presents into the
// game's window.
//
// What is not sent yet (counted in the [b3remix] stats line): the 2D stage (HUD, menus; B3_REMIX_HUD=1 composites it
// over Remix's picture with DrawScreenOverlay, see draw_hud), the sky dome (Remix's own sky), line meshes (track type 3),
// effects and particles, the night mode's light passes, and draws from buffers the game rewrites every frame. Cars are
// damaged on the CPU (car.vert's zone blend; B3_REMIX_DAMAGE=0: undamaged). See docs/remix-backend.md for the list and the options.
//
// Copyright (c) 2026 the burnout3-native contributors. MIT (LICENSE).
#if defined(_WIN32) && defined(B3GFX_REMIX)

#include "b3gfx/b3gfx.h"

#include <SDL3/SDL.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "remix/remix_c.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "b3gfx_remix_showroom.h"
#include "extra_loading.h"
#include "b3gfx_remix_cars.h"
#include "b3gfx_remix_tracks.h"
#include "b3gfx_remix_fx.h"
#include "b3gfx_remix_static.h"
#include "b3gfx_remix_hud.h"
#include "flag_cloth.h"

namespace b3gfx {

namespace {

// FNV-1a 64 over bytes, continued from `h` (stable across runs and builds: the asset keys mods name)
std::uint64_t fnv(const void* data, std::size_t n, std::uint64_t h = 0xcbf29ce484222325ull) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}

// A file's FNV-1a hash and size (the start log's versions); 0 when it cannot be read
std::uint64_t file_hash(const std::wstring& path, std::uint64_t* size = nullptr) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return 0;
    std::vector<unsigned char> buf(1 << 20);
    std::uint64_t h = 0xcbf29ce484222325ull, n = 0;
    std::size_t got;
    while ((got = std::fread(buf.data(), 1, buf.size(), f)) > 0) { h = fnv(buf.data(), got, h); n += got; }
    std::fclose(f);
    if (size) *size = n;
    return h;
}
// The mod folder's .usda files hashed in name order, and every file counted (the start log's versions)
void mod_hash(const std::wstring& dir, std::vector<std::pair<std::wstring, std::uint64_t>>& usda, std::uint64_t& files, std::uint64_t& bytes) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        const std::wstring full = dir + L"\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { mod_hash(full, usda, files, bytes); continue; }
        ++files;
        bytes += (std::uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (name.size() > 5 && name.compare(name.size() - 5, 5, L".usda") == 0) usda.emplace_back(full, file_hash(full));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
std::uint64_t nonzero(std::uint64_t h) { return h ? h : 1; }

const char* env(const char* name) { const char* v = std::getenv(name); return v && *v ? v : nullptr; }
bool env_on(const char* name, bool def) { const char* v = env(name); return v ? v[0] != '0' : def; }
float env_f(const char* name, float def) { const char* v = env(name); return v ? float(std::atof(v)) : def; }

void logf(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    std::printf("[b3remix] ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    std::fflush(stdout);
    va_end(ap);
}

// The values InstanceInfoBlendEXT takes: the runtime casts them straight to its own types (rtx_frontend_interface.cpp),
// so they are Vulkan's (VkBlendFactor, VkBlendOp, VkCompareOp) and Remix's (RtTextureArgSource, DxvkRtTextureOperation),
// not D3D9's
enum : std::uint32_t {
    kBlendZero = 0, kBlendOne = 1, kBlendSrcAlpha = 6, kBlendInvSrcAlpha = 7,   // VkBlendFactor
    kBlendOpAdd = 0,                                                           // VkBlendOp
    kCmpGreaterEqual = 6, kCmpAlways = 7,                                      // VkCompareOp
    kArgNone = 0, kArgTexture = 1, kArgVertexColour = 2, kArgTFactor = 3,      // RtTextureArgSource
    kOpSelectArg1 = 1, kOpSelectArg2 = 2, kOpModulate = 3,                                       // DxvkRtTextureOperation
};

// The GS modulates in its display units (sRGB); Remix multiplies the vertex colour into the albedo after the texture's
// sRGB decode, so a colour that tints a texel goes in linear: byte -> 255 (byte / 255)^2.2
inline std::uint32_t to_linear(std::uint32_t b) {
    static const auto lut = [] {
        std::array<std::uint8_t, 256> t{};
        for (int i = 0; i < 256; ++i) t[std::size_t(i)] = std::uint8_t(std::lround(255.0 * std::pow(i / 255.0, 2.2)));
        return t;
    }();
    return lut[std::min<std::uint32_t>(b, 255)];
}
// A game colour that multiplies the picture in the GS's display units (the sun's colour, the specular sheen's, the
// night grade's world multiplier, the moonlight) as a linear multiplier: (texel x c)^2.2 = texel^2.2 x c^2.2. The
// options it feeds take linear colours (NUMOS's sunGroundColor and moon colour scale linear radiance; the tonemapper's
// __grade.tint is a matrix on the linear picture, rtx_color_grade_math.h).
inline void gs_hue_to_linear(const float* in, float* out) {
    for (int k = 0; k < 3; ++k) out[k] = std::pow(std::max(in[k], 0.0f), 2.2f);
}

struct RangeKey {
    BufferId vb, ib;
    std::uint32_t first, count;
    bool operator==(const RangeKey& o) const { return vb == o.vb && ib == o.ib && first == o.first && count == o.count; }
};
struct RangeKeyHash {
    std::size_t operator()(const RangeKey& k) const {
        std::uint64_t h = fnv(&k.vb, sizeof k.vb);
        h = fnv(&k.ib, sizeof k.ib, h);
        h = fnv(&k.first, sizeof k.first, h);
        return std::size_t(fnv(&k.count, sizeof k.count, h));
    }
};

struct TexEntry {
    std::vector<std::uint8_t> pixels;   // RGBA8, every level back to back (freed once the Remix texture exists)
    int w = 0, h = 0, levels = 0;
    std::uint64_t hash = 0;             // texel content (stable): the Remix texture's handle / hash
    std::string name;                   // the raster's name, when the scene gives it (name_texture)
    bool created = false, failed = false;
    bool dynamic = false;               // update_texture's (movies): not sent
    std::uint8_t mean_a = 255;          // level 0's mean alpha and its share of texels below half alpha (x255): the draw
    std::uint8_t cut_share = 0;         // list's log (B3_REMIX_DUMP), to tell cutouts from soft layers
    std::uint8_t mean_rgb[3] = {};      // (the log too) level 0's mean colour over its texels at half alpha or more
    bool baked_shadow = false;          // a painted shadow (its raster's name has "shadow" in it): name_texture
    bool mips_remade = false;           // the stored mip chain did not match level 0 (create_texture)
    bool mips_cutout = false;           // a cut-out's coverage-keeping chain (cutout_mips)
};

struct DamagedEntry {
    remixapi_MeshHandle handle = nullptr;
    std::uint64_t pose = 0;   // the zone matrices it was made with
};

struct MeshEntry {
    remixapi_MeshHandle handle = nullptr;
    bool failed = false;
};

class RemixDevice final : public Device {
public:
    RemixDevice(SDL_Window* window, std::unique_ptr<Device> inner) : window_(window), inner_(std::move(inner)) {}
    ~RemixDevice() override {
        hud_drop_pending();
        if (remix_.Shutdown) {
            release_remix_resources();
            remixapi_lib_shutdownAndUnloadRemixDll(&remix_, dll_);
        }
    }

    bool start(std::string* err) {
        HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (!hwnd) { if (err) *err = "the window has no HWND"; return false; }
        // the runtime: $B3_REMIX_DLL, else d3d9.dll beside this module (b3render.dll), so the system's d3d9.dll is never
        // the one loaded
        std::wstring path;
        if (const char* p = env("B3_REMIX_DLL")) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, p, -1, nullptr, 0);
            path.resize(std::size_t(n > 0 ? n - 1 : 0));
            if (n > 1) MultiByteToWideChar(CP_UTF8, 0, p, -1, path.data(), n);
        } else {
            HMODULE self = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&nonzero), &self);
            wchar_t buf[MAX_PATH] = {};
            GetModuleFileNameW(self, buf, MAX_PATH);
            path = buf;
            const std::size_t slash = path.find_last_of(L"\\/");
            path = (slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1)) + L"d3d9.dll";
        }
        runtime_path_ = path;
        // which track's mod is loaded (b3gfx_remix_tracks.h): put at "no track" before the runtime opens the mods
        {
            std::filesystem::path mod;
            if (const char* p = env("B3_REMIX_TRACK_MOD")) {
                mod = std::filesystem::path(reinterpret_cast<const char8_t*>(p));   // (UTF-8)
            } else {
                wchar_t exe[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exe, MAX_PATH);
                mod = std::filesystem::path(exe).parent_path() / "rtx-remix" / "mods" / "burnout3-rtx-track";
            }
            tracks_.start(mod, env("B3_REMIX_TRACK"), [](const std::string& line) { logf("%s", line.c_str()); });
            std::error_code none;
            // the mod for all tracks lies beside it, under the same name without "-track"
            std::u8string base = mod.filename().u8string();
            if (base.ends_with(u8"-track")) base.resize(base.size() - 6);
            const std::filesystem::path shared = mod.parent_path() / base;
            cloth_on_ = env("B3_REMIX_CLOTH") ? env_f("B3_REMIX_CLOTH", 1.0f) > 0.0f : std::filesystem::exists(shared / "cloth.usda", none);
            load_positions(shared / "positions.bin");
        }
        std::uint64_t version = 0;
        remixapi_ErrorCode e = remixapi_lib_loadRemixDllAndInitializeMinVersion(path.c_str(), REMIXAPI_VERSION_BASELINE, &remix_, &dll_, &version);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (err) *err = "the Remix runtime did not load (error " + std::to_string(int(e)) + "): is the Remix runtime's d3d9.dll next to b3render.dll?";
            return false;
        }
        logf("Remix API %u.%u.%u", unsigned(REMIXAPI_VERSION_GET_MAJOR(version)), unsigned(REMIXAPI_VERSION_GET_MINOR(version)),
             unsigned(REMIXAPI_VERSION_GET_PATCH(version)));
        remixapi_StartupInfo si = {};
        si.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
        si.hwnd = hwnd;
        si.combineGuiInFinalColor = 1;   // the developer menu (Alt+X) drawn into the picture
        e = remix_.Startup(&si);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (err) *err = "Remix Startup failed (error " + std::to_string(int(e)) + ")";
            remixapi_lib_shutdownAndUnloadRemixDll(&remix_, dll_);
            remix_ = {};
            return false;
        }
        // optional named exports
        auto override_version = reinterpret_cast<PFN_remixapi_GetInstanceMaterialOverrideVersion>(
            reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_GetInstanceMaterialOverrideVersion")));
        material_override_ = override_version && override_version() >= 1;
        // how many mods still load (a loading screen waits for them: b3gfx/extra_loading.h)
        loading_mods_ = reinterpret_cast<LoadingModCount>(reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_GetLoadingModCount")));
        tracks_.take_changed();
        logf("loading screens: %s", loading_mods_ ? "wait for the track's new look" : "do not wait for the track's new look (this runtime cannot tell when it is loaded)");
        // draws that do not change, registered once (b3gfx_remix_static.h)
        retained_ = env_on("B3_REMIX_RETAINED", true);
        retained_cycle_s_ = std::max(0.0f, env_f("B3_REMIX_RETAINED_CYCLE", 0.0f));
        if (material_override_) {
            RemixStatic::Api a;
            a.create = reinterpret_cast<PFN_remixapi_CreateRetainedInstances>(reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_CreateRetainedInstances")));
            a.update = reinterpret_cast<PFN_remixapi_UpdateRetainedInstances>(reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_UpdateRetainedInstances")));
            a.destroy = reinterpret_cast<PFN_remixapi_DestroyRetainedInstances>(reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_DestroyRetainedInstances")));
            a.draw = reinterpret_cast<PFN_remixapi_DrawRetainedInstances>(reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_DrawRetainedInstances")));
            static_.start(a);
        }
        logf("standing draws: %s", !static_.able() ? "sent every frame (the runtime cannot keep them)" : !retained_ ? "sent every frame (B3_REMIX_RETAINED=0)" : "registered once");
        hud_ = env_on("B3_REMIX_HUD", false);
        if (const char* hp = env("B3_REMIX_HUD_PATH")) hud_path_ = std::strcmp(hp, "old") == 0 ? kHudOld : kHudNew;
        hud_cycle_s_ = std::max(0.0f, env_f("B3_REMIX_HUD_CYCLE", 0.0f));
        if (const char* hd = env("B3_REMIX_HUD_DUMP")) hud_dump_dir_ = hd;
        hud_dump_at_s_ = std::max(0.0f, env_f("B3_REMIX_HUD_DUMP_AT", 20.0f));
        if (hud_) logf("HUD: %s path%s", hud_path_ == kHudOld ? "old (two waited read-backs a frame)" : "new (delayed read-backs, no wait)",
                       hud_cycle_s_ > 0 ? " (B3_REMIX_HUD_CYCLE: off / old / new in turn)" : "");
        sky_ = env_on("B3_REMIX_SKY", false);
        sun_ = env_on("B3_REMIX_SUN", true);
        fx_.enabled = env_on("B3_REMIX_FX", true);   // the game's post effects' values for the RemixFX effects
        if (fx_.enabled) {   // the sun glare's corona sheets (beside its effect: B3_REMIX_SUN_ATLAS, or the game folder's)
            std::wstring atlas;
            if (const char* p = env("B3_REMIX_SUN_ATLAS")) {
                const int n = MultiByteToWideChar(CP_UTF8, 0, p, -1, nullptr, 0);
                atlas.resize(std::size_t(n > 0 ? n - 1 : 0));
                if (n > 1) MultiByteToWideChar(CP_UTF8, 0, p, -1, atlas.data(), n);
            } else {
                wchar_t buf[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, buf, MAX_PATH);
                atlas = buf;
                const std::size_t slash = atlas.find_last_of(L"\\/");
                atlas = (slash == std::wstring::npos ? std::wstring() : atlas.substr(0, slash + 1)) + L"remix-shaders\\burnout3-rtx\\sun_corona_atlas.tsv";
            }
            FILE* f = _wfopen(atlas.c_str(), L"rb");
            const std::size_t n = fx_.load_sun_sheets(f);
            if (f) std::fclose(f);
            logf("post effects: %zu sun corona sheets%s", n, n ? "" : " (no sun_corona_atlas.tsv beside the sun glare effect: no sun glare)");
        }
        decals_ = env_on("B3_REMIX_DECALS", true);
        damage_ = env_on("B3_REMIX_DAMAGE", true);
        one_sided_ = !env_on("B3_REMIX_TWO_SIDED", false);
        tint_ = env_on("B3_REMIX_TINT", true);
        cutout_ = env_on("B3_REMIX_CUTOUT", true);
        baked_shadows_ = env_on("B3_REMIX_BAKED_SHADOWS", false);
        decal_lift_ = env_f("B3_REMIX_DECAL_LIFT", 0.01f);
        smooth_ = env_on("B3_REMIX_SMOOTH_NORMALS", true);
        cutout_mips_ = env_on("B3_REMIX_CUTOUT_MIPS", true);
        route_light_ = env_on("B3_REMIX_ROUTE_LIGHT", true);
        tint_strength_ = env_f("B3_REMIX_TINT_STRENGTH", 0.3f);
        lamp_names_ = "Chgo_RdWorkLight";
        sign_names_ = "Barrier,Arrows";   // the red X markers and the lamp arrows at closed roads
        if (const char* v = env("B3_REMIX_SIGNS")) sign_names_ = v;
        sign_glow_ = std::max(0.0f, env_f("B3_REMIX_SIGN_GLOW", 2.0f));
        sign_glow_rain_ = std::max(0.0f, env_f("B3_REMIX_SIGN_GLOW_RAIN", 0.1f));
        sign_glow_night_ = std::max(0.0f, env_f("B3_REMIX_SIGN_GLOW_NIGHT", 0.4f));
        window_glow_ = std::max(0.0f, env_f("B3_REMIX_WINDOW_GLOW", 0.002f));
        shop_glow_ = std::max(0.0f, env_f("B3_REMIX_SHOP_GLOW", 0.0025f));
        street_drop_ = std::max(0.0f, env_f("B3_REMIX_STREET_DROP", 0.35f));
        if (const char* v = env("B3_REMIX_SEA")) sea_names_ = v;
        sea_albedo_ = std::clamp(env_f("B3_REMIX_SEA_ALBEDO", 0.35f), 0.0f, 1.0f);
        sea_roughness_ = std::clamp(env_f("B3_REMIX_SEA_ROUGHNESS", 0.06f), 0.0f, 1.0f);
        sea_scroll_ = env_f("B3_REMIX_SEA_SCROLL", 0.03f);
        sea_scale_ = std::max(0.01f, env_f("B3_REMIX_SEA_SCALE", 1.0f));
        chassis_ = env_on("B3_REMIX_CHASSIS", true);
        chassis_albedo_ = std::clamp(env_f("B3_REMIX_CHASSIS_ALBEDO", 0.15f), 0.0f, 1.0f);
        if (const char* v = env("B3_REMIX_LAMPS")) lamp_names_ = v;
        if (const char* v = env("B3_REMIX_NIGHT_UNLIT")) night_unlit_ = v;
        for (char& c : night_unlit_) c = char(std::tolower(static_cast<unsigned char>(c)));   // (contains_ci: lower case parts)
        glass_tint_ = std::clamp(env_f("B3_REMIX_GLASS_TINT", 0.3f), 0.01f, 1.0f);
        glow_ = std::max(0.0f, env_f("B3_REMIX_GLOW", 0.6f));
        glow_night_ = std::max(0.0f, env_f("B3_REMIX_GLOW_NIGHT", 0.6f));
        cutout_levels_ = std::clamp(int(env_f("B3_REMIX_CUTOUT_LEVELS", 3.0f)), 1, 16);
        leaf_normals_ = env_on("B3_REMIX_LEAF_NORMALS", true);
        if (const char* v = env("B3_REMIX_SKIP")) skip_tex_ = v;
        dump_ = env_on("B3_REMIX_DUMP", false);
        if (const char* f = env("B3_REMIX_MOVING")) moving_log_ = std::fopen(f, "wb");
        paint_ = env_on("B3_REMIX_PAINT", true);
        lights_on_ = env_on("B3_REMIX_LIGHTS", true);
        wet_roughness_ = std::max(0.0f, env_f("B3_REMIX_WET", 0.12f));
        wet_albedo_ = std::clamp(env_f("B3_REMIX_WET_ALBEDO", 0.5f), 0.05f, 1.0f);
        water_ = std::max(0.0f, env_f("B3_REMIX_WATER", 0.45f));
        rain_fx_ = std::max(0.0f, env_f("B3_REMIX_RAIN", 2.0f));   // (2 since round 20: remix-82)
        beads_ = env_on("B3_REMIX_BEADS", true);
        beads_far_ = std::max(0.0f, env_f("B3_REMIX_BEADS_FAR", 25.0f));
        night_on_ = env_on("B3_REMIX_NIGHT", true);
        night_gain_[1] = env_f("B3_REMIX_NIGHT_MOONLIGHT", 9.0f);
        night_gain_[2] = env_f("B3_REMIX_NIGHT_MOON_DISC", 1.0f);
        game_stars_ = env_on("B3_REMIX_GAME_STARS", true);
        car_lamp_[0] = std::max(0.0f, env_f("B3_REMIX_CAR_LAMP", 9.0f));
        car_lamp_[1] = std::max(0.0f, env_f("B3_REMIX_CAR_LAMP_RAIN", 2.0f));
        car_lamp_[2] = std::max(0.0f, env_f("B3_REMIX_CAR_LAMP_NIGHT", 25.0f));
        lamp_bulb_ = env_on("B3_REMIX_LAMP_BULB", true);
        lamp_bulb_radius_ = std::clamp(env_f("B3_REMIX_LAMP_BULB_RADIUS", 0.03f), 0.005f, 0.03f);
        fixture_glow_night_ = std::max(0.0f, env_f("B3_REMIX_FIXTURE_GLOW_NIGHT", 10.0f));
        night_car_ambient_cap_ = std::clamp(env_f("B3_REMIX_NIGHT_CAR_AMBIENT_CAP", 0.25f), 0.0f, 1.0f);
        night_tint_ = std::clamp(env_f("B3_REMIX_NIGHT_TINT", 0.15f), 0.0f, 1.0f);
        if (const char* v = env("B3_REMIX_NIGHT_MOON_COLOUR")) {
            float r = 0, g = 0, b = 0;
            if (std::sscanf(v, "%f %f %f", &r, &g, &b) == 3) { moon_colour_[0] = std::max(r, 0.0f); moon_colour_[1] = std::max(g, 0.0f); moon_colour_[2] = std::max(b, 0.0f); }
        }
        street_bounce_ = std::max(0.0f, env_f("B3_REMIX_NIGHT_STREET_BOUNCE", 0.15f));
        night_car_ambient_ = std::max(0.0f, env_f("B3_REMIX_NIGHT_CAR_AMBIENT", 0.15f));
        night_brightness_ = std::clamp(env_f("B3_REMIX_NIGHT_BRIGHTNESS", 0.2f), 0.0f, 4.0f);
        street_fog_ = std::max(0.0f, env_f("B3_REMIX_STREET_FOG", 0.25f));
        street_warm_ = std::clamp(env_f("B3_REMIX_STREET_WARM", 2.2f), 1.0f, 8.0f);
        street_clear_ = env_on("B3_REMIX_STREET_CLEAR", true);
        night_draws_ = env_on("B3_REMIX_NIGHT_DRAWS", false);
        night_car_lamp_ = std::max(0.0f, env_f("B3_REMIX_NIGHT_CAR_LAMP", 0.25f));
        night_tail_ = std::max(0.0f, env_f("B3_REMIX_NIGHT_TAIL", 0.05f));
        night_signal_lamp_ = std::max(0.0f, env_f("B3_REMIX_NIGHT_SIGNAL_LAMP", 0.005f));
        street_scale_ = std::max(0.0f, env_f("B3_REMIX_STREET", 150.0f));
        street_radius_ = std::max(0.01f, env_f("B3_REMIX_STREET_RADIUS", 0.25f));
        street_max_ = unsigned(std::max(0.0f, env_f("B3_REMIX_STREET_MAX", 160.0f)));
        headbeam_scale_ = std::max(0.0f, env_f("B3_REMIX_HEADBEAM", 200.0f));
        f0_scale_ = std::max(0.0f, env_f("B3_REMIX_F0_SCALE", 1.0f));
        spec_occ_ = env_on("B3_REMIX_SPEC_OCC", true);
        // B3_REMIX_DAY_MAX_EV=<day stops>[,<other stops>]: the meter's ceiling (rtx.autoExposure.halo.maxEv) in a dry day
        // race (2: the forest stays darker than the town, as in the game), and what it goes back to in rain and at night
        // (16, docs/remix-backend.rtx.conf)
        if (const char* v = env("B3_REMIX_DAY_MAX_EV"); v && *v) {
            float d = 0, o = 16.0f;
            const int n = std::sscanf(v, "%f,%f", &d, &o);
            if (n >= 1) { day_max_ev_ = d; other_max_ev_ = o; }
        }
        weather_ = env_on("B3_REMIX_WEATHER", true);
        if (const char* v = env("B3_REMIX_SET")) config_set_ = v;
        if (const char* v = env("B3_REMIX_LIVE")) live_path_ = v;
        if (const char* v = env("B3_REMIX_SHOWROOM")) {
            showroom_on_ = std::string(v) != "0";
            if (showroom_on_ && std::string(v) != "1") showroom_path_ = v;
        }
        showroom_floor_ = std::clamp(env_f("B3_REMIX_SHOWROOM_FLOOR", showroom_floor_), 0.02f, 1.0f);
        showroom_rig_ = showroom::parse(showroom::kRig);
        light_scale_ = env_f("B3_REMIX_LIGHT_SCALE", 40.0f);
        light_radius_ = env_f("B3_REMIX_LIGHT_RADIUS", 0.08f);
        auto coat_version = reinterpret_cast<PFN_remixapi_GetClearCoatMaterialVersion>(
            reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_GetClearCoatMaterialVersion")));
        clear_coat_ = coat_version && coat_version() >= 1;
        // (car paint, 2026-12-23) B3_REMIX_PAINT_METAL=<share>: how much of a car's paint is metal flakes under the
        // lacquer, the rest colour pigment (0: the plain lacquered paint of before); B3_REMIX_PAINT_COAT=<roughness>,<ior>
        paint_metal_ = std::clamp(env_f("B3_REMIX_PAINT_METAL", 1.0f), 0.0f, 1.0f);
        if (const char* v = env("B3_REMIX_PAINT_COAT"); v && *v) {
            float r = 0, n = 0;
            const int got = std::sscanf(v, "%f,%f", &r, &n);
            if (got >= 1) paint_coat_rough_ = std::clamp(r, 0.0f, 1.0f);
            if (got >= 2) paint_coat_ior_ = std::clamp(n, 1.0f, 3.0f);
        }
        {   // (round 23) the per-light bounce factor: a runtime that reads remixapi_LightInfoIndirectEXT on CreateLight
            auto query = reinterpret_cast<PFN_remixapi_QueryStructSupport>(reinterpret_cast<void*>(GetProcAddress(dll_, "remixapi_QueryStructSupport")));
            std::uint32_t rev = 0;
            light_indirect_ = query && query(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT, &rev) == REMIXAPI_ERROR_CODE_SUCCESS && rev >= 1;
            rev = 0;
            open_pbr_ = clear_coat_ && query && query(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT, &rev) == REMIXAPI_ERROR_CODE_SUCCESS && rev >= 1;
            logf("light bounce factor: %s (revision %u), street lamps at night x %.2f", light_indirect_ ? "read by the runtime" : "not read by this runtime",
                 unsigned(rev), double(street_bounce_));
        }
        sun_rot_offset_ = env_f("B3_REMIX_SUN_ROT_OFFSET", 0.0f);
        sun_rot_sign_ = env_f("B3_REMIX_SUN_ROT_SIGN", 1.0f) < 0 ? -1.0f : 1.0f;
        names_ = env_on("B3_REMIX_NAMES", true);
        // the remodelled cars (b3gfx_remix_cars.h); their parts take their materials by instance
        if (material_override_ && env_on("B3_REMIX_NEW_CARS", true)) cars_.start(env("B3_REMIX_CARS"), [](const std::string& line) { logf("%s", line.c_str()); });
        logf("started: material override %s, HUD %s, game sky %s, sun from the game %s, track tint %s, faces %s, blended track draws off the ground %s, car paint %s", material_override_ ? "on" : "off",
             hud_ ? "on" : "off", sky_ ? "on" : "off", sun_ ? "on" : "off", tint_ ? "on" : "off", one_sided_ ? "single-sided where the game culls" : "two-sided", cutout_ ? "cut out" : "blended",
             !paint_ ? "off" : open_pbr_ && paint_metal_ > 0.0f ? "metallic under a clear coat" : clear_coat_ ? "clear coat" : "base only (the runtime has no clear coat)");
        log_versions();
        // (tests) B3_REMIX_FIXED_EXPOSURE=<stops>: auto exposure off and the exposure 2^stops (rtx.tonemap.exposureBias),
        // for comparison runs whose shots must share one exposure. Off by default.
        if (const char* fx = env("B3_REMIX_FIXED_EXPOSURE"); fx && *fx && remix_.SetConfigVariable) {
            char b[32];
            std::snprintf(b, sizeof b, "%.3f", std::atof(fx));
            remix_.SetConfigVariable("rtx.autoExposure.enabled", "False");
            remix_.SetConfigVariable("rtx.tonemap.exposureBias", b);
            logf("exposure: fixed at %s stops (B3_REMIX_FIXED_EXPOSURE; auto exposure off)", b);
        }
        fx_.probe = env_on("B3_REMIX_PROBE", false);
        if (fx_.probe) logf("probe: b3_bloom stamps the exposure and the share over the bloom threshold into the picture (tests)");
        return true;
    }

    // --- the inner device's part: everything but the window frame -------------------------------------------------
    const char* driver_name() const override { return "remix"; }
    void* sdl_gpu_device() const override { return inner_->sdl_gpu_device(); }
    int msaa() const override { return 1; }
    const char* present_mode_name() const override { return "remix"; }
    bool set_present(PresentMode) override { return false; }
    int frames_in_flight() const override { return 0; }
    void wait_swapchain() override {}

    BufferId create_vertex_buffer(const Vertex* v, std::size_t count) override {
        const BufferId id = inner_->create_vertex_buffer(v, count);
        if (id != kNone) { auto& b = vbs_[id]; b.assign(v, v + count); dynamic_.erase(id); drop_ranges(id); }
        return id;
    }
    BufferId create_index_buffer(const std::uint32_t* idx, std::size_t count) override {
        const BufferId id = inner_->create_index_buffer(idx, count);
        if (id != kNone) { auto& b = ibs_[id]; b.assign(idx, idx + count); dynamic_.erase(id | kIndexBit); drop_ranges(id); }
        return id;
    }
    TextureId create_texture(const std::vector<TextureLevel>& levels) override {
        const TextureId id = inner_->create_texture(levels);
        if (id == kNone) return id;
        TexEntry t;
        bool ok = !levels.empty();
        for (const TextureLevel& l : levels) ok = ok && !l.bc && l.rgba && l.w > 0 && l.h > 0;
        if (ok) {
            t.w = levels[0].w;
            t.h = levels[0].h;
            // the stored chain as given while each level halves; else level 0 alone and a box-filtered chain
            int n = 1;
            for (std::size_t k = 1; k < levels.size(); ++k) {
                if (levels[k].w != std::max(1, levels[k - 1].w / 2) || levels[k].h != std::max(1, levels[k - 1].h / 2)) break;
                n = int(k) + 1;
            }
            for (int k = 0; k < n; ++k) {
                const auto* p = levels[std::size_t(k)].rgba;
                t.pixels.insert(t.pixels.end(), p, p + std::size_t(levels[std::size_t(k)].w) * std::size_t(levels[std::size_t(k)].h) * 4);
            }
            t.levels = n;
            // a stored level 1 that is not level 0 filtered down (mean difference over 16 of 255 per channel): the
            // chain is made from level 0 instead (B3_REMIX_DUMP logs which)
            if (n > 1 && stored_mips_differ(t)) {
                t.pixels.resize(std::size_t(t.w) * std::size_t(t.h) * 4);
                t.levels = n = 1;
                t.mips_remade = true;
            }
            if (cutout_mips_ && cutout_texture(t)) {
                // a cut-out (binary alpha, a share of it cut away): its own coverage-keeping chain (cutout_mips)
                t.pixels.resize(std::size_t(t.w) * std::size_t(t.h) * 4);
                t.levels = n = 1;
                cutout_mips(t, cutout_levels_);
                t.mips_cutout = true;
            } else if (n == 1) {
                generate_mips(t);
            }
            std::uint64_t h = fnv(&t.w, sizeof t.w);
            h = fnv(&t.h, sizeof t.h, h);
            t.hash = nonzero(fnv(t.pixels.data(), std::size_t(t.w) * std::size_t(t.h) * 4, h));
            tracks_.picture(t.hash);
            if (tracks_.take_changed() && loading_mods_) {
                extra_.begin(SDL_GetTicks());
                extra_loading().store(true, std::memory_order_release);
            }
            const std::size_t n0 = std::size_t(t.w) * std::size_t(t.h);
            std::uint64_t sa = 0, cut = 0, sc[3] = {};
            for (std::size_t i = 0; i < n0; ++i) {
                const std::uint8_t a = t.pixels[i * 4 + 3];
                sa += a;
                cut += a < 128;
                if (a >= 128) for (int c = 0; c < 3; ++c) sc[c] += t.pixels[i * 4 + std::size_t(c)];
            }
            t.mean_a = std::uint8_t(sa / n0);
            t.cut_share = std::uint8_t(cut * 255 / n0);
            if (n0 > cut) for (int c = 0; c < 3; ++c) t.mean_rgb[c] = std::uint8_t(sc[c] / (n0 - cut));
        } else {
            t.failed = true;   // BC (an HD pack kept compressed: supports_bc is false here, so it should not happen)
        }
        texs_[id] = std::move(t);
        ++tex_updates_[id];
        return id;
    }
    bool traces_reflections() const override { return showroom_on_; }
    bool supports_bc() const override { return false; }
    double device_local_mb() const override { return inner_->device_local_mb(); }
    int gpu_kind() const override { return inner_->gpu_kind(); }
    void update_texture(TextureId& id, int w, int h, const std::uint8_t* rgba) override {
        inner_->update_texture(id, w, h, rgba);
        if (id != kNone) { TexEntry& t = texs_[id]; t.dynamic = true; t.w = w; t.h = h; ++tex_updates_[id]; }
    }
    void clear_resources() override {
        hud_drop_pending();
        inner_->clear_resources();
        release_remix_resources();
        tracks_.cleared();
        vbs_.clear();
        ibs_.clear();
        texs_.clear();
        dynamic_.clear();
    }
    unsigned resource_epoch() const override { return inner_->resource_epoch(); }
    void update_vertex_buffer(BufferId& id, const Vertex* v, std::size_t count) override {
        inner_->update_vertex_buffer(id, v, count);
        if (id != kNone) {
            dynamic_[id] = true; vbs_.erase(id); drop_ranges(id);
            dyn_vbs_[id].assign(v, v + count);   // (the rain: glow_fx_draw)
        }
    }
    void update_index_buffer(BufferId& id, const std::uint32_t* idx, std::size_t count) override {
        inner_->update_index_buffer(id, idx, count);
        if (id != kNone) {
            dynamic_[id | kIndexBit] = true; ibs_.erase(id); drop_ranges(id);
            dyn_ibs_[id].assign(idx, idx + count);
        }
    }
    bool draw_offscreen(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items, std::vector<std::uint8_t>& rgba) override {
        return inner_->draw_offscreen(w, h, fp, items, rgba);
    }
    bool draw_picture(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items, std::vector<std::uint8_t>& rgba) override {
        return inner_->draw_picture(w, h, fp, items, rgba);
    }
    int picture_begin(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items) override { return inner_->picture_begin(w, h, fp, items); }
    int picture_take(int id, std::vector<std::uint8_t>& rgba, bool wait) override { return inner_->picture_take(id, rgba, wait); }
    void picture_drop(int id) override { inner_->picture_drop(id); }
    void release_buffer(BufferId id) override {
        inner_->release_buffer(id);
        vbs_.erase(id);
        ibs_.erase(id);
        drop_ranges(id);
    }
    void release_texture(TextureId id) override { inner_->release_texture(id); texs_.erase(id); }
    bool draw_views_offscreen(int w, int h, const std::vector<ViewPass>& views, const FrameParams& ofp, const std::vector<DrawItem>& overlay,
                              std::vector<std::uint8_t>& rgba) override {
        return inner_->draw_views_offscreen(w, h, views, ofp, overlay, rgba);
    }
    void screenshot_begin() override { inner_->screenshot_begin(); }
    void screenshot_end() override { inner_->screenshot_end(); }
    bool draw_offscreen_wait(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items) override {
        return inner_->draw_offscreen_wait(w, h, fp, items);
    }
    Stats take_stats() override { return inner_->take_stats(); }
    // reflect-tunnel: no car environment maps (Remix traces the reflections): kNone, the car's own sky
    std::uint32_t render_env(int, const EnvPass&) override { return kNone; }
    void set_dither(float s) override { inner_->set_dither(s); }
    void set_ps2_output(bool on) override { inner_->set_ps2_output(on); }
    void set_ps2_texture_lod(bool on) override { inner_->set_ps2_texture_lod(on); }
    void set_ps2_reflection_map(bool on) override { inner_->set_ps2_reflection_map(on); }
    void set_render_scale(float s) override { inner_->set_render_scale(s); }
    void set_sharp_upscale(bool on) override { inner_->set_sharp_upscale(on); }
    bool set_frames_in_flight(int) override { return false; }
    std::uint64_t take_wait_ns() override { return 0; }
    std::uint64_t take_acquire_ns() override { return 0; }
    void set_gpu_timing(int) override {}
    void set_bloom_lean(int on) override { inner_->set_bloom_lean(on); }
    double take_gpu_ms() override { return -1.0; }
    std::vector<int> overlay_keys() const override { return inner_->overlay_keys(); }
    void warm_overlay_keys(const std::vector<int>& keys) override { inner_->warm_overlay_keys(keys); }
    void prepare_scene_depth() override { inner_->prepare_scene_depth(); }
    void upload_batch(bool on) override { inner_->upload_batch(on); }
    void set_texture_original(TextureId hd, TextureId original, std::size_t bytes, std::size_t hd_bytes) override {
        inner_->set_texture_original(hd, original, bytes, hd_bytes);
    }
    void set_hd_shown(bool on) override { inner_->set_hd_shown(on); }
    bool hd_shown() const override { return inner_->hd_shown(); }
    int switch_look() override {
        if (!remix_.SetConfigVariable) return -1;
        new_look_ = !new_look_;
        look_changed_ = true;
        remix_.SetConfigVariable("rtx.enableReplacementAssets", new_look_ ? "True" : "False");   // the mod: track, trees, rooms, textures
        logf("look: %s", new_look_ ? "new" : "original");
        return new_look_ ? 1 : 0;
    }
    HdOriginals hd_originals() const override { return inner_->hd_originals(); }
    void name_texture(TextureId id, const std::string& name) override {
        inner_->name_texture(id, name);
        const auto it = texs_.find(id);
        if (it != texs_.end()) {
            it->second.name = name;
            std::string low = name;
            for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
            it->second.baked_shadow = low.find("shadow") != std::string::npos;
        }
    }

    // --- the window frame: Remix ------------------------------------------------------------------------------------
    bool draw_frame(const FrameParams& fp, const std::vector<DrawItem>& items, int* w, int* h) override {
        return frame(fp, items, nullptr, w, h);
    }
    // gsoff1: split screen shows the first view only (Remix has one camera) with the 2D stage over it
    bool draw_views(const std::vector<ViewPass>& views, const FrameParams& ofp, const std::vector<DrawItem>& overlay, int* w, int* h) override {
        if (views.empty()) return frame(ofp, overlay, nullptr, w, h);
        if (!split_logged_) { split_logged_ = true; logf("split screen: only the first player's view is path traced"); }
        return frame(views[0].fp, views[0].items, &overlay, w, h);
    }

private:
    static constexpr std::uint32_t kIndexBit = 0x80000000u;   // dynamic_'s key for an index buffer id

    // a draw range of `id` (either buffer) is known no longer: its mesh is left to Remix (same content, same key) but
    // the range's lookup goes, so a rewritten buffer is read again
    void drop_ranges(BufferId id) {
        for (auto it = ranges_.begin(); it != ranges_.end();) {
            if (it->first.vb == id || it->first.ib == id) it = ranges_.erase(it);
            else ++it;
        }
        for (auto it = valpha_.begin(); it != valpha_.end();) {
            if (it->first.vb == id || it->first.ib == id) it = valpha_.erase(it);
            else ++it;
        }
        for (auto it = up_.begin(); it != up_.end();) {
            if (it->first.vb == id || it->first.ib == id) it = up_.erase(it);
            else ++it;
        }
    }

    static bool stored_mips_differ(const TexEntry& t) {
        const int w = t.w, h = t.h, nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        const std::size_t base = std::size_t(w) * std::size_t(h) * 4;
        if (t.pixels.size() < base + std::size_t(nw) * std::size_t(nh) * 4) return false;
        std::uint64_t diff = 0;
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
                for (int c = 0; c < 4; ++c) {
                    int sum = 0;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) {
                            const int sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
                            sum += t.pixels[(std::size_t(sy) * std::size_t(w) + std::size_t(sx)) * 4 + std::size_t(c)];
                        }
                    diff += std::uint64_t(std::abs((sum + 2) / 4 - int(t.pixels[base + (std::size_t(y) * std::size_t(nw) + std::size_t(x)) * 4 + std::size_t(c)])));
                }
        return diff > 16ull * std::uint64_t(nw) * std::uint64_t(nh) * 4;
    }

    // Level 0's alpha is binary (all but 1 % of its texels under 16 or over 224) and at least 5 % of it is cut away:
    // the tree cards, bushes, fences.
    static bool cutout_texture(const TexEntry& t) {
        const std::size_t n0 = std::size_t(t.w) * std::size_t(t.h);
        std::size_t mid = 0, cut = 0;
        for (std::size_t i = 0; i < n0; ++i) {
            const std::uint8_t a = t.pixels[i * 4 + 3];
            mid += a >= 16 && a <= 224;
            cut += a < 16;
        }
        return mid * 100 <= n0 && cut * 20 >= n0;
    }

    // A cut-out's mip chain, each level from level 0 directly. The alpha stays binary and keeps level 0's coverage: the
    // blocks with the most alpha are kept, as many as level 0 keeps of its texels. The colour is the kept texels' mean.
    // A box-filtered chain averages the alpha towards one half: past a level or two the whole card passes the alpha test
    // and shows as a flat plane in the averaged, washed-out colour. The chain stops after max_levels: Remix picks coarse
    // levels for cards seen edge-on even close to the camera (a tree's cards round its trunk), and past level 2 or 3 a
    // card's leaves are a few blocks.
    static void cutout_mips(TexEntry& t, int max_levels) {
        const int w0 = t.w, h0 = t.h;
        const std::size_t n0 = std::size_t(w0) * std::size_t(h0);
        std::size_t kept0 = 0;
        for (std::size_t i = 0; i < n0; ++i) kept0 += t.pixels[i * 4 + 3] >= 128;
        const double coverage = double(kept0) / double(n0);
        int w = w0, h = h0, step = 1;
        std::vector<std::pair<int, std::size_t>> order;
        while ((w > 1 || h > 1) && t.levels < max_levels) {
            const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
            step *= 2;
            const std::size_t base = t.pixels.size();
            t.pixels.resize(base + std::size_t(nw) * std::size_t(nh) * 4);
            order.clear();
            for (int y = 0; y < nh; ++y)
                for (int x = 0; x < nw; ++x) {
                    std::uint64_t sa = 0, sc[3] = {}, kept = 0, all[3] = {}, cnt = 0;
                    for (int sy = y * step; sy < std::min(h0, (y + 1) * step); ++sy)
                        for (int sx = x * step; sx < std::min(w0, (x + 1) * step); ++sx) {
                            const std::uint8_t* p = &t.pixels[(std::size_t(sy) * std::size_t(w0) + std::size_t(sx)) * 4];
                            sa += p[3];
                            ++cnt;
                            for (int c = 0; c < 3; ++c) all[c] += p[c];
                            if (p[3] >= 128) { ++kept; for (int c = 0; c < 3; ++c) sc[c] += p[c]; }
                        }
                    std::uint8_t* d = &t.pixels[base + (std::size_t(y) * std::size_t(nw) + std::size_t(x)) * 4];
                    for (int c = 0; c < 3; ++c) d[c] = std::uint8_t(kept ? sc[c] / kept : all[c] / std::max<std::uint64_t>(cnt, 1));
                    d[3] = 0;
                    order.emplace_back(int(sa / std::max<std::uint64_t>(cnt, 1)), std::size_t(y) * std::size_t(nw) + std::size_t(x));
                }
            const std::size_t keep = std::size_t(coverage * double(order.size()) + 0.5);
            std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (std::size_t k = 0; k < keep && k < order.size(); ++k)
                if (order[k].first > 0) t.pixels[base + order[k].second * 4 + 3] = 255;
            w = nw;
            h = nh;
            ++t.levels;
        }
    }

    static void generate_mips(TexEntry& t) {
        int w = t.w, h = t.h;
        std::size_t at = 0;
        while (w > 1 || h > 1) {
            const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
            const std::size_t base = t.pixels.size();
            t.pixels.resize(base + std::size_t(nw) * std::size_t(nh) * 4);
            for (int y = 0; y < nh; ++y)
                for (int x = 0; x < nw; ++x)
                    for (int c = 0; c < 4; ++c) {
                        int sum = 0;
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx) {
                                const int sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
                                sum += t.pixels[at + (std::size_t(sy) * std::size_t(w) + std::size_t(sx)) * 4 + std::size_t(c)];
                            }
                        t.pixels[base + (std::size_t(y) * std::size_t(nw) + std::size_t(x)) * 4 + std::size_t(c)] = std::uint8_t((sum + 2) / 4);
                    }
            at = base;
            w = nw;
            h = nh;
            ++t.levels;
        }
    }

    // Once at the start: what this run is made of. The runtime (d3d9.dll beside b3render.dll), this build of b3render.dll
    // and the mod folder (rtx-remix\mods: every .usda hashed into one total, the mods' top-level layers listed, the other files counted), so a run's log says which
    // runtime and mod it saw (round 23 changed both at once).
    void log_versions() {
        std::uint64_t n = 0;
        const std::uint64_t rh = file_hash(runtime_path_, &n);
        logf("versions: runtime %ls %016llx (%llu bytes)", runtime_path_.c_str(), static_cast<unsigned long long>(rh), static_cast<unsigned long long>(n));
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&nonzero), &self);
        wchar_t buf[MAX_PATH] = {};
        GetModuleFileNameW(self, buf, MAX_PATH);
        const std::uint64_t bh = file_hash(buf, &n);
        logf("versions: b3render.dll %016llx (%llu bytes, built %s %s)", static_cast<unsigned long long>(bh), static_cast<unsigned long long>(n), __DATE__, __TIME__);
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        std::wstring dir = buf;
        const std::size_t slash = dir.find_last_of(L"\\/");
        dir = (slash == std::wstring::npos ? std::wstring() : dir.substr(0, slash)) + L"\\rtx-remix\\mods";
        std::vector<std::pair<std::wstring, std::uint64_t>> usda;
        std::uint64_t files = 0, bytes = 0;
        mod_hash(dir, usda, files, bytes);
        std::sort(usda.begin(), usda.end());
        std::uint64_t all = 0xcbf29ce484222325ull;
        for (const auto& u : usda) all = fnv(&u.second, sizeof u.second, all);
        logf("versions: mods %ls: %llu files, %llu bytes, .usda %016llx", dir.c_str(), static_cast<unsigned long long>(files),
             static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(all));
        // each mod's own layers (a mod folder's top level: mod.usda, geometry.usda, ...); the meshes under them only in
        // the total above (one line each was 147 lines on its own: remix-94-short)
        for (const auto& u : usda) {
            const wchar_t* rel = u.first.c_str() + std::min(u.first.size(), dir.size() + 1);
            if (std::count(rel, rel + std::wcslen(rel), L'\\') + std::count(rel, rel + std::wcslen(rel), L'/') <= 1)
                logf("versions:   %ls %016llx", rel, static_cast<unsigned long long>(u.second));
        }
    }

    void release_remix_resources() {
        if (!remix_.Shutdown) return;
        // (round 30) a line to place the runtime's "releaseTexture: ref count underflow" against (remix-94-short: one at
        // the car select -> race change, cause not found)
        logf("release: frame %llu at %s: %zu meshes, %zu damaged, %zu bead meshes, %zu lights, %zu materials, %zu textures",
             static_cast<unsigned long long>(frames_), local_time().c_str(), meshes_.size(), damaged_.size(), bead_meshes_.size(),
             lights_.size(), materials_.size(), remix_textures_.size());
        static_.release();   // (before the meshes it shows)
        for (auto& kv : meshes_) if (kv.second.handle) remix_.DestroyMesh(kv.second.handle);
        for (auto& kv : damaged_) if (kv.second.handle) remix_.DestroyMesh(kv.second.handle);
        damaged_.clear();
        cars_.release(remix_);
        for (auto& kv : cloth_flags_) for (ClothFlag& f : kv.second) if (f.mesh) remix_.DestroyMesh(f.mesh);
        cloth_flags_.clear();
        // the effect meshes (keyed by buffer ids, which the next track reuses) and the water beads' meshes; the signal
        // sphere and its colour materials depend on no track and stay
        for (auto& kv : bead_meshes_) if (kv.second) remix_.DestroyMesh(kv.second);
        bead_meshes_.clear();
        dyn_vbs_.clear();
        dyn_ibs_.clear();
        for (remixapi_LightHandle h : lights_) remix_.DestroyLight(h);
        lights_.clear();
        for (auto& kv : materials_) if (kv.second) remix_.DestroyMaterial(kv.second);
        for (auto& kv : remix_textures_) if (kv.second) remix_.DestroyTexture(kv.second);
        meshes_.clear();
        materials_.clear();
        remix_textures_.clear();
        paint_maps_.clear();
        no_windows_.clear();
        chassis_parts_.clear();
        sea_normal_ = 0;
        ranges_.clear();
        occluder_boxes_.clear();   // (the boxes are keyed by buffer ids, which the next track reuses)
        street_clear_cache_.clear();   // (keyed by place: the next track's lamps are others)
        up_.clear();
        valpha_.clear();
    }

    // After the upload only level 0 stays (glow_texture makes the lamps' emissive textures from it).
    static void keep_level0(TexEntry& t) {
        t.pixels.resize(std::size_t(t.w) * std::size_t(t.h) * 4);
        t.pixels.shrink_to_fit();
    }

    // (round 25) The night's car glow (kNightCar): the texture's colour with its linear luminance capped at `cap`, hue kept,
    // so a white decal or number plate glows no brighter than the paint around it. Keyed by the texture's hash, "amb"
    // and the cap; 0 when it cannot be made.
    std::uint64_t ambient_texture(TextureId id, float cap) {
        const auto it = texs_.find(id);
        if (it == texs_.end() || it->second.failed || it->second.dynamic || it->second.pixels.empty()) return 0;
        const TexEntry& src = it->second;
        const std::uint64_t h = nonzero(fnv(&cap, sizeof cap, fnv("amb", 3, src.hash)));
        if (remix_textures_.count(h)) return h;
        auto lin = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
        auto srgb = [](float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; };
        TexEntry g;
        g.w = src.w;
        g.h = src.h;
        g.levels = 1;
        const std::size_t n0 = std::size_t(src.w) * std::size_t(src.h);
        g.pixels.resize(n0 * 4);
        for (std::size_t i = 0; i < n0; ++i) {
            const std::uint8_t* p = &src.pixels[i * 4];
            float c[3];
            for (int k = 0; k < 3; ++k) c[k] = lin(p[k] / 255.0f);
            const float y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            const float s = y > cap ? cap / y : 1.0f;
            for (int k = 0; k < 3; ++k) g.pixels[i * 4 + std::size_t(k)] = std::uint8_t(std::clamp(srgb(c[k] * s), 0.0f, 1.0f) * 255.0f + 0.5f);
            g.pixels[i * 4 + 3] = p[3];
        }
        generate_mips(g);
        remixapi_TextureInfo ti = {};
        ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
        ti.hash = h;
        ti.width = std::uint32_t(g.w);
        ti.height = std::uint32_t(g.h);
        ti.depth = 1;
        ti.mipLevels = std::uint32_t(g.levels);
        ti.format = REMIXAPI_FORMAT_R8G8B8A8_SRGB;
        ti.data = g.pixels.data();
        ti.dataSize = g.pixels.size();
        remixapi_TextureHandle handle = nullptr;
        if (remix_.CreateTexture(&ti, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) return 0;
        remix_textures_[h] = handle;
        if (names_) logf("texture 0x%016llX %dx%d %s (night car glow, luminance at most %.2f)", static_cast<unsigned long long>(h), g.w, g.h,
                         src.name.empty() ? "(no name)" : src.name.c_str(), double(cap));
        return h;
    }

    // (car paint, 2026-12-23) A car's picture holds its paint, its signs and its dark parts. The paint is the colour,
    // black aside, that fills the most solid blocks; a texel is paint as far as it is that colour, lighter or darker. The paint becomes
    // metallic: its reflectance is the paint's colour made brighter (a metal's colour is what it reflects, a pigment's
    // what is left of the light that went into it), and the metallic map is paint_metal_ there and 0 on signs, rubber
    // and black parts. Keyed by the texture's hash; both maps 0 when the picture has no such colour (a black car) or
    // cannot be made.
    struct PaintMaps { std::uint64_t albedo = 0, metallic = 0; float edge[3] = {1.0f, 1.0f, 1.0f}; };
    const PaintMaps& paint_maps(TextureId id) {
        static const PaintMaps none;
        const auto it = texs_.find(id);
        if (it == texs_.end() || it->second.failed || it->second.dynamic || it->second.pixels.empty()) return none;
        const TexEntry& src = it->second;
        if (const auto known = paint_maps_.find(src.hash); known != paint_maps_.end()) return known->second;
        PaintMaps& out = paint_maps_[src.hash];
        const std::size_t n0 = std::size_t(src.w) * std::size_t(src.h);
        // votes: each 8 x 8 block that is mostly one colour (its median; not black) counts for that colour, so lettering,
        // meshes and wheels do not. A black car has no such colour (under 2 % of the blocks).
        std::unordered_map<std::uint32_t, std::array<std::uint32_t, 4>> votes;   // (16 levels a channel: count and sums)
        for (int by = 0; by + 8 <= src.h; by += 8)
            for (int bx = 0; bx + 8 <= src.w; bx += 8) {
                std::array<std::array<std::uint8_t, 64>, 3> c;
                for (int i = 0; i < 64; ++i)
                    for (std::size_t k = 0; k < 3; ++k) c[k][std::size_t(i)] = src.pixels[(std::size_t(by + i / 8) * std::size_t(src.w) + std::size_t(bx + i % 8)) * 4 + k];
                int med[3];
                for (std::size_t k = 0; k < 3; ++k) {
                    auto s = c[k];
                    std::nth_element(s.begin(), s.begin() + 32, s.end());
                    med[k] = s[32];
                }
                if (std::max({med[0], med[1], med[2]}) < 40) continue;
                int same = 0;
                for (std::size_t i = 0; i < 64; ++i)
                    same += std::max({std::abs(int(c[0][i]) - med[0]), std::abs(int(c[1][i]) - med[1]), std::abs(int(c[2][i]) - med[2])}) <= 20;
                if (same < 48) continue;
                auto& v = votes[std::uint32_t(med[0] >> 4) << 8 | std::uint32_t(med[1] >> 4) << 4 | std::uint32_t(med[2] >> 4)];
                ++v[0];
                for (std::size_t k = 0; k < 3; ++k) v[k + 1] += std::uint32_t(med[k]);
            }
        const std::array<std::uint32_t, 4>* most = nullptr;
        for (const auto& kv : votes) if (!most || kv.second[0] > (*most)[0]) most = &kv.second;
        if (!most || (*most)[0] * 50u < std::uint32_t(src.w / 8) * std::uint32_t(src.h / 8)) {
            if (names_) logf("car paint 0x%016llX %s: no paint colour but black, plain lacquer", static_cast<unsigned long long>(src.hash), src.name.c_str());
            return out;
        }
        float b[3];
        for (std::size_t k = 0; k < 3; ++k) b[k] = std::max(1.0f, float((*most)[k + 1]) / float((*most)[0]));
        const float bb = b[0] * b[0] + b[1] * b[1] + b[2] * b[2];
        auto lin = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
        auto srgb = [](float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; };
        const float top = lin(std::max({b[0], b[1], b[2]}) / 255.0f);
        // how much of the paint is metal. A colour: all of it (very light ones less). A grey: silver is metal, but black, white
        // and this game's cream white (a dim 149 146 134, or 108 106 97 on the vans) are pigment under the lacquer; as metal
        // black came out graphite and white silver. The same sums as tools/paintfind.py's metal()
        const float hi = std::max({b[0], b[1], b[2]}), lo = std::min({b[0], b[1], b[2]});
        auto ramp = [](float v, float from, float to) { return std::clamp((v - from) / (to - from), 0.0f, 1.0f); };
        const bool grey = 1.0f - lo / hi < 0.25f;
        const float metal = paint_metal_ * (grey ? ramp(top, 0.06f, 0.10f) * (1.0f - ramp(top, 0.30f, 0.42f)) * (1.0f - ramp((b[0] - b[2]) / hi, 0.06f, 0.09f))
                                                 : 1.0f - ramp(top, 0.35f, 0.60f));
        // dark colours (dark red, navy; the strongest channel up to about 97 of 255) are lifted less than bright ones (from 104)
        const float lift = grey ? kPaintGreyGain : kPaintDarkGain + (kPaintMetalGain - kPaintDarkGain) * ramp(top, 0.117f, 0.138f);
        const float gain = 1.0f + (std::clamp(kPaintMetalMax / top, 1.0f, lift) - 1.0f) * metal;
        TexEntry alb, met;
        for (TexEntry* g : {&alb, &met}) {
            g->w = src.w;
            g->h = src.h;
            g->levels = 1;
            g->pixels.resize(n0 * 4);
        }
        double sum = 0.0;
        for (std::size_t i = 0; i < n0; ++i) {
            const std::uint8_t* c = &src.pixels[i * 4];
            const float t = (c[0] * b[0] + c[1] * b[1] + c[2] * b[2]) / bb;   // (how light: 1 the paint's own colour)
            float off = 0.0f;                                                 // (how far from that colour, in 8 bit steps)
            for (std::size_t k = 0; k < 3; ++k) off = std::max(off, std::abs(float(c[k]) - t * b[k]));
            const float m = std::clamp(1.0f - (off - 12.0f) / 16.0f, 0.0f, 1.0f) * std::clamp((t - 0.25f) / 0.2f, 0.0f, 1.0f) * std::clamp((1.6f - t) / 0.2f, 0.0f, 1.0f);
            sum += m;
            for (std::size_t k = 0; k < 3; ++k) {
                alb.pixels[i * 4 + k] = std::uint8_t(srgb(std::min(1.0f, lin(c[k] / 255.0f) * (1.0f + (gain - 1.0f) * m))) * 255.0f + 0.5f);
                met.pixels[i * 4 + k] = std::uint8_t(metal * m * 255.0f + 0.5f);
            }
            alb.pixels[i * 4 + 3] = c[3];
            met.pixels[i * 4 + 3] = 255;
        }
        const double share = n0 ? sum / double(n0) : 0.0;
        auto upload = [&](TexEntry& g, const char* what, remixapi_Format format) -> std::uint64_t {
            generate_mips(g);
            const std::uint64_t h = nonzero(fnv(&paint_metal_, sizeof paint_metal_, fnv(what, std::strlen(what), src.hash)));
            if (remix_textures_.count(h)) return h;
            remixapi_TextureInfo ti = {};
            ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
            ti.hash = h;
            ti.width = std::uint32_t(g.w);
            ti.height = std::uint32_t(g.h);
            ti.depth = 1;
            ti.mipLevels = std::uint32_t(g.levels);
            ti.format = format;
            ti.data = g.pixels.data();
            ti.dataSize = g.pixels.size();
            remixapi_TextureHandle handle = nullptr;
            if (remix_.CreateTexture(&ti, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) return 0;
            remix_textures_[h] = handle;
            return h;
        };
        const std::uint64_t ah = upload(alb, "paint colour", REMIXAPI_FORMAT_R8G8B8A8_SRGB), mh = upload(met, "paint metal", REMIXAPI_FORMAT_R8G8B8A8_UNORM);
        if (!ah || !mh) return out;
        out.albedo = ah;
        out.metallic = mh;
        // the metal's tint toward its edges (OpenPBR's F82): dark, a little in the paint's own hue, so a panel darkens as it turns away
        for (std::size_t k = 0; k < 3; ++k) out.edge[k] = 0.3f + 0.2f * lin(b[k] / 255.0f) / top;
        if (names_) logf("car paint 0x%016llX %s: colour %.0f %.0f %.0f, %.0f %% of the picture, metal x %.2f, colour x %.1f", static_cast<unsigned long long>(src.hash),
                         src.name.empty() ? "(no name)" : src.name.c_str(), double(b[0]), double(b[1]), double(b[2]), share * 100.0, double(metal), double(gain));
        return out;
    }

    // A lamp's emissive texture (a DrawItem::day_glow draw: the game's lamp textures, by name): the texture's colour
    // where it glows, black elsewhere. With DrawItem::glow_mask the texture's alpha is the glow mask (the lamp's lit
    // part, painted for the Xbox renderer); without it the bright texels glow (the brightest channel from 0.55 to 0.8).
    // Keyed by the texture's hash and "glow"; 0 when it cannot be made.
    // wet (the wet road, MatKind::kWet): the colour itself darkened to B3_REMIX_WET_ALBEDO in linear (a wet surface
    // soaks up light: water in its pores), the alpha kept; keyed by the texture's hash and "wet"
    std::uint64_t glow_texture(TextureId id, bool mask, bool wet = false, float level = -1.0f) {
        const auto it = texs_.find(id);
        if (it == texs_.end() || it->second.failed || it->second.dynamic || it->second.pixels.empty()) return 0;
        const TexEntry& src = it->second;
        const bool sea = wet && level >= 0.0f;   // (the sea, a car's underbody: the colour darkened to `level`, keyed by it)
        const std::uint64_t h = nonzero(sea ? fnv(&level, sizeof level, fnv("sea", 3, src.hash)) : wet ? fnv("wet", 3, src.hash) : fnv(mask ? "glowmask" : "glow", mask ? 8 : 4, src.hash));
        if (remix_textures_.count(h)) return h;
        TexEntry g;
        g.w = src.w;
        g.h = src.h;
        g.levels = 1;
        const std::size_t n0 = std::size_t(src.w) * std::size_t(src.h);
        g.pixels.resize(n0 * 4);
        for (std::size_t i = 0; i < n0; ++i) {
            const std::uint8_t* p = &src.pixels[i * 4];
            float w = 0;
            if (wet) {
                w = std::pow(sea ? level : wet_albedo_, 1.0f / 2.2f);
            } else if (mask) {
                w = p[3] / 255.0f;
            } else {
                const float mx = std::max({p[0], p[1], p[2]}) / 255.0f;
                w = std::clamp((mx - 0.55f) / 0.25f, 0.0f, 1.0f);
            }
            for (int c = 0; c < 3; ++c) g.pixels[i * 4 + std::size_t(c)] = std::uint8_t(p[c] * w + 0.5f);
            g.pixels[i * 4 + 3] = wet ? p[3] : 255;
        }
        generate_mips(g);
        remixapi_TextureInfo ti = {};
        ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
        ti.hash = h;
        ti.width = std::uint32_t(g.w);
        ti.height = std::uint32_t(g.h);
        ti.depth = 1;
        ti.mipLevels = std::uint32_t(g.levels);
        ti.format = REMIXAPI_FORMAT_R8G8B8A8_SRGB;
        ti.data = g.pixels.data();
        ti.dataSize = g.pixels.size();
        remixapi_TextureHandle handle = nullptr;
        if (remix_.CreateTexture(&ti, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) return 0;
        remix_textures_[h] = handle;
        if (names_) logf("texture 0x%016llX %dx%d %s (%s)", static_cast<unsigned long long>(h), g.w, g.h, src.name.empty() ? "(no name)" : src.name.c_str(),
                         sea ? "darkened" : wet ? "wet" : mask ? "glow, its alpha as the mask" : "glow");
        return h;
    }

    // The sea's wave normal map (MatKind::kSea): 256 x 256, tileable, a sum of sines at whole cycles per tile in several
    // directions (long swell to short chop), its slope as a tangent-space normal in Remix's unsigned octahedral
    // encoding (UNORM: RG), made once
    std::uint64_t sea_normal_texture() {
        if (sea_normal_) return sea_normal_;
        constexpr int N = 256;
        struct Wave { int kx, ky; float amp, phase; };
        static const Wave kWaves[] = {{1, 2, 0.050f, 0.3f}, {3, -1, 0.035f, 1.7f}, {-2, 5, 0.020f, 4.1f}, {7, 3, 0.012f, 2.2f},
                                      {-5, -8, 0.009f, 5.3f}, {11, -6, 0.006f, 0.9f}, {4, 13, 0.005f, 3.6f}, {-15, 9, 0.004f, 1.1f},
                                      {19, 14, 0.003f, 2.9f}, {-23, -17, 0.0025f, 4.7f}};
        TexEntry g;
        g.w = g.h = N;
        g.levels = 1;
        g.pixels.resize(std::size_t(N) * N * 4);
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x) {
                // the height's slope (d/du, d/dv in tile units), scaled to the normal's tilt
                float dx = 0, dy = 0;
                for (const Wave& w : kWaves) {
                    const float a = 6.2831853f * (float(w.kx * x + w.ky * y) / float(N)) + w.phase;
                    const float c = std::cos(a) * w.amp * 6.2831853f;
                    dx += c * float(w.kx);
                    dy += c * float(w.ky);
                }
                float n[3] = {-dx * 0.5f, -dy * 0.5f, 1.0f};
                const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (float& c : n) c /= l;
                const float s1 = std::fabs(n[0]) + std::fabs(n[1]) + n[2];
                const float o[2] = {n[0] / s1, n[1] / s1};   // (upper hemisphere: no fold)
                std::uint8_t* p = &g.pixels[(std::size_t(y) * N + std::size_t(x)) * 4];
                p[0] = std::uint8_t(std::lround(std::clamp(o[0] * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
                p[1] = std::uint8_t(std::lround(std::clamp(o[1] * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
                p[2] = 0;
                p[3] = 255;
            }
        generate_mips(g);
        const std::uint64_t h = nonzero(fnv("sea normal v1", 13));
        remixapi_TextureInfo ti = {};
        ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
        ti.hash = h;
        ti.width = std::uint32_t(g.w);
        ti.height = std::uint32_t(g.h);
        ti.depth = 1;
        ti.mipLevels = std::uint32_t(g.levels);
        ti.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM;
        ti.data = g.pixels.data();
        ti.dataSize = g.pixels.size();
        remixapi_TextureHandle handle = nullptr;
        if (remix_.CreateTexture(&ti, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) return 0;
        remix_textures_[h] = handle;
        sea_normal_ = h;
        logf("texture 0x%016llX %dx%d the sea's wave normals", static_cast<unsigned long long>(h), g.w, g.h);
        return h;
    }

    // A car part facing mostly down in its own space (its vertex normals, area-weighted over up to 64 triangles: over
    // half the area with n.y below -0.5): the underbody and the chassis, which keep no clear coat (with the paint's
    // coat the dark underside of a car on its roof was a chrome mirror, remix-60-asia). Cached per range.
    bool chassis_part(const DrawItem& it) {
        const RangeKey rk{it.vertices, it.indices, it.first_index, it.index_count};
        const auto c = chassis_parts_.find(rk);
        if (c != chassis_parts_.end()) return c->second;
        bool down = false;
        const auto vb = vbs_.find(it.vertices);
        const auto ib = ibs_.find(it.indices);
        if (vb != vbs_.end() && ib != ibs_.end()) {
            const auto& V = vb->second;
            const auto& I = ib->second;
            const std::uint32_t tris = it.index_count / 3, step = std::max<std::uint32_t>(1, tris / 64);
            float down_area = 0, all_area = 0;
            for (std::uint32_t k = 0; k < tris; k += step) {
                const std::size_t i0 = std::size_t(it.first_index) + 3 * k;
                if (i0 + 2 >= I.size()) break;
                const Vertex* v[3];
                bool ok = true;
                for (int j = 0; j < 3; ++j) {
                    const std::uint32_t vi = I[i0 + std::size_t(j)];
                    if (vi >= V.size()) { ok = false; break; }
                    v[j] = &V[vi];
                }
                if (!ok) continue;
                const float e1[3] = {v[1]->pos[0] - v[0]->pos[0], v[1]->pos[1] - v[0]->pos[1], v[1]->pos[2] - v[0]->pos[2]};
                const float e2[3] = {v[2]->pos[0] - v[0]->pos[0], v[2]->pos[1] - v[0]->pos[1], v[2]->pos[2] - v[0]->pos[2]};
                const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                const float area = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                const float ny = (v[0]->normal[1] + v[1]->normal[1] + v[2]->normal[1]) / 3.0f;
                all_area += area;
                if (ny < -0.5f) down_area += area;
            }
            down = all_area > 0 && down_area > 0.5f * all_area;
        }
        chassis_parts_[rk] = down;
        if (down) ++chassis_count_;
        return down;
    }

    // The night's windows (DrawItem::night_emissive 4) or a shop front (5) as an emissive texture, as the game's
    // emissive.frag lights them (round 14): the glass -- texels darker than the texture's local average about one window
    // cell wide and than its mean light (night_mean) -- of about 42 % of the cells of the texture's window grid (night_cols
    // x night_rows per repeat; the share night_lit), each in a warm, neutral or cool room light at its own level; or the
    // windows drawn by hand (Night::win_rects, nightlights6: the draw's block of rectangles), each lit or dark, its pane's
    // detail shaping the light, softer toward its edges. A shop front: its glass a warm interior light and part of its
    // texture's colour. The game picks the lit windows by a hash of the cell and the building (25 m world blocks); one
    // Remix texture per pattern can only hash the cell, so a facade repeats its pattern from building to building.
    // Keyed by the texture's hash and the draw's window settings; 0 when it cannot be made (or no pane is lit).
    std::uint64_t window_texture(const DrawItem& it) {
        const auto ti = texs_.find(it.texture);
        if (ti == texs_.end() || ti->second.failed || ti->second.dynamic || ti->second.pixels.empty() || ti->second.w < 4 || ti->second.h < 4) return 0;
        const TexEntry& src = ti->second;
        const bool shop = it.night_emissive == 5;
        int nwin = shop ? 0 : int(it.night_rect_count);
        const TexEntry* rt = nullptr;
        if (nwin > 0) {
            const auto r = texs_.find(night_rects_);
            if (r != texs_.end() && !r->second.pixels.empty() && r->second.w > 0) rt = &r->second;
            else nwin = 0;
        }
        struct Key {
            std::uint64_t tex;
            std::uint32_t rect_first;
            std::uint16_t seed, nwin;
            std::uint8_t shop, lit, level, tint, rgb[3], cols, rows, mean;
        } k = {src.hash, nwin ? it.night_rect_first : 0u, it.night_seed, std::uint16_t(nwin), std::uint8_t(shop), it.night_lit, it.night_level,
               it.night_tint, {it.night_tint_rgb[0], it.night_tint_rgb[1], it.night_tint_rgb[2]}, it.night_cols, it.night_rows, it.night_mean};
        const std::uint64_t h = nonzero(fnv(&k, sizeof k, fnv("windows", 7)));
        if (remix_textures_.count(h)) return h;
        if (no_windows_.count(h)) return 0;
        const int w = src.w, hgt = src.h;
        const std::size_t n0 = std::size_t(w) * std::size_t(hgt);
        // level 0 in linear, its luminance and a box-filtered luminance chain (the shader's textureLod)
        static const auto lin = [] {
            std::array<float, 256> t{};
            for (int i = 0; i < 256; ++i) t[std::size_t(i)] = float(std::pow(i / 255.0, 2.2));
            return t;
        }();
        std::vector<float> rgb(n0 * 3);
        struct Lv { int w, h; std::vector<float> l; };
        std::vector<Lv> lv(1);
        lv[0] = {w, hgt, std::vector<float>(n0)};
        for (std::size_t i = 0; i < n0; ++i) {
            for (int c = 0; c < 3; ++c) rgb[i * 3 + std::size_t(c)] = lin[src.pixels[i * 4 + std::size_t(c)]];
            lv[0].l[i] = 0.299f * rgb[i * 3] + 0.587f * rgb[i * 3 + 1] + 0.114f * rgb[i * 3 + 2];
        }
        while (lv.back().w > 1 || lv.back().h > 1) {
            const Lv& a = lv.back();
            Lv b{std::max(1, a.w / 2), std::max(1, a.h / 2), {}};
            b.l.resize(std::size_t(b.w) * std::size_t(b.h));
            for (int y = 0; y < b.h; ++y)
                for (int x = 0; x < b.w; ++x) {
                    float s = 0;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) s += a.l[std::size_t(std::min(y * 2 + dy, a.h - 1)) * std::size_t(a.w) + std::size_t(std::min(x * 2 + dx, a.w - 1))];
                    b.l[std::size_t(y) * std::size_t(b.w) + std::size_t(x)] = s * 0.25f;
                }
            lv.push_back(std::move(b));
        }
        const int nl = int(lv.size());
        auto at = [&](int level, float u, float v, int ox = 0, int oy = 0) {
            const Lv& L = lv[std::size_t(std::clamp(level, 0, nl - 1))];
            int x = int(std::floor(u * float(L.w))) + ox, y = int(std::floor(v * float(L.h))) + oy;
            x = ((x % L.w) + L.w) % L.w;
            y = ((y % L.h) + L.h) % L.h;
            return L.l[std::size_t(y) * std::size_t(L.w) + std::size_t(x)];
        };
        auto hash3 = [&](int a, int b) {
            const std::int32_t q[3] = {a, b, int(it.night_seed)};
            std::uint64_t x = fnv(q, sizeof q, 0x57696E646F77ull);
            x ^= x >> 31; x *= 0x7fb5d329728ea185ull; x ^= x >> 27; x *= 0x81dadef4bc2dd44dull; x ^= x >> 33;
            return std::array<float, 3>{float(x & 0xFFFFF) / 1048576.0f, float((x >> 20) & 0xFFFFF) / 1048576.0f, float((x >> 40) & 0xFFFFF) / 1048576.0f};
        };
        const float share = it.night_lit ? it.night_lit / 255.0f : 0.42f;
        const float level = it.night_level ? it.night_level / 64.0f : 1.0f;
        const int tm = it.night_tint;
        const float own[3] = {it.night_tint_rgb[0] / 255.0f * 4.0f, it.night_tint_rgb[1] / 255.0f * 4.0f, it.night_tint_rgb[2] / 255.0f * 4.0f};
        auto sstep = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
        std::vector<float> out(n0 * 3, 0.0f);
        bool any = false;
        if (nwin > 0) {
            // the rectangles' table (b3night::WindowTable; emissive.frag wr_pair / win_rect)
            const int tw = rt->w, th = rt->h;
            auto pair = [&](int i, int& a, int& b) {
                if (i < 0 || i >= tw * th) return false;
                const std::uint8_t* p = &rt->pixels[std::size_t(i) * 4];
                a = p[0] * 256 + p[1];
                b = p[2] * 256 + p[3];
                return true;
            };
            int g = 1, dummy = 0;
            if (!pair(int(it.night_rect_first), g, dummy)) nwin = 0;
            g = std::max(g, 1);
            for (int i = 0; i < nwin; ++i) {
                const int b0 = int(it.night_rect_first) + 1 + 4 * g * g + 2 * i;
                int px, py, qx, qy;
                if (!pair(b0, px, py) || !pair(b0 + 1, qx, qy)) break;
                const int shape = px & 3;
                const float r[4] = {float(px & ~3) / 65535.0f, float(py & ~3) / 65535.0f, float(qx & ~1) / 65535.0f, float(qy & ~1) / 65535.0f};
                if (!(r[2] > r[0]) || !(r[3] > r[1])) continue;
                const auto hr = hash3(i, 0);
                if (hr[0] > share) continue;   // (the game: ~42 % lit)
                float tint[3];
                static const float kWarm[3] = {1.0f, 0.72f, 0.4f}, kNeutral[3] = {1.0f, 0.9f, 0.72f}, kCool[3] = {0.74f, 0.86f, 1.0f},
                                   kScreen[3] = {0.55f, 0.68f, 1.0f}, kCoolMix[3] = {0.78f, 0.9f, 1.0f};
                const float* tp = tm == 1 ? kWarm : tm == 2 ? kNeutral : tm == 3 ? kCool : tm == 4 ? own
                                : hr[2] < 0.1f ? kScreen : hr[1] < 0.5f ? kWarm : hr[1] < 0.82f ? kNeutral : kCoolMix;
                for (int c = 0; c < 3; ++c) tint[c] = tp[c];
                const int x0 = std::max(0, int(std::floor(r[0] * float(w)))), x1 = std::min(w, int(std::ceil(r[2] * float(w))));
                const int y0 = std::max(0, int(std::floor(r[1] * float(hgt)))), y1 = std::min(hgt, int(std::ceil(r[3] * float(hgt))));
                if (x1 <= x0 || y1 <= y0) continue;
                float lm = 0;
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) lm += lv[0].l[std::size_t(y) * std::size_t(w) + std::size_t(x)];
                lm = std::max(lm / float((x1 - x0) * (y1 - y0)), 0.03f);
                const float base = (hr[2] < 0.1f ? 0.15f : 0.28f + 0.34f * hr[2]) * level;
                const float hx = 0.5f * (r[2] - r[0]) * float(w), hy = 0.5f * (r[3] - r[1]) * float(hgt);
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        const float fu = (float(x) + 0.5f) / float(w), fv = (float(y) + 0.5f) / float(hgt);
                        if (fu < r[0] || fu >= r[2] || fv < r[1] || fv >= r[3]) continue;
                        const float cx = 0.5f * (r[0] + r[2]), cy = 0.5f * (r[1] + r[3]);
                        if (shape == 1) {
                            const float ex = (fu - cx) * float(w) / std::max(hx, 1e-4f), ey = (fv - cy) * float(hgt) / std::max(hy, 1e-4f);
                            if (ex * ex + ey * ey > 1.0f) continue;
                        } else if (shape == 2) {
                            const float acy = r[1] + hx / float(hgt);
                            if (fv < acy) {
                                const float dx = (fu - cx) * float(w), dy = (fv - acy) * float(hgt);
                                if (dx * dx + dy * dy > hx * hx) continue;
                            }
                        }
                        const std::size_t i0 = std::size_t(y) * std::size_t(w) + std::size_t(x);
                        const float det = std::clamp(std::pow(lv[0].l[i0] / lm, 0.85f), 0.3f, 1.6f);
                        const float lpx = (fu - r[0]) / (r[2] - r[0]), lpy = (fv - r[1]) / (r[3] - r[1]);
                        const float ed = std::min(std::min(lpx, 1.0f - lpx), std::min(lpy, 1.0f - lpy));
                        const float fall = 0.7f + 0.3f * sstep(0.0f, 0.32f, ed);
                        const float mx = std::max({rgb[i0 * 3], rgb[i0 * 3 + 1], rgb[i0 * 3 + 2], 0.04f});
                        for (int c = 0; c < 3; ++c) {
                            const float hue = rgb[i0 * 3 + std::size_t(c)] / mx;
                            out[i0 * 3 + std::size_t(c)] = tint[c] * (0.7f + 0.3f * hue) * base * det * fall;
                        }
                        any = true;
                    }
            }
        } else {
            // the glass test (emissive.frag): the darkest of five samples a coarse texel apart, two levels below the
            // window cell's level, against that level's average and the texture's mean light
            const int cols = std::max<int>(1, it.night_cols), rows = std::max<int>(1, it.night_rows);
            const float lodc = std::max(0.0f, std::min(std::log2(std::max(std::max(float(w) / float(cols), float(hgt) / float(rows)), 2.0f)) + 0.5f, float(nl) - 2.0f));
            const int lc = int(std::lround(lodc)), lg = int(std::lround(std::max(lodc - 2.0f, 0.0f)));
            const float mean = it.night_mean / 255.0f;
            static const float kWarm[3] = {1.0f, 0.78f, 0.48f}, kNeutral[3] = {1.0f, 0.92f, 0.76f}, kCool[3] = {0.74f, 0.86f, 1.0f};
            for (int y = 0; y < hgt; ++y)
                for (int x = 0; x < w; ++x) {
                    const float u = (float(x) + 0.5f) / float(w), v = (float(y) + 0.5f) / float(hgt);
                    float l0 = at(lg, u, v);
                    l0 = std::min({l0, at(lg, u, v, 1, 0), at(lg, u, v, -1, 0), at(lg, u, v, 0, 1), at(lg, u, v, 0, -1)});
                    const float la = at(lc, u, v);
                    const float rel = std::max(l0 / std::max(la, 0.03f), l0 / std::max(mean * 1.15f, 0.04f));
                    const float glass = 1.0f - sstep(0.55f, 0.85f, rel);
                    if (glass <= 0.02f) continue;
                    const std::size_t i0 = std::size_t(y) * std::size_t(w) + std::size_t(x);
                    if (shop) {   // a shop front: its glass lit from inside -- the texture's own display (goods, posters) in a
                                  // warm light, a little warm base under it (round 15: a flat warm base read as white blocks, remix-59)
                        static const float kShopWarm[3] = {1.0f, 0.8f, 0.55f};
                        for (int c = 0; c < 3; ++c) out[i0 * 3 + std::size_t(c)] = glass * (kShopWarm[c] * (0.9f * rgb[i0 * 3 + std::size_t(c)] + 0.04f)) * level;
                        any = true;
                        continue;
                    }
                    const auto hc = hash3(int(std::floor(u * float(cols))), int(std::floor(v * float(rows))));
                    if (hc[0] > share) continue;
                    const float* tp = tm == 1 ? kWarm : tm == 2 ? kNeutral : tm == 3 ? kCool : tm == 4 ? own : hc[1] < 0.45f ? kWarm : hc[1] < 0.8f ? kNeutral : kCool;
                    const float lvl = (0.26f + 0.22f * hc[2]) * (0.75f + 0.5f * std::clamp(rel, 0.0f, 1.0f)) * level * glass * 0.95f;
                    for (int c = 0; c < 3; ++c) out[i0 * 3 + std::size_t(c)] = tp[c] * lvl;
                    any = true;
                }
        }
        if (!any) { no_windows_.insert(h); return 0; }
        TexEntry g;
        g.w = w;
        g.h = hgt;
        g.levels = 1;
        g.pixels.resize(n0 * 4);
        for (std::size_t i = 0; i < n0; ++i) {
            for (int c = 0; c < 3; ++c)
                g.pixels[i * 4 + std::size_t(c)] = std::uint8_t(std::lround(255.0 * std::pow(std::clamp(double(out[i * 3 + std::size_t(c)]), 0.0, 1.0), 1.0 / 2.2)));
            g.pixels[i * 4 + 3] = 255;
        }
        generate_mips(g);
        remixapi_TextureInfo tinfo = {};
        tinfo.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
        tinfo.hash = h;
        tinfo.width = std::uint32_t(g.w);
        tinfo.height = std::uint32_t(g.h);
        tinfo.depth = 1;
        tinfo.mipLevels = std::uint32_t(g.levels);
        tinfo.format = REMIXAPI_FORMAT_R8G8B8A8_SRGB;
        tinfo.data = g.pixels.data();
        tinfo.dataSize = g.pixels.size();
        remixapi_TextureHandle handle = nullptr;
        if (remix_.CreateTexture(&tinfo, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) { no_windows_.insert(h); return 0; }
        remix_textures_[h] = handle;
        ++windows_made_;
        if (names_) logf("texture 0x%016llX %dx%d %s (night %s, %d panes drawn by hand)", static_cast<unsigned long long>(h), g.w, g.h,
                         src.name.empty() ? "(no name)" : src.name.c_str(), shop ? "shop front" : "windows", nwin);
        return h;
    }

    // The texture's Remix handle (created at its first draw); 0 when it cannot be sent
    std::uint64_t remix_texture(TextureId id) {
        const auto it = texs_.find(id);
        if (it == texs_.end()) return 0;
        TexEntry& t = it->second;
        if (t.dynamic || t.failed) return 0;
        if (t.created) return t.hash;
        if (remix_textures_.count(t.hash)) { t.created = true; keep_level0(t); return t.hash; }
        remixapi_TextureInfo ti = {};
        ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
        ti.hash = t.hash;
        ti.width = std::uint32_t(t.w);
        ti.height = std::uint32_t(t.h);
        ti.depth = 1;
        ti.mipLevels = std::uint32_t(t.levels);
        ti.format = REMIXAPI_FORMAT_R8G8B8A8_SRGB;
        ti.data = t.pixels.data();
        ti.dataSize = t.pixels.size();
        remixapi_TextureHandle handle = nullptr;
        const remixapi_ErrorCode e = remix_.CreateTexture(&ti, &handle);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (!tex_fail_logged_++) logf("CreateTexture failed (error %d), %dx%d", int(e), t.w, t.h);
            t.failed = true;
            return 0;
        }
        remix_textures_[t.hash] = handle;
        t.created = true;
        keep_level0(t);
        if (names_) logf("texture 0x%016llX %dx%d %s%s", static_cast<unsigned long long>(t.hash), t.w, t.h, t.name.empty() ? "(no name)" : t.name.c_str(),
                         t.mips_cutout ? " (cut-out mips)" : t.mips_remade ? " (stored mips unlike level 0: made from it)" : "");
        return t.hash;
    }

    // One material per texture and kind (the draw's alpha state comes with each instance, InstanceInfoBlendEXT)
    // kPaint: a car's body (B3_REMIX_PAINT, on by default): a lacquered paint, a smooth clear coat over a semi-rough base;
    // kRubber: its wheels (rough, no coat)
    // kFoliage: an alpha-tested track texture (tree cards, bushes, grass clumps): matte (leaves seen at a grazing angle
    // otherwise mirror the sky as a grey sheen)
    // kWet: the wet road in the rain (the grey ground of the opaque track, FrameParams::Surface::wet): smooth;
    // kWater: the track's water (blended type 6: the rivers' and lakes' animated surface): a translucent surface whose
    // colour is the texture's hue darkened as the game's vertex colours darken it (B3_REMIX_WATER);
    // kRain: the falling rain's streaks (an emissive-free additive particle)
    enum class MatKind : std::uint8_t { kOpaque, kGlass, kPaint, kRubber, kFoliage, kGlow, kGlowMask, kWet, kWater, kRain, kSign, kSignRain, kSignNight, kWindow, kShop, kSea, kChassis };
    static constexpr const char* kKindSuffix[] = {"", "#glass", "#paint", "#rubber", "#foliage", "#glow", "#glow", "#wet", "#water", "#rain", "#sign", "#sign", "#sign", "#windows", "#shop", "#sea", "#chassis"};
    static bool translucent(MatKind k) { return k == MatKind::kGlass || k == MatKind::kWater; }
    // a material that keeps the draw unblended (the translucent ones, and the sea: an opaque deep-water surface)
    static bool unblended(MatKind k) { return translucent(k) || k == MatKind::kSea; }
    // The surface classes and their reflectance: the one place the backend sets F0. The PS2 game authors no specular,
    // so it is picked per class from the raster's name (the track's textures; first match in kSurfaceNames) or, for an
    // unnamed green texture, its colour. F0 is the dielectric reflectance at normal incidence (0: none sent, the
    // runtime's 0.04); B3_REMIX_F0_SCALE scales every class (0: none sent). `occlusion` is the specular occlusion a
    // class's small relief stands for (B3_REMIX_SPEC_OCC=1 and rtx.specularOcclusion.enable; 1: none).
    // Grass and leaves sit at about 0.5 % to 1 %, soil and sand 1.5 %, rock 2 %, asphalt and concrete 2.5 %, wood 3 %
    // (measured ranges for dry natural surfaces lie at 1-3 %, below the 4 % of glass and plastics); car paint, rubber,
    // glass, water and the wet road keep their own (none sent).
    enum class SurfaceClass : std::uint8_t { kOther, kPlant, kSoil, kRock, kRoad, kWood, kBuilding, kCount };
    struct Surface { const char* label; float f0; float occlusion; };
    static constexpr Surface kSurfaces[std::size_t(SurfaceClass::kCount)] = {
        {"other", 0.0f, 1.0f},     // the runtime's 0.04
        {"plant", 0.01f, 0.5f},    // grass, bushes, trees, hedges
        {"soil", 0.015f, 0.5f},    // dirt roads, sand, the shore, dusty verges
        {"rock", 0.02f, 0.6f},     // rocks, cliffs, stone
        {"road", 0.025f, 0.8f},    // asphalt, concrete, pavements, road markings
        {"wood", 0.03f, 0.7f},     // the bridge, cabins, posts
        {"building", 0.03f, 0.8f}, // facades, shop fronts, roofs, walls, tunnels, billboards (painted plaster, brick, paper)
    };
    struct SurfaceName { const char* part; SurfaceClass cls; };
    static constexpr SurfaceName kSurfaceNames[] = {
        // (round 30) names a broader part below would class wrongly: steel bridges and bridge parts (GL_bridge1 is a rusty
        // girder), "dust" in industrial, "sand" in sandwich boards, "dirt" in a dirty brick, lit grass ("light"), road
        // markings and the street lamp ("tree" inside "street"), glass, a concrete viaduct ("duct")
        {"glass", SurfaceClass::kOther}, {"streetlight", SurfaceClass::kOther}, {"streetmark", SurfaceClass::kRoad},
        {"indust", SurfaceClass::kBuilding}, {"sandwich", SurfaceClass::kOther}, {"dirtybrick", SurfaceClass::kBuilding},
        {"grass1_light", SurfaceClass::kPlant}, {"grassgravel1_light", SurfaceClass::kPlant}, {"grass_light", SurfaceClass::kPlant},
        {"viaduct", SurfaceClass::kRoad}, {"bridge_floor", SurfaceClass::kWood}, {"bridgestone", SurfaceClass::kRock},
        {"bridge", SurfaceClass::kOther},
        {"street", SurfaceClass::kOther},
        // metal, plastic and glass stay at 0.04 (first, so "pipe", "rail" ... win over a building part in the name)
        {"metal", SurfaceClass::kOther}, {"armco", SurfaceClass::kOther}, {"rail", SurfaceClass::kOther},
        {"girder", SurfaceClass::kOther}, {"pipe", SurfaceClass::kOther}, {"duct", SurfaceClass::kOther},
        {"ladder", SurfaceClass::kOther}, {"news", SurfaceClass::kOther}, {"phone", SurfaceClass::kOther},
        {"cone", SurfaceClass::kOther}, {"wind", SurfaceClass::kOther}, {"light", SurfaceClass::kOther},
        {"lght", SurfaceClass::kOther}, {"lpst", SurfaceClass::kOther}, {"garagedoor", SurfaceClass::kOther},
        {"sign", SurfaceClass::kOther},
        {"grass", SurfaceClass::kPlant}, {"bush", SurfaceClass::kPlant}, {"hedge", SurfaceClass::kPlant},
        {"tree", SurfaceClass::kPlant}, {"spruce", SurfaceClass::kPlant}, {"scrub", SurfaceClass::kPlant},
        {"mountain_green", SurfaceClass::kPlant}, {"clump", SurfaceClass::kPlant},
        {"droad", SurfaceClass::kSoil}, {"dust", SurfaceClass::kSoil}, {"sand", SurfaceClass::kSoil},
        {"shore", SurfaceClass::kSoil}, {"cabinpath", SurfaceClass::kSoil}, {"dirt", SurfaceClass::kSoil},
        {"mud", SurfaceClass::kSoil},
        {"rock", SurfaceClass::kRock}, {"stone", SurfaceClass::kRock}, {"cliff", SurfaceClass::kRock},
        {"outcrop", SurfaceClass::kRock},
        {"road", SurfaceClass::kRoad}, {"pave", SurfaceClass::kRoad}, {"conc", SurfaceClass::kRoad},
        {"stripe", SurfaceClass::kRoad}, {"rddecal", SurfaceClass::kRoad}, {"cp_floor", SurfaceClass::kRoad},
        {"hrdshldr", SurfaceClass::kRoad},
        {"wood", SurfaceClass::kWood}, {"cabin", SurfaceClass::kWood},
        {"post1", SurfaceClass::kWood},
        {"shop", SurfaceClass::kBuilding}, {"house", SurfaceClass::kBuilding}, {"petrol", SurfaceClass::kBuilding},
        {"welcome", SurfaceClass::kBuilding}, {"roof", SurfaceClass::kBuilding}, {"tile", SurfaceClass::kBuilding},
        {"tunnel", SurfaceClass::kBuilding}, {"wall", SurfaceClass::kBuilding}, {"ceiling", SurfaceClass::kBuilding},
        {"gl_bd", SurfaceClass::kBuilding}, {"advert", SurfaceClass::kBuilding}, {"billboard", SurfaceClass::kBuilding},
        {"carpark", SurfaceClass::kBuilding}, {"brick", SurfaceClass::kBuilding}, {"tower", SurfaceClass::kBuilding},
    };
    static bool contains_ci(const std::string& s, const char* part) {
        std::string n = s;
        for (char& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
        return n.find(part) != std::string::npos;
    }
    SurfaceClass surface_class(TextureId tex, bool textured, MatKind kind) const {
        if (!(kind == MatKind::kOpaque || kind == MatKind::kFoliage) || !textured) return SurfaceClass::kOther;
        const auto t = texs_.find(tex);
        if (t == texs_.end()) return SurfaceClass::kOther;
        std::string n = t->second.name;
        for (char& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (!n.empty()) {
            for (const SurfaceName& e : kSurfaceNames)
                if (n.find(e.part) != std::string::npos) return e.cls;
            return SurfaceClass::kOther;
        }
        // unnamed: green the strongest channel and blue well below it (grass, leaves, moss)
        const auto& m = t->second.mean_rgb;
        return m[1] >= m[0] && m[2] * 10u < m[1] * 7u ? SurfaceClass::kPlant : SurfaceClass::kOther;
    }

    bool garage_floor(TextureId tex) const {
        const auto t = texs_.find(tex);
        return t != texs_.end() && t->second.name == "CP_floor";
    }
    // The garage's yellow parking lines are bars 10.7 cm high in the game's file, which nobody saw in a picture without shadows. Path
    // traced they float over the floor: their sides go, and their tops lie on the floor like paint
    bool garage_lines(TextureId tex) const {
        const auto t = texs_.find(tex);
        return t != texs_.end() && t->second.name == "Chgo_HrdShldr";
    }
    static void paint_on_floor(std::vector<remixapi_HardcodedVertex>& verts, std::vector<std::uint32_t>& idx) {
        constexpr float kPaint = 0.004f;   // (m; the floor lies at 0.001)
        std::vector<std::uint32_t> tops;
        for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
            const float *a = verts[idx[t]].position, *b = verts[idx[t + 1]].position, *c = verts[idx[t + 2]].position;
            const auto [low, high] = std::minmax({a[1], b[1], c[1]});
            if (high - low < 0.01f) tops.insert(tops.end(), {idx[t], idx[t + 1], idx[t + 2]});
        }
        if (tops.empty()) return;
        idx = std::move(tops);
        for (auto& v : verts) v.position[1] = kPaint;
    }
    remixapi_MaterialHandle material(TextureId tex, bool textured, MatKind kind, std::uint64_t emis = 0) {
        std::uint64_t th = textured ? remix_texture(tex) : 0;
        std::uint64_t key = fnv(&th, sizeof th);
        if (emis) key = fnv(&emis, sizeof emis, key);   // (the night's windows: one material per window pattern)
        if (th && kind == MatKind::kWet && wet_albedo_ < 1.0f)
            if (const std::uint64_t wh = glow_texture(tex, false, true)) th = wh;   // (the key stays the plain texture's)
        if (th && kind == MatKind::kSea)
            if (const std::uint64_t sh = glow_texture(tex, false, true, sea_albedo_)) th = sh;
        // a car's underbody (kChassis): the texture darkened to B3_REMIX_CHASSIS_ALBEDO -- the game lights a car from
        // above only (its SH irradiance), so its underside reads near black; path traced over a sunlit road the atlas's
        // pale underbody texels were a bright beige slab (remix-62-asia)
        if (th && kind == MatKind::kChassis && chassis_albedo_ < 1.0f)
            if (const std::uint64_t ch = glow_texture(tex, false, true, chassis_albedo_)) th = ch;
        const std::uint8_t k = std::uint8_t(kind);
        key = nonzero(fnv(&k, 1, key));
        const auto it = materials_.find(key);
        if (it != materials_.end()) return it->second;
        wchar_t albedo[24] = {};
        if (th) std::swprintf(albedo, 24, L"0x%016llX", static_cast<unsigned long long>(th));
        remixapi_MaterialInfoOpaqueEXT opaque = {};
        opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
        opaque.albedoConstant = {1.0f, 1.0f, 1.0f};
        opaque.opacityConstant = 1.0f;
        opaque.roughnessConstant = kind == MatKind::kPaint ? 0.35f : kind == MatKind::kRubber ? 0.85f : kind == MatKind::kFoliage ? 1.0f
                                   : kind == MatKind::kWet ? wet_roughness_ : kind == MatKind::kSea ? sea_roughness_ : kind == MatKind::kChassis ? 0.75f
                                   : kind == MatKind::kOpaque && showroom_on_ && garage_floor(tex) ? showroom_floor_ : 0.7f;   // the garage's polished floor
        opaque.metallicConstant = 0.0f;
        remixapi_MaterialInfoOpaqueClearCoatEXT coat = {};
        coat.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT;
        coat.clearCoatWeight = 1.0f;
        coat.clearCoatRoughness = 0.04f;
        if (kind == MatKind::kPaint && clear_coat_) opaque.pNext = &coat;
        // (car paint, 2026-12-23) metal flakes under a thick lacquer, through the energy-conserving BSDF. The
        // coat's IOR above the base's takes the base's own blurred reflection away, so no grey veil lies on the colour.
        // The picture itself stays the material's key and what glows at night. The panels go dark where they turn away
        // from the light: that is the look chosen over two lighter ones (2026-12-23).
        wchar_t paint_albedo[24] = {}, paint_metallic[24] = {};
        remixapi_MaterialInfoOpenPbrEXT pbr = {};
        if (kind == MatKind::kPaint && open_pbr_ && paint_metal_ > 0.0f && th) {
            const PaintMaps& pm = paint_maps(tex);
            coat.clearCoatRoughness = paint_coat_rough_;
            pbr.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT;
            pbr.bodySize = 104;
            pbr.revision = 1;
            pbr.flags = REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF | REMIXAPI_OPEN_PBR_FLAG_COAT;
            pbr.coatColor = {1.0f, 1.0f, 1.0f};
            pbr.coatIor = paint_coat_ior_;
            if (pm.albedo) {
                std::swprintf(paint_albedo, 24, L"0x%016llX", static_cast<unsigned long long>(pm.albedo));
                std::swprintf(paint_metallic, 24, L"0x%016llX", static_cast<unsigned long long>(pm.metallic));
                opaque.metallicTexture = paint_metallic;
                opaque.roughnessConstant = kPaintMetalRoughness;
                pbr.flags |= REMIXAPI_OPEN_PBR_FLAG_SPECULAR;
                pbr.specularWeight = 1.0f;
                pbr.specularColor = {pm.edge[0], pm.edge[1], pm.edge[2]};
                pbr.specularIor = 1.5f;
            }
            pbr.pNext = opaque.pNext;
            opaque.pNext = &pbr;
        }
        opaque.useDrawCallAlphaState = 1;   // alpha test and blend from each instance's InstanceInfoBlendEXT
        opaque.alphaTestType = 7;           // always (the draw's state decides)
        opaque.alphaReferenceValue = 0;
        remixapi_MaterialInfoTranslucentEXT glass = {};
        glass.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT;
        glass.refractiveIndex = 1.5f;
        // the game's car glass is dark (its FIX blend keeps a little of what lies behind and lays the sky over it): the
        // pane lets through B3_REMIX_GLASS_TINT of the light, in the glass texture's hue. The colour is measured over
        // the pane's own thickness, so it is what one pane transmits.
        glass.transmittanceColor = {glass_tint_, glass_tint_, glass_tint_};
        if (const auto gt = texs_.find(tex); textured && gt != texs_.end()) {
            const auto& m = gt->second.mean_rgb;
            const float lin[3] = {std::pow(m[0] / 255.0f, 2.2f), std::pow(m[1] / 255.0f, 2.2f), std::pow(m[2] / 255.0f, 2.2f)};
            const float mx = std::max({lin[0], lin[1], lin[2]});
            if (mx > 1e-4f) glass.transmittanceColor = {glass_tint_ * lin[0] / mx, glass_tint_ * lin[1] / mx, glass_tint_ * lin[2] / mx};
        }
        glass.thinWallThickness_hasvalue = 1;
        glass.thinWallThickness_value = 0.005f;
        glass.transmittanceMeasurementDistance = glass.thinWallThickness_value;
        if (kind == MatKind::kWater) {
            // the water: its texture's hue at B3_REMIX_WATER of the light per metre (the game draws it at about 0.4 of
            // its texture, by the vertex colours), refracting as water, not thin-walled (the river bed lies under it)
            glass.refractiveIndex = 1.33f;
            glass.thinWallThickness_hasvalue = 0;
            glass.transmittanceMeasurementDistance = 1.0f;
            // the hue halfway to white: light coming up through it (onto the deck's beams) took its full hue (remix-33)
            const float tc[3] = {0.5f + 0.5f * glass.transmittanceColor.x / glass_tint_, 0.5f + 0.5f * glass.transmittanceColor.y / glass_tint_,
                                 0.5f + 0.5f * glass.transmittanceColor.z / glass_tint_};
            glass.transmittanceColor = {water_ * tc[0], water_ * tc[1], water_ * tc[2]};
        }
        // the surface class's reflectance (surface_class, kSurfaces): F0 below the standard 0.04 for rough natural
        // surfaces, which with rtx.opaqueMaterial.grazingFollowsBaseReflectivity also lowers their grazing sky sheen
        // (rtx.hostImport.enableMaterialDielectricSpecular must be on for the runtime to read it)
        remixapi_MaterialInfoDielectricSpecularEXT spec = {};
        spec.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT;
        spec.bodySize = 24;
        spec.revision = 2;
        remixapi_MaterialInfoSpecularOcclusionEXT occ = {};
        occ.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT;
        occ.bodySize = 24;
        occ.revision = 1;
        const Surface& sc = kSurfaces[std::size_t(surface_class(tex, textured, kind))];
        if (f0_scale_ > 0.0f && sc.f0 > 0.0f && kind != MatKind::kSea) {
            const float f = std::clamp(sc.f0 * f0_scale_, 0.001f, 1.0f);
            spec.dielectricSpecular = {f, f, f};
            spec.pNext = opaque.pNext;
            opaque.pNext = &spec;
        }
        if (spec_occ_ && sc.occlusion < 1.0f) {
            occ.occlusionConstant = sc.occlusion;
            occ.strength = 1.0f;
            occ.pNext = opaque.pNext;
            opaque.pNext = &occ;
        }
        remixapi_MaterialInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
        mi.pNext = translucent(kind) ? static_cast<void*>(&glass) : static_cast<void*>(&opaque);
        mi.hash = key;
        mi.albedoTexture = paint_albedo[0] ? paint_albedo : th ? albedo : nullptr;
        // the sea (kSea): water's F0, a wave normal map (sea_normal_texture) that scrolls (MaterialInfoTextureTransformEXT;
        // its instances are ANIMATED_WATER, so the runtime adds a second, slower layer of the same map)
        wchar_t sea_normal[24] = {};
        remixapi_MaterialInfoTextureTransformEXT xf = {};
        remixapi_MaterialInfoDielectricSpecularEXT sea_spec = {};
        if (kind == MatKind::kSea) {
            if (const std::uint64_t nh = sea_normal_texture()) {
                std::swprintf(sea_normal, 24, L"0x%016llX", static_cast<unsigned long long>(nh));
                mi.normalTexture = sea_normal;
                xf.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT;
                xf.textureScrollRate = sea_scroll_;
                xf.textureScrollAngle = 35.0f;
                xf.textureScale_hasvalue = 1;
                xf.textureScale_value = {sea_scale_, sea_scale_};
                xf.pNext = mi.pNext;
                mi.pNext = &xf;
            }
            sea_spec.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT;
            sea_spec.bodySize = 24;
            sea_spec.revision = 2;
            sea_spec.dielectricSpecular = {0.02f, 0.02f, 0.02f};
            sea_spec.pNext = opaque.pNext;
            opaque.pNext = &sea_spec;
        }
        // a lamp (kGlow, kGlowMask): its glowing part emissive (glow_texture), B3_REMIX_GLOW x its colour
        wchar_t emissive[24] = {};
        if ((kind == MatKind::kGlow || kind == MatKind::kGlowMask || kind == MatKind::kSign || kind == MatKind::kSignRain || kind == MatKind::kSignNight) && th) {
            if (const std::uint64_t gh = glow_texture(tex, kind != MatKind::kGlow)) {
                std::swprintf(emissive, 24, L"0x%016llX", static_cast<unsigned long long>(gh));
                mi.emissiveTexture = emissive;
                mi.emissiveIntensity = kind == MatKind::kSign ? sign_glow_ : kind == MatKind::kSignRain ? sign_glow_rain_ : kind == MatKind::kSignNight ? sign_glow_night_
                                     : emis == kNightFixture ? fixture_glow_night_ : emis == kNightGlow ? glow_night_ : glow_;
                mi.emissiveColorConstant = {1.0f, 1.0f, 1.0f};
            }
        }
        // (round 22) a car at night (kPaint, kRubber with kNightCar): its own colour a little emissive,
        // B3_REMIX_NIGHT_CAR_AMBIENT. The game keeps 95 % of a car's daylight ambient (SH) light at night
        // (NightLook::car), so its cars read lit, glossy red under the dark grade; path traced they were maroon.
        // (round 25) Its colour capped at B3_REMIX_NIGHT_CAR_AMBIENT_CAP in linear luminance (ambient_texture): the
        // paint keeps its glow, a white decal or number plate glows no more than the paint (they had halos, remix-93).
        if ((kind == MatKind::kPaint || kind == MatKind::kRubber) && th && emis == kNightCar) {
            const std::uint64_t ah = night_car_ambient_cap_ < 1.0f ? ambient_texture(tex, night_car_ambient_cap_) : 0;
            if (ah) std::swprintf(emissive, 24, L"0x%016llX", static_cast<unsigned long long>(ah));
            mi.emissiveTexture = ah ? emissive : albedo;
            mi.emissiveIntensity = night_car_ambient_;
            mi.emissiveColorConstant = {1.0f, 1.0f, 1.0f};
        }
        // (round 25) a car's lit lamp (kCarLamp + condition << 8 + level: CarParams::lamp_level in 16ths): the lens's own
        // texture glows at B3_REMIX_CAR_LAMP (day), _RAIN or _NIGHT x the level, so the bloom works on the lamp's shape
        if (th && (emis & ~0xFFFull) == kCarLamp) {
            const unsigned cond = unsigned(emis >> 8 & 3u), q = unsigned(emis & 0xFFu);
            mi.emissiveTexture = albedo;
            mi.emissiveIntensity = car_lamp_[std::min(cond, 2u)] * float(q) / 16.0f;
            mi.emissiveColorConstant = {1.0f, 1.0f, 1.0f};
        }
        // the night's windows and shop fronts (kWindow, kShop): their own emissive mask (window_texture)
        if ((kind == MatKind::kWindow || kind == MatKind::kShop) && th && emis) {
            std::swprintf(emissive, 24, L"0x%016llX", static_cast<unsigned long long>(emis));
            mi.emissiveTexture = emissive;
            mi.emissiveIntensity = kind == MatKind::kWindow ? window_glow_ : shop_glow_;
            mi.emissiveColorConstant = {1.0f, 1.0f, 1.0f};
        }
        mi.spriteSheetRow = 1;
        mi.spriteSheetCol = 1;
        mi.filterMode = 1;   // linear
        mi.wrapModeU = 1;    // repeat
        mi.wrapModeV = 1;
        // the asset name (logs, USD captures): the raster's name
        remixapi_AssetKeyEXT ak = {};
        std::string name;
        const auto t = texs_.find(tex);
        if (textured && t != texs_.end() && !t->second.name.empty()) {
            name = "textures/" + t->second.name + kKindSuffix[std::size_t(kind)];
            ak.sType = REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT;
            ak.key = key;
            ak.assetName = name.c_str();
            // at the real tail of the material's chain (the runtime walks it from mi.pNext): before 2026-12-21 the key
            // went onto the clear coat whenever opaque.pNext was set, and with an F0 class or specular occlusion
            // chained (no coat) nothing pointed to it, so a mod's mat_<key> could not match those surfaces
            struct Link { remixapi_StructType sType; void* pNext; };
            Link* tail = static_cast<Link*>(mi.pNext);
            while (tail && tail->pNext) tail = static_cast<Link*>(tail->pNext);
            if (tail) tail->pNext = &ak;
            else mi.pNext = &ak;
        }
        remixapi_MaterialHandle handle = nullptr;
        const remixapi_ErrorCode e = remix_.CreateMaterial(&mi, &handle);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (!mat_fail_logged_++) logf("CreateMaterial failed (error %d)", int(e));
            handle = nullptr;
        }
        materials_[key] = handle;
        if (names_ && handle)
            logf("material 0x%016llX %s%s%s", static_cast<unsigned long long>(key),
                 name.empty() ? (std::string("(no name)") + kKindSuffix[std::size_t(kind)]).c_str() : name.c_str(),
                 sc.f0 > 0.0f && f0_scale_ > 0.0f ? " surface " : "", sc.f0 > 0.0f && f0_scale_ > 0.0f ? sc.label : "");
        return handle;
    }

    // The draw range's vertices, compacted to the ones it uses (colour raw, the damage influences in _pad0), its
    // indices remapped, and its content key; false: the range cannot be read
    bool gather(const DrawItem& it, std::vector<remixapi_HardcodedVertex>& verts, std::vector<std::uint32_t>& idx, std::uint64_t& content) {
        const auto vb = vbs_.find(it.vertices);
        const auto ib = ibs_.find(it.indices);
        if (vb == vbs_.end() || ib == ibs_.end()) return false;
        const auto& V = vb->second;
        const auto& I = ib->second;
        if (std::size_t(it.first_index) + it.index_count > I.size() || it.index_count < 3) return false;
        std::unordered_map<std::uint32_t, std::uint32_t> remap;
        remap.reserve(it.index_count);
        verts.clear();
        idx.clear();
        idx.reserve(it.index_count);
        for (std::uint32_t k = 0; k < it.index_count; ++k) {
            const std::uint32_t v = I[it.first_index + k];
            if (v >= V.size()) return false;
            auto ins = remap.emplace(v, std::uint32_t(verts.size()));
            if (ins.second) {
                const Vertex& s = V[v];
                remixapi_HardcodedVertex d = {};
                std::memcpy(d.position, s.pos, sizeof d.position);
                std::memcpy(d.normal, s.normal, sizeof d.normal);
                std::memcpy(d.texcoord, s.uv, sizeof d.texcoord);
                d.color = s.rgba;
                d._pad0 = std::uint32_t(s.extra[0]) | std::uint32_t(s.extra[1]) << 16;   // part of the identity too
                verts.push_back(d);
            }
            idx.push_back(ins.first->second);
        }
        idx.resize(idx.size() / 3 * 3);
        content = fnv(verts.data(), verts.size() * sizeof(remixapi_HardcodedVertex));
        content = nonzero(fnv(idx.data(), idx.size() * sizeof(std::uint32_t), content));
        return true;
    }

    // The US tracks' waving flags: a cycle of ten pictures (Chgo_Flag, Chgo_Flag2 .. 10) on plain quads
    bool is_flag(const DrawItem& it) const {
        const auto t = texs_.find(it.texture);
        return t != texs_.end() && t->second.name.rfind("Chgo_Flag", 0) == 0;
    }
    // 53 of the 170 flag quads (every one of Silver Lake's, some of the far versions elsewhere) have the picture position 0, 0
    // in all their corners in the game's own files: the whole flag showed the picture's first texel, a plain blue rectangle
    // that changed its shade with each picture. The rule of the 117 others, true for all of them: the highest corner is the
    // picture's top at the pole, the longer edge from there runs along the flag. (89 of the 212 corners without a position are
    // also on another track with one: the same there.)
    static void flag_positions(std::vector<remixapi_HardcodedVertex>& verts) {
        if (verts.empty() || verts.size() % 4) return;
        for (const auto& v : verts)
            if (v.texcoord[0] != 0.0f || v.texcoord[1] != 0.0f) return;
        for (std::size_t q = 0; q < verts.size(); q += 4) {
            remixapi_HardcodedVertex* v = &verts[q];   // a strip of two triangles: corner k is opposite corner 3 - k
            std::size_t top = 0;
            for (std::size_t k = 1; k < 4; ++k) if (v[k].position[1] > v[top].position[1]) top = k;
            const auto length2 = [&](std::size_t k) {
                float d = 0;
                for (int c = 0; c < 3; ++c) d += (v[k].position[c] - v[top].position[c]) * (v[k].position[c] - v[top].position[c]);
                return d;
            };
            std::size_t along = top == 0 || top == 3 ? 1 : 0, down = 3 - along;
            if (length2(down) > length2(along)) std::swap(along, down);
            constexpr float kLeft = 0.004f, kRight = 0.99f, kTop = 0.002f, kBottom = 0.88f;   // (as the other flags of this shape)
            const auto set = [&](std::size_t k, float x, float y) { v[k].texcoord[0] = x; v[k].texcoord[1] = y; };
            set(top, kLeft, kTop);
            set(along, kRight, kTop);
            set(down, kLeft, kBottom);
            set(3 - top, kRight, kBottom);
        }
    }

    // More of the game's meshes with one picture position in all corners: the scaffolds and the posts and backs of the billboards (they showed the
    // picture's see-through corner: nothing), far billboards (all in one dark colour), some walls. The mod's positions.bin (tools/fix_positions.py
    // there) has theirs, mostly those of the same corners in another version of the mesh: 'B3PO', 1, the count, then for each mesh its content key,
    // its corners and a u and v for each
    void load_positions(const std::filesystem::path& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return;
        struct { char magic[4]; std::uint32_t version, count; } head = {};
        if (!f.read(reinterpret_cast<char*>(&head), sizeof head) || std::memcmp(head.magic, "B3PO", 4) != 0 || head.version != 1) {
            logf("positions.bin: not a file of this version, not used");
            return;
        }
        for (std::uint32_t i = 0; i < head.count; ++i) {
            std::uint64_t key = 0;
            std::uint32_t n = 0;
            if (!f.read(reinterpret_cast<char*>(&key), 8) || !f.read(reinterpret_cast<char*>(&n), 4) || n > 65536) break;
            std::vector<std::array<float, 2>> uv(n);
            if (!f.read(reinterpret_cast<char*>(uv.data()), std::streamsize(n * sizeof(uv[0])))) break;
            positions_[key] = std::move(uv);
        }
        logf("picture positions for %zu meshes", positions_.size());
    }

    // The waving flags of the new look (flag_cloth.h): for each flag quad of the draw a sheet of cloth in the same place, moved by the game's
    // clock. Its material is the mod's (cloth.usda, kClothMaterial): one flat picture of the flag, the folds are real. Each flag has a mesh of its
    // own, so the runtime never takes one flag for its neighbour from one frame to the next.
    struct ClothFlag { FlagCloth::Quad quad; float seed = 0; remixapi_MeshHandle mesh = nullptr; };
    static constexpr std::uint64_t kClothMaterial = 0xF1A6C107B0000001ull;
    bool draw_cloth(const DrawItem& it) {
        const std::uint64_t content = content_key(it);
        if (!content) return false;
        const auto ins = cloth_flags_.try_emplace(content);
        std::vector<ClothFlag>& flags = ins.first->second;
        if (ins.second) make_cloth(it, flags);
        if (flags.empty()) return false;
        remixapi_InstanceInfoMaterialOverrideEXT mo = {};
        mo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
        mo.material = cloth_material();
        if (!mo.material) return false;
        for (const ClothFlag& f : flags) {
            FlagCloth::Bone bones[FlagCloth::kBones];
            static_assert(sizeof(FlagCloth::Bone) == sizeof(remixapi_Transform));
            FlagCloth::pose(f.quad, scene_time_, f.seed, bones);
            remixapi_InstanceInfoBoneTransformsEXT bt = {};
            bt.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT;
            bt.boneTransforms_values = reinterpret_cast<const remixapi_Transform*>(bones);
            bt.boneTransforms_count = FlagCloth::kBones;
            mo.pNext = &bt;
            remixapi_InstanceInfo ii = {};
            ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
            ii.pNext = &mo;
            ii.mesh = f.mesh;
            ii.doubleSided = 1;
            for (int k = 0; k < 3; ++k) { ii.transform.matrix[k][k] = 1.0f; ii.transform.matrix[k][3] = f.quad.top[k]; }
            remix_.DrawInstance(&ii);
            ++drawn_;
        }
        return true;
    }
    // the draw's flags, in the world: the highest corner is the cloth's top at the pole, the longer edge from there runs along the flag
    // (flag_positions). A lone triangle is half of a flag the game cut in two: the one with the top corner stands for the whole flag, and the other
    // half (behind whole quads) is left out
    void make_cloth(const DrawItem& it, std::vector<ClothFlag>& flags) {
        std::vector<remixapi_HardcodedVertex> v;
        std::vector<std::uint32_t> idx;
        std::uint64_t content = 0;
        if (!gather(it, v, idx, content)) return;
        const std::size_t whole = v.size() / 4 * 4;
        for (std::size_t q = 0; q < v.size(); q += 4) {
            if (q >= whole && (q || v.size() != 3)) break;
            const std::size_t n = q < whole ? 4 : 3;
            float p[4][3];
            for (std::size_t k = 0; k < n; ++k)
                for (int r = 0; r < 3; ++r)
                    p[k][r] = it.model[r] * v[q + k].position[0] + it.model[4 + r] * v[q + k].position[1] + it.model[8 + r] * v[q + k].position[2] + it.model[12 + r];
            std::size_t top = 0;
            for (std::size_t k = 1; k < n; ++k) if (p[k][1] > p[top][1]) top = k;
            std::size_t along = n == 4 ? (top == 0 || top == 3 ? 1 : 0) : (top + 1) % 3, down = n == 4 ? 3 - along : (top + 2) % 3;
            const auto length2 = [&](std::size_t k) { float d = 0; for (int r = 0; r < 3; ++r) d += (p[k][r] - p[top][r]) * (p[k][r] - p[top][r]); return d; };
            if (length2(down) > length2(along)) std::swap(along, down);
            if (length2(down) < 0.01f) continue;
            ClothFlag f;
            for (int r = 0; r < 3; ++r) { f.quad.top[r] = p[top][r]; f.quad.along[r] = p[along][r] - p[top][r]; f.quad.down[r] = p[down][r] - p[top][r]; }
            const float place = p[top][0] * 0.0713f + p[top][1] * 0.0311f + p[top][2] * 0.0531f;   // (the far version hangs within 0.1 m of the near one: the same movement)
            f.seed = place - std::floor(place);
            const std::uint64_t which = q;
            f.mesh = cloth_mesh(nonzero(fnv(&which, sizeof which, fnv("cloth", 5, content))));
            if (f.mesh) flags.push_back(f);
        }
    }
    remixapi_MeshHandle cloth_mesh(std::uint64_t key) {
        std::vector<FlagCloth::Point> points;
        std::vector<std::uint32_t> idx, bone;
        std::vector<float> weight;
        FlagCloth::sheet(points, idx);
        for (std::size_t t = 0; t + 2 < idx.size(); t += 3) std::swap(idx[t + 1], idx[t + 2]);   // (Remix's front faces are clockwise)
        std::vector<remixapi_HardcodedVertex> v(points.size());
        for (std::size_t i = 0; i < points.size(); ++i) {
            v[i] = {};
            std::memcpy(v[i].position, points[i].pos, sizeof v[i].position);
            std::memcpy(v[i].normal, points[i].normal, sizeof v[i].normal);
            std::memcpy(v[i].texcoord, points[i].uv, sizeof v[i].texcoord);
            v[i].color = 0xFFFFFFFFu;
            weight.insert(weight.end(), points[i].weight, points[i].weight + FlagCloth::kInfluences);
            bone.insert(bone.end(), points[i].bone, points[i].bone + FlagCloth::kInfluences);
        }
        remixapi_MeshInfoSurfaceTriangles surf = {};
        surf.vertices_values = v.data();
        surf.vertices_count = v.size();
        surf.indices_values = idx.data();
        surf.indices_count = idx.size();
        surf.skinning_hasvalue = 1;
        surf.skinning_value.bonesPerVertex = FlagCloth::kInfluences;
        surf.skinning_value.blendWeights_values = weight.data();
        surf.skinning_value.blendWeights_count = std::uint32_t(weight.size());
        surf.skinning_value.blendIndices_values = bone.data();
        surf.skinning_value.blendIndices_count = std::uint32_t(bone.size());
        remixapi_MeshInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
        mi.hash = key;
        mi.surfaces_values = &surf;
        mi.surfaces_count = 1;
        remixapi_MeshHandle h = nullptr;
        const remixapi_ErrorCode e = remix_.CreateMesh(&mi, &h);
        if (e == REMIXAPI_ERROR_CODE_SUCCESS) return h;
        if (!mesh_fail_logged_++) logf("CreateMesh failed (error %d) for a flag", int(e));
        return nullptr;
    }
    remixapi_MaterialHandle cloth_material() {
        const auto known = materials_.find(kClothMaterial);
        if (known != materials_.end()) return known->second;
        remixapi_AssetKeyEXT ak = {};
        ak.sType = REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT;
        ak.key = kClothMaterial;
        ak.assetName = "textures/flag#cloth";
        remixapi_MaterialInfoOpaqueEXT opaque = {};
        opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
        opaque.pNext = &ak;
        opaque.albedoConstant = {0.45f, 0.45f, 0.45f};
        opaque.opacityConstant = 1.0f;
        opaque.roughnessConstant = 0.85f;
        remixapi_MaterialInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
        mi.pNext = &opaque;
        mi.hash = kClothMaterial;
        mi.spriteSheetRow = 1;
        mi.spriteSheetCol = 1;
        mi.filterMode = 1;
        mi.wrapModeU = mi.wrapModeV = 1;
        remixapi_MaterialHandle handle = nullptr;
        const remixapi_ErrorCode e = remix_.CreateMaterial(&mi, &handle);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (!mat_fail_logged_++) logf("CreateMaterial failed (error %d) for the flags", int(e));
            handle = nullptr;
        }
        return materials_[kClothMaterial] = handle;
    }

    // vertex colour: GS units (0x80 = 1.0) as D3DCOLOR (B in the low byte), doubled and clamped, the colour linear
    // (to_linear); the padding cleared
    // GS colours (0x80 = 1) -> Remix's B8G8R8A8. hue_only (the track's prelit colours, B3_REMIX_TINT): the colour scaled
    // so its brightest channel is 1 -- the baked light's tint (the warm sun, the green under trees) stays in the albedo
    // while the path tracer makes the light and shadow itself
    static void finish_vertices(std::vector<remixapi_HardcodedVertex>& verts, bool hue_only = false) {
        for (auto& d : verts) {
            const std::uint32_t c = d.color;
            auto dbl = [](std::uint32_t b) { return std::min<std::uint32_t>(255, b * 2); };
            std::uint32_t R = dbl(c & 0xFF), G = dbl(c >> 8 & 0xFF), B = dbl(c >> 16 & 0xFF);
            const std::uint32_t A = dbl(c >> 24 & 0xFF);
            if (hue_only) {
                const std::uint32_t r = c & 0xFF, g = c >> 8 & 0xFF, b = c >> 16 & 0xFF, m = std::max({r, g, b});
                if (m > 0) { R = r * 255 / m; G = g * 255 / m; B = b * 255 / m; }
                else R = G = B = 255;
            }
            d.color = to_linear(B) | to_linear(G) << 8 | to_linear(R) << 16 | A << 24;
            d._pad0 = 0;
        }
    }

    // A mesh without normals (the track's type-0 materials carry none: the game prelights them) gets smooth ones: each
    // vertex the area-weighted sum of the faces round its position (vertices at the same place welded), facing the
    // side the game's counter-clockwise winding makes the front. Without them Remix shades each triangle flat, and the
    // low mountains and terrain show as hard facets.
    static void smooth_normals(std::vector<remixapi_HardcodedVertex>& verts, const std::vector<std::uint32_t>& idx) {
        for (const auto& v : verts)
            if (v.normal[0] != 0.0f || v.normal[1] != 0.0f || v.normal[2] != 0.0f) return;
        struct Q { std::int32_t x, y, z; bool operator==(const Q& o) const { return x == o.x && y == o.y && z == o.z; } };
        struct QH { std::size_t operator()(const Q& q) const { return std::size_t(fnv(&q, sizeof q)); } };
        std::unordered_map<Q, std::uint32_t, QH> weld;
        std::vector<std::uint32_t> slot(verts.size());
        std::vector<std::array<float, 3>> sum;
        for (std::size_t i = 0; i < verts.size(); ++i) {
            const Q q{std::int32_t(std::lround(verts[i].position[0] * 1000.0f)), std::int32_t(std::lround(verts[i].position[1] * 1000.0f)),
                      std::int32_t(std::lround(verts[i].position[2] * 1000.0f))};
            const auto ins = weld.emplace(q, std::uint32_t(sum.size()));
            if (ins.second) sum.push_back({0.0f, 0.0f, 0.0f});
            slot[i] = ins.first->second;
        }
        for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
            const float* a = verts[idx[t]].position;
            const float* b = verts[idx[t + 1]].position;
            const float* c = verts[idx[t + 2]].position;
            const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            for (int k = 0; k < 3; ++k)
                for (int a2 = 0; a2 < 3; ++a2) sum[slot[idx[t + std::size_t(k)]]][std::size_t(a2)] += n[a2];
        }
        for (std::size_t i = 0; i < verts.size(); ++i) {
            const auto& n = sum[slot[i]];
            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (l > 0.0f)
                for (int a2 = 0; a2 < 3; ++a2) verts[i].normal[a2] = n[std::size_t(a2)] / l;
        }
    }

    // Foliage (tree cards, bushes): every triangle gets vertices of its own, their normal "up" laid into the card's
    // plane (the face normal turned upward when the card lies flat). Remix turns each vertex normal to the side the
    // ray hits, and a normal in the card's plane is the same from both sides, so every card is lit like a crown lit
    // from above, as the game's prelit trees are. With the cards' own normals each card is one flat shade, light on
    // one side and dark on the other, and a tree near the camera shows as dark straight-edged planes.
    static void foliage_normals(std::vector<remixapi_HardcodedVertex>& verts, std::vector<std::uint32_t>& idx) {
        std::vector<remixapi_HardcodedVertex> out;
        out.reserve(idx.size());
        for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
            const float* a = verts[idx[t]].position;
            const float* b = verts[idx[t + 1]].position;
            const float* c = verts[idx[t + 2]].position;
            const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            float u[3] = {0.0f, 1.0f, 0.0f};
            if (l > 0.0f) {
                for (float& x : n) x /= l;
                const float d = n[1];
                float p[3] = {-d * n[0], 1.0f - d * n[1], -d * n[2]};
                const float pl = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                if (pl > 0.3f) { for (int k = 0; k < 3; ++k) u[k] = p[k] / pl; }
                else { const float s2 = d < 0.0f ? -1.0f : 1.0f; for (int k = 0; k < 3; ++k) u[k] = n[k] * s2; }
            }
            for (int k = 0; k < 3; ++k) {
                remixapi_HardcodedVertex v = verts[idx[t + std::size_t(k)]];
                std::memcpy(v.normal, u, sizeof u);
                out.push_back(v);
            }
        }
        verts.swap(out);
        idx.resize(verts.size());
        for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = std::uint32_t(i);
    }

    remixapi_MeshHandle create_mesh(std::uint64_t key, const std::vector<remixapi_HardcodedVertex>& verts, const std::vector<std::uint32_t>& idx,
                                    remixapi_MaterialHandle mat, bool refresh) {
        remixapi_MeshInfoSurfaceTriangles surf = {};
        surf.vertices_values = verts.data();
        surf.vertices_count = verts.size();
        surf.indices_values = idx.data();
        surf.indices_count = idx.size();
        surf.material = mat;
        remixapi_MeshInfoRefreshGeometryEXT rg = {};
        rg.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT;
        remixapi_MeshInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
        mi.pNext = refresh ? &rg : nullptr;
        mi.hash = key;
        mi.surfaces_values = &surf;
        mi.surfaces_count = 1;
        remixapi_MeshHandle handle = nullptr;
        const remixapi_ErrorCode e = remix_.CreateMesh(&mi, &handle);
        if (e != REMIXAPI_ERROR_CODE_SUCCESS) {
            if (!mesh_fail_logged_++) logf("CreateMesh failed (error %d), %zu vertices", int(e), verts.size());
            return nullptr;
        }
        return handle;
    }

    // The draw range's Remix mesh, keyed by its content (and its material when instances cannot override it)
    remixapi_MeshHandle mesh(const DrawItem& it, remixapi_MaterialHandle mat, std::uint64_t mat_key, std::uint64_t* content_out = nullptr,
                             bool leaf = false) {
        RangeKey rk{it.vertices, it.indices, it.first_index, it.index_count};
        std::uint64_t content = 0;
        const auto r = ranges_.find(rk);
        if (r != ranges_.end()) content = r->second;
        std::vector<remixapi_HardcodedVertex> verts;
        std::vector<std::uint32_t> idx;
        if (!content) {
            if (!gather(it, verts, idx, content)) return nullptr;
            ranges_[rk] = content;
        }
        if (content_out) *content_out = content;
        std::uint64_t key = material_override_ ? content : nonzero(fnv(&mat_key, sizeof mat_key, content));
        // a single-sided draw (draw_item) goes in with its triangles' winding reversed: the game's front faces are
        // counter-clockwise in a right-handed view, Remix's the other way (its own key: the same range drawn two-sided
        // keeps the plain mesh)
        const bool flip = one_sided_ && it.cull;
        if (flip) key = nonzero(fnv("ccw", 3, key));
        // the mesh hash a mod names stays the game geometry's: foliage normals (leaf) change only the cache key
        const std::uint64_t hash = key;
        if (leaf) key = nonzero(fnv("leaf", 4, key));
        auto m = meshes_.find(key);
        if (m != meshes_.end()) return m->second.handle;
        if (verts.empty() && !gather(it, verts, idx, content)) return nullptr;
        if (is_flag(it)) flag_positions(verts);   // (after the content key: the mesh keeps the name a mod knows it by)
        else if (const auto p = positions_.find(content); p != positions_.end() && p->second.size() == verts.size())
            for (std::size_t k = 0; k < verts.size(); ++k) std::memcpy(verts[k].texcoord, p->second[k].data(), sizeof verts[k].texcoord);
        if (in_showroom_ && garage_lines(it.texture)) paint_on_floor(verts, idx);
        if (leaf) foliage_normals(verts, idx);
        else if (smooth_) smooth_normals(verts, idx);
        if (flip)
            for (std::size_t t = 0; t + 2 < idx.size(); t += 3) std::swap(idx[t + 1], idx[t + 2]);
        finish_vertices(verts, tint_ && it.shading == Shading::kTrack);
        MeshEntry me;
        me.handle = create_mesh(hash, verts, idx, mat, false);
        me.failed = !me.handle;
        meshes_[key] = me;
        if (names_ && me.handle) {
            const auto t = texs_.find(it.texture);
            const char* raster = t != texs_.end() && !t->second.name.empty() ? t->second.name.c_str() : "(no name)";
            logf("mesh 0x%016llX %zuv %zut %s%s%s", static_cast<unsigned long long>(hash), verts.size(), idx.size() / 3, raster,
                 flip ? " ccw" : "", leaf ? " leaf" : "");
        }
        return me.handle;
    }

    // B3_REMIX_MOVING=<file>: every car part and placed object sent, once a frame: time (us), frame, c / o, its geometry's key, its place
    // and the first axis of its matrix (to find what stands still or jumps while it should move)
    void moving_line(const DrawItem& it, bool car) {
        const float* m = it.model;
        std::fprintf(moving_log_, "%llu\t%llu\t%c\t%016llX\t%.5f\t%.5f\t%.5f\t%.5f\t%.5f\t%.5f\n",
                     static_cast<unsigned long long>(SDL_GetTicksNS() / 1000), static_cast<unsigned long long>(frames_), car ? 'c' : 'o',
                     static_cast<unsigned long long>(content_key(it)), double(m[12]), double(m[13]), double(m[14]), double(m[0]), double(m[1]), double(m[2]));
    }
    // The draw range's content key (mesh())
    std::uint64_t content_key(const DrawItem& it) {
        const RangeKey rk{it.vertices, it.indices, it.first_index, it.index_count};
        if (const auto r = ranges_.find(rk); r != ranges_.end()) return r->second;
        std::vector<remixapi_HardcodedVertex> verts;
        std::vector<std::uint32_t> idx;
        std::uint64_t content = 0;
        if (gather(it, verts, idx, content)) ranges_[rk] = content;
        return content;
    }
    // The player's own paint of a car's draw (CAR PAINT). False: none, or its paint map is not there
    bool own_paint(const CarParams& c, OwnPaint& p) {
        const auto m = texs_.find(c.paint_mask);
        if (!c.paint_mode || m == texs_.end() || m->second.w <= 0 || m->second.h <= 0) return false;
        const TexEntry& t = m->second;
        const std::size_t n = std::size_t(t.w) * std::size_t(t.h) * 4;
        if (t.pixels.size() < n) return false;
        auto& kept = paint_masks_[t.hash];
        if (!kept) kept = std::make_shared<const std::vector<std::uint8_t>>(t.pixels.begin(), t.pixels.begin() + std::ptrdiff_t(n));
        p.mask = kept;
        p.mask_w = t.w;
        p.mask_h = t.h;
        p.mode = c.paint_mode;
        for (int k = 0; k < 3; ++k) {   // (texel units: the game's white is 120 of 255, b3asset::kCustomWhite)
            p.main[k] = std::min(1.0f, c.paint[k] * 255.0f / 120.0f);
            p.second[k] = std::min(1.0f, c.paint2[k] * 255.0f / 120.0f);
            p.decal[k] = std::min(1.0f, c.paint3[k] * 255.0f / 120.0f);
            p.rim[k] = std::min(1.0f, c.paint4[k] * 255.0f / 120.0f);
        }
        return true;
    }
    // The game's own picture of a car in the player's paint, as car.frag mixes it, for the original cars. While a colour is dragged
    // a new one is made at most four times a second
    TextureId painted_picture(TextureId tex, const CarParams& c, const OwnPaint& p) {
        const auto src = texs_.find(tex);
        if (src == texs_.end() || src->second.pixels.size() < std::size_t(src->second.w) * std::size_t(src->second.h) * 4 || p.mask_w != src->second.w || p.mask_h != src->second.h) return tex;
        const TexEntry& s = src->second;
        const int mode = c.paint_mode & (c.wheel ? ~0 : ~32);
        std::uint64_t key = fnv(&mode, sizeof mode, s.hash);
        for (const float* f : {c.paint, c.paint2, c.paint3, c.paint4}) key = nonzero(fnv(f, 3 * sizeof(float), key));
        if (const auto known = painted_.find(key); known != painted_.end()) return known->second;
        const auto now = std::chrono::steady_clock::now();
        auto& last = painted_last_[s.hash];
        if (last.first && now - last.second < std::chrono::milliseconds(250)) return last.first;
        TexEntry t;
        t.w = s.w;
        t.h = s.h;
        t.levels = 1;
        t.name = s.name;
        t.hash = key;
        t.mean_a = s.mean_a;
        t.cut_share = s.cut_share;
        std::memcpy(t.mean_rgb, s.mean_rgb, sizeof t.mean_rgb);
        t.pixels.assign(s.pixels.begin(), s.pixels.begin() + std::ptrdiff_t(std::size_t(s.w) * std::size_t(s.h) * 4));
        const float ref = std::max(c.paint_ref, 1.0f / 255.0f);
        for (std::size_t i = 0; i < t.pixels.size(); i += 4) {
            const std::uint8_t* q = &(*p.mask)[i];
            const float mr = q[0] / 255.0f, mg = q[1] / 255.0f, sign = std::min((q[1] + q[2]) / 255.0f, 1.0f), under = 2.0f * q[3] / 255.0f;
            const float top = std::max({t.pixels[i], t.pixels[i + 1], t.pixels[i + 2]}) / 255.0f, shade = top / ref, bright = std::clamp((top - 0.22f) / 0.16f, 0.0f, 1.0f);
            for (std::size_t k = 0; k < 3; ++k) {
                float v = t.pixels[i + k] / 255.0f;
                if (mode & 1) { v += (c.paint[k] * shade - v) * mr; v += (c.paint2[k] * shade - v) * mg; }
                if (mode & 2) v += (c.paint[k] * under - v) * sign;
                else if (mode & 16) v += (c.paint3[k] * shade - v) * sign;
                if (mode & 32) v += (c.paint4[k] * top * 255.0f / 120.0f - v) * bright * bright * (3.0f - 2.0f * bright);
                t.pixels[i + k] = std::uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
        generate_mips(t);
        const TextureId id = next_painted_++;
        texs_[id] = std::move(t);
        painted_[key] = id;
        last = {id, now};
        return id;
    }
    bool draw_new_car(const DrawItem& it, bool textured) {
        const std::uint64_t content = content_key(it);
        if (!content || !cars_.known(content)) return false;
        const CarParams& c = it.car();
        RemixCars::Draw d;
        d.content = content;
        if (const auto t = texs_.find(it.texture); textured && t != texs_.end()) d.picture = t->second.hash;
        d.model = it.model;
        if (damage_ && c.zones > 0 && !zones_identity(c)) { d.zones = c.zone; d.zone_count = c.zones; }
        const unsigned cond = night_ ? 2u : rain_ ? 1u : 0u;
        if (c.lamp && !c.glass && c.lamp_level > 0.0f && car_lamp_[cond] > 0.0f) {
            d.lamp = car_lamp_[cond] * std::min(c.lamp_level, 1.0f);
            std::array<float, 6> wb;
            if (world_box(it, wb)) lamp_boxes_.push_back(wb);
            ++lenses_;
        }
        OwnPaint own;
        if (textured && c.paint_mode && own_paint(c, own)) d.own = &own;
        d.own_paint = textured && !(d.own && cars_.known_colour(d.picture)) ? material(d.own ? painted_picture(it.texture, c, own) : it.texture, true, MatKind::kPaint) : nullptr;
        d.new_bsdf = open_pbr_;
        if (!cars_.draw(remix_, d)) return false;
        ++drawn_cars_;
        return true;
    }

    // Car damage (car.vert): position' = sum of the two influences' zone matrices x their share + the rest x position, in
    // the part's space, on the CPU. Each damaged car part keeps one mesh of its own (keyed by its content and its place
    // among this frame's damaged draws of that content, so a car keeps its key while its damage grows), refreshed in
    // place (MeshInfoRefreshGeometryEXT) when its zone matrices change. Undamaged parts (every zone the identity) use the
    // shared mesh.
    static bool zones_identity(const CarParams& c) {
        for (int z = 0; z < c.zones && z < 8; ++z)
            for (int k = 0; k < 16; ++k) {
                const float id = (k % 5 == 0) ? 1.0f : 0.0f;
                if (std::fabs(c.zone[z][k] - id) > 1e-4f) return false;
            }
        return true;
    }
    remixapi_MeshHandle damaged_mesh(const DrawItem& it, remixapi_MaterialHandle mat, std::uint64_t mat_key) {
        const CarParams& c = it.car();
        std::uint64_t content = 0;
        if (!mesh(it, mat, mat_key, &content)) return nullptr;
        const int slot = damaged_seen_[content]++;
        std::uint64_t key = fnv(&content, sizeof content, 0x6a09e667f3bcc909ull);
        key = nonzero(fnv(&slot, sizeof slot, key));
        if (!material_override_) key = nonzero(fnv(&mat_key, sizeof mat_key, key));
        const std::uint64_t pose = fnv(c.zone, sizeof c.zone, fnv(&c.zones, sizeof c.zones));
        auto d = damaged_.find(key);
        if (d != damaged_.end() && d->second.pose == pose) return d->second.handle;
        std::vector<remixapi_HardcodedVertex> verts;
        std::vector<std::uint32_t> idx;
        if (!gather(it, verts, idx, content)) return nullptr;
        auto share = [&](std::uint32_t u, float m[16]) {
            std::memset(m, 0, 16 * sizeof(float));
            const int k = int((974u + u) & 1023u) - 974;
            if (k < 0 || (k & 3) != 0 || k / 4 >= c.zones || k / 4 >= 8) return;
            const float f = float(u) / 65535.0f;
            for (int i = 0; i < 16; ++i) m[i] = c.zone[k / 4][i] * f;
        };
        for (auto& v : verts) {
            const std::uint32_t ua = v._pad0 & 0xFFFF, ub = v._pad0 >> 16;
            float za[16], zb[16];
            share(ua, za);
            share(ub, zb);
            const float rest = 1.0f - float(ua) / 65535.0f - float(ub) / 65535.0f;
            float p[3], n[3];
            for (int r = 0; r < 3; ++r) {
                p[r] = rest * v.position[r];
                n[r] = rest * v.normal[r];
                for (int k = 0; k < 3; ++k) {
                    const float zk = za[k * 4 + r] + zb[k * 4 + r];   // column-major: column k, row r
                    p[r] += zk * v.position[k];
                    n[r] += zk * v.normal[k];
                }
                p[r] += za[12 + r] + zb[12 + r];
            }
            std::memcpy(v.position, p, sizeof p);
            std::memcpy(v.normal, n, sizeof n);
        }
        finish_vertices(verts);
        const bool known = d != damaged_.end();
        remixapi_MeshHandle h = create_mesh(key, verts, idx, mat, known);
        if (!h) return nullptr;
        DamagedEntry& e = damaged_[key];
        e.handle = h;
        e.pose = pose;
        return h;
    }

    // The camera from the frame's view-projection (column-major, reverse-Z, GL clip with +y up). Its rows hold the axes as they
    // are: w = fwd . (p - eye), y = up . (p - eye) / tan_y, x = right . (p - eye) / tan_x, depth's constant the near distance.
    // Not by unprojecting points of the near plane: they lie centimetres apart, far from the world's zero point, and single
    // precision then moved the view by pixels and the field of view by tenths of a percent, differently in every frame.
    bool camera(const FrameParams& fp, int width, int height) {
        const float* m = fp.view_proj;
        double f[3] = {m[3], m[7], m[11]}, u[3] = {m[1], m[5], m[9]}, r[3] = {m[0], m[4], m[8]};
        auto dot = [](const double x[3], const double y[3]) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
        const double lf = std::sqrt(dot(f, f));
        if (!(lf > 0)) return false;
        for (double& v : f) v /= lf;
        const double cu = dot(u, f), cr = dot(r, f);   // (a picture moved off the centre: not a part of the axes)
        for (int k = 0; k < 3; ++k) { u[k] -= cu * f[k]; r[k] -= cr * f[k]; }
        const double lu = std::sqrt(dot(u, u)), lr = std::sqrt(dot(r, r));
        if (!(lu > 0) || !(lr > 0)) return false;
        for (int k = 0; k < 3; ++k) { u[k] /= lu; r[k] /= lr; }
        const float tan_y = float(lf / lu), tan_x = float(lf / lr);
        const float znear = float(std::fabs(double(m[14])) / lf);
        // the eye: from the rows' constants; the frame's own where it is the same place (it is exact)
        const double ef = -double(m[15]) / lf, eu = (-double(m[13]) - cu * ef) / lu, er = (-double(m[12]) - cr * ef) / lr;
        float fwd[3], up[3], right[3], eye[3];
        bool own_eye = true;
        for (int k = 0; k < 3; ++k) {
            fwd[k] = float(f[k]);
            up[k] = float(u[k]);
            right[k] = float(r[k]);
            eye[k] = float(ef * f[k] + eu * u[k] + er * r[k]);
            own_eye = own_eye && std::fabs(eye[k] - fp.eye[k]) < 0.05f;
        }
        if (own_eye) std::memcpy(eye, fp.eye, sizeof eye);
        auto sub = [](const float a[3], const float b[3], float o[3]) { for (int k = 0; k < 3; ++k) o[k] = a[k] - b[k]; };
        auto len = [](const float a[3]) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); };
        // right-handed check: fwd x up should be the screen's right (MIRROR MODE turns it round)
        const float cx[3] = {fwd[1] * up[2] - fwd[2] * up[1], fwd[2] * up[0] - fwd[0] * up[2], fwd[0] * up[1] - fwd[1] * up[0]};
        const bool mirrored = cx[0] * right[0] + cx[1] * right[1] + cx[2] * right[2] < 0;
        if (mirrored && !mirror_logged_) { mirror_logged_ = true; logf("the view is mirrored (MIRROR MODE): drawn unmirrored"); }
        float view[16];
        mat4_look(eye, fwd, up, view);
        {   // for the effects (b3_rain, b3_stars): Remix's screen right is fwd x up (the view mat4_look builds), mirrored or not
            const float lc = len(cx);
            for (int k = 0; k < 3; ++k) {
                cam_eye_[k] = eye[k];
                cam_fwd_[k] = fwd[k];
                cam_up_[k] = up[k];
                cam_right_[k] = lc > 0 ? cx[k] / lc : right[k];
            }
            cam_tan_[0] = tan_x;
            cam_tan_[1] = tan_y;
            cam_valid_ = true;
        }
        const float zf = fp.line_far > znear * 2 ? fp.line_far : 10000.0f;
        const float zn = std::max(znear, 0.01f);
        float proj[16] = {};
        proj[0] = 1.0f / tan_x;
        proj[5] = 1.0f / tan_y;
        proj[10] = zf / (zn - zf);
        proj[11] = -1.0f;
        proj[14] = zn * zf / (zn - zf);
        remixapi_CameraInfo ci = {};
        ci.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
        ci.type = REMIXAPI_CAMERA_TYPE_WORLD;
        std::memcpy(ci.view, view, sizeof view);
        std::memcpy(ci.projection, proj, sizeof proj);
        // a camera cut: the eye jumped (a new camera, a replay cut) -- the history restarts
        remixapi_CameraInfoFrameEventsEXT ev = {};
        ev.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT;
        float moved[3];
        sub(eye, last_eye_, moved);
        if (have_eye_ && (len(moved) > cut_distance_ || fwd[0] * last_fwd_[0] + fwd[1] * last_fwd_[1] + fwd[2] * last_fwd_[2] < 0.7f)) {
            ev.flags = REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT;
            ci.pNext = &ev;
        }
        std::memcpy(last_eye_, eye, sizeof eye);
        std::memcpy(last_fwd_, fwd, sizeof fwd);
        have_eye_ = true;
        remix_.SetupCamera(&ci);
        if (!camera_logged_) {
            camera_logged_ = true;
            logf("camera: eye %.2f %.2f %.2f fwd %.3f %.3f %.3f fovy %.1f aspect %.3f near %.3f far %.0f (output %dx%d)", double(eye[0]),
                 double(eye[1]), double(eye[2]), double(fwd[0]), double(fwd[1]), double(fwd[2]), double(2 * std::atan(tan_y) * 57.29578f),
                 double(tan_x / tan_y), double(zn), double(zf), width, height);
        }
        return true;
    }

    // Remix options as text, "rtx.a = v; rtx.b = v" or one per line; a line that starts with # is only logged (tests)
    void send_config(const std::string& text) {
        auto trim = [](std::string t) {
            while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
            while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
            return t;
        };
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t end = std::min(text.find_first_of(";\n", at), text.size());
            const std::string item = trim(text.substr(at, end - at));
            at = end + 1;
            const std::size_t eq = item.find('=');
            if (!item.empty() && item.front() == '#') logf("config: %s", item.c_str());
            else if (eq != std::string::npos) {
                const std::string k = trim(item.substr(0, eq)), v = trim(item.substr(eq + 1));
                // the switches of our own: standing draws registered once (1) or sent every frame (0); the remodelled cars, their joined
                // parts and the flags' cloth on or off
                if (k == "b3.retained" || k == "b3.cars" || k == "b3.joined" || k == "b3.cloth") {
                    const bool on = v != "0";
                    if (k == "b3.retained") retained_ = on;
                    else if (k == "b3.cars") new_cars_ = on;
                    else if (k == "b3.joined") cars_.set_join(on);
                    else cloth_on_ = on;
                    logf("config: %s = %s", k.c_str(), v.c_str());
                    continue;
                }
                const remixapi_ErrorCode r = remix_.SetConfigVariable(k.c_str(), v.c_str());
                logf("config: %s = %s%s", k.c_str(), v.c_str(), r == REMIXAPI_ERROR_CODE_SUCCESS ? "" : " REFUSED");
            }
        }
    }

    // B3_REMIX_LIVE=<file> (tests): read twice a second; when its text changes the options in it are sent, so many looks can be
    // compared in one run on the same standing picture (photo mode)
    void live_config() {
        if (live_path_.empty() || !remix_.SetConfigVariable) return;
        const std::uint64_t now = SDL_GetTicks();
        if (now < live_next_) return;
        live_next_ = now + 500;
        std::string text;
        if (std::FILE* f = std::fopen(live_path_.c_str(), "rb")) {
            char buf[4096];
            for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
            std::fclose(f);
        }
        // (a file still being written: only one that ends with a whole line counts)
        if (text.empty() || text.back() != '\n' || text == live_text_) return;
        live_text_ = text;
        send_config(text);
        logf("live options sent at %s", local_time().c_str());
    }

    // The route's light from its ENVIRO data. The sunlight's colour on the ground (rtx.atmosphere.sunGroundColor) is
    // the ENVIRO sun colour (FrameParams::key_light: the sun blob's) at luminance 1, so a warm route's sun is warm and
    // the sky keeps its physical light. The game's full-screen specular colour (FrameParams::specular, ENVIRO's
    // specular colour x its scale: the warm sheen the game lays over its frame) becomes the tone mapper's game grade
    // tint (__grade.tint, documentation/RemixGradeAPI.md in Remix Plus; rtx.tonemap.gameGrade must be on), its
    // amount the colour's luminance x B3_REMIX_TINT_STRENGTH (0.3), up to 0.5. Both are set when they change (B3_REMIX_ROUTE_LIGHT=0: neither).
    void sun_light(const FrameParams& fp) {
        if (!config_sent_ && remix_.SetConfigVariable) {
            config_sent_ = true;
            send_config(config_set_);   // B3_REMIX_SET (tests), sent once
        }
        live_config();
        if (!route_light_) return;
        auto luma = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
        char buf[96];
        float g[3] = {0, 0, 0};
        // (the hue decoded to linear first: gs_hue_to_linear; the test on the game's own level as before)
        float kc[3];
        gs_hue_to_linear(fp.key_light.colour, kc);
        const float lk = luma(fp.key_light.colour), lkl = luma(kc);
        if (!fp.key_light.night && lk > 0.02f && lkl > 1e-6f)
            for (int k = 0; k < 3; ++k) g[k] = std::clamp(kc[k] / lkl, 0.0f, 16.0f);
        float d = 0;
        for (int k = 0; k < 3; ++k) d = std::max(d, std::fabs(g[k] - sun_ground_[k]));
        // in the rain the game has no key light (its colour 0): 0 0 0, the physical sun, which the rain's weather preset
        // (B3Rain.conf) dims. Before 2026-12-21 the rain kept the colour last sent, so it depended on the race before
        // (a fresh start straight into rain sent nothing: the physical sun, as every rain run so far)
        if (rain_) g[0] = g[1] = g[2] = 0.0f;
        d = 0;
        for (int k = 0; k < 3; ++k) d = std::max(d, std::fabs(g[k] - sun_ground_[k]));
        if (d > 0.01f && remix_.SetConfigVariable) {
            std::snprintf(buf, sizeof buf, "%.3f, %.3f, %.3f", double(g[0]), double(g[1]), double(g[2]));
            remix_.SetConfigVariable("rtx.atmosphere.sunGroundColor", buf);
            std::memcpy(sun_ground_, g, sizeof g);
            logf("route light: sun colour %.3f %.3f %.3f -> sunGroundColor %s", double(fp.key_light.colour[0]), double(fp.key_light.colour[1]),
                 double(fp.key_light.colour[2]), buf);
        }
        float t[4] = {1, 1, 1, 0};
        // the rain's overcast grade (View::rain_frame): its desaturation (FrameParams::Night::sat by day), kept in the
        // saturation sent with the tint
        const float rain_sat = rain_ && fp.night.on && !fp.night.lit ? std::clamp(fp.night.sat, 0.0f, 1.0f) : 1.0f;
        // (the hue decoded to linear: gs_hue_to_linear; the amount from the game's own level, as before)
        const float ls = luma(fp.specular);
        float sl[3];
        gs_hue_to_linear(fp.specular, sl);
        if (ls > 0.005f && luma(sl) > 1e-6f) {
            for (int k = 0; k < 3; ++k) t[k] = std::clamp(sl[k] / luma(sl), 0.0f, 4.0f);
            t[3] = std::clamp(ls * tint_strength_, 0.0f, 0.5f);
        }
        // At night the game grades its world: desaturated to night.sat (0.42) and x night.world (0.31 0.36 0.55, a deep
        // blue), the lamps' pools added after. Here the tonemapper's tint in the world's hue (night.world at luminance 1)
        // by B3_REMIX_NIGHT_TINT: a tint of amount a keeps 1 - a of the colour's saturation and moves the rest to the
        // hue, so at 1 - sat it matches the game's grade on the moonlit world. (Remix grades the lamps' light too, which
        // the game does not: below 1 - sat, the lamps keep some warmth. The facades stayed mint green at any moon hue,
        // remix-64..69: their texture is mint green and the game's grade, not its moonlight, turns them blue.)
        if (night_) {
            float wl[3];
            gs_hue_to_linear(fp.night.world, wl);   // (decoded: the game multiplies its display picture)
            const float lw = luma(wl);
            if (lw > 1e-6f) {
                for (int k = 0; k < 3; ++k) t[k] = std::clamp(wl[k] / lw, 0.0f, 4.0f);
                t[3] = night_tint_;
            }
        }
        d = 0;
        for (int k = 0; k < 4; ++k) d = std::max(d, std::fabs(t[k] - grade_tint_[k]));
        d = std::max(d, std::fabs(rain_sat - grade_rain_sat_));
        if (d > 0.01f && remix_.SetGameValue) {
            std::snprintf(buf, sizeof buf, "%.3f %.3f %.3f %.3f", double(t[0]), double(t[1]), double(t[2]), double(t[3]));
            remix_.SetGameValue("__grade.tint", buf);
            // the tint pulls each colour toward its luminance x the tint by its amount, which takes that share of the
            // colour's own saturation away: __grade.saturation gives it back, so the route warms without fading
            char sat[32];
            // (no compensation for the saturation the tint takes: the game's own sheen desaturates as it warms, and
            // 1 / (1 - amount) on top of the preset's 1.1 left the sunlit grass lime, saturation 37 against 32: remix-36)
            std::snprintf(sat, sizeof sat, "%.3f", double(rain_sat));
            grade_rain_sat_ = rain_sat;
            remix_.SetGameValue("__grade.saturation", sat);
            std::memcpy(grade_tint_, t, sizeof t);
            logf("route light: specular %.3f %.3f %.3f -> __grade.tint %s, __grade.saturation %s", double(fp.specular[0]), double(fp.specular[1]),
                 double(fp.specular[2]), buf, sat);
        }
        // (round 20) the night's brightness through the grade (B3_REMIX_NIGHT_BRIGHTNESS, a linear gain): the shared
        // rtx.conf's night exposure bias (compensationNightStops) also reaches the overcast rain (remix-82: -4 there
        // took the rain frames ~0.75 stop under remix-78), this only the night race
        const float bright = night_ ? night_brightness_ : 1.0f;
        if (std::fabs(bright - grade_brightness_) > 1e-3f && remix_.SetGameValue) {
            char b[32];
            std::snprintf(b, sizeof b, "%.3f", double(bright));
            remix_.SetGameValue("__grade.brightness", b);
            grade_brightness_ = bright;
            logf("night: __grade.brightness %s", b);
        }
    }

    // The sun: Remix's sky (rtx.skyMode 1) at the game's sun direction (FrameParams::key_light, the ENVIRO sun by day)
    void sun(const FrameParams& fp) {
        if (!sun_ || !remix_.SetConfigVariable) return;
        night_sky(fp);
        if (night_) { sun_light(fp); return; }
        const float* d = fp.key_light.dir;
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (!(l > 0)) return;
        const float elev = std::asin(std::clamp(d[1] / l, -1.0f, 1.0f)) * 57.29578f;
        float rot = sun_rot_sign_ * std::atan2(d[0], d[2]) * 57.29578f + sun_rot_offset_;
        rot = std::fmod(rot + 720.0f, 360.0f);
        char buf[32];
        if (std::fabs(elev - sun_elev_) >= 0.25f) {
            std::snprintf(buf, sizeof buf, "%.2f", double(elev));
            remix_.SetConfigVariable("rtx.atmosphere.sunElevation", buf);
            sun_elev_ = elev;
        }
        if (std::fabs(rot - sun_rot_) >= 0.25f) {
            std::snprintf(buf, sizeof buf, "%.2f", double(rot));
            remix_.SetConfigVariable("rtx.atmosphere.sunRotation", buf);
            sun_rot_ = rot;
        }
        sun_light(fp);
        if (!sun_logged_) {
            sun_logged_ = true;
            logf("sun: to-sun %.3f %.3f %.3f -> elevation %.1f, rotation %.1f; colour %.3f %.3f %.3f", double(d[0] / l), double(d[1] / l), double(d[2] / l), double(elev),
                 double(rot), double(fp.key_light.colour[0]), double(fp.key_light.colour[1]), double(fp.key_light.colour[2]));
        }
    }

    // The night race (FrameParams::Night on and lit, remaster-features §17): the game's key light is then its moonlight,
    // from high up, and Remix kept the day sun there (remix-52-eunight: a sunny day sky over the night race). At night
    // NUMOS gets its night: the sun below the horizon opposite the game's moon (so the moon is full), the real moon off
    // and moon 0 where the game's is (FrameParams::Night::moon_dir), and the night's gains (B3_REMIX_NIGHT_MOONLIGHT etc.,
    // stops: the game's night is a bright, moonlit stylised one). Back by day: the real moon, the gains 0.
    void night_sky(const FrameParams& fp) {
        if (night_ == night_sky_sent_) {
            if (!night_) return;
        } else {
            night_sky_sent_ = night_;
            char b[32];
            auto setf = [&](const char* k, float v) { std::snprintf(b, sizeof b, "%.2f", double(v)); remix_.SetConfigVariable(k, b); };
            remix_.SetConfigVariable("rtx.atmosphere.realMoonEnabled", night_ ? "False" : "True");
            remix_.SetConfigVariable("rtx.atmosphere.moon0.enabled", night_ ? "True" : "False");
            // the glow of lamps in the air: by day it cannot be seen, and a town's 200 lamps cost up to 16 ms a frame for it (every
            // lamp reached every part of the screen); at night with a tenth of the reach (rtx.conf's
            // aerialPerspectiveLocalLightCutoff). Off by day is rtx.conf's.
            remix_.SetConfigVariable("rtx.atmosphere.aerialPerspectiveLocalLights", night_ ? "True" : "False");
            // (round 14) moon 0 full by its own phase (0.5), not by the true sun: the sun straight opposite put the moon
            // in the Earth's shadow -- NUMOS eclipses a moon that follows the true sun -- so remix-54..59 had no
            // moonlight at all, the night lit by the stars, the airglow and the lamps (grey, its hue deaf to moon0.color)
            remix_.SetConfigVariable("rtx.atmosphere.moon0.phase", night_ ? "0.5" : "-1");
            setf("rtx.atmosphere.nightGainStops", night_ ? night_gain_[0] : 0.0f);
            setf("rtx.atmosphere.moonlightGainStops", night_ ? night_gain_[1] : 0.0f);
            setf("rtx.atmosphere.moonDiscGainStops", night_ ? night_gain_[2] : 0.0f);
            setf("rtx.atmosphere.starGainStops", night_ ? night_gain_[3] : 0.0f);
            // (round 24) the game's own stars (b3_stars, B3_REMIX_GAME_STARS): NUMOS's catalogue stars off at night
            if (game_stars_) remix_.SetConfigVariable("rtx.atmosphere.nightSkyStars", night_ ? "False" : "True");
            if (!night_) remix_.SetConfigVariable("rtx.atmosphere.moon0.color", "1, 1, 1");
            moon_hue_[0] = -1.0f;
            sun_elev_ = sun_rot_ = -1000.0f;   // (the day's angles sent again)
            moon_elev_ = moon_rot_ = -1000.0f;
            logf("night: %s (NUMOS night sky, gains %.1f %.1f %.1f, stars %.1f stops)", night_ ? "on" : "off", double(night_gain_[0]), double(night_gain_[1]), double(night_gain_[2]), double(night_gain_[3]));
            if (!night_) return;
        }
        // the moonlight in the game's own hue (Night::moon_light, a cool blue), its luminance kept: moon 0's colour
        // (kMoonHueAmount; replaced by B3_REMIX_NIGHT_MOON_COLOUR unless it is 0 0 0). At lunar white the moonlit facades were grey-green
        // where the game's are blue (remix-57)
        {
            float c[3];
            gs_hue_to_linear(fp.night.moon_light, c);   // (decoded: a light colour in the game's display units)
            const float lc = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            float hue[3] = {1, 1, 1};
            if (lc > 1e-4f)
                for (int k = 0; k < 3; ++k) hue[k] = std::max(0.05f, 1.0f + kMoonHueAmount * (std::clamp(c[k] / lc, 0.0f, 4.0f) - 1.0f));
            // (round 21) B3_REMIX_NIGHT_MOON_COLOUR "r g b": the moonlight's colour itself, at luminance 1 (the game's
            // hue x kMoonHueAmount keeps green near 1, so the mint facades read cyan, not the game's slate blue)
            const float lm = 0.2126f * moon_colour_[0] + 0.7152f * moon_colour_[1] + 0.0722f * moon_colour_[2];
            if (lm > 1e-4f)
                for (int k = 0; k < 3; ++k) hue[k] = std::max(0.05f, moon_colour_[k] / lm);
            float d = 0;
            for (int k = 0; k < 3; ++k) d = std::max(d, std::fabs(hue[k] - moon_hue_[k]));
            if (d > 0.01f) {
                char hb[64];
                std::snprintf(hb, sizeof hb, "%.3f, %.3f, %.3f", double(hue[0]), double(hue[1]), double(hue[2]));
                remix_.SetConfigVariable("rtx.atmosphere.moon0.color", hb);
                logf("night: the game's moonlight %.3f %.3f %.3f -> moon0.color %s", double(c[0]), double(c[1]), double(c[2]), hb);
                std::memcpy(moon_hue_, hue, sizeof hue);
            }
        }
        const float* m = fp.night.moon_dir;
        const float l = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        float elev = 40.0f, rot = 0.0f;
        if (l > 0) {
            elev = std::asin(std::clamp(m[1] / l, -1.0f, 1.0f)) * 57.29578f;
            rot = std::fmod(sun_rot_sign_ * std::atan2(m[0], m[2]) * 57.29578f + sun_rot_offset_ + 720.0f, 360.0f);
        }
        char b[32];
        if (std::fabs(elev - moon_elev_) >= 0.25f || std::fabs(rot - moon_rot_) >= 0.25f) {
            std::snprintf(b, sizeof b, "%.2f", double(elev));
            remix_.SetConfigVariable("rtx.atmosphere.moon0.elevation", b);
            std::snprintf(b, sizeof b, "%.2f", double(rot));
            remix_.SetConfigVariable("rtx.atmosphere.moon0.rotation", b);
            // the sun opposite, at least 18 degrees down (astronomical night); the moon is full by moon0.phase
            const float se = -std::max(elev, 18.0f), sr = std::fmod(rot + 180.0f, 360.0f);
            std::snprintf(b, sizeof b, "%.2f", double(se));
            remix_.SetConfigVariable("rtx.atmosphere.sunElevation", b);
            std::snprintf(b, sizeof b, "%.2f", double(sr));
            remix_.SetConfigVariable("rtx.atmosphere.sunRotation", b);
            if (moon_elev_ < -999.0f) logf("night: the game's moon at elevation %.1f, rotation %.1f; the sun at %.1f, %.1f", double(elev), double(rot), double(se), double(sr));
            moon_elev_ = elev;
            moon_rot_ = rot;
        }
    }

    // The night's lamps as Remix lights (night_ frames): the street lamps the game lights this frame (FrameParams::Night
    // street[] and the far tier far_street[]: pools of light under each, View::night_street_frame) as sphere lights
    // shaped into the game's cone (its axis, straight down by default; the cone's outer angle), in the lamp's colour x
    // its gain x B3_REMIX_STREET; the cars' headlight beams (Night::lamp[], the spot pass's lamps) as shaped sphere lights
    // along each beam x B3_REMIX_HEADBEAM.
    // A street lamp's light below its own head (B3_REMIX_STREET_CLEAR): the lamp's position is its lens, inside the head's
    // mesh, which shadows a light there (round 17: no pool at all under any lamp, at 5 x the radiance). Once per lamp
    // (cached by its place): the opaque track triangles this frame lying wholly within 2.5 m below to 1.5 m above the
    // lens and within 0.6 m of it across (the head, its arm's end; not the pole, not the road) give the head's lowest
    // point; the light goes 0.1 m under it (at least B3_REMIX_STREET_DROP, at most 2.5 m). A lamp turned more than
    // 45 degrees from straight down keeps the plain drop.
    // A draw range's box in its own space (min xyz, max xyz; min > max: none), cached
    const std::array<float, 6>& local_box(const RangeKey& key) {
        auto b = occluder_boxes_.find(key);
        if (b == occluder_boxes_.end()) {
            std::array<float, 6> box = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
            const auto vb = vbs_.find(key.vb);
            const auto ib = ibs_.find(key.ib);
            if (vb != vbs_.end() && ib != ibs_.end())
                for (std::uint32_t k = 0; k < key.count; ++k) {
                    const std::size_t ii = std::size_t(key.first) + k;
                    if (ii >= ib->second.size() || ib->second[ii] >= vb->second.size()) continue;
                    const float* v = vb->second[ib->second[ii]].pos;
                    for (int a = 0; a < 3; ++a) { box[a] = std::min(box[a], v[a]); box[3 + a] = std::max(box[3 + a], v[a]); }
                }
            b = occluder_boxes_.emplace(key, box).first;
        }
        return b->second;
    }
    // The world box of a draw's range under its model matrix (column-major), false when the range has no vertices
    bool world_box(const DrawItem& it, std::array<float, 6>& out) {
        const auto& box = local_box(RangeKey{it.vertices, it.indices, it.first_index, it.index_count});
        if (box[0] > box[3]) return false;
        const float* M = it.model;
        const float cl[3] = {(box[0] + box[3]) * 0.5f, (box[1] + box[4]) * 0.5f, (box[2] + box[5]) * 0.5f};
        const float hl[3] = {(box[3] - box[0]) * 0.5f, (box[4] - box[1]) * 0.5f, (box[5] - box[2]) * 0.5f};
        for (int a = 0; a < 3; ++a) {
            const float cw = M[a] * cl[0] + M[4 + a] * cl[1] + M[8 + a] * cl[2] + M[12 + a];
            const float hw = std::fabs(M[a]) * hl[0] + std::fabs(M[4 + a]) * hl[1] + std::fabs(M[8 + a]) * hl[2];
            out[std::size_t(a)] = cw - hw;
            out[std::size_t(3 + a)] = cw + hw;
        }
        return true;
    }
    // A lit lens (lamp_boxes_) within `reach` (m) of `pos`
    bool near_lit_lens(const float* pos, float reach) const {
        for (const auto& b : lamp_boxes_) {
            bool in = true;
            for (int a = 0; a < 3 && in; ++a) in = pos[a] >= b[std::size_t(a)] - reach && pos[a] <= b[std::size_t(3 + a)] + reach;
            if (in) return true;
        }
        return false;
    }

    float street_clearance(const float* pos, std::uint64_t key) {
        // (a found head is kept for the track; "none found" only for 120 frames: the head may not have been drawn yet)
        const auto c = street_clear_cache_.find(key);
        if (c != street_clear_cache_.end() && (c->second.hit || frames_ - c->second.frame < 120)) return c->second.drop;
        constexpr float kAcross = 0.6f, kBelow = 2.5f, kAbove = 1.5f;
        float low = pos[1];
        bool hit = false;
        for (const Occluder& o : occluders_) {
            // the draw's box (local, cached), its centre moved and its half size grown by the matrix's rows
            const auto& box = local_box(o.key);
            if (box[0] > box[3]) continue;
            const float* M = o.model;
            bool close_by = true;
            for (int a = 0; a < 3 && close_by; ++a) {
                const float cl[3] = {(box[0] + box[3]) * 0.5f, (box[1] + box[4]) * 0.5f, (box[2] + box[5]) * 0.5f};
                const float hl[3] = {(box[3] - box[0]) * 0.5f, (box[4] - box[1]) * 0.5f, (box[5] - box[2]) * 0.5f};
                const float cw = M[a] * cl[0] + M[4 + a] * cl[1] + M[8 + a] * cl[2] + M[12 + a];
                const float hw = std::fabs(M[a]) * hl[0] + std::fabs(M[4 + a]) * hl[1] + std::fabs(M[8 + a]) * hl[2];
                const float lo = a == 1 ? pos[1] - kBelow : pos[a] - kAcross, hi = a == 1 ? pos[1] + kAbove : pos[a] + kAcross;
                close_by = cw + hw >= lo && cw - hw <= hi;
            }
            if (!close_by) continue;
            const auto& V = vbs_.find(o.key.vb)->second;
            const auto& I = ibs_.find(o.key.ib)->second;
            for (std::uint32_t k = 0; k + 2 < o.key.count; k += 3) {
                const std::size_t i0 = std::size_t(o.key.first) + k;
                if (i0 + 2 >= I.size()) break;
                float w[3][3];
                bool ok = true;
                for (int j = 0; j < 3 && ok; ++j) {
                    const std::uint32_t vi = I[i0 + std::size_t(j)];
                    if (vi >= V.size()) { ok = false; break; }
                    const float* p = V[vi].pos;
                    for (int a = 0; a < 3; ++a) w[j][a] = M[a] * p[0] + M[4 + a] * p[1] + M[8 + a] * p[2] + M[12 + a];
                }
                if (!ok) continue;
                const float ylo = std::min({w[0][1], w[1][1], w[2][1]}), yhi = std::max({w[0][1], w[1][1], w[2][1]});
                if (ylo < pos[1] - kBelow || yhi > pos[1] + kAbove) continue;
                const float xlo = std::min({w[0][0], w[1][0], w[2][0]}), xhi = std::max({w[0][0], w[1][0], w[2][0]});
                const float zlo = std::min({w[0][2], w[1][2], w[2][2]}), zhi = std::max({w[0][2], w[1][2], w[2][2]});
                if (xhi < pos[0] - kAcross || xlo > pos[0] + kAcross || zhi < pos[2] - kAcross || zlo > pos[2] + kAcross) continue;
                low = std::min(low, ylo);
                hit = true;
            }
        }
        const float drop = std::clamp(hit ? pos[1] - low + 0.1f : street_drop_, street_drop_, kBelow);
        street_clear_cache_[key] = StreetClear{drop, hit, frames_};
        ++street_clear_n_;
        if (hit) { ++street_clear_hit_; street_clear_sum_ += drop; }
        return drop;
    }

    // The garage's light panels (b3gfx_remix_showroom.h): each one a rectangle light, and where it has a glow a bright sheet at the same
    // place that the lacquer and the floor mirror as a shape. They stand still beside the car, whatever the page's camera does.
    void showroom_lights(const FrameParams& fp, std::vector<remixapi_LightHandle>& made) {
        if (!showroom_on_ || !fp.showroom.on) return;
        if (const std::uint64_t now = SDL_GetTicks(); !showroom_path_.empty() && now >= showroom_next_) {
            showroom_next_ = now + 500;
            std::string text;
            if (std::FILE* f = std::fopen(showroom_path_.c_str(), "rb")) {
                char buf[4096];
                for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
                std::fclose(f);
            }
            if (!text.empty() && text.back() == '\n' && text != showroom_text_) {
                showroom_text_ = text;
                showroom_rig_ = showroom::parse(text);
                logf("garage lights: %zu panels read at %s", showroom_rig_.size(), local_time().c_str());
            }
        }
        const auto& S = fp.showroom;
        const auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
        const auto unit = [&](float* a) { const float l = std::sqrt(dot(a, a)); if (l > 1e-5f) for (int k = 0; k < 3; ++k) a[k] /= l; return l > 1e-5f; };
        for (const showroom::Panel& p : showroom_rig_) {
            float at[3], to[3], d[3], x[3], y[3];
            for (int k = 0; k < 3; ++k) {
                at[k] = S.at[k] + p.pos[0] * S.axis[0][k] + p.pos[1] * S.axis[1][k] + p.pos[2] * S.axis[2][k];
                to[k] = S.at[k] + p.aim[0] * S.axis[0][k] + p.aim[1] * S.axis[1][k] + p.aim[2] * S.axis[2][k];
                d[k] = to[k] - at[k];
            }
            if (!unit(d)) continue;
            // its length runs along the car; for a panel that looks along the car, across it
            const float* along = std::fabs(dot(d, S.axis[2])) < 0.6f ? S.axis[2] : S.axis[0];
            const float s = dot(along, d);
            for (int k = 0; k < 3; ++k) x[k] = along[k] - s * d[k];
            if (!unit(x)) continue;
            y[0] = d[1] * x[2] - d[2] * x[1]; y[1] = d[2] * x[0] - d[0] * x[2]; y[2] = d[0] * x[1] - d[1] * x[0];
            const std::uint64_t key = fnv(p.name.data(), p.name.size(), 0x53484F57ull);
            if (p.radiance > 0.0f) {
                remixapi_LightInfoRectEXT re = {};
                re.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT;
                re.position = {at[0], at[1], at[2]};
                re.xAxis = {x[0], x[1], x[2]};
                re.xSize = p.size[0];
                re.yAxis = {y[0], y[1], y[2]};
                re.ySize = p.size[1];
                re.direction = {d[0], d[1], d[2]};
                re.volumetricRadianceScale = 0.0f;
                remixapi_LightInfo li = {};
                li.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
                li.pNext = &re;
                li.hash = nonzero(key);
                li.radiance = {p.rgb[0] * p.radiance, p.rgb[1] * p.radiance, p.rgb[2] * p.radiance};
                li.isDynamic = 1;
                remixapi_LightHandle h = nullptr;
                const remixapi_ErrorCode e = remix_.CreateLight(&li, &h);
                if (e == REMIXAPI_ERROR_CODE_SUCCESS && h) { remix_.DrawLightInstance(h); made.push_back(h); }
                else if (!light_fail_logged_++) logf("CreateLight failed for the garage's %s (error %d)", p.name.c_str(), int(e));
            }
            if (p.glow > 0.0f && material_override_) showroom_sheet(p, at, x, y, d);
        }
        if (!showroom_logged_) {
            showroom_logged_ = true;
            logf("garage lights: %zu panels round the car at %.2f %.2f %.2f, forward %.2f %.2f %.2f", showroom_rig_.size(), double(S.at[0]), double(S.at[1]), double(S.at[2]),
                 double(S.axis[2][0]), double(S.axis[2][1]), double(S.axis[2][2]));
        }
    }
    void showroom_sheet(const showroom::Panel& p, const float* at, const float* x, const float* y, const float* d) {
        if (!showroom_mesh_) {
            std::vector<remixapi_HardcodedVertex> v(4);
            for (int i = 0; i < 4; ++i) {
                v[std::size_t(i)] = {};
                v[std::size_t(i)].position[0] = i & 1 ? 0.5f : -0.5f;
                v[std::size_t(i)].position[1] = i & 2 ? 0.5f : -0.5f;
                v[std::size_t(i)].normal[2] = 1.0f;
                v[std::size_t(i)].texcoord[0] = i & 1 ? 1.0f : 0.0f;
                v[std::size_t(i)].texcoord[1] = i & 2 ? 1.0f : 0.0f;
                v[std::size_t(i)].color = 0xFFFFFFFFu;
            }
            showroom_mesh_ = create_mesh(0x53484F5753485431ull, v, {0, 1, 2, 2, 1, 3}, nullptr, false);
            if (!showroom_mesh_) return;
        }
        char k[96];
        std::snprintf(k, sizeof k, "%.3f %.3f %.3f %.2f", double(p.rgb[0]), double(p.rgb[1]), double(p.rgb[2]), double(p.glow));
        remixapi_MaterialHandle& mat = showroom_mats_[k];
        if (!mat) {
            remixapi_MaterialInfoOpaqueEXT op = {};
            op.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
            op.albedoConstant = {0.0f, 0.0f, 0.0f};
            op.opacityConstant = 1.0f;
            op.roughnessConstant = 1.0f;
            op.alphaTestType = 7;
            remixapi_MaterialInfo mi = {};
            mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
            mi.pNext = &op;
            mi.hash = nonzero(fnv(k, std::strlen(k), 0x53484F574D41ull));
            mi.emissiveColorConstant = {p.rgb[0], p.rgb[1], p.rgb[2]};
            mi.emissiveIntensity = p.glow;
            mi.spriteSheetRow = 1;
            mi.spriteSheetCol = 1;
            mi.filterMode = 1;
            if (remix_.CreateMaterial(&mi, &mat) != REMIXAPI_ERROR_CODE_SUCCESS) mat = nullptr;
            if (!mat) return;
        }
        remixapi_InstanceInfo ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = showroom_mesh_;
        ii.doubleSided = 1;
        for (int r = 0; r < 3; ++r) {
            ii.transform.matrix[r][0] = x[r] * p.size[0];
            ii.transform.matrix[r][1] = y[r] * p.size[1];
            ii.transform.matrix[r][2] = d[r];
            ii.transform.matrix[r][3] = at[r] - 0.02f * d[r];   // just behind the light, so that it casts no shadow of its own
        }
        remixapi_InstanceInfoMaterialOverrideEXT mo = {};
        mo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
        mo.material = mat;
        ii.pNext = &mo;
        remix_.DrawInstance(&ii);
    }

    void night_lights(const FrameParams& fp, std::vector<remixapi_LightHandle>& made) {
        if (!night_) return;
        const FrameParams::Night& n = fp.night;
        float fog = street_fog_;   // (the street lamps' haze glow: at 1 the 150 lamps lit the air grey over the sky, remix-57)
        auto light = [&](const float* pos, const float* dir, float radius, float cone_deg, float softness, const float* rgb, float level, std::uint64_t key,
                         float bounce = 1.0f) {
            if (!(level > 0.0f)) return;
            remixapi_LightInfoSphereEXT sp = {};
            sp.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
            // (round 23, API 1.14) the light's bounce light x `bounce` (remixapi_LightInfoIndirectEXT); 1: no struct
            remixapi_LightInfoIndirectEXT ind = {};
            if (bounce != 1.0f && light_indirect_) {
                ind.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT;
                ind.bodySize = 16;
                ind.revision = 1;
                ind.indirectRadianceScale = std::max(bounce, 0.0f);
                sp.pNext = &ind;
            }
            sp.position = {pos[0], pos[1], pos[2]};
            sp.radius = radius;
            sp.volumetricRadianceScale = fog;
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            if (dl > 1e-4f) {
                sp.shaping_hasvalue = 1;
                sp.shaping_value.direction = {dir[0] / dl, dir[1] / dl, dir[2] / dl};
                sp.shaping_value.coneAngleDegrees = cone_deg;
                sp.shaping_value.coneSoftness = softness;
                sp.shaping_value.focusExponent = 0.0f;
            }
            remixapi_LightInfo li = {};
            li.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
            li.pNext = &sp;
            li.hash = nonzero(key);
            li.radiance = {rgb[0] * level, rgb[1] * level, rgb[2] * level};
            li.isDynamic = 1;
            remixapi_LightHandle h = nullptr;
            if (remix_.CreateLight(&li, &h) != REMIXAPI_ERROR_CODE_SUCCESS || !h) return;
            remix_.DrawLightInstance(h);
            made.push_back(h);
        };
        auto key_of = [](const float* p, std::uint64_t salt) {
            const std::int32_t q[3] = {std::int32_t(std::lround(p[0] * 10.0f)), std::int32_t(std::lround(p[1] * 10.0f)), std::int32_t(std::lround(p[2] * 10.0f))};
            return fnv(q, sizeof q, salt);
        };
        const float down[3] = {0.0f, -1.0f, 0.0f};
        // (round 14: a lamp's light at its head lit almost nothing, remix-54: the head's own mesh around it shades it;
        // moved B3_REMIX_STREET_DROP along the pool's axis, below the lens)
        std::array<float, 3> dropped{};
        auto drop = [&](const float* p, const float* d) {
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float down_share = dl > 1e-4f ? -d[1] / dl : 0.0f;
            const float by = street_clear_ && down_share > 0.707f ? street_clearance(p, key_of(p, 0x436C656172ull)) / down_share : street_drop_;
            const float k = dl > 1e-4f ? by / dl : 0.0f;
            dropped = {p[0] + d[0] * k, p[1] + d[1] * k, p[2] + d[2] * k};
            return dropped.data();
        };
        const float std_cone = std::acos(std::clamp(n.street_shape[1], -1.0f, 1.0f)) * 57.29578f;
        // a street lamp's colour: its tint ^ B3_REMIX_STREET_WARM
        auto lamp_colour = [&](const float* tint, float* out) {
            for (int k = 0; k < 3; ++k) out[k] = std::pow(std::max(tint[k], 0.0f), street_warm_);
        };
        unsigned streets = 0, heads = 0;
        if (street_scale_ > 0.0f) {
            for (int i = 0; i < std::min(n.streets, FrameParams::Night::kMaxStreet); ++i) {
                const auto& st = n.street[i];
                const float cone = st.cone[1] > 0.0f ? std::acos(std::clamp(st.cone[1], -1.0f, 1.0f)) * 57.29578f : std_cone;
                float lin[3];
                lamp_colour(st.colour, lin);
                light(drop(st.pos, st.dir), st.dir, street_radius_, cone, 0.3f, lin, st.gain * street_scale_ * std::max(st.scale, 0.5f), key_of(st.pos, 0x5374726565746Cull),
                      street_bounce_);
                ++streets;
            }
            for (int i = 0; i < std::min(n.far_streets, FrameParams::Night::kMaxFarStreet) && streets < street_max_; ++i) {
                const auto& st = n.far_street[i];
                float lin[3];
                lamp_colour(st.colour, lin);
                light(drop(st.pos, down), down, street_radius_, std_cone, 0.3f, lin, st.gain * street_scale_ * std::max(st.scale, 0.5f), key_of(st.pos, 0x5374726565746Cull),
                      street_bounce_);
                ++streets;
            }
        }
        fog = 1.0f;   // (the headlight beams keep their shafts)
        if (headbeam_scale_ > 0.0f) {
            const float lin[3] = {std::pow(n.lamp_colour[0], 2.2f), std::pow(n.lamp_colour[1], 2.2f), std::pow(n.lamp_colour[2], 2.2f)};
            for (int i = 0; i < std::min(n.lamps, FrameParams::Night::kMaxLamps); ++i) {
                const auto& lp = n.lamp[i];
                light(lp.pos, lp.dir, 0.06f, 30.0f, 0.4f, lin, lp.gain * headbeam_scale_, fnv(&i, sizeof i, 0x48656164ull));
                ++heads;
            }
        }
        night_streets_drawn_ = streets;
        night_heads_drawn_ = heads;
        // (once: the first lamps' colour, gain and size as the game gives them, and the radiance sent)
        if (!street_logged_ && n.streets > 0 && street_scale_ > 0.0f) {
            street_logged_ = true;
            for (int i = 0; i < std::min(n.streets, 4); ++i) {
                const auto& st = n.street[i];
                float lc[3];
                lamp_colour(st.colour, lc);
                logf("night: street lamp %d colour %.2f %.2f %.2f (sent %.3f %.3f %.3f) gain %.2f scale %.2f -> radiance x %.1f (radius %.2f m, at %.1f %.1f %.1f)", i,
                     double(st.colour[0]), double(st.colour[1]), double(st.colour[2]), double(lc[0]), double(lc[1]), double(lc[2]), double(st.gain), double(st.scale),
                     double(st.gain * street_scale_ * std::max(st.scale, 0.5f)), double(street_radius_), double(st.pos[0]), double(st.pos[1]), double(st.pos[2]));
            }
        }
    }

    // A blended track draw lying on the ground (a quarter or more of up to 64 of its triangles, by area, turned up in the
    // world: |n.y| > 0.7, as b3view's `ground` for the opaque draws): road markings and the track's decals, kept blended
    // as decals; the others (tree cards, bushes, fences) are cutouts. Cached per range.
    // The largest vertex alpha (GS bytes) of a draw range, cached per range
    std::uint32_t vertex_alpha(const DrawItem& it) {
        const RangeKey rk{it.vertices, it.indices, it.first_index, it.index_count};
        const auto c = valpha_.find(rk);
        if (c != valpha_.end()) return c->second;
        std::uint32_t a = 0;
        const auto vb = vbs_.find(it.vertices);
        const auto ib = ibs_.find(it.indices);
        if (vb != vbs_.end() && ib != ibs_.end())
            for (std::uint32_t q = 0; q < it.index_count; ++q) {
                const std::size_t i = std::size_t(it.first_index) + q;
                if (i >= ib->second.size() || ib->second[i] >= vb->second.size()) break;
                a = std::max(a, vb->second[ib->second[i]].rgba >> 24);
            }
        valpha_[rk] = a;
        return a;
    }

    bool faces_up(const DrawItem& it) {
        const RangeKey rk{it.vertices, it.indices, it.first_index, it.index_count};
        const auto c = up_.find(rk);
        if (c != up_.end()) return c->second;
        bool up = false;
        const auto vb = vbs_.find(it.vertices);
        const auto ib = ibs_.find(it.indices);
        if (vb != vbs_.end() && ib != ibs_.end()) {
            const auto& V = vb->second;
            const auto& I = ib->second;
            const float* T = it.model;
            const std::uint32_t tris = it.index_count / 3, step = std::max<std::uint32_t>(1, tris / 64);
            float up_area = 0, all_area = 0;
            for (std::uint32_t k = 0; k < tris; k += step) {
                const std::size_t i0 = std::size_t(it.first_index) + 3 * k;
                if (i0 + 2 >= I.size()) break;
                float p[3][3];
                bool ok = true;
                for (int v = 0; v < 3 && ok; ++v) {
                    const std::uint32_t vi = I[i0 + std::size_t(v)];
                    if (vi >= V.size()) { ok = false; break; }
                    const float* q = V[vi].pos;
                    for (int a = 0; a < 3; ++a) p[v][a] = T[a] * q[0] + T[4 + a] * q[1] + T[8 + a] * q[2] + T[12 + a];
                }
                if (!ok) continue;
                const float e1[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
                const float e2[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
                const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                const float l2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
                const float area = std::sqrt(l2);
                all_area += area;
                if (l2 > 1e-12f && n[1] * n[1] > 0.49f * l2) up_area += area;
            }
            up = all_area > 0 && up_area >= 0.25f * all_area;
        }
        up_[rk] = up;
        return up;
    }

    // A colour in GS units / 128 (1.0 = 0x80) as the D3DCOLOR the vertex colours become (finish_vertices): doubled,
    // clamped, the hue alone with `hue_only`, linear
    static std::uint32_t gs_colour(const float rgb[3], float alpha_bytes, bool hue_only) {
        std::uint32_t c[3];
        float m = 0;
        for (int k = 0; k < 3; ++k) m = std::max(m, rgb[k]);
        for (int k = 0; k < 3; ++k) {
            const float v = hue_only ? (m > 0 ? rgb[k] / m : 1.0f) : std::min(1.0f, rgb[k]);
            c[k] = to_linear(std::uint32_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f));
        }
        const std::uint32_t a = std::uint32_t(std::clamp(alpha_bytes * 2.0f, 0.0f, 255.0f) + 0.5f);
        return c[2] | c[1] << 8 | c[0] << 16 | a << 24;
    }

    // B3_REMIX_DUMP=1: each kind of draw once (its texture, material type, blend and test state, placement colour,
    // vertex colour and what this backend made of it), for checking the mapping against the SDL renderer offline
    void dump_draw(const DrawItem& it, bool inst, bool fix, bool on_ground, bool cutout, const remixapi_InstanceInfoBlendEXT& bl) {
        if (dumped_ >= 6000) return;
        std::uint64_t k = fnv(&it.texture, sizeof it.texture);
        const std::uint32_t words[6] = {std::uint32_t(it.shading), std::uint32_t(it.track_type), std::uint32_t(it.blend), it.gs_test,
                                        std::uint32_t(it.gs_alpha), (inst ? 1u : 0u) | (on_ground ? 2u : 0u) | (cutout ? 4u : 0u) | (fix ? 8u : 0u)};
        k = fnv(words, sizeof words, k);
        k = fnv(&bl.tFactor, sizeof bl.tFactor, k);
        if (!dump_seen_.insert(k).second) return;
        ++dumped_;
        // the range's mean raw vertex colour (GS bytes) and its first vertex in the world
        double sum[4] = {};
        float at[3] = {};
        unsigned n = 0;
        const auto vb = vbs_.find(it.vertices);
        const auto ib = ibs_.find(it.indices);
        if (vb != vbs_.end() && ib != ibs_.end()) {
            for (std::uint32_t q = 0; q < it.index_count && q < 3000; ++q) {
                const std::size_t ii = std::size_t(it.first_index) + q;
                if (ii >= ib->second.size() || ib->second[ii] >= vb->second.size()) break;
                const Vertex& v = vb->second[ib->second[ii]];
                for (int c = 0; c < 4; ++c) sum[c] += double(v.rgba >> (8 * c) & 0xFF);
                if (!n) for (int a = 0; a < 3; ++a) at[a] = it.model[a] * v.pos[0] + it.model[4 + a] * v.pos[1] + it.model[8 + a] * v.pos[2] + it.model[12 + a];
                ++n;
            }
        }
        if (n) for (double& c : sum) c /= n;
        const auto t = texs_.find(it.texture);
        const bool has_t = it.textured && t != texs_.end();
        logf("draw: tex %s (rgb %u %u %u, a mean %u, below half %u%%) shading %d type %d blend %d fix %.3f test 0x%X alpha 0x%02X inst %s %.2f %.2f %.2f a %.0f "
             "vtx %.0f %.0f %.0f a %.0f -> %s%s, tfactor 0x%08X; at %.0f %.0f %.0f",
             has_t ? (t->second.name.empty() ? "(no name)" : t->second.name.c_str()) : "(none)", has_t ? unsigned(t->second.mean_rgb[0]) : 0u,
             has_t ? unsigned(t->second.mean_rgb[1]) : 0u, has_t ? unsigned(t->second.mean_rgb[2]) : 0u, has_t ? unsigned(t->second.mean_a) : 0u,
             has_t ? unsigned(t->second.cut_share) * 100 / 255 : 0u, int(it.shading), it.track_type, int(it.blend), double(it.blend_fix),
             unsigned(it.gs_test), unsigned(it.gs_alpha), inst ? "yes" : "no", double(it.instance[0]), double(it.instance[1]), double(it.instance[2]),
             double(it.instance[3]), sum[0], sum[1], sum[2], sum[3],
             cutout ? "cutout" : on_ground ? "decal" : it.blend == Blend::kAlpha ? "blended" : "opaque", bl.alphaTestEnabled ? " (alpha test)" : "",
             unsigned(bl.tFactor), double(at[0]), double(at[1]), double(at[2]));
    }

    // The corona lights (FrameParams::point_lights: the cars' lamps, the traffic signals) as small sphere lights, made
    // anew each frame (they move with the cars; the hash, the slot's source and place, keeps a lamp's identity while the
    // list holds still) and last frame's dropped after. Brightness: the slot's colour (GS bytes, 0x80 = the corona at
    // full) x B3_REMIX_LIGHT_SCALE. B3_REMIX_LIGHTS=0: none.
    void point_lights(const FrameParams& fp) {
        std::vector<remixapi_LightHandle> made;
        std::fill(std::begin(light_src_), std::end(light_src_), 0u);
        if (lights_on_) {
            for (const auto& pl : fp.point_lights) {
                const float m = std::max({pl.rgb[0], pl.rgb[1], pl.rgb[2]});
                if (!(m > 8.0f)) continue;   // (the corona program skips a slot this dim)
                // (round 25) the cars' lamps glow on their own lenses (draw_item, kCarLamp). A lamp light (traffic,
                // crashed, race cars) with no lit lens within 0.3 m (a car model without lamp meshes: lamp_boxes_)
                // gets a small bulb of its colour at the corona (B3_REMIX_LAMP_BULB_RADIUS, at most 3 cm), at the
                // lenses' intensity: Remix's lights are not seen by the camera, and the bloom needs something bright.
                // (Round 24's 8 cm bulbs on every lamp read as pink-white blobs: remix-93.)
                if (lamp_bulb_ && (pl.source == 0 || pl.source == 1 || pl.source == 4) && !near_lit_lens(pl.pos, 0.3f)) {
                    const float bi = car_lamp_[night_ ? 2 : rain_ ? 1 : 0];
                    if (bi > 0.0f) { signal_glow(pl, m, bi, lamp_bulb_radius_); ++bulbs_; }
                }
                // At night the cars' lamps get one fixed, small radiance (B3_REMIX_NIGHT_CAR_LAMP), whatever the slot's
                // level, and a red lamp (a tail or brake light: red over twice green and blue) x B3_REMIX_NIGHT_TAIL on
                // top. Remix's sphere lights have no range: a small radiance is a short reach. (Scaled from the slot, a tail
                // light flooded the road red under the bridges, more the darker the moon: remix-56, remix-64.) The glow
                // comes from the lamp lenses and the bloom.
                const bool red = pl.rgb[0] > 2.0f * pl.rgb[1] && pl.rgb[0] > 2.0f * pl.rgb[2];
                // a traffic signal's light at night (no lens glow): B3_REMIX_NIGHT_SIGNAL_LAMP. Its sphere sits at the lens,
                // a few centimetres from the housing, which it lit white under the night's exposure (remix-70, 72)
                const bool signal = pl.source == 2 || pl.source == 3;
                const float level = night_ ? (signal ? night_signal_lamp_ : night_car_lamp_ * (red ? night_tail_ : 1.0f))
                                           : std::min(m / 128.0f, 2.0f) * light_scale_;
                remixapi_LightInfoSphereEXT sp = {};
                sp.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
                sp.position = {pl.pos[0], pl.pos[1], pl.pos[2]};
                sp.radius = light_radius_;
                sp.volumetricRadianceScale = 1.0f;
                remixapi_LightInfo li = {};
                li.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
                li.pNext = &sp;
                const std::uint32_t id = std::uint32_t(pl.source) << 16 | pl.index;
                li.hash = nonzero(fnv(&id, sizeof id, 0x6C69676874ull));
                // linear: the slot's hue (sRGB bytes) decoded
                li.radiance = {float(to_linear(std::uint32_t(pl.rgb[0] / m * 255.0f))) / 255.0f * level,
                               float(to_linear(std::uint32_t(pl.rgb[1] / m * 255.0f))) / 255.0f * level,
                               float(to_linear(std::uint32_t(pl.rgb[2] / m * 255.0f))) / 255.0f * level};
                li.isDynamic = 1;
                remixapi_LightHandle h = nullptr;
                const remixapi_ErrorCode e = remix_.CreateLight(&li, &h);
                if (e != REMIXAPI_ERROR_CODE_SUCCESS || !h) {
                    if (!light_fail_logged_++) logf("CreateLight failed (error %d)", int(e));
                    continue;
                }
                remix_.DrawLightInstance(h);
                made.push_back(h);
                if (pl.source < 6) ++light_src_[pl.source];
            }
        }
        night_lights(fp, made);
        showroom_lights(fp, made);
        // Last frame's lights that were not made again. A light's handle is its hash (the runtime's CreateLight), and a
        // lamp keeps its hash from frame to frame, so destroying every old handle also destroyed the light just made
        // under it: the destroys run at Present. The street lamps (hashed by their place) never lit anything (round 18:
        // the runtime counted 0 to 21 sphere lights while 160 were made each frame; 33 x the radiance changed nothing).
        {
            std::unordered_set<remixapi_LightHandle> now(made.begin(), made.end());
            for (remixapi_LightHandle h : lights_)
                if (!now.count(h)) remix_.DestroyLight(h);
        }
        lights_.swap(made);
    }

    // The falling rain (rain.h, an effect draw: additive (Cs - 0) FIX + Cd quads of the corona texture, thousands of
    // them, from buffers rebuilt each frame): the b3_rain effect draws the streaks over the frame from FrameParams::rain
    // (the same drops from the same seeds), so the draw is only counted and kept for the one-time rain_check. The game's
    // corona sprites share the corona state (the cars' lamps, the signals' glows, the boost glow): not sent, the bloom
    // makes their glow and FrameParams::point_lights their light. True when the draw was the rain's.
    bool glow_fx_draw(const DrawItem& it) {
        if (!rain_post_on_) return false;
        if (!(it.blend == Blend::kAlpha && it.gs_alpha == 0x68 && it.blend_fix >= 1.0f && it.clamp_uv && it.night_glow)) return false;
        const auto vb = dyn_vbs_.find(it.vertices);
        const auto ib = dyn_ibs_.find(it.indices);
        if (vb == dyn_vbs_.end() || ib == dyn_ibs_.end()) return false;
        const auto& V = vb->second;
        const auto& I = ib->second;
        // the rain's streaks: long thin quads (2 x RainLook::width across, 0.35 m or more along); the coronas' are squares
        if (!(rain_ && it.index_count >= 6 && std::size_t(it.first_index) + 5 < I.size())) return false;
        const std::uint32_t a = I[it.first_index], b = I[it.first_index + 1], d = I[it.first_index + 5];
        if (!(a < V.size() && b < V.size() && d < V.size())) return false;
        float across = 0, along = 0;
        for (int k = 0; k < 3; ++k) {
            across += (V[b].pos[k] - V[a].pos[k]) * (V[b].pos[k] - V[a].pos[k]);
            along += (V[d].pos[k] - V[a].pos[k]) * (V[d].pos[k] - V[a].pos[k]);
        }
        if (!(along > 16.0f * across)) return false;
        ++drawn_rain_;
        if (!rain_checked_ && it.index_count >= 600) rain_draw_ = &it;
        return true;
    }

    // One time: the b3_rain effect's drops (Rain::build again from FrameParams::rain, as b3_rain.remixfx.slang makes
    // them) against the game's quads of this frame: how many, and the largest corner gap (m)
    void rain_check(const FrameParams& fp, const DrawItem& it) {
        const auto vb = dyn_vbs_.find(it.vertices);
        const auto ib = dyn_ibs_.find(it.indices);
        if (vb == dyn_vbs_.end() || ib == dyn_ibs_.end()) return;
        rain_checked_ = true;
        const auto& V = vb->second;
        const auto& I = ib->second;
        const FrameParams::RainFx& r = fp.rain;
        auto hsh = [](std::uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; };
        auto unit = [](std::uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); };
        auto wrap = [](float v) { return v - std::floor(v); };
        const float S = 2.0f * r.half, H = r.height;
        std::size_t q = it.first_index, mine = 0, matched = 0, colour_off = 0;
        float worst = 0;
        for (int i = 0; i < r.count; ++i) {
            const std::uint32_t h0 = hsh(std::uint32_t(i) * 3u + 1u), h1 = hsh(std::uint32_t(i) * 3u + 2u), h2 = hsh(std::uint32_t(i) * 3u + 3u);
            const float fall_i = r.fall * (0.85f + 0.3f * unit(hsh(h2 ^ 0x9E3779B9u)));
            float p[3];
            p[0] = r.eye[0] + (wrap((unit(h0) * S - r.eye[0]) / S) - 0.5f) * S;
            p[2] = r.eye[2] + (wrap((unit(h1) * S - r.eye[2]) / S) - 0.5f) * S;
            p[1] = r.eye[1] - 3.0f + wrap((unit(h2) * H - fall_i * r.t - (r.eye[1] - 3.0f)) / H) * H;
            const float d[3] = {p[0] - r.eye[0], p[1] - r.eye[1], p[2] - r.eye[2]};
            if (d[0] * r.at[0] + d[1] * r.at[1] + d[2] * r.at[2] < 0.4f) continue;
            const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (dist > r.half) continue;
            if (std::size_t(i / 32) < r.sheltered.size() && (r.sheltered[std::size_t(i / 32)] >> (i % 32) & 1u)) continue;
            float e[3] = {r.rel[0] * r.exposure, r.rel[1] * r.exposure * (fall_i / r.fall), r.rel[2] * r.exposure};
            const float len = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
            if (len < 1e-4f) continue;
            for (float& x : e) x *= std::clamp(len, r.min_len, r.max_len) / len;
            ++mine;
            if (q + 5 >= std::size_t(it.first_index) + it.index_count || q + 5 >= I.size()) continue;
            const Vertex& a = V[I[q]];
            const Vertex& b = V[I[q + 1]];
            const Vertex& c3 = V[I[q + 5]];
            float g = 0;
            for (int k = 0; k < 3; ++k) {
                g = std::max(g, std::fabs(0.5f * (a.pos[k] + b.pos[k]) - p[k]));
                g = std::max(g, std::fabs((c3.pos[k] - a.pos[k]) - e[k]));
            }
            if (g < 0.05f) {
                ++matched;
                worst = std::max(worst, g);
                const float fade = (1.0f - dist / r.half) * (0.7f + 0.3f * unit(hsh(h0 ^ h1)));
                const int lv = int(std::clamp(r.level * (0.35f + 0.65f * fade), 0.0f, 255.0f));
                if (std::abs(lv - int(a.rgba & 0xFF)) > 1) ++colour_off;
            }
            q += 6;
        }
        logf("rain: the effect's drops against the game's quads: %zu made, %u drawn by the game, %zu matched in order (largest gap %.4f m), %zu with another colour; level %.1f, rel %.2f %.2f %.2f",
             mine, it.index_count / 6, matched, double(worst), colour_off, double(r.level), double(r.rel[0]), double(r.rel[1]), double(r.rel[2]));
    }

    // The race's weather (B3_REMIX_WEATHER): rtx.weather.gameWeather "rain" while it rains (FrameParams::Surface::wet > 0),
    // "night" in a dry night race (docs/weather/B3Night.conf: a clear, starry sky), "dry" otherwise. A NUMOS weather preset bound to "rain" (docs/weather/B3Rain.conf: overcast, the clouds' shadows
    // on) shows then; dry, no preset is bound and the rtx.conf sky stays. Sent when it changes.
    void weather(const FrameParams& fp) {
        rain_ = fp.surface.wet > 0.0f;
        in_showroom_ = fp.showroom.on;
        night_ = night_on_ && fp.night.on && fp.night.lit;   // (the rain's day grade has night.on without lit)
        night_rects_ = fp.night.win_rects;
        if (remix_.SetConfigVariable) {
            const float want = !rain_ && !night_ ? day_max_ev_ : other_max_ev_;
            if (want != max_ev_sent_) {
                char b[32];
                std::snprintf(b, sizeof b, "%.3f", double(want));
                remix_.SetConfigVariable("rtx.autoExposure.halo.maxEv", b);
                max_ev_sent_ = want;
                logf("exposure: ceiling %s stops (%s; B3_REMIX_DAY_MAX_EV)", b, !rain_ && !night_ ? "day" : "rain or night");
            }
        }
        if (!weather_ || !remix_.SetConfigVariable) return;
        const int w = rain_ ? 1 : night_ ? 2 : 0;
        if (w == weather_sent_) return;
        weather_sent_ = w;
        static const char* const kIds[] = {"dry", "rain", "night"};
        remix_.SetConfigVariable("rtx.weather.gameWeather", kIds[w]);
        logf("weather: %s (rtx.weather.gameWeather)", kIds[w]);
    }

    // A small emissive sphere at a corona light (point_lights: a lamp light with no lit lens near it), in the slot's hue
    // (one material per hue, 5 bits a channel); intensity, radius: its emissive intensity and size
    void signal_glow(const FrameParams::PointLight& pl, float m, float intensity, float radius) {
        if (!material_override_) return;
        if (!signal_mesh_) {
            static constexpr int kRings = 6, kSegs = 10;
            std::vector<remixapi_HardcodedVertex> v;
            std::vector<std::uint32_t> idx;
            for (int r = 0; r <= kRings; ++r) {
                const float th = 3.14159265f * float(r) / kRings;
                for (int sg = 0; sg <= kSegs; ++sg) {
                    const float ph = 6.2831853f * float(sg) / kSegs;
                    remixapi_HardcodedVertex x = {};
                    x.normal[0] = std::sin(th) * std::cos(ph);
                    x.normal[1] = std::cos(th);
                    x.normal[2] = std::sin(th) * std::sin(ph);
                    for (int k = 0; k < 3; ++k) x.position[k] = x.normal[k];
                    x.texcoord[0] = float(sg) / kSegs;
                    x.texcoord[1] = float(r) / kRings;
                    x.color = 0xFFFFFFFFu;
                    v.push_back(x);
                }
            }
            for (int r = 0; r < kRings; ++r)
                for (int sg = 0; sg < kSegs; ++sg) {
                    const std::uint32_t a = std::uint32_t(r * (kSegs + 1) + sg), b = a + kSegs + 1;
                    idx.insert(idx.end(), {a, b, a + 1, a + 1, b, b + 1});
                }
            signal_mesh_ = create_mesh(0x5349474E414C3031ull, v, idx, nullptr, false);
            if (!signal_mesh_) return;
        }
        std::uint32_t q = 0;
        for (int k = 0; k < 3; ++k) q = q << 5 | std::min<std::uint32_t>(31, std::uint32_t(pl.rgb[k] / m * 31.0f + 0.5f));
        q |= std::min<std::uint32_t>(0xFFFF, std::uint32_t(intensity * 10.0f + 0.5f)) << 16;   // (the intensity's own materials)
        remixapi_MaterialHandle& mat = signal_mats_[q];
        if (!mat) {
            remixapi_MaterialInfoOpaqueEXT op = {};
            op.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
            op.albedoConstant = {0.0f, 0.0f, 0.0f};
            op.opacityConstant = 1.0f;
            op.roughnessConstant = 0.3f;
            op.alphaTestType = 7;
            remixapi_MaterialInfo mi = {};
            mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
            mi.pNext = &op;
            mi.hash = nonzero(fnv(&q, sizeof q, 0x5349474E414Cull));
            float c[3];
            for (int k = 0; k < 3; ++k) c[k] = float(to_linear(std::uint32_t(float((q >> (10 - 5 * k)) & 31u) / 31.0f * 255.0f))) / 255.0f;
            mi.emissiveColorConstant = {c[0], c[1], c[2]};
            mi.emissiveIntensity = float(q >> 16) / 10.0f;
            mi.spriteSheetRow = 1;
            mi.spriteSheetCol = 1;
            mi.filterMode = 1;
            if (remix_.CreateMaterial(&mi, &mat) != REMIXAPI_ERROR_CODE_SUCCESS) mat = nullptr;
            if (!mat) return;
            logf("signal glow material 0x%016llX colour %u %u %u (of 31), intensity %.1f", static_cast<unsigned long long>(mi.hash), (q >> 10) & 31u, (q >> 5) & 31u,
                 q & 31u, double(mi.emissiveIntensity));
        }
        remixapi_InstanceInfo ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = signal_mesh_;
        ii.doubleSided = 0;
        const float rad = radius;
        ii.transform.matrix[0][0] = rad; ii.transform.matrix[1][1] = rad; ii.transform.matrix[2][2] = rad;
        for (int k = 0; k < 3; ++k) ii.transform.matrix[k][3] = pl.pos[k];
        remixapi_InstanceInfoMaterialOverrideEXT mo = {};
        mo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
        mo.material = mat;
        ii.pNext = &mo;
        remix_.DrawInstance(&ii);
        ++drawn_signals_;
    }

    enum Skip { kSkipOverlay, kSkipSky, kSkipLine, kSkipReflection, kSkipEffect, kSkipNight, kSkipDynamic, kSkipNoMesh, kSkipBakedShadow, kSkipFaded, kSkipCount };

    static bool at_origin(const float (&m)[16]) {
        for (int k = 0; k < 16; ++k) if (m[k] != (k % 5 == 0 ? 1.0f : 0.0f)) return false;
        return true;
    }
    // Whether this frame's standing draws go through the table. B3_REMIX_RETAINED_CYCLE=<seconds> (tests): on and off in turn, so one run
    // measures both; the log says when, for the runtime's own 30 s lines
    bool retain_this_frame() {
        if (!static_.able()) return false;
        if (look_changed_) {   // F4: every standing draw described again, with or without its replacement
            look_changed_ = false;
            static_.release();
            return false;
        }
        if (!retained_) {   // (switched off while the game runs: B3_REMIX_LIVE)
            if (retain_now_) static_.release();
            return false;
        }
        if (retained_cycle_s_ <= 0.0f) return true;
        const std::uint64_t now = SDL_GetTicks();
        if (!retained_since_) retained_since_ = now;
        const bool on = std::uint64_t(double(now - retained_since_) / 1000.0 / double(retained_cycle_s_)) % 2 == 0;
        if (on != retain_now_ || !retained_told_) {
            logf("standing draws: %s from %s on", on ? "registered once" : "sent every frame", local_time().c_str());
            retained_told_ = true;
            if (!on) static_.release();
        }
        return on;
    }

    void draw_item(const DrawItem& item) {
        // the garage's floor: the game draws it see-through over a second car standing upside down below it; here it is solid and polished
        // and mirrors by itself (the second car is not drawn at all: traces_reflections)
        const bool floor = showroom_on_ && in_showroom_ && item.shading == Shading::kTrack && item.textured && garage_floor(item.texture);
        DrawItem solid;
        if (floor) { solid = item; solid.blend = Blend::kOpaque; solid.blend_fix = -1.0f; solid.gs_test = 0; }
        const DrawItem& it = floor ? solid : item;
        if (it.overlay) { ++skipped_[kSkipOverlay]; return; }
        if (it.night_light) { ++skipped_[kSkipNight]; return; }
        if (it.shading == Shading::kSky && !sky_) { ++skipped_[kSkipSky]; return; }
        if (it.shading == Shading::kTrack && it.track_type == 3) { ++skipped_[kSkipLine]; return; }
        // the track's reflection layers: type 2 (an env map by reflection texgen, its UVs and alpha made per vertex by the
        // VU1 program, mesh.vert) and blended type 1 blending by its vertex alpha (the specular, mesh.vert) -- the path
        // tracer reflects the scene itself. A type-1 layer blended by a constant (FIX) is a colour layer: kept.
        const bool track = it.shading == Shading::kTrack;
        const bool blended = it.blend == Blend::kAlpha;
        const bool fix = blended && it.blend_fix >= 0.0f;
        if (track && (it.track_type == 2 || (it.track_type == 1 && blended && !fix))) {
            ++skipped_[kSkipReflection];
            return;
        }
        // the falling rain (rain.h Rain: thousands of thin additive quads in the corona state, one effect draw from
        // buffers rewritten each frame): drawn by the b3_rain effect (glow_fx_draw)
        if (it.effect && glow_fx_draw(it)) return;
        if (it.effect) { ++skipped_[kSkipEffect]; return; }
        if (fix && it.blend_fix <= 0.0f) { ++skipped_[kSkipNoMesh]; return; }   // blended by a constant 0: draws nothing
        // the track's painted shadows (blended dark decals under trees, rocks and bridges): the path tracer casts the real
        // ones. B3_REMIX_BAKED_SHADOWS=1 keeps them.
        if (track && blended && !baked_shadows_ && it.textured) {
            const auto t = texs_.find(it.texture);
            if (t != texs_.end() && t->second.baked_shadow) { ++skipped_[kSkipBakedShadow]; return; }
        }
        if (!skip_tex_.empty() && it.textured) {   // B3_REMIX_SKIP: textures left out by name (diagnostics)
            const auto t = texs_.find(it.texture);
            if (t != texs_.end() && !t->second.name.empty() && (',' + skip_tex_ + ',').find(',' + t->second.name + ',') != std::string::npos) {
                ++skipped_[kSkipNoMesh];
                return;
            }
        }
        if (it.vertices == kNone || it.indices == kNone || it.index_count < 3) { ++skipped_[kSkipNoMesh]; return; }
        if (dynamic_.count(it.vertices) || dynamic_.count(it.indices | kIndexBit)) { ++skipped_[kSkipDynamic]; return; }
        const bool car = it.shading == Shading::kCar;
        // car glass: the car's glass entry (CarParams::glass, the windows), or a blended car draw. The windows reach the
        // backend as opaque draws, so the blend state alone misses them.
        const bool car_glass = car && (blended || it.car().glass);
        // a lamp the game names as one (DrawItem::day_glow: tunnel fittings, street lamps, lit signs, traffic lights)
        // glows by day too (B3_REMIX_GLOW; 0: none)
        bool lamp = track && it.day_glow && glow_ > 0.0f && it.blend != Blend::kAlpha;
        // at night also the light fixtures and backlit panels the game lights (DrawItem::night_emissive 1, 2)
        // (round 19) Not the textures named in B3_REMIX_NIGHT_UNLIT (parts of the name, any case; default "trafficbox"): the
        // game's fixture pass adds back a fixture's own lit colour above a brightness ramp, so the signals' yellow paint
        // passes it but only re-adds its dim moonlit colour; here the paint would glow as a white block
        if (!lamp && night_ && track && glow_ > 0.0f && it.blend != Blend::kAlpha && (it.night_emissive == 1 || it.night_emissive == 2)) {
            lamp = true;
            if (!night_unlit_.empty() && it.textured) {
                const auto t = texs_.find(it.texture);
                if (t != texs_.end() && !t->second.name.empty()) {
                    std::size_t a = 0;
                    while (a <= night_unlit_.size()) {
                        const std::size_t b = std::min(night_unlit_.find(',', a), night_unlit_.size());
                        const std::string part = night_unlit_.substr(a, b - a);
                        if (!part.empty() && contains_ci(t->second.name, part.c_str())) { lamp = false; break; }
                        a = b + 1;
                    }
                }
            }
        }
        bool glow_mask = it.glow_mask;
        // and the lamps the game does not tag (B3_REMIX_LAMPS, texture names: the road works' amber beacons, an opaque
        // draw whose texture's alpha is the lens, 0 on the box): the alpha is their glow mask
        if (!lamp && track && glow_ > 0.0f && it.blend != Blend::kAlpha && it.textured && !lamp_names_.empty()) {
            const auto t = texs_.find(it.texture);
            lamp = t != texs_.end() && !t->second.name.empty() && (',' + lamp_names_ + ',').find(',' + t->second.name + ',') != std::string::npos;
            glow_mask = lamp;
        }
        const bool textured = it.textured && it.texture != kNone;
        if (moving_log_ && car) moving_line(it, true);
        // a remodelled car (B3_REMIX_CARS): its own parts in place of this draw. The Time Attack ghost and a car that fades in
        // stay the original
        if (car && !blended && new_look_ && new_cars_ && cars_.any() && it.car().fade == 1.0f && draw_new_car(it, textured)) return;
        // an original car in the player's own paint: its picture made in that paint
        if (OwnPaint own; car && textured && it.car().paint_mode && own_paint(it.car(), own))
            if (const TextureId id = painted_picture(it.texture, it.car(), own); id != it.texture) {
                DrawItem p = it;
                p.texture = id;
                p.car_mut().paint_mode = 0;
                draw_item(p);
                return;
            }
        // a waving flag: cloth moved by bones in place of the flat quad and its ten pictures
        if (track && textured && cloth_on_ && new_look_ && is_flag(it) && draw_cloth(it)) return;
        // a sign the game draws unlit and blended at its prelit colour (B3_REMIX_SIGNS: the red X markers, Barrier): the
        // path tracer lights its dark red albedo (123 36 36) like a painted board, in the facades' shade a dull maroon
        // where the game's is bright red; its colour x its alpha glows a little (B3_REMIX_SIGN_GLOW)
        bool sign = false;
        if (!lamp && track && (night_ ? sign_glow_night_ : rain_ ? sign_glow_rain_ : sign_glow_) > 0.0f && textured && !sign_names_.empty()) {
            const auto t = texs_.find(it.texture);
            sign = t != texs_.end() && !t->second.name.empty() && (',' + sign_names_ + ',').find(',' + t->second.name + ',') != std::string::npos;
        }
        // the rain (FrameParams::Surface::wet > 0): the grey, upward ground of the opaque track (DrawItem::ground, not
        // under a roof: DrawItem::dry under half; a low-saturation texture: asphalt, pavement, kerbs, not grass or
        // paint) wet and smooth, as the game's mesh.frag picks it
        bool wet = false;
        if (rain_ && wet_roughness_ > 0.0f && track && it.ground && it.blend == Blend::kOpaque && !lamp && it.dry < 0.5f && textured) {
            // the road and soil classes (surface_class), not the shore: the verges' grass (GL_road7grass), the shore
            // and the adverts' backs stay dry (they passed the old grey-texture test, remix-33)
            const SurfaceClass sc = surface_class(it.texture, true, MatKind::kOpaque);
            const auto t = texs_.find(it.texture);
            wet = (sc == SurfaceClass::kRoad || sc == SurfaceClass::kSoil) && t != texs_.end() && !contains_ci(t->second.name, "shore");
        }
        // the water (blended track type 6)
        const bool water = water_ > 0.0f && track && blended && it.track_type == 6 && textured;
        // the sea (B3_REMIX_SEA names): an opaque deep-water surface with moving waves
        bool sea = false;
        if (water && !sea_names_.empty()) {
            const auto t = texs_.find(it.texture);
            sea = t != texs_.end() && !t->second.name.empty() && (',' + sea_names_ + ',').find(',' + t->second.name + ',') != std::string::npos;
        }
        const MatKind kind = car_glass ? MatKind::kGlass
                             : car && paint_ ? (it.car().wheel ? MatKind::kRubber : chassis_ && chassis_part(it) ? MatKind::kChassis : MatKind::kPaint)
                             : lamp ? (glow_mask ? MatKind::kGlowMask : MatKind::kGlow)
                             : sign ? (night_ ? MatKind::kSignNight : rain_ ? MatKind::kSignRain : MatKind::kSign) : sea ? MatKind::kSea : water ? MatKind::kWater : wet ? MatKind::kWet
                             : MatKind::kOpaque;
        // at night a facade's windows and a shop front (DrawItem::night_emissive 4, 5): an emissive mask of the lit panes
        // (window_texture), as the game's emissive.frag picks them
        std::uint64_t win_emis = 0;
        MatKind kind_n = kind;
        // (at night the opaque track draws are kept for the street lamps' clearance: street_clear)
        if (night_ && track && !blended && street_clear_) {
            Occluder o;
            o.key = RangeKey{it.vertices, it.indices, it.first_index, it.index_count};
            std::memcpy(o.model, it.model, sizeof o.model);
            occluders_.push_back(o);
        }
        if (night_ && track && kind == MatKind::kOpaque && textured && (it.night_emissive == 4 || it.night_emissive == 5) &&
            (it.night_emissive == 4 ? window_glow_ : shop_glow_) > 0.0f) {
            win_emis = window_texture(it);
            if (win_emis) kind_n = it.night_emissive == 4 ? MatKind::kWindow : MatKind::kShop;
        }
        // GS ALPHA (A - B) C + D: 0x48 = Cs As + Cd (additive); else the usual (Cs - Cd) As + Cd
        const bool additive = (it.gs_alpha & 0x0C) == 0x08 && (it.gs_alpha >> 6 & 3) == 1;
        // (B3_REMIX_NIGHT_DRAWS=1, diagnostics: at night each track texture that glows, is tagged for the night or draws
        // additive, once, with how it is drawn: to find a draw by its texture)
        if (night_draws_ && night_ && track && textured && (lamp || sign || win_emis || additive || it.night_emissive || it.day_glow || blended)) {
            const auto t = texs_.find(it.texture);
            const std::string name = t != texs_.end() ? t->second.name : std::string("?");
            if (night_draws_seen_.insert(name + '/' + std::to_string(int(kind_n))).second && night_draws_seen_.size() < 400)
                logf("night draw: texture %s kind %d lamp %d sign %d night_emissive %u day_glow %u glow_mask %d blend %d additive %d gs_alpha %02x",
                     name.c_str(), int(kind_n), int(lamp), int(sign), unsigned(it.night_emissive), unsigned(it.day_glow), int(it.glow_mask),
                     int(it.blend), int(additive), unsigned(it.gs_alpha));
        }
        // a blended track draw: on the ground a decal, blended over the road at the game's strength (the road markings).
        // Elsewhere a cut-out texture (binary alpha: the tree cards, bushes, fences) is a cut-out, opaque where its texture's alpha is at least half, by an alpha test, and so is a soft one
        // (the red X markers): plainly blended Remix drew them not at all (remix-25), as decals over what lies behind
        // them they barely showed (remix-28). B3_REMIX_CUTOUT=0: every blended draw blended.
        const bool on_ground = track && blended && !unblended(kind) && !additive && faces_up(it);
        const bool cutout = cutout_ && track && blended && !unblended(kind) && !additive && textured && !on_ground;
        // a FIX blend under half of an opaque texture (a whole mesh drawn faint over the scene, e.g. the mountains' second
        // layer): left out. As a path traced layer it is a dark see-through sheet in front of everything near it.
        if (track && fix && it.blend_fix < 0.5f && textured) {
            const auto t = texs_.find(it.texture);
            if (t != texs_.end() && t->second.cut_share < 13) { ++skipped_[kSkipFaded]; return; }
        }
        const std::uint32_t atst_ = it.gs_test >> 1 & 7;
        const bool tested = track && textured && !blended && (it.gs_test & 1) != 0 && (it.gs_test >> 12 & 3) == 0 && atst_ >= 2;
        // (round 25) a car's lit lamp: its lens glows (kCarLamp; CarParams::lamp_level in 16ths, the condition: 0 day, 1
        // rain, 2 night), and its box goes in lamp_boxes_ (a corona light with no lit lens near it gets a bulb)
        std::uint64_t lens = 0;
        if (car && !car_glass && it.car().lamp && it.car().lamp_level > 0.0f && textured) {
            const unsigned cond = night_ ? 2u : rain_ ? 1u : 0u;
            const unsigned q = unsigned(std::clamp(std::lround(it.car().lamp_level * 16.0f), 1L, 16L));
            if (car_lamp_[cond] > 0.0f) {
                lens = kCarLamp | std::uint64_t(cond) << 8 | q;
                std::array<float, 6> wb;
                if (world_box(it, wb)) lamp_boxes_.push_back(wb);
                ++lenses_;
            }
        }
        // (a lamp at night: its own material at B3_REMIX_GLOW_NIGHT, kNightGlow in the emissive key; a light fixture,
        // DrawItem::night_emissive 1, at B3_REMIX_FIXTURE_GLOW_NIGHT, kNightFixture)
        const remixapi_MaterialHandle mat = win_emis ? material(it.texture, textured, kind_n, win_emis)
                                          : lens ? material(it.texture, textured, kind, lens)
                                          : night_ && lamp ? material(it.texture, textured, kind, it.night_emissive == 1 && !it.day_glow ? kNightFixture : kNightGlow)
                                          : night_ && car && night_car_ambient_ > 0.0f && (kind == MatKind::kPaint || kind == MatKind::kRubber)
                                              ? material(it.texture, textured, kind, kNightCar)
                                                     : material(it.texture, textured, (cutout || tested) && kind == MatKind::kOpaque ? MatKind::kFoliage : kind);
        const std::uint64_t mat_key = reinterpret_cast<std::uint64_t>(mat);
        const bool damaged = car && damage_ && it.car().zones > 0 && !zones_identity(it.car());
        // foliage normals (foliage_normals) for alpha-tested track textures that are mostly cut away and leaf
        // coloured (blue the weakest channel): trees, bushes, grass clumps, not fences, rails or signs
        bool leaf = false;
        if (leaf_normals_ && tested && !on_ground) {
            const auto t = texs_.find(it.texture);
            if (t != texs_.end()) {
                const auto& e = t->second;
                leaf = e.cut_share >= 64 && e.mean_rgb[2] * 23u < std::min(e.mean_rgb[0], e.mean_rgb[1]) * 20u;
            }
        }
        const remixapi_MeshHandle m = damaged ? damaged_mesh(it, mat, mat_key) : mesh(it, mat, mat_key, nullptr, leaf);
        if (!m) { ++skipped_[kSkipNoMesh]; return; }
        remixapi_InstanceInfo ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = m;
        // the track draws the game culls (DrawItem::cull: the programs with the back-face test) are single-sided, as the
        // SDL renderer draws them: the terrain and the mountains' shells are seen from behind near the road, and
        // two-sided they hang there as dark sheets. Every other draw (cars, instances, lines) is two-sided, as on the
        // GS. B3_REMIX_TWO_SIDED=1: every face two-sided.
        ii.doubleSided = one_sided_ && it.cull ? 0 : 1;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c) ii.transform.matrix[r][c] = it.model[c * 4 + r];
        if (it.shading == Shading::kSky) ii.categoryFlags |= REMIXAPI_INSTANCE_CATEGORY_BIT_SKY;
        if (kind == MatKind::kSea) { ii.categoryFlags |= REMIXAPI_INSTANCE_CATEGORY_BIT_ANIMATED_WATER; ++sea_count_; }
        // the alpha state: the GS's MODULATE (texture x vertex colour) and its test / blend. A placed track object
        // (instance colour, mesh.vert) takes its placement's colour and alpha in place of its vertices': the texture
        // factor, per instance, so the shared mesh stays one
        const bool inst = track && it.instance[3] >= 0.0f;
        const std::uint32_t colour_src = inst ? kArgTFactor : kArgVertexColour;
        remixapi_InstanceInfoBlendEXT bl = {};
        bl.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT;
        bl.tFactor = inst ? gs_colour(it.instance, it.instance[3], tint_) : 0xFFFFFFFFu;
        bl.textureColorArg1Source = textured ? kArgTexture : colour_src;
        bl.textureColorArg2Source = colour_src;
        bl.textureColorOperation = textured && !car ? kOpModulate : kOpSelectArg1;
        bl.textureAlphaArg1Source = textured ? kArgTexture : colour_src;
        bl.textureAlphaArg2Source = colour_src;
        bl.textureAlphaOperation = textured && !car ? kOpModulate : kOpSelectArg1;
        bl.writeMask = 0xF;
        bl.alphaTestCompareOp = kCmpAlways;
        bl.srcColorBlendFactor = kBlendOne;
        bl.dstColorBlendFactor = kBlendZero;
        bl.srcAlphaBlendFactor = kBlendOne;
        bl.dstAlphaBlendFactor = kBlendZero;
        // the track's prelit vertex colours: baked light (left out of the albedo), or with B3_REMIX_TINT (the default)
        // their hue alone, kept as albedo (finish_vertices)
        bl.isVertexColorBakedLighting = track && !tint_ && !inst ? 1 : 0;
        // the alpha test: TEST_1 for track draws (ATE bit 0, ATST bits 1-3, AREF bits 4-11, AFAIL bits 12-13; mesh.frag),
        // alpha_ref for Blend::kAlphaTest. AFAIL other than KEEP writes the pixel anyway (to some buffers): no discard.
        // The GS alpha byte is texture x vertex alpha in 0..0x80; Remix's is 0..255 of the same product
        const bool gs_ate = track && (it.gs_test & 1) != 0 && (it.gs_test >> 12 & 3) == 0;
        const std::uint32_t atst = it.gs_test >> 1 & 7;
        if (it.blend == Blend::kAlphaTest) {
            bl.alphaTestEnabled = 1;
            bl.alphaTestCompareOp = kCmpGreaterEqual;
            bl.alphaTestReferenceValue = std::uint8_t(std::clamp(it.alpha_ref, 0.0f, 1.0f) * 255.0f + 0.5f);
        } else if (gs_ate && !unblended(kind) && !cutout) {
            // ATST: NEVER ALWAYS LESS LEQUAL EQUAL GEQUAL GREATER NOTEQUAL -> VkCompareOp
            static constexpr std::uint32_t kAtst[8] = {0, 7, 1, 3, 2, 6, 4, 5};
            if (atst == 0) { ++skipped_[kSkipNoMesh]; return; }   // every pixel dropped
            const std::uint32_t ab = !blended && (atst == 5 || atst == 6) && textured
                                         ? (inst ? std::uint32_t(std::clamp(it.instance[3], 0.0f, 255.0f)) : vertex_alpha(it)) : 0u;
            if (ab > 0) {
                // an opaque draw tested GEQUAL / GREATER (the trees, bushes, fences): the GS keeps texels where
                // floor(texture alpha x the vertex alpha byte) passes, so the test goes on the texture's alpha alone with
                // the reference divided by that byte. The surface's own alpha then stays the texture's: Remix reads it
                // beyond the test too (opacity micromaps, any-hit rays), and a placement alpha of 4 / 128 left the cards
                // nearly see-through there.
                const std::uint32_t need = (it.gs_test >> 4 & 0xFF) + (atst == 6 ? 1u : 0u);
                bl.textureAlphaArg1Source = kArgTexture;
                bl.textureAlphaOperation = kOpSelectArg1;
                bl.alphaTestEnabled = 1;
                bl.alphaTestCompareOp = kAtst[5];
                bl.alphaTestReferenceValue = std::uint8_t(std::clamp<std::uint32_t>((need * 255 + ab - 1) / ab, need ? 1u : 0u, 255u));
            } else if (atst != 1) {
                // the GS tests the alpha byte floor(product x 128): GREATER AREF is GEQUAL AREF + 1 and LEQUAL AREF is
                // LESS AREF + 1 on the product (a tree card's GREATER 0 keeps only texels the byte reaches 1 on, not the
                // faint fringe the mips spread round its leaves)
                std::uint32_t op = kAtst[atst], aref = it.gs_test >> 4 & 0xFF;
                if (atst == 6) { op = kAtst[5]; ++aref; }        // GREATER -> GEQUAL
                else if (atst == 3) { op = kAtst[2]; ++aref; }   // LEQUAL -> LESS
                bl.alphaTestEnabled = 1;
                bl.alphaTestCompareOp = op;
                bl.alphaTestReferenceValue = std::uint8_t(std::min<std::uint32_t>(255, (aref * 255 + 127) / 128));
            }
        }
        if (cutout) {
            // the shape is the texture's alpha alone (the vertex or placement alpha fades the GS's blend, not the shape);
            // kept where it is at least half, or above the draw's own GEQUAL / GREATER test when that is stricter
            bl.textureAlphaArg1Source = kArgTexture;
            bl.textureAlphaOperation = kOpSelectArg1;
            bl.alphaTestEnabled = 1;
            bl.alphaTestCompareOp = kCmpGreaterEqual;
            std::uint32_t ref = 128;
            if (gs_ate && (atst == 5 || atst == 6))
                ref = std::max<std::uint32_t>(ref, std::min<std::uint32_t>(255, ((it.gs_test >> 4 & 0xFF) + (atst == 6 ? 1 : 0)) * 255 / 128));
            bl.alphaTestReferenceValue = std::uint8_t(ref);
            ++drawn_cutouts_;
            // a layer on the ground (road markings, the track's decals) lifted off the road (B3_REMIX_DECAL_LIFT, m):
            // exactly coplanar, the ray meets the road first
            if (on_ground) { ii.transform.matrix[1][3] += decal_lift_; ++drawn_decals_; }
        } else if (blended && !unblended(kind)) {
            bl.alphaBlendEnabled = 1;
            bl.srcColorBlendFactor = kBlendSrcAlpha;
            bl.dstColorBlendFactor = additive ? kBlendOne : kBlendInvSrcAlpha;
            bl.colorBlendOp = kBlendOpAdd;
            bl.srcAlphaBlendFactor = kBlendOne;
            bl.dstAlphaBlendFactor = kBlendZero;
            bl.alphaBlendOp = kBlendOpAdd;
            if (fix) {
                // ALPHA C = FIX: the blend by the constant (the texture's alpha still shapes it when the draw tests alpha)
                bl.tFactor = (bl.tFactor & 0x00FFFFFFu) | std::uint32_t(std::clamp(it.blend_fix, 0.0f, 1.0f) * 255.0f + 0.5f) << 24;
                bl.textureAlphaArg1Source = gs_ate && textured ? kArgTexture : kArgTFactor;
                bl.textureAlphaArg2Source = kArgTFactor;
                bl.textureAlphaOperation = gs_ate && textured ? kOpModulate : kOpSelectArg1;
            }
            // a blended layer on the ground (road markings, the track's decals) lies on the road's own faces
            if (on_ground) {
                // lifted off the road (B3_REMIX_DECAL_LIFT, m): exactly coplanar, the ray meets the road first and the
                // layer's blend never runs
                ii.transform.matrix[1][3] += decal_lift_;
                if (decals_) ii.categoryFlags |= REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC;
                ++drawn_decals_;
            }
        }
        if (dump_) dump_draw(it, inst, fix, on_ground, cutout, bl);
        remixapi_InstanceInfoMaterialOverrideEXT mo = {};
        mo.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
        mo.material = mat;
        if (material_override_) { mo.pNext = &bl; ii.pNext = &mo; }
        else ii.pNext = &bl;
        // a piece of the track: registered once, not sent again while nothing about it changes (the sea's waves move: as before;
        // a flag shows another picture every few frames: never kept, like a thing that moves)
        if (!(retain_now_ && track && kind != MatKind::kSea && !(ii.categoryFlags & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY) &&
              static_.take(ii, bl, mat, !at_origin(it.model) || is_flag(it)))) {
            remix_.DrawInstance(&ii);
            if (moving_log_ && track && !at_origin(it.model)) moving_line(it, false);
        }
        ++drawn_;
        if (car) ++drawn_cars_;
        if ((kind == MatKind::kPaint || (kind == MatKind::kGlass && car)) && rain_ && beads_ && !damaged) draw_beads(it, ii.transform);
    }

    // weather (§38): beads of water on a wet car's paint, as car.frag draws them (4 cm cells in the part's space, a bead
    // in 22 % of them on faces turned up, fewer on the sides (x 0.35 .. 1 by the face's upward share), each 0.24 .. 0.42 of
    // a cell across its radius) -- here as real drops: low domes on the part's faces, made once per part mesh from its
    // triangles (seeded by the triangle, so the same each frame), placed with the part; on the windows too, as the game
    // shows them there. Their material is clear water (thin-walled, IOR 1.33). At their real size (1 to 1.7 cm) they are
    // below a pixel at the render resolution a few metres away: remix-50-rain showed faint bumps on the roof, and a
    // glossy near-white (albedo 0.8, roughness 0.05; remix-51-rain) did not show at all.
    // Cars beyond B3_REMIX_BEADS_FAR (m) get none (car.frag fades beads below a pixel). Not on a damaged part (its
    // faces moved). The bead mesh's key is the part's content with "beads": a mesh of its own, not the game's geometry.
    void draw_beads(const DrawItem& it, const remixapi_Transform& xf) {
        const float d[3] = {xf.matrix[0][3] - cam_eye_[0], xf.matrix[1][3] - cam_eye_[1], xf.matrix[2][3] - cam_eye_[2]};
        if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > beads_far_ * beads_far_) return;
        RangeKey rk{it.vertices, it.indices, it.first_index, it.index_count};
        const auto r = ranges_.find(rk);
        if (r == ranges_.end()) return;
        const std::uint64_t key = nonzero(fnv("beads", 5, r->second));
        auto b = bead_meshes_.find(key);
        if (b == bead_meshes_.end()) {
            std::vector<remixapi_HardcodedVertex> verts, out;
            std::vector<std::uint32_t> idx, oidx;
            std::uint64_t content = 0;
            remixapi_MeshHandle h = nullptr;
            if (gather(it, verts, idx, content)) {
                make_beads(verts, idx, out, oidx);
                if (!oidx.empty()) h = create_mesh(key, out, oidx, bead_material(), false);
                if (names_) logf("beads 0x%016llX: %zu drops", static_cast<unsigned long long>(key), oidx.size() / kBeadTris / 3);
            }
            b = bead_meshes_.emplace(key, h).first;
        }
        if (!b->second) return;
        remixapi_InstanceInfo ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = b->second;
        ii.doubleSided = 1;
        ii.transform = xf;
        remix_.DrawInstance(&ii);
        ++drawn_beads_;
    }

    static constexpr int kBeadSeg = 6;                       // the dome's sides
    static constexpr std::size_t kBeadTris = 3 * kBeadSeg;   // a ring of quads (2 x 6) and the cap (6)
    static void make_beads(const std::vector<remixapi_HardcodedVertex>& V, const std::vector<std::uint32_t>& I,
                           std::vector<remixapi_HardcodedVertex>& out, std::vector<std::uint32_t>& idx) {
        constexpr float kCell = 0.04f;   // car.frag: 4 cm cells
        auto h32 = [](std::uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; };
        auto u01 = [](std::uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); };
        for (std::size_t t = 0; t + 2 < I.size(); t += 3) {
            const float* a = V[I[t]].position; const float* b = V[I[t + 1]].position; const float* c = V[I[t + 2]].position;
            const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (nl < 1e-9f) continue;
            const float area = 0.5f * nl;
            for (float& x : n) x /= nl;
            // the side the vertex normals face (the outside)
            const float* vn = V[I[t]].normal;
            if (n[0] * vn[0] + n[1] * vn[1] + n[2] * vn[2] < 0) for (float& x : n) x = -x;
            const float up = 0.35f + 0.65f * std::clamp((n[1] + 0.2f) / 1.0f, 0.0f, 1.0f);   // (smoothstep's ramp, linear)
            if (n[1] < -0.3f) continue;   // (faces turned down: no beads)
            const float expect = area / (kCell * kCell) * 0.22f * up;
            std::uint32_t h = h32(std::uint32_t(t) * 2654435761u + 7u);
            int count = int(expect);
            if (u01(h) < expect - float(count)) ++count;
            // the dome's frame on the face
            float tx[3] = {e1[0], e1[1], e1[2]};
            const float tl = std::sqrt(tx[0] * tx[0] + tx[1] * tx[1] + tx[2] * tx[2]);
            for (float& x : tx) x /= tl;
            const float ty[3] = {n[1] * tx[2] - n[2] * tx[1], n[2] * tx[0] - n[0] * tx[2], n[0] * tx[1] - n[1] * tx[0]};
            for (int k = 0; k < count && out.size() < 600000; ++k) {
                h = h32(h + 0x9E3779B9u);
                float s = u01(h), q = u01(h32(h ^ 0x5bd1e995u));
                if (s + q > 1.0f) { s = 1.0f - s; q = 1.0f - q; }
                const float r = kCell * (0.24f + 0.18f * u01(h32(h + 11u)));
                const float ht = 0.45f * r;
                float ctr[3];
                for (int l = 0; l < 3; ++l) ctr[l] = a[l] + s * e1[l] + q * e2[l] + n[l] * 0.0005f;
                const std::uint32_t base = std::uint32_t(out.size());
                auto vert = [&](float ring, float hgt, float ang) {
                    remixapi_HardcodedVertex v = {};
                    const float cs = std::cos(ang), sn = std::sin(ang);
                    float nn[3];
                    for (int l = 0; l < 3; ++l) {
                        v.position[l] = ctr[l] + (tx[l] * cs + ty[l] * sn) * ring + n[l] * hgt;
                        // a sphere cap's normal: from the centre below the face
                        nn[l] = (tx[l] * cs + ty[l] * sn) * ring + n[l] * (hgt + (r * r - ht * ht) / (2.0f * ht));
                    }
                    const float l2 = std::sqrt(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
                    for (int l = 0; l < 3; ++l) v.normal[l] = nn[l] / l2;
                    v.color = 0xFFFFFFFFu;
                    out.push_back(v);
                };
                for (int j = 0; j < kBeadSeg; ++j) vert(r, 0.0f, 6.2831853f * float(j) / kBeadSeg);
                for (int j = 0; j < kBeadSeg; ++j) vert(0.6f * r, 0.8f * ht, 6.2831853f * (float(j) + 0.5f) / kBeadSeg);
                vert(0.0f, ht, 0.0f);
                for (int j = 0; j < kBeadSeg; ++j) {
                    const std::uint32_t a0 = base + j, a1 = base + (j + 1) % kBeadSeg;
                    const std::uint32_t b0 = base + kBeadSeg + j, b1 = base + kBeadSeg + (j + 1) % kBeadSeg;
                    const std::uint32_t top = base + 2 * kBeadSeg;
                    for (std::uint32_t v : {a0, a1, b0, a1, b1, b0, b0, b1, top}) idx.push_back(v);
                }
            }
        }
    }

    remixapi_MaterialHandle bead_material() {
        if (bead_mat_) return bead_mat_;
        remixapi_MaterialInfoTranslucentEXT w = {};
        w.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT;
        w.refractiveIndex = 1.33f;
        w.transmittanceColor = {0.97f, 0.98f, 1.0f};
        w.transmittanceMeasurementDistance = 0.01f;
        w.thinWallThickness_hasvalue = 1;
        w.thinWallThickness_value = 0.004f;
        remixapi_MaterialInfo mi = {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
        mi.pNext = &w;
        mi.hash = nonzero(fnv("b3 water beads", 14));
        mi.emissiveIntensity = 0.0f;
        mi.emissiveColorConstant = {0.0f, 0.0f, 0.0f};
        mi.spriteSheetRow = 1;
        mi.spriteSheetCol = 1;
        mi.filterMode = 1;
        mi.wrapModeU = 1;
        mi.wrapModeV = 1;
        if (remix_.CreateMaterial(&mi, &bead_mat_) != REMIXAPI_ERROR_CODE_SUCCESS) bead_mat_ = nullptr;
        return bead_mat_;
    }

    // B3_REMIX_HUD=1: the 2D stage drawn by the inner device over black and over a grey that the present pass doubles to
    // white, its coverage recovered from the two (alpha = 1 - (white - black)), and sent as a screen overlay.
    // The FrameParams the 2D stage is drawn with: no 3D pass runs over the empty scene; `white` the grey clear
    static FrameParams hud_params(const FrameParams& fp, bool white) {
        FrameParams o = fp;
        o.clear[0] = o.clear[1] = o.clear[2] = 0;
        o.clear[3] = 0;
        o.bloom.on = false;
        o.dblur.amount = 0;
        o.blur.amount = 0;
        o.sun_sprites.clear();
        // no 3D items here: none of the 3D passes is to run over the empty scene
        o.night.on = false;
        o.dof.on = false;
        o.motion.on = false;
        o.drops.count = 0;
        o.surface = FrameParams::Surface{};
        o.road_refl.level = 0;
        o.sun_shadow.on = false;
        o.specular[0] = o.specular[1] = o.specular[2] = 0;
        o.mirror_x = false;
        if (white) {
            const float g = o.present_scale > 0 ? 1.0f / o.present_scale : 1.0f;
            o.clear[0] = o.clear[1] = o.clear[2] = g;
        }
        return o;
    }

    // B3_REMIX_HUD_PATH=old: both pictures drawn and waited for in this frame (two GPU stalls a frame), composed in two
    // passes over the frame. Kept for comparison runs.
    void draw_hud_old(const FrameParams& fp, const std::vector<DrawItem>& overlay, int w, int h) {
        const std::uint64_t t0 = SDL_GetPerformanceCounter();
        if (!inner_->draw_offscreen(w, h, hud_params(fp, false), overlay, hud_black_)) return;
        if (!inner_->draw_offscreen(w, h, hud_params(fp, true), overlay, hud_white_)) return;
        const std::uint64_t t1 = SDL_GetPerformanceCounter();
        hud_t_.draw += t1 - t0;
        const std::size_t n = std::size_t(w) * std::size_t(h);
        if (hud_black_.size() < n * 4 || hud_white_.size() < n * 4) return;
        hud_px_.resize(n * 4);
        // the "white" clear does not come out at 255 (the present pass's grading and output scale): the empty pixels'
        // difference, the largest in the frame, is full transparency (else the overlay darkens the whole picture)
        int d0 = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint8_t* b = &hud_black_[i * 4];
            const std::uint8_t* wt = &hud_white_[i * 4];
            d0 = std::max(d0, (int(wt[0]) - int(b[0]) + int(wt[1]) - int(b[1]) + int(wt[2]) - int(b[2])) / 3);
        }
        if (flat_ || d0 < 32) {   // a stage of its own, or one that covers the whole screen (no empty pixel): opaque
            hud_opaque(hud_black_.data(), n, hud_px_);
            if (remix_.DrawScreenOverlay) remix_.DrawScreenOverlay(hud_px_.data(), std::uint32_t(w), std::uint32_t(h), REMIXAPI_FORMAT_R8G8B8A8_UNORM, 1.0f);
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint8_t* b = &hud_black_[i * 4];
            const std::uint8_t* wt = &hud_white_[i * 4];
            const int diff = (int(wt[0]) - int(b[0]) + int(wt[1]) - int(b[1]) + int(wt[2]) - int(b[2])) / 3;
            int a = 255 - diff * 255 / d0;
            a = std::clamp(a, 0, 255);
            std::uint8_t* d = &hud_px_[i * 4];
            for (int c = 0; c < 3; ++c) d[c] = a > 0 ? std::uint8_t(std::min(255, int(b[c]) * 255 / a)) : 0;
            d[3] = std::uint8_t(a);
        }
        const std::uint64_t t2 = SDL_GetPerformanceCounter();
        hud_t_.compose += t2 - t1;
        ++hud_t_.composed;
        if (remix_.DrawScreenOverlay) remix_.DrawScreenOverlay(hud_px_.data(), std::uint32_t(w), std::uint32_t(h), REMIXAPI_FORMAT_R8G8B8A8_UNORM, 1.0f);
        hud_t_.upload += SDL_GetPerformanceCounter() - t2;
    }

    // B3_REMIX_HUD_PATH=new (the default): the two pictures go to the GPU with their read-backs (picture_begin) and are
    // read a frame or two later, once their fences have passed, by a thread of its own (b3gfx_remix_hud.h), so the HUD
    // shows two or three frames late and the frame waits neither for the GPU nor for the composition (6.6 ms at 3440x1366). Nothing is drawn again while the 2D stage is unchanged
    // (hud_signature; at least every 30th frame anyway). The screen overlay itself is
    // sent every frame (the runtime shows it for one frame only).
    struct HudPending { int black = 0, white = 0; std::uint64_t frame = 0; bool flat = false; };
    // the 2D stage's signature: its draws, the content of the buffers they read (dynamic ones by their data, others by
    // id) and the output's size; textures by id and their update count
    std::uint64_t hud_signature(const FrameParams& fp, const std::vector<DrawItem>& overlay, int w, int h) {
        std::uint64_t x = fnv(&w, sizeof w);
        x = fnv(&h, sizeof h, x);
        x = fnv(&fp.present_scale, sizeof fp.present_scale, x);
        for (const DrawItem& it : overlay) {
            x = fnv(&it.vertices, sizeof it.vertices, x);
            x = fnv(&it.indices, sizeof it.indices, x);
            x = fnv(&it.first_index, sizeof it.first_index, x);
            x = fnv(&it.index_count, sizeof it.index_count, x);
            x = fnv(&it.texture, sizeof it.texture, x);
            x = fnv(&it.blend, sizeof it.blend, x);
            x = fnv(it.tint, sizeof it.tint, x);
            x = fnv(it.model, sizeof it.model, x);
            x = fnv(&it.alpha_ref, sizeof it.alpha_ref, x);
            x = fnv(&it.blend_fix, sizeof it.blend_fix, x);
            x = fnv(&it.gs_test, sizeof it.gs_test, x);
            x = fnv(&it.uv_scroll, sizeof it.uv_scroll, x);
            const std::uint8_t flags[4] = {std::uint8_t(it.textured), std::uint8_t(it.cull), std::uint8_t(it.overlay_blend), std::uint8_t(it.overlay_ztest)};
            x = fnv(flags, sizeof flags, x);
            const auto tv = tex_updates_.find(it.texture);
            if (tv != tex_updates_.end()) x = fnv(&tv->second, sizeof tv->second, x);
            std::uint32_t lo = 0, hi = 0xFFFFFFFFu;
            const auto ib = dyn_ibs_.find(it.indices);
            if (ib != dyn_ibs_.end() && dynamic_.count(it.indices | kIndexBit)) {
                const auto& I = ib->second;
                const std::size_t a = std::min<std::size_t>(it.first_index, I.size());
                const std::size_t b = std::min<std::size_t>(std::size_t(it.first_index) + it.index_count, I.size());
                if (b > a) {
                    x = fnv(&I[a], (b - a) * sizeof I[0], x);
                    lo = *std::min_element(I.begin() + std::ptrdiff_t(a), I.begin() + std::ptrdiff_t(b));
                    hi = *std::max_element(I.begin() + std::ptrdiff_t(a), I.begin() + std::ptrdiff_t(b));
                }
            }
            const auto vb = dyn_vbs_.find(it.vertices);
            if (vb != dyn_vbs_.end() && dynamic_.count(it.vertices)) {
                const auto& V = vb->second;
                const std::size_t a = std::min<std::size_t>(lo, V.size());
                const std::size_t b = hi == 0xFFFFFFFFu ? V.size() : std::min<std::size_t>(std::size_t(hi) + 1, V.size());
                if (b > a) x = fnv(&V[a], (b - a) * sizeof V[0], x);
            }
        }
        return x;
    }
    void hud_drop_pending() {
        hud_worker_.finish();   // it reads the pair's memory
        if (hud_job_.black) hud_ring_.push_back(hud_job_);
        hud_job_ = HudPending{};
        for (const HudPending& p : hud_ring_) { inner_->picture_drop(p.black); inner_->picture_drop(p.white); }
        hud_ring_.clear();
        hud_new_valid_ = false;
        hud_sig_begun_ = 0;
    }
    void draw_hud_new(const FrameParams& fp, const std::vector<DrawItem>& overlay, int w, int h) {
        const std::uint64_t t0 = SDL_GetPerformanceCounter();
        const std::size_t n = std::size_t(w) * std::size_t(h);
        // a new size, or no HUD drawn last frame (a menu without one, the other path): nothing older is shown
        if (w != hud_new_w_ || h != hud_new_h_ || frames_ != hud_new_last_ + 1) { hud_drop_pending(); hud_new_w_ = w; hud_new_h_ = h; }
        hud_new_last_ = frames_;
        const std::uint64_t sig = hud_signature(fp, overlay, w, h);
        const bool stale = sig != hud_sig_begun_ || frames_ - hud_begun_frame_ >= 30;
        if (stale && hud_ring_.size() < 3) {
            HudPending p;
            p.black = inner_->picture_begin(w, h, hud_params(fp, false), overlay);
            p.white = p.black ? inner_->picture_begin(w, h, hud_params(fp, true), overlay) : 0;
            if (p.black && p.white) {
                p.frame = frames_;
                p.flat = flat_;
                hud_ring_.push_back(p);
                hud_sig_begun_ = sig;
                hud_begun_frame_ = frames_;
            } else if (p.black) {
                inner_->picture_drop(p.black);
            }
        } else if (!stale) {
            ++hud_t_.skipped;
        }
        const std::uint64_t t1 = SDL_GetPerformanceCounter();
        hud_t_.draw += t1 - t0;
        // the overlay the other thread has finished since the last frame, then the newest pair whose GPU work is done
        // (the white one is submitted after the black one) for it to work on; older pairs are not needed any more
        if (hud_worker_.finished()) {
            hud_new_valid_ = hud_worker_.take(hud_new_px_);
            hud_new_flat_ = hud_job_.flat;
            hud_t_.lag += frames_ - hud_job_.frame;
            ++hud_t_.taken;
            ++hud_t_.composed;
            inner_->picture_drop(hud_job_.black);
            inner_->picture_drop(hud_job_.white);
            hud_job_ = HudPending{};
        }
        if (hud_job_.black == 0) {
            for (std::size_t k = hud_ring_.size(); k-- > 0;) {
                const HudPending p = hud_ring_[k];
                const std::uint8_t *wt = nullptr, *bk = nullptr;
                const int r = inner_->picture_map(p.white, wt);
                if (r == 0) continue;
                const bool ok = r > 0 && inner_->picture_map(p.black, bk) > 0;
                for (std::size_t j = 0; j <= k; ++j) {
                    if (j == k && ok) break;
                    inner_->picture_drop(hud_ring_.front().black);
                    inner_->picture_drop(hud_ring_.front().white);
                    hud_ring_.pop_front();
                }
                if (ok) {
                    hud_ring_.pop_front();
                    hud_job_ = p;
                    hud_worker_.start(bk, wt, n, p.flat);
                }
                break;
            }
        }
        const std::uint64_t t2 = SDL_GetPerformanceCounter();
        hud_t_.wait += t2 - t1;
        if (flat_ && !(hud_new_valid_ && hud_new_flat_)) {   // the first frames of a film or menu: black until its own picture is there
            hud_px_.assign(n * 4, 0);
            for (std::size_t i = 0; i < n; ++i) hud_px_[i * 4 + 3] = 255;
            if (remix_.DrawScreenOverlay) remix_.DrawScreenOverlay(hud_px_.data(), std::uint32_t(w), std::uint32_t(h), REMIXAPI_FORMAT_R8G8B8A8_UNORM, 1.0f);
            return;
        }
        if (hud_new_valid_ && hud_new_px_.size() == n * 4 && remix_.DrawScreenOverlay)
            remix_.DrawScreenOverlay(hud_new_px_.data(), std::uint32_t(w), std::uint32_t(h), REMIXAPI_FORMAT_R8G8B8A8_UNORM, 1.0f);
        const std::uint64_t t3 = SDL_GetPerformanceCounter();
        hud_t_.upload += t3 - t2;
        hud_t_.worst = std::max(hud_t_.worst, t3 - t0);
        ++hud_log_frames_;
        const double f = double(SDL_GetPerformanceFrequency());
        if (hud_log_from_ == 0) hud_log_from_ = t3;
        if (!(hud_cycle_s_ > 0) && double(t3 - hud_log_from_) > 30.0 * f) {   // its cost on this thread, every 30 s
            const double k = 1000.0 / f / double(hud_log_frames_);
            logf("HUD %dx%d: ms per frame draw %.2f, hand-over %.2f, upload %.2f, worst frame %.2f; %llu overlays in %llu frames, %.1f frames late", w, h,
                 double(hud_t_.draw) * k, double(hud_t_.wait) * k, double(hud_t_.upload) * k, double(hud_t_.worst) * 1000.0 / f,
                 static_cast<unsigned long long>(hud_t_.composed), static_cast<unsigned long long>(hud_log_frames_),
                 hud_t_.taken ? double(hud_t_.lag) / double(hud_t_.taken) : 0.0);
            hud_t_ = HudTimes{};
            hud_log_from_ = t3;
            hud_log_frames_ = 0;
        }
    }

    // B3_REMIX_HUD_DUMP=<folder>: once, in the first frame with a HUD after 20 s, both paths' composed overlays of the
    // same frame written there as PAM (RGBA) files, hud_old.pam and hud_new.pam, and their largest difference logged
    void hud_dump(const FrameParams& fp, const std::vector<DrawItem>& overlay, int w, int h) {
        hud_dumped_ = true;
        const std::size_t n = std::size_t(w) * std::size_t(h);
        std::vector<std::uint8_t> b0, w0, b1, w1, oldpx, newpx;
        if (!inner_->draw_offscreen(w, h, hud_params(fp, false), overlay, b0) || !inner_->draw_offscreen(w, h, hud_params(fp, true), overlay, w0)) return;
        // the old path's composition, as draw_hud_old does it
        int d0 = 0;
        for (std::size_t i = 0; i < n; ++i)
            d0 = std::max(d0, (int(w0[i * 4]) - int(b0[i * 4]) + int(w0[i * 4 + 1]) - int(b0[i * 4 + 1]) + int(w0[i * 4 + 2]) - int(b0[i * 4 + 2])) / 3);
        if (d0 < 32) return;
        oldpx.resize(n * 4);
        for (std::size_t i = 0; i < n; ++i) {
            const int diff = (int(w0[i * 4]) - int(b0[i * 4]) + int(w0[i * 4 + 1]) - int(b0[i * 4 + 1]) + int(w0[i * 4 + 2]) - int(b0[i * 4 + 2])) / 3;
            const int a = std::clamp(255 - diff * 255 / d0, 0, 255);
            for (int c = 0; c < 3; ++c) oldpx[i * 4 + std::size_t(c)] = a > 0 ? std::uint8_t(std::min(255, int(b0[i * 4 + std::size_t(c)]) * 255 / a)) : 0;
            oldpx[i * 4 + 3] = std::uint8_t(a);
        }
        // the new path's: the same frame through picture_begin / picture_take and the one-pass composition
        const int ib = inner_->picture_begin(w, h, hud_params(fp, false), overlay);
        const int iw = ib ? inner_->picture_begin(w, h, hud_params(fp, true), overlay) : 0;
        if (!ib || !iw || inner_->picture_take(iw, w1, true) <= 0 || inner_->picture_take(ib, b1, true) <= 0) {
            if (ib) inner_->picture_drop(ib);
            if (iw) inner_->picture_drop(iw);
            return;
        }
        HudComposer().compose(b1.data(), w1.data(), n, newpx);
        int worst = 0;
        std::size_t differ = 0;
        for (std::size_t i = 0; i < n * 4; ++i) {
            const int d = std::abs(int(oldpx[i]) - int(newpx[i]));
            worst = std::max(worst, d);
            differ += d > 0;
        }
        auto write = [&](const char* name, const std::vector<std::uint8_t>& px) {
            const std::string path = hud_dump_dir_ + "/" + name;
            if (FILE* f = std::fopen(path.c_str(), "wb")) {
                std::fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
                std::fwrite(px.data(), 1, px.size(), f);
                std::fclose(f);
            }
        };
        write("hud_old.pam", oldpx);
        write("hud_new.pam", newpx);
        logf("HUD dump: frame %llu, old and new composed overlays written to %s; %zu of %zu channel values differ, largest by %d",
             static_cast<unsigned long long>(frames_), hud_dump_dir_.c_str(), differ, n * 4, worst);
    }

    static std::string local_time() {
        SYSTEMTIME st;
        GetLocalTime(&st);
        char b[16];
        std::snprintf(b, sizeof b, "%02u:%02u:%02u.%03u", unsigned(st.wHour), unsigned(st.wMinute), unsigned(st.wSecond), unsigned(st.wMilliseconds));
        return b;
    }
    // the HUD path for this frame: B3_REMIX_HUD_PATH, or with B3_REMIX_HUD_CYCLE=<seconds> off / old / new in turn, a
    // window of that many seconds each from the first frame with a HUD over a 3D scene; each window's numbers logged at
    // its end ("HUD window ...", local time, the same clock as the runtime's [Perf] lines)
    int hud_mode(bool live) {
        if (!(hud_cycle_s_ > 0)) return hud_path_;
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double f = double(SDL_GetPerformanceFrequency());
        if (hud_cycle_start_ == 0) {
            if (!live) return kHudOff;
            hud_cycle_start_ = now;
            hud_window_ = 0;
            hud_win_frames_ = 0;
            hud_win_ms_.clear();
            hud_t_ = HudTimes{};
            logf("HUD window 0 (%s) starts at %s", kHudNames[kHudCycle[0]], local_time().c_str());
        }
        const int win = int(double(now - hud_cycle_start_) / f / double(hud_cycle_s_));
        if (win != hud_window_) {
            hud_window_log(f);
            hud_window_ = win;
            const int m = kHudCycle[win % 3];
            if (m != kHudNew) hud_drop_pending();
            logf("HUD window %d (%s) starts at %s", win, kHudNames[m], local_time().c_str());
        }
        return kHudCycle[hud_window_ % 3];
    }
    void hud_window_log(double f) {
        std::vector<float> ms = hud_win_ms_;
        std::sort(ms.begin(), ms.end());
        double sum = 0;
        for (float v : ms) sum += v;
        const double mean = ms.empty() ? 0.0 : sum / double(ms.size());
        const float p95 = ms.empty() ? 0.0f : ms[std::min(ms.size() - 1, ms.size() * 95 / 100)];
        const double fr = std::max<double>(1.0, double(hud_win_frames_));
        auto per = [&](std::uint64_t t) { return double(t) * 1000.0 / f / fr; };
        logf("HUD window %d (%s) ends at %s: %llu frames, %.1f fps, frame ms mean %.2f p95 %.2f; HUD CPU ms/frame: draw+submit %.2f, "
             "take/wait %.2f, compose %.2f, overlay upload %.2f; %llu composed, %llu unchanged frames, mean lag %.2f frames",
             hud_window_, kHudNames[kHudCycle[hud_window_ % 3]], local_time().c_str(), static_cast<unsigned long long>(hud_win_frames_),
             mean > 0 ? 1000.0 / mean : 0.0, mean, double(p95), per(hud_t_.draw), per(hud_t_.wait), per(hud_t_.compose), per(hud_t_.upload),
             static_cast<unsigned long long>(hud_t_.composed), static_cast<unsigned long long>(hud_t_.skipped),
             hud_t_.taken ? double(hud_t_.lag) / double(hud_t_.taken) : 0.0);
        hud_win_frames_ = 0;
        hud_win_ms_.clear();
        hud_t_ = HudTimes{};
    }
    // Remix draws a frame (and the screen overlay in it) only with a valid camera and something to trace. Films, menus and
    // loading screens have neither: a fixed camera far above the tracks and one small black quad before it, all of it
    // under the opaque 2D stage.
    void flat_scene(int w, int h) {
        if (!flat_mesh_) {
            remixapi_MaterialInfoOpaqueEXT op = {};
            op.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
            op.albedoConstant = {0.0f, 0.0f, 0.0f};
            op.opacityConstant = 1.0f;
            op.roughnessConstant = 1.0f;
            op.alphaTestType = 7;
            remixapi_MaterialInfo mi = {};
            mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
            mi.pNext = &op;
            mi.hash = nonzero(fnv("b3 flat stage", 13));
            mi.spriteSheetRow = 1;
            mi.spriteSheetCol = 1;
            mi.filterMode = 1;
            remixapi_MaterialHandle mat = nullptr;
            if (remix_.CreateMaterial(&mi, &mat) != REMIXAPI_ERROR_CODE_SUCCESS) mat = nullptr;
            std::vector<remixapi_HardcodedVertex> v(4);
            for (int i = 0; i < 4; ++i) {
                v[std::size_t(i)] = {};
                v[std::size_t(i)].position[0] = (i & 1) ? 1.0f : -1.0f;
                v[std::size_t(i)].position[1] = (i & 2) ? 1.0f : -1.0f;
                v[std::size_t(i)].normal[2] = 1.0f;
                v[std::size_t(i)].color = 0xFFFFFFFFu;
            }
            flat_mesh_ = create_mesh(0x464C415453544731ull, v, {0, 1, 3, 0, 3, 2}, mat, false);
            if (!flat_mesh_) return;
            logf("films and menus: shown over an empty scene of their own");
        }
        constexpr float kEye[3] = {0.0f, 3000.0f, 0.0f}, kFwd[3] = {0.0f, 0.0f, -1.0f}, kUp[3] = {0.0f, 1.0f, 0.0f};
        constexpr float zn = 0.1f, zf = 1000.0f, tan_y = 0.5f;
        remixapi_CameraInfo ci = {};
        ci.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
        ci.type = REMIXAPI_CAMERA_TYPE_WORLD;
        float view[16], proj[16] = {};
        mat4_look(kEye, kFwd, kUp, view);
        proj[0] = float(h) / (tan_y * float(w));
        proj[5] = 1.0f / tan_y;
        proj[10] = zf / (zn - zf);
        proj[11] = -1.0f;
        proj[14] = zn * zf / (zn - zf);
        std::memcpy(ci.view, view, sizeof view);
        std::memcpy(ci.projection, proj, sizeof proj);
        remix_.SetupCamera(&ci);
        last_eye_[0] = last_eye_[1] = last_eye_[2] = 1.0e9f;   // the next 3D frame is a camera cut
        have_eye_ = true;
        remixapi_InstanceInfo ii = {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = flat_mesh_;
        ii.doubleSided = 1;
        for (int k = 0; k < 3; ++k) {
            ii.transform.matrix[k][k] = 1.0f;
            ii.transform.matrix[k][3] = kEye[k] + kFwd[k] * 5.0f;
        }
        remix_.DrawInstance(&ii);
    }
    void draw_hud(const FrameParams& fp, const std::vector<DrawItem>& overlay, int w, int h, bool live) {
        const int mode = hud_mode(live && !overlay.empty());
        if (!hud_ || overlay.empty() || w <= 0 || h <= 0) return;
        if (!hud_dump_dir_.empty() && !hud_dumped_ && race_since_ && SDL_GetTicks() - race_since_ >= std::uint64_t(hud_dump_at_s_ * 1000.0f))
            hud_dump(fp, overlay, w, h);
        if (mode == kHudOld) draw_hud_old(fp, overlay, w, h);
        else if (mode == kHudNew) draw_hud_new(fp, overlay, w, h);
    }

    bool frame(const FrameParams& fp, const std::vector<DrawItem>& items, const std::vector<DrawItem>* overlay2, int* pw, int* ph) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        if (pw) *pw = w;
        if (ph) *ph = h;
        if (w <= 0 || h <= 0) return false;
        std::fill(std::begin(skipped_), std::end(skipped_), 0u);
        drawn_ = 0;
        drawn_cars_ = 0;
        drawn_cutouts_ = 0;
        drawn_decals_ = 0;
        drawn_signals_ = 0;
        drawn_rain_ = 0;
        drawn_beads_ = 0;
        lamp_boxes_.clear();
        lenses_ = 0;
        bulbs_ = 0;
        damaged_seen_.clear();
        bool has3d = false;
        for (const DrawItem& it : items) has3d = has3d || !it.overlay;
        if (has3d && camera(fp, w, h)) {
            weather(fp);
            sun(fp);
            const auto st = fp.sun_texture != kNone ? texs_.find(fp.sun_texture) : texs_.end();
            fx_.bloom_gain = grade_brightness_;   // (weather() just sent it: the night's B3_REMIX_NIGHT_BRIGHTNESS)
            if (!fx_.publish(remix_, fp, st != texs_.end() ? st->second.hash : 0) && !sun_sheet_logged_) {
                sun_sheet_logged_ = true;
                logf("post effects: the route's sun corona sheet (texture %016llx) is not in sun_corona_atlas.tsv: no sun glare",
                     static_cast<unsigned long long>(st != texs_.end() ? st->second.hash : 0));
            }
            rain_post_on_ = fp.rain.on && rain_fx_ > 0.0f;
            occluders_.clear();
            scene_time_ = fp.scene_time;
            retain_now_ = retain_this_frame();
            static_.begin();
            for (const DrawItem& it : items) draw_item(it);
            cars_.finish(remix_);
            if (retain_now_) static_.end(remix_);
            if (rain_draw_) { rain_check(fp, *rain_draw_); rain_draw_ = nullptr; }
            {   // the falling rain (b3_rain): the inputs and the camera sent to Remix
                const float cam[4][4] = {{cam_right_[0], cam_right_[1], cam_right_[2], 1.0f / cam_tan_[0]},
                                         {cam_up_[0], cam_up_[1], cam_up_[2], 1.0f / cam_tan_[1]},
                                         {cam_fwd_[0], cam_fwd_[1], cam_fwd_[2], 0.0f},
                                         {cam_eye_[0], cam_eye_[1], cam_eye_[2], 0.0f}};
                fx_.rain(remix_, rain_post_on_ && cam_valid_ ? &fp.rain : nullptr, cam, rain_fx_);
                // the night's stars (b3_stars: the game's own star field, NUMOS's off at night, night_sky)
                const FrameParams::Night& nn = fp.night;
                const bool moon = nn.moon_colour[0] + nn.moon_colour[1] + nn.moon_colour[2] > 0;
                const float mv[4] = {nn.moon_dir[0], nn.moon_dir[1], nn.moon_dir[2], moon ? nn.moon_size : 0.0f};
                fx_.stars(remix_, night_ && game_stars_ && cam_valid_ ? nn.stars : 0.0f, cam, mv);
            }
            point_lights(fp);
        }
        if (hud_) {
            std::vector<DrawItem> ov;
            for (const DrawItem& it : items) if (it.overlay) ov.push_back(it);
            if (overlay2) ov.insert(ov.end(), overlay2->begin(), overlay2->end());
            bool track = false;
            for (const DrawItem& it : items) track = track || (!it.overlay && it.shading == Shading::kTrack);
            if (!(track && !ov.empty())) race_since_ = 0;
            else if (!race_since_) race_since_ = std::max<std::uint64_t>(1, SDL_GetTicks());
            flat_ = !has3d && !ov.empty();
            if (flat_) flat_scene(w, h);
            draw_hud(fp, ov, w, h, has3d);
        }
        const remixapi_ErrorCode e = remix_.Present(nullptr);
        if (loading_mods_) {
            const bool loads = extra_.step(SDL_GetTicks(), loading_mods_());
            if (extra_loading().exchange(loads, std::memory_order_acq_rel) != loads) logf("the new look: %s at %s", loads ? "loading" : "loaded", local_time().c_str());
        }
        {   // the frame interval (the HUD windows' fps and frame times)
            const std::uint64_t pc = SDL_GetPerformanceCounter();
            if (hud_cycle_start_ && last_present_)
                hud_win_ms_.push_back(float(double(pc - last_present_) * 1000.0 / double(SDL_GetPerformanceFrequency())));
            if (hud_cycle_start_) ++hud_win_frames_;
            last_present_ = pc;
        }
        if (e != REMIXAPI_ERROR_CODE_SUCCESS && !present_fail_logged_++) logf("Present failed (error %d)", int(e));
        ++frames_;
        const std::uint64_t now = SDL_GetTicks();
        if (now - stats_ms_ >= 10000) {
            stats_ms_ = now;
            logf("frame %llu: %u instances (%u car parts, %u cutouts, %u on the ground, %u signals, %u rain, %u bead meshes, %u lit lamp lenses, %u lamp bulbs), %zu lights (by source: traffic %u, crashed %u, signal %u, unassigned %u, race car %u, boost %u; night: street %u, headlight beams %u, window textures %u; sea draws %u, chassis parts %u); not sent: HUD/2D %u, sky %u, lines %u, reflection layers %u, effects %u, night passes %u, per-frame buffers %u, "
                 "painted shadows %u, faded copies %u, no mesh %u; %zu meshes, %zu materials, %zu textures; sun elevation %.1f rotation %.1f",
                 static_cast<unsigned long long>(frames_), drawn_, drawn_cars_, drawn_cutouts_, drawn_decals_, drawn_signals_, drawn_rain_, drawn_beads_, lenses_, bulbs_, lights_.size(), light_src_[0], light_src_[1], light_src_[2], light_src_[3], light_src_[4], light_src_[5], night_streets_drawn_, night_heads_drawn_, windows_made_, sea_count_, chassis_count_, skipped_[kSkipOverlay], skipped_[kSkipSky], skipped_[kSkipLine],
                 skipped_[kSkipReflection],
                 skipped_[kSkipEffect], skipped_[kSkipNight], skipped_[kSkipDynamic], skipped_[kSkipBakedShadow], skipped_[kSkipFaded], skipped_[kSkipNoMesh], meshes_.size(),
                 materials_.size(), remix_textures_.size(), double(sun_elev_), double(sun_rot_));
            if (retain_now_) {
                const auto n = static_.take_counts();
                logf("standing draws: %u kept, %u shown; since the last line %u registered, %u shown or hidden, %u refused", n.kept, n.shown, n.made, n.changed, n.refused);
            }
            if (cars_.any()) {
                const auto n = cars_.take_counts();
                logf("remodelled cars: %u parts drawn since the last line, %u of them bent, %u joined ones", n.first, n.second, cars_.take_joined());
            }
            if (street_clear_n_)
                logf("night: street lamps cleared of their heads: %u of %u found a head, mean drop %.2f m (%zu opaque draws this frame)", street_clear_hit_,
                     street_clear_n_, double(street_clear_hit_ ? street_clear_sum_ / float(street_clear_hit_) : 0.0f), occluders_.size());
        }
        return true;
    }

    SDL_Window* window_;
    std::unique_ptr<Device> inner_;
    remixapi_Interface remix_ = {};
    RemixFxPublisher fx_;
    bool sun_sheet_logged_ = false;
    HMODULE dll_ = nullptr;
    bool one_sided_ = false, tint_ = true;
    std::wstring runtime_path_;   // the runtime's d3d9.dll (log_versions)
    bool material_override_ = false, hud_ = false, sky_ = false, sun_ = true, decals_ = true, names_ = true, damage_ = true;
    float sun_rot_offset_ = 0, sun_rot_sign_ = 1;
    float sun_elev_ = -1000, sun_rot_ = -1000;
    float sun_ground_[3] = {0, 0, 0}, grade_tint_[4] = {1, 1, 1, 0}, grade_rain_sat_ = 1;   // the values last sent (sun_light)
    bool route_light_ = true;
    float wet_roughness_ = 0.12f;      // B3_REMIX_WET: the wet road's roughness in the rain (0: dry)
    float wet_albedo_ = 0.5f;          // B3_REMIX_WET_ALBEDO: the wet road's albedo x this (linear; 1: as dry)
    float water_ = 0.45f;              // B3_REMIX_WATER: the water's transmittance per metre (0: as a blended layer)
    // the lamps' glow at night (B3_REMIX_GLOW_NIGHT; the day's 0.6). At 0.01 (remix-72, 74) the traffic signals'
    // white housings stayed white, so they are not this glow, and the frame lost about 1.5 stops (the fixtures and
    // backlit panels light the street): back at the day's level
    float glow_night_ = 0.6f;
    static constexpr std::uint64_t kNightGlow = 0x4E69676874476C77ull;
    static constexpr std::uint64_t kNightCar = 0x4E69676874436172ull;   // (a car's night material: its emissive key)   // (a lamp's night material: its emissive key)
    float rain_fx_ = 2.0f;             // B3_REMIX_RAIN: the falling rain's brightness (0: none)
    // this frame: the b3_rain effect draws the falling rain (FrameParams::rain on, B3_REMIX_RAIN > 0)
    bool rain_post_on_ = false;
    const DrawItem* rain_draw_ = nullptr;   // this frame's rain draw, for the one-time rain_check
    bool rain_checked_ = false;
    bool beads_ = true;            // B3_REMIX_BEADS: water beads on the cars' paint in the rain (draw_beads)
    float beads_far_ = 25.0f;      // B3_REMIX_BEADS_FAR (m): cars farther get none
    std::unordered_map<std::uint64_t, remixapi_MeshHandle> bead_meshes_;
    remixapi_MaterialHandle bead_mat_ = nullptr;
    unsigned drawn_beads_ = 0;
    float f0_scale_ = 1.0f;            // B3_REMIX_F0_SCALE: the surface classes' F0 x this (kSurfaces; 0: none sent)
    bool spec_occ_ = true;             // B3_REMIX_SPEC_OCC: the classes' specular occlusion (read with rtx.specularOcclusion.enable)
    float day_max_ev_ = 2.0f, other_max_ev_ = 16.0f, max_ev_sent_ = -1000.0f;   // B3_REMIX_DAY_MAX_EV: the meter's ceiling by day, and in rain and at night
    bool weather_ = true;              // B3_REMIX_WEATHER: rtx.weather.gameWeather from the race's rain
    bool rain_ = false;                // this frame: the race's rain (FrameParams::Surface::wet > 0)
    bool night_ = false;               // this frame: a night race (FrameParams::Night on and lit; B3_REMIX_NIGHT=0: never)
    bool night_on_ = true, night_sky_sent_ = false;
    bool game_stars_ = true;           // B3_REMIX_GAME_STARS: the game's star field (b3_stars) at night, NUMOS's stars off
    // (round 25) the cars' lamp lenses (CarParams::lamp) glow at their own texture x this x the lens's level, by day,
    // in the rain and at night (B3_REMIX_CAR_LAMP, _RAIN, _NIGHT; 0: none): the exposure differs by about this much
    float car_lamp_[3] = {9.0f, 2.0f, 25.0f};
    static constexpr std::uint64_t kCarLamp = 0x4361724C616D7000ull;   // (a lens's material: its emissive key, + condition << 8 + level)
    bool lamp_bulb_ = true;            // B3_REMIX_LAMP_BULB: a corona light with no lit lens near it gets a small bulb
    float lamp_bulb_radius_ = 0.03f;   // B3_REMIX_LAMP_BULB_RADIUS: its radius (m, at most 0.03)
    std::vector<std::array<float, 6>> lamp_boxes_;   // this frame's lit lenses, world boxes (min, max)
    unsigned bulbs_ = 0, lenses_ = 0;  // this frame's fallback bulbs and lit lenses (the frame log)
    float fixture_glow_night_ = 10.0f;  // B3_REMIX_FIXTURE_GLOW_NIGHT: the light fixtures at night (DrawItem::night_emissive 1: the street lamps' heads)
    static constexpr std::uint64_t kNightFixture = 0x4E69676874466978ull;
    float night_car_ambient_cap_ = 0.25f;   // B3_REMIX_NIGHT_CAR_AMBIENT_CAP: the car glow's linear luminance at most this (white decals)
    float night_gain_[4] = {0.0f, 9.0f, 1.0f, 14.0f};   // (round 14: night gain lifts the green airglow too: the sky and facades went grey-green, remix-58; the moonlight and stars raised on their own)   // night gain (fixed 0), B3_REMIX_NIGHT_MOONLIGHT / _MOON_DISC, stars (fixed 14) (stops)
    float moon_elev_ = -1000.0f, moon_rot_ = -1000.0f;
    float street_scale_ = 150.0f, street_radius_ = 0.25f, headbeam_scale_ = 200.0f;   // B3_REMIX_STREET, _STREET_RADIUS, B3_REMIX_HEADBEAM
    unsigned street_max_ = 160;        // B3_REMIX_STREET_MAX: street lamps lit as lights at most (the near ones first)
    unsigned night_streets_drawn_ = 0, night_heads_drawn_ = 0;
    int weather_sent_ = -1;            // the gameWeather last sent: 0 dry, 1 rain, 2 night
    std::unordered_map<BufferId, std::vector<Vertex>> dyn_vbs_;          // the effect buffers' last contents (the rain)
    std::unordered_map<BufferId, std::vector<std::uint32_t>> dyn_ibs_;
    std::string config_set_;           // B3_REMIX_SET: "rtx.a = v; rtx.b = v" sent once at the start (tests)
    bool config_sent_ = false;
    bool in_showroom_ = false;         // this frame shows the garage
    bool showroom_on_ = true;          // B3_REMIX_SHOWROOM: the garage's light panels
    float showroom_floor_ = 0.07f;     // B3_REMIX_SHOWROOM_FLOOR: the roughness of its floor
    std::string showroom_path_, showroom_text_;
    std::uint64_t showroom_next_ = 0;
    std::vector<showroom::Panel> showroom_rig_;
    std::unordered_map<std::string, remixapi_MaterialHandle> showroom_mats_;
    remixapi_MeshHandle showroom_mesh_ = nullptr;
    bool showroom_logged_ = false;
    std::string live_path_, live_text_;   // B3_REMIX_LIVE: the file, and what was sent of it last
    std::uint64_t live_next_ = 0;
    unsigned drawn_signals_ = 0;
    unsigned drawn_rain_ = 0;
    unsigned light_src_[6] = {};   // the frame's sphere lights by CoronaSource (the stats line)
    remixapi_MeshHandle signal_mesh_ = nullptr;
    std::unordered_map<std::uint32_t, remixapi_MaterialHandle> signal_mats_;
    float tint_strength_ = 0.3f;
    std::string sign_names_;   // B3_REMIX_SIGNS: blended track textures the game shows unlit (the red X markers)
    float sign_glow_ = 2.0f;   // B3_REMIX_SIGN_GLOW: their glow (colour x alpha); 0: lit only
    float night_tint_ = 0.15f;         // B3_REMIX_NIGHT_TINT: at night the grade's tint amount, in the game's night world hue
    float street_warm_ = 2.2f;         // B3_REMIX_STREET_WARM: the street lamps' colour ^ this (2.2: their sRGB tint decoded)
    float moon_colour_[3] = {0.8f, 0.85f, 2.6f};   // B3_REMIX_NIGHT_MOON_COLOUR (0 0 0: the game's moonlight hue x MOON_HUE; round 21: remix-85)
    float street_bounce_ = 0.15f;    // B3_REMIX_NIGHT_STREET_BOUNCE: the street lamps' bounce light (API 1.14)
    bool light_indirect_ = false;    // the runtime reads remixapi_LightInfoIndirectEXT (QueryStructSupport, revision >= 1)
    float night_car_ambient_ = 0.15f;   // B3_REMIX_NIGHT_CAR_AMBIENT: the cars' own colour as emission at night
    float night_brightness_ = 0.2f, grade_brightness_ = 1.0f;   // B3_REMIX_NIGHT_BRIGHTNESS; the value last sent
    // the game's moon hue x this (1: the game's hue, 0: lunar white; above 1 bluer: at 1 the facades stayed grey-green,
    // remix-64), used only when B3_REMIX_NIGHT_MOON_COLOUR is 0 0 0
    static constexpr float kMoonHueAmount = 2.0f;
    float moon_hue_[3] = {-1.0f, -1.0f, -1.0f};   // the moon 0 colour last sent
    bool street_logged_ = false;
    bool night_draws_ = false;          // B3_REMIX_NIGHT_DRAWS (diagnostics)
    std::unordered_set<std::string> night_draws_seen_;
    struct Occluder { RangeKey key; float model[16]; };
    std::vector<Occluder> occluders_;   // this frame's opaque track draws (night only; street_clearance)
    std::unordered_map<RangeKey, std::array<float, 6>, RangeKeyHash> occluder_boxes_;   // their local boxes
    struct StreetClear { float drop; bool hit; std::uint64_t frame; };
    std::unordered_map<std::uint64_t, StreetClear> street_clear_cache_;   // a lamp's drop by its place (cleared per track)
    bool street_clear_ = true;         // B3_REMIX_STREET_CLEAR: a street lamp's light below its own head's mesh
    unsigned street_clear_n_ = 0, street_clear_hit_ = 0;
    float street_clear_sum_ = 0.0f;
    float street_fog_ = 0.25f;         // B3_REMIX_STREET_FOG: the street lamps' light in the haze (volumetricRadianceScale)
    float night_car_lamp_ = 0.25f;     // B3_REMIX_NIGHT_CAR_LAMP: the cars' lamp lights' fixed radiance at night
    float night_signal_lamp_ = 0.005f; // B3_REMIX_NIGHT_SIGNAL_LAMP: a traffic signal's light at night (its glow comes from the bloom)
    float night_tail_ = 0.05f;         // B3_REMIX_NIGHT_TAIL: a red (tail, brake) lamp's at night x this on top
    float sign_glow_night_ = 0.4f;    // B3_REMIX_SIGN_GLOW_NIGHT: the X markers' glow at night (round 14: the night's exposure
                                      // is about 7 stops above the day's, so the day's 2 and the rain's 0.1 glow pink-white)
    float window_glow_ = 0.002f, shop_glow_ = 0.0025f;   // B3_REMIX_WINDOW_GLOW / B3_REMIX_SHOP_GLOW: the night's lit windows and shop fronts
    // the sea (MatKind::kSea): the track's water by its texture names (B3_REMIX_SEA, case-sensitive: the Asia routes'
    // animated frames water, water2 .. water17), an opaque deep-water surface in place of the translucent river water
    std::string sea_names_ = "water,water2,water3,water4,water5,water6,water7,water8,water9,water10,water11,water12,water13,water14,water15,water16,water17";
    float sea_albedo_ = 0.35f, sea_roughness_ = 0.06f, sea_scroll_ = 0.03f, sea_scale_ = 1.0f;   // B3_REMIX_SEA_ALBEDO, _ROUGHNESS, _SCROLL (UV/s), _SCALE
    std::uint64_t sea_normal_ = 0;
    bool chassis_ = true;
    float chassis_albedo_ = 0.15f;   // B3_REMIX_CHASSIS_ALBEDO: the underbody's texture x this (linear)   // B3_REMIX_CHASSIS: a car part facing mostly down (the underbody, the chassis) without the paint's clear coat
    std::unordered_map<RangeKey, bool, RangeKeyHash> chassis_parts_;
    unsigned chassis_count_ = 0, sea_count_ = 0;
    float street_drop_ = 0.35f;   // B3_REMIX_STREET_DROP: a street lamp's light this far (m) along its pool's axis, out of its own head
    TextureId night_rects_ = kNone;   // the frame's Night::win_rects (the windows drawn by hand), win_rect_width texels a row
    float sign_glow_rain_ = 0.1f;   // B3_REMIX_SIGN_GLOW_RAIN: the X markers' glow in the rain (remix-42: 2 pink-white; remix-45: 0.5 twice the game's level)
    // the camera sent to Remix (camera()): the b3_rain and b3_stars effects draw with it
    bool cam_valid_ = false;
    float cam_eye_[3] = {}, cam_fwd_[3] = {}, cam_up_[3] = {}, cam_right_[3] = {}, cam_tan_[2] = {1, 1};
    std::string night_unlit_ = "trafficbox";   // B3_REMIX_NIGHT_UNLIT: night-only fixtures kept unlit (name parts)
    std::string lamp_names_;   // B3_REMIX_LAMPS: track textures that glow as lamps beside DrawItem::day_glow's
    float glass_tint_ = 0.3f;   // the share of light a car window lets through (B3_REMIX_GLASS_TINT)
    float glow_ = 0.6f;         // the lamps' emissive intensity (B3_REMIX_GLOW)
    std::unordered_map<BufferId, std::vector<Vertex>> vbs_;
    std::unordered_map<BufferId, std::vector<std::uint32_t>> ibs_;
    std::unordered_map<std::uint32_t, bool> dynamic_;
    std::unordered_map<TextureId, TexEntry> texs_;
    std::unordered_map<RangeKey, std::uint64_t, RangeKeyHash> ranges_;   // draw range -> its content key
    std::unordered_map<std::uint64_t, MeshEntry> meshes_;
    std::unordered_map<std::uint64_t, std::vector<ClothFlag>> cloth_flags_;   // by the draw's content (draw_cloth)
    std::unordered_map<std::uint64_t, std::vector<std::array<float, 2>>> positions_;   // by content (load_positions)
    bool new_cars_ = true;       // (tests: b3.cars)
    bool cloth_on_ = false;      // the mod has the flags' cloth (or B3_REMIX_CLOTH=1)
    float scene_time_ = 0;       // FrameParams::scene_time of this frame
    std::unordered_map<std::uint64_t, DamagedEntry> damaged_;   // car damage: the damaged parts' own meshes
    std::unordered_map<std::uint64_t, int> damaged_seen_;       // this frame's damaged draws per content key
    std::unordered_map<std::uint64_t, remixapi_MaterialHandle> materials_;
    std::unordered_map<std::uint64_t, remixapi_TextureHandle> remix_textures_;
    std::unordered_set<std::uint64_t> no_windows_;   // window patterns with no lit pane (window_texture)
    unsigned windows_made_ = 0;
    std::vector<std::uint8_t> hud_black_, hud_white_, hud_px_;
    bool flat_ = false;            // this frame has a 2D stage and no 3D scene (films, menus, loading screens)
    bool hud_new_flat_ = false;    // the overlay kept in hud_new_px_ is such a stage's
    remixapi_MeshHandle flat_mesh_ = nullptr;
    enum { kHudOff = 0, kHudOld = 1, kHudNew = 2 };
    static constexpr const char* kHudNames[3] = {"off", "old", "new"};
    static constexpr int kHudCycle[3] = {kHudOff, kHudOld, kHudNew};
    int hud_path_ = kHudNew;          // B3_REMIX_HUD_PATH old | new (new by default since round 30: remix-94-short)
    float hud_cycle_s_ = 0;           // B3_REMIX_HUD_CYCLE (seconds a window; 0: no cycle)
    std::string hud_dump_dir_;        // B3_REMIX_HUD_DUMP
    bool hud_dumped_ = false;
    float hud_dump_at_s_ = 20.0f;      // B3_REMIX_HUD_DUMP_AT: seconds into the race (track draws with a HUD over them)
    std::uint64_t race_since_ = 0;     // SDL ticks of the first frame of this stretch with track draws and a 2D stage
    struct HudTimes { std::uint64_t draw = 0, wait = 0, compose = 0, upload = 0, composed = 0, skipped = 0, lag = 0, taken = 0, worst = 0; };
    HudTimes hud_t_;
    std::deque<HudPending> hud_ring_;
    HudWorker hud_worker_;
    HudPending hud_job_;           // the pair hud_worker_ has (black 0: none)
    std::uint64_t hud_log_from_ = 0, hud_log_frames_ = 0;
    std::vector<std::uint8_t> hud_new_px_;
    int hud_new_w_ = 0, hud_new_h_ = 0;
    bool hud_new_valid_ = false;
    std::uint64_t hud_new_last_ = ~std::uint64_t(0) - 1;
    std::uint64_t hud_sig_begun_ = 0, hud_begun_frame_ = 0;
    std::uint64_t hud_cycle_start_ = 0, last_present_ = 0, hud_win_frames_ = 0;
    int hud_window_ = 0;
    std::vector<float> hud_win_ms_;
    std::unordered_map<TextureId, std::uint32_t> tex_updates_;   // update_texture calls per texture (hud_signature)
    unsigned skipped_[kSkipCount] = {};
    unsigned drawn_ = 0, drawn_cars_ = 0, drawn_cutouts_ = 0, drawn_decals_ = 0;
    // (car paint) metal's reflectance: the paint's linear colour x this, its strongest channel at most kPaintMetalMax
    // (greys kPaintGreyGain, so a dark silver stays darker than a light one; dark colours kPaintDarkGain, so dark red stays
    // darker than bright red and navy stays navy)
    static constexpr float kPaintMetalGain = 6.5f, kPaintDarkGain = 3.5f, kPaintGreyGain = 3.0f, kPaintMetalMax = 0.75f, kPaintMetalRoughness = 0.38f;
    float paint_metal_ = 1.0f, paint_coat_rough_ = 0.02f, paint_coat_ior_ = 1.6f;   // B3_REMIX_PAINT_METAL, B3_REMIX_PAINT_COAT
    bool open_pbr_ = false;   // the runtime reads remixapi_MaterialInfoOpenPbrEXT (QueryStructSupport, revision >= 1)
    std::unordered_map<std::uint64_t, PaintMaps> paint_maps_;   // by the car picture's hash
    RemixCars cars_;   // the remodelled cars
    // the player's own paint: the paint maps by their hash; the game's car pictures in it, by paint and picture; the last one of a picture
    std::unordered_map<std::uint64_t, std::shared_ptr<const std::vector<std::uint8_t>>> paint_masks_;
    std::unordered_map<std::uint64_t, TextureId> painted_;
    std::unordered_map<std::uint64_t, std::pair<TextureId, std::chrono::steady_clock::time_point>> painted_last_;
    TextureId next_painted_ = 0x70000000u;   // (far above the device's own numbers)
    RemixTracks tracks_;   // which track's mod is loaded
    using LoadingModCount = std::uint32_t (__stdcall*)();
    LoadingModCount loading_mods_ = nullptr;   // the runtime's remixapi_GetLoadingModCount; null: an older runtime
    ExtraLoading extra_;
    RemixStatic static_;   // the draws registered once
    bool retained_ = true, retain_now_ = false, retained_told_ = false;
    bool new_look_ = true, look_changed_ = false;   // switch_look (F4)
    float retained_cycle_s_ = 0.0f;
    std::uint64_t retained_since_ = 0;
    bool cutout_ = true, baked_shadows_ = false, dump_ = false, paint_ = true, clear_coat_ = false, lights_on_ = true;
    float light_scale_ = 40.0f, light_radius_ = 0.08f;
    std::vector<remixapi_LightHandle> lights_;   // this frame's corona lights (point_lights)
    int light_fail_logged_ = 0;
    unsigned dumped_ = 0;
    std::unordered_set<std::uint64_t> dump_seen_;
    std::unordered_map<RangeKey, bool, RangeKeyHash> up_;   // blended draw range -> it lies on the ground (faces_up)
    std::unordered_map<RangeKey, std::uint32_t, RangeKeyHash> valpha_;   // draw range -> its largest vertex alpha
    float decal_lift_ = 0.01f;
    bool smooth_ = true, leaf_normals_ = true, cutout_mips_ = true;
    int cutout_levels_ = 3;   // a cut-out texture's mip levels at most (B3_REMIX_CUTOUT_LEVELS)
    std::string skip_tex_;
    std::FILE* moving_log_ = nullptr;   // B3_REMIX_MOVING
    std::uint64_t frames_ = 0, stats_ms_ = 0;
    float last_eye_[3] = {}, last_fwd_[3] = {0, 0, 1};
    bool have_eye_ = false;
    float cut_distance_ = 8.0f;   // m in one frame: a cut, not motion (the fastest car moves ~1.5 m a frame)
    bool camera_logged_ = false, sun_logged_ = false, mirror_logged_ = false, split_logged_ = false;
    int tex_fail_logged_ = 0, mat_fail_logged_ = 0, mesh_fail_logged_ = 0, present_fail_logged_ = 0;
};

}  // namespace

bool remix_requested() {
    const char* r = env("B3_RENDERER");
    return r && (std::strcmp(r, "remix") == 0 || std::strcmp(r, "REMIX") == 0);
}

std::unique_ptr<Device> create_remix_device(SDL_Window* window, std::unique_ptr<Device> inner, std::string* err) {
    auto d = std::make_unique<RemixDevice>(window, std::move(inner));
    if (!d->start(err)) return nullptr;
    return d;
}

}  // namespace b3gfx

#endif  // _WIN32 && B3GFX_REMIX
