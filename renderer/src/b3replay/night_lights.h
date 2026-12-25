// night_lights.h -- night mode's lights from a track's geometry (remaster-features §17.2, §35): the street lamps, the
// billboards' floodlights, the neon / LED halos, the per-texture fixture kinds, and each frame's choice of the lamps and
// floodlights near the camera and their coronas. Shared by the renderer (View, view.cpp) and the night lights editor
// (b3view --lights): nightlights1 moved it out of View unchanged.
#ifndef B3REPLAY_NIGHT_LIGHTS_H
#define B3REPLAY_NIGHT_LIGHTS_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <cmath>
#include <map>
#include <set>
#include <vector>

#include "b3asset/track.h"
#include "b3gfx/b3gfx.h"
#include "capture.h"   // Camera
#include "coronas.h"   // CoronaQuad
#include "lights_file.h"   // LightsFile (LightsLayer)

namespace b3night {

using b3replay::Camera;
using b3replay::CoronaQuad;

// Night mode (remaster-features §17; drawn only, off by default): GRAPHICS > TIME OF DAY: Night (pcsettings apply_view),
// or $B3_NIGHT=1 (wins over the setting; 0 forces day). The race's frame is graded after the fog (desaturated, a cool
// tint, a curve; b3gfx's night.frag), the sky replaced by a night sky (a gradient, the original sky dimmed, moonlit
// clouds, stars, the moon with its halo at the ENVIRO sun's bearing), each car throws a headlight beam, the race cars'
// and traffic's head and tail lights (their coronas) are lit and stay bright, so the bloom makes them glow. The moon
// (MOON, $B3_MOON=0/1) lights the scene: the cars' key light and gloss, the track's faces and relief turned to it.
// Tuning (each "r,g,b" or numbers): $B3_NIGHT_WORLD (the world's multiplier), $B3_NIGHT_SKY (the original sky's),
// $B3_NIGHT_LAMP (the headlights' colour), $B3_NIGHT_BEAM = "tan of the half angle, range m, pool gain, throw gain",
// $B3_NIGHT_GRADE = "saturation, gamma", $B3_NIGHT_MOON = "r,g,b" (the moonlight), $B3_NIGHT_STARS. Nothing runs while off.
struct NightLook {
    bool on = false;
    bool moon = true;                                // MOON: the disc, its halo and its light
    float world[3] = {0.31f, 0.36f, 0.55f};          // the world's multiplier (after the desaturation)
    float sat = 0.42f, gamma = 1.18f, pivot = 0.5f;  // the grade: the saturation kept, the curve pow(c / pivot, gamma) x pivot
    float sky[3] = {0.035f, 0.045f, 0.09f};          // the original sky's share in the night sky
    float zenith[3] = {0.004f, 0.007f, 0.022f};      // the night sky's gradient (frame units)
    float horizon[3] = {0.026f, 0.036f, 0.066f};
    float stars = 0.5f;
    float moon_disc[3] = {0.72f, 0.73f, 0.76f};       // the disc (frame units: bright enough for the bloom)
    float moon_size = 0.021f;                        // its angular radius (rad)
    float halo = 0.24f;
    float cloud = 0.6f;                              // the clouds lit by the moon
    float moonlight[3] = {0.55f, 0.66f, 0.88f};      // the moon's light: silver-blue (frame units)
    float car[3] = {0.95f, 0.45f, 0.8f};             // cars: SH scale, env scale, moon key gain
    float facing = 0.55f;                            // track: moonlit faces
    float flat = 0.5f;                               // track: the baked daylight's contrast flattened (nightfix; $B3_NIGHT_FLAT)
    // the street lamps' coronas (nightfix, View::night_lamp_coronas): colour gain (GS units on the lamp's tint), half
    // size (m), the least half size as a share of the view's half width ($B3_NIGHT_LAMP_CORONA; gain 0: none)
    float lamp_corona[3] = {230.0f, 2.2f, 0.012f};
    float relief = 1.6f;                             // the track's relief by the moon when SURFACE DETAIL is off
    float lamp[3] = {1.0f, 0.93f, 0.80f};
    float shape[4] = {0.26f, 80.0f, 2.0f, 1.6f};     // light.frag: tan of the half angle, range, pool gain, throw gain
    // nightlights (§17.2): the projected beam (beam.frag): the spill's inner / outer half angle (deg), falloff d0 (m),
    // the spill's gain, fade start / end (m), dip (deg), lamp height above the ground (m), the hot core's inner / outer
    // half angle (deg) and gain; $B3_NIGHT_SPOT sets them in this order
    float spot[11] = {12.0f, 34.0f, 16.0f, 2.2f, 45.0f, 75.0f, 2.0f, 0.6f, 3.0f, 9.0f, 5.0f};   // 1.3.0: spill to 34 deg (owner: more spread)
    // headbeam (HEADLIGHT BEAMS Shaped, remaster-features §53): the low beam's pattern in the lamp's own frame (degrees from
    // the car's level axis; below is negative): the hotspot's centre, the cut-off's centre and softness, the hotspot's
    // and the spread's half widths (sigma) across and up / down, their gains, falloff d0 (m), fade start / end (m), the
    // stray share above the cut-off; $B3_BEAM_SHAPE sets them in this order
    float beam[13] = {-1.0f, -0.3f, 2.4f, 7.0f, 2.2f, 26.0f, 6.5f, 6.5f, 2.8f, 28.0f, 70.0f, 110.0f, 0.2f};
    // how many cars get a projected beam: 8 (HIGH, ULTRA), 4 (MEDIUM), 0 = the ground quads (LOW, PS2 ORIGINAL);
    // pcsettings from the preset, $B3_NIGHT_LIGHTS wins
    int lights = 8;
    // tunnels: enclosed = smoothstep(0.6, 0.9, the roof rays' cover) x smoothstep(0.75, 0.95, the 60-degree ring's), the
    // rays cast while sky_open < 0.6 (nightfix, §35.1: sky_open jumps 0..0.37 inside a tunnel, so it only gates; lo and
    // hi are kept for the variable's layout and unused), smoothed over `tau` s; the grade loses fade x enclosed of its
    // strength within near m, full again at far m ($B3_NIGHT_TUNNEL = "lo, hi, tau, fade, near, far"; fade 0: off)
    float tunnel[6] = {0.15f, 0.35f, 0.5f, 0.8f, 60.0f, 140.0f};
    // the tunnels' light fixtures (DrawItem::night_emissive): gain over the pre-grade colour, texel luminance ramp
    // ($B3_NIGHT_FIXTURE; $B3_NIGHT_FIXTURES = "name,name,..." replaces the route's name list, to find the names)
    float fixture[3] = {1.0f, 0.6f, 0.8f};
    // street lights (§17.2): how many lamps light the road (32 HIGH / ULTRA, 8 MEDIUM, 0 LOW / PS2: from `lights`);
    // $B3_NIGHT_STREET = the count, $B3_NIGHT_STREET_SHAPE = "inner deg, outer deg, d0 m, gain, fade start m, fade end m, reference height m" (nightfix: d0
    // and the fade scale with the lamp's height over the reference, 0.75..2)
    int street = -1;                                  // -1: from `lights`
    float street_shape[7] = {45.0f, 72.0f, 7.0f, 4.0f, 14.0f, 24.0f, 12.0f};   // (gain 2.2 -> 4.0: round 3, the pools were too faint)
    // nightdist (§35.11): the low sky. The day sky's pale haze along the horizon read as cloud (pale and bright) and was
    // lit by the moon: a grey veil behind the distant scenery and the backdrop's hills. The moonlit clouds fade in from
    // the horizon to `low_sky[0]` (sin of the elevation), the original sky's share from low_sky[1] there to full;
    // $B3_NIGHT_LOWSKY = "elevation, share" (0, 1: as before)
    float low_sky[2] = {0.25f, 0.5f};
};

inline bool night_env_set() { const char* e = std::getenv("B3_NIGHT"); return e && *e; }
inline NightLook night_env() {
    NightLook n;
    const char* e = std::getenv("B3_NIGHT");
    n.on = e && *e && std::strcmp(e, "0") != 0;
    if (const char* m = std::getenv("B3_MOON"); m && *m) n.moon = std::strcmp(m, "0") != 0;
    const auto read = [](const char* name, float* v, int count) {
        const char* s = std::getenv(name);
        for (int k = 0; s && *s && k < count; ++k) {
            char* end = nullptr;
            const float x = std::strtof(s, &end);
            if (end == s) break;
            v[k] = x;
            s = *end == ',' ? end + 1 : end;
        }
    };
    read("B3_NIGHT_WORLD", n.world, 3);
    read("B3_NIGHT_SKY", n.sky, 3);
    read("B3_NIGHT_LAMP", n.lamp, 3);
    read("B3_NIGHT_BEAM", n.shape, 4);
    float g[2] = {n.sat, n.gamma};
    read("B3_NIGHT_GRADE", g, 2);
    n.sat = g[0];
    n.gamma = g[1] >= 0.1f ? g[1] : 0.1f;   // at least 0.1, NaN too (the curve and the fog colour's inverse divide by it)
    read("B3_NIGHT_MOON", n.moonlight, 3);
    read("B3_NIGHT_STARS", &n.stars, 1);
    read("B3_NIGHT_SPOT", n.spot, 11);
    read("B3_BEAM_SHAPE", n.beam, 13);   // headbeam
    read("B3_NIGHT_TUNNEL", n.tunnel, 6);
    read("B3_NIGHT_FIXTURE", n.fixture, 3);
    if (const char* l = std::getenv("B3_NIGHT_STREET"); l && *l) n.street = std::clamp(std::atoi(l), 0, 32);
    read("B3_NIGHT_STREET_SHAPE", n.street_shape, 7);
    read("B3_NIGHT_FLAT", &n.flat, 1);
    read("B3_NIGHT_LAMP_CORONA", n.lamp_corona, 3);
    read("B3_NIGHT_LOWSKY", n.low_sky, 2);
    if (const char* l = std::getenv("B3_NIGHT_LIGHTS"); l && *l) n.lights = std::clamp(std::atoi(l), 0, 8);
    return n;
}

// The moon's direction for a route whose ENVIRO sun is `to_sun`: the sun's bearing (the baked shadows then fall away
// from the moon), its height kept between 10 and 20 degrees so the moon shows in the chase camera's view.
void moon_direction(const float to_sun[3], float out[3]);
// nightlights3 (moved from View, shared with the editor): a night frame's grade, sky, moon and fixtures' gains from the
// look (fp.to_sun: the route's sun on entry, the moon's direction after), and the street lights' pool shape and how
// many light pools a view takes (split: half)
void night_grade(const NightLook& night, b3gfx::FrameParams& fp);
void street_params(const NightLook& night, b3gfx::FrameParams::Night& n);
int street_cap(const NightLook& night, bool split);

// A street lamp (or a tunnel / underpass fitting): its lens, tint, height over its foot (the pool's size), the group's
// height extent, the pole's foot (x / z), an arm lamp's mark, the table's kind (NightLampName::Kind). nightlights2 (the
// lights file): its gain and pool size x gain / scale, its pool's axis and cone (cone[1] 0: straight down at the shared
// angles), manual: the file's own
struct NightStreet {
    float pos[3], colour[3], height, extent = 0, base[2] = {0, 0};
    bool arm = false;
    std::uint8_t kind = 0;
    float gain = 1, scale = 1, dir[3] = {0, -1, 0}, cone[2] = {0, 0};
    bool manual = false;
    // nightlights3: a rectangular head (a lens): its size across (lens[0], along `along`) and its depth (lens[1]); 0 a
    // point. It lights from its point nearest each pixel and glows as that rectangle
    float lens[2] = {0, 0}, along[3] = {1, 0, 0};
    int unit = -1;   // nightlights5: the track unit its geometry is in (its glow drawn while the game draws the unit; -1 always)
    bool glow = true;   // nightlights6: its glow sprite drawn (a file's `light=beam` head: the pool alone)
    // nightwin2: a lights file's head (heads=): its pool a square in the lens' shape (the lens: the head seen from above);
    // head_lens / head_along: that footprint, found for every atlas head (build_lamps), used by the file's heads alone
    std::uint8_t square = 0;   // (1 a globe's spread, 2 a beam's: narrower)
    float head_lens[2] = {0, 0}, head_along[3] = {1, 0, 0};
};
// A front-lit billboard's floodlight: per board plane 1-6 fixtures along its bottom edge, 2 m out on each side, aimed at
// it. nightlights2: gain, its cone (cone[1] 0: the shared one), its tint (colour[0] < 0: the shared warm one)
struct NightBoard {
    float pos[3], axis[3], normal[3], size;
    float gain = 1, cone[2] = {0, 0}, colour[3] = {-1, -1, -1};
    bool manual = false;
    int unit = -1;
};
// A neon / LED sign's halo: its centre, the colour of its lit texels, its half size (nightlights2: gain)
struct NightGlow {
    float pos[3], colour[3], half;
    float gain = 1;
    bool manual = false;
    int unit = -1;
};
// nightlights2: the lights file's long lights. A strip from a to b, a rect around c with half-extent vectors u / v; each
// lights the side `face` turns to, `range` m far
struct NightStrip { float a[3], b[3], face[3], colour[3], gain, range; int unit = -1; };
struct NightRect { float c[3], u[3], v[3], face[3], colour[3], gain, range; int unit = -1; };
// The lights a night frame draws (nightlights3: the editor's set, the found ones with a lights file over them)
struct NightLightSet {
    std::vector<NightStreet> lamps;
    std::vector<NightBoard> boards;
    std::vector<NightGlow> glows;
    std::vector<NightStrip> strips;
    std::vector<NightRect> rects;
};

// street lights (§17.2): the lamp textures per region, from $B3_NIGHT_LAMPSCAN's list, a census of every route's
// textures (nightfix: the tall, thin x / z groups of each texture) and checked by eye in day views of each; a tint per
// entry: 0 sodium orange (streets, motorways, the cobra-head posts), 1 warm white (town and park lamps, gas lamps,
// docks). Two kinds:
//   kPost  the whole lamp post (pole, arm and head) in one texture, or a head with its own texture: the lamp is at the
//          end of the arm (the group's point furthest from its pole among those within 1.5 m of its top)
//   kHead  a shared post atlas (bk_post, CTY_Post, VYD_Post, CST_trafPost: lamp posts and sign posts alike, the cobra
//          head in the atlas' lower left corner; HK_post: the lens strip; R_furnit3, the Riviera street furniture: its
//          white lens panel, the expressway lamps' heads 12 m up): only triangles whose UV centre lies in
//          `uv` (u0, v0, u1, v1, wrapped to 0..1) are lamps, the lamp at the head group's centre, under its lowest point
// Every listed triangle (in or out of the rect) also marks the ground: the lowest point within 9 m of a lamp is its
// foot, so the pool can scale with the lamp's height (a 20 m motorway lamp lights a wider pool than a 6 m gas lamp).
// Left out: road and pavement textures named after lights (Chgo_Rd*Light, WF_paveGASLAMP), shop fronts
// (WF_gaslampSHOP*), lit windows (HK_ResLite), tunnel lamps (the tunnel fade lights them), traffic light posts
// (GL_GrnLpst_03, GL_tlightPost, WF_tlightPost), utility and telegraph poles (ATB_UtilPole, GL_telepole, KS_telepole),
// a lighthouse, grass named "light".
struct NightLampName {
    const char* name;
    int tint;
    enum Kind { kPost, kHead } kind = kPost;
    float uv[4] = {0, 0, 1, 1};
    bool painted = false;   // (painted: a lights file's lamps=painted -- its lamps painted on the faces too)
};

std::string route_region(const std::string& route);   // TRACKS/<region>/<route>: the region ("" if none)
const std::vector<NightLampName>& night_lamp_names(const std::string& region);
const std::vector<std::string>& night_fixture_names(const std::string& region);   // the region's fixture table
bool night_led_family(const std::string& entry, const std::string& name);         // "prefix*!" matches name
bool night_tunnel_fitting(const std::string& region, const std::string& name);    // TUNNEL LIGHTS' fittings (§35.4)
// The DrawItem::night_emissive mode of a texture `name` under the fixture list `list` (0 none, 1 bright texels, 2 whole,
// 3 floodlit board, 4 windows, 5 shop front, 6 neon / LED, 7 retro-reflective)
std::uint8_t night_fixture_mode(const std::vector<std::string>& list, const std::string& name);
std::array<std::uint8_t, 3> night_window_grid(const b3asset::Texture& tx);   // a facade's mean light, columns, rows
// A draw's night fixture tag from the fixture list: night_emissive, and for windows / shop fronts the texture's mean
// light and its grid of windows (a facade without a 2 x 2 grid left dark); the mode (night_fixture_mode)
std::uint8_t fixture_tag(b3gfx::DrawItem& it, const b3asset::Texture& tx, const std::string& name, const std::vector<std::string>& list);

// ROAD ARROWS AT NIGHT (arrowglow): the road-closure boards -- the chasing arrows ("Arrows", a 5 x 8 atlas of bulbs
// scrolled a row a step) and the crosses ("Barrier") -- are STATIC +0x28's draws (draw part "backdrop+28 <group>"),
// drawn after the fog (post_fog) and alpha-blended: the bulbs' colour in RGB, how lit each one is in its alpha.
// kRoadBoardMode (emissive.frag mode 10): such a board self-lit at night -- its texels' own colour (texture x vertex
// colour, as the day draws it) at their alpha, so the lit bulbs glow bright and the unlit ones stay as dim as by day,
// following the scroll.
constexpr std::uint8_t kRoadBoardMode = 10;
bool road_board_part(const std::string& part);   // a STATIC +0x28 draw ("backdrop+28 ...")
// a board's tag at night: `glow` (Glow, the default): a neon / LED tag ('!') becomes kRoadBoardMode, any other tag (a
// lights file's) stays; else (As by day) untagged, as before arrowglow (graded with the frame, lit only by headlights)
void road_board_tag(b3gfx::DrawItem& it, bool glow);
// ROAD ARROWS AT NIGHT from $B3_ROAD_ARROWS: "day" / "0" As by day (0), "glow" / "1" Glow (1); else `fallback`
int road_arrows_env(const char* e, int fallback);
// WINDOW LIGHT COLOUR (windowtint): the setting 0 As set, 1 Warm, 2 Neutral, 3 Cool, 4 Mixed; from $B3_WINDOW_LIGHT
// ("set" / "warm" / "neutral" / "cool" / "mixed" or 0-4; else `fallback`), and as FrameParams::Night::win_tint
int window_light_env(const char* e, int fallback);
int window_light_tint(int setting);   // (-1 as set, 0 mixed, 1 warm, 2 neutral, 3 cool)

// Found at the route's load from its high model `m` (`route` for the log only): the lamps (fittings_only: the tint-2
// fittings alone), the floodlights, the halos
void build_lamps(const b3asset::Model& m, const std::string& region, const std::string& route, bool fittings_only,
                 std::vector<NightStreet>& out, const std::vector<NightLampName>* names = nullptr,   // (names: this list, not the region's)
                 std::set<std::array<int, 3>>* head_cells = nullptr,   // (lampsign: the heads' faces' cells, kHeadCell apart)
                 bool flat_heads = false,   // (flathead: a head square no face is in: lamps painted on larger faces)
                 std::set<std::array<int, 3>>* painted_cells = nullptr);   // (painttube: the painted squares' cells; null: head_cells)
// flathead (the owner's EU/C2 petrol station: round ceiling lights painted on the canopy's one big face): with
// `flat_heads` (a lights file's heads, build_head_lamps), a head square of the first kHeadMain on its texture that no
// triangle's middle falls in -- painted on faces larger than itself -- gets a lamp wherever its UV centre lies on a face
// of the texture (each repeat of the texture over a face its own; lamps kFlatHeadMerge apart at least), kFlatHeadOut out
// from the face along its normal (turned down when the face is level within 60 degrees: a ceiling's lamp lights down),
// aimed that way; the square's footprint on the face its pool's size and, on a face that fits it, its cells (the glow;
// on a larger face the glow is painttube's, below)
constexpr float kFlatHeadMerge = 0.5f, kFlatHeadOut = 0.1f;
// paintfit (the owner's AS/C2 HK_Midparking2: two fluorescent tubes painted on a car park ceiling tiled over big faces, 2
// rects, 0 lamps): "faces of its own" are faces that fit the square -- a triangle whose UV extent, in the repeat of its
// middle, lies within the square grown by kHeadFit of its size each way; a larger face whose middle falls in the square
// by chance (the ceiling's big tiled triangles: 11-47 m on AS/C2 and US/M1) no longer counts, so the square's painted
// lamps are made on every repeat. Only faces kHeadPaintFace or more across: a fixture's small faces whose UVs wrap round
// it (WF_trampost, HK_INS_LightRig: 0.1-0.5 m) still count as its own
constexpr float kHeadFit = 0.5f, kHeadPaintFace = 2.0f;
bool head_face_fits(const float uv[4], float ulo, float uhi, float vlo, float vhi);
// painted (lamps=painted): those lamps for every head of the first squares, faces of its own or not; its own faces then
// glow but make no lamp and go through none of the fitting rules (the owner's R_tunnel_A: the panels painted along long
// strip faces whose UVs run across the texture -- a triangle's middle in a square by chance -- lit whole, half or not,
// with lamps beside them; R_tunnel2's red lights)
// headfoot (the owner's US/C1 WF_OrnateLamp1: the ring at the post's foot shares the globes' spot of the texture and glowed,
// and the post's lamp hung under it): also with `flat_heads`, a texture's head faces grouped into pieces (touching,
// kHeadTouch) and the pieces into posts (their middles kFootPost or less apart across); a piece whose top is more than
// kFootDrop below the bottom of its post's highest piece -- the foot -- neither glows nor makes or places a lamp
constexpr float kFootPost = 1.5f, kFootDrop = 1.5f;
// lampsign: a lamp head's square glows only where the head's own faces are (other things share the texture: a speed sign
// the head's corner): the world in kHeadCell cubes, the heads' ones keyed in the window table (window_key(kHeadWin, the
// cube, 0, 0, 0) = kHeadState; emissive.frag the same)
constexpr float kHeadCell = 0.25f;   // (emissive.frag: v_wpos / 0.25 -- the same)
// lampsign2: with two or more squares on a texture, faces touching (boxes kHeadTouch apart) make one fitting; a fitting
// with faces of two or more squares keeps those touching another square's face alone, boxes kHeadTouch apart
// at most (Chicago's GrnLpst_03: the head's faces 0 m from its lens, the arm's 0.44 m and more); kHeadReach: the largest
// face box looked across (m)
constexpr float kHeadTouch = 0.25f, kHeadReach = 6.0f;
// lampsign3: there, a fitting of one square counts as a box alone, kHeadBox or more every way (Chicago: the heads of the
// strip alone 0.5-0.7 m their least way, a billboard's lamps 0.4; the banners' rods and flat bits 0.2 or less)
constexpr float kHeadBox = 0.3f;
// lampsign5: squares after the first two on a texture are add-ons: they glow only on a face touching (kHeadTouch) a head
// face the first two kept, and make no lamp themselves (Chicago's GrnLpst_New: the piece under the head takes one spot
// of the texture its pole's foot shares -- the foot is no lamp)
constexpr int kHeadMain = 2;
// tunnelpanel (the owner's EU/C3 R_tunnel_A: four squares on the tunnel's light panels, the fourth -- a panel of its own,
// used alone over a long stretch -- taken as an add-on, so it neither glowed nor lit there): a square after the first two
// is an add-on only when it is small beside them -- its UV area under kAddonArea of the smaller of the first two (the add-
// ons drawn so far, Chicago's lens and under-head pieces, are a tenth or less); a larger one is a head of its own
constexpr float kAddonArea = 0.25f;
constexpr std::uint32_t kHeadWin = 0xFFFFFFu;
constexpr std::uint8_t kHeadState = 3;
// painttube (the owner's AS/C2 car park tubes, HK_Midparking2 / 5 with lamps=painted: the glow a blotchy, burnt-out blob
// with holes): where a head square is painted on a larger face of its texture -- one that does not fit the square
// (kHeadFit) and is kHeadPaintFace or more -- its glow has cells of its own state, kHeadPaintedState, where the square
// shows on such a face (every triangle, every repeat, sampled kPaintCellStep apart, edges too, each sample's kPaintCell cells
// within kPaintCellPad), not the face's whole box
// (the texture stretched differently over the ceiling's next triangles left diamond holes); emissive.frag draws those as
// the painted tube: the drawn square, evenly (not by the stretched texels' light: an HD pack's noisy texels made it a
// blotchy blob), at 0.85 of the fixtures' colour so it does not clip.
// Faces that fit the square (fixtures, lights modelled as faces of their own) keep their look and cells
constexpr std::uint8_t kHeadPaintedState = 4;
constexpr float kPaintCellStep = 0.12f, kPaintCellPad = 0.09f;   // (each sample's cell and those within the pad: half the step's diagonal, a bit more)
// (the painted cells kPaintCell apart, keyed with face 1 -- window_key(kHeadWin, cell, 1, 0, 0) -- four times fewer on a
// ceiling than kHeadCell's: the owner's AS/C2, 1.35M head cells before, past the table's 1 << 20 slots, now ~0.4M)
constexpr float kPaintCell = 0.5f;
// nightlights6 (the region rule): the lights files' lamp heads (later layers over earlier ones, texture by texture), the
// region table without those textures (the port's own scan then leaves them alone), and the heads' lamps -- one a piece,
// the file's own (manual), their colour and glow by the line; `per_texture`: how many each texture got
struct LampHeads {
    std::map<std::string, const LightLine*> lines;   // (the texture's last line with heads=)
};
LampHeads lamp_heads(const std::vector<const LightsFile*>& layers, const std::string& version);
// beamaim (the owner's AS sign floodlights: hoods below the signs, set light=beam aim=up, lit the sky): a beam head aimed
// up aims its lamp at the nearest point of a large face (a triangle of kBoardArea m2 or more: a board, not the hood, its
// arm or the scaffold's struts) within kBoardReach of it, at least kBoardRise (the sine) above the level, the face turned
// towards the lamp (|cos| kBoardFacing or more) -- the point nearest kBoardLift above the lamp (the AS hoods stand level
// with their board's foot, 1.6 m in front: they light up its face); none: straight up, as before
constexpr float kBoardArea = 1.0f, kBoardReach = 6.0f, kBoardRise = 0.3f, kBoardFacing = 0.2f, kBoardCell = 4.0f, kBoardLift = 1.5f;
struct BoardFaces {
    std::vector<std::array<float, 9>> tri;
    std::map<std::pair<int, int>, std::vector<std::uint32_t>> cells;
};
void board_faces(const b3asset::Model& m, BoardFaces& out);
bool board_above(const BoardFaces& f, const float p[3], float out[3]);   // (false: no board)
std::vector<NightLampName> names_without_heads(const std::string& region, const LampHeads& heads);
void build_head_lamps(const b3asset::Model& m, const std::string& region, const std::string& route, const LampHeads& heads,
                      std::vector<NightStreet>& out, std::map<std::string, int>* per_texture = nullptr,
                      std::set<std::array<int, 3>>* head_cells = nullptr,
                      std::set<std::array<int, 3>>* painted_cells = nullptr);   // (painttube: null: into head_cells)
// (boards, glows: from the '+' and '!' entries of `fixtures`, the region's table or the lights file's version of it)
void build_boards(const b3asset::Model& m, const std::vector<std::string>& fixtures, const std::string& route, std::vector<NightBoard>& out);
void build_glows(const b3asset::Model& m, const std::vector<std::string>& fixtures, const std::string& route, std::vector<NightGlow>& out);

// a lamp's pool size for its height: height / the reference height (street_shape[6]), 0.75..2
inline float street_scale(float height, float ref_height) { return std::clamp(height / std::max(ref_height, 1.0f), 0.75f, 2.0f); }
// (cut: the distance the pools fade out by -- the first lamp left out's, or 120 m -- and seen: the lamps in reach and
// in view; diagnostics)
void lens_vectors(const NightStreet& l, float u[3], float v[3]);   // nightlights3: a lens' half extents as vectors
int select_lamps(const std::vector<NightStreet>& lamps, const float eye[3], const float vp[16], float range, float ref_height, int cap,
                 b3gfx::FrameParams::Night::Street* out, float* cut = nullptr, int* seen = nullptr);
int select_boards(const std::vector<NightBoard>& boards, const float eye[3], const float vp[16], int cap, b3gfx::FrameParams::Night::Board* out);
// The coronas of the lamps, halos and floodlights (lamp_corona: gain, half size, least share of the view); day_fittings
// set: TUNNEL LIGHTS by day, those fittings' halos only
// nightlights5: `unit_alpha` (per track unit 0..1: drawn and faded in; null: every light) gates each light by its unit,
// and the glows reach `far` m (300: as before; past 300 m they keep shrinking and dimming to 20 % at `far`)
// nightlights5: the distant lamps' look (a place's farglow line): the glow's drop from 80 to 300 m, its level at 300 m,
// its drop from there to the far limit (0.65, 0.35, 0.15: 35 % at 300 m, 20 % at the end), and the far tier's ground
// tier's strength (`pools`: select_far_lamps, the lamps past the pools' reach lit as pools to 400 m; 0 none) with the
// pools' cut (select_lamps' distance)
struct FarGlow {
    float drop = 0.65f, level = 0.35f, drop_far = 0.15f, pools = 1.0f, cut = 120.0f;
    float pool_shape = 24.0f, ref_height = 12.0f;   // (the pools' fade end and reference height: a ground glow's size)
};
void apply_far_glow(const LightsFile& f, const std::string& version, FarGlow& out);   // the last farglow line's values
void lamp_coronas(const Camera& cam, const float lamp_corona[3], const std::vector<NightStreet>* day_fittings, const std::vector<NightStreet>& night_streets,
                  const std::vector<NightGlow>& night_glows, const std::vector<NightBoard>& night_boards, std::vector<CoronaQuad>& quads,
                  const std::vector<NightStrip>* strips = nullptr, const std::vector<NightRect>* rects = nullptr,
                  const std::vector<float>* unit_alpha = nullptr, float far = 300.0f, const FarGlow* far_glow = nullptr);
// nightlights5: a draw's track unit ("unit N" in its part; -1 none: backdrops, props); the lights without one (a file's)
// the unit whose centre is nearest (the model's waypoints: the units' centres in stream order)
int draw_unit(const b3asset::DrawRange& d);
void assign_units(const std::vector<std::array<float, 3>>& centres, NightLightSet& lights);
// nightlights5: the far tier -- the lamps past the pools' reach (from 80 % of their cut, fading in where the pools
// fade out), nearest first, at most `cap`, x `strength`; `from`: the distance from the eye their light can start at
// (the shader tests them on farther pixels only)
// nightdist (§35.11): out to `reach` (FarReach: m from the eye, faded out from `fade` m; 400 / 300 before), each x its
// unit's share (`unit_alpha` as lamp_coronas': a lamp's pool comes with its glow; null: every lamp); at the cap the
// lamps fade out by the distance of the first one left out and by rank, as the pools do (none pops)
// `budget`: the far tier's cost bound (FrameParams::Night::far_budget, screens of pixels shaded)
struct FarReach { float reach = 700.0f, fade = 450.0f, budget = 2.0f; };
// nightdist (§35.11): the other cars' headlight beams (View::night_lamps) out to kBeamFar m from the eye (150 before,
// cut there), each x beam_fade: full to 70 % of kBeamFar, 0 at it, and at the cap (`cut`: the distance of the first car
// left out, 1e9 none) from 0 at the cut up to full at 80 % of it, so no beam pops on or off as the cars move
constexpr float kBeamFar = 250.0f;
inline float beam_fade(float de, float cut) {
    const auto smooth = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); };
    const float far = 1.0f - smooth((de - 0.7f * kBeamFar) / (0.3f * kBeamFar));
    const float at_cap = cut < 1e8f ? 1.0f - smooth((de - 0.8f * cut) / std::max(0.2f * cut, 1e-3f)) : 1.0f;
    return far * at_cap;
}
FarReach far_reach_env();   // $B3_NIGHT_FAR = "reach m, fade start m, budget" (diagnostics; the defaults otherwise)
int select_far_lamps(const std::vector<NightStreet>& lamps, const float eye[3], const float vp[16], float range, float ref_height, float cut,
                     float strength, int cap, b3gfx::FrameParams::Night::FarStreet* out, float* from,
                     const FarReach& reach = FarReach{}, const std::vector<float>* unit_alpha = nullptr);
