// lampdamage.h -- HEADLIGHT DAMAGE (gh37, issue #37; CAR > CAR LOOK): a local player's headlights flicker and go out as the
// car's health falls. Drawn only, Off by default.
//
// The health is the game's own: the race car's CB3Score (car +0x10C0) +0x5F4, i.e. car +0x16B4 (1.0 full; Prepare sets it,
// CB3Score::DecrementHealth 0x156220 lowers it, CB3StageLogic::DamageRaceCar 0x395FC0 by _karRoadRageDamageTable). Measured
// (2026-12-09): 1.000 for a whole RACE with crashes, 1.0 -> 0.85 -> 0.70 ... in ROAD RAGE (0.15 a crash). So the lamps
// change only where the game keeps a health: Road Rage (and races a mod gives Road Rage's damage); elsewhere they stay
// whole. native_play publishes the players' health only while the row is on (gameview_native 'HHL1').
//
// The rule (lamp_damage, a pure function of the health, the game time and the player, so a replay draws the same):
//   health >= kFlicker (0.75): both lamps whole;
//   kFlicker > health >= kOneOut (0.45): each lamp flickers on its own (short dips, more often as the health falls);
//   kOneOut > health >= kBothOut (0.2): the left lamp out, the right one flickering harder;
//   below kBothOut: both out, the right one sputtering now and then; a wreck (0): both out.
#ifndef B3REPLAY_LAMPDAMAGE_H
#define B3REPLAY_LAMPDAMAGE_H

#include <cmath>
#include <cstdint>

namespace b3replay {

struct LampGains {
    float left = 1.0f, right = 1.0f;   // each headlight's brightness, 0 (out) .. 1 (whole)
    float both() const { return 0.5f * (left + right); }
    // where the light comes from across the car: -1 the left lamp only, 0 both alike, 1 the right only
    float side() const { return left + right > 1e-4f ? (right - left) / (left + right) : 0.0f; }
};

constexpr float kLampFlicker = 0.75f, kLampOneOut = 0.45f, kLampBothOut = 0.2f;
constexpr double kLampFlickerStep = 1.0 / 15.0;   // a flicker's length (s)

// A stable pseudo-random 0..1 for (player, lamp, step)
inline float lamp_noise(int player, int lamp, std::int64_t step) {
    std::uint64_t x = std::uint64_t(step) * 0x9E3779B97F4A7C15ull ^ std::uint64_t(player * 2 + lamp + 1) * 0xC2B2AE3D27D4EB4Full;
    x ^= x >> 31; x *= 0x94D049BB133111EBull; x ^= x >> 29;
    return float(x >> 40) / float(1u << 24);
}

// One lamp: dips to `low` for a step with chance `p`
inline float lamp_flicker(int player, int lamp, std::int64_t step, float p, float low) {
    const float n = lamp_noise(player, lamp, step);
    return n < p ? low + (1.0f - low) * (n / (p > 0 ? p : 1.0f)) * 0.5f : 1.0f;
}

inline LampGains lamp_damage(float health, double t, int player) {
    LampGains g;
    if (!(health < kLampFlicker)) return g;   // (also a NaN: whole)
    const std::int64_t step = std::int64_t(std::floor(t / kLampFlickerStep));
    if (health <= 0.0f) return LampGains{0.0f, 0.0f};
    if (health >= kLampOneOut) {   // flickering: 0 .. 25 % of the steps as the health goes 0.75 .. 0.45
        const float p = 0.25f * (kLampFlicker - health) / (kLampFlicker - kLampOneOut);
        g.left = lamp_flicker(player, 0, step, p, 0.15f);
        g.right = lamp_flicker(player, 1, step, p, 0.15f);
        return g;
    }
    if (health >= kLampBothOut) {   // the left one out, the right one flickering harder (30 .. 50 % of the steps)
        const float p = 0.3f + 0.2f * (kLampOneOut - health) / (kLampOneOut - kLampBothOut);
        g.left = 0.0f;
        g.right = lamp_flicker(player, 1, step, p, 0.0f);
        return g;
    }
    g.left = 0.0f;   // both out; the right one sputters back on in 10 % of the steps
    g.right = lamp_noise(player, 1, step) < 0.1f ? 0.6f : 0.0f;
    return g;
}

}  // namespace b3replay

#endif
