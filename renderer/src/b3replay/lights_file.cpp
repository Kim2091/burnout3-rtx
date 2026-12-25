// lights_file.cpp -- see lights_file.h
#include "lights_file.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace b3night {

namespace {

struct Preset { const char* name; float rgb[3]; };
// the renderer's own tints: sodium and white the street lamps' (night_lights.cpp kTint), tunnel the fittings', warm the
// floodlights' corona
const Preset kPresets[] = {
    {"sodium", {1.0f, 0.62f, 0.30f}}, {"white", {1.0f, 0.86f, 0.66f}}, {"tunnel", {0.85f, 0.93f, 1.0f}}, {"warm", {1.0f, 0.93f, 0.8f}},
};
const char* const kKinds[] = {"lamp", "flood", "glow", "strip", "rect"};
struct Fixture { const char* name; char suffix; };
const Fixture kFixtures[] = {
    {"bright", '\0'}, {"panel", '*'}, {"board", '+'}, {"windows", '%'}, {"shopfront", '^'}, {"neon", '!'}, {"reflect", '~'},
};

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// n comma-separated numbers, each finite as a float and within [lo, hi] (Fable: a mod's file is not trusted: 1e300 is
// finite as a double, inf as a float)
bool floats(const std::string& v, float* out, int n, float lo = -kMaxCoord, float hi = kMaxCoord) {
    const char* p = v.c_str();
    for (int i = 0; i < n; ++i) {
        char* end = nullptr;
        const double d = std::strtod(p, &end);
        if (end == p) return false;
        const float f = float(d);
        if (!std::isfinite(f) || f < lo || f > hi) return false;
        out[i] = f;
        p = end;
        if (i + 1 < n) {
            if (*p != ',') return false;
            ++p;
        }
    }
    return *p == '\0';
}

bool unit(float* d) {
    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(l > 1e-6f)) return false;
    for (int k = 0; k < 3; ++k) d[k] /= l;
    return true;
}

std::string f3(const float* v, const char* fmt) {
    char b[96];
    std::snprintf(b, sizeof b, fmt, double(v[0]), double(v[1]), double(v[2]));
    return b;
}
std::string f1(float v, const char* fmt) {
    char b[48];
    std::snprintf(b, sizeof b, fmt, double(v));
    return b;
}

}  // namespace

const char* kind_name(LightLine::Kind k) { return kKinds[int(k)]; }

const char* win_tint_name(int t) {
    static const char* const kNames[] = {"mixed", "warm", "neutral", "cool", ""};
    return kNames[std::clamp(t, 0, 4)];
}

bool version_name(const std::string& v) {   // V1, V2, ...
    if (v.size() < 2 || v.size() > 4 || v[0] != 'V') return false;
    for (std::size_t i = 1; i < v.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(v[i]))) return false;
    return true;
}

bool colour_preset(const std::string& name, float out[3]) {
    for (const Preset& p : kPresets)
        if (name == p.name) {
            std::memcpy(out, p.rgb, sizeof p.rgb);
            return true;
        }
    return false;
}

int fixture_suffix(const std::string& kind) {
    for (const Fixture& f : kFixtures)
        if (kind == f.name) return static_cast<unsigned char>(f.suffix);
    return -1;
}

