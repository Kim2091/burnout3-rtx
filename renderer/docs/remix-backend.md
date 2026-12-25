# The Remix backend (path tracing through RTX Remix)

A second `b3gfx::Device` (`src/b3gfx/b3gfx_remix.cpp`) that sends the window's 3D picture to an RTX Remix runtime
(Remix Plus) through the Remix API, which path traces it and presents it into the game's window. There is no D3D9
device of the game's: the backend loads the runtime's `d3d9.dll` with `remixapi_lib_loadRemixDllAndInitialize...`
and starts it on the window (`Startup` with the window's HWND, `Present` each frame), as a standalone API program does.
The SDL GPU renderer stays the default; nothing changes unless the Remix renderer is chosen.

Windows only (Remix runtimes are Windows DLLs; on Linux the Windows build runs under Proton).

## Using it

1. Build b3render.dll with the backend (`B3GFX_REMIX`): `tools/native/build_win_cross.py --remix ...` (see
   [Building on Linux for Windows](#building-on-linux-for-windows) below).
2. Copy the Remix runtime (Remix Plus 2.2.1 or later: `d3d9.dll` and the files beside it, `usd/`, `numos/`, ...) into
   the folder of `native_play.exe` and `b3render.dll`, with an `rtx.conf` (an example: `docs/remix-backend.rtx.conf`).
3. Copy `docs/colorgrade/Burnout3.conf` to `rtx-remix/colorgrade/` and `docs/weather/B3Rain.conf` and
   `docs/weather/B3Night.conf` to `rtx-remix/weather/` (the rain races' and the night races' sky) in that folder.
4. Start the game with `B3_RENDERER=remix`. Under Proton/Wine also set `WINEDLLOVERRIDES=d3d9=n,b`.

When the runtime does not load or start, the log says why and the SDL GPU renderer draws the window as before.

The `[b3remix]` lines in the log: the API version, the options in effect, the first camera and sun, each texture sent
(`texture 0x<key> <w>x<h> <raster name>`: the key a mod's material names), each material (`material 0x<key> <asset
name>`, the name ending in its kind: `#paint`, `#glass`, ...; a mod's `mat_<key>`), each mesh (`mesh 0x<key> <vertices>v
<triangles>t <raster name>`, with ` ccw` for the reversed winding of a single-sided draw and ` leaf` for foliage normals;
a mod's `mesh_<key>`), failures, and every 10 s a stats line (the instances sent, and what was not sent, by kind).

## How the game's draws become Remix content

| Game side (`include/b3gfx/b3gfx.h`) | Remix |
|---|---|
| `FrameParams::view_proj` (column-major, reverse-Z) | The camera: eye, axes, field of view and near plane recovered by unprojecting points of the near plane; sent as a right-handed view and a D3D-style projection (`far` = `FrameParams::line_far`). A jump of more than 8 m or 45 degrees in one frame is stated as a camera cut. |
| A draw range: vertex buffer, index buffer, first index, index count | One mesh, created at the range's first draw: the vertices the range uses, compacted. Its key (the mesh hash, what a mod's `mesh_<key>` names) is a hash of that content, so it is the same in every run and on every load of the route, and the separate `DrawItem::uv_scroll` never changes it. A single-sided draw (below) gets its own key: its triangles' winding is reversed for Remix. A mesh without normals (the track's type-0 materials: the game prelights them) gets smooth ones, the faces round each welded position summed by area; without them Remix shades every triangle flat and low terrain shows hard facets (`B3_REMIX_SMOOTH_NORMALS=0`: none). Foliage (an alpha-tested track texture mostly cut away and leaf coloured: the trees, bushes and grass clumps) gets each triangle's vertices to itself with the normal "up" laid into the card's plane, the same from both sides (`B3_REMIX_LEAF_NORMALS=0`: the mesh's own). Neither changes the mesh hash: it stays tied to the game's geometry (only the reversed winding does). |
| A texture (`create_texture`) | One Remix texture at its first draw (RGBA8 sRGB, the stored mip chain, or a box-filtered one when none is stored or the stored level 1 is not level 0 filtered down), keyed by a hash of its level 0 texels. A cut-out (binary alpha with at least 5 % cut away: tree cards, bushes, fences) gets a chain of its own instead: the alpha stays binary at level 0's coverage, the colour is the kept texels' mean, and it stops after 3 levels (`B3_REMIX_CUTOUT_LEVELS`; `B3_REMIX_CUTOUT_MIPS=0`: the plain chain). Remix samples coarse levels for cards seen edge-on even next to the camera, and a box-filtered chain's alpha, averaged towards one half, passes the test over whole cards: a tree near the camera showed as large flat, washed-out planes. The scene's raster name (`Device::name_texture`, given for the track's textures) is logged beside the key and is the material's asset name. |
| `DrawItem::texture`, and the material kinds | One material per texture and kind: opaque (roughness 0.7), foliage (an alpha-tested or cut-out track texture: matte, roughness 1), car paint (opaque car parts: metal flakes under a thick lacquer, see "Car paint"; without `MaterialInfoOpenPbrEXT` in the runtime base roughness 0.35, metallic 0 and a clear coat of weight 1 and roughness 0.04 through `MaterialInfoOpaqueClearCoatEXT`), rubber (the wheels: roughness 0.85), and glass (the car's glass entry, the windows, and blended car parts: translucent, thin-walled 5 mm, letting through `B3_REMIX_GLASS_TINT` of the light in the glass texture's hue, measured over the pane's thickness: a dark tinted pane that still reflects). The asset name carries the kind (`textures/<raster>#paint`). Instances carry their material (`InstanceInfoMaterialOverrideEXT`), so one mesh serves every texture drawn on it. |
| `DrawItem` | One per-frame instance: `model` as its transform, single-sided where the game culls (`DrawItem::cull`, as the SDL renderer draws them; two-sided, the terrain and the mountains' shells seen from behind near the road hang as dark sheets) and two-sided elsewhere (the GS has no culling: cars, placed objects), the GS's MODULATE (texture x vertex colour, the colour doubled from GS units and decoded to linear, as Remix multiplies it into the albedo after the texture's sRGB decode), the alpha test and blend through `InstanceInfoBlendEXT` (see "The blend states"). A placed object's colour and alpha (`DrawItem::instance`, which the VU1 program puts in place of the vertex colours) go in the texture factor, per instance. |
| A car part facing mostly down in its own space (over half its area with vertex normals below -0.5: the underbody, the chassis) | No clear coat, roughness 0.75, its texture darkened to `B3_REMIX_CHASSIS_ALBEDO` (0.15): with the paint's coat a car on its roof showed a chrome mirror, without the darkening a pale beige slab (the game lights cars from above only, so it reads near black). |
| `FrameParams::point_lights` (corona array 0: the cars' head, tail, brake and indicator lamps, the traffic signals) | One small sphere light each (radius 0.08 m), made each frame and dropped the next; its colour the slot's hue, its brightness the slot's level x `B3_REMIX_LIGHT_SCALE`. |
| `FrameParams::key_light.dir` (the ENVIRO sun by day, the moon at night) | `rtx.atmosphere.sunElevation` / `sunRotation` (Remix's physical sky, `rtx.skyMode = 1`), sent when they change. |
| `FrameParams::key_light.colour` (the ENVIRO sun colour by day) | `rtx.atmosphere.sunGroundColor`: the sun's colour at luminance 1 (the sunlight's colour on the ground), sent when it changes. |
| `FrameParams::specular` (ENVIRO's specular colour x its scale: the warm sheen the game lays over its frame) | The tone mapper's game grade (`rtx.tonemap.gameGrade = True`; Remix Plus `documentation/RemixGradeAPI.md`): `__grade.tint` = the colour at luminance 1 and an amount of its luminance x `B3_REMIX_TINT_STRENGTH` (at most 0.5), and `__grade.saturation` 1. Set through `SetGameValue` when they change. The base grade is the preset `docs/colorgrade/Burnout3.conf` (saturation 1.1), installed as `rtx-remix/colorgrade/Burnout3.conf` and picked by `rtx.tonemap.gradePreset = Burnout3`. No colour grading is done in code or by an effect. |
| A lamp: `DrawItem::day_glow` (the game's tunnel fittings and lamps, by name) or a texture in `B3_REMIX_LAMPS` (the road works' amber beacons: an opaque draw whose texture's alpha is the lens, 0 on the box) | Its material gets an emissive texture made from its own: the colour x the alpha glow mask where the texture carries one (the beacons always), else the colour where its brightest channel passes 0.55 to 0.8, at `B3_REMIX_GLOW`; the asset name ends in `#glow`. |
| A night race (`FrameParams::Night` on and lit: SELECT OPTIONS' TIME OF DAY Night; remaster-features §17) | **Not a game reference:** Burnout 3 has no night races. The port's night (remaster-features §17) is its own screen grade of the daylight frame (desaturated and multiplied by a blue), so "the game's night" in the notes below means that grade, not lighting the game authored; matching it is no goal. NUMOS's night: the game's key light at night is its moonlight from high up, which Remix took for the sun. Now the sun goes below the horizon opposite the game's moon (`Night::moon_dir`; at least 18 degrees down), the real moon is off and moon 0 stands where the game's is, full by its own phase (`moon0.phase` 0.5: a moon that follows the true sun, straight opposite, sits in the Earth's shadow, and NUMOS eclipses it), in a deep blue (`B3_REMIX_NIGHT_MOON_COLOUR` 0.8 0.85 2.6 at luminance 1 as `moon0.color`; the game's own moonlight hue x 2 kept green near 1 and the mint facades read cyan-grey), the tonemapper grade's tint in the hue of the game's night world multiplier (`Night::world`) at 0.15 (`B3_REMIX_NIGHT_TINT`: the game desaturates its world to 0.42 and multiplies it by a deep blue, which is what turns the mint-green facades blue; no moon hue did), and the night's gains (night gain 0: NUMOS's night gain also lifts the yellow-green airglow, `B3_REMIX_NIGHT_MOONLIGHT` 9, `_MOON_DISC` 1, stars 14 stops: the night gain also lifts the green airglow, so the moon and the stars are raised on their own; all back to 0, phase -1, white and the real moon by day). The exposure meter may rise to 16 stops at night (`rtx.autoExposure.halo.maxEv`; at its default 4 the night stayed ~3.6 stops too dark), with a night bias of -2 stops (`compensationNightStops`, full at EV 4, none from EV 12) in the shared rtx.conf, and the night race further down through the grade (`B3_REMIX_NIGHT_BRIGHTNESS` 0.2, about 2.3 stops). The street lamps the game lights this frame (`Night::street[]`, then the far tier `far_street[]`, at most `B3_REMIX_STREET_MAX` 160) become sphere lights of `B3_REMIX_STREET_RADIUS` (0.25 m) shaped into the game's cone (its axis, straight down by default; the pool's outer angle), at the lamp's colour x its gain x `B3_REMIX_STREET` (200), their bounce light x `B3_REMIX_NIGHT_STREET_BOUNCE` (0.15: at full bounce they turned the walls beside them brown), their haze glow x `B3_REMIX_STREET_FOG` (0.25); the cars' headlight beams (`Night::lamp[]`) shaped sphere lights along each beam (30 degrees) x `B3_REMIX_HEADBEAM` (200). Each street lamp's light sits `B3_REMIX_STREET_DROP` (0.35 m) along its pool's axis, below the lamp's head. At night the cars' corona lights get one fixed, small radiance, `B3_REMIX_NIGHT_CAR_LAMP` (0.25), whatever the slot's level, and a red lamp (tail or brake: red over twice green and blue) x `B3_REMIX_NIGHT_TAIL` (0.05) on top. Remix's sphere lights have no range setting, so the small radiance is what keeps their reach short; the glow itself comes from the lamp lenses and the bloom. A dry night race sends `rtx.weather.gameWeather` = `night`, and the preset `docs/weather/B3Night.conf` (installed as `rtx-remix/weather/B3Night.conf`) thins the cloud cover to a few small clouds and thin cirrus for a clear, starry sky. The light fixtures and backlit panels the game lights at night (`DrawItem::night_emissive` 1, 2) glow as the lamps do, except the traffic signals' housings (`B3_REMIX_NIGHT_UNLIT`); the X markers glow at `B3_REMIX_SIGN_GLOW_NIGHT` (0.4: with the night grade's gain of 0.2; at the old 0.01 they were dull maroon). The cars' paint glows a little at `B3_REMIX_NIGHT_CAR_AMBIENT` (0.15), as the game keeps a car's daylight ambient light at night, from a copy of its texture whose linear luminance is capped at `B3_REMIX_NIGHT_CAR_AMBIENT_CAP` (0.25: white decals and number plates glow no more than the paint). The facades' lit windows (`night_emissive` 4) and shop fronts (5) get a night material whose emissive mask is baked from the texture as the game's emissive.frag picks the panes: the windows drawn by hand (`Night::win_rects`), each lit or dark by a hash of its number, or else the glass of the texture's window grid (`night_cols` x `night_rows`, texels darker than the local average and the texture's mean light), about 42 % of the cells lit (`night_lit`) in a warm, neutral or cool room light; a shop front's glass a warm interior light. One mask per texture and pattern: the game also hashes the building (25 m world blocks), so here a facade repeats its pattern from building to building. Their glow: `B3_REMIX_WINDOW_GLOW` (0.002), `B3_REMIX_SHOP_GLOW` (0.0025). `B3_REMIX_NIGHT=0`: as by day. |
| The race's rain (`FrameParams::surface.wet` > 0: WEATHER Rain) | `rtx.weather.gameWeather` = `rain` (`night` in a dry night race, see the night row; `dry` otherwise), sent when it changes (`B3_REMIX_WEATHER=0`: not sent). The NUMOS weather preset `docs/weather/B3Rain.conf`, installed as `rtx-remix/weather/B3Rain.conf`, is bound to that id: a full low overcast, the clouds' shadows on, the sun dimmed to 0.3, the cloud undersides lit less by the sun (0.2), the ground's sky fill x 1.6 (so the visible overcast is darker next to the scene), a grey haze. Dry races bind no preset and keep the rtx.conf sky. In the rain the sun colour is not sent (the game's key light is 0 there; `sunGroundColor` 0 would turn the full physical sun on), and the overcast's desaturation (`FrameParams::night.sat`, the rain's grade by day) goes into `__grade.saturation`. |
| The wet road in the rain (the opaque track's ground draws, `DrawItem::ground`, not under a roof, `DrawItem::dry` < 0.5, of the road or soil surface class, not the shore) | The opaque material with roughness `B3_REMIX_WET` (0.12) in place of 0.7 and its texture darkened to `B3_REMIX_WET_ALBEDO` (0.5, linear) (asset name `#wet`): the road darkens and mirrors the sky and the lights. Grass, the shore, the verges' grass and the adverts' backs stay dry. The runtime's own wetness (`rtx.wetness.*`) is on an unmerged Remix Plus branch; this works without it. |
| The falling rain (rain.h: one effect draw of ~3200 additive quads of the corona texture, made each frame from hashes of the drop's index, the camera and the time) | Not in the 3D scene: drawn over the finished picture by the `b3_rain` RemixFX effect, which makes the same drops as `Rain::build` from the same inputs. `Rain::build` keeps what it made the frame from (`FrameParams::rain`: the time, eye, look-at point, relative velocity, level, the look's numbers and a bit per drop the shelter test dropped); the backend publishes them with the Remix camera (`__b3.rain.*`); the effect works in 16 x 16 tiles: each tile's threads make the drops and keep those over the tile, then each pixel rasterises them (two triangles, perspective-correct) and adds min(texel x colour / 128, 1) of the coronaglow cell in frame units where Remix's depth is at the drop or farther, as the game's corona state adds them. A one-time log line ("rain: ...") checks the backend's copy of the drops against the game's quads. it showed nothing in the race until the eighteenth round's fix); a streak narrower than 2.5 pixels is widened to 2.5 pixels at the same total light, at `B3_REMIX_RAIN` 2. |
| Water beads on the cars in the rain (car.frag: the SDL renderer paints beads in 4 cm cells over the paint and the windows, more on faces that look up, by `FrameParams::surface.wet`) | Real geometry: each wet, undamaged car within `B3_REMIX_BEADS_FAR` (25 m) of the camera gets a second mesh over its paint and windows, small low domes (6 segments, radius 1 to 1.7 cm, 0.45 x as high) scattered over the part's triangles by area at the shader's density (22 % of the cells, x 0.35 to 1 by how much the face looks up; none on faces looking down), 0.5 mm off the surface, of clear water (translucent, IOR 1.33, thin-walled 4 mm). The bead mesh is made once per part and kept. `B3_REMIX_BEADS=0`: none. |
| The corona sprites (coronas.cpp: arrays 0-2 and the night's street lamp heads: the cars' head, tail, brake, indicator and reverse lamps, the signals' glows, the boost glow; one additive effect draw per array from buffers rewritten each frame, camera-facing quads already faded by the corona program, textures coronaglow / coronaboost / coronaboostred) | Not sent (the draws are dropped). only a lamp light with no lit lens within 0.3 m gets a 3 cm bulb at the corona (`B3_REMIX_LAMP_BULB`). The light comes from the sphere lights of `FrameParams::point_lights`. as 3D meshes they showed faint on headlights and not at all at the signals or the player's lamps. The emissive spheres for the traffic signals and the rain's lamp lenses were removed with it. The wet road's light streaks (quads lying flat) are not sent: the path tracer reflects the lamps. |
| The sea (track type 6 water whose texture is one of `B3_REMIX_SEA`: the Asia routes' animated frames `water`, `water2` .. `water17`) | An opaque deep-water material (`#sea`): the frame's texture darkened to `B3_REMIX_SEA_ALBEDO` (0.35), roughness 0.06, water's F0 (0.02), a tileable wave normal map made by the backend (a sum of sines, Remix's octahedral encoding) that scrolls (`MaterialInfoTextureTransformEXT`, `B3_REMIX_SEA_SCROLL` 0.03 UV/s); the instances are `ANIMATED_WATER`, so the runtime adds its second, slower layer of the same normals (`rtx.opaqueMaterial.layeredWaterNormal*`). Drawn unblended. As the translucent river water it was a flat pale mirror (nothing lies under the sea plane). |
| Water (track type 6: the river under the bridge, a blended animated layer) | A translucent material (`#water`): refractive index 1.33, not thin-walled, transmittance `B3_REMIX_WATER` (0.45) per metre in the texture's hue taken halfway to white (in its full hue the light coming up through it turned the deck's beams cyan). Before, it was a decal in the vertex colour's hue only (the game's dark vertex colour lost), so the sunlit riverbed showed bright white through the deck's plank gaps. |
| The surface classes (an opaque or foliage track texture, by its raster's name; an unnamed green texture counts as plant) | A dielectric F0 per class (`MaterialInfoDielectricSpecularEXT`), from one table in the code (`kSurfaces`, `kSurfaceNames` in `b3gfx_remix.cpp`): plant 0.01 (grass, bushes, trees, hedges), soil 0.015 (dirt roads, sand, the shore), rock 0.02, road 0.025 (asphalt, concrete, pavements, markings), wood 0.03 (the bridge, cabins), building 0.03 (facades, shop fronts, roofs, walls, tunnels, billboards); metal, plastic and lamp textures (names with metal, armco, rail, pipe, news, cone, light, sign, ...) and everything else, car paint, rubber, glass, water and the wet road keep the runtime's 0.04. The PS2 game authors no specular, and at 0.04 with full grazing reflection every dark rough surface took a grey sky sheen. With `rtx.opaqueMaterial.grazingFollowsBaseReflectivity` the grazing reflection follows F0, so these classes lose most of it. Read only with `rtx.hostImport.enableMaterialDielectricSpecular = True`. The same classes get a specular occlusion (`MaterialInfoSpecularOcclusionEXT`: plant and soil 0.5, rock 0.6, wood 0.7, road and building 0.8) for the relief their textures paint, read with `rtx.specularOcclusion.enable`. The material log line names the class (`surface plant`). Names that a broader part would class wrongly are listed first: steel bridges and bridge parts are not wood (GL_bridge1 is a rusty girder; only `bridge_floor` is), `indust` (not "dust"), sandwich boards, a dirty brick, lit grass (`grass_light`), road markings (`streetmark`), glass and the concrete viaduct. |
| A sign the game shows unlit (`B3_REMIX_SIGNS`, default `Barrier,Arrows`: the red X markers and the lamp arrows) | Its material gets an emissive copy of its texture's colour x alpha at `B3_REMIX_SIGN_GLOW` (2; asset name `#sign`), by day; in the rain at `B3_REMIX_SIGN_GLOW_RAIN`. The game blends the X markers at their prelit colour, unlit; lit as a painted board, their dark red albedo (123 36 36) in the facades' shade was a dull maroon. |

Everything else goes to the SDL GPU device the backend keeps without a window: the offscreen pictures (F12
screenshots, the car pages' pictures, photo mode's shots: these show the SDL renderer's picture, not Remix's), and the
2D stage when `B3_REMIX_HUD=1`. The car's environment map (`render_env`) is not drawn: Remix traces the reflections.

## Options (environment)

| Variable | Default | Effect |
|---|---|---|
| `B3_RENDERER` | (unset) | `remix`: this backend for the window |
| `B3_REMIX_DLL` | `d3d9.dll` beside b3render.dll | the runtime to load |
| `B3_REMIX_HUD` | 0 | 1: the 2D stage as a screen overlay (see above) |
| F4 (key, no variable) | new | switches between the mod with the remodelled cars and the game's own models and textures (`rtx.enableReplacementAssets` and the cars of `B3_REMIX_CARS`); the standing draws are described again |
| `B3_REMIX_HUD_PATH` | new | `old` or `new`: how the 2D stage is read back |
| `B3_REMIX_HUD_CYCLE` | (none) | tests: seconds per window; the HUD cycles off / old / new in turn from the first frame with a HUD over a 3D scene, each window logged at its end ("HUD window N (mode) ends at <local time>": frames, fps, frame ms mean and p95, the HUD's CPU ms per frame by step, composed and unchanged frames, mean lag) |
| `B3_REMIX_HUD_DUMP`, `B3_REMIX_HUD_DUMP_AT` | (none), 20 | tests: a folder; once, that many seconds into the race (frames with track draws and a 2D stage over them), both paths' composed overlays of the same frame are written there as `hud_old.pam` and `hud_new.pam` (RGBA) and their difference logged |
| `B3_REMIX_SKY` | 0 | 1: the game's sky dome sent as sky geometry |
| `B3_REMIX_SUN` | 1 | 0: the sun's angles are not sent (rtx.conf's stay) |
| `B3_REMIX_SUN_ROT_OFFSET`, `B3_REMIX_SUN_ROT_SIGN` | 0, 1 | the sun's compass angle = sign x atan2(x, z) + offset (degrees), to match Remix's sky to the game's world |
| `B3_REMIX_SHOWROOM` | 1 | the light panels round the car on the garage pages (`b3gfx_remix_showroom.h`); 0: none and the game's upside-down second car as floor reflection; a file name: the panels are read from it, again whenever it changes |
| `B3_REMIX_SHOWROOM_FLOOR` | 0.16 | the roughness of the garage's floor |
| `B3_REMIX_DAMAGE` | 1 | 0: cars drawn undamaged |
| `B3_REMIX_NEW_CARS` | 1 | 0: the original cars even where a remodelled one is there |
| `B3_REMIX_CLOTH` | on with the mod's `cloth.usda` | the waving flags as real cloth (0: the game's flat ones) |
| `B3_REMIX_CARS` | `remix-cars` | the folder with the remodelled cars (nothing changes when it is not there) |
| `B3_REMIX_TRACK_MOD` | `rtx-remix/mods/burnout3-rtx-track` | the folder of the track mod |
| `B3_REMIX_TRACK` | (the track the game loads) | always this track's layers, for tests (`c3`, `none`) |
| `B3_REMIX_RETAINED` | 1 | 0: the track's draws sent every frame instead of registered once |
| `B3_EVEN_FRAMES` | 1 | 0: each frame shows the moment its loop began; 1: the moments are evened out (`EvenFrames` in `src/b3replay/clock.h`), because the loop waits for the graphics card in uneven pieces; the picture is about 3 ms older |
| `B3_REMIX_RETAINED_CYCLE` | 0 | seconds; on and off in turn, for measuring both in one run (the log says when) |
| `B3_REMIX_DECALS` | 1 | 0: blended track layers on the ground are not marked as decals |
| `B3_REMIX_MOVING` | (none) | a file: every car part and placed object sent, one line a frame (time, frame, c or o, key, place, first axis); large |
| `B3_REMIX_NAMES` | 1 | 0: no log line per texture, material and mesh |
| `B3_REMIX_TINT` | 1 | the track's prelit vertex colours kept as an albedo tint, their hue only (brightest channel 1: the baked light's warmth and the green under the trees, not its light and shade); 0: marked as baked lighting and left out |
| `B3_REMIX_TWO_SIDED` | 0 | 1: every face two-sided (by default the draws the game culls are single-sided) |
| `B3_REMIX_SMOOTH_NORMALS` | 1 | 0: meshes without normals stay without (flat shaded) |
| `B3_REMIX_LEAF_NORMALS` | 1 | 0: foliage keeps its cards' own normals |
| `B3_REMIX_CUTOUT_MIPS` | 1 | 0: cut-out textures get the plain mip chain |
| `B3_REMIX_CUTOUT_LEVELS` | 3 | the most mip levels a cut-out texture gets (1 to 16) |
| `B3_REMIX_DECAL_LIFT` | 0.01 | how far (m) the layers on the ground are lifted off the road |
| `B3_REMIX_SKIP` | (none) | comma-separated raster names left out (diagnostics) |
| `B3_REMIX_CUTOUT` | 1 | 0: blended track draws off the ground stay blended (by default they are alpha-tested cutouts) |
| `B3_REMIX_BAKED_SHADOWS` | 0 | 1: the track's painted shadows are sent |
| `B3_REMIX_PAINT` | 1 | 0: car parts use the plain opaque material (no paint, rubber) |
| `B3_REMIX_PAINT_METAL` | 1 | How much of a car's paint is metal flakes under the lacquer, the rest is colour pigment; 0: the plain lacquered paint |
| `B3_REMIX_PAINT_COAT` | 0.02,1.6 | The lacquer's roughness and index of refraction (with the metallic paint) |
| `B3_REMIX_LIGHTS` | 1 | 0: no lights from the coronas |
| `B3_REMIX_LIGHT_SCALE`, `B3_REMIX_LIGHT_RADIUS` | 40, 0.08 | the corona lights' radiance for a full-level slot, and their radius (m) |
| `B3_REMIX_ROUTE_LIGHT` | 1 | 0: neither the sun colour nor the route grade is sent |
| `B3_REMIX_TINT_STRENGTH` | 0.3 | the route grade's tint amount per unit of the specular colour's luminance |
| `B3_REMIX_GLASS_TINT` | 0.3 | the share of light a car window lets through |
| `B3_REMIX_GLOW` | 0.6 | the lamps' emissive intensity; 0: no lamp glows |
| `B3_REMIX_LAMPS` | `Chgo_RdWorkLight` | comma-separated raster names that glow as lamps besides the game's own |
| `B3_REMIX_WEATHER` | 1 | 0: `rtx.weather.gameWeather` is not sent (no rain sky) |
| `B3_REMIX_WET` | 0.12 | the wet road's roughness in the rain; 0: the road stays dry |
| `B3_REMIX_WET_ALBEDO` | 0.5 | the wet road's albedo x this (linear; a darkened copy of its texture); 1: as dry |
| `B3_REMIX_RAIN` | 2 | the falling rain's brightness; 0: no rain streaks |
| `B3_REMIX_NIGHT` | 1 | 0: a night race keeps the day sky and gets no night lights |
| `B3_REMIX_NIGHT_MOONLIGHT`, `B3_REMIX_NIGHT_MOON_DISC` | 9, 1 | NUMOS's moonlight and moon disc gains at night (stops: `rtx.atmosphere.moonlightGainStops`, `moonDiscGainStops`); the night gain (`nightGainStops`) is fixed at 0 and the star gain (`starGainStops`, acts only with `B3_REMIX_GAME_STARS=0`) at 14 |
| `B3_REMIX_GAME_STARS` | 1 | at night the game's own star field (`b3_stars` effect, night.frag's grid of stars at the night's star level) and NUMOS's catalogue stars off (`rtx.atmosphere.nightSkyStars`, back on by day); 0: NUMOS's stars at `B3_REMIX_NIGHT_STARS` |
| `B3_REMIX_CAR_LAMP`, `B3_REMIX_CAR_LAMP_RAIN`, `B3_REMIX_CAR_LAMP_NIGHT` | 9, 2, 25 | a car's lit lamp lens (head, tail, brake, indicator and reverse mesh entries, `CarParams::lamp`) glows at its own texture x this x how lit it is (`CarParams::lamp_level`: 1 when the game's lit bits light it; with night mode or rain the head lamps at 1 and the rear lamps at the tail level 0.4, up to 1 while braking; by day a lit tail lamp alone at 0.5), by day, in the rain and at night: bright enough to pass the bloom's threshold (Remix's lights are not seen by the camera); 0: none |
| `B3_REMIX_LAMP_BULB`, `B3_REMIX_LAMP_BULB_RADIUS` | 1, 0.03 | a car lamp's corona light (traffic, crashed, race cars) with no lit lens within 0.3 m (a model without lamp meshes) gets a small glowing bulb of its colour at the corona, at the lenses' intensity, this radius (m, at most 0.03); 0: none |
| `B3_REMIX_FIXTURE_GLOW_NIGHT` | 10 | at night the light fixtures the game lights (`DrawItem::night_emissive` 1: the street lamps' heads, wall lamps, tunnel lights; their bright texels, as the lamps) glow at this (the backlit panels keep `B3_REMIX_GLOW_NIGHT`) |
| `B3_REMIX_NIGHT_BRIGHTNESS` | 0.2 | the night race's brightness, sent as the tonemapper grade's `__grade.brightness` (a linear gain; 1 by day). In place of a deeper night exposure bias in rtx.conf, which also darkened the overcast rain |
| `B3_REMIX_NIGHT_MOON_COLOUR` | 0.8 0.85 2.6 | the moonlight's colour (`moon0.color`, set to luminance 1); 0 0 0: the game's moonlight hue x 2 (bluer than the game's own) |
| `B3_REMIX_NIGHT_TINT` | 0.15 | at night the tonemapper grade's tint (`__grade.tint`) amount, in the hue of the game's night world multiplier (`Night::world`, 0.31 0.36 0.55; at 1 - `Night::sat` = 0.58 it would match the game's grade on the moonlit world, but Remix grades the lamps' light too) |
| `B3_REMIX_STREET_WARM` | 2.2 | the street lamps' colour ^ this (2.2 decodes their sRGB tint; higher is warmer) |
| `B3_REMIX_STREET_CLEAR` | 1 | a street lamp's light placed 0.1 m under its own head (the lowest opaque track triangle within 0.6 m across and 2.5 m below to 1.5 m above the lens), at least `B3_REMIX_STREET_DROP` |
| `B3_REMIX_NIGHT_SIGNAL_LAMP` | 0.005 | a traffic signal's sphere light at night (its glow comes from the bloom) |
| `B3_REMIX_GLOW_NIGHT` | 0.6 | the lamps' glow (kGlow, kGlowMask) at night |
| `B3_REMIX_NIGHT_UNLIT` | `trafficbox` | parts of texture names (comma list, any case) whose night-only fixtures (`DrawItem::night_emissive` 1, 2) do not glow: the traffic signals' yellow housings |
| `B3_REMIX_NIGHT_DRAWS` | 0 | 1: log each night glow candidate draw once ("night draw: texture ... kind ... lamp ...", at most 400; diagnostics) |
| `B3_REMIX_NIGHT_CAR_LAMP` | 0.25 | the cars' corona lights' fixed radiance at night (not scaled from the slot) |
| `B3_REMIX_NIGHT_TAIL` | 0.05 | a red (tail, brake) car lamp at night x this, on top |
| `B3_REMIX_SEA`, `B3_REMIX_SEA_ALBEDO`, `B3_REMIX_SEA_ROUGHNESS`, `B3_REMIX_SEA_SCROLL`, `B3_REMIX_SEA_SCALE` | `water,water2..water17`, 0.35, 0.06, 0.03, 1 | the sea's texture names (case-sensitive; empty: none), its colour x, roughness, wave scroll (UV/s) and wave tiling |
| `B3_REMIX_CHASSIS`, `B3_REMIX_CHASSIS_ALBEDO` | 1, 0.15 | 0: the underbody keeps the paint; its texture's darkening |
| `B3_REMIX_STREET_FOG` | 0.25 | the street lamps' light in the haze (their volumetric radiance scale) |
| `B3_REMIX_NIGHT_STREET_BOUNCE` | 0.15 | the street lamps' bounce light at night: their light at the second and later surfaces of a path (Remix API 1.14, `remixapi_LightInfoIndirectEXT`); what a lamp lights directly keeps its full light. 1: full bounce; the moon, headlights and car lamps keep their full bounce. Ignored, with a log line, on a runtime without API 1.14 |
| `B3_REMIX_STREET`, `B3_REMIX_STREET_RADIUS`, `B3_REMIX_STREET_MAX` | 150, 0.25, 160 | the street lamps at night: radiance per unit of the lamp's colour and gain, the light's radius (m), the most lamps sent; 0: none |
| `B3_REMIX_STREET_DROP` | 0.35 | how far (m) a street lamp's light sits below its head, along the pool's axis |
| `B3_REMIX_SIGN_GLOW_NIGHT` | 0.4 | the X markers' glow at night |
| `B3_REMIX_NIGHT_CAR_AMBIENT` | 0.15 | the cars' paint and tyres at night glow at this x their own colour: the game keeps 95 % of a car's daylight ambient light at night, so its cars read lit red; 0: none |
| `B3_REMIX_NIGHT_CAR_AMBIENT_CAP` | 0.25 | that glow's colour with its linear luminance capped at this (hue kept): white decals and number plates glow no more than the paint; 1: none |
| `B3_REMIX_WINDOW_GLOW`, `B3_REMIX_SHOP_GLOW` | 0.002, 0.0025 | the night's lit windows and shop fronts (their baked emissive masks); 0: not lit |
| `B3_REMIX_HEADBEAM` | 200 | the cars' headlight beams at night: radiance; 0: none |
| `B3_REMIX_BEADS`, `B3_REMIX_BEADS_FAR` | 1, 25 | 0: no water beads on wet cars; the distance (m) out to which cars get them |
| `B3_REMIX_WATER` | 0.45 | the water's transmittance per metre; 0: water stays a blended layer |
| `B3_REMIX_F0_SCALE` | 1 | scales every surface class's F0; 0: none sent (every material at the runtime's 0.04) |
| `B3_REMIX_SPEC_OCC` | 1 | 0: no specular occlusion sent for the surface classes |
| `B3_REMIX_SIGNS`, `B3_REMIX_SIGN_GLOW`, `B3_REMIX_SIGN_GLOW_RAIN` | `Barrier,Arrows`, 2, 0.1 | blended track textures that glow a little as the game shows them unlit, and their glow |
| `B3_REMIX_SET` | (none) | `rtx.a = v; rtx.b = v`: Remix options sent once at the start, for tests without touching rtx.conf |
| `B3_REMIX_LIVE` | (none) | a text file with Remix options, one per line; read twice a second, sent when it changes, so many looks can be compared in one run (tests). A line that starts with `#` is only logged; `b3.cars`, `b3.joined` and `b3.cloth` (0 or 1) switch the remodelled cars, their joined parts and the flags' cloth, `b3.retained = 0` or `1` switches the standing draws |
| `B3_REMIX_FIXED_EXPOSURE` | (none) | tests: auto exposure off and the exposure fixed at 2^this (`rtx.tonemap.exposureBias`, in stops), so comparison shots share one exposure |
| `B3_REMIX_DAY_MAX_EV` | 2 | `<day stops>[,<other stops>]`: the exposure meter's ceiling (`rtx.autoExposure.halo.maxEv`) in a dry day race, and the value it goes back to in rain and at night (default 16, as `docs/remix-backend.rtx.conf`). The game shows its forest darker than its town (fixed display); without a ceiling the meter lifts the forest 8x over the town. At 2 the forest has 0.42 of the town's light, the game's has 0.47 |
| `B3_REMIX_PROBE` | 0 | tests: `b3_bloom` stamps the exposure in use and the share of the picture over the bloom threshold as 32 black and white blocks along the bottom left edge (`__b3.probe`); The runtime gives the host no exposure, so this is the way to log it |
| `B3_REMIX_DUMP` | 0 | 1: one log line per kind of draw (texture, its mean colour and alpha, material type, blend and test state, placement and vertex colour, and what the backend made of it), for checking the mapping offline |

## The blend states

`remixapi_InstanceInfoBlendEXT` carries the fixed-function states, but the runtime casts its fields straight to its own
types (`rtx_frontend_interface.cpp`): `VkBlendFactor`, `VkBlendOp`, `VkCompareOp`, and Remix's `RtTextureArgSource`
(none, texture, vertex colour, texture factor) and `DxvkRtTextureOperation` (disable, select arg 1, select arg 2,
modulate, ...). D3D9's numbers there take the colour from the vertex colour alone and make the alpha test always pass.
The GS's TEST_1 maps as the SDL renderer's mesh.frag reads it: ATST picks the comparison (ALWAYS: no test; NEVER: the
draw is left out), AFAIL other than KEEP never discards, AREF (GS units, 0x80 = 1) scaled to 0..255. The GS tests the
alpha byte floor(texture alpha x vertex alpha x 128), so GREATER AREF is sent as GEQUAL AREF + 1 and LEQUAL AREF as
LESS AREF + 1. This matters for the trees: their cards test GREATER 0 with a placement alpha of 4, which keeps only
texels of alpha 0.25 and more, not the faint fringe the mips spread round the leaves.

Blended track draws:

- On the ground (a quarter or more of their area turned up: road markings, the track's decals) they are blended
  static decals, (Cs - Cd) As + Cd at the game's strength, lifted 1 cm off the road (`B3_REMIX_DECAL_LIFT`: exactly
  coplanar, the ray meets the road first and the blend never runs). A draw blended by a constant (GS ALPHA C = FIX,
  `DrawItem::blend_fix`) blends by that constant, in the texture factor's alpha.
- Off the ground a cut-out texture (binary alpha: the tree cards, bushes, fences) is an alpha-tested cut-out, kept
  where the texture's alpha is at least half (or above the draw's own GEQUAL / GREATER test when stricter). A path
  traced translucent layer comes out as a dark see-through sheet. The soft red X markers (alpha up to 0.68) are
  cut-outs too: plainly blended Remix drew them not at all, as static decals without offset they barely
  showed.
