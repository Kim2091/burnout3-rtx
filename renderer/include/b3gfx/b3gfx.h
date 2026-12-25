// b3gfx: the port's thin GPU layer (docs/native-renderer.md §5 and §10). Backend today: SDL3 SDL_GPU (Vulkan on
// Windows/Linux, Metal on macOS; D3D12 once DXIL shaders are generated). The interface is backend-neutral (opaque
// ids, no SDL types) so a bgfx or raw Vulkan backend stays possible.
//
// Scope of this first cut: static meshes (b3gfx::Vertex), RGBA8 textures with stored or generated mip chains, three
// blend modes, reverse-Z depth (D32F), MSAA resolved into the swapchain, uncapped presentation (IMMEDIATE, else
// MAILBOX, else VSYNC), and an offscreen target with read-back for headless checks.
#ifndef B3GFX_B3GFX_H
#define B3GFX_B3GFX_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <map>
#include <vector>

struct SDL_Window;

namespace b3gfx {

// Must match b3asset::Vertex (static_assert in the viewer): pos, normal, uv, RGBA8, two u16 (ignored here).
struct Vertex {
    float pos[3];
    float normal[3];
    float uv[2];
    std::uint32_t rgba;
    std::uint16_t extra[2];
};
static_assert(sizeof(Vertex) == 40, "vertex layout");

enum class Blend : std::uint8_t { kOpaque, kAlphaTest, kAlpha };
enum class PresentMode : std::uint8_t { kUncapped, kVsync };

struct Options {
    int msaa = 4;                              // 1, 2, 4 or 8 (clamped to what the device supports)
    PresentMode present = PresentMode::kUncapped;
    float anisotropy = 16.0f;                  // 0 or 1 = off
    bool point = false, mip_nearest = false;   // settings1: the 3D textures' filter (point; bilinear = mip_nearest); the 2D stays bilinear
    bool debug = false;                        // backend validation layers
    std::string driver;                        // "" = SDL's choice, or "vulkan" / "metal" / "direct3d12"
    int frames_in_flight = 0;                  // lat1: window frames the GPU may queue (1..3; 0 = SDL's default, 2)
    // fifauto: FRAMES IN FLIGHT Auto's queue (frames_in_flight 1 or 2): SDL's queue stays at 2 and one frame in flight is
    // held by the device itself (wait_swapchain waits for the last window frame's fence), so a change at run time is a
    // flag, not SDL_SetGPUAllowedFramesInFlight (which stalls and flushes the GPU's queue: a hitch at every change)
    bool frames_soft = false;
    // perf1 (docs/native-renderer.md §33.8): an ordered dither of +-dither/2 output steps at the present pass, against the
    // visible 8-bit steps of shallow gradients (the sky); 0 = off (the default: output byte-identical)
    float dither = 0.0f;
    // ps2out (issue #24; docs/native-renderer.md §11.1): the PS2's output, 15-bit colour with the game's rotating ordered
    // dither (the present blit into the PSMCT16S display buffer, DTHE with the four DIMX matrices); off: the output as
    // before (byte-identical)
    bool ps2_output = false;
    // texlod (issue #24): the track's textures at the GS's mip levels (DrawItem::lod_*: by depth, K and MXL as the game
    // sets them, whatever the resolution); off: the GPU's own (the default, byte-identical)
    bool ps2_texture_lod = false;
    // spheremap (issue #24): the cars' env pass through the game's 256 x 256 sphere map at its per-vertex s / t (car.vert /
    // car.frag); off: the reflected ray looks the env map up per pixel (the default, byte-identical)
    bool ps2_reflection_map = false;
    // effects2: the 3D picture (scene, effects and the full-screen passes) drawn at this share of the output's size, then scaled
    // up into it; the 2D stage stays at the output's size. 1 = the picture as before (the default: output byte-identical).
    // perf4 (supersampling): above 1 (up to 2) drawn larger and brought down with an area (box) filter
    float render_scale = 1.0f;
    // finalfix: SUN SHADOWS and AMBIENT OCCLUSION on at start (b3replay::scale_options): their pipelines are made with the
    // fixed set (warm_pipelines), not at their first draw in the first race. sun_shadow_side: the map's side (texels) the
    // supersampling budget keeps aside for it (0: none). Drawing does not depend on these: the frame's FrameParams decide.
    bool warm_sun_shadows = false, warm_ambient_occlusion = false;
    bool warm_road_refl = false;   // roadrefl: ROAD REFLECTIONS on at start: its pipelines made with the rest
    int sun_shadow_side = 0;
    // uploadbatch: the route's uploads batched (Device::upload_batch, where it applies: Vulkan with a window, SDL 3.4.2);
    // false: one submit per upload (pc_settings upload_batch = 0; $B3_UPLOAD_BATCH wins)
    bool upload_batch = true;
    // scenedepth: the passes that read the depth take the scene pass's own (1) instead of a depth pre-pass (0); -1: the
    // default (include/b3gfx/scene_depth.h scene_depth_mode: night's frames, nightdepth). $B3_SCENE_DEPTH (0 / 1) wins
    int scene_depth = -1;
    // nightdepth (Fable): with the default (night's frames), the two-target pipelines are made at start only when night
    // can be on from the start (EXTRAS > NIGHT, $B3_NIGHT: pcsettings scale_options), else at the first night race's
    // load (Device::prepare_scene_depth): a day player builds nothing more
    bool scene_depth_warm_night = false;
};

// hdgpu: `bc` = 1 / 2 / 3 (b3asset/bc.h kBC1..kBC3): `rgba` points at `bytes` of BC blocks instead (Device::supports_bc)
struct TextureLevel { int w = 0, h = 0; const std::uint8_t* rgba = nullptr; int bc = 0; std::size_t bytes = 0; };

using BufferId = std::uint32_t;
using TextureId = std::uint32_t;
constexpr std::uint32_t kNone = 0xFFFFFFFFu;
constexpr float kSolidBlendShare = 0.85f;   // lampleak: DrawItem::solid_blend's share of nearly opaque texels

// How a draw is shaded. kSimple: tint x vertex colour x texture with an optional N.L light (cars, legacy). kTrack: the
// game's track model (docs/native-renderer.md §11): the track VU1 programs' per-vertex math (types 0/6, 1 specular
// alpha, 2 reflection texgen, instances' colour) and the GS (MODULATE, alpha test, ALPHA/FIX blends), drawn into the
// half-intensity "GS frame" that the present pass scales by FrameParams::present_scale. kSky: kTrack on vertices that
// are directions around the camera (sky dome, docs/sky-enviro.md), at the far plane.
// kCar: the game's car model (docs/car-shading.md, b3asset/carshade.h): VU1 0x46BB80's SH irradiance lighting and
// Fresnel alpha, then the GS: MODULATE, ALPHA_1, and the environment pass (ALPHA_2 by the destination alpha) folded into
// the same draw (see CarParams); drawn among the opaque draws in list order (glass included: the game draws cars before
// the full-screen specular).
enum class Shading : std::uint8_t { kSimple, kTrack, kSky, kCar };

// Per part / mesh entry inputs of the car model, in world space (VU0 0x47F6D0's part-space constants rotated back: the
// lighting and reflection are invariant under the part rotation, b3vucheck_car --shader checks it).
struct CarParams {
    float sh[16] = {};               // column-major 4x4 irradiance matrix (R&H) of the car's 9 SH coefficients, world axes
    float light[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // normal -> lighting axes (the body's rotation for
                                     // panels: RenderObject's bool false reuses the body's SH matrix [C])
    float sh_k = 0.0f;               // b3asset::car_irradiance_k for the lighting axes' at row
    float view_dir[3] = {0, 0, 1};   // normalise(car position - camera position), world (VU1 970)
    float base[4] = {}, full[4] = {};  // VU1 1010 / 1011 in GS units: colour = base + E (full - base), Fresnel alpha
    float env_colour[4] = {};        // VU1 1012: env-pass vertex colour (GS units)
    bool alpha_as = false;           // ALPHA_1 C = As (0x44) instead of FIX (0x64)
    float fade = 1.0f;               // in (0, 1): a screen-door fade (the Time Attack ghost); negative (traffic-popin):
                                     // the car at opacity -fade over the frame (premultiplied blend, Z still written)
    float fix = 128.0f;              // ALPHA_1 FIX byte
    int env_mode = 0;                // 0 no env pass (or ALPHA_2 0x6A), 1 ALPHA_2 0x54 lerp by Ad, 2 ALPHA_2 0x58 add Cs Ad
    std::uint32_t env_texture = 0xFFFFFFFFu;  // the sky backdrop sampled with the env-map dome mapping (kNone: black)
    bool env_frame_units = false;    // fe2: env_texture holds frame units (texel / 255) instead of display units (x 0.5)
    float reflect = 0.0f;            // > 0: the enhanced reflections' strength (car.frag: Fresnel sky / horizon / sun on the paint
                                     // and glass, in place of the game's env pass); 0: the game's pass as it is
    std::uint32_t env_world = 0xFFFFFFFFu;  // reflect-tunnel: a Device::render_env map (the track around the car, in front of
                                     // env_texture's sky), kNone: the sky alone
    float sky_open = 1.0f;           // 0..1: how much sky the car sees (its SH irradiance's upward share; the enhanced reflections'
                                     // gate: low in tunnels and under cover)
    int zones = 0;                   // RenderDeformedObject's zone count (8 body, 2 panel; 0 = RenderObject, undeformed)
    float zone[8][16] = {};          // its zone matrices, part space, column-major (VU1 974 + 4 k)
    // carpaint (docs/remaster-features.md §17, b3asset/carpaint.h): the player's own paint over the atlas, drawn only.
    // paint_mode 0 (the default): the texture as it is. Bit 0: the paint recoloured (main paint -> paint, second colour ->
    // paint2, each at the texel's shade: its brightest channel / paint_ref). Bit 1: decals off (decals and second colours
    // -> paint at the shade the mask holds). Bit 2 / 3 (padpaint): the finish, metallic / pearl (car.frag). paint_mask:
    // the car's CarPaintMap::mask texture (kNone: mode ignored)
    int paint_mode = 0;
    float paint[3] = {}, paint2[3] = {};   // texel units (texel byte / 255)
    // paint2: bit 4 the decals coloured (the mask's decals and second colours -> paint3 at the texel's shade), bit 5 a
    // wheel's bright texels tinted to paint4 at their shade (the rims; the tyre and the darker disc and hub keep theirs)
    float paint3[3] = {}, paint4[3] = {};
    bool wheel = false;                    // paint2: one of the wheels' draws (b3view::add_car_draws)
    bool glass = false;                    // the glass entry's draw (the windows: CarModel::Draw::glass_entry), for
                                           // renderers that give the glass a material of its own (the Remix backend)
    // A lamp's mesh entry (the lens: its material mask's light bits 2..7, b3replay/taillights.h: 0x04 head, 0x08 tail,
    // 0x10 brake, 0x20 / 0x40 indicators, 0x80 reverse; 0: not a lamp) and how lit it is now (0 off .. 1 full): the
    // game's lit bits (flat 192), and where night mode or the rain turns the lights on the head lamps at 1 and the rear
    // lamps at the tail level, up to 1 while braking. For renderers that make the lens itself glow (the Remix backend).
    std::uint8_t lamp = 0;
    float lamp_level = 0.0f;
    float paint_ref = 1.0f;
    std::uint32_t paint_mask = 0xFFFFFFFFu;
};

struct DrawItem {
    BufferId vertices = kNone, indices = kNone;  // index buffer of u32
    // texlod (issue #24): the GS's mipmap choice for a track draw, as AccessTexture 0x221A70 sets TEX1: LOD = (log2(w) << L)
    // + K (+ the frame's FOV bias when the texture has mips), MXL the last level, trilinear for material type 6 (else the
    // nearest level); lod_on false: the GPU's own choice (the default; also every draw that is not a track draw)
    bool lod_on = false, lod_lcm = false, lod_trilinear = false;
    std::int8_t lod_l = 0, lod_mxl = 0;
    float lod_k = 0;   // K (units of one level)
    std::uint32_t first_index = 0, index_count = 0;
    TextureId texture = kNone;                   // kNone = white
    Blend blend = Blend::kOpaque;
    float tint[4] = {1, 1, 1, 1};
    // weather (§38): the sky dome and backdrops in the rain by day: their colour pulled this far (0..1) to its own grey,
    // a cool overcast (mesh.frag; 0: as drawn)
    float overcast = 0;
    // weather (§38): the share of this draw under a roof (tunnels, covered roads), 0..1: its road stays that much dry
    // (FrameParams::Surface::wet x (1 - dry))
    float dry = 0;
    float model[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // column-major
    float lighting = 1.0f;                       // 0 = unlit (prelit vertex colour), 1 = simple N.L
    float alpha_ref = 0.5f;                      // Blend::kAlphaTest: discard below
    // kTrack / kSky only:
    Shading shading = Shading::kSimple;
    int track_type = 0;                          // material type 0..7 (+0x00)
    float track_param[2] = {0, 0};               // material +0x04 / +0x08 (specular strength / exponent)
    float instance[4] = {0, 0, 0, -1};           // instances: rgb = colour in GS bytes / 128, w = alpha in GS bytes; w < 0: none
    std::uint32_t gs_test = 0;                   // GS TEST_1 of the material (alpha test)
    bool textured = true;                        // false: the GS takes the vertex colour as is
    // roadrefl (FrameParams::RoadRefl): an opaque track draw with ground in it (faces turned up), set at the load; only these
    // are drawn again into the road mask
    bool ground = false;
    // sparkrefl: a short-lived additive particle (sparks, crash sparks, fire): with ROAD REFLECTIONS on it also marks the
    // frame alpha where it lands, and the reflection's trace takes little of it (a scrape's shower of sparks mirrored in a
    // wet road read as a glare patch)
    bool particle = false;   // (with `ground`, after `textured`: the struct's padding, so DrawItem stays within 320 bytes)
    float blend_fix = -1.0f;                     // >= 0: blend by this constant (GS ALPHA with C = FIX), not by As
    // lampleak (the owner's AS/C2 car park: its columns, a blended texture, lit through by the lamps inside): a blended
    // track draw whose texture is nearly opaque (kSolidBlendShare of its texels 0.75 alpha or more, the draw's tint not
    // faded) -- with the night lights' spot pass on, it goes into the depth those lights read, as an opaque draw does
    bool solid_blend = false;
    bool cull = false;                           // back faces culled (CCW front, right-handed view)
    float uv_scroll = 0.0f;                      // added to u (material flag 0x200)
    // Post-fog stage (crash2, §12.9): CB3World::Render draws CB3GameData::Draw's B3Im3d objects after the fog pass. Such
    // items draw after the effects stage, in list order, unfogged, Z tested and written (B3Im3d keeps the camera's ZBUF).
    bool post_fog = false;
    // Night mode (a remaster feature, off by default; docs/remaster-features.md §17): a headlight pool (shaders/light.frag
    // over mesh.vert's simple model: uv = lateral / forward metres, colour = the lamp's, normal.x = the car's half width),
    // drawn in the post-fog stage after the night darkening, the pre-grade colour x the lamp's blended over the frame
    // with the beam's alpha (FrameParams::Night::spot false only: the presets without the spot pass), Z tested, not written.
    // `night_shape` is the shader's beam (tan of the half angle, range, the near pool's gain, the far throw's gain). Only FrameParams::night.on frames
    // carry such items.
    bool night_light = false;
    float night_shape[4] = {0, 0, 0, 0};
    // Night mode: a post-fog effect that gives light (coronas, sparks, fire, the explosion flash) is drawn after the
    // grade, so it stays bright and feeds the bloom; the other post-fog draws (smoke, dust, debris) are graded with the
    // frame. Ignored by day.
    bool night_glow = false;
    // Night mode (nightlights, §17.2): a track draw whose texture is a light fixture (a tunnel's lamp strips and panels, by
    // texture name per region). At night it is drawn once more after the grade and the night sky (beside the coronas),
    // depth GEQUAL, keeping only its bright texels at their pre-grade colour (1), or every texel (2: a backlit panel, an
    // advertising light box), so the lamps and signs glow and reach the bloom; or (3, nightfix) a billboard lit from the
    // front by its own floodlights: every texel at its pre-grade colour x a warm lamp tint (FrameParams::Night::board).
    // 4 (nightfix round 3): a facade's windows, each lit or not by a hash of its place (night_cols x night_rows windows
    // per texture repeat, its dark glass texels below the texture's mean light night_mean / 255); 5: a shop front (its
    // glass bright and warm, the rest a warm wash). 0: none. Ignored by day.
    std::uint8_t night_emissive = 0;
    std::uint8_t night_mean = 0, night_cols = 0, night_rows = 0;
    // nightlights4 (windows, the lights files): the facade's windows -- lit share (0: the game's 42 %, else /255), level
    // (0: x1, else /64), the pattern's seed (0: the game's own), tint (0 the game's mix, 1 warm, 2 neutral, 3 cool, 4
    // night_tint_rgb / 255 x 4), and its id in FrameParams::Night's window table (0: no cells by hand)
    std::uint8_t night_lit = 0, night_level = 0, night_tint = 0;
    std::uint8_t night_tint_rgb[3] = {64, 64, 64};
    std::uint16_t night_seed = 0, night_win = 0;
    std::uint32_t night_rect_first = 0;   // nightlights6: its texture's block in Night::win_rects (b3night::WindowTable)
    std::uint16_t night_rect_count = 0;   // its windows there (0 and no signs: none, the grid)
    std::uint16_t night_sign_count = 0;
    std::uint8_t night_alpha = 0;         // nightlights6: its opacity at night (0 as by day, 255 opaque, else its alpha x n / 32)   // nightlights6: its signs, after its windows in Night::win_rects (self-lit)
    std::uint8_t night_sign_level = 0;   // their brightness x32 (0: 1); a whole-texture sign's (kind panel) too
    // TUNNEL LIGHTS (nightfix §35.4): 1 a tunnel or underpass light fitting; by day with FrameParams::day_glow its bright
    // texels are drawn once more, brighter (an emissive boost, as the Xbox version's tunnel lights); xboxglow (§35.5): 2 a
    // lamp outside the tunnels (street lamps, lit signs, traffic lights): its glow mask only, no day glow (TUNNEL LIGHTS'
    // Xbox all lamps, which lit them by day, was withdrawn)
    std::uint8_t day_glow = 0;
    // xboxglow (§35.5): the texture's alpha is a glow mask (the lamp's lit part, painted for the Xbox renderer; the PS2
    // draws the surface opaque and ignores it): the fixtures' glow by day and at night is the masked texels, not a
    // brightness threshold
    bool glow_mask = false;
    // kCar only. Held by pointer: CarParams is ~700 bytes (zone matrices), and a track item is copied into the draw list
    // ~2,000 times a frame; only the few car items own one. car() reads (defaults when none), car_mut() makes / unshares it.
    std::shared_ptr<CarParams> car_;
    const CarParams& car() const { static const CarParams none; return car_ ? *car_ : none; }
    CarParams& car_mut() {
        if (!car_) car_ = std::make_shared<CarParams>();
        else if (car_.use_count() > 1) car_ = std::make_shared<CarParams>(*car_);
        return *car_;
    }
    // Effects stage (fx1, docs/native-renderer.md §14): drawn after every other draw (after the blended ones), in list
    // order, as CB3World::Render draws shadows and the pre-fog effects after the track, the cars, the full-screen
    // specular and the props. Shaded like kTrack (MODULATE, TEST_1, fog); the GS ALPHA register `gs_alpha` (A, B, C, D
    // in bits 0-7; C = FIX takes `blend_fix`) picks the blend, the frame alpha is kept (FBMSK 0xFF000000), Z is tested
    // (GEQUAL) but not written, and `clamp_uv` is the GS CLAMP_1 region clamp.
    bool effect = false;
    std::uint8_t gs_alpha = 0x44;
    bool clamp_uv = false;
    // HUD / 2D stage (hud1, docs/native-renderer.md §17): drawn last (after the post-fog stage), in list order, into
    // the GS frame like everything else (the game's Gt2d passes draw into the render buffer before its present blit).
    // Vertices are positioned by `model` alone (the 2D space -> clip space map; view_proj is not applied), no depth
    // test or write, no fog. Shaded like kTrack (MODULATE: set shading = kTrack, textured), blended by the GS ALPHA
    // `gs_alpha` (A, B, C, D in bits 0-7: every mode Gt2dRenderer::SetBlendMode selects, 0x44 0x48 0x42 0x2A 0x54 0x58
    // 0x52 0x6A; blend_fix < 0), or not blended (`overlay_blend` false: PRIM ABE clear); RGB written, frame alpha
    // kept, except `alpha_only` (FRAME FBMSK clear with 0x6A: only the frame alpha takes As). `scissor`: x0, y0, x1, y1
    // as fractions of the output (top left origin; x1 <= x0: none); `point_sample`: TEX1 nearest (else bilinear);
    // `repeat_u` / `repeat_v`: CLAMP_1 WMS / WMT REPEAT (else clamped to the edge).
    bool overlay = false;
    bool overlay_blend = true;
    // propshadow1 (PROP SHADOWS): a track draw that casts a sun shadow while FrameParams::SunShadow::props is on (the
    // props, the dynamic props, the units' instances: lamp posts, signs, barriers); set once when the track is indexed
    bool sun_caster = false;
    float sun_radius = 0;   // its mesh's bounding radius round the model origin (world metres): the caster box test
    bool alpha_only = false;
    bool point_sample = false;
    bool repeat_u = false, repeat_v = false;
    // `sharp_alpha` (hud2, a display choice, not the GS): the texture's alpha is coverage (the fonts) and the 2D space is
    // magnified: the bilinear coverage is re-thresholded at 0.5 with a one-pixel ramp (a distance-field style edge)
    bool sharp_alpha = false;
    float sharp_level = 0.5f;   // mac5: the coverage threshold (thin fonts lower, so their strokes keep their weight)
    float scissor[4] = {0, 0, 0, 0};
    // fe2 (docs/native-renderer.md §24): a 2D-stage draw with depth, the World Tour globe's B3Im3d batches (the game
    // draws them between Gt2d Suspend / Resume with Gt2dRenderer::EnableZTest(true)): Z tested GEQUAL against the
    // frame's depth (reverse-Z, as the scene), written with `overlay_zwrite`; `model` still maps the vertices to clip.
    bool overlay_ztest = false, overlay_zwrite = false;
    // perf4: the vertices' box in the model's own space (before `model`): lo x, y, z, hi x, y, z (lo > hi: not known). The
    // sun's occlusion pass leaves out an item whose box lies wholly outside FrameParams::sun_box (it could not cover any of
    // it: the result is the same); items without one are always drawn there.
    float bounds[6] = {1, 1, 1, 0, 0, 0};
    // whitesky: the draw leaves the frame alpha as it is (the GS FRAME's FBMSK 0xFF000000: b3asset SkyLayer::fbmsk, the
    // sky's blended components); keeps_frame_alpha
    bool frame_alpha_masked = false;
};

// whitesky (docs/sky-enviro.md S.1 / S.3): a blended draw the game makes with the frame alpha masked (the sky's clouds:
// GS ALPHA 0x44, FBMSK 0xFF000000) leaves the frame alpha as the dome wrote it (0 above the horizon), so the full-screen
// specular (ROAD SHINE, colour x frame alpha) passes over the sky as on the PS2. Written, the clouds' alpha (up to 0x80)
// took the whole specular colour: a white sky wherever there were clouds. From the draw's own mask, not its shading.
inline bool keeps_frame_alpha(const DrawItem& it) { return it.frame_alpha_masked && it.blend == Blend::kAlpha; }

// windowtint (WINDOW LIGHT COLOUR): the window tint emissive.frag takes for a draw (0 mixed, 1 warm, 2 neutral, 3 cool, 4
// its own RGB) under the frame's override `win_tint` (FrameParams::Night: -1 none): the override wins, except over a
// custom RGB tint -- unless that RGB is one of the presets' (the grid's or the drawn windows' warm / neutral / cool, in
// the 1/64 steps the draw keeps)
inline int window_tint(int win_tint, int tint, const std::uint8_t rgb[3]) {
    if (win_tint < 0 || win_tint > 3) return tint;
    if (tint != 4) return win_tint;
    static const float kPreset[6][3] = {{1.0f, 0.78f, 0.48f}, {1.0f, 0.92f, 0.76f}, {0.74f, 0.86f, 1.0f},   // (the grid's)
                                        {1.0f, 0.72f, 0.4f}, {1.0f, 0.9f, 0.72f}, {0.78f, 0.9f, 1.0f}};    // (the drawn windows')
    for (const auto& p : kPreset) {
        bool same = true;
        for (int k = 0; k < 3; ++k) {
            const int q = int(p[k] * 64.0f + 0.5f);
            same = same && (int(rgb[k]) - q <= 1 && q - int(rgb[k]) <= 1);
        }
        if (same) return win_tint;
    }
    return tint;
}

// The enhanced car reflections' look (docs/car-look.md; b3replay's carlook.h edits it live). Presentation only. The defaults
// are the shipped look; the same numbers are the hard-coded block carlook.cpp checks against (tests/test_carlook.cpp).
struct CarLook {
    float strength = 0.5f;          // the gloss layer's strength (0: no gloss; the paint's colour floor stays)
    float fresnel_power = 4.0f;    // paint / glass weight ~ floor + (1 - floor) (1 - n.v)^power
    float fresnel_floor = 0.10f;   // the face-on gloss
    float paint_gain = 1.2f;       // the brightness of the reflection on the paint (the clearcoat contrast; issue #24: was 1.6)
    float paint_darken = 0.0f;     // how much the paint darkens where it mirrors the ground (0: the game's colour is never scaled away)
    float glint_size = 1.0f;       // the sun glint's size
    float glint_gain = 0.8f;       // and its intensity (issue #24: was 1.5, hard white bands)
    float sky_gain = 0.9f;         // the sky's clouds in the reflection
    float horizon_gain = 0.8f;     // the bright haze hugging the horizon line
    float ground_level = 0.05f;    // the brightness of the ground below the horizon
    float haze = 0.0f;             // a uniform veil added to the environment (off)
    float glass_weight = 0.30f;    // glass: the reflection's weight face-on
    float glass_fresnel = 0.65f;   // and its growth to the edges
    float glass_gain = 1.3f;       // the brightness of the sky in the glass (issue #24: was 1.8, white-looking windows)
    float glass_darken = 0.45f;    // how much darker the glass itself goes
    float rim = 0.20f;             // the bright rim of the glass at the edges
    float colour_keep = 1.0f;      // 1: the reflection takes the paint's own colour (never tints); 0: the sky's colour
    float traffic = 0.55f;         // traffic cars' strength against the racers'
};

struct FrameParams {
    // TUNNEL LIGHTS (nightfix §35.4): > 0 by day with the setting on: DrawItem::day_glow draws glow, x this (0: nothing runs)
    float day_glow = 0;
    // xboxglow (§35.5): 2 Xbox (the masked texels self-lit at the texture's full colour, opaque: the frame's bloom makes
    // the glow), else (1) Glow
    int day_glow_mode = 1;
    CarLook car_look;              // the enhanced car reflections' look
    // gameopts (MIRROR MODE, tools/native/game_options.h): the 3D picture (with the 2D drawn into it: overlay_ztest) shown
    // reversed left to right, the rest of the 2D stage (the HUD, the menus) over it as it is. A view's own (split screen:
    // each view about its own middle). Off: the frame exactly as before
    bool mirror_x = false;