// nightlights2: the lights file's long lights near the camera (nearest first, at most `cap`), as the spot pass takes them
int select_areas(const std::vector<NightStrip>& strips, const std::vector<NightRect>& rects, const float eye[3], const float vp[16], int cap,
                 b3gfx::FrameParams::Night::Area* out);

// nightlights2 (layered, Fable's review): a place's lights files, each applied over the ones before it, the lowest first:
// the port's own (<program folder>/lights; macOS: also the app's Contents/Resources/lights), the active mods' [lights]
// folders (set_mod_lights_folders: in load order, the highest priority first; applied the lowest first, so a higher one
// goes over it), the player's own (<user data folder>/lights), then $B3_NIGHT_LIGHT_FILES_DIR. A file's change / remove
// lines match the lights as they stand before it, so a player's file can change or remove a shipped light. None with
// $B3_NIGHT_LIGHT_FILES=0.
std::vector<std::string> find_lights_files(const std::string& route);
std::string user_lights_file(const std::string& route);   // where the player's own file for the place is (or would be)
// the layers read and parsed, in order (a file not read or not a lights file left out; `log`: a line for each, and each
// line of a file not understood)
struct LightsLayer { std::string path; LightsFile file; };
std::vector<LightsLayer> read_lights_layers(const std::string& route, std::vector<std::string>* log = nullptr);
void set_mod_lights_folders(std::vector<std::string> folders);
// a larger file is not read (a mod's file is not trusted); nightlights6: 8 MB (a place's drawn windows can pass 1 MB), the
// editor's own file read with no such limit (read_text's max)
constexpr std::uintmax_t kMaxLightsFileBytes = 8u << 20;
bool read_text(const std::string& path, std::string& out, std::string* why = nullptr, std::uintmax_t max = kMaxLightsFileBytes);

