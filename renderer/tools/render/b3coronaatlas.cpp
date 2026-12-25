// b3coronaatlas: the corona sprites' textures for the Remix backend's rain RemixFX effect (remix/remix-shaders/burnout3-rtx/
// b3_rain.remixfx.slang, which samples its coronaglow cell). Reads GLOBAL.TXD (the game's, from the disc: DATA/GLOBAL.TXD) and writes one atlas, level 0
// as the SDL renderer uploads it:
//   <outdir>/corona_atlas.png  192 x 128: "coronaglow" (128 x 128) at (0, 0), "coronaboost" (32 x 32) at (128, 0),
//                              "coronaboostred" (32 x 32) at (160, 0); the rest transparent black
//   <outdir>/corona_atlas.tsv  name, x, y, width, height (the effect's cells are fixed to this layout)
// usage: b3coronaatlas <GLOBAL.TXD> <outdir>
// Game data: the outputs are installed beside the effect in the game folder, never committed.
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "b3asset/enviro.h"
#include "b3asset/png.h"

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: b3coronaatlas <GLOBAL.TXD> <outdir>\n");
        return 2;
    }
    std::vector<std::uint8_t> txd;
    {
        FILE* f = std::fopen(argv[1], "rb");
        if (!f) { std::fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
        std::fseek(f, 0, SEEK_END);
        txd.resize(std::size_t(std::ftell(f)));
        std::fseek(f, 0, SEEK_SET);
        const std::size_t got = std::fread(txd.data(), 1, txd.size(), f);
        std::fclose(f);
        if (got != txd.size()) { std::fprintf(stderr, "short read %s\n", argv[1]); return 1; }
    }
    struct Cell { const char* name; int x, y, w, h; };
    static const Cell cells[3] = {{"coronaglow", 0, 0, 128, 128}, {"coronaboost", 128, 0, 32, 32}, {"coronaboostred", 160, 0, 32, 32}};
    const int W = 192, H = 128;
    std::vector<std::uint8_t> atlas(std::size_t(W) * H * 4, 0);
    const std::string out = argv[2];
    std::filesystem::create_directories(out);
    FILE* tsv = std::fopen((out + "/corona_atlas.tsv").c_str(), "wb");
    if (!tsv) { std::fprintf(stderr, "cannot write %s/corona_atlas.tsv\n", out.c_str()); return 1; }
    std::fprintf(tsv, "name\tx\ty\twidth\theight\n");
    for (const Cell& c : cells) {
        b3asset::GsMemory gs;
        b3asset::DecodedRaster r;
        if (!b3asset::find_txd_raster(b3asset::Bytes{txd.data(), txd.size()}, c.name, gs, r) || r.levels.empty()) {
            std::fprintf(stderr, "GLOBAL.TXD has no %s\n", c.name);
            return 1;
        }
        const b3asset::Image& l = r.levels[0];
        if (l.w != c.w || l.h != c.h) {
            std::fprintf(stderr, "%s is %d x %d, expected %d x %d\n", c.name, l.w, l.h, c.w, c.h);
            return 1;
        }
        for (int y = 0; y < l.h; ++y)
            for (int x = 0; x < l.w; ++x)
                for (int k = 0; k < 4; ++k)
                    atlas[(std::size_t(c.y + y) * W + std::size_t(c.x + x)) * 4 + std::size_t(k)] = l.rgba[(std::size_t(y) * std::size_t(l.w) + std::size_t(x)) * 4 + std::size_t(k)];
        std::fprintf(tsv, "%s\t%d\t%d\t%d\t%d\n", c.name, c.x, c.y, c.w, c.h);
        std::printf("%s %d x %d, max alpha 0x%02X\n", c.name, l.w, l.h, unsigned(r.max_alpha));
    }
    std::fclose(tsv);
    if (!b3asset::write_png_rgba(out + "/corona_atlas.png", W, H, atlas.data())) {
        std::fprintf(stderr, "cannot write %s/corona_atlas.png\n", out.c_str());
        return 1;
    }
    std::printf("wrote %s/corona_atlas.png (%d x %d)\n", out.c_str(), W, H);
    return 0;
}
