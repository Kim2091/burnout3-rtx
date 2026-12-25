// lights_file.h -- the night lights file (nightlights2; the night lights editor, b3view --lights): hand-made changes to
// night mode's lights of one place, on top of what the renderer finds in the track (night_lights.h). One file per place:
// lights/<region>/<place>.lights (TRACKS/US/C2_V1 and C2_V2 are the place US/C2: their versions share world space, the
// same lamps within 1 m). Plain text, one change per line, '#' starts a comment:
//
//   # b3lights 1
//   add lamp  pos=123.4,8.2,-560.1 height=7.5 colour=sodium gain=1 scale=1 dir=0,-1,0 cone=45,72 lens=1.2,0.4 along=1,0,0
//   add flood pos=10,2,30 aim=0,0.7,0.7 size=6 cone=7,17 colour=1,0.93,0.8 gain=1
//   add glow  pos=5,9,7 colour=0.2,0.6,1 half=1.2 gain=1
//   add strip a=0,6,0 b=0,6,40 face=0,-1,0 colour=tunnel gain=1 range=8
//   add rect  c=3,4,5 u=1,0,0 v=0,1,0 face=0,0,1 colour=white gain=1 range=6
//   change lamp @123.4,8.2,-560.1 colour=white gain=0.7
//   remove flood @98,7.9,-501.3
//   texture KS_shop3 = shopfront
//   texture KS_apt1 = windows lit=0.3 tint=warm level=1.2 seed=7 grid=6,8
//   cells KS_apt1 block=12,0,-40 face=N at=3,5 size=8,6 bits=5a96...
//   farglow near=0.35 far=0.2 pools=0.3
//   add rect  c=3,4,5 u=1,0,0 v=0,1,0 face=0,0,1 label="billboard light"
//
// add: a light of the place's own. change / remove: a light the renderer found (`@` its position as saved), matched to
// the nearest found light of that kind within kMatchRadius; a line that matches none is reported (stale), never applied
// elsewhere. texture: a texture's fixture kind for this place (bright, panel, board, windows, shopfront, neon, reflect,
// none), over the region's table; "prefix* = neon" an LED family. nightlights4 (windows): a windows texture's lit share
// (lit=, 0..1; the game's own 0.42), tint (warm, neutral, cool, mixed -- the game's own -- or r,g,b), brightness
// (level=, x), pattern (seed=: another choice of the lit windows; 0 the game's own) and window grid (grid=columns,rows
// per repeat; else found from the texture). cells: one face's windows by hand -- the texture, the 25 m block of the
// world they are in (block=: floor(position / 25)), the face's facing (face=N, E, S, W: +z, +x, -z, -x), the first
// window (at=: column, row of the texture's grid, counted as the shader counts them: floor(uv x grid)), the size of
// the rectangle (size=) and per window 2 bits, row by row, as hex (bits=: 0 as the pattern has it, 1 dark, 2 lit). Any line may end in only=V1 (or V2...): that version
// only. Any light line may carry label=<text> (in double quotes when it has spaces): what the light is for the editor
// ("street lamp", "billboard", "tunnel", ...); the game ignores it but for its log. Values: positions in world metres (the game's axes), directions normalised on reading, cone the inner / outer
// half angles in degrees, colours a preset (sodium, white, tunnel, warm) or r,g,b (1 = the daytime colour).
#ifndef B3REPLAY_LIGHTS_FILE_H
#define B3REPLAY_LIGHTS_FILE_H

#include <cstdint>
#include <array>
#include <string>
#include <vector>