- A FIX blend by 0 draws nothing, and a FIX blend under one half of an opaque texture (the mountains' faint second
  layer, a whole mesh drawn over the scene) shows as a see-through sheet: both are left out.

Opaque draws tested GEQUAL or GREATER (the trees, bushes, fences) test the texture's alpha alone, against the
reference divided by the vertex (or placement) alpha byte: the GS keeps floor(texture alpha x that byte) >= AREF.
The surface's alpha is then the texture's, not the product (4 / 128 for a placed tree), which Remix reads beyond the
test too (opacity micromaps, any-hit rays).

## Car paint

A car's picture holds its paint, its signs and its dark parts in one. `paint_maps` finds the paint (the colour, black
aside, that fills the most solid 8 x 8 blocks, so lettering does not count) and makes two textures from the picture: the colour, with the paint's part brightened to a metal's
reflectance (x 6.5, or x 3.5 for dark colours such as dark red and navy, the strongest channel at most 0.75), and a metallic map, `B3_REMIX_PAINT_METAL` on the paint and 0 on
signs, rubber and black parts. The material goes through the energy-conserving BSDF (`MaterialInfoOpenPbrEXT`): base
roughness 0.38, the metal's edge tint dark (0.3 to 0.5, a little in the paint's hue), a clear coat of roughness 0.02 and IOR 1.6, no coat
darkening. Under such a coat the runtime takes the base's own dielectric reflection away, so no grey veil lies on the
colour.
(`B3_REMIX_PAINT_METAL` 0.78 and 0.65). Greys go by their own rule
(`grey` in `paint_maps`): a real grey is silver (its colour x 3, so a dark silver stays darker than a light one), while
black, white and the game's cream white stay pigment, as metal black came out graphite and white silver. A picture without a paint colour (a black car) keeps the plain colour under
the same coat. The material's
key and what glows at night stay those of the game's picture. The coat reads the base's normal, so flakes with normals of
their own would blur the lacquer; replacement pictures can carry them only as light and dark specks.

