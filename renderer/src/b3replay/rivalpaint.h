// rivalpaint.h -- RIVAL PAINT (gh35, issue #35; CAR > RIVALS): the other racers' cars in colour schemes picked from a
// list of liveries made with the car paint's own layers (CarPaint: body, decals, wheels, finish), instead of the palette
// the game gives them. Drawn only, off by default (Game): the game, replays and saves keep their paint.
//
// Which car gets which scheme: a race car's slot picks from a permutation of the schemes shuffled by the route's name,
// so each rival in a race has its own scheme (8 cars at most, 16 schemes: no two alike), the same in every race on that
// track, in its replay and in photo mode. The slots: the players' cars (D_0064D3B0, 0x27D0 each) 0 and 1, AI car i
// (world +0x12FCF0 + i * 0x2460 = 0x00652350 + ...; more_rivals.h: the extra rivals carry on the same way) 2 + i. A car
// at any other address (a network car) takes one of the permutation's last seven by its address.
#ifndef B3REPLAY_RIVALPAINT_H
#define B3REPLAY_RIVALPAINT_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace b3replay {

// One scheme: the CarPaint fields it sets (view.h CarPaint; the rest as a CarPaint's defaults). Metallic only on the
// metal colours: its flakes read as speckle on a dark or saturated body at a distance (the replay shots of all 16)
struct RivalScheme {
    const char* name;
    std::uint32_t body;          // 0xRRGGBB
    std::uint32_t decals;        // the logos, numbers and stripes
    std::int64_t wheels;         // the rims; -1: the game's
    int finish;                  // 0 gloss, 1 metallic, 2 pearl (CarPaint::finish)
};

inline constexpr std::array<RivalScheme, 16> kRivalSchemes = {{
    {"Sky and orange", 0x6DB3E0, 0xF27A1A, -1, 0},
    {"White and navy", 0xF2F2F2, 0x1B2A5C, 0xC0C4CC, 0},
    {"Black and gold", 0x121212, 0xC9A24A, 0xC9A24A, 0},
    {"Lime and black", 0x7ACC1F, 0x141414, 0x1A1A1A, 0},
    {"Midnight purple", 0x3A1F5C, 0xD8D8E0, -1, 2},
    {"Taxi yellow", 0xF2C200, 0x141414, 0x1A1A1A, 0},
    {"Racing green", 0x0F4D2E, 0xE8DCC0, 0xC9A24A, 0},
    {"Rosso", 0xA0141E, 0xF2F2F2, 0x1A1A1A, 0},
    {"Papaya and blue", 0xF2801E, 0x1F4C8C, -1, 0},
    {"Silver and teal", 0xB8BCC4, 0x13A89E, -1, 1},
    {"Hot pink", 0xE0367A, 0xF2F2F2, 0xF2F2F2, 0},
    {"Cobalt", 0x1F4FC8, 0xF2F2F2, -1, 0},
    {"Gunmetal and red", 0x3C4048, 0xD0202A, 0xD0202A, 1},
    {"White and sky", 0xF4F4F4, 0x3FA0E0, -1, 0},
    {"Bronze", 0x8C5A2B, 0x141414, -1, 1},
    {"Teal and yellow", 0x0E8C8C, 0xF2C200, -1, 2},
}};

constexpr std::uint32_t kRivalCars = 0x0064D3B0u;    // the players' race cars (capture.h kPlayerRaceCar)
constexpr std::uint32_t kRivalCarStride = 0x27D0u;
constexpr std::uint32_t kRivalAiCars = 0x00652350u;  // AI car 0 (the world +0x12FCF0)
constexpr std::uint32_t kRivalAiStride = 0x2460u;    // (more_rivals.h kAICarBytes)

// The race car's slot from its address (0 / 1 the players', 2 + i AI car i, up to 7 AI cars); -1 otherwise
inline int rival_slot(std::uint32_t id) {
    if (id >= kRivalCars && id < kRivalCars + 2 * kRivalCarStride && (id - kRivalCars) % kRivalCarStride == 0)
        return int((id - kRivalCars) / kRivalCarStride);
    if (id >= kRivalAiCars && (id - kRivalAiCars) % kRivalAiStride == 0 && (id - kRivalAiCars) / kRivalAiStride < 7)
        return 2 + int((id - kRivalAiCars) / kRivalAiStride);
    return -1;
}

// The scheme (an index into kRivalSchemes) of the race car `id` in a race on `route`: distinct for distinct slots
inline std::size_t rival_scheme(const std::string& route, std::uint32_t id) {
    std::uint64_t h = 0xCBF29CE484222325ull;   // FNV-1a of the route's name (case and slashes as given)
    for (const char c : route) h = (h ^ std::uint8_t(c)) * 0x100000001B3ull;
    std::array<std::size_t, kRivalSchemes.size()> perm{};
    for (std::size_t k = 0; k < perm.size(); ++k) perm[k] = k;
    std::uint64_t x = h ? h : 1;
    for (std::size_t k = perm.size() - 1; k > 0; --k) {   // Fisher-Yates with xorshift64
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        const std::size_t j = std::size_t(x % (k + 1));
        const std::size_t t = perm[k]; perm[k] = perm[j]; perm[j] = t;
    }
    const int slot = rival_slot(id);
    // (slots 0..8 the permutation's first nine; any other car one of the last seven, 9..15)
    const std::size_t at = slot >= 0 ? std::size_t(slot) : 9 + std::size_t((id >> 4) * 2654435761u) % (perm.size() - 9);
    return perm[at];
}

}  // namespace b3replay

#endif