bool parse_lights(const std::string& text, LightsFile& out) {
    out = LightsFile{};
    int per_kind[5] = {0, 0, 0, 0, 0}, textures = 0, errors = 0, cell_lines = 0, generated = 0, farglows = 0;
    bool capped[7] = {false, false, false, false, false, false, false};
    // (Fable's review: a file's parsed size bounded as a whole -- its lines, its rectangles, the lines kept as written)
    bool full_lines = false, full_rects = false, full_kept = false, full_global = false;
    std::size_t rect_entries = 0;
    const auto keep = [&](const std::string& s) {
        if (out.kept.size() < std::size_t(kMaxKeptLines)) { out.kept.push_back(s); return; }
        if (!full_kept) out.errors.push_back("more than " + std::to_string(kMaxKeptLines) + " lines kept as written: the rest dropped");
        full_kept = true;
    };
    std::istringstream in(text);
    std::string raw;
    int n = 0;
    while (std::getline(in, raw)) {
        ++n;
        if (n == 1 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);   // (a UTF-8 BOM from an editor)
        std::string line = raw;
        if (const std::size_t h = line.find('#'); h != std::string::npos) {
            int v = 0;
            const bool header = std::sscanf(line.c_str() + h, "# b3lights %d", &v) == 1;
            if (header) out.version = v;
            // (a comment line of its own kept, but not the header nor the editor's own line under it)
            const std::string c = trim(line);
            if (!header && h == line.find_first_not_of(" \t") && c.find(": night lights made with the night lights editor") == std::string::npos)
                keep(trim(raw));
            line.erase(h);
        }
        line = trim(line);
        if (line.empty()) continue;
        while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
        const auto bad = [&](const std::string& why) {   // (at most kMaxErrors kept, then one line for the rest)
            if (++errors <= kMaxErrors) out.errors.push_back("line " + std::to_string(n) + ": " + why + ": " + line.substr(0, 120));
            keep(raw);
        };
        // a parsed line in (false: the file's lines or rectangles are at their caps -- it is kept as written instead)
        const auto take = [&](const LightLine& l) {
            if (out.lines.size() >= std::size_t(kMaxLinesPerFile)) {
                if (!full_lines) out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxLinesPerFile) + " lines: the rest left out");
                full_lines = true;
                keep(raw);
                return false;
            }
            const std::size_t r = l.win_rects.size() + l.win_signs.size() + l.not_windows.size() + l.lamp_heads.size();
            if (rect_entries + r > std::size_t(kMaxRectEntries)) {
                if (!full_rects) out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxRectEntries) + " rectangles in the file: the rest left out");
                full_rects = true;
                keep(raw);
                return false;
            }
            rect_entries += r;
            out.lines.push_back(l);
            return true;
        };
        std::istringstream w(line);
        std::string op;
        w >> op;
        LightLine l;
        l.line = n;
        if (op == "texture") {   // texture NAME = KIND [windows' keys]
            const std::size_t eq = line.find('=');
            if (eq == std::string::npos) { bad("no '='"); continue; }
            l.op = LightLine::kTexture;
            l.texture = trim(line.substr(7, eq - 7));
            std::istringstream r(trim(line.substr(eq + 1)));
            r >> l.fixture;
            bool ok = true;
            std::string tok;
            while (ok && r >> tok) {
                const std::size_t e2 = tok.find('=');
                if (e2 == std::string::npos) { ok = false; break; }
                const std::string key = tok.substr(0, e2), val = tok.substr(e2 + 1);
                float x[3] = {0, 0, 0};
                if (key == "only") { l.only = val; ok = version_name(val); }
                else if (key == "lit") { ok = floats(val, x, 1, 0.0f, 1.0f); l.win_lit = x[0]; l.has |= LightLine::kWinLit; }
                else if (key == "level") { ok = floats(val, x, 1, 0.0f, 8.0f); l.win_level = x[0]; l.has |= LightLine::kWinLevel; }
                else if (key == "seed") { ok = floats(val, x, 1, 0.0f, 65535.0f) && x[0] == std::floor(x[0]); l.win_seed = int(x[0]); l.has |= LightLine::kWinSeed; }
                else if (key == "grid") {
                    ok = floats(val, x, 2, 1.0f, 32.0f) && x[0] == std::floor(x[0]) && x[1] == std::floor(x[1]);
                    l.win_grid[0] = int(x[0]); l.win_grid[1] = int(x[1]); l.has |= LightLine::kWinGrid;
                } else if (key == "light") {   // nightlights6: the heads' light
                    ok = val == "globe" || val == "beam";
                    l.lamp_light = val == "beam" ? 1 : 0;
                } else if (key == "lamps") {   // painted: the heads' lamps painted on the faces too
                    ok = val == "painted" || val == "pieces";
                    l.lamp_painted = val == "painted";
                } else if (key == "aim") {     // nightlights6: the heads' lamps' aim
                    ok = val == "down" || val == "up" || val == "manual";
                    l.lamp_aim = val == "up" ? 1 : val == "manual" ? 2 : 0;
                } else if (key == "lampcolour" || key == "lampcolor") {
                    if (colour_preset(val, l.lamp_colour)) l.lamp_colour_name = val;
                    else ok = floats(val, l.lamp_colour, 3, 0.0f, kMaxColour);
                    l.has |= LightLine::kLampColour;
                } else if (key == "rects" || key == "signs" || key == "nowin" || key == "heads") {   // nightlights6: u0,v0,u1,v1;... in the UV square
                    std::vector<std::uint8_t> nowin_shapes;
                    auto& list = key == "rects" ? l.win_rects : key == "signs" ? l.win_signs : key == "heads" ? l.lamp_heads : l.not_windows;
                    auto& shapes = key == "rects" ? l.win_rect_shapes : key == "signs" ? l.win_sign_shapes : key == "heads" ? l.lamp_head_shapes : nowin_shapes;
                    list.clear();
                    shapes.clear();
                    bool any_shape = false;
                    std::size_t at = 0;
                    while (ok && at <= val.size()) {
                        const std::size_t semi = val.find(';', at);
                        std::string one = val.substr(at, semi == std::string::npos ? std::string::npos : semi - at);
                        // (a run: *NxM@du,dv after the rectangle and its shape)
                        int nx = 1, ny = 1;
                        float step[2] = {0, 0};
                        if (const std::size_t star = one.find('*'); star != std::string::npos) {
                            const std::string run = one.substr(star + 1);
                            one = one.substr(0, star);
                            const std::size_t xx = run.find('x'), atp = run.find('@');
                            ok = xx != std::string::npos && atp != std::string::npos && atp > xx;
                            if (ok) {
                                nx = std::atoi(run.substr(0, xx).c_str());
                                ny = std::atoi(run.substr(xx + 1, atp - xx - 1).c_str());
                                ok = nx >= 1 && ny >= 1 && nx <= kMaxWinRects && ny <= kMaxWinRects && floats(run.substr(atp + 1), step, 2, -1.0f, 1.0f);
                            }
                        }
                        std::uint8_t shape = kRectShape;
                        if (const std::size_t colon = one.find(':'); ok && colon != std::string::npos) {
                            const std::string sh = one.substr(colon + 1);
                            one = one.substr(0, colon);
                            shape = sh == "e" ? std::uint8_t(kEllipseShape) : sh == "a" ? std::uint8_t(kArchShape) : sh == "r" ? std::uint8_t(kRectShape) : std::uint8_t(255);
                            ok = shape != 255;
                        }
                        float q[4];
                        ok = ok && floats(one, q, 4, 0.0f, 1.0f) && q[2] > q[0] && q[3] > q[1] &&
                             std::size_t(list.size()) + std::size_t(nx) * std::size_t(ny) <= std::size_t(kMaxWinRects);
                        for (int j = 0; ok && j < ny; ++j)
                            for (int i = 0; ok && i < nx; ++i) {
                                const float du = step[0] * float(i), dv = step[1] * float(j);
                                const std::array<float, 4> r = {q[0] + du, q[1] + dv, q[2] + du, q[3] + dv};
                                ok = r[0] >= -1e-4f && r[1] >= -1e-4f && r[2] <= 1.0001f && r[3] <= 1.0001f;
                                if (ok) {
                                    list.push_back({std::clamp(r[0], 0.0f, 1.0f), std::clamp(r[1], 0.0f, 1.0f), std::clamp(r[2], 0.0f, 1.0f),
                                                    std::clamp(r[3], 0.0f, 1.0f)});
                                    shapes.push_back(shape);
                                    any_shape = any_shape || shape != kRectShape;
                                }
                            }
                        if (semi == std::string::npos) break;
                        at = semi + 1;
                    }
                    if (!any_shape) shapes.clear();
                    if (val == "none") { ok = true; list.clear(); shapes.clear(); }   // (an explicit none: a lower layer's cleared)
                    if (ok) l.has |= key == "rects" ? LightLine::kWinRects : key == "signs" ? LightLine::kWinSigns : key == "heads" ? LightLine::kLampHeads : LightLine::kNotWindows;
                } else if (key == "night_alpha") {   // nightlights6: "opaque", or its alpha x this
                    if (val == "opaque") l.night_alpha = 0.0f;
                    else {
                        ok = floats(val, x, 1, 0.05f, 8.0f);
                        l.night_alpha = x[0];
                    }
                    if (ok) l.has |= LightLine::kNightAlpha;
                } else if (key == "sign_level") {
                    ok = floats(val, x, 1, 0.0f, 8.0f);
                    l.sign_level = x[0];
                    l.has |= LightLine::kSignLevel;
                } else if (key == "tint") {
                    int t = -1;
                    for (int k = 0; k < 4; ++k) if (val == win_tint_name(k)) t = k;
                    if (t < 0) { ok = floats(val, l.win_rgb, 3, 0.0f, kMaxColour); t = 4; }
                    l.win_tint = t;
                    l.has |= LightLine::kWinTint;
                } else ok = false;
            }
            if (!ok) { bad("bad value '" + tok + "'"); continue; }
            // ("default", nightlights6: the kind the region's table gives it, the line setting only its looks)
            if (l.texture.empty() || l.texture.size() > 64 || (l.fixture != "none" && l.fixture != "default" && fixture_suffix(l.fixture) < 0)) { bad("unknown texture kind"); continue; }
            if (l.texture.back() == '*' && l.fixture != "neon") { bad("a family (prefix*) is neon only"); continue; }
            if (++textures > kMaxTextureLines) {
                if (!capped[5]) out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxTextureLines) + " texture lines: the rest left out");
                capped[5] = true;
                keep(raw);
                continue;
            }
            take(l);
            continue;
        }
        if (op == "cells") {   // cells NAME block=x,y,z face=N at=c,r size=w,h bits=HEX
            l.op = LightLine::kCells;
            std::istringstream r(line.substr(5));
            r >> l.texture;
            bool ok = !l.texture.empty() && l.texture.size() <= 64, have[5] = {false, false, false, false, false};
            std::string tok, hex;
            while (ok && r >> tok) {
                const std::size_t e2 = tok.find('=');
                if (e2 == std::string::npos) { ok = false; break; }
                const std::string key = tok.substr(0, e2), val = tok.substr(e2 + 1);
                float x[3] = {0, 0, 0};
                const auto whole = [&](int n2) { for (int k = 0; k < n2; ++k) if (x[k] != std::floor(x[k])) return false; return true; };
                if (key == "only") { l.only = val; ok = version_name(val); }
                else if (key == "block") { ok = floats(val, x, 3, -4000.0f, 4000.0f) && whole(3); for (int k = 0; k < 3; ++k) l.cell_block[k] = int(x[k]); have[0] = true; }
                else if (key == "face") {
                    const std::string faces = "NESW";
                    ok = val.size() == 1 && faces.find(val[0]) != std::string::npos;
                    if (ok) l.cell_face = int(faces.find(val[0]));
                    have[1] = true;
                } else if (key == "at") { ok = floats(val, x, 2, -100000.0f, 100000.0f) && whole(2); l.cell_at[0] = int(x[0]); l.cell_at[1] = int(x[1]); have[2] = true; }
                else if (key == "size") {
                    ok = floats(val, x, 2, 1.0f, float(kMaxCellSide)) && whole(2);
                    l.cell_size[0] = int(x[0]); l.cell_size[1] = int(x[1]);
                    have[3] = true;
                } else if (key == "bits") { hex = val; have[4] = true; }
                else ok = false;
            }
            if (ok && have[0] && have[1] && have[2] && have[3] && have[4]) {   // 2 bits a cell, 4 cells a byte, as hex
                const std::size_t cells = std::size_t(l.cell_size[0]) * std::size_t(l.cell_size[1]);
                ok = hex.size() == 2 * ((cells + 3) / 4);
                l.cells.assign(cells, 0);
                for (std::size_t k = 0; ok && k < cells; ++k) {
                    const char hc[3] = {hex[2 * (k / 4)], hex[2 * (k / 4) + 1], 0};
                    char* end = nullptr;
                    const long byte = std::strtol(hc, &end, 16);
                    ok = end == hc + 2;
                    const int v = int(byte >> (2 * (k % 4))) & 3;
                    ok = ok && v != 3;
                    l.cells[k] = std::uint8_t(v);
                }
            } else {
                ok = false;
            }
            if (!ok) { bad("a cells line needs block=, face=N|E|S|W, at=, size= (1-64) and bits= (2 bits a cell)"); continue; }
            if (++cell_lines > kMaxCellLines) {
                if (!capped[6]) out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxCellLines) + " cells lines: the rest left out");
                capped[6] = true;
                keep(raw);
                continue;
            }
            take(l);
            continue;
        }
        if (op == "generated") {   // nightlights6: generated off | generated lamps,floods,halos off [only=V1]
            l.op = LightLine::kGenerated;
            std::string a, b2, tok;
            w >> a;
            bool ok = !a.empty();
            if (ok && a != "off") {
                w >> b2;
                ok = b2 == "off";
                std::size_t at = 0;
                while (ok && at <= a.size()) {
                    const std::size_t cm = a.find(',', at);
                    const std::string k = a.substr(at, cm == std::string::npos ? std::string::npos : cm - at);
                    if (k == "lamps") l.gen_off |= LightLine::kGenLamps;
                    else if (k == "floods") l.gen_off |= LightLine::kGenFloods;
                    else if (k == "halos") l.gen_off |= LightLine::kGenHalos;
                    else ok = false;
                    if (cm == std::string::npos) break;
                    at = cm + 1;
                }
            } else l.gen_off = LightLine::kGenAll;
            while (ok && w >> tok) {
                if (tok.rfind("only=", 0) == 0) { l.only = tok.substr(5); ok = version_name(l.only); }
                else ok = false;
            }
            if (!ok) { bad("generated takes off, or lamps / floods / halos (a list) then off"); continue; }
            if (++generated > kMaxGlobalLines) {   // (Fable's review: a few a file; more change nothing)
                if (!full_global) out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxGlobalLines) + " generated / farglow lines: the rest left out");
                full_global = true;
                keep(raw);
                continue;
            }
            take(l);
            continue;
        }
        if (op == "farglow") {   // farglow near=N far=F pools=P (nightlights5: the distant lamps' look for this place)
            l.op = LightLine::kFarGlow;
            bool ok = true;
            std::string tok;
            while (ok && w >> tok) {
                const std::size_t e2 = tok.find('=');
                if (e2 == std::string::npos) { ok = false; break; }
                const std::string key = tok.substr(0, e2), val = tok.substr(e2 + 1);
                float x = 0;
                if (key == "only") { l.only = val; ok = version_name(val); continue; }
                ok = floats(val, &x, 1, 0.0f, 1.0f);
                if (key == "near") l.far_near = x;
                else if (key == "far") l.far_far = x;
                else if (key == "pools") l.far_pools = x;
                else ok = false;
            }
            if (!ok) { bad("farglow takes near=, far=, pools= (0..1)"); continue; }
            if (++farglows > kMaxGlobalLines) {
                if (!full_global) out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxGlobalLines) + " generated / farglow lines: the rest left out");
                full_global = true;
                keep(raw);
                continue;
            }
            take(l);
            continue;
        }
        if (op == "add") l.op = LightLine::kAdd;
        else if (op == "change") l.op = LightLine::kChange;
        else if (op == "remove") l.op = LightLine::kRemove;
        else { bad("unknown"); continue; }
        std::string kind;
        w >> kind;
        int k = -1;
        for (int i = 0; i < 5; ++i)
            if (kind == kKinds[i]) k = i;
        if (k < 0) { bad("unknown kind"); continue; }
        l.kind = LightLine::Kind(k);
        if (l.op != LightLine::kAdd && (l.kind == LightLine::kStrip || l.kind == LightLine::kRect)) { bad("strips and rects are only added"); continue; }
        bool ok = true;
        std::string tok;
        bool at = false;
        while (ok && w >> tok) {
            if (tok.compare(0, 7, "label=\"") == 0) {   // label="text with spaces"
                std::string text = tok.substr(7);
                while (text.empty() || text.back() != '"') {
                    std::string more;
                    if (!(w >> more)) { ok = false; break; }
                    text += " " + more;
                }
                if (!ok) break;
                text.pop_back();
                l.label = text.substr(0, kMaxLabel);   // (Fable: cut at 64 characters)
                continue;
            }
            if (tok[0] == '@') {
                ok = floats(tok.substr(1), l.at, 3);
                at = true;
                continue;
            }
            const std::size_t eq = tok.find('=');
            if (eq == std::string::npos) { ok = false; break; }
            const std::string key = tok.substr(0, eq), val = tok.substr(eq + 1);
            const auto vec = [&](float* d, unsigned bit, bool norm) {
                ok = floats(val, d, 3) && (!norm || unit(d));
                l.has |= bit;
            };
            if (key == "pos" || key == "c") vec(l.pos, LightLine::kPos, false);   // (positions within kMaxCoord: floats' default)
            else if (key == "a") vec(l.a, LightLine::kA, false);
            else if (key == "b") vec(l.b, LightLine::kB, false);
            else if (key == "u") { ok = floats(val, l.u, 3, -kMaxExtent, kMaxExtent); l.has |= LightLine::kU; }
            else if (key == "v") { ok = floats(val, l.v, 3, -kMaxExtent, kMaxExtent); l.has |= LightLine::kV; }
            else if (key == "dir" || key == "aim") vec(l.dir, LightLine::kDir, true);
            else if (key == "face") vec(l.face, LightLine::kFace, true);
            else if (key == "along") vec(l.along, LightLine::kAlong, true);
            else if (key == "lens") {
                ok = floats(val, l.lens, 2, 0.0f, 20.0f);
                l.has |= LightLine::kLens;
            }
            else if (key == "colour" || key == "color") {
                if (colour_preset(val, l.colour)) l.colour_name = val;
                else ok = floats(val, l.colour, 3, 0.0f, kMaxColour);
                l.has |= LightLine::kColour;
            } else if (key == "cone") {
                ok = floats(val, l.cone, 2, 0.0f, 89.0f) && l.cone[1] > l.cone[0];
                l.has |= LightLine::kCone;
            } else if (key == "only") {
                l.only = val;
                ok = version_name(val);
            }
            else if (key == "label") l.label = val.substr(0, kMaxLabel);
            else {
                float x = 0;
                // (each bounded: a lamp up to 500 m over its ground, gains and scales to 16, sizes in tens of metres)
                const auto num = [&](float lo, float hi, bool positive) { ok = floats(val, &x, 1, lo, hi) && (!positive || x > 0); };
                if (key == "height") { num(0, 500, true); l.height = x; l.has |= LightLine::kHeight; }
                else if (key == "gain") { num(0, 16, false); l.gain = x; l.has |= LightLine::kGain; }
                else if (key == "scale") { num(0, 16, true); l.scale = x; l.has |= LightLine::kScale; }
                else if (key == "size") { num(0, 200, true); l.size = x; l.has |= LightLine::kSize; }
                else if (key == "half") { num(0, 50, true); l.half = x; l.has |= LightLine::kHalf; }
                else if (key == "range") { num(0, 100, true); l.range = x; l.has |= LightLine::kRange; }
                else ok = false;
            }
        }
        if (!ok) { bad("bad value '" + tok + "'"); continue; }
        if (l.op != LightLine::kAdd && !at) { bad("no @position"); continue; }
        if (l.op == LightLine::kAdd) {
            const unsigned need = l.kind == LightLine::kStrip ? (LightLine::kA | LightLine::kB)
                                  : l.kind == LightLine::kRect ? (LightLine::kPos | LightLine::kU | LightLine::kV)
                                  : l.kind == LightLine::kFlood ? (LightLine::kPos | LightLine::kDir)
                                                                : unsigned(LightLine::kPos);
            if ((l.has & need) != need) { bad("missing a position or an aim"); continue; }
        }
        if (++per_kind[int(l.kind)] > kMaxLinesPerKind) {   // (a mod's file is not trusted: the rest of a kind left out)
            if (!capped[int(l.kind)])
                out.errors.push_back("line " + std::to_string(n) + ": more than " + std::to_string(kMaxLinesPerKind) + " " + kind_name(l.kind) +
                                     " lines: the rest left out");
            capped[int(l.kind)] = true;
            keep(raw);
            continue;
        }
        take(l);
    }
    if (errors > kMaxErrors) out.errors.push_back("and " + std::to_string(errors - kMaxErrors) + " more lines not understood");
    return !out.lines.empty() || !out.errors.empty() || text.find("b3lights") != std::string::npos;
}

