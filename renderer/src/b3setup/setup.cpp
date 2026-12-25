// setup.cpp -- see setup.h
#include "setup.h"

#include "b3asset/discfs.h"
#include "b3asset/enviro.h"
#include "b3asset/gs_memory.h"
#include "b3asset/png.h"
#include "b3launcher/spawn.h"
#include "b3launcher/update_net.h"
#include "b3port/fileio.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <thread>

#ifdef _WIN32
// spawn.cpp's two helpers, which live in the launcher's core.cpp (its other needs, saves and music, stay out of this program)
namespace b3launcher {
std::string utf8_of(const std::filesystem::path& p) { return b3io::u8string(p); }
std::string windows_command_line(const std::vector<std::string>& argv) {   // as CommandLineToArgvW reads it back
    std::string out;
    for (std::size_t k = 0; k < argv.size(); ++k) {
        const std::string& a = argv[k];
        if (k) out += ' ';
        if (!a.empty() && a.find_first_of(" \t\n\v\"") == std::string::npos) { out += a; continue; }
        out += '"';
        std::size_t slashes = 0;
        for (const char c : a) {
            if (c == '\\') { ++slashes; continue; }
            out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
            slashes = 0;
            out += c;
        }
        out.append(slashes * 2, '\\');
        out += '"';
    }
    return out;
}
}  // namespace b3launcher
#endif

