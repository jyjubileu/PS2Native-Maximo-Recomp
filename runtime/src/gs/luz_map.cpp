#include "luz_map.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ps2::gs::luz {

namespace {
constexpr std::uint32_t kManager = 0x313960u, kLightBytes = 112u;
bool fits(std::uint32_t at, std::uint32_t bytes, std::uint32_t size) { return at >= 0x100000u && bytes <= size && at <= size - bytes; }
std::uint32_t word(const std::uint8_t *ram, std::uint32_t at) { std::uint32_t v; std::memcpy(&v, ram + at, 4); return v; }
}  // namespace

bool parse_lights(const std::uint8_t *ram, std::uint32_t ram_size, MapLights &out) {
    out.count = 0;
    out.directional = -1;
    if (!fits(kManager, 12, ram_size)) return false;
    const std::uint32_t count = word(ram, kManager), list = word(ram, kManager + 8);
    if (count > 32) return false;
    if (count && (!fits(list, 4 * count, ram_size) || (list & 3))) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t l = word(ram, list + 4 * i);
        if (!fits(l, kLightBytes, ram_size) || (l & 15) || !ram[l + 72]) continue;
        const std::uint32_t type = word(ram, l + 68);
        if (type != 2 && type != 3) continue;
        MapLight &m = out.light[out.count];
        m.type = static_cast<std::uint8_t>(type);
        std::memcpy(m.pos, ram + l, 12);
        std::memcpy(m.dir, ram + l + 32, 12);
        std::memcpy(m.rgb, ram + l + 48, 12);
        std::memcpy(&m.radius, ram + l + 64, 4);
        if (type == 3 && out.directional < 0) out.directional = out.count;
        ++out.count;
    }
    return true;
}

int pick_points(const MapLights &l, MapLight out[kMaxPointLights]) {
    struct Cand { float power; int index; } c[32];
    int n = 0;
    for (int i = 0; i < l.count && i < 32; ++i) {
        const MapLight &m = l.light[i];
        bool ok = m.type == 2 && std::isfinite(m.radius) && m.radius > 0.0f;
        for (int k = 0; k < 3; ++k) ok = ok && std::isfinite(m.pos[k]) && std::isfinite(m.dir[k]) && std::isfinite(m.rgb[k]);
        if (ok) c[n++] = {(m.rgb[0] + m.rgb[1] + m.rgb[2]) * m.radius, i};
    }
    std::stable_sort(c, c + n, [](const Cand &a, const Cand &b) { return a.power > b.power; });
    n = std::min(n, kMaxPointLights);
    for (int i = 0; i < n; ++i) out[i] = l.light[c[i].index];
    return n;
}

}  // namespace ps2::gs::luz
