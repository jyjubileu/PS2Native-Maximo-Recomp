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

}  // namespace ps2::gs::luz