    float scene_time = 0;                        // s: the game world's clock at the shown moment (stands still in a pause, slow in slow motion)
    float view_proj[16];                         // column-major, reverse-Z (near -> depth 1, far -> 0)
    float clear[4] = {0.10f, 0.11f, 0.13f, 1.0f};
    float light_dir[3] = {0.4f, 0.8f, 0.3f};
    // Game frame model (kTrack / kSky draws):
    float eye[3] = {0, 0, 0};                    // camera position, world
    float right[3] = {1, 0, 0};                  // camera right vector, world
    float to_sun[3] = {0, 1, 0};                 // the environment's light 0 (towards the sun)
    bool no_specular = false;                    // RenderMesh's last argument: type-1/2 specular off
    float specular[3] = {0, 0, 0};               // full-screen specular colour in frame units (GS bytes / 255); 0 = off
    float present_scale = 1.0f;                  // 255/128: the game's present blit; 1 for kSimple-only scenes
    int output_phase = -1;                       // ps2out: the present's DIMX matrix (the game's tick & 3); -1: the device counts
    float lod_bias = 0;                          // texlod: log2(the game camera's horizontal FOV / 90), added to K of mipmapped textures
    // lines1: the camera's far plane for the line meshes' own fog (program 0x476130's F, docs/native-renderer.md §11.8).
    // Line meshes are kTrack draws of track_type 3: quads widened on the GPU to max(1, output rows / 448) pixels.
    float line_far = 10000.0f;
    float fog[4] = {0, 0, 0, 0};                 // z_scale, z_shift, fog_max, fog_sky (b3asset::FogModel)
    float fog_colour[4] = {0, 0, 0, 0};          // rgb in frame units; a = 1 enables fog on kTrack draws
    float sun_colour[4] = {0, 0, 0, 0};          // kCar env map: the sun blob's colour (frame units), a = 1: drawn
    // Sun corona and lens flare (water1, docs/native-renderer.md §21; b3asset/sunflare.h): drawn after the post-fog
    // stage and before the 2D stage, additive (Cs x As + Cd on RGB, frame alpha kept), As = the share of `sun_box` that
    // no Z-writing draw of this frame covers (the game's sky test, OcclusionTest 0x24C7E0), measured on the GPU before
    // the scene pass from the same draw list.
    struct SunSprite { float rect[4]; float uv[4]; float rgb[4]; };   // rect: NDC x0, y0, x1, y1 (+y up); rgb: GS bytes / 255
    std::vector<SunSprite> sun_sprites;          // the corona, then the lens-flare secondaries (at most 13)
    TextureId sun_texture = kNone;
    float sun_box[4] = {0, 0, 0, 0};             // NDC x0, y0, x1, y1 of the occlusion box (clamped to the screen)
    bool sun_occlusion = true;                   // false: As = 1 (no sky test: the corona shows through walls)
    // The frame's corona lights (corona array 0's slots: the cars' head, tail, brake and indicator lamps, the traffic
    // signals), world space, for a renderer that lights the scene from them (the Remix backend's sphere lights); the SDL
    // renderer draws the coronas themselves and ignores this. rgb: the slot's colour (GS bytes, the game's 64 x colour
    // x facing), size: the corona's size (m), source: b3replay::CoronaSource, index: the slot's place in its array.
    struct PointLight { float pos[3]; float rgb[3]; float size; std::uint8_t source; std::uint16_t index; };
    std::vector<PointLight> point_lights;
    // The front end's garage with a car on show: the middle of the car's floor area and its own axes (left, up, forward; unit length).
    // A device that traces its light puts lamps round the car (the game has only a baked map there); the others ignore it.
    struct Showroom { bool on = false; float at[3] = {0, 0, 0}; float axis[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; } showroom;
    // Boost radial blur (water1, §21; CB3RadialBlur::Render 0x2FA9A0, shaders/blur.frag): after the sun corona, before
    // the 2D stage, on half-size buffers; nothing when amount <= 0 or no mask. Values as CB3RadialBlurParams holds them.
    struct RadialBlur {
        float centre[2] = {0.5f, 0.5f};          // fractions of the view, y down
        float radius[2] = {1, 1};                // the mask's extent (fractions of the view)
        float uv_scale[2] = {1, 1};              // the first pass's zoom towards the centre (then squared twice)
        float colour = 1, amount = 0;
        bool flip = false;
        TextureId mask = kNone;                  // GLOBAL.TXD "radialblurmask"
    } blur;
    // post1 (docs/native-renderer.md §25). CB3World::Render's order: the bloom (after the post-fog effects, before the sun
    // corona), then the sun corona, then one zoom blur (directional or radial), then the 2D stage.
    // Quality: PC (default) runs the zoom blurs at the output size, takes the bloom's bright part from every output pixel
    // and upsamples it smoothly (B-spline); game runs them at the GS's sizes (half / quarter of a 448-row frame, as wide
    // as the output's aspect) with its 2 x 2 bilinear taps. The effect (constants, pass order, the bloom's spread in
    // screen terms) is the same in both.
    bool post_game = false;
    // CB3DirectionalBlur::Render 0x426C10: nothing when amount <= 0 (the caller applies Render's threshold 1/255).
    struct DirectionalBlur {
        float centre[2] = {0.5f, 0.5f};          // fractions of the view, y down (often far outside it)
        float zoom[2] = {1, 1};                  // BlurOut's zoom (BlurIn uses its inverse), squared after each pass
        float amount = 0;                        // CopyToScreen's lerp towards the blurred picture
    } dblur;
    // CB3Bloom::Render 0x2659C0: the bright part of the frame, blurred at a quarter of its size, kept from render to render
    // (the picture P lives in the device, per target size) and added to the frame.
    struct Bloom {
        bool on = false;
        bool soft = false;                       // bloom2: SOFT level: P x 0.6 added as a screen blend (1 - (1 - frame)(1 - P)),
                                                 // so the highlights keep their detail; false: the game's own sum
        float c = 0;                             // threshold colour (frame units)
        float k1 = 0, k2 = 0, k3 = 0;            // FirstDownsample's factors / 128 (b3asset::bloom_gains)
        float intensity = 0;                     // CopyToScreen: P x it is added
        float keep = 0;                          // Blend: P x keep per render (int(118 x feedback) / 128)
        int mode = 0;                            // 0 accumulate, 1 reset (P = Q), 2 freeze (P kept)
        float renders = 1;                       // game renders since the last drawn frame (fractional in PC quality)
        bool restart = false;                    // P starts from black (a jump in the replay, a new segment)
    } bloom;
    // photo2: photo mode's depth of field (src/b3replay/photomode.h; shaders/dof.frag). After the zoom blur, before the 2D
    // stage: a depth pre-pass of the frame's Z-writing draws (the scene's multisampled depth cannot be sampled), then a
    // bokeh-style gather blur at half size, composited where the frame is out of focus. Nothing of it runs while `on` is
    // false or `radius` is 0 (the frame is drawn as before).
    struct Dof {
        bool on = false;
        float radius = 0;                        // the largest blur circle's radius, a fraction of the output height
        float focus = 0;                         // the focus distance (m, along the view axis); <= 0: autofocus
        float focus_scale = 1;                   // autofocus: the depth at `point` x this
        float point[2] = {0.5f, 0.5f};           // autofocus: where (fractions of the view, y down; the median of 5 pixels)
    } dof;
    // photoblur (1.3.0): photo mode's motion blur (src/b3replay/photomode.h PhotoMotion; shaders/motion.frag). At the start
    // of the 2D stage's phase, after the night grade and the headlight pools, before the bloom, the zoom blur, the depth of
    // field and the 2D: from the depth pre-pass (the one the depth of field draws), each pixel's world position is moved
    // over the shutter time and reprojected; the picture is gathered along that streak. A pixel inside a car's box moves
    // with that car (`box`, nearest first; the subject first). The camera moves over the shutter too: at -T/2 and +T/2 it
    // is offset by -`cam` / +`cam` (world) and turned by `rot_m` / `rot_p` (row-major 3 x 3 about `eye`, applied to the
    // world point: what the turned camera sees there). Since the frame is frozen, each window frame adds 8 taps to an
    // accumulation (Device: restarted when the camera or this changes) up to `frames`; an offscreen draw (a screenshot,
    // a shot) takes all of them at once. Off (`on` false): nothing of it runs and the frame is as before.
    // weather (§38): rain drops on the lens (shaders/drops.frag), over the 3D picture before the 2D stage; drawn only in
    // the rain, which always has the grade's split (Night::on): the drops read its frame copy and grade it themselves.
    // A drop: centre (uv), radius (uv of the height), alpha. count 0: none.
    // weather (§38, rain.h Rain): the falling rain's inputs, for a renderer that draws the streaks itself (the Remix
    // backend's b3_rain effect: the same drops from the same seeds); the SDL renderer draws Rain's quads and ignores
    // this. on: the rain was built this frame. sheltered: bit i set = drop i is under a roof (32 a word)
    struct RainFx {
        bool on = false;
        float t = 0;                              // s, fmod 3600, as Rain::build
        float eye[3] = {0, 0, 0}, at[3] = {0, 0, 1};   // the camera the rain was built for
        float rel[3] = {0, 0, 0};                 // the drops' velocity relative to the camera (m/s)
        float level = 0;                          // the streaks' colour (GS bytes) at full fade
        int count = 0;
        float half = 0, height = 0, fall = 0, exposure = 0, min_len = 0, max_len = 0, width = 0;
        std::vector<std::uint32_t> sheltered;
    } rain;
    struct Drops {
        static constexpr int kMax = 24;
        int count = 0;
        float aspect = 1.0f;
        float drop[kMax][4] = {};
    } drops;
    struct Motion {
        static constexpr int kBoxes = 8;
        bool on = false;
        float eye[3] = {0, 0, 0};
        float cam[3] = {0, 0, 0};                // the camera's offset at +T/2 (world, m; -cam at -T/2)
        float rot_m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, rot_p[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        float max_streak = 0.12f;                // the half streak's longest, a fraction of the output height
        int frames = 16;                         // accumulated window frames (8 taps each)
        int boxes = 0;
        struct Box {
            float to_local[3][4] = {};           // world -> the car's box space: local[k] = dot(row k xyz, P) + row k w
            float lo[3] = {}, hi[3] = {};        // the box in that space
            float move[3] = {};                  // the car's offset at +T/2 (world, m)
        } box[kBoxes];
    } motion;
    // Night mode (TIME OF DAY: Night, remaster-features §17; off by default, then nothing of it runs and the frame is
    // unchanged). At the start of the post-fog stage, after the post-fog geometry (crash-mode objects) and the post-fog
    // effects that blend over the frame (smoke, dust), the frame so far is copied (resolved) and graded by
    // shaders/night.frag: where something was drawn (depth nearer than the far plane) desaturated to `sat`, multiplied by
    // `world` and bent by the curve pow(c / pivot, gamma) x pivot; then the headlight pools (DrawItem::night_light); then
    // where the sky shows (depth at the far plane) the night sky: a gradient from `horizon` to `zenith`, the original sky
    // x `sky` (clouds, the backdrop's silhouettes), the clouds lit by the moon (`cloud`), `stars`, the moon's disc and
    // halo; then the additive post-fog effects (coronas: the car and traffic lights, sparks, fire, the flash), which so
    // stay bright and feed the bloom. Cars: the SH light x car[0], the env map x car[1], a moon key light car[2] x
    // moon_light x N.L (FrameParams::to_sun is the moon's direction at night). Track: `facing` (> 0, with the surface
    // relief on) brightens the faces turned to the moon and darkens the others.
    struct Night {
        bool on = false;
        float world[3] = {1, 1, 1};
        float sat = 1, gamma = 1, pivot = 0.5f;
        float sky[3] = {1, 1, 1};
        float zenith[3] = {0, 0, 0}, horizon[3] = {0, 0, 0};
        float cloud = 0, stars = 0;
        // nightdist (§35.11): the night sky near the horizon: x the elevation (sin) by which the moonlit clouds and the
        // original sky's share are full (from none and low_sky[1] at the horizon); 0: as before (both full everywhere)
        float low_sky[2] = {0, 1};
        float moon_dir[3] = {0, 1, 0};           // towards the moon (normalised)
        float moon_colour[3] = {0, 0, 0};        // the disc, frame units (0: no moon)
        float moon_size = 0.03f;                 // the disc's angular radius (rad)
        float halo = 0;                          // the halo's strength
        float moon_light[3] = {0, 0, 0};         // the moonlight's colour (frame units; 0: none)
        float car[3] = {1, 1, 0};                // cars: SH scale, env scale, moon key gain
        float facing = 0;                        // track: moonlit faces (with the relief)
        // track (nightfix): the baked daylight's contrast flattened at night, 0..1 (0: as baked). The vertex light's
        // luminance l becomes 0.5 x (l / 0.5)^(1 - flat), hue kept: the sun's stripes through a lattice roof and the hard
        // shadows of decks and pillars (the day's sun, baked) no longer read as bright and black patches in the dark
        float flat = 0;
        // nightlights (§17.2): the headlights as projected spot lights. `spot` true: a full-screen light pass after the
        // world's grade (shaders/beam.frag) over a single-sample depth pre-pass (the DOF's), lighting what the lamps
        // point at (road, walls, cars, props) by bringing the pre-grade colour back (tinted `lamp`) with the alpha
        // 1 - prod(1 - a_i); false: the ground quads (DrawItem::night_light, light.frag) with the same blend. A lamp:
        // `pos` (its world position), `dir` (the beam's axis, normalised), `gain` (0..1: the traffic fade).
        struct Lamp { float pos[3] = {0, 0, 0}, dir[3] = {0, 0, 1}, gain = 0, right[3] = {1, 0, 0}; };   // (headbeam: right, the car's)
        // headbeam (HEADLIGHT BEAMS, remaster-features §53): 0 Classic (the round cone above), 1 Shaped: a low beam's
        // pattern in each lamp's frame (dir the car's level axis, right its side): a soft horizontal cut-off, a hotspot
        // just below it and a wide spread (beam_shape: hotspot v, cut-off v and softness, hotspot sigma h / v, spread sigma
        // h / v (degrees), hotspot / spread gain, falloff d0, fade start / end (m), the stray share above the cut-off)
        int beam_style = 0;
        // lamphaze (LAMP HAZE, remaster-features §54): the light the air scatters round the street lamps (shaders/haze.frag):
        // per pixel, for each of the first `haze_lamps` street lamps (street[]), the single scattering along the view ray to
        // the surface the depth holds, in closed form, weighted by the lamp's downward cone and a forward-scatter phase, x
        // `haze_density` (the rain's ~1, the dry night's ~0.2; less inside a tunnel) x `haze_gain`, softly held at
        // `haze_cap` per pixel; at `haze_div` of the frame's size (2: half, 4: a quarter). 0 lamps or density: none
        int haze_lamps = 0;
        int haze_div = 2;
        float haze_density = 0, haze_gain = 1.5f, haze_cap = 0.3f;
        float beam_shape[13] = {};
        static constexpr int kMaxLamps = 8;
        bool spot = false;
        int lamps = 0;
        Lamp lamp[kMaxLamps];
        float lamp_colour[3] = {1, 0.94f, 0.82f};   // the beam's tint over the pre-grade colour
        float spot_shape[4] = {0.978f, 0.883f, 16.0f, 2.2f};   // the spill: cos of its inner / outer half angle, falloff distance d0 (m), gain
        float spot_core[3] = {0.9986f, 0.9877f, 5.0f};        // the hot core: cos of its inner / outer half angle, its gain
        float spot_range[2] = {45.0f, 75.0f};    // the beam fades out between these distances (m)
        // Tunnels (§17.2): `enclosed` 0 (open) .. 1 (inside a tunnel; the view's car's sky_open, smoothed): the grade
        // keeps 1 - tunnel[0] x enclosed of its strength within tunnel[1] m, back to full at tunnel[2] m (per pixel with
        // the spot pass's depth; else over the whole world, without the distance)
        float enclosed = 0;
        float tunnel[3] = {0.8f, 60.0f, 140.0f};
        // the fixtures (DrawItem::night_emissive): the glow's gain over the pre-grade colour, the ramp on the texel's brightest channel
        float fixture[3] = {1.0f, 0.6f, 0.8f};
        // weather (§38): false for the rain's day grade (the same pass, day values): none of the night's own lights (the
        // fixtures' glow); TUNNEL LIGHTS' day glow (day_glow) draws after the grade instead
        bool lit = true;
        // the front-lit billboards (night_emissive 3, nightfix): rgb the floodlights' tint x gain over the pre-grade
        // colour, w the share of the board they light (the rest keeps the grade)
        float board[4] = {1.0f, 0.9f, 0.76f, 0.0f};   // (round 3: 0.9 -> 0.2; round 3d: 0, the floodlights alone light it)
        // Street lights (§17.2): the route's lamps found at load (View::night_street_load, a per-region texture list), the
        // nearest in view each frame; in the spot pass a pool of light under each (a downward cone, faded out by
        // street_range), the pre-grade colour brought back tinted `colour` (sodium orange or warm white by region)
        // gain 0..1 (the fade at the cap), scale: the pool's d0 and fade distances x this (the lamp's height, nightfix)
        // (nightlights2: the lights file's lamps may turn their pool: dir its axis, cone the cos of its inner / outer
        // angle from it; cone[1] 0: street_shape's, straight down)
        // (nightlights3: a lamp with a lens -- a rectangular head -- lights from the lens' point nearest each pixel: lens_u /
        // lens_v its half extents as vectors; 0: a point, as before)
        struct Street { float pos[3] = {0, 0, 0}, colour[3] = {1, 1, 1}, gain = 1, scale = 1, dir[3] = {0, -1, 0}, cone[2] = {0, 0},
                        lens_u[3] = {0, 0, 0}, lens_v[3] = {0, 0, 0};
                        std::uint8_t square = 0; };   // (nightwin2: the pool a square in the lens' shape, widening with the drop)
        static constexpr int kMaxStreet = 32;
        int streets = 0;
        Street street[kMaxStreet];
        float street_shape[4] = {0.707f, 0.309f, 7.0f, 2.2f};   // cos of the pool's inner / outer angle from straight down, d0 (m), gain
        float street_range[2] = {14.0f, 24.0f};                // the pool fades out between these distances from the lamp (m)
        // Billboard floodlights (nightfix): fixtures 1 m in front of a front-lit board's bottom edge, aimed up at it; in the
        // spot pass a cone along `axis` (cos inner / outer in board_shape), the falloff 1 / (1 + (d / (0.6 size))^2)
        // faded out by 1.5 size (size: the board's height), the pre-grade colour brought back tinted `board_light`
        // (nightlights2: cone the cos of its inner / outer half angle, cone[1] 0: board_shape's; colour its tint over the
        // pre-grade colour, colour[0] < 0: the warm default)
        struct Board { float pos[3] = {0, 0, 0}, axis[3] = {0, 1, 0}, size = 4, gain = 1, cone[2] = {0, 0}, colour[3] = {-1, -1, -1}; };
        static constexpr int kMaxBoard = 16;
        int boards = 0;
        Board board_lamp[kMaxBoard];
        // (owner, round 3d: a narrow fan from each fixture, 7 / 17 degrees, gain 7: bright fans up the board, dim corners and gaps)
        float board_shape[3] = {0.9925f, 0.956f, 7.0f};        // cos of the cone's inner / outer half angle, gain (tint: warm white)
        // Long lights (nightlights2, the lights file's strips and rects): a rect around c with half-extent vectors u / v (a
        // strip: v 0), lighting the side `face` turns to within `range` m; in the spot pass from its point nearest each
        // pixel (the representative point), the pools' falloff and gain (street_shape) over 0.3 x range, faded out from
        // 0.6 x range. Each takes two of the street lights' slots (View: the cap counts it twice)
        struct Area { float c[3] = {0, 0, 0}, u[3] = {0, 0, 0}, v[3] = {0, 0, 0}, face[3] = {0, -1, 0}, colour[3] = {1, 1, 1}, gain = 1, range = 6; };
        static constexpr int kMaxArea = 16;   // (nightlights3: 8 -> 16, in the beam pass' second uniform block)
        // nightlights5: the far tier -- lamps past the pools' reach (their fade-in where the pools fade out, `far_from`
        // m from the eye on), lit as the pools are (no lens, straight down) on pixels beyond far_from only
        // nightdist (§35.11): every such lamp in view out to the far tier's reach (up to kMaxFarStreet, nearest first),
        // drawn in screen-space batches of the shader's 32 slots (src/b3gfx/far_bins.h), each scissored to its lamps' pools
        struct FarStreet { float pos[3] = {0, 0, 0}, colour[3] = {1, 1, 1}, gain = 0, scale = 1; };
        static constexpr int kMaxFarStreet = 384;
        int far_streets = 0;
        float far_from = 1e9f;
        float far_reach = 24.0f;   // the pools' fade end (m from the lamp, x its scale): street_range[1] (the batches' boxes)
        // the cost bound: the nearest far lamps whose batches shade at most this many screens of pixels (far_bins.h
        // budget_prefix), the rest faded out by distance
        float far_budget = 2.0f;
        FarStreet far_street[kMaxFarStreet];
        // nightlights4: the windows set by hand (the lights files' cells lines): a hash table of the windows' keys and
        // their states, RGBA8 textures `win_width` wide (b3night::window_key; emissive.frag), win_slots its size (0: none)
        TextureId win_keys = kNone, win_vals = kNone;
        int win_slots = 0, win_width = 256;
        // WINDOW LIGHT COLOUR (windowtint): the lit windows' colour over the files' tints -- -1 as set (each draw's own,
        // DrawItem::night_tint), 0 mixed (each window one of the three, as the files' "mixed"), 1 warm, 2 neutral, 3 cool
        int win_tint = -1;
        TextureId win_rects = kNone;   // nightlights6: the window rectangles (b3night::WindowTable::rects), win_rect_width texels a row
        int win_rect_width = 128;
        int areas = 0;
        Area area[kMaxArea];
        // Hook for SUN SHADOWS (brief B): at night the shadow's receiver term belongs in the spot pass (it has the
        // position): graded x shadow, scaled by (1 - a), so a beam fills the moon's shadow. Not implemented here.
        // LAMP SHADOWS (nightshadow, remaster-features §51; off by default): a few of the street lamps above (`street`)
        // cast the cars' shadows (and with `props` the roadside props') into their pools. Before the scene pass each
        // tile of one R32F atlas (`side` texels square, `cols` per row) takes the casters within `radius` m of the lamp
        // through `view_proj` (a downward perspective from the lamp, depth 0 at `range[0]`, 1 at `range[1]` m), as the
        // sun shadow's caster pass draws them (light depth + 2 x the gate); in the spot pass (shaders/beam.frag) that
        // lamp's pool on ground faces is x (1 - strength x the shadow x fade). tiles 0: none (nothing of it runs)
        struct LampShadow {
            int street = -1;                     // the lamp: an index into street[]
            float view_proj[16] = {};            // world -> the tile's clip space (column-major)
            float range[2] = {0.3f, 40.0f};      // the projection's near / far (m)
            float pos[3] = {0, 0, 0};            // the lamp (the casters' test)
            float radius = 0;                    // the casters within this many metres of the lamp, across the ground
            float fade = 1;                      // 0..1: a lamp entering or leaving the set fades its shadow
        };
        static constexpr int kMaxLampShadow = 6;
        int lamp_shadows = 0;
        LampShadow lamp_shadow[kMaxLampShadow];
        int lamp_shadow_side = 512;              // texels per tile
        int lamp_shadow_kernel = 1;              // 1: 3 x 3, 2: 5 x 5
        float lamp_shadow_strength = 0.85f;      // the pool's share a full shadow takes away
        bool lamp_shadow_props = false;          // the props and instances cast too (PROP SHADOWS' marks)
    } night;
    // The scene's key light, for passes that cast shadows or light from one direction (a car shadow map): `dir` towards
    // the light (normalised): the ENVIRO sun by day, the moon at night (Night::moon_dir); `colour` its colour in frame
    // units (0: none, e.g. night with the moon off). Filled for every race frame (View::post_frame); nothing reads it yet.
    struct KeyLight {
        float dir[3] = {0, 1, 0};
        float colour[3] = {0, 0, 0};
        bool night = false;
    } key_light;
    // SUN SHADOWS (a remaster feature, off by default; docs/remaster-features.md §19): the cars' shadows from the key light
    // on the road. Before the scene pass the frame's car draws (DrawItem kCar: racers, traffic, wrecks; not a screen-door
    // ghost) are drawn depth-only through `view_proj` into one map of `size` texels (shaders/shadow.frag), each with its
    // gate (CarParams::sky_open: nothing from a car in a tunnel or under a bridge, fading at the mouths); the opaque and
    // blended track draws then take it (mesh.frag's SUN_SHADOW variant, shaders/sun_shadow.glsl): the faces turned up,
    // multiplied by 1 - strength x shadow. Nothing of it runs while `on` is false (no target, no pipeline variant).
    struct SunShadow {
        bool on = false;
        float view_proj[16] = {};    // world -> the map's clip space: orthographic along the light, x, y -1..1 across the
                                     // box, z 0..1 from the light's side (column-major)
        float depth = 80;            // m: the box's depth along the light (its z 0..1)
        float rise = 1;              // the light's sine of elevation (a distance along the light x rise = the height it drops)
        float strength = 0;          // the darkening at full shadow, of the open road (never below the baked shadows)
        float lit = 0.75f;           // the route's open-road vertex light (luminance of the prelit colour, GS units / 128):
                                     // a receiver darker than this is in a baked shadow and darkens only down to it
        int size = 2048;             // the map's side (texels)
        int filter = 0;              // 0: a 3 x 3 kernel, 1: 5 x 5 (softer, ULTRA)
        bool props = false;          // propshadow1 (PROP SHADOWS): the track draws marked DrawItem::sun_caster cast too
                                     // (mesh.vert + shaders/shadow_mesh.frag, cut by their texture's alpha), gate 255
    } sun_shadow;
    // surface (remaster prototype, docs/remaster-features.md §18; off by default, presentation only): on the opaque track
    // draws (kTrack types 0/1/4-7, not the sky, lines, blended or 2D draws, not the car env map), a normal per pixel from
    // the colour texture's luminance lit by the sun as a factor around 1 (`relief`, the bump height; 0: off) and a
    // sheen from texel heuristics added to the frame alpha that the full-screen specular reads (`sheen`; 0: off).
    // Contact shading: `ao` (> 0: a screen-space ambient occlusion of this strength over the opaque scene, from a depth
    // pre-pass, before the full-screen specular). With every field 0 nothing of it runs and the frame is unchanged.
    struct Surface {
        float relief = 0;                        // bump height per luminance step (texel units); ~3 subtle, 6 strong
        float sheen = 0;                         // the sheen lobe's strength in frame alpha
        float fade = 60;                         // m: relief and sheen fade out from 0.4 x fade to fade
        float sky = 0.35f;                       // the share of light from straight above (faces turned from the sun)
        float grazing = 2.0f;                    // the sheen's Fresnel-like boost at grazing angles
        float ao = 0;                            // ambient occlusion strength (0: off; 1: full)
        float ao_radius = 1.2f;                  // m, the occlusion's reach in the world
        // weather (§38): a wet road, 0..1 (0: dry): the upward, grey ground of the opaque track darker and mirroring the
        // sky into the frame alpha (Fresnel), which the full-screen specular turns into FrameParams::specular's colour
        float wet = 0;
        bool debug = false;                      // false colour: the relief factor (red), the sheen (blue), the AO alone
    } surface;
    // ROAD REFLECTIONS (roadrefl; off by default, presentation only): the road mirrors the scene. A redraw of the opaque
    // ground draws (DrawItem::ground) marks the visible road pixels with their reflectivity (a Fresnel term x a material
    // guess from the texel: grey, upward ground; the rain's wetness and puddles), a screen-space ray march over the
    // frame's depth finds what each reflects in the finished 3D picture (after the night's grade and lights, before the
    // bloom), a blur stretches it along the screen's vertical (the long streaks of lights on a wet street) and it is
    // added over the road. With level 0 nothing of it runs and the frame is unchanged.
    struct RoadRefl {
        int level = 0;                           // 0 off, 1 Low (quarter-size trace, fewer steps), 2 High (half size)
        float dry = 1.0f;                        // the dry road's reflectivity (x Fresnel)
        float dry_max = 0.12f;                   // and its cap (a rough road's sheen at grazing angles is never a mirror)
        float wet = 1.0f;                        // the wet road's (x Fresnel; Surface::wet says how wet)
        float time = 0;                          // s: the rain's ripples
        float boost_day = 1.0f, boost_night = 6.0f;   // the reflected light's bright part x (1 + this): lamps, lit signs
        int debug = 0;                           // 1 false colour: the mask (red), the hits (green); 2 the reflection alone
    } road_refl;
};

// SUN SHADOWS: a caster's gate from its sky share (CarParams::sky_open): nothing below 0.18 (a tunnel reads ~0.2), all from
// 0.32 (a street between tall buildings reads ~0.3, the open road 1), smooth between (the tunnel mouths). Shared by the
// caster pass (b3gfx) and the blob fade (b3replay's View), which must agree.
inline float sun_shadow_gate(float sky_open) {
    float s = (sky_open - 0.18f) / 0.14f;
    s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
    return s * s * (3.0f - 2.0f * s);
}

// reflect-tunnel: the car environment map's track part (docs/car-shading.md §9). The game draws the sky, the sun and the
// streamed track's LOD blocks into its env-map cameras around the followed car every frame (CB3World::Render ->
// RenderSkyToEnvironmentMap / RenderSunToEnvironmentMap / RenderBeforeVehicles 0x21C780 cameras 1..3, near 0.01, far 100
// [C/L]); Device::render_env draws `items` into the six faces of a cube around `centre` (an atlas of 3 x 2 faces, face f
// at column f % 3, row f / 3; forward +X, -X, +Y, -Y, +Z, -Z, see env_face) with alpha 1 where the track covers the
// face, 0 where the sky shows (car.frag puts the sky behind it). Frame units, no fog, no specular (RenderMesh's 1).
struct EnvPass {
    float centre[3] = {0, 0, 0};
    float znear = 0.01f, zfar = 100.0f;
    int face = 128;                              // face size in pixels; each face is rendered 1 texel wider on every side
    FrameParams fp;                              // eye / light / sun inputs of the track model (view_proj set per face)
    std::vector<DrawItem> items;                 // kTrack draws
    std::vector<std::uint8_t> faces;             // per item: bit f = drawn into face f (empty: every face)
    // reflect2 G: at night the fixtures (DrawItem::night_emissive) glow in the map: drawn once more per face through the
    // emissive pipeline with a constant warm source x `night_glow` (0: off; the map is not graded, the car pixel is, and
    // its night env scale dims it: the gain makes up for both), ramp / board as FrameParams::Night's fixture / board
    float night_glow = 0;
    float glow_colour[3] = {1.0f, 0.92f, 0.78f};
    float glow_ramp[2] = {0.6f, 0.8f};
    float glow_board[4] = {1.0f, 0.9f, 0.76f, 0.9f};
};
// The cube faces' bases (shared with car.frag's env_world): forward, right, up, world axes.
void env_face(int f, float fwd[3], float right[3], float up[3]);

class Device {
    std::map<int, std::vector<std::uint8_t>> sync_pictures_;   // paint3 (picture_begin's fallback)
    int sync_picture_id_ = 0;

public:
    // `window` = nullptr creates a device without a swapchain (offscreen rendering only).
    static std::unique_ptr<Device> create(SDL_Window* window, const Options& opt, std::string* err);
    virtual ~Device() = default;

