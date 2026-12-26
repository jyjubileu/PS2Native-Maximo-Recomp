#pragma once
// LUZ-01: the stage's lights (PLightManager at 0x313960), read as display-only data at the vblank.
#include <cstdint>

namespace ps2::gs::luz {

struct MapLight {
    std::uint8_t type;  // 2 = point, 3 = directional
    float pos[3];
    float dir[3];
    float rgb[3];
    float radius;
};

struct MapLights {
    int count;
    MapLight light[32];
    int directional;  // index of the first directional light, or -1
};

// False when the manager's list does not fit in the RAM (or its count is above 32); inactive or malformed records are skipped.
bool parse_lights(const std::uint8_t *ram, std::uint32_t ram_size, MapLights &out);

// The point lights worth lighting with: type 2, every field finite (a NaN would poison the shader) and radius > 0, the (at most) max strongest
// by colour intensity (r + g + b) x radius, strongest first (ties keep the list order). Returns how many were written to out.
inline constexpr int kMaxPointLights = 7;
int pick_points(const MapLights &l, MapLight out[kMaxPointLights]);

// What only looks like light in the game (torch and checkpoint halos, fires, explosions), as point lights: the running effects of the game's own list
// (PParticleManager at 0x49F280), in their own colour. Smoke (grey) and what a lamp of the same colour already lights are left out, neighbours are
// joined into one, and at most kMaxEffects remain: those that show most from the camera (`camera`: the 21 values of ps2/luz.hpp's cut_camera).
struct EffectLight { float pos[3], rgb[3], radius, strength; };  // strength: 1 at full light, falls as the effect burns out
inline constexpr int kMaxEffects = 8;
// `flames`, when given, gets the fires on their own (no soul), the ones nearest to the camera first, with a lamp by them or not. A size below 0: behind the glass of a lantern.
struct Flame { float pos[3], size; };
inline constexpr int kMaxFlames = 14;
struct Flames { int count; Flame at[kMaxFlames]; };
int effect_lights(const std::uint8_t *ram, std::uint32_t ram_size, const float camera[21], const MapLights &lamps, EffectLight out[kMaxEffects], Flames *flames = nullptr);

}  // namespace ps2::gs::luz