namespace {
// nightlights6: a list of rectangles as the file writes it -- runs of equal rectangles a constant step apart across, and
// of such runs a constant step apart down, as one entry each (*NxM@du,dv), each with its shape (:e / :a)
std::string rects_text(const std::vector<std::array<float, 4>>& r, const std::vector<std::uint8_t>& shapes) {
    const auto shape_of = [&](std::size_t k) { return k < shapes.size() ? shapes[k] : std::uint8_t(kRectShape); };
    const auto q = [](float v) {   // (the file's 4 decimals, rounded as %.4f prints them)
        char b[32];
        std::snprintf(b, sizeof b, "%.4f", double(v));
        return std::lround(std::atof(b) * 10000.0);
    };
    // (sizes and steps on the values as written -- 4 decimals each -- so a file read back writes the same runs)
    const auto same_size = [&](std::size_t a, std::size_t b) {
        return q(r[a][2]) - q(r[a][0]) == q(r[b][2]) - q(r[b][0]) && q(r[a][3]) - q(r[a][1]) == q(r[b][3]) - q(r[b][1]) && shape_of(a) == shape_of(b);
    };
    std::string s;
    std::size_t k = 0;
    while (k < r.size()) {
        // across: the next ones on the same row, the same size and shape, the same step
        std::size_t nx = 1;
        long du = 0;
        if (k + 1 < r.size() && same_size(k, k + 1) && q(r[k + 1][1]) == q(r[k][1]) && q(r[k + 1][0]) > q(r[k][0])) {
            du = q(r[k + 1][0]) - q(r[k][0]);
            nx = 2;
            while (k + nx < r.size() && same_size(k, k + nx) && q(r[k + nx][1]) == q(r[k][1]) && q(r[k + nx][0]) - q(r[k + nx - 1][0]) == du) ++nx;
        }
        // down: whole rows like this one, the same step apart
        std::size_t ny = 1;
        long dv = 0;
        const auto row_like = [&](std::size_t at, long off) {   // (the row at `at` is this one moved down by off)
            if (at + nx > r.size()) return false;
            for (std::size_t i = 0; i < nx; ++i)
                if (!same_size(k, at + i) || q(r[at + i][0]) != q(r[k + i][0]) || q(r[at + i][1]) != q(r[k + i][1]) + off) return false;
            return true;
        };
        if (k + nx < r.size() && q(r[k + nx][1]) > q(r[k][1]) && row_like(k + nx, q(r[k + nx][1]) - q(r[k][1]))) {
            dv = q(r[k + nx][1]) - q(r[k][1]);
            ny = 2;
            while (row_like(k + nx * ny, dv * long(ny))) ++ny;
        }
        char b[160];
        std::snprintf(b, sizeof b, "%s%.4f,%.4f,%.4f,%.4f", s.empty() ? "" : ";", double(r[k][0]), double(r[k][1]), double(r[k][2]), double(r[k][3]));
        s += b;
        if (shape_of(k) == kEllipseShape) s += ":e";
        if (shape_of(k) == kArchShape) s += ":a";
        if (nx > 1 || ny > 1) {
            std::snprintf(b, sizeof b, "*%zux%zu@%.4f,%.4f", nx, ny, double(du) / 10000.0, double(dv) / 10000.0);
            s += b;
        }
        k += nx * ny;
    }
    return s;
}
}  // namespace