    virtual const char* driver_name() const = 0;
    // The SDL_GPUDevice behind it (bug reports: include/b3report/sysinfo.h gpu_description); nullptr: none
    virtual void* sdl_gpu_device() const { return nullptr; }
    virtual int msaa() const = 0;
    virtual const char* present_mode_name() const = 0;
    // nextstart: VSYNC while running (the window's swapchain present mode again, SDL_SetGPUSwapchainParameters, as at
    // the start); false where there is no window or the mode was refused (the present mode stays)
    virtual bool set_present(PresentMode) { return false; }
    // lat1: frames the GPU may have queued for the window (SDL_SetGPUAllowedFramesInFlight; 0 = no window)
    virtual int frames_in_flight() const = 0;
    // lat1: blocks until the next window frame can be acquired without waiting (SDL_WaitForGPUSwapchain), so that a frame
    // built right after it is not held behind the GPU's queue. No-op without a window.
    virtual void wait_swapchain() = 0;

    virtual BufferId create_vertex_buffer(const Vertex* v, std::size_t count) = 0;
    virtual BufferId create_index_buffer(const std::uint32_t* idx, std::size_t count) = 0;
    // Stored levels are uploaded as given; a single level gets a generated chain. BC levels (TextureLevel::bc, all the
    // same format) are always uploaded as given: the caller brings the chain (no GPU generation for compressed formats).
    virtual TextureId create_texture(const std::vector<TextureLevel>& levels) = 0;
    // hdgpu: BC1, BC2 and BC3 can be sampled (SDL_GPUTextureSupportsFormat); else create_texture refuses BC levels
    virtual bool supports_bc() const { return false; }
    virtual bool traces_reflections() const { return false; }   // a floor mirrors by itself: no second car upside down under the garage's
    // texpack (HD TEXTURE MEMORY's Auto): the graphics device's own memory in MB (0: not known) and its kind as Vulkan
    // reports it (1 integrated: shares the system's memory, 2 discrete, 3 virtual, 4 CPU; 0: not known)
    virtual double device_local_mb() const { return 0; }
    virtual int gpu_kind() const { return 0; }
    // A dynamic texture (one level, no mips; menu1's movie pictures): `id` == kNone or another size creates one in a new
    // or the same slot, else the pixels are replaced in place. What the next drawn frame samples.
    virtual void update_texture(TextureId& id, int w, int h, const std::uint8_t* rgba) = 0;
    // Releases every buffer and texture created so far (ids restart from 0).
    virtual void clear_resources() = 0;
    // Counts the clear_resources calls: a panel that keeps buffer / texture ids between frames compares it with the value it
    // made them under and makes them again when it changed (after a clear, ids restart from 0 and name the game's own).
    virtual unsigned resource_epoch() const { return 0; }
    // Dynamic buffers (per-frame effect geometry): `id` == kNone creates one, else its contents are replaced in place
    // (grown when needed; the id stays). The new contents are what the next drawn frame uses.
    virtual void update_vertex_buffer(BufferId& id, const Vertex* v, std::size_t count) = 0;
    virtual void update_index_buffer(BufferId& id, const std::uint32_t* idx, std::size_t count) = 0;