namespace b3night {

constexpr int kLightsVersion = 1;
constexpr float kMatchRadius = 1.0f;   // a change / remove line's light: the nearest of its kind within this (m)
// (Fable's review: a mod's file is not trusted) every value bounded: positions within kMaxCoord m of the origin (the
// routes span about 20 km), half extents within kMaxExtent, colours to kMaxColour; at most kMaxLinesPerKind lines of a
// kind (the rest left out with one error), kMaxTextureLines texture lines, kMaxErrors errors kept (then one line)
constexpr float kMaxCoord = 100000.0f, kMaxExtent = 200.0f, kMaxColour = 16.0f;
// (nightlights6, Fable's review: room for a dense city place's work -- the 8 MB read limit bounds a hostile file)
constexpr int kMaxLinesPerKind = 16384, kMaxTextureLines = 4096, kMaxErrors = 24;
constexpr std::size_t kMaxLabel = 64;   // a label= longer is cut
constexpr int kMaxCellSide = 64, kMaxCellLines = 16384;
constexpr int kMaxWinRects = 1024;
// (Fable's review: a file's parsed size bounded as a whole, about 25 MB at most -- a LightLine is ~650 bytes)
constexpr int kMaxLinesPerFile = 32768;        // lines of every kind together
constexpr int kMaxRectEntries = 1 << 17;       // rectangles (rects, signs, nowin, heads) over all its texture lines
constexpr int kMaxKeptLines = 16384;           // lines kept as written (comments, unknown, left out)
constexpr int kMaxGlobalLines = 16;            // generated lines, and farglow lines, a file
enum : std::uint8_t { kRectShape = 0, kEllipseShape = 1, kArchShape = 2, kShapeCount = 3 };   // nightlights6: a texture's window rectangles   // a cells line's rectangle side, the cells lines of a file
const char* win_tint_name(int t);   // mixed, warm, neutral, cool (4: "")
bool version_name(const std::string& v);   // V1, V2, ...: what only= takes

struct LightLine {
    enum Op { kAdd, kChange, kRemove, kTexture, kCells, kFarGlow, kGenerated } op = kAdd;
    // nightlights6 (the owner's: a place's file replaces the generated lights): `generated off` -- or `generated
    // lamps,floods,halos off`, any of them -- removes the lights the port finds (not the ones a file added) of those kinds
    enum : std::uint8_t { kGenLamps = 1, kGenFloods = 2, kGenHalos = 4, kGenAll = 7 };
    std::uint8_t gen_off = 0;
    enum Kind { kLamp, kFlood, kGlow, kStrip, kRect } kind = kLamp;
    float at[3] = {0, 0, 0};       // change / remove: the found light's position as saved
    // the values a line gives (has: which; an add's missing ones take the kind's defaults)
    enum Has : unsigned {
        kPos = 1u << 0, kHeight = 1u << 1, kColour = 1u << 2, kGain = 1u << 3, kScale = 1u << 4, kDir = 1u << 5,
        kCone = 1u << 6, kSize = 1u << 7, kHalf = 1u << 8, kRange = 1u << 9, kA = 1u << 10, kB = 1u << 11, kU = 1u << 12,
        kV = 1u << 13, kFace = 1u << 14, kLens = 1u << 15, kAlong = 1u << 16,
        kWinLit = 1u << 17, kWinTint = 1u << 18, kWinLevel = 1u << 19, kWinSeed = 1u << 20, kWinGrid = 1u << 21,
        kWinRects = 1u << 22,   // nightlights6: the texture's windows drawn by hand (win_rects)
        kWinSigns = 1u << 23, kSignLevel = 1u << 24,   // nightlights6: its signs (self-lit at night) and their brightness
        kNotWindows = 1u << 25,   // nightlights6: regions the editor's pane finder leaves alone (nowin=; the game ignores them)
        kNightAlpha = 1u << 26,   // nightlights6: the texture's opacity at night (night_alpha=opaque | x: its alpha x x)
        kLampHeads = 1u << 27,    // nightlights6: lamp heads on the texture (heads=; light=, lampcolour= with them)
        kLampColour = 1u << 28,
    };
    unsigned has = 0;
    float pos[3] = {0, 0, 0};      // lamp, flood, glow: the light; rect: its centre (c=)
    float height = 0;              // lamp: its height over the ground it lights (the pool's size)
    float colour[3] = {1, 1, 1};
    std::string colour_name;       // the preset written back as given ("" = r,g,b)
    float gain = 1;
    float scale = 1;               // lamp: its pool's size x this
    float dir[3] = {0, -1, 0};     // lamp: the pool's axis (dir=); flood: its aim (aim=)
    float cone[2] = {0, 0};        // inner / outer half angle (degrees)
    float size = 0;                // flood: the board's height it lights (m)
    float half = 0;                // glow: the halo's half size (m)
    float range = 0;               // strip, rect: how far it lights (m)
    float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};   // strip: its ends
    float u[3] = {0, 0, 0}, v[3] = {0, 0, 0};   // rect: its half-extent vectors
    float face[3] = {0, -1, 0};    // strip, rect: the side it lights
    float lens[2] = {0, 0};        // lamp (nightlights3): a rectangular head, its size along `along` and its depth (m)
    float along[3] = {1, 0, 0};    // lamp: the lens' long side (the arm's way)
    std::string only;              // "V1" ...: that version only ("" every version)
    std::string label;             // the editor's label ("street lamp", "billboard", ...): the game's log only
    std::string texture, fixture;  // texture lines: the name (or "prefix*") and its kind
    // nightlights4: a texture line's windows (has kWin*): lit share, level, seed, tint (0 mixed -- the game's --, 1 warm,
    // 2 neutral, 3 cool, 4 win_rgb), grid
    float win_lit = 0.42f, win_level = 1.0f, win_rgb[3] = {1, 1, 1};
    int win_seed = 0, win_tint = 0, win_grid[2] = {0, 0};
    // nightlights6: the texture's windows as rectangles in its UV square (u0, v0, u1, v1 in 0..1; rects=u0,v0,u1,v1;...):
    // each one window, lit exactly over its rectangle; the grid then not used
    std::vector<std::array<float, 4>> win_rects;
    // nightlights6: each rectangle's shape (kRectShape..., parallel to win_rects / win_signs; empty: all rectangles).
    // In the file a rectangle may be followed by ":e" (an ellipse filling it) or ":a" (an arch: a semicircular top), and by
    // "*NxM@du,dv": N x M copies, du apart across and dv down (a grid of panes in one entry)
    std::vector<std::uint8_t> win_rect_shapes, win_sign_shapes;
    std::vector<std::array<float, 4>> not_windows;   // (nowin=, kNotWindows)
    float night_alpha = 1.0f;                        // (kNightAlpha: x its alpha; 0: opaque)
    // nightlights6 (the owner's region rule): `heads=u0,v0,u1,v1;...` -- the parts of the texture that are lamp heads; the
    // track's geometry in each is grouped into pieces (1.5 m apart, as the street-light scan) and gets one lamp per
    // piece, under its lowest point, aimed down; these lamps are the file's own (`generated off` keeps them) and the
    // port's own scan leaves the texture alone. `light=globe` (the default: a pool and its glow) or `beam` (a pool, no
    // glow sprite); `lampcolour=` a preset (sodium, white, ...) or r,g,b
    std::vector<std::array<float, 4>> lamp_heads;
    // headshape: each head's shape (kRectShape..., parallel to lamp_heads; empty: all rectangles) -- ":e" an ellipse filling
    // its rectangle, ":a" an arch, as the windows'; the head glows in that shape (its lamp is found in the rectangle)
    std::vector<std::uint8_t> lamp_head_shapes;
    std::uint8_t lamp_light = 0;                     // (0 globe, 1 beam)
    // `aim=down` (the default: under the piece, down), `up` (on top of it, up: an uplight), `manual` (down until each is
    // aimed by hand: its own change line, dir=)
    std::uint8_t lamp_aim = 0;                       // (0 down, 1 up, 2 manual)
    // painted (the owner's EU/C3 R_tunnel2: red ceiling lights painted on the ceiling's large faces, a few of their own
    // elsewhere; R_tunnel_A's panels painted along long strips): `lamps=painted` -- the heads' lamps wherever a head's
    // centre lies on the texture's faces (as for a head no face is in), its own faces glowing but making none;
    // `lamps=pieces` (the default) as before
    bool lamp_painted = false;
    float lamp_colour[3] = {1, 1, 1};
    std::string lamp_colour_name;
    // nightlights6: the texture's signs (signs=u0,v0,u1,v1;...: their texels self-lit at night at their day colour, always
    // on) and their brightness (sign_level=, x; also a whole-texture sign's: the panel kind)
    std::vector<std::array<float, 4>> win_signs;
    float sign_level = 1.0f;
    // a cells line: the block, facing (0 N +z, 1 E +x, 2 S -z, 3 W -x), first cell, size, and per cell 0 / 1 dark / 2 lit
    int cell_block[3] = {0, 0, 0}, cell_face = 0, cell_at[2] = {0, 0}, cell_size[2] = {0, 0};
    std::vector<std::uint8_t> cells;
    // a farglow line (nightlights5): the lamps' glow at 300 m (near=) and at the far limit (far=), and the distant
    // lamps' ground glow past the pools (pools=), each 0..1 (-1: not given)
    float far_near = -1, far_far = -1, far_pools = -1;
    int line = 0;                  // the line number it came from (reports)
};