std::string write_lights(const LightsFile& f) {
    std::string s = "# b3lights " + std::to_string(f.version) + "\n";
    for (const LightLine& l : f.lines) {
        if (l.op == LightLine::kTexture) {
            s += "texture " + l.texture + " = " + l.fixture;
            if (l.has & LightLine::kWinLit) s += " lit=" + f1(l.win_lit, "%.3f");
            if (l.has & LightLine::kWinTint) s += std::string(" tint=") + (l.win_tint < 4 ? std::string(win_tint_name(l.win_tint)) : f3(l.win_rgb, "%.3f,%.3f,%.3f"));
            if (l.has & LightLine::kWinLevel) s += " level=" + f1(l.win_level, "%.3f");
            if (l.has & LightLine::kWinSeed) s += " seed=" + std::to_string(l.win_seed);
            if (l.has & LightLine::kWinGrid) s += " grid=" + std::to_string(l.win_grid[0]) + "," + std::to_string(l.win_grid[1]);
            // (an emptied list written as none: read back, it clears a lower layer's -- Fable's review)
            if (l.has & LightLine::kWinRects) s += " rects=" + (l.win_rects.empty() ? std::string("none") : rects_text(l.win_rects, l.win_rect_shapes));
            if (l.has & LightLine::kWinSigns) s += " signs=" + (l.win_signs.empty() ? std::string("none") : rects_text(l.win_signs, l.win_sign_shapes));
            if (l.has & LightLine::kNotWindows) s += " nowin=" + (l.not_windows.empty() ? std::string("none") : rects_text(l.not_windows, {}));
            if (l.has & LightLine::kSignLevel) s += " sign_level=" + f1(l.sign_level, "%.3f");
            if (l.has & LightLine::kNightAlpha) s += l.night_alpha <= 0.0f ? std::string(" night_alpha=opaque") : " night_alpha=" + f1(l.night_alpha, "%.3f");
            if (l.has & LightLine::kLampHeads) {
                s += " heads=" + (l.lamp_heads.empty() ? std::string("none") : rects_text(l.lamp_heads, l.lamp_head_shapes));
                if (l.lamp_light == 1) s += " light=beam";
                if (l.lamp_aim == 1) s += " aim=up";
                else if (l.lamp_aim == 2) s += " aim=manual";
                if (l.lamp_painted) s += " lamps=painted";
            }
            if (l.has & LightLine::kLampColour)
                s += " lampcolour=" + (l.lamp_colour_name.empty() ? f3(l.lamp_colour, "%.3f,%.3f,%.3f") : l.lamp_colour_name);
            s += (l.only.empty() ? "" : " only=" + l.only) + std::string("\n");
            continue;
        }
        if (l.op == LightLine::kGenerated) {
            if (l.gen_off == LightLine::kGenAll) s += "generated off";
            else {
                std::string k;
                if (l.gen_off & LightLine::kGenLamps) k += "lamps";
                if (l.gen_off & LightLine::kGenFloods) k += std::string(k.empty() ? "" : ",") + "floods";
                if (l.gen_off & LightLine::kGenHalos) k += std::string(k.empty() ? "" : ",") + "halos";
                s += "generated " + k + " off";
            }
            s += (l.only.empty() ? "" : " only=" + l.only) + std::string("\n");
            continue;
        }
        if (l.op == LightLine::kFarGlow) {
            s += "farglow";
            if (l.far_near >= 0) s += " near=" + f1(l.far_near, "%.3f");
            if (l.far_far >= 0) s += " far=" + f1(l.far_far, "%.3f");
            if (l.far_pools >= 0) s += " pools=" + f1(l.far_pools, "%.3f");
            s += (l.only.empty() ? "" : " only=" + l.only) + std::string("\n");
            continue;
        }
        if (l.op == LightLine::kCells) {
            static const char kFaces[] = "NESW";
            s += "cells " + l.texture + " block=" + std::to_string(l.cell_block[0]) + "," + std::to_string(l.cell_block[1]) + "," +
                 std::to_string(l.cell_block[2]) + " face=" + kFaces[l.cell_face & 3] + " at=" + std::to_string(l.cell_at[0]) + "," +
                 std::to_string(l.cell_at[1]) + " size=" + std::to_string(l.cell_size[0]) + "," + std::to_string(l.cell_size[1]) + " bits=";
            for (std::size_t k = 0; k < l.cells.size(); k += 4) {
                int byte = 0;
                for (std::size_t q = 0; q < 4 && k + q < l.cells.size(); ++q) byte |= (l.cells[k + q] & 3) << (2 * q);
                char hx[3];
                std::snprintf(hx, sizeof hx, "%02x", byte);
                s += hx;
            }
            s += (l.only.empty() ? "" : " only=" + l.only) + std::string("\n");
            continue;
        }
        s += l.op == LightLine::kAdd ? "add " : l.op == LightLine::kChange ? "change " : "remove ";
        s += kind_name(l.kind);
        if (l.op != LightLine::kAdd) s += " @" + f3(l.at, "%.2f,%.2f,%.2f");
        const auto put = [&](unsigned bit, const std::string& text) { if (l.has & bit) s += " " + text; };
        put(LightLine::kPos, std::string(l.kind == LightLine::kRect ? "c=" : "pos=") + f3(l.pos, "%.2f,%.2f,%.2f"));
        put(LightLine::kA, "a=" + f3(l.a, "%.2f,%.2f,%.2f"));
        put(LightLine::kB, "b=" + f3(l.b, "%.2f,%.2f,%.2f"));
        put(LightLine::kU, "u=" + f3(l.u, "%.3f,%.3f,%.3f"));
        put(LightLine::kV, "v=" + f3(l.v, "%.3f,%.3f,%.3f"));
        put(LightLine::kFace, "face=" + f3(l.face, "%.4f,%.4f,%.4f"));
        put(LightLine::kDir, std::string(l.kind == LightLine::kFlood ? "aim=" : "dir=") + f3(l.dir, "%.4f,%.4f,%.4f"));
        put(LightLine::kLens, "lens=" + f1(l.lens[0], "%.2f") + "," + f1(l.lens[1], "%.2f"));
        put(LightLine::kAlong, "along=" + f3(l.along, "%.4f,%.4f,%.4f"));
        put(LightLine::kHeight, "height=" + f1(l.height, "%.2f"));
        put(LightLine::kSize, "size=" + f1(l.size, "%.2f"));
        put(LightLine::kHalf, "half=" + f1(l.half, "%.2f"));
        put(LightLine::kRange, "range=" + f1(l.range, "%.2f"));
        put(LightLine::kCone, "cone=" + f1(l.cone[0], "%.1f") + "," + f1(l.cone[1], "%.1f"));
        put(LightLine::kColour, "colour=" + (l.colour_name.empty() ? f3(l.colour, "%.3f,%.3f,%.3f") : l.colour_name));
        put(LightLine::kGain, "gain=" + f1(l.gain, "%.3f"));
        put(LightLine::kScale, "scale=" + f1(l.scale, "%.3f"));
        if (!l.label.empty()) {   // (quoted when it has a space; a '"' or '#' in it would not read back: left out)
            std::string t;
            for (char ch : l.label)
                if (ch != '"' && ch != '#' && ch != '\n' && ch != '\r') t += ch;
            s += t.find(' ') != std::string::npos ? " label=\"" + t + "\"" : " label=" + t;
        }
        if (!l.only.empty()) s += " only=" + l.only;
        s += "\n";
    }
    // (the lines it did not understand and the comments, as they were: a save keeps them)
    if (!f.kept.empty()) {
        s += "# -- kept as written (comments, and lines this version did not take in) --\n";
        for (const std::string& k2 : f.kept)
            if (k2 != "# -- kept as written (comments, and lines this version did not take in) --") s += k2 + "\n";
    }
    return s;
}