    // Window frame: acquires the swapchain image (false = nothing to draw, e.g. minimized), draws opaque and
    // alpha-test items in order, then blended items in order, resolves and presents.
    virtual bool draw_frame(const FrameParams& fp, const std::vector<DrawItem>& items, int* w = nullptr, int* h = nullptr) = 0;

    // Offscreen frame of w x h, read back as RGBA8 rows (top row first).
    virtual bool draw_offscreen(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items,
                                std::vector<std::uint8_t>& rgba) = 0;
    // paint3: a small picture drawn and read back as draw_offscreen does, in render targets of its own (the car pages'
    // thumbnails: the window's and the shots' targets, and the pictures their post passes keep, are not touched)
    virtual bool draw_picture(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items, std::vector<std::uint8_t>& rgba) {
        return draw_offscreen(w, h, fp, items, rgba);
    }
    // paint3: draw_picture without waiting: picture_begin submits the drawing and its read-back (0: failed), picture_take
    // gives the picture once the GPU has done it (1: `rgba` filled; 0: not yet, `wait` false; -1: failed or unknown).
    // (Here: drawn at once by draw_picture.) Every begun picture is to be taken (or the device cleared).
    virtual int picture_begin(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items) {
        std::vector<std::uint8_t> px;
        if (!draw_picture(w, h, fp, items, px)) return 0;
        sync_pictures_[++sync_picture_id_] = std::move(px);
        return sync_picture_id_;
    }
    virtual int picture_take(int id, std::vector<std::uint8_t>& rgba, bool wait) {
        (void)wait;
        const auto it = sync_pictures_.find(id);
        if (it == sync_pictures_.end()) return -1;
        rgba = std::move(it->second);
        sync_pictures_.erase(it);
        return 1;
    }
    // paint3: a begun picture given up without waiting for it (a lost device: its fence never passes)
    virtual void picture_drop(int id) { sync_pictures_.erase(id); }
    // the picture's pixels in place, without a copy: 1 = `rgba` is set and stays valid (also for another thread) until
    // picture_drop(id); 0 = not drawn yet; -1 = none
    virtual int picture_map(int id, const std::uint8_t*& rgba) {
        const auto it = sync_pictures_.find(id);
        if (it == sync_pictures_.end() || it->second.empty()) return -1;
        rgba = it->second.data();
        return 1;
    }
    // paint3: a buffer's / texture's GPU memory given back (freed once the GPU is done with it); the id is not to be drawn
    // again. A texture's HD original (create_texture_hd) goes with it. (Here: kept.)
    virtual void release_buffer(BufferId) {}
    virtual void release_texture(TextureId) {}