## Building on Linux for Windows

`tools/native/build_win_cross.py` cross-builds `native_play.exe`, `b3render.dll` and `SDL3.dll` with llvm-mingw
(clang for `x86_64-w64-mingw32`) and ninja, from the same source lists and flags as `tools/native/build_win.sh`
(read from the Makefile), no WSL needed. It needs the MSYS2 packages the upstream build pins, unpacked into one folder
(`mingw64/` inside): `mingw-w64-x86_64-sdl3-3.4.2-1` (sha256 `12a874d2...`, tools/render/README.md) and
`mingw-w64-x86_64-zlib-1.3.2-3` (tools/toolchain/msys2-packages.sha256).

```
tools/native/build_win_cross.py --out <build dir> --llvm-mingw <llvm-mingw folder> --msys2 <folder with mingw64/> \
    --ninja <ninja> -j 12 [--remix]
```

This is a clang build, not the GCC 16.2 build the releases are made with: the generated game units take the Makefile's
clang flags (as the macOS build does).

## The setup program

`src/b3setup` (window: `main.cpp`, work: `setup.cpp`) puts the path traced game together on a player's PC and starts it. It reads a
file list (`files.txt` of our release: part, name, bytes, bytes unpacked, SHA-256, address), downloads what is new (broken downloads
go on, every file is checked), and unpacks it into one folder: the port's own Windows program from its own release page, Remix Plus,
our `b3render.dll` and the remade assets. The pictures that the sun glare, rain and zoom blur effects need are made from the player's
disc image, never shipped. On Linux the game runs through umu-launcher (Proton), which is downloaded when the system has none.

- `tools/setup_build.sh OUT [linux|windows]` builds it; `tools/setup_build_linux.sh OUT` builds the Linux file for distribution in an
  Ubuntu 22.04 container. Neither `gen/` nor `src/libs/` is compiled in; the script stops if that ever changes.
- Without a window: `burnout3-rtx --install --disc F --folder D [--list files.txt] [--no-rooms] [--no-cars]`.
- `--clicks "x,y .." --shot out.bmp` clicks the real window at places of the page and draws it into a file.
- `tools/setup_pictures.py cars|rooms ORIGINAL NEW` cuts the pictures beside the two options.
- `--picture out.bmp --state start|busy|ready|error` draws the page into a file.
