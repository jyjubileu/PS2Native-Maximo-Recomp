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
        // Two green lamps of Village 2 (their colour is no other lamp's) only tint the characters: nothing there is lit, so they light no scenery.
        // shortcut: looked at by eye in this level alone, add the others here as they are found
        if (type == 2 && std::fabs(m.rgb[0] - 0.09703f) < 1e-4f && std::fabs(m.rgb[1] - 0.764f) < 1e-4f && std::fabs(m.rgb[2] - 0.11192f) < 1e-4f) continue;
        if (type == 3 && out.directional < 0) out.directional = out.count;
        ++out.count;
    }
    return true;
}

int effect_lights(const std::uint8_t *ram, std::uint32_t ram_size, const float camera[21], const MapLights &lamps, EffectLight out[kMaxEffects], Flames *flames) {
    if (flames) flames->count = 0;
    constexpr std::uint32_t kEffects = 0x49F280u, kMost = 300u, kHead = 0x1B0u;  // 300: the game's own limit
    // Class by its vtable; where its two main colours (0-255) are.
    constexpr struct { std::uint32_t vtable, first, second, clock; } kKinds[] = {  // clock: how long it lasts; the word after it: how long it has run
        {0x2B5D60u, 0xF0u, 0xF0u, 0},    // PParticleAura: the halo round a torch, a checkpoint, a soul
        {0x2B5330u, 0x100u, 0x110u, 0},  // PParticleFire
        {0x2B57C0u, 0xF0u, 0x100u, 0},   // PParticleLiteFire
        {0x2B5300u, 0x130u, 0x140u, 0x1A0u},  // PParticleExplosion
        {0x2B6380u, 0x130u, 0x140u, 0x190u},  // PParticleLiteExplosion
    };
    // The sparks of a blow (EntityBaseClass::CreateHitMarkFx, resources 1B1 to 1B9), by their first colour: they light nothing, a fight would flicker
    constexpr std::uint8_t kBlows[][3] = {{218, 234, 254}, {243, 138, 75}, {250, 128, 69}, {248, 103, 7}, {245, 142, 99}, {239, 84, 39}, {158, 192, 205}};
    // A soul to pick up: warm by its colours, but its picture is blue. It lights in blue (weaker than 1: it throws no shadow) and has no embers
    constexpr float kSoul[] = {255, 189, 157}, kSoulBlue[] = {0.2f, 0.55f, 1.0f}, kSoulStrength = 0.8f;
    // The flame behind the glass of a lantern. Most have a halo round them too, which tells those that are not listed here
    constexpr float kLanterns[][3] = {{248, 192, 152}, {249, 168, 115}};
    if (!fits(kEffects, 12, ram_size)) return 0;
    const std::uint32_t count = word(ram, kEffects), list = word(ram, kEffects + 8);
    if (!count || count > kMost || (list & 3) || !fits(list, 4 * count, ram_size)) return 0;
    const auto apart = [](const float *a, const float *b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); };
    const auto alike = [](const float *a, const float *b) {  // the same hue: the angle between the two colours
        const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2], n = std::hypot(a[0], a[1], a[2]) * std::hypot(b[0], b[1], b[2]);
        return d > 0.93f * n;
    };
    struct Group { EffectLight l; float weight; } g[32];
    const auto from_camera = [&](const float *p) {
        float v[3];
        for (int k = 0; k < 3; ++k) v[k] = camera[6 + k] * p[0] + camera[9 + k] * p[1] + camera[12 + k] * p[2] + camera[15 + k];
        return std::hypot(v[0], v[1], v[2]);
    };
    const auto flame = [&](const Flame &f) {  // the halo and the fires of one torch are one flame
        for (int i = 0; i < flames->count; ++i)
            if (Flame &same = flames->at[i]; apart(same.pos, f.pos) < 2.0f) {
                if (f.size < 0.0f) same.size = -std::fabs(same.size);
                return;
            }
        int at = flames->count;
        while (at > 0 && from_camera(flames->at[at - 1].pos) > from_camera(f.pos)) --at;
        if (at == kMaxFlames) return;
        flames->count = std::min(flames->count + 1, kMaxFlames);
        std::copy_backward(flames->at + at, flames->at + flames->count - 1, flames->at + flames->count);
        flames->at[at] = f;
    };
    int n = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t e = word(ram, list + 4 * i);
        if (!fits(e, kHead, ram_size) || (e & 3) || !ram[e + 0x14] || !ram[e + 0x15] || ram[e + 0x19]) continue;  // as PParticleSystem::Render
        const std::uint32_t vtable = word(ram, e);
        const auto *kind = std::find_if(std::begin(kKinds), std::end(kKinds), [&](const auto &k) { return k.vtable == vtable; });
        const bool halo = kind == kKinds;
        if (kind == std::end(kKinds) || (!halo && (word(ram, e + 0x30) & 0xCFu) != 0x48u)) continue;  // its GS ALPHA: light adds to the picture, dust covers it
        // put out: the game keeps the object until its last spark is gone, and an explosion for longer still
        if (ram[e + 0x16] || (!kind->clock && (ram[e + 0x17] || (!halo && !ram[e + 0x18])))) continue;
        float pos[3], size, a[3], b[3], strength = 1.0f;
        if (kind->clock) {
            float time[2];
            std::memcpy(time, ram + e + kind->clock, 8);
            if (!(time[0] > 0.0f && time[1] >= 0.0f && time[1] < time[0])) continue;
            strength = 1.0f - time[1] / time[0], strength *= strength;
        }
        std::memcpy(pos, ram + e + 0x80, 12), std::memcpy(&size, ram + e + 0x9C, 4);
        std::memcpy(a, ram + e + kind->first, 12), std::memcpy(b, ram + e + kind->second, 12);
        EffectLight l{};
        bool ok = std::isfinite(size) && size > 0.0f && size < 60.0f;
        for (int k = 0; k < 3; ++k) {
            l.pos[k] = pos[k], l.rgb[k] = (a[k] + b[k]) / 510.0f;
            ok = ok && std::isfinite(pos[k]) && a[k] >= 0.0f && a[k] <= 256.0f && b[k] >= 0.0f && b[k] <= 256.0f;
        }
        if (!ok || (kind->clock && std::any_of(std::begin(kBlows), std::end(kBlows), [&](const auto &c) { return a[0] == c[0] && a[1] == c[1] && a[2] == c[2]; }))) continue;
        l.strength = strength;
        const bool soul = !halo && std::equal(a, a + 3, kSoul);
        if (soul) std::copy_n(kSoulBlue, 3, l.rgb), l.strength = strength = kSoulStrength;
        const float top = std::max({l.rgb[0], l.rgb[1], l.rgb[2]}), low = std::min({l.rgb[0], l.rgb[1], l.rgb[2]});
        if (top < 0.35f || (top - low) < 0.2f * top) continue;  // embers in the dark; smoke, dust
        if (flames && !kind->clock && l.rgb[0] >= l.rgb[1] && l.rgb[1] > l.rgb[2] && (halo || l.rgb[0] > 1.5f * l.rgb[2])) {
            const bool lantern = halo || std::any_of(std::begin(kLanterns), std::end(kLanterns), [&](const float *c) { return std::equal(a, a + 3, c); });
            flame({{pos[0], pos[1], pos[2]}, lantern ? -size : size});
        }
        if (halo)  // the sprite is whiter than its light: this makes the halo of a torch the colour of the level's own torch lamps
            for (float &c : l.rgb) c *= std::sqrt(c);
        l.radius = std::clamp((halo ? 8.0f : 5.0f) * size, 12.0f, 30.0f);
        const float depth = camera[8] * pos[0] + camera[11] * pos[1] + camera[14] * pos[2] + camera[17];
        if (!(depth > -l.radius && depth < 150.0f + l.radius)) continue;  // behind the camera, or past where the light fades out
        bool lamp = false;
        for (int k = 0; k < lamps.count && !lamp; ++k)
            lamp = lamps.light[k].type == 2 && apart(lamps.light[k].pos, l.pos) < 0.5f * lamps.light[k].radius && alike(lamps.light[k].rgb, l.rgb);
        if (lamp) continue;
        const float weight = top * l.radius * strength;
        Group *with = std::find_if(g, g + n, [&](const Group &o) { return apart(o.l.pos, l.pos) < 6.0f && alike(o.l.rgb, l.rgb); });
        if (with == g + n) {
            if (n < 32) g[n++] = {l, weight};
            continue;
        }
        const float share = weight / (with->weight += weight);
        for (int k = 0; k < 3; ++k) with->l.pos[k] += (l.pos[k] - with->l.pos[k]) * share, with->l.rgb[k] += (l.rgb[k] - with->l.rgb[k]) * share;
        with->l.radius = std::max(with->l.radius, l.radius), with->l.strength = std::max(with->l.strength, l.strength);
    }
    const auto shows = [&](const Group &o) {
        const float z = camera[8] * o.l.pos[0] + camera[11] * o.l.pos[1] + camera[14] * o.l.pos[2] + camera[17];
        return o.l.strength * o.l.radius / (std::fabs(z) + 10.0f);
    };
    std::stable_sort(g, g + n, [&](const Group &a, const Group &b) { return shows(a) > shows(b); });
    n = std::min(n, kMaxEffects);
    for (int i = 0; i < n; ++i) out[i] = g[i].l;
    return n;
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