    // gsoff1 (docs/native-renderer.md §29): one frame of several views (the 2-player split screen). Each view is drawn as a
    // frame of its own (3D, effects, its post passes and their kept pictures; DrawItem::overlay items are left out) at
    // the size of its `rect` (x0, y0, x1, y1 as fractions of the output, top left origin), placed there, then `overlay`
    // (the 2D stage, over the whole output, scissors as fractions of it) and the present pass with `overlay_fp`'s
    // present_scale. One-view frames keep draw_frame / draw_offscreen.
    struct ViewPass { FrameParams fp; std::vector<DrawItem> items; float rect[4] = {0, 0, 1, 1}; };
    virtual bool draw_views(const std::vector<ViewPass>& views, const FrameParams& overlay_fp, const std::vector<DrawItem>& overlay,
                            int* w = nullptr, int* h = nullptr) = 0;
    virtual bool draw_views_offscreen(int w, int h, const std::vector<ViewPass>& views, const FrameParams& overlay_fp,
                                      const std::vector<DrawItem>& overlay, std::vector<std::uint8_t>& rgba) = 0;

    // A one-off picture of the window's frame (F12): between screenshot_begin and screenshot_end the offscreen draws start
    // their kept pictures (the bloom's P) from the window's, not from whatever an earlier offscreen draw left (a fresh one
    // when the window has none); screenshot_end releases the offscreen targets (a second set at the window's size).
    // Offscreen rendering without them (the --offscreen-live run, the golden) is unchanged.
    virtual void screenshot_begin() {}
    virtual void screenshot_end() {}