std::string place_file(const std::string& route) {
    std::string r = route;
    while (!r.empty() && (r.back() == '/' || r.back() == '\\')) r.pop_back();
    const std::size_t a = r.find_last_of("/\\");
    if (a == std::string::npos) return {};
    std::string name = r.substr(a + 1);
    const std::size_t v = name.rfind("_V");
    if (v != std::string::npos && v + 2 < name.size() && std::isdigit(static_cast<unsigned char>(name[v + 2]))) name.erase(v);
    const std::string parent = r.substr(0, a);
    const std::size_t b = parent.find_last_of("/\\");
    const std::string region = b == std::string::npos ? parent : parent.substr(b + 1);
    if (region.empty() || name.empty()) return {};
    return region + "/" + name + ".lights";
}

std::string route_version(const std::string& route) {
    std::string r = route;
    while (!r.empty() && (r.back() == '/' || r.back() == '\\')) r.pop_back();
    const std::size_t v = r.rfind("_V");
    const std::size_t sep = r.find_last_of("/\\");
    if (v == std::string::npos || (sep != std::string::npos && v < sep) || v + 2 >= r.size()) return {};
    return r.substr(v + 1);
}

std::string line_text(const LightLine& l) {
    LightsFile one;
    one.lines.push_back(l);
    std::string t = write_lights(one);
    const std::size_t nl = t.find('\n');   // (past the header line)
    t = nl == std::string::npos ? std::string() : t.substr(nl + 1);
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    return t;
}