namespace b3setup {
namespace {

constexpr const char* kAgent = "burnout3-rtx";
constexpr const char* kState = "burnout3-rtx.txt";
struct Closer { void operator()(std::FILE* f) const { if (f) std::fclose(f); } };
using Handle = std::unique_ptr<std::FILE, Closer>;

bool seek(std::FILE* f, std::uint64_t at) {
#ifdef _WIN32
    return _fseeki64(f, std::int64_t(at), SEEK_SET) == 0;
#else
    return fseeko(f, off_t(at), SEEK_SET) == 0;
#endif
}
std::uint32_t le32(const unsigned char* p) { return p[0] | p[1] << 8 | p[2] << 16 | std::uint32_t(p[3]) << 24; }
std::uint32_t le16(const unsigned char* p) { return std::uint32_t(p[0] | p[1] << 8); }

struct Sha256 {   // piece by piece (src/native/sha256.h takes a whole buffer; ours are files of 2 GB)
    std::uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    unsigned char buf[64];
    std::size_t have = 0;
    std::uint64_t total = 0;
    static std::uint32_t r(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const unsigned char* p) {
        static constexpr std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64], v[8];
        for (int i = 0; i < 16; ++i) w[i] = std::uint32_t(p[4 * i]) << 24 | std::uint32_t(p[4 * i + 1]) << 16 | std::uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] + (r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ (w[i - 2] >> 10));
        std::memcpy(v, h, sizeof v);
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t a = v[7] + (r(v[4], 6) ^ r(v[4], 11) ^ r(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const std::uint32_t b = (r(v[0], 2) ^ r(v[0], 13) ^ r(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            for (int j = 7; j > 0; --j) v[j] = v[j - 1];
            v[4] += a;
            v[0] = a + b;
        }
        for (int i = 0; i < 8; ++i) h[i] += v[i];
    }
    void add(const unsigned char* p, std::size_t n) {
        total += n;
        while (n) {
            if (!have && n >= 64) { block(p); p += 64; n -= 64; continue; }
            const std::size_t k = std::min(n, 64 - have);
            std::memcpy(buf + have, p, k);
            have += k; p += k; n -= k;
            if (have == 64) { block(buf); have = 0; }
        }
    }
    std::string hex() {
        const std::uint64_t bits = total * 8;
        const unsigned char one = 0x80, zero = 0;
        add(&one, 1);
        while (have != 56) add(&zero, 1);
        unsigned char l[8];
        for (int i = 0; i < 8; ++i) l[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        add(l, 8);
        char s[65];
        for (int i = 0; i < 8; ++i) std::snprintf(s + 8 * i, 9, "%08x", h[i]);
        return s;
    }
};

// a name from a zip file as a path below the folder; empty: refused
fs::path safe(std::string n) {
    std::replace(n.begin(), n.end(), '\\', '/');
    if (n.empty() || n[0] == '/' || n.find(':') != std::string::npos || n.find('\0') != std::string::npos) return {};
    fs::path out;
    std::stringstream s(n);
    for (std::string c; std::getline(s, c, '/');) {
        if (c.empty() || c == ".") continue;
        if (c == "..") return {};
        out /= b3io::u8path(c);
    }
    return out;
}

std::string beside(const std::string& list, const std::string& url) {
    if (url.find("://") != std::string::npos) return url;
    const std::size_t s = list.find_last_of("/\\");
    return s == std::string::npos ? url : list.substr(0, s + 1) + url;
}
// an address to download from: https, or (tests) a server on this PC itself
bool https(const std::string& s) { return s.rfind("https://", 0) == 0 || b3launcher::update::loopback_http_url(s); }

// a file's address in full, redirects followed (https only: GitHub sends a release's file on to its storage)
b3launcher::update::Response get(std::string url, std::uint64_t from, const b3launcher::update::StreamWrite& w, const std::atomic<bool>* cancel) {
    b3launcher::update::Response r;
    for (int hop = 0; hop < 6; ++hop) {
        r = b3launcher::update::https_stream(url, kAgent, from, w, cancel, true);
        if (!r.ok || r.status < 300 || r.status > 399 || r.location.empty()) return r;
        if (!https(r.location)) { r.ok = false; r.error = "the server sent us to an address that is not secure"; return r; }
        url = r.location;
    }
    r.ok = false;
    r.error = "too many redirects";
    return r;
}

std::string gb(std::uint64_t b) {
    char s[32];
    if (b >= 1000000000ull) std::snprintf(s, sizeof s, "%.1f GB", double(b) / 1e9);
    else std::snprintf(s, sizeof s, "%.0f MB", std::max(1.0, double(b) / 1e6));
    return s;
}

const char* title(const std::string& part) {
    static const std::map<std::string, const char*> t = {{"game", "the game program"}, {"runtime", "Remix Plus"}, {"renderer", "the path traced renderer"},
        {"textures", "the remade textures"}, {"world", "the ground, trees and landscape"}, {"tracks", "the tracks"}, {"rooms", "the shop rooms"}, {"cars", "the remodelled vehicles"}};
    const auto it = t.find(part);
    return it == t.end() ? "files" : it->second;
}

std::map<std::string, std::string> read_state(const fs::path& folder) {   // file name -> its SHA-256 (or "yes")
    std::map<std::string, std::string> m;
    std::ifstream f(folder / kState);
    for (std::string l; std::getline(f, l);)
        if (const std::size_t t = l.find('\t'); t != std::string::npos) m[l.substr(0, t)] = l.substr(t + 1);
    return m;
}
bool write_state(const fs::path& folder, const std::map<std::string, std::string>& m) {
    std::string s;
    for (const auto& [k, v] : m) s += k + "\t" + v + "\n";
    return b3io::replace_file(folder / kState, s);
}

}  // namespace

bool optional_part(const std::string& p) { return p == "rooms" || p == "cars"; }

bool parse_list(const std::string& text, std::vector<File>& out, std::string* why) {
    static const std::array<const char*, 8> order = {"game", "runtime", "renderer", "textures", "world", "tracks", "rooms", "cars"};
    const auto fail = [&](const std::string& w) { if (why) *why = w; return false; };
    std::vector<File> all;
    std::stringstream s(text);
    for (std::string l; std::getline(s, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        std::vector<std::string> c;
        std::stringstream t(l);
        for (std::string x; std::getline(t, x, '\t');) c.push_back(x);
        if (c.size() != 6) return fail("a line of the file list is not complete");
        File f{c[0], c[1], c[4], c[5], 0, 0};
        f.bytes = std::strtoull(c[2].c_str(), nullptr, 10);
        f.unpacked = std::strtoull(c[3].c_str(), nullptr, 10);
        if (std::find(order.begin(), order.end(), f.part) == order.end()) return fail("the file list names an unknown part: a newer setup program is needed");
        if (!f.bytes || f.sha256.size() != 64 || f.sha256.find_first_not_of("0123456789abcdef") != std::string::npos || f.name.empty() || f.name.find_first_of("/\\:") != std::string::npos || f.name[0] == '.')
            return fail("a line of the file list is damaged");
        all.push_back(f);
    }
    out.clear();
    for (const char* p : order) {
        const std::size_t n = out.size();
        for (const File& f : all) if (f.part == p) out.push_back(f);
        if (out.size() == n && !optional_part(p)) return fail(std::string("the file list lacks ") + title(p));
    }
    return true;
}

std::string sha256_file(const fs::path& path, const std::atomic<bool>* cancel, const std::function<void(std::uint64_t)>& progress) {
    Handle f(b3io::fopen(path, "rb"));
    if (!f) return {};
    Sha256 h;
    std::vector<unsigned char> b(1 << 20);
    for (std::size_t n; (n = std::fread(b.data(), 1, b.size(), f.get())) > 0;) {
        h.add(b.data(), n);
        if (progress) progress(h.total);
        if (cancel && cancel->load()) return {};
    }
    return std::ferror(f.get()) ? std::string() : h.hex();
}

std::string unzip(const fs::path& zip, const fs::path& folder, bool drop_top, const std::function<bool(std::uint64_t)>& progress) {
    const std::string bad = "the file " + b3io::u8string(zip.filename()) + " is damaged";
    Handle f(b3io::fopen(zip, "rb"));
    std::error_code ec;
    const std::uint64_t size = fs::file_size(zip, ec);
    if (!f || ec || size < 22) return bad;
    std::vector<unsigned char> tail(std::size_t(std::min<std::uint64_t>(size, 66000)));
    if (!seek(f.get(), size - tail.size()) || std::fread(tail.data(), 1, tail.size(), f.get()) != tail.size()) return bad;
    std::size_t e = tail.size() - 22;
    while (le32(&tail[e]) != 0x06054b50u) if (e-- == 0) return bad;
    const std::uint32_t count = le16(&tail[e + 10]), dir_size = le32(&tail[e + 12]), dir_at = le32(&tail[e + 16]);
    if (std::uint64_t(dir_at) + dir_size > size) return bad;
    std::vector<unsigned char> dir(dir_size);
    if (!seek(f.get(), dir_at) || std::fread(dir.data(), 1, dir.size(), f.get()) != dir.size()) return bad;
    std::vector<unsigned char> in(1 << 18), outb(1 << 18);
    std::uint64_t written = 0;
    std::set<fs::path> made;
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (at + 46 > dir.size() || le32(&dir[at]) != 0x02014b50u) return bad;
        const unsigned char* d = &dir[at];
        const std::uint32_t flags = le16(d + 8), method = le16(d + 10), crc = le32(d + 16), packed = le32(d + 20), plain = le32(d + 24), nl = le16(d + 28), local = le32(d + 42);
        if (at + 46 + nl > dir.size()) return bad;
        std::string name(reinterpret_cast<const char*>(d + 46), nl);
        at += 46 + nl + le16(d + 30) + le16(d + 32);
        if (drop_top) { const std::size_t s = name.find_first_of("/\\"); name = s == std::string::npos ? std::string() : name.substr(s + 1); }
        if (name.empty() || name.back() == '/' || name.back() == '\\') continue;
        const fs::path rel = safe(name);
        if (rel.empty()) return "the file " + b3io::u8string(zip.filename()) + " holds a name that is not allowed";
        if ((flags & 1) || (method != 0 && method != 8)) return bad;
        const fs::path to = folder / rel;
        if (made.insert(to.parent_path()).second) fs::create_directories(to.parent_path(), ec);
        unsigned char lh[30];
        if (!seek(f.get(), local) || std::fread(lh, 1, 30, f.get()) != 30 || le32(lh) != 0x04034b50u || !seek(f.get(), std::uint64_t(local) + 30 + le16(lh + 26) + le16(lh + 28))) return bad;
        Handle o(b3io::fopen(to, "wb"));
        const std::string cannot = "cannot write " + b3io::u8string(to) + " (is the game still running, or the disk full?)";
        if (!o) return cannot;
        std::uint32_t left = packed;
        std::uint64_t got = 0;
        uLong sum = crc32(0, nullptr, 0);
        const auto put = [&](const unsigned char* p, std::size_t n) {
            sum = crc32(sum, p, uInt(n));
            got += n; written += n;
            return std::fwrite(p, 1, n, o.get()) == n;
        };
        if (method == 0) {
            while (left) {
                const std::size_t n = std::min<std::size_t>(left, in.size());
                if (std::fread(in.data(), 1, n, f.get()) != n) return bad;
                left -= std::uint32_t(n);
                if (!put(in.data(), n)) return cannot;
            }
        } else {
            z_stream z{};
            if (inflateInit2(&z, -15) != Z_OK) return "out of memory";
            struct End { z_stream* z; ~End() { inflateEnd(z); } } end{&z};
            for (int rc = Z_OK; rc != Z_STREAM_END;) {
                if (!z.avail_in) {
                    const std::size_t n = std::min<std::size_t>(left, in.size());
                    if (!n || std::fread(in.data(), 1, n, f.get()) != n) return bad;
                    left -= std::uint32_t(n);
                    z.next_in = in.data();
                    z.avail_in = uInt(n);
                }
                z.next_out = outb.data();
                z.avail_out = uInt(outb.size());
                rc = inflate(&z, Z_NO_FLUSH);
                if (rc != Z_OK && rc != Z_STREAM_END) return bad;
                if (!put(outb.data(), outb.size() - z.avail_out)) return cannot;
                if (got > plain) return bad;
            }
        }
        if (got != plain || std::uint32_t(sum) != crc) return bad;
        if (std::fclose(o.release()) != 0) return cannot;
        if (progress && !progress(written)) return "stopped";
    }
    return {};
}

// ---- the disc ----

std::string check_disc(const fs::path& disc) {
    namespace d = b3asset::disc;
    std::error_code ec;
    if (disc.empty() || !fs::exists(disc, ec)) return "This file is not there.";
    if (const std::string e = d::image_error(disc); !e.empty()) return e;
    if (!d::is_dir(disc)) return "This is not a disc image. Choose the .iso, .bin or .chd file you made from your own disc.";
    std::vector<std::uint8_t> b;
    if (!d::read_file(d::resolve_ci(disc, "SYSTEM.CNF"), b)) return "This is not a PlayStation 2 disc.";
    const std::string s(b.begin(), b.end());
    if (s.find("SLUS_210.50") == std::string::npos) return "This is another game, or the version of another region. The US version is needed (SLUS-21050).";
    if (d::resolve_ci(disc, "DATA/GLOBAL.TXD").empty()) return "Files are missing in this disc image.";
    return {};
}

std::string make_pictures(const fs::path& disc, const fs::path& folder) {
    namespace d = b3asset::disc;
    const fs::path out = folder / "remix-shaders" / "burnout3-rtx";
    std::error_code ec;
    fs::create_directories(out, ec);
    const auto save = [&](const char* name, int w, int h, const std::vector<std::uint8_t>& px) { return b3asset::write_png_rgba(b3io::u8string(out / name), w, h, px.data()); };
    const auto blit = [](std::vector<std::uint8_t>& to, int tw, int x, int y, const b3asset::Image& l) {
        for (int r = 0; r < l.h; ++r) std::memcpy(&to[(std::size_t(y + r) * std::size_t(tw) + std::size_t(x)) * 4], &l.rgba[std::size_t(r) * std::size_t(l.w) * 4], std::size_t(l.w) * 4);
    };
    const std::string cannot = "cannot write into " + b3io::u8string(out);
    std::vector<std::uint8_t> txd;
    if (!d::read_file(d::resolve_ci(disc, "DATA/GLOBAL.TXD"), txd)) return "cannot read DATA/GLOBAL.TXD from the disc image";
    const auto raster = [&](const char* name, int w, int h, b3asset::DecodedRaster& r) {
        b3asset::GsMemory gs;
        return b3asset::find_txd_raster(b3asset::Bytes{txd.data(), txd.size()}, name, gs, r) && !r.levels.empty() && r.levels[0].w == w && r.levels[0].h == h;
    };
    // the rain's drops (tools/render/b3coronaatlas.cpp's layout)
    struct Cell { const char* name; int x, y, w, h; };
    static const Cell cells[3] = {{"coronaglow", 0, 0, 128, 128}, {"coronaboost", 128, 0, 32, 32}, {"coronaboostred", 160, 0, 32, 32}};
    std::vector<std::uint8_t> atlas(192 * 128 * 4, 0);
    for (const Cell& c : cells) {
        b3asset::DecodedRaster r;
        if (!raster(c.name, c.w, c.h, r)) return std::string("the disc image has no picture ") + c.name;
        blit(atlas, 192, c.x, c.y, r.levels[0]);
    }
    if (!save("corona_atlas.png", 192, 128, atlas)) return cannot;
    b3asset::DecodedRaster mask;
    if (!raster("radialblurmask", 32, 32, mask)) return "the disc image has no picture radialblurmask";
    if (!save("radialblurmask.png", 32, 32, mask.levels[0].rgba)) return cannot;
    // the sun's glare: every route's sheet, by the key the renderer gives it (b3gfx_remix.cpp create_texture)
    std::map<std::string, b3asset::Image> sheets;
    for (const auto& area : d::list_dir(d::resolve_ci(disc, "TRACKS"))) {
        if (!area.dir) continue;
        for (const auto& route : d::list_dir(area.path)) {
            const fs::path p = route.dir ? d::resolve_ci(route.path, "ENVIRO.DAT") : fs::path();
            std::vector<std::uint8_t> b;
            b3asset::GsMemory gs;
            b3asset::Enviro env;
            if (p.empty() || !d::read_file(p, b) || !b3asset::read_enviro(b3asset::Bytes{b.data(), b.size()}, gs, env) || env.sun_corona.levels.empty()) continue;
            const b3asset::Image& l = env.sun_corona.levels[0];
            std::uint64_t h = 0xcbf29ce484222325ull;
            const auto mix = [&h](const void* v, std::size_t n) { for (std::size_t i = 0; i < n; ++i) { h ^= static_cast<const std::uint8_t*>(v)[i]; h *= 0x100000001b3ull; } };
            const int w = l.w, hh = l.h;
            mix(&w, sizeof w);
            mix(&hh, sizeof hh);
            mix(l.rgba.data(), std::size_t(w) * std::size_t(hh) * 4);
            char key[17];
            std::snprintf(key, sizeof key, "%016llx", static_cast<unsigned long long>(h ? h : 1));
            sheets.emplace(key, l);
        }
    }
    if (sheets.empty()) return "the disc image has no track files";
    const int w = sheets.begin()->second.w, h = sheets.begin()->second.h, cols = std::min(int(sheets.size()), 8), rows = (int(sheets.size()) + cols - 1) / cols;
    std::vector<std::uint8_t> all(std::size_t(cols * w) * std::size_t(rows * h) * 4, 0);
    std::string tsv = "texture_key\tu0\tv0\tsu\tsv\n";
    int i = 0;
    for (const auto& [key, l] : sheets) {
        if (l.w != w || l.h != h) return "the disc image's sun pictures differ in size";
        blit(all, cols * w, i % cols * w, i / cols * h, l);
        char s[128];
        std::snprintf(s, sizeof s, "%s\t%.9g\t%.9g\t%.9g\t%.9g\n", key.c_str(), double(i % cols) / cols, double(i / cols) / rows, 1.0 / cols, 1.0 / rows);
        tsv += s;
        ++i;
    }
    if (!save("sun_corona_atlas.png", cols * w, rows * h, all) || !b3io::replace_file(out / "sun_corona_atlas.tsv", tsv)) return cannot;
    return {};
}

// ---- Linux: umu-launcher, which runs the Windows program with Proton ----

#ifndef _WIN32
namespace {
constexpr const char* kUmuUrl = "https://github.com/Open-Wine-Components/umu-launcher/releases/download/1.4.4/umu-launcher-1.4.4-zipapp.tar";
constexpr const char* kUmuSum = "eb590691841f7fad3fc3ad8fd5db4ccb87849fe7948e62b28ece7a4ee48cc851";

fs::path in_path(const char* name) {
    std::stringstream s(b3io::getenv("PATH").value_or(""));
    std::error_code ec;
    for (std::string d; std::getline(s, d, ':');)
        if (!d.empty() && fs::is_regular_file(fs::path(d) / name, ec)) return fs::path(d) / name;
    return {};
}
// the system's umu-run, else the one in our folder; empty: none
fs::path umu(const fs::path& folder) {
    if (const fs::path p = in_path("umu-run"); !p.empty()) return p;
    std::error_code ec;
    const fs::path own = fs::absolute(folder, ec) / "umu-run";
    return fs::is_regular_file(own, ec) ? own : fs::path();
}
std::string get_umu(const fs::path& folder, Progress& p) {
    std::string tar;
    const auto r = get(kUmuUrl, 0, [&](int st, const char* d, std::size_t n) { if (st == 200 && tar.size() + n < (8u << 20)) tar.append(d, n); return true; }, &p.cancel);
    if (!r.ok) return r.error;
    Sha256 h;
    h.add(reinterpret_cast<const unsigned char*>(tar.data()), tar.size());
    if (r.status != 200 || h.hex() != kUmuSum) return "the file is not the expected one";
    for (std::size_t at = 0; at + 512 <= tar.size() && tar[at];) {
        const std::string name(tar.c_str() + at, strnlen(tar.c_str() + at, 100));
        const std::size_t n = std::strtoull(std::string(tar, at + 124, 12).c_str(), nullptr, 8);
        if (at + 512 + n > tar.size()) break;
        if (tar[at + 156] != '5' && fs::path(name).filename() == "umu-run") {
            if (!b3io::replace_file(folder / "umu-run", std::string_view(tar).substr(at + 512, n))) return "cannot write into the folder";
            std::error_code ec;
            fs::permissions(folder / "umu-run", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec, ec);
            return {};
        }
        at += 512 + (n + 511) / 512 * 512;
    }
    return "the file holds no umu-run";
}
}  // namespace
#endif

// ---- everything ----

bool installed(const fs::path& folder) {
    std::error_code ec;
    const auto s = read_state(folder);
    return s.count("finished") && fs::exists(folder / "native_play.exe", ec) && fs::exists(folder / "b3render.dll", ec) && fs::exists(folder / "d3d9.dll", ec);
}

void install(const Job& job, Progress& p) {
    const auto say = [&](const std::string& s) { std::lock_guard l(p.m); p.doing = s; };
    const auto stop = [&](const std::string& why) {
        { std::lock_guard l(p.m); p.error = p.cancel ? "Stopped. Start again at any time: what is downloaded is kept." : why; p.speed = 0; }
        p.over = true;
    };
    say("Looking at the disc image");
    if (const std::string e = check_disc(job.disc); !e.empty()) return stop(e);
    say("Reading the list of files");
    std::string text, why;
    if (https(job.list)) {
        const auto r = get(job.list, 0, [&](int st, const char* d, std::size_t n) { if (st == 200 && text.size() + n < (1u << 20)) text.append(d, n); return true; }, &p.cancel);
        if (!r.ok) return stop("The download page cannot be reached: " + r.error + ".");
        if (r.status != 200) return stop("The download page has no file list (HTTP " + std::to_string(r.status) + ").");
    } else {
        std::ifstream f(b3io::u8path(job.list), std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(f), {});
        if (text.empty()) return stop("Cannot read " + job.list + ".");
    }
    std::vector<File> files;
    if (!parse_list(text, files, &why)) return stop("The download page has a problem: " + why + ".");
    std::erase_if(files, [&](const File& f) { return (f.part == "rooms" && !job.rooms) || (f.part == "cars" && !job.cars); });
    std::error_code ec;
    const fs::path dl = job.folder / "download";
    fs::create_directories(dl, ec);
    if (ec) return stop("Cannot make the folder " + b3io::u8string(job.folder) + ". Choose another one.");
    auto state = read_state(job.folder);
    // a changed program or runtime under our renderer: everything after the first changed one of these three is unpacked
    // again, because they replace each other's files
    bool again = false;
    std::vector<File> todo;
    for (const File& f : files) {
        const auto it = state.find(f.name);
        const bool same = it != state.end() && it->second == f.sha256, base = f.part == "game" || f.part == "runtime" || f.part == "renderer";
        if (!same && base) again = true;
        if (!same || (base && again)) todo.push_back(f);
    }
    std::uint64_t need = 0, most = 0, total = 0, done = 0;
    for (const File& f : todo) { need += f.unpacked; most = std::max(most, f.bytes); total += f.bytes * 2; }   // a download and an unpacking count the same
    if (const auto sp = fs::space(job.folder, ec); !ec && sp.available < need + most + 500000000ull)
        return stop("Not enough free space in " + b3io::u8string(job.folder) + ": " + gb(need + most + 500000000ull) + " are needed, " + gb(sp.available) + " are free.");
    if (state.erase("finished")) write_state(job.folder, state);
    std::uint64_t left = 0;
    for (const File& f : todo) left += f.bytes;
    int k = 0;
    for (const File& f : todo) {
        ++k;
        const std::string nr = " (" + std::to_string(k) + " of " + std::to_string(todo.size()) + ")";
        const std::string url = beside(job.list, f.url);
        const fs::path part = dl / b3io::u8path(f.name + ".part");
        const auto bar = [&](std::uint64_t n) { std::lock_guard l(p.m); p.done = total ? double(done + n) / double(total) : 1; };
        if (https(url)) {
            std::string sum;
            for (int attempt = 0; attempt < 6; ++attempt) {
                std::uint64_t have = fs::exists(part, ec) ? std::uint64_t(fs::file_size(part, ec)) : 0;
                if (have > f.bytes) { fs::remove(part, ec); have = 0; }
                std::string err;
                if (have < f.bytes) {
                    say("Downloading " + std::string(title(f.part)) + nr);
                    Handle h(b3io::fopen(part, have ? "ab" : "wb"));
                    if (!h) return stop("Cannot write into " + b3io::u8string(dl) + ".");
                    bool full = false, disk = false;
                    auto t0 = std::chrono::steady_clock::now();
                    std::uint64_t b0 = have;
                    const auto r = get(url, have, [&](int st, const char* d, std::size_t n) {
                        if (st == 200 && have && !full) { h.reset(b3io::fopen(part, "wb")); have = b0 = 0; if (!h) { disk = true; return false; } }   // the server starts over
                        full = true;
                        if (have + n > f.bytes) return false;
                        if (std::fwrite(d, 1, n, h.get()) != n) { disk = true; return false; }
                        have += n;
                        const auto now = std::chrono::steady_clock::now();
                        if (const double s = std::chrono::duration<double>(now - t0).count(); s > 0.7) {
                            std::lock_guard l(p.m);
                            const double v = double(have - b0) / s;
                            p.speed = p.speed > 0 ? p.speed * .7 + v * .3 : v;
                            t0 = now; b0 = have;
                        }
                        { std::lock_guard l(p.m); p.left = left - have; }
                        bar(have);
                        return true;
                    }, &p.cancel);
                    if (std::FILE* c = h.release(); c && std::fclose(c) != 0) disk = true;
                    { std::lock_guard l(p.m); p.speed = 0; }
                    if (p.cancel) return stop("");
                    if (disk) return stop("Cannot write into " + b3io::u8string(dl) + " (is the disk full?).");
                    if (!r.ok) err = r.error;
                    else if (r.status == 416) { fs::remove(part, ec); err = "the download started over"; }
                    else if (r.status != 200 && r.status != 206) return stop("Downloading " + f.name + " failed (HTTP " + std::to_string(r.status) + ").");
                }
                if (have == f.bytes) {
                    say("Checking " + std::string(title(f.part)) + nr);
                    sum = sha256_file(part, &p.cancel);
                    if (p.cancel) return stop("");
                    if (sum == f.sha256) break;
                    fs::remove(part, ec);
                    err = "the file was damaged on the way";
                }
                if (attempt == 5) return stop("Downloading " + std::string(title(f.part)) + " did not work: " + (err.empty() ? "the connection ended" : err) + ". Start again: what is downloaded is kept.");
                say("The connection was lost, trying again" + nr);
                for (int w = 0; w < 20 * (attempt + 1) && !p.cancel; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (p.cancel) return stop("");
            }
        } else {
            say("Checking " + std::string(title(f.part)) + nr);
            if (sha256_file(b3io::u8path(url), &p.cancel, bar) != f.sha256) return stop(p.cancel ? "" : "The file " + url + " is damaged or missing.");
        }
        done += f.bytes;
        left -= f.bytes;
        { std::lock_guard l(p.m); p.left = left; }
        say("Unpacking " + std::string(title(f.part)) + nr);
        const std::string e = unzip(https(url) ? part : b3io::u8path(url), job.folder, f.part == "game", [&](std::uint64_t n) {
            bar(f.unpacked ? std::uint64_t(double(f.bytes) * std::min(1.0, double(n) / double(f.unpacked))) : 0);
            return !p.cancel.load();
        });
        if (!e.empty()) return stop("Unpacking did not work: " + e + ".");
        done += f.bytes;
        state[f.name] = f.sha256;
        if (!write_state(job.folder, state)) return stop("Cannot write into " + b3io::u8string(job.folder) + ".");
        fs::remove(part, ec);
    }
    say("Making the glare, rain and blur pictures from your disc");
    if (const std::string e = make_pictures(job.disc, job.folder); !e.empty()) return stop("The effects could not be set up: " + e + ".");
#ifndef _WIN32
    if (umu(job.folder).empty()) {
        say("Downloading umu-launcher, which runs the game with Proton");
        if (const std::string e = get_umu(job.folder, p); !e.empty()) return stop("Downloading umu-launcher did not work: " + e + ".");
    }
#endif
    fs::remove_all(dl, ec);
    state["finished"] = "yes";
    if (!write_state(job.folder, state)) return stop("Cannot write into " + b3io::u8string(job.folder) + ".");
    { std::lock_guard l(p.m); p.done = 1; p.left = 0; p.doing = "Everything is ready"; }
    p.ok = true;
    p.over = true;
}

// ---- the start ----

std::string check_system() {
#ifdef _WIN32
    return {};
#else
    if (in_path("umu-run").empty() && in_path("python3").empty()) return "Python 3 is missing. It is needed to run Windows games with Proton. Install python3 with your system's software manager, then come back.";
    return {};
#endif
}

std::string start_game(const Launch& l, std::intptr_t* process) {
    if (const std::string e = check_system(); !e.empty()) return e;
    if (const std::string e = check_disc(l.disc); !e.empty()) return e;
    if (!installed(l.folder)) return "The game is not set up in this folder yet.";
    std::error_code ec;
    fs::create_directories(l.folder / "saves", ec);
    b3io::setenv("B3_RENDERER", "remix");
    b3io::setenv("B3_REMIX_HUD", "1");
    std::string render;
    if (l.width > 0 && l.height > 0) render = "--size " + std::to_string(l.width) + "x" + std::to_string(l.height);
    if (l.fullscreen) render += std::string(render.empty() ? "" : " ") + "--fullscreen";
    const fs::path exe = fs::absolute(l.folder, ec) / "native_play.exe";
#ifdef _WIN32
    const fs::path program = exe;
    const std::string z;
    std::vector<std::string> a;
#else
    const fs::path program = umu(l.folder);
    if (program.empty()) return "umu-launcher is missing in the folder: choose Look for updates.";
    const std::string z = "Z:";
    std::vector<std::string> a = {b3io::u8string(exe)};
    fs::create_directories(l.folder / "proton", ec);
    if (!b3io::getenv("WINEPREFIX")) b3io::setenv("WINEPREFIX", b3io::u8string(fs::absolute(l.folder, ec) / "proton"));
    if (!b3io::getenv("GAMEID")) b3io::setenv("GAMEID", "umu-default");
    b3io::setenv("WINEDLLOVERRIDES", "d3d9=n,b");
    b3io::setenv("PROTON_ENABLE_NVAPI", "1");
#endif
    a.insert(a.end(), {"--game", z + b3io::u8string(fs::absolute(l.disc, ec)), "--saves", z + b3io::u8string(fs::absolute(l.folder / "saves", ec)), "--log", z + b3io::u8string(fs::absolute(l.folder / "game-log.txt", ec))});
    if (!render.empty()) a.insert(a.end(), {"--render-args", render});
    std::string e;
    auto c = b3launcher::spawn(program, a, l.folder, l.folder / "start-log.txt", &e);
    if (!c) return "The game did not start: " + e;
    if (process) *process = c->handle;
    else b3launcher::release(*c);
    return {};
}

}  // namespace b3setup