    // perf1 (docs/native-renderer.md §33): profiling. An offscreen frame drawn and waited for (fence) without the read-back,
    // so its time is the GPU's (plus the submit), and the device's counters since the last call (then reset).
    virtual bool draw_offscreen_wait(int w, int h, const FrameParams& fp, const std::vector<DrawItem>& items) {
        std::vector<std::uint8_t> scratch;
        return draw_offscreen(w, h, fp, items, scratch);
    }
    struct Stats {
        std::uint32_t draws = 0;          // indexed draws (scene, cars, 2D)
        std::uint32_t uploads = 0;        // buffer / texture uploads (create_* and update_*), each its own command buffer
        std::uint64_t upload_bytes = 0;
        std::uint32_t buffer_grows = 0;   // dynamic buffers re-created larger
    };
    virtual Stats take_stats() { return {}; }
    // perf1: the present pass's ordered dither (Options::dither), changed at any time (the PC settings' DITHER row)
    // reflect-tunnel: draws `e` into env map `slot` (0 or 1: a split screen's two views) now, in a command buffer of its own
    // submitted before the frame that samples it; returns the value for CarParams::env_world (kNone: not drawn)
    virtual std::uint32_t render_env(int slot, const EnvPass& e) { (void)slot; (void)e; return kNone; }
    virtual void set_dither(float steps) { (void)steps; }
    // ps2out: Options::ps2_output, changed at any time (the PC settings' OUTPUT row)
    virtual void set_ps2_output(bool on) { (void)on; }
    // texlod: Options::ps2_texture_lod, changed at any time (the PC settings' DISTANT TEXTURES row)
    virtual void set_ps2_texture_lod(bool on) { (void)on; }
    // spheremap: Options::ps2_reflection_map, changed at any time (the PC settings' REFLECTION MAP row)
    virtual void set_ps2_reflection_map(bool on) { (void)on; }
    // effects2: Options::render_scale, changed at any time (the PC settings' RENDER SCALE row)
    virtual void set_render_scale(float scale) { (void)scale; }
    // 1.1 UPSCALING: RENDER SCALE's picture brought up to the window bilinear (false) or by the sharp upscale (true)
    virtual void set_sharp_upscale(bool on) { (void)on; }