namespace {
const char* merge_kind(LightLine::Kind k) {
    return k == LightLine::kLamp ? "lamp" : k == LightLine::kFlood ? "flood" : k == LightLine::kGlow ? "glow" : k == LightLine::kStrip ? "strip" : "rect";
}
// what a line is about, and its place when lights are matched by place (has_place)
std::string merge_key(const LightLine& l, bool& has_place, float p[3]) {
    has_place = false;
    switch (l.op) {
    case LightLine::kAdd:
        has_place = true;
        for (int k = 0; k < 3; ++k) p[k] = l.kind == LightLine::kStrip ? 0.5f * (l.a[k] + l.b[k]) : l.pos[k];
        return std::string("add ") + merge_kind(l.kind) + " " + l.only;
    case LightLine::kChange:
    case LightLine::kRemove:
        has_place = true;
        for (int k = 0; k < 3; ++k) p[k] = l.at[k];
        return std::string("found ") + merge_kind(l.kind) + " " + l.only;
    case LightLine::kTexture: return "texture " + l.texture + " " + l.only;
    case LightLine::kCells: {
        const std::string t = line_text(l);
        const std::size_t sz = t.find(" size=");
        return "cells " + (sz == std::string::npos ? t : t.substr(0, sz)) + " " + l.only;
    }
    case LightLine::kFarGlow: return "farglow " + l.only;
    }
    return line_text(l);
}
}  // namespace