struct LightsFile {
    int version = kLightsVersion;
    std::vector<LightLine> lines;
    std::vector<std::string> errors;   // "line N: ..." for each line not understood (left out)
    // nightlights6 (Fable's review: a save must not delete what it did not understand): the lines left out (not
    // understood, past a cap) and the comments, as written -- write_lights writes them back after the rest
    std::vector<std::string> kept;
};

bool parse_lights(const std::string& text, LightsFile& out);   // false: not a lights file (no lines and errors)
std::string write_lights(const LightsFile& f);                  // the text parse_lights reads back the same

// nightlights6 (the owner's helpers send him their files): another file of the same place merged into this one. Lines
// are matched by what they are about -- an added light by its kind and place (within kMatchRadius), a change / remove by
// its kind and the found light's place, a texture line by its texture, a cells line by its texture, block, face and
// cell, a farglow line by its version --; theirs alone are added, the same in both kept once, different ones are
// conflicts: mine stays in `merged` (at `line`) until merge_pick puts theirs there.
struct LightsMerge {
    LightsFile merged;
    struct Conflict { std::size_t line = 0; LightLine mine, theirs; std::string what; bool theirs_taken = false; };
    std::vector<Conflict> conflicts;
    int added = 0, same = 0;
};
LightsMerge merge_lights(const LightsFile& mine, const LightsFile& theirs);
void merge_pick(LightsMerge& m, std::size_t conflict, bool theirs);
std::string line_text(const LightLine& l);   // one line as the file writes it
const char* kind_name(LightLine::Kind k);
bool colour_preset(const std::string& name, float out[3]);      // sodium, white, tunnel, warm
// a texture line's kind as the fixture table's suffix ('\0' bright, '*' panel, '+' board, '%' windows, '^' shopfront,
// '!' neon, '~' reflect; -1 none / unknown)
int fixture_suffix(const std::string& kind);

// TRACKS/<region>/<route>: the place's file, relative to a lights folder ("US/C2.lights"), and the version ("V1"; ""
// if the route's name has none)
std::string place_file(const std::string& route);
std::string route_version(const std::string& route);

}  // namespace b3night

#endif