    // perf4 (adaptive frames in flight, include/b3gfx/frames_auto.h): the window's frame queue changed at run time
    // (DeviceOptions::frames_soft: 1 / 2 held by the device, no flush; else SDL_SetGPUAllowedFramesInFlight: the GPU's queue
    // is flushed once). false: not changed (no window, or refused).
    virtual bool set_frames_in_flight(int n) { (void)n; return false; }
    // perf4: the time the window frames spent waiting for the GPU since the last call (wait_swapchain, the swapchain acquire and
    // the frame's submit), in ns. fifauto: the acquire's part alone is also kept (take_acquire_ns): there the wait is for a
    // free swapchain image / drawable, which the presentation side (the display, a compositor: macOS's CAMetalLayer
    // nextDrawable) holds -- not GPU work
    virtual std::uint64_t take_wait_ns() { return 0; }
    virtual std::uint64_t take_acquire_ns() { return 0; }
    // fifauto: GPU work timing for diagnostics (B3_GPU_TIME, B3_PERF_BISECT): every `every`-th window frame (0: off) waits for
    // its fence right after the submit; take_gpu_ms gives that frame's time from the submit's start to the fence (the GPU's work,
    // with nothing else in flight), -1 when none was measured since the last call
    virtual void set_gpu_timing(int every) { (void)every; }
    // fifauto (B3_PERF_BISECT): the MSAA bloom's lean form at run time (1 on, 0 off, -1: $B3_BLOOM_LEAN as at the start)
    virtual void set_bloom_lean(int on) { (void)on; }
    virtual double take_gpu_ms() { return -1.0; }
    // perf4 (pipeline warm-up): the 2D stage's pipeline keys made so far (DrawItem::overlay's GS ALPHA byte and flags), and
    // those made now (the keys a previous run saved: their pipelines are not created at the first draw that needs them)
    virtual std::vector<int> overlay_keys() const { return {}; }
    virtual void warm_overlay_keys(const std::vector<int>& keys) { (void)keys; }
    // nightdepth: the scene depth's two-target pipelines made now, if the device has the scene depth and they are not
    // made yet (View::load_prepared, a night race's load: inside the loading screen); a form that cannot be made turns it
    // off for the device (the pre-pass from then on, logged)
    virtual void prepare_scene_depth() {}
    // perf4 (route loads): while on, create_texture and create_*_buffer share one staging buffer and one command buffer
    // (submitted when it is full, at off, or before anything else reaches the GPU: the call order is kept). Off: each
    // its own, as before.
    virtual void upload_batch(bool on) { (void)on; }