LightsMerge merge_lights(const LightsFile& mine, const LightsFile& theirs) {
    LightsMerge m;
    m.merged = mine;
    struct Key { std::string key; bool place; float p[3]; };
    std::vector<Key> keys;
    for (const LightLine& l : m.merged.lines) {
        Key k;
        k.key = merge_key(l, k.place, k.p);
        keys.push_back(k);
    }
    for (const LightLine& t : theirs.lines) {
        Key tk;
        tk.key = merge_key(t, tk.place, tk.p);
        std::size_t hit = keys.size();
        for (std::size_t i = 0; i < keys.size() && hit == keys.size(); ++i) {
            if (keys[i].key != tk.key) continue;
            if (!tk.place) { hit = i; break; }
            const float dx = keys[i].p[0] - tk.p[0], dy = keys[i].p[1] - tk.p[1], dz = keys[i].p[2] - tk.p[2];
            if (dx * dx + dy * dy + dz * dz <= kMatchRadius * kMatchRadius) hit = i;
        }
        if (hit == keys.size()) {   // theirs alone
            m.merged.lines.push_back(t);
            keys.push_back(tk);
            ++m.added;
            continue;
        }
        const std::string a = line_text(m.merged.lines[hit]), b = line_text(t);
        if (a == b) { ++m.same; continue; }
        LightsMerge::Conflict c;
        c.line = hit;
        c.mine = m.merged.lines[hit];
        c.theirs = t;
        c.what = tk.key.substr(0, tk.key.find_last_not_of(' ') + 1);
        if (tk.place) {
            char b2[64];
            std::snprintf(b2, sizeof b2, " @%.1f,%.1f,%.1f", double(tk.p[0]), double(tk.p[1]), double(tk.p[2]));
            c.what += b2;
        }
        m.conflicts.push_back(c);
    }
    return m;
}

void merge_pick(LightsMerge& m, std::size_t conflict, bool theirs) {
    if (conflict >= m.conflicts.size()) return;
    LightsMerge::Conflict& c = m.conflicts[conflict];
    c.theirs_taken = theirs;
    if (c.line < m.merged.lines.size()) m.merged.lines[c.line] = theirs ? c.theirs : c.mine;
}

}  // namespace b3night