// nightlights4 (windows): a windows texture's look from the files' texture lines (the last layer's for each key), and
// the windows set by hand (cells lines) as the emissive pass' table
struct WindowLook {
    int has = 0;   // LightLine::kWin* bits given
    float lit = 0.42f, level = 1.0f, rgb[3] = {1, 1, 1};
    int seed = 0, tint = 0, grid[2] = {0, 0};
    std::vector<std::array<float, 4>> rects;   // nightlights6: the windows drawn by hand (has kWinRects)
    std::vector<std::array<float, 4>> signs;   // nightlights6: its signs (self-lit), and their brightness
    std::vector<std::uint8_t> rect_shapes, sign_shapes;   // (kRectShape...; empty: all rectangles)
    std::vector<std::array<float, 4>> not_windows;        // (the editor's: regions its pane finder leaves alone)
    float night_alpha = 1.0f;                             // (has kNightAlpha: the opacity at night; 0 opaque, else alpha x it)
    std::vector<std::array<float, 4>> lamp_heads;         // (has kLampHeads: the region rule's heads; the light type)
    std::vector<std::uint8_t> lamp_head_shapes;           // (headshape: kRectShape...; empty: all rectangles)
    std::uint8_t lamp_light = 0, lamp_aim = 0;
    bool lamp_painted = false;                            // (painted: lamps=painted)
    float lamp_rgb[3] = {1.0f, 0.86f, 0.66f};   // (nightwin2: a lamp head's glow, its lampcolour=; the warm white)
    float sign_level = 1.0f;
    bool operator==(const WindowLook&) const = default;
};
using WindowLooks = std::map<std::string, WindowLook>;
void apply_window_looks(const LightsFile& f, const std::string& version, WindowLooks& looks);
// a window's key (as emissive.frag computes it): the texture's window id, the 25 m block, the facing (0 N +z, 1 E +x,
// 2 S -z, 3 W -x), the cell; never 0
std::uint32_t window_key(std::uint32_t win, int bx, int by, int bz, int face, int cx, int cy);
// nightlights6: a drawn window's cell -- rectangle i of the texture in its repeat (rx, ry): cx = rx x 64 + i % 64, cy =
// ry + (i / 64) x 4096 (rectangles 0..63 as before: the cells lines written with 64 a texture keep their windows); and back
inline void rect_cell(int rx, int ry, int i, int& cx, int& cy) { cx = rx * 64 + (i & 63); cy = ry + (i >> 6) * 4096; }
inline void cell_rect(int cx, int cy, int& rx, int& ry, int& i) {
    rx = cx >= 0 ? cx / 64 : -((-cx + 63) / 64);
    const int g = (cy + 2048) >= 0 ? (cy + 2048) / 4096 : -((-(cy + 2048) + 4095) / 4096);
    ry = cy - g * 4096;
    i = g * 64 + (cx - rx * 64);
}
inline int window_face(const float n[3]) { return std::fabs(n[0]) > std::fabs(n[2]) ? (n[0] > 0 ? 1 : 3) : (n[2] > 0 ? 0 : 2); }
struct WindowTable {
    std::map<std::string, std::uint16_t> ids;   // the textures with cells by hand: 1, 2, ... (sorted by name)
    std::vector<std::uint8_t> keys, vals;       // RGBA8, width x (slots / width): a key's bytes; r 1 dark / 2 lit
    int slots = 0, width = 256, dropped = 0;
    // nightlights6: the textures' window rectangles, RGBA8, rect_width texels a row. Each texture's block: 8 x 8 cells of
    // the UV square (a texel each: the cell's first entry in the block's index list, its count, 16-bit), then its windows
    // and signs, two texels each (u0, v0 then u1, v1 as 16-bit fractions, high byte first; u0's low 2 bits the shape,
    // u1's low bit 1 a sign), then the index list (16-bit rectangle numbers, two a texel): a pixel tests only its cell's
    // rectangles (up to kMaxWinRects windows and as many signs a texture)
    std::vector<std::uint8_t> rects;
    int rect_width = 512, rect_count = 0;   // (rect_count: the table's texels in use)
    int rect_dropped = 0;                   // (textures past kMaxWinTableTexels: left on the grid)
    int crowded_cells = 0;                  // (grid cells reaching more than kGridPanes panes, at kMaxGrid)
    std::map<std::string, std::pair<int, int>> rect_at;   // (the block's first texel, windows); the signs follow the windows
    std::map<std::string, int> sign_count;
};
// nightlights6 (Fable's review: a small file of runs could ask for gigabytes): the rectangles' table at most this many
// texels (16 MB); a texture whose block would pass it stays on the grid (one log line)
constexpr int kMaxWinTableTexels = 1 << 22;
// the owner's pick (the mask bake): a texture's panes as a grid -- per cell of G x G the windows reaching into it and the
// signs, kGridPanes each (16-bit numbers + 1; 0 none); G 32 .. kMaxGrid, the smallest with no crowded cell. The shader
// fetches one cell and tests those panes (emissive.frag rect_hit). A block: a header texel (G), the windows' grid (two
// texels a cell: four pane numbers), the signs' grid, then two texels a rectangle. kMaxWinTableTexels bounds the whole
// table (16 MB); a block is at most ~1 MB (G 256)
constexpr int kGridPanes = 4, kMaxGrid = 256;   // (4: two texels a cell and side)
static_assert(2 * 1024 + 1 < 65536, "a pane's number + 1 is 16-bit (kMaxWinRects windows + as many signs)");
// nightlights6: the looks' window rectangles into the table (after build_window_table)
void add_window_rects(const WindowLooks& looks, WindowTable& out);
// lampsign: the heads' cells into the table's keys (after build_window_table; the keys grow as needed)
void add_head_cells(const std::set<std::array<int, 3>>& cells, WindowTable& out, std::uint8_t state = kHeadState);
// the layers' cells lines (later layers over earlier ones, cell by cell) as a table
void build_window_table(const std::vector<const LightsFile*>& layers, const std::string& version, WindowTable& out);
// a draw's windows from the looks and the table (after fixture_tag, with the mode it gave: a windows draw only)
void window_tag(b3gfx::DrawItem& it, std::uint8_t mode, const std::string& name, const WindowLooks& looks, const WindowTable& table);

// nightlights2: the lights file of the place (lights_file.h) over what was found. Its change / remove lines first, each
// matched to the nearest found light of its kind within kMatchRadius (stale: those that match none, "line N: ..."),
// then its adds; the lines for another version (only=) left out. The texture lines rewrite a fixture list (the region's
// table) in place.
struct LightsFile;
// (stale: at most kMaxErrors kept, then "and N more"; notes: a list cut at kMaxLightsPerKind)
struct LightsApplied { int added = 0, changed = 0, removed = 0, textures = 0, generated_off = 0; std::vector<std::string> stale, notes; };
constexpr std::size_t kMaxLightsPerKind = 3 * std::size_t(kMaxLinesPerKind);   // after each layer, a kind's lights at most this many (the rest left out; nightlights6: three full files)
void apply_lights(const LightsFile& f, const std::string& version, std::vector<NightStreet>& lamps, std::vector<NightBoard>& boards,
                  std::vector<NightGlow>& glows, std::vector<NightStrip>& strips, std::vector<NightRect>& rects, LightsApplied* report);
int apply_fixture_lines(const LightsFile& f, const std::string& version, std::vector<std::string>& fixtures);

}  // namespace b3night

#endif
