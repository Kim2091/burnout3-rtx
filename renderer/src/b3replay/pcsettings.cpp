// settings1: our PC settings applied to the view (pcsettings.h).
#include "pcsettings.h"

#include "view.h"
#include "b3gfx/b3gfx.h"
#include "b3settings/page.h"   // paint2: paint_layer

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace b3replay {

namespace {
// SUN SHADOWS (the row; $B3_SUN_SHADOWS wins) and its map's side: 2048 texels from ANTI-ALIASING 4x (the High preset),
// 1024 below (Medium); $B3_SUN_SHADOW_SIZE wins
bool sun_shadows_on(const b3settings::Settings& s) {
    if (const char* e = std::getenv("B3_SUN_SHADOWS"); e && *e) return *e != '0';
    return s.sun_shadows;
}
int sun_shadow_side(const b3settings::Settings& s) {
    if (const char* e = std::getenv("B3_SUN_SHADOW_SIZE"); e && *e) return std::clamp(std::atoi(e), 256, 4096);
    return s.msaa >= 4 ? 2048 : 1024;
}
// the Remix renderer with a folder of remodelled cars (b3gfx_remix_cars.h): they replace the game's most detailed cars only, so
// cars far away are drawn from those too (each part is one mesh that stays on the graphics card)
bool remodelled_cars() {
    static const bool on = [] {
        const char* r = std::getenv("B3_RENDERER");
        if (!r || std::strcmp(r, "remix") != 0) return false;
        if (const char* e = std::getenv("B3_REMIX_NEW_CARS"); e && *e == '0') return false;
        const char* folder = std::getenv("B3_REMIX_CARS");
        std::error_code ec;
        return std::filesystem::is_directory(folder && *folder ? folder : "remix-cars", ec);
    }();
    return on;
}
}  // namespace

void apply_view(View& v, const b3settings::Settings& s) {
    // split2p: both views' effects (split screen keeps player 2's in View::view2_state, swapped in for its view only: it
    // kept the defaults, so SHADOWS, SKID MARKS, SPARKS, SCRAPES and CRASH DEBRIS changed only player 1's view)
    for (Effects* e : {&v.effects, &v.view2_state.effects}) {
        e->shadows = s.shadows;
        e->trails = s.skid_marks;
        e->sparks = s.sparks;
        e->scrapes = s.scrapes;
        e->popcorn = s.popcorn;
    }
    v.show_sun = s.sun;
    v.show_coronas = s.coronas;
    v.show_blur = s.motion_blur;
    v.radial_scale = float(s.radial_blur) / 100.0f;
    v.show_bloom = s.bloom;
    v.bloom_level = b3replay::bloom_level_env(s.bloom_level == 2 ? 2 : 1);   // bloom2: the golden record's look wins
    if (v.post_game == s.post_pc) { v.post_game = !s.post_pc; v.bloom_last = -1; }   // as key Z: the bloom's kept picture restarts
    v.hud_wide = s.hud_wide;
    v.hud_sharp = v.hud_sharp_arg && s.hud_filter == 0;   // issue #24: HUD FILTER (--hud-filter game wins)
    v.fe_layout = s.fe_layout;   // fe3 (the HUD lists rebuild when it changes: hud_built_fe_layout)
    v.movie_fill = s.movie_fill;
    v.split_layout = s.split_layout;   // splitlayout1 (splitlayout.h): the split screen's layout, drawn only
    v.whole_track = s.whole_track;   // mac5: DRAW DISTANCE
    v.car_lod = s.car_detail_highest || remodelled_cars() ? 3 : -1;
    set_traffic_reach(s.traffic_distance == 1 ? kTrafficFarReach : kTrafficDrawRadius);   // trafficfar: TRAFFIC DISTANCE
    v.car_reflect = s.car_reflections;   // reflect1 (View::apply_car_reflections), drawn only
    if (const char* e = std::getenv("B3_CAR_REFLECTIONS")) {   // the golden record's reference look (tools/golden/baseline.sh) wins
        if (!std::strcmp(e, "off")) v.car_reflect = 0;
        else if (!std::strcmp(e, "original")) v.car_reflect = 1;
        else if (!std::strcmp(e, "enhanced")) v.car_reflect = 2;
    }
    // reflect-tunnel: the track in the car env map goes with the track's own reflection pass, SPECULAR (the full-screen
    // specular): the LOW preset is the one preset that turns it off, so weak hardware gets the sky-only map (no env pass
    // draws); $B3_CAR_ENV wins (the golden record pins sky)
    v.car_env_world = s.specular;
    v.env_far = s.reflect_distance == 2 ? 300.0f : s.reflect_distance == 1 ? 200.0f : 100.0f;   // reflect2, drawn only
    v.env_props = s.reflect_detail >= 1;
    v.env_cars = s.reflect_detail >= 2;
    v.env_every_second = s.reflect_update == 1;
    if (!v.env_every_second) for (auto& k : v.env_keep) k = View::EnvKeep{};   // (back to every frame: no stale map kept)
    v.env_face = s.reflect_resolution == 1 ? 256 : 128;
    if (const int o = car_env_override(); o >= 0) v.car_env_world = o == 1;
    v.deform = s.damage;
    v.glass_damage = s.glass_damage;
    v.fov_scale = b3settings::fov_tangent_scale(s.fov);
    v.fov_correction = s.fov_correction;
    v.chase_distance = float(std::clamp(s.camera_distance, 90, 150)) / 100.0f;   // 1.1
    v.chase_height = float(std::clamp(s.camera_height, 0, 100)) / 100.0f;
    {   // carpaint (view.h CarPaint): the settings for player 1, the environment's paint over them (B3_PAINT, B3_DECALS)
        // paint2: the decals', wheels' and boost glow's colours (b3settings paint_layer)
        const auto layers = [&s](CarPaint& p, int player) {
            b3settings::Settings& m = const_cast<b3settings::Settings&>(s);   // (read only)
            const auto rgb = [](const b3settings::PaintLayerRef& L) {
                return std::uint32_t(std::clamp(*L.rgb[0], 0, 255)) << 16 | std::uint32_t(std::clamp(*L.rgb[1], 0, 255)) << 8 |
                       std::uint32_t(std::clamp(*L.rgb[2], 0, 255));
            };
            const b3settings::PaintLayerRef d = b3settings::paint_layer(m, player, b3settings::kLayerDecals),
                                            w = b3settings::paint_layer(m, player, b3settings::kLayerWheels),
                                            f = b3settings::paint_layer(m, player, b3settings::kLayerFlame);
            p.decal_custom = *d.custom == 1;
            p.decal_rgb = rgb(d);
            p.wheel_custom = *w.custom == 1;
            p.wheel_rgb = rgb(w);
            p.flame_custom = *f.custom == 1;
            p.flame_rgb = rgb(f);
        };
        CarPaint p1 = v.car_paint[0];
        p1.custom = s.car_paint == 1;
        p1.rgb = std::uint32_t(std::clamp(s.paint_red, 0, 255)) << 16 | std::uint32_t(std::clamp(s.paint_green, 0, 255)) << 8 |
                 std::uint32_t(std::clamp(s.paint_blue, 0, 255));
        p1.decals = s.car_decals;
        p1.finish = std::clamp(s.paint_finish, 0, 3);   // (options3: 3 chrome)
        layers(p1, 0);   // paint2
        v.car_paint[0] = car_paint_env(0, p1);
        CarPaint p2 = v.car_paint[1];   // padpaint: player 2's rows (B3_PAINT_P2 over them)
        p2.custom = s.p2_car_paint == 1;
        p2.rgb = std::uint32_t(std::clamp(s.p2_paint_red, 0, 255)) << 16 | std::uint32_t(std::clamp(s.p2_paint_green, 0, 255)) << 8 |
                 std::uint32_t(std::clamp(s.p2_paint_blue, 0, 255));
        p2.decals = s.p2_car_decals;
        p2.finish = p1.finish;
        layers(p2, 1);   // paint2
        v.car_paint[1] = car_paint_env(1, p2);
        v.rival_paint = std::clamp(s.rival_paint, 0, 1);   // gh35
        v.headlight_damage = std::clamp(s.headlight_damage, 0, 1);   // gh37
    }
    // night (view.h NightLook; remaster-features §17 / §18), drawn only: $B3_NIGHT / $B3_MOON win over the rows
    if (!night_env_set()) v.night.on = false;   // 1.3.0: night mode held back (TIME OF DAY hidden); $B3_NIGHT still turns it on
    // weather (§38): WEATHER Rain; held back with night mode (the row hidden): only $B3_WEATHER turns it on
    v.rain = weather_env_set() ? weather_env_rain() : false;
    v.rain_volume = float(std::clamp(s.rain_volume, 0, 200)) / 100.0f;   // RAIN VOLUME (EXTRAS > RAIN's row; else 100 % unless an ini says)
    if (const char* e = std::getenv("B3_MOON"); !e || !*e) v.night.moon = s.moon;
    // nightlights (§17.2): the projected headlight beams by the preset the values match: HIGH, ULTRA and custom values 8
    // cars, MEDIUM 4, LOW and PS2 ORIGINAL the ground quads (no depth pre-pass); $B3_NIGHT_LIGHTS wins
    if (const char* e = std::getenv("B3_NIGHT_LIGHTS"); !e || !*e) {
        const b3settings::Preset p = b3settings::matching_preset(s);
        v.night.lights = p == b3settings::Preset::kLow || p == b3settings::Preset::kPs2 ? 0 : p == b3settings::Preset::kMedium ? 4 : 8;
    }
    v.surface_detail = s.surface_detail;
    v.ambient_occlusion = false;   // 1.3.0: AMBIENT OCCLUSION held back (noise lines over the picture)
    // SUN SHADOWS (view.h; remaster-features §20), drawn only: 2048 texels from ANTI-ALIASING 4x (the High preset), the
    // softer 5 x 5 kernel at 8x (Ultra), 1024 below (Medium); $B3_SUN_SHADOWS / _SIZE / _FILTER win
    v.sun_shadows = sun_shadows_on(s);
    v.prop_shadows = s.prop_shadows;   // propshadow1 (B3_PROP_SHADOWS=0 / 1 wins: diagnostics)
    // LAMP SHADOWS (nightshadow), drawn only, night only: Off (0, default) / Low / High; $B3_LAMP_SHADOWS = 0-2 wins; the props
    // cast into the lamps' tiles with PROP SHADOWS
    v.lamp_shadows = std::clamp(s.lamp_shadows, 0, 2);
    // HEADLIGHT BEAMS (headbeam), drawn only, night only: Classic (0, default) / Shaped (1); $B3_HEADLIGHT_BEAMS = 0 / 1 wins
    v.headlight_beams = std::clamp(s.headlight_beams, 0, 1);
    // LAMP HAZE (lamphaze), drawn only, night only: Off (0, default) / Low / High; $B3_LAMP_HAZE = 0-2 wins
    v.lamp_haze = std::clamp(s.lamp_haze, 0, 2);
    if (const char* e = std::getenv("B3_LAMP_HAZE"); e && *e) v.lamp_haze = std::clamp(std::atoi(e), 0, 2);
    if (const char* e = std::getenv("B3_HEADLIGHT_BEAMS"); e && *e) v.headlight_beams = std::clamp(std::atoi(e), 0, 1);
    if (const char* e = std::getenv("B3_LAMP_SHADOWS"); e && *e) v.lamp_shadows = std::clamp(std::atoi(e), 0, 2);
    if (const char* e = std::getenv("B3_PROP_SHADOWS"); e && *e) v.prop_shadows = *e != '0';
    v.lamp_shadow_props = v.prop_shadows;   // nightshadow: the props cast into the lamps' tiles with PROP SHADOWS
    v.sun_shadow_size = sun_shadow_side(s);
    v.sun_shadow_filter = s.msaa >= 8 ? 1 : 0;
    // TUNNEL LIGHTS (remaster-features §35.4, xboxglow §35.5), drawn only: Glow (1, default) / Game (0) / Xbox (2);
    // $B3_TUNNEL_LIGHTS = game / glow / xbox / 0-2 wins (the withdrawn Xbox all lamps, xboxall / 3, reads as Xbox)
    v.tunnel_lights = std::clamp(s.tunnel_lights, 0, 2);
    if (const char* e = std::getenv("B3_TUNNEL_LIGHTS"); e && *e) v.tunnel_lights = tunnel_lights_env(e);
    // ROAD ARROWS AT NIGHT (arrowglow), drawn only, night only: Glow (1, default) / As by day (0); $B3_ROAD_ARROWS = glow /
    // day / 1 / 0 wins
    v.road_arrows = b3night::road_arrows_env(std::getenv("B3_ROAD_ARROWS"), s.road_arrows != 0 ? 1 : 0);
    // WINDOW LIGHT COLOUR (windowtint), drawn only, night only: As set (0) / Warm / Neutral / Cool / Mixed; $B3_WINDOW_LIGHT wins
    v.window_light = b3night::window_light_env(std::getenv("B3_WINDOW_LIGHT"), std::clamp(s.window_light, 0, 4));
    if (const char* e = std::getenv("B3_SUN_SHADOW_FILTER"); e && *e) v.sun_shadow_filter = *e == '1' ? 1 : 0;
    // ROAD REFLECTIONS (roadrefl), drawn only: Off (0, default) / Low / High; $B3_ROAD_REFL = 0-2 wins
    v.road_refl = std::clamp(s.road_reflections, 0, 2);
    if (const char* e = std::getenv("B3_ROAD_REFL"); e && *e) v.road_refl = std::clamp(std::atoi(e), 0, 2);
    v.hud_colour_filter = s.hud_colour_filter;   // accessibility (a11y.h): the 2D layer only, drawn only
    v.reduce_flashes = s.screen_flashes == 1;
    v.hud_size = s.hud_size;   // textsize1 (a11y.h): the race HUD scaled per component, drawn only
    v.hud_mod_options.rpm_meter = s.rpm_meter;       // hudmods (hudmods.h): RPM METER, drawn only
    v.hud_mod_options.boost_shake = s.boost_shake;   // hudmods: BOOST BAR SHAKE, drawn only
    v.ghost_mode = s.ghost;   // ghost1 (ghost.h): Time Attack ghosts, drawn only
    v.series_glyphs = s.series_shoulders == 1;   // carsel1: the car select's L1 / R1 glyphs (with the shoulders' series change)
}

std::string graphics_api_driver(const b3settings::Settings& s) {
#if defined(_WIN32)
    return s.graphics_api == 1 ? "vulkan" : s.graphics_api == 2 ? "direct3d12" : "";
#else
    (void)s;
    return "";
#endif
}

void scale_options(const b3settings::Settings& s, b3gfx::Options& o) {
    o.render_scale = float(std::clamp(s.render_scale, 50, 200)) / 100.0f;
    // finalfix: what is on at start has its pipelines made with the fixed set; the map's size counts in the supersampling budget
    o.warm_sun_shadows = sun_shadows_on(s);
    o.sun_shadow_side = o.warm_sun_shadows ? sun_shadow_side(s) : 0;
    const char* surf = std::getenv("B3_SURFACE");   // (view.cpp surface_from_env: the prototype's switch, AO included)
    o.warm_ambient_occlusion = surf && *surf && *surf != '0';   // (the AO row is held back in 1.3.0)
    o.warm_road_refl = s.road_reflections > 0;   // roadrefl
    if (const char* e = std::getenv("B3_ROAD_REFL"); e && *e) o.warm_road_refl = std::atoi(e) > 0;
    o.upload_batch = s.upload_batch;   // uploadbatch (ini only)
    o.scene_depth = s.scene_depth;     // scenedepth (ini only)
    o.scene_depth_warm_night = s.extra_night || night_env_set();   // nightdepth: night can be on from the start
    o.scene_depth_warm_night = o.scene_depth_warm_night || o.warm_road_refl;   // roadrefl: its frames take the scene depth too
}

void filter_options(b3settings::Filter f, b3gfx::Options& o) {
    using b3settings::Filter;
    o.point = f == Filter::kPoint;
    o.mip_nearest = f == Filter::kBilinear;
    o.anisotropy = f == Filter::kAniso2 ? 2.0f : f == Filter::kAniso4 ? 4.0f : f == Filter::kAniso8 ? 8.0f : f == Filter::kAniso16 ? 16.0f : 1.0f;
}

}  // namespace b3replay