    // 1.2 HD TEXTURES key (hdkey): an HD pack replacement's original decode, uploaded beside it. While HD is hidden
    // (set_hd_shown(false)) every draw that binds `hd` samples `original` instead: the key switches with no reload. The
    // pairs go with clear_resources; the shown / hidden state stays. `bytes`, `hd_bytes`: the two uploads (hd_originals).
    virtual void set_texture_original(TextureId hd, TextureId original, std::size_t bytes, std::size_t hd_bytes) {
        (void)hd; (void)original; (void)bytes; (void)hd_bytes;
    }
    virtual void set_hd_shown(bool on) { (void)on; }
    virtual bool hd_shown() const { return true; }
    // a backend with remade models, materials and lights of its own (Remix): the same key switches between them and the
    // originals. -1: it has none; else 1 = the new ones are shown from now on, 0 = the originals
    virtual int switch_look() { return -1; }
    struct HdOriginals { std::size_t textures = 0, bytes = 0, hd_bytes = 0; };   // the pairs resident now: originals, replacements
    virtual HdOriginals hd_originals() const { return {}; }
    // remix (docs/remix-backend.md): the game's name of a texture (a raster's name in its TXD), for backends that key or
    // label assets by it (the Remix backend's asset names); the SDL GPU device ignores it
    virtual void name_texture(TextureId id, const std::string& name) { (void)id; (void)name; }
    // create_texture(levels), and the original beside it when `original` has levels (an HD replacement's decode). A
    // replacement the device cannot take (a side past its limit, out of memory) gives the original alone: the game's
    // own picture, not the white of no texture.
    TextureId create_texture_hd(const std::vector<TextureLevel>& levels, const std::vector<TextureLevel>& original) {
        const TextureId id = create_texture(levels);
        if (id == kNone) return original.empty() ? kNone : create_texture(original);
        if (original.empty()) return id;
        const TextureId o = create_texture(original);
        if (o == kNone) return id;
        const auto size = [](const std::vector<TextureLevel>& ls) {
            std::size_t b = 0;
            for (const TextureLevel& l : ls) b += l.bc ? l.bytes : std::size_t(l.w) * std::size_t(l.h) * 4;
            return ls.size() == 1 && !ls[0].bc ? b + b / 3 : b;   // one level: the generated chain
        };
        set_texture_original(id, o, size(original), size(levels));
        return id;
    }
};

// Headless rendering (draw_offscreen only): initialises SDL's video subsystem and creates a device, trying in order
// (1) SDL's "offscreen" video driver without a window (Vulkan on Linux / WSL / Windows: that driver provides Vulkan
// surfaces), (2) the platform's own video driver without a window, (3) the platform driver with a hidden window
// (SDL_WINDOW_HIDDEN) claimed by the device. SDL 3.4.2's Metal backend is only selectable when the video driver
// implements Metal_CreateView (METAL_PrepareDriver), which the "offscreen" driver does not, hence "No supported
// SDL_GPU backend found!" on macOS before; Cocoa provides it, and METAL_CreateDevice itself needs no window [L, read
// from SDL's source; not run on a Mac here]. `hidden` receives the window of step 3 (destroy it after the device),
// `how` which step worked. On failure SDL is shut down again.
std::unique_ptr<Device> create_headless(const Options& opt, std::string* err, SDL_Window** hidden, const char** how = nullptr);

// For a panel that keeps buffer / texture ids between frames: changed(dev) is true once after every clear_resources (a track
// load), when its ids name released resources, or the game's own: it must make them again.
struct ResourceEpoch {
    unsigned seen = 0;
    bool changed(const Device& d) {
        const unsigned e = d.resource_epoch();
        if (e == seen) return false;
        seen = e;
        return true;
    }
};

// Column-major helpers for callers.
void mat4_identity(float m[16]);
void mat4_mul(const float a[16], const float b[16], float out[16]);  // out = a * b
// Right-handed view looking from `eye` along `fwd` with `up`; reverse-Z infinite perspective (depth 1 at znear).
void mat4_look(const float eye[3], const float fwd[3], const float up[3], float out[16]);
void mat4_perspective_reverse_z(float fovy_rad, float aspect, float znear, float out[16]);
// photo2: the general 4x4 inverse (false: singular)
bool mat4_invert(const float m[16], float out[16]);

}  // namespace b3gfx

#endif
