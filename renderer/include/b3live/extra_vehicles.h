// extra_vehicles.h -- customvanilla (1.4.1): the race's extra cars (CUSTOM / BETA, tools/native/extra_cars.h) by their
// vehicle data, for the renderer. A race car's model file is found by its vehicle data header (src/b3replay/view.cpp
// match_car); a car mod or prototype made from its donor's file often keeps the donor's header, so the header alone
// matched the disc's file first and the race drew the donor (the player saw the vanilla car race in place of his). With
// this record the renderer draws such a car from its own file (View::thumb_file by its name, as SELECT CAR does), and
// only that car: a rival of the donor's model keeps the disc's file.
//
// The record ('HXV1' at kHostExtraCarsBase, in the HUD's host-only region; published by native_play when it changes,
// read by the capture each tick): {u32 'HXV1', u32 serial, u32 count, u32 0}, then 16 bytes a car: {u32 the guest
// address of its CB3VehicleData (the race car's +0x40, Vehicle::data), char name[12] ("XCUSCAR1", NUL-padded)}.
// count 0: no extra car races.
#ifndef B3LIVE_EXTRA_VEHICLES_H
#define B3LIVE_EXTRA_VEHICLES_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace b3live {

constexpr std::uint32_t kHostExtraCarsBase = 0x41112900U;
constexpr std::uint32_t kHostExtraCarsMagic = 0x31565848U;   // 'HXV1'
constexpr std::uint32_t kHostExtraCarsMax = 8;               // (the race's cars, MORE RIVALS' 8 at most)
constexpr std::uint32_t kHostExtraCarsBytes = 16 + 16 * kHostExtraCarsMax;

struct ExtraVehicle {
    std::uint32_t data = 0;   // the guest address of its CB3VehicleData
    std::string name;         // "XCUSCAR1" / "XBETCAR3"
    bool operator==(const ExtraVehicle& o) const { return data == o.data && name == o.name; }
};

inline void extra_vehicles_put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) b[at + std::size_t(k)] = std::uint8_t(v >> (8 * k));
}
inline std::uint32_t extra_vehicles_get32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

// The record's bytes (at most kHostExtraCarsMax cars; a name at most 11 characters)
inline std::vector<std::uint8_t> extra_vehicles_record(const std::vector<ExtraVehicle>& cars, std::uint32_t serial) {
    const std::uint32_t n = std::min<std::uint32_t>(std::uint32_t(cars.size()), kHostExtraCarsMax);
    std::vector<std::uint8_t> b(16 + 16 * std::size_t(n), 0);
    extra_vehicles_put32(b, 0, kHostExtraCarsMagic);
    extra_vehicles_put32(b, 4, serial);
    extra_vehicles_put32(b, 8, n);
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::size_t at = 16 + 16 * std::size_t(i);
        extra_vehicles_put32(b, at, cars[i].data);
        std::memcpy(b.data() + at + 4, cars[i].name.data(), std::min<std::size_t>(cars[i].name.size(), 11));
    }
    return b;
}

// The cars of a record's bytes (`size` of them readable); none for another record or a short one
inline std::vector<ExtraVehicle> extra_vehicles_decode(const std::uint8_t* b, std::size_t size) {
    std::vector<ExtraVehicle> out;
    if (!b || size < 16 || extra_vehicles_get32(b) != kHostExtraCarsMagic) return out;
    const std::uint32_t n = std::min<std::uint32_t>(extra_vehicles_get32(b + 8), kHostExtraCarsMax);
    for (std::uint32_t i = 0; i < n && 16 + 16 * std::size_t(i + 1) <= size; ++i) {
        const std::uint8_t* e = b + 16 + 16 * std::size_t(i);
        ExtraVehicle v;
        v.data = extra_vehicles_get32(e);
        for (int k = 4; k < 16 && e[k]; ++k) v.name += char(e[k]);
        if (v.data && !v.name.empty()) out.push_back(std::move(v));
    }
    return out;
}

}  // namespace b3live

#endif
