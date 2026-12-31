// See light.hpp. The rules below (camera, end of the scene, pass parameters) are the ReX's own, from its gpu.cpp (aohook), minus the ambient
// occlusion setting and the older kinds of light. A pass cannot be taken back here, so a frame is lit once: at the trigger the last frames foretell.
#include "light.hpp"

#include "../gpu/luz.hpp"
#include "../luz_map.hpp"
#include "ps2/luz.hpp"
#include "ps2/memory.hpp"
#include "ps2/rexao.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace ps2::gs::light {
namespace {

std::string env(const char *name) { const char *v = std::getenv(name); return v ? v : ""; }

float env_float(const char *name, float fallback) {
    const std::string v = env(name);
    if (v.empty()) return fallback;
    char *end = nullptr;
    const float f = std::strtof(v.c_str(), &end);
    return end != v.c_str() && std::isfinite(f) ? f : fallback;
}

std::uint32_t fbits(float f) {
    std::uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

struct Camera {
    float fx = 0, fy = 0, cx = 0, cy = 0, offset = 0, k = 0;
    bool operator==(const Camera &) const = default;
};
Camera g_cam_seen;       // the last vblank's values
Camera g_cam;            // the values in use, when g_cam_ok
bool g_cam_ok = false;

bool plausible(const Camera &c) {
    for (float v : {c.fx, c.fy, c.cx, c.cy, c.offset, c.k})
        if (!std::isfinite(v)) return false;
    return c.cx == 2048.0f && c.cy == 2048.0f && c.fx >= 64.0f && c.fx <= 4096.0f && c.fy >= 32.0f && c.fy <= 4096.0f &&
           c.fy >= 0.15f * c.fx && c.fy <= 3.0f * c.fx && c.k >= 1.0e4f && c.k <= 1.0e8f && c.offset <= 0.0f && c.offset >= -65536.0f;
}

struct Pose {
    bool ok = false;
    double r[9] = {}, t[3] = {}, eye[3] = {};
};
Pose g_pose;
float g_pose_raw[luz::kPoseValues];  // LUZ-01: the same pose as read (R by columns, t, eye), the layout luz.hpp takes

void set_pose(const float *p) {
    std::memcpy(g_pose_raw, p, sizeof g_pose_raw);
    Pose n;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) n.r[3 * r + c] = p[3 * c + r];
    for (int i = 0; i < 3; ++i) n.t[i] = p[9 + i];
    bool finite = true;
    for (int i = 0; i < 12; ++i) finite = finite && std::isfinite(p[i]);
    if (finite) {
        double ortho = 0.0;
        for (int i = 0; i < 3; ++i) {
            double rt = 0.0;  // (R^T t)[i]
            for (int k = 0; k < 3; ++k) rt += n.r[3 * k + i] * n.t[k];
            // The eye of the matrix the picture is drawn with. The one the game keeps next to it (p + 12) trails it by up to 5 units for seconds after the camera turns.
            n.eye[i] = -rt, g_pose_raw[12 + i] = static_cast<float>(-rt);
            for (int j = 0; j < 3; ++j) {
                double s = i == j ? -1.0 : 0.0;  // (R^T R - I)[i][j]
                for (int k = 0; k < 3; ++k) s += n.r[3 * k + i] * n.r[3 * k + j];
                ortho = std::max(ortho, std::fabs(s));
            }
        }
        const double det = n.r[0] * (n.r[4] * n.r[8] - n.r[5] * n.r[7]) - n.r[1] * (n.r[3] * n.r[8] - n.r[5] * n.r[6]) +
                           n.r[2] * (n.r[3] * n.r[7] - n.r[4] * n.r[6]);
        n.ok = ortho < 2.0e-3 && std::fabs(det - 1.0) < 2.0e-3;
    }
    g_pose = n;
}

void set_camera(const float v[::ps2::luz::kCutValues]) {
    luz::latch();
    set_pose(v + 6);  // the projection below keeps its own rule: only its six values are compared
    const Camera c{v[0], v[1], v[2], v[3], v[4], v[5]};
    const bool stable = c == g_cam_seen;
    g_cam_seen = c;
    const bool ok = plausible(c);
    // wait for a second vblank with the same values. Not for the rays: the game slides its far plane for seconds when Maximo goes from one
    // part of a level to another, and with the old values the whole scene is rebuilt in the wrong place meanwhile
    if (ok && !stable && !luz::rt2()) return;
    g_cam_ok = ok;
    if (ok) g_cam = c;
}


luz::MapLights g_lights{};
float effect_strength() { static const float v = std::clamp(env_float("REX_LUZ_EFFECTS", 1.5f), 0.0f, 4.0f); return v * ::ps2::luz::get().effects / 100.0f; }  // 0: only the level's own lamps
struct Glow { luz::EffectLight light; float level = 0.0f; bool seen = false; };  // an effect's light, eased in and out so that none pops
Glow g_glow[2 * luz::kMaxEffects];
void ease_effects(const luz::EffectLight *now, int count) {
    for (Glow &g : g_glow) g.seen = false;
    for (int i = 0; i < count; ++i) {
        Glow *best = nullptr;
        float near = 8.0f;  // what an effect can move between two frames
        for (Glow &g : g_glow) {
            const float d = std::hypot(g.light.pos[0] - now[i].pos[0], g.light.pos[1] - now[i].pos[1], g.light.pos[2] - now[i].pos[2]);
            if (g.level > 0.0f && !g.seen && d < near) near = d, best = &g;
        }
        for (Glow &g : g_glow)
            if (!best && g.level <= 0.0f && !g.seen) best = &g;
        if (best) best->light = now[i], best->seen = true;
    }
    for (Glow &g : g_glow) {
        const float want = g.seen ? g.light.strength : 0.0f;
        g.level = want > g.level ? std::min(want, g.level + 0.2f) : std::max(want, g.level - 0.15f);
    }
}
struct Fire { luz::Flame at{}; float level = 0.0f; bool seen = false; };  // a flame that throws embers: only one that stays where it is
Fire g_fires[2 * luz::kMaxFlames];
luz::Flames g_flames{};  // all of them, this frame: what stands against a flame is lit by it (v[80..])
void ease_flames(const luz::Flames &now) {
    g_flames = now;
    for (Fire &f : g_fires) f.seen = false;
    for (int i = 0; i < now.count && i < luz::kMaxFlames; ++i) {
        const luz::Flame &n = now.at[i];
        if (n.size < 0.0f) continue;  // a lantern is closed: no embers
        Fire *free = nullptr, *same = nullptr;
        for (Fire &f : g_fires) {
            if (f.level > 0.0f && !f.seen && std::hypot(f.at.pos[0] - n.pos[0], f.at.pos[1] - n.pos[1], f.at.pos[2] - n.pos[2]) < 0.2f) same = &f;
            else if (f.level <= 0.0f && !f.seen && !free) free = &f;
        }
        if (Fire *f = same ? same : free) f->at = n, f->seen = true;
    }
    for (Fire &f : g_fires) f.level = std::clamp(f.level + (f.seen ? 0.02f : -0.04f), 0.0f, 1.0f);
}
int g_bright_count = 0;
float g_bright[::ps2::luz::kMaxBright][4];  // the host's own effects: lights without colour, that only keep the fog off what shines there (luz_fog)
float g_player[4] = {};  // where Maximo stands; [3]: 1 when known
int g_caster = 0;        // the light that throws his shadow: 0 the sun, 1 + i a lamp of the level, 100 + i an effect
float g_cast = 1.0f;     // its strength: down to 0 and up again when another light takes over, so that two never show
void choose_caster(float effects) {
    const auto shine = [](const float *pos, const float *rgb, float radius) {  // as luz_rt2_direct, for a surface that faces the light
        const float r = std::hypot(pos[0] - g_player[0], pos[1] - g_player[1], pos[2] - g_player[2]) / radius;
        if (!(r < 1.0f)) return 0.0f;
        return 0.82f * (1.0f - r * r * (3.0f - 2.0f * r)) / (1.0f + 2.0f * r * r) * std::clamp(std::max({rgb[0], rgb[1], rgb[2]}), 0.0f, 1.0f);
    };
    int want = 0;
    float top = 0.0f;
    const auto offer = [&](int id, float power) { if (power *= id == g_caster ? 1.3f : 1.0f; power > top) top = power, want = id; };  // the one in place keeps it when they are close
    if (g_lights.directional >= 0) { const float *c = g_lights.light[g_lights.directional].rgb; offer(0, 0.34f * std::clamp(std::max({c[0], c[1], c[2]}), 0.0f, 1.0f)); }
    for (int i = 0; i < g_lights.count && i < 32; ++i)
        if (const luz::MapLight &l = g_lights.light[i]; l.type == 2 && l.radius > 0.0f) offer(1 + i, shine(l.pos, l.rgb, l.radius));
    for (int i = 0; i < 2 * luz::kMaxEffects; ++i)  // not the flash of an explosion: it is over before a shadow has moved
        if (const Glow &g = g_glow[i]; g.seen && g.level >= 1.0f) offer(100 + i, effects * shine(g.light.pos, g.light.rgb, g.light.radius));
    if (want == g_caster) g_cast = std::min(1.0f, g_cast + 0.25f);
    else if ((g_cast -= 0.25f) <= 0.0f) g_cast = 0.0f, g_caster = want;
}
std::uint64_t g_frame = 0;
struct Scene { bool valid = false; std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0; int x0 = 0, y0 = 0, x1 = 0, y1 = 0; } g_scene;
// The water of the frame: the game paints a rippling texture into a square of its own (PWaterTexture) and draws the water, twice, with it.
struct WaterCorner { float x, y, w, a; };  // pixels of the GS, 1 / depth, 1 = opaque
std::vector<std::array<WaterCorner, 3>> g_water;
std::uint32_t g_water_texture = ~0u;
std::uint64_t g_water_painted = 0;  // by the play's own clock: the pause paints nothing and keeps the water
constexpr std::size_t kWaterMost = 1200;
std::uint32_t g_triggers = 0, g_predicted = 0, g_history[4] = {};
bool g_lit = false;  // this frame
bool g_refused = false;
::ps2::rexao::Settings g_ao;  // as latched at the last vertical blank
bool g_ao_on = false;
std::uint64_t g_game_frame = 0;  // the game's own count: its parity is the field's
std::uint64_t g_play_frame = 0;  // the same without the frames spent in the pause or the inventory: the fog and the particles stop there

bool ao_wanted();
void next_frame() {
    if (luz::debug_stats() && g_triggers)
        std::fprintf(stderr, "[luz] frame %llu: triggers %u predicted %u lit %d triangles %zu\n", static_cast<unsigned long long>(g_frame), g_triggers, g_predicted, g_lit, luz::tris().size());
    if (g_triggers) std::memmove(g_history + 1, g_history, sizeof g_history - sizeof g_history[0]), g_history[0] = g_triggers;
    std::uint32_t least = ~0u;
    for (std::uint32_t n : g_history) if (n) least = std::min(least, n);
    g_predicted = least == ~0u ? 0u : least;
    g_triggers = 0, g_lit = false;
    g_water.clear();
    g_ao = ::ps2::rexao::get(), g_ao_on = ao_wanted();
    ++g_frame;
}

bool trigger() {
    ++g_triggers;
    return !g_lit && g_triggers >= g_predicted;
}

float dice(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {  // 0 to 1, always the same for the same four
    std::uint32_t h = a * 374761393u + b * 668265263u + c * 2246822519u + d * 3266489917u;
    h = (h ^ (h >> 15)) * 2654435761u, h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFFFFu) / 16777215.0f;
}

// Embers over the fires and dust in the light of the lamps. Where each one is follows from the game's frame count alone, so they stop when the
// game does and need no memory. Here they are placed and sorted into tiles of the picture; a pixel only looks at those of its own tile
// (luz_specks in gerar_luz.py), none nearly everywhere. Behind the trees in job.map: a word a tile (first << 8 | how many), the lists, 8 floats each.
constexpr int kTile = 16, kSpeckMost = 384, kTileMost = 24;

void find_water(const Draw &d, const Corner *corners, int triangles) {
    const std::uint32_t fbp = (static_cast<std::uint32_t>(d.frame) & 0x1FFu) * 32u;
    const bool tme = (d.prim >> 4) & 1u, abe = (d.prim >> 6) & 1u, zmsk = (d.zbuf >> 32) & 1u, zte = (d.test >> 16) & 1u;
    if (!tme || !g_cam_ok || !g_pose.ok) return;
    if (fbp != g_scene.fbp && d.sx0 == 0 && d.sy0 == 0 && d.sx1 == d.sy1 && d.sx1 <= 255 && triangles > 64) g_water_texture = fbp, g_water_painted = g_play_frame;
    if (d.tbp != g_water_texture || fbp == g_water_texture || !abe || !zmsk || !zte || g_play_frame - g_water_painted > 4) return;
    const float ox = static_cast<float>(d.xyoffset & 0xFFFFu) / 16.0f, oy = static_cast<float>((d.xyoffset >> 32) & 0xFFFFu) / 16.0f;
    const auto off = luz::scene_offset();
    for (int i = 0; i < triangles && g_water.size() < kWaterMost; ++i, corners += 3) {
        std::array<WaterCorner, 3> t;
        float world[3][3];
        for (int k = 0; k < 3; ++k) {
            const Corner &c = corners[k];
            t[k] = {static_cast<float>(c.x) / 16.0f - ox, static_cast<float>(c.y) / 16.0f - oy, (static_cast<float>(c.z) - g_cam.offset) / g_cam.k, static_cast<float>(c.a) / 128.0f};
            const float z = 1.0f / std::max(t[k].w, 1e-6f), x = (t[k].x + off[0] - 2048.0f) / g_cam.fx * z, y = (t[k].y + off[1] - 2048.0f) / g_cam.fy * z;
            for (int j = 0; j < 3; ++j) world[k][j] = g_pose_raw[3 * j] * x + g_pose_raw[3 * j + 1] * y + g_pose_raw[3 * j + 2] * z;
        }
        const float area = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[1].y - t[0].y) * (t[2].x - t[0].x);
        if (std::fabs(area) < 0.05f) continue;
        float a[3], b[3];
        for (int j = 0; j < 3; ++j) a[j] = world[1][j] - world[0][j], b[j] = world[2][j] - world[0][j];
        const float n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        if (std::fabs(n[1]) < 0.85f * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])) continue;  // a fall mirrors nothing
        g_water.push_back(t);
    }
}

// The tiles, the lists and the triangles behind the trees in job.map, as the specks. False: no water in the picture
bool add_water(const Scene &s, Job &job, std::uint32_t *v) {
    if (g_water.empty()) return false;
    static std::vector<std::uint32_t> lists[(1024 / kTile + 1) * (1024 / kTile + 1)];
    const int cols = (s.x1 - s.x0) / kTile + 1, rows = (s.y1 - s.y0) / kTile + 1;
    std::size_t words = static_cast<std::size_t>(cols) * rows;
    for (int i = 0; i < cols * rows; ++i) lists[i].clear();
    for (std::size_t i = 0; i < g_water.size(); ++i) {
        auto &t = g_water[i];
        for (WaterCorner &c : t) c.x -= static_cast<float>(s.x0), c.y -= static_cast<float>(s.y0);
        const auto [x0, x1] = std::minmax({t[0].x, t[1].x, t[2].x});
        const auto [y0, y1] = std::minmax({t[0].y, t[1].y, t[2].y});
        for (int ty = std::max(0, static_cast<int>(std::floor(y0 / kTile))); ty <= std::min(rows - 1, static_cast<int>(std::floor(y1 / kTile))); ++ty)
            for (int tx = std::max(0, static_cast<int>(std::floor(x0 / kTile))); tx <= std::min(cols - 1, static_cast<int>(std::floor(x1 / kTile))); ++tx)
                if (auto &list = lists[ty * cols + tx]; list.size() < 255) list.push_back(static_cast<std::uint32_t>(i)), ++words;
    }
    const std::size_t base = job.map.size();
    std::uint32_t first = static_cast<std::uint32_t>(base) + static_cast<std::uint32_t>(cols * rows);
    job.map.resize(base + words);
    for (int i = 0; i < cols * rows; ++i) {
        job.map[base + i] = (first << 8) | static_cast<std::uint32_t>(lists[i].size());
        std::copy(lists[i].begin(), lists[i].end(), job.map.begin() + first), first += static_cast<std::uint32_t>(lists[i].size());
    }
    job.map.resize(first + g_water.size() * 12);
    std::memcpy(job.map.data() + first, g_water.data(), g_water.size() * sizeof g_water[0]);
    v[54] = static_cast<std::uint32_t>(base), v[55] = static_cast<std::uint32_t>(cols), v[56] = first;
    return true;
}

void specks(const Scene &s, float amount, const luz::MapLight *lamps, const float *own, int lamp_count, float off_x, float off_y, Job &job) {
    struct Speck { float x, y, z, rx, ry, rgb[3]; };
    static std::vector<Speck> all;
    static std::vector<std::uint32_t> lists[(1024 / kTile + 1) * (1024 / kTile + 1)];
    const int cols = (s.x1 - s.x0) / kTile + 1, rows = (s.y1 - s.y0) / kTile + 1;
    all.clear();
    for (int i = 0; i < cols * rows; ++i) lists[i].clear();
    const float *m = g_pose_raw;
    const auto add = [&](const float *p, float radius, const float *rgb, float light) {
        if (static_cast<int>(all.size()) >= kSpeckMost || light < 0.01f) return;
        const float x = m[0] * p[0] + m[3] * p[1] + m[6] * p[2] + m[9], y = m[1] * p[0] + m[4] * p[1] + m[7] * p[2] + m[10], z = m[2] * p[0] + m[5] * p[1] + m[8] * p[2] + m[11];
        if (z < 1.5f || z > 90.0f) return;
        const float px = radius * g_cam.fx / z, wide = std::max(px, 0.9f);  // never thinner than the game's own pixel: thinner ones twinkle as they move
        light *= px / wide * std::min(1.0f, (z - 1.5f) / 2.0f);
        const Speck k{2048.0f + g_cam.fx * x / z - s.x0 - off_x + 0.5f, 2048.0f + g_cam.fy * y / z - s.y0 - off_y + 0.5f, z, 1.0f / wide, g_cam.fx / (wide * g_cam.fy), {rgb[0] * light, rgb[1] * light, rgb[2] * light}};
        const float high = 1.0f / k.ry;
        const int x0 = std::max(0, static_cast<int>(std::floor((k.x - wide) / kTile))), x1 = std::min(cols - 1, static_cast<int>(std::floor((k.x + wide) / kTile)));
        const int y0 = std::max(0, static_cast<int>(std::floor((k.y - high) / kTile))), y1 = std::min(rows - 1, static_cast<int>(std::floor((k.y + high) / kTile)));
        if (x0 > x1 || y0 > y1) return;
        for (int ty = y0; ty <= y1; ++ty)
            for (int tx = x0; tx <= x1; ++tx)
                if (auto &list = lists[ty * cols + tx]; list.size() < kTileMost) list.push_back(static_cast<std::uint32_t>(all.size()));
        all.push_back(k);
    };
    const std::uint32_t frame = static_cast<std::uint32_t>(g_play_frame);
    const float now = static_cast<float>(frame % 1000000u), wind[2] = {0.008f, 0.0032f};
    static const float embers = std::clamp(env_float("REX_LUZ_EMBERS", 1.0f), 0.0f, 4.0f), dust = std::clamp(env_float("REX_LUZ_DUST", 1.0f), 0.0f, 4.0f);
    for (const Fire &f : g_fires) {
        if (f.level <= 0.0f || embers <= 0.0f) continue;
        const std::uint32_t id = fbits(std::round(f.at.pos[0] * 4.0f)) ^ (fbits(std::round(f.at.pos[2] * 4.0f)) << 7);
        const float size = std::clamp(f.at.size, 0.5f, 9.0f);
        const int slots = static_cast<int>(std::min(6.0f + 6.0f * size, 40.0f) * std::min(0.4f + 1.2f * amount, 1.6f));
        for (int i = 0; i < slots; ++i) {
            const std::uint32_t life = 80u + static_cast<std::uint32_t>(8.0f * size) + static_cast<std::uint32_t>(70.0f * dice(id, i, 1, 0)), t = frame + static_cast<std::uint32_t>(997.0f * dice(id, i, 2, 0)), turn = t / life;
            if (dice(id, i, turn, 3) < 0.35f) continue;  // some rest, so that they do not come at a beat
            const float age = static_cast<float>(t % life) / life, angle = 6.2832f * dice(id, i, turn, 4), start = 0.35f * size * dice(id, i, turn, 5);
            const float rise = (2.0f + 2.5f * dice(id, i, turn, 6)) * std::min(0.5f + 0.5f * size, 3.5f), sway = 0.5f * age * std::sin(angle + age * (5.0f + 5.0f * dice(id, i, turn, 7)));
            const float p[3] = {f.at.pos[0] + start * std::cos(angle) + sway + wind[0] * age * life * 1.5f, f.at.pos[1] + 0.2f * size + rise * age, f.at.pos[2] + start * std::sin(angle) + sway * 0.7f + wind[1] * age * life * 1.5f};
            const float rgb[3] = {1.0f, 0.62f - 0.42f * age, 0.22f - 0.2f * age};
            const float flicker = 0.75f + 0.25f * std::sin(now * (0.25f + 0.3f * dice(id, i, turn, 8)) + angle);
            add(p, 0.12f - 0.05f * age, rgb, 1.4f * embers * f.level * std::min(age * 8.0f, 1.0f) * std::min((1.0f - age) * 2.5f, 1.0f) * flicker * std::min(0.7f + 0.6f * amount, 1.3f));
        }
    }
    constexpr float kCell = 2.5f;
    const float *eye = m + 12, drift[3] = {wind[0] * now, 0.0f, wind[1] * now};
    const float *sun = g_lights.light[g_lights.directional].rgb;
    int cell[3];
    for (int k = 0; k < 3; ++k) cell[k] = static_cast<int>(std::floor((eye[k] - drift[k]) / kCell));
    for (int i = 0; dust > 0.0f && i < 13 * 13 * 13; ++i) {
        const int c[3] = {cell[0] + i % 13 - 6, cell[1] + i / 13 % 13 - 6, cell[2] + i / 169 - 6};
        const std::uint32_t a = static_cast<std::uint32_t>(c[0]), b = static_cast<std::uint32_t>(c[1]), d = static_cast<std::uint32_t>(c[2]);
        if (dice(a, b, d, 0) > 0.25f + 0.75f * amount) continue;
        const float turn = 6.2832f * dice(a, b, d, 1);
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = (c[k] + dice(a, b, d, 2 + k)) * kCell + drift[k] + 0.4f * std::sin(turn + 2.0f * k + now * (0.006f + 0.006f * dice(a, b, d, 5 + k)));
        const float away = std::hypot(p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]), edge = std::min({1.0f, (14.0f - away) / 4.0f, (away - 2.0f) / 2.0f});
        if (edge <= 0.0f || m[2] * p[0] + m[5] * p[1] + m[8] * p[2] + m[11] < 1.5f) continue;
        float rgb[3];
        for (int k = 0; k < 3; ++k) rgb[k] = std::isfinite(sun[k]) ? 0.10f * std::clamp(sun[k], 0.0f, 1.0f) : 0.0f;
        for (int l = 0; l < lamp_count; ++l) {
            const float r = std::hypot(lamps[l].pos[0] - p[0], lamps[l].pos[1] - p[1], lamps[l].pos[2] - p[2]) / lamps[l].radius;
            if (r >= 1.0f) continue;
            const float near = (1.0f - r) * (1.0f - r) * (own[l] > 0.0f ? own[l] : 1.0f);
            for (int k = 0; k < 3; ++k) rgb[k] += near * std::clamp(lamps[l].rgb[k], 0.0f, 1.0f);
        }
        const float glint = 0.65f + 0.35f * std::sin(turn * 3.0f + now * 0.03f);  // it turns in the light
        add(p, 0.035f + 0.03f * dice(a, b, d, 8), rgb, 1.3f * dust * edge * glint * std::min(0.5f + amount, 1.2f));
    }
    if (all.empty()) return;
    const std::size_t base = job.map.size();
    std::uint32_t first = static_cast<std::uint32_t>(base) + cols * rows, words = 0;
    for (int i = 0; i < cols * rows; ++i) words += static_cast<std::uint32_t>(lists[i].size());
    job.map.resize(first + words);
    for (int i = 0; i < cols * rows; ++i) {
        job.map[base + i] = (first << 8) | static_cast<std::uint32_t>(lists[i].size());
        std::copy(lists[i].begin(), lists[i].end(), job.map.begin() + first), first += static_cast<std::uint32_t>(lists[i].size());
    }
    job.map.resize(first + all.size() * 8);
    std::memcpy(job.map.data() + first, all.data(), all.size() * sizeof(Speck));
    float *v = job.light + 120;  // v[30]: where the tiles start, tiles in a row, where the specks start
    v[0] = static_cast<float>(base), v[1] = static_cast<float>(cols), v[2] = static_cast<float>(first), v[3] = 1.0f;
    static int told = 0;
    if (luz::debug_stats() && ++told % 60 == 1) {
        std::fprintf(stderr, "[luz] %zu specks, %u in tiles; fires", all.size(), words);
        for (const Fire &f : g_fires)
            if (f.level > 0.0f) std::fprintf(stderr, " (%.1f %.1f %.1f size %.1f level %.2f)", f.at.pos[0], f.at.pos[1], f.at.pos[2], f.at.size, f.level);
        std::fprintf(stderr, "\n");
    }
}

bool run(const Scene &s, std::uint32_t scale, Job &job) {
    if (!trigger() || luz::tris().empty() || !g_cam_ok || !g_pose.ok || !luz::frame_valid()) return false;
    const int w = s.x1 - s.x0 + 1, h = s.y1 - s.y0 + 1;
    if (w < 16 || h < 16 || w > 1024 || h > 1024) return false;
    luz::MapLight points[32];
    float glow[32] = {};  // the strength of an effect's light, which casts no rays; 0: a lamp of the level
    int point_count = 0, caster = 0;
    for (int i = 0; i < g_lights.count && i < 32; ++i) {
        luz::MapLight one[luz::kMaxPointLights];
        const luz::MapLights single{1, {g_lights.light[i]}, -1};
        if (luz::pick_points(single, one) == 1) points[point_count++] = g_lights.light[i], caster = g_caster == 1 + i ? point_count : caster;
    }
    const float effects = effect_strength();
    for (const Glow &g : g_glow)
        if (g.level * effects > 0.0f && point_count < 32) {
            luz::MapLight &m = points[point_count++] = luz::MapLight{2, {g.light.pos[0], g.light.pos[1], g.light.pos[2]}, {}, {}, g.light.radius};
            std::copy_n(g.light.rgb, 3, m.rgb), glow[point_count - 1] = g.level * effects, caster = g_caster == 100 + (&g - g_glow) ? point_count : caster;
        }
    for (int i = 0; i < g_bright_count && point_count < 24; ++i) {  // 24: the flames' own places follow
        points[point_count] = luz::MapLight{2, {g_bright[i][0], g_bright[i][1], g_bright[i][2]}, {}, {}, g_bright[i][3]};
        glow[point_count++] = 1.0f;
    }
    const bool luz_sun = g_lights.directional >= 0;
    if (!luz_sun) return false;  // the trees are built round the sun's box, as in the ReX
    const luz::Projection lp{g_cam.fx, g_cam.fy, g_cam.cx, g_cam.cy, g_cam.offset, g_cam.k};
    luz::LightBox box{};
    if (!luz::build_box(s.x0, s.y0, s.x1, s.y1, lp, g_pose_raw, g_lights.light[g_lights.directional].dir, luz::map_size(), box)) return false;
    {
        const auto t0 = std::chrono::steady_clock::now();
        luz::CacheStats cst;
        const std::vector<luz::Tri> &list = luz::rt2_list(s.x0, s.y0, s.x1, s.y1, lp, g_pose_raw, cst);
        const luz::BvhStats st = luz::build_bvh(list.data(), list.size(), job.map);
        static std::vector<std::uint32_t> lamp_bvh;  // the lamps' scenery: a second tree behind the first, its start in word 4
        if (cst.lamp_changed || lamp_bvh.empty()) luz::build_bvh(luz::lamp_list().data(), luz::lamp_list().size(), lamp_bvh);
        job.map[4] = static_cast<std::uint32_t>(job.map.size());
        job.map.insert(job.map.end(), lamp_bvh.begin(), lamp_bvh.end());
        static double sum = 0, top = 0;
        static int builds = 0;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        sum += ms, top = std::max(top, ms);
        if (++builds == 300) {
            std::fprintf(stderr, "[luz-rt2] frame %llu: %zu triangles, %.2f MiB, cpu avg %.3f ms max %.3f ms\n", static_cast<unsigned long long>(g_frame), st.tris, job.map.size() * 4 / 1048576.0, sum / builds, top);
            sum = top = 0, builds = 0;
        }
    }
    const std::uint32_t uw = static_cast<std::uint32_t>(w) * scale, uh = static_cast<std::uint32_t>(h) * scale, hw = (uw + 1) / 2, hh = (uh + 1) / 2;
    const std::uint32_t rows = h <= 256 ? 2u : 1u;  // a field picture: each of its rows stands for two displayed lines
    const float fade_start = env_float("REX_AO_FADE_START", 150.0f), fade_end = std::max(env_float("REX_AO_FADE_END", 400.0f), fade_start + 1.0f);
    job.fbp = s.fbp, job.zbp = s.zbp, job.width = uw, job.height = uh, job.cells = hw * hh;
        float *blk = job.light;
        std::fill_n(blk, 384, 0.0f);
        if (luz_sun) {
            for (int i = 0; i < 3; ++i) blk[i] = box.right[i], blk[4 + i] = box.up[i], blk[8 + i] = box.fwd[i];
            blk[3] = box.umin, blk[7] = box.vmin, blk[11] = box.wmin;
            blk[12] = box.texel, blk[13] = box.wmax, blk[14] = static_cast<float>(luz::map_size()), blk[15] = 1.0f;
        }
        // Calibration: the sun term is a ratio that is 1 where nothing shadows (the game already lights its scene), so the mean only moves by the points
        blk[16] = std::clamp(env_float("REX_LUZ_AMBIENT", 0.55f), 0.01f, 4.0f), blk[17] = std::clamp(env_float("REX_LUZ_SUN", 0.45f), 0.0f, 4.0f);
        blk[18] = std::clamp(env_float("REX_LUZ_POINT", 0.6f), 0.0f, 4.0f), blk[19] = static_cast<float>(point_count);
        blk[20] = luz::kShadowFar;
        if (luz::rt()) blk[21] = 1.0f, blk[22] = std::clamp(env_float("REX_LUZ_RT_BIAS", 0.1f), 0.0f, 10.0f);  // LUZ-RT: rays, their offset
        {  // LUZ-RT2 block (rexao.wgsl luz_rt2_*): v[5].w on; v[20] RT01 strength, intensity, radius, lamp size; v[21] sun cone (tan), ray offset, lamp clearance, shadowed lamps; v[22] GI on, rays per light, least lamp light worth rays, step
            blk[23] = 1.0f;
            blk[80] = std::clamp(env_float("REX_LUZ_RT2_AO", 0.9f), 0.0f, 2.0f), blk[81] = std::clamp(env_float("REX_LUZ_RT2_INTENSITY", 1.0f), 0.0f, 2.0f);
            blk[82] = std::clamp(env_float("REX_LUZ_RT2_RADIUS", 1.0f), 0.1f, 8.0f), blk[83] = std::clamp(env_float("REX_LUZ_RT2_LAMP", 0.35f), 0.0f, 4.0f);
            blk[84] = std::tan(std::clamp(env_float("REX_LUZ_RT2_SUN_DEG", 1.5f), 0.0f, 20.0f) * 3.14159265f / 180.0f);
            blk[85] = std::clamp(env_float("REX_LUZ_RT2_BIAS", 0.08f), 0.0f, 2.0f), blk[86] = std::clamp(env_float("REX_LUZ_RT2_CLEAR", 2.0f), 0.0f, 4.0f);
            blk[87] = std::clamp(env_float("REX_LUZ_RT2_LAMPS", 3.0f), 0.0f, 7.0f);
            const float bounce = static_cast<float>(::ps2::luz::get().bounce) / 50.0f;  // 50%: as it was before the setting; 100%: four times that
            blk[88] = std::clamp(env_float("REX_LUZ_RT2_GI", bounce <= 1.0f ? bounce : 3.0f * bounce - 2.0f), 0.0f, 8.0f), blk[89] = std::clamp(env_float("REX_LUZ_RT2_RAYS", 1.0f), 1.0f, 4.0f);
            blk[90] = std::clamp(env_float("REX_LUZ_RT2_MIN", 0.02f), 0.0f, 1.0f);
            blk[91] = env_float("REX_LUZ_RT2_STEP", 2.0f) >= 1.5f ? 2.0f : 1.0f;  // 2: the direct light traced on a quarter of the half-resolution cells
            blk[95] = std::clamp(env_float("REX_LUZ_RT2_DOM", 1.0f), 0.0f, 1.0f);  // v[23].w: how far a dominant lamp lifts the sun's shadow (0: both shadows)
            const ::ps2::luz::Settings look = ::ps2::luz::get();  // v[24] the picture's finish: bloom strength, least brightness that blooms, colour grading strength
            // up to 60% (the default) straight on the first scale; from there it climbs faster, to `top` at 100%
            const auto strength = [](int percent, float scale, float top) { const float v = percent * scale / 100.0f, mid = 60 * scale / 100.0f; return percent <= 60 ? v : mid + (top - mid) * (percent - 60) / 40.0f; };
            blk[96] = std::clamp(env_float("REX_LUZ_BLOOM", strength(look.bloom, 2.0f, 10.0f)), 0.0f, 12.0f), blk[97] = std::clamp(env_float("REX_LUZ_BLOOM_MIN", 0.4f), 0.0f, 0.95f);
            blk[99] = env_float("REX_LUZ_RT2_AO_STEP", 2.0f);  // v[24].w: 2 = occlusion and bounced light in every other cell, 1 = in all
            blk[98] = std::clamp(env_float("REX_LUZ_GRADE", strength(look.grade, 1.0f, 2.2f)), 0.0f, 4.0f);
            std::copy_n(g_player, 4, blk + 100);  // v[25], v[26]: the one light that throws Maximo's shadow
            blk[104] = static_cast<float>(caster), blk[105] = g_cast, blk[106] = env_float("REX_LUZ_EFFECT_CLEAR", 1.5f);
            blk[107] = std::clamp(env_float("REX_LUZ_FOG", look.fog / 60.0f), 0.0f, 4.0f);  // v[26].w, v[27], v[28] the fog (gerar_luz.py says which is which)
            static float ground = 0.0f;  // where Maximo stands, slowly: the fog does not jump with him
            if (g_player[3] > 0.0f) ground = std::fabs(g_player[1] - ground) > 30.0f ? g_player[1] : ground + 0.03f * (g_player[1] - ground);
            blk[108] = ground, blk[109] = env_float("REX_LUZ_FOG_HEIGHT", 3.0f), blk[110] = env_float("REX_LUZ_FOG_FAR", 0.005f), blk[111] = env_float("REX_LUZ_FOG_LOW", 0.018f);
            blk[112] = env_float("REX_LUZ_FOG_GLOW", 0.25f), blk[113] = env_float("REX_LUZ_FOG_START", 12.0f), blk[114] = env_float("REX_LUZ_FOG_GAIN", 1.6f), blk[115] = env_float("REX_LUZ_FOG_LEAST", 0.03f);
            const float wind = static_cast<float>(g_play_frame % 1000000u) * env_float("REX_LUZ_FOG_WIND", 0.02f);  // the game's own count: the fog stops when the game does
            blk[116] = wind, blk[117] = 0.4f * wind, blk[118] = env_float("REX_LUZ_FOG_BANKS", 1.0f), blk[119] = 9.0f;
            if (luz_sun)  // v[23] the sun's colour
                for (int k = 0; k < 3; ++k) blk[92 + k] = std::isfinite(g_lights.light[g_lights.directional].rgb[k]) ? g_lights.light[g_lights.directional].rgb[k] : 0.0f;
        }
        for (int i = 0; i < point_count; ++i) {
            float *lamp = blk + 128 + 8 * i;  // v[32..95] with the rays, v[6..19] without
            for (int k = 0; k < 3; ++k) lamp[k] = points[i].pos[k], lamp[4 + k] = points[i].rgb[k];
            lamp[3] = points[i].radius, lamp[7] = glow[i];
        }
        // The lamps of the level hang beside their lanterns and light only the side turned to them, the lantern itself least of all. So a flame lights what
        // is within its reach from all sides, without shadow: v[31].x how many, v[80 + 2i] where and how far, v[81 + 2i] the colour of its lamp
        static const float self = std::clamp(env_float("REX_LUZ_SELF", 2.2f), 0.0f, 8.0f);
        const int flames = self > 0.0f ? std::min(g_flames.count, 8) : 0;
        blk[124] = static_cast<float>(flames);
        // Depth of field: sharp up to a fight's distance behind Maximo, slowly blurred from there
        static float focus = 12.0f;
        if (g_player[3] > 0.0f) {
            const float *m = g_pose_raw, away = m[2] * g_player[0] + m[5] * g_player[1] + m[8] * g_player[2] + m[11];
            if (away > 0.0f) focus += 0.1f * (std::min(away, 40.0f) - focus);
        }
        blk[125] = std::clamp(env_float("REX_LUZ_DOF", ::ps2::luz::get().dof / 100.0f), 0.0f, 1.0f) * env_float("REX_LUZ_DOF_MOST", 3.0f);
        blk[126] = focus + env_float("REX_LUZ_DOF_START", 22.0f), blk[127] = 1.0f / std::max(env_float("REX_LUZ_DOF_RANGE", 90.0f), 1.0f);
        for (int i = 0; i < flames; ++i) {
            const luz::Flame &f = g_flames.at[i];
            float *v = blk + 320 + 8 * i, near = 8.0f;
            std::copy_n(f.pos, 3, v), v[3] = std::clamp(0.6f * std::fabs(f.size), 1.5f, 3.0f);
            v[4] = self, v[5] = 0.7f * self, v[6] = 0.4f * self;
            for (int k = 0; k < g_lights.count && k < 32; ++k)
                if (const luz::MapLight &l = g_lights.light[k]; l.type == 2)
                    if (const float d = std::hypot(l.pos[0] - f.pos[0], l.pos[1] - f.pos[1], l.pos[2] - f.pos[2]); d < near) {
                        near = d;
                        for (int c = 0; c < 3; ++c) v[4 + c] = self * std::clamp(l.rgb[c], 0.0f, 1.0f);
                    }
        }
        const float amount = std::clamp(env_float("REX_LUZ_PARTICLES", ::ps2::luz::get().particles / 100.0f), 0.0f, 1.0f);
        if (amount > 0.0f) specks(s, amount, points, glow, point_count, luz::scene_offset()[0], luz::scene_offset()[1], job);
    Record r{};
    std::uint32_t *v = r.v;
    v[5] = static_cast<std::uint32_t>(s.x0), v[6] = static_cast<std::uint32_t>(s.y0), v[7] = static_cast<std::uint32_t>(w), v[8] = static_cast<std::uint32_t>(h);
    v[9] = hw, v[10] = hh, v[14] = static_cast<std::uint32_t>(g_frame), v[15] = rows;
    v[16] = fbits(g_cam.k), v[17] = fbits(env_float("REX_AO_RADIUS_BASE", 1.0f)), v[18] = fbits(1.0f), v[20] = fbits(g_cam.fx), v[21] = fbits(fade_start), v[22] = fbits(fade_end);
    v[23] = fbits(16.0f * static_cast<float>(scale)), v[24] = fbits(std::clamp(env_float("REX_AO_CONTRAST", 1.0f), 0.25f, 4.0f));
    v[26] = fbits(g_cam.fy * static_cast<float>(rows)), v[28] = scale >= 4 ? 2u : 0u, v[30] = fbits(-g_cam.offset);
    for (int i = 0; i < 9; ++i) v[40 + i] = fbits(g_pose_raw[i]);
    for (int i = 0; i < 3; ++i) v[49 + i] = fbits(g_pose_raw[12 + i]);
    // PCSX2 puts the GS's x at the pixel's centre at every scale (its pixel j shows x = j / scale); the shader reckons (j + 0.5) / scale - 0.5
    const auto off = luz::scene_offset();
    const float centre = 0.5f - 0.5f / static_cast<float>(scale);
    v[52] = fbits(off[0] + centre), v[53] = fbits(off[1] + centre), v[60] = scale, v[62] = fbits(g_cam.fy);
    const float mirror = std::clamp(env_float("REX_LUZ_WATER", static_cast<float>(::ps2::luz::get().water) / 50.0f), 0.0f, 4.0f);
    const bool water = mirror > 0.0f && add_water(s, job, v);
    v[57] = fbits(mirror), v[58] = fbits(static_cast<float>(g_play_frame % 360000u) * 0.012f);
    job.records.clear(), job.passes.clear();
    const auto pass = [&](Program p, std::uint32_t threads_x, std::uint32_t threads_y, std::uint32_t mode) {
        r.v[13] = mode;
        job.records.push_back(r);
        job.passes.push_back({p, (threads_x + 7) / 8, (threads_y + 7) / 8, static_cast<std::uint32_t>(job.records.size() - 1)});
    };
    pass(kDepth, hw, hh, 0);
    pass(kTrace, blk[99] > 1.5f ? (hw + 1) / 2 : hw, hh, 0);
    if (blk[91] > 1.5f) pass(kTrace, (hw + 1) / 2, (hh + 1) / 2, 2);  // the direct light on the even cells, after the pass above marked them all unknown
    for (std::uint32_t mode = 0; mode < 4; ++mode) pass(kBlur, hw, hh, mode);
    for (std::uint32_t mode = 0; blk[96] > 0.0f && mode < 3; ++mode) pass(kBloom, (hw + 3) / 4, (hh + 3) / 4, mode);
    if (blk[107] > 0.0f) pass(kBloom, 1, 1, 3);  // the fog's colour
    pass(kApply, uw, uh, 0);
    if (water) pass(kWater, hw, hh, 0), pass(kWater, uw, uh, 1);
    for (std::uint32_t mode = 0; blk[125] > 0.0f && mode < 3; ++mode) pass(kDof, mode < 2 ? hw : uw, mode < 2 ? hh : uh, mode);
    g_lit = true;
    return true;
}

// the angle of R_now R_before^T in degrees; each R is first made orthonormal (one Gram-Schmidt pass over its columns: the arccos of
// the trace amplifies the game's 1e-4 error)
double rotation_degrees(const Pose &a, const Pose &b) {
    const auto ortho = [](const double *r, double *o) {
        double c0[3] = {r[0], r[3], r[6]}, c1[3] = {r[1], r[4], r[7]};
        const double l0 = std::sqrt(c0[0] * c0[0] + c0[1] * c0[1] + c0[2] * c0[2]);
        for (double &x : c0) x /= l0;
        const double d = c1[0] * c0[0] + c1[1] * c0[1] + c1[2] * c0[2];
        for (int i = 0; i < 3; ++i) c1[i] -= d * c0[i];
        const double l1 = std::sqrt(c1[0] * c1[0] + c1[1] * c1[1] + c1[2] * c1[2]);
        for (double &x : c1) x /= l1;
        const double c2[3] = {c0[1] * c1[2] - c0[2] * c1[1], c0[2] * c1[0] - c0[0] * c1[2], c0[0] * c1[1] - c0[1] * c1[0]};
        for (int i = 0; i < 3; ++i) o[3 * i] = c0[i], o[3 * i + 1] = c1[i], o[3 * i + 2] = c2[i];
    };
    double ra[9], rb[9];
    ortho(a.r, ra);
    ortho(b.r, rb);
    double trace = 0.0;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) trace += ra[3 * i + k] * rb[3 * i + k];  // tr(Ra Rb^T)
    return std::acos(std::clamp((trace - 1.0) * 0.5, -1.0, 1.0)) * 180.0 / 3.14159265358979323846;
}

// The ReX's ambient occlusion (SSAO, GTAO, the temporal filter), its gpu.cpp's run() without the investigation switches. It runs at the
// light's trigger, not the frame's first as in the ReX (at 60 Hz the first of four comes before the scenery: nothing darkened), and only while the
// light is off (the light has its own occlusion).
struct Before {  // what the last frame that ran the temporal filter looked like; any difference voids the history
    bool have = false;
    std::uint64_t frame = 0;
    Pose pose;
    Camera cam;
    float phase = 0.0f;
    std::uint32_t same[13] = {};  // settings and geometry
};

bool run_ao(const Scene &s, std::uint32_t scale, Job &job) {
    using namespace ::ps2::rexao;
    const Settings &set = g_ao;
    if (!trigger() || !g_cam_ok) return false;
    const int w = s.x1 - s.x0 + 1, h = s.y1 - s.y0 + 1;
    if (w < 16 || h < 16 || w > 1024 || h > 1024) return false;
    g_lit = true;
    const std::uint32_t uw = static_cast<std::uint32_t>(w) * scale, uh = static_cast<std::uint32_t>(h) * scale, hw = (uw + 1) / 2, hh = (uh + 1) / 2;
    const std::uint32_t rows = h <= 256 ? 2u : 1u;  // a field picture: each of its rows stands for two displayed lines
    const std::uint32_t debug = static_cast<std::uint32_t>(set.debug);
    const bool gtao = set.mode == Mode::gtao, high = set.quality == Quality::high, temporal = set.temporal && debug != 1u;
    const float fade_start = env_float("REX_AO_FADE_START", 150.0f), fade_end = std::max(env_float("REX_AO_FADE_END", 400.0f), fade_start + 1.0f);
    job.fbp = s.fbp, job.zbp = s.zbp, job.width = uw, job.height = uh, job.cells = hw * hh;
    std::fill_n(job.light, 384, 0.0f);
    job.map.assign(8, 0u);
    job.records.clear(), job.passes.clear();
    Record r{};
    std::uint32_t *v = r.v;
    v[5] = static_cast<std::uint32_t>(s.x0), v[6] = static_cast<std::uint32_t>(s.y0), v[7] = static_cast<std::uint32_t>(w), v[8] = static_cast<std::uint32_t>(h);
    v[9] = hw, v[10] = hh, v[11] = set.quality == Quality::low ? 8u : high ? 16u : 12u, v[12] = debug, v[14] = static_cast<std::uint32_t>(g_game_frame), v[15] = rows;
    v[16] = fbits(g_cam.k), v[17] = fbits(env_float("REX_AO_RADIUS_BASE", 1.0f) * static_cast<float>(set.radius) / 100.0f), v[18] = fbits(static_cast<float>(set.intensity) / 100.0f);
    v[19] = fbits(gtao ? std::clamp(env_float("REX_AO_GTAO_STRENGTH", 0.9f), 0.0f, 2.0f) : env_float("REX_AO_BIAS", 0.08f));
    v[20] = fbits(g_cam.fx), v[21] = fbits(fade_start), v[22] = fbits(fade_end), v[23] = fbits(16.0f * static_cast<float>(scale));
    v[24] = fbits(std::clamp(env_float("REX_AO_CONTRAST", 1.0f), 0.25f, 4.0f)), v[25] = gtao ? temporal ? 24u : 8u : 0u;
    v[26] = fbits(g_cam.fy * static_cast<float>(rows)), v[27] = fbits(std::sin(std::clamp(env_float("REX_AO_ANGLE_BIAS", 10.0f), 0.0f, 60.0f) * 3.14159265f / 180.0f));
    v[28] = !gtao && scale >= 4 ? 2u : 0u, v[30] = fbits(-g_cam.offset);
    if (gtao) v[32] = fbits(5.5f), v[33] = 8u;  // its thinner lines take a wider filter
    v[60] = scale;
    const auto pass = [&](Program p, std::uint32_t threads_x, std::uint32_t threads_y, std::uint32_t mode) {
        r.v[13] = mode;
        job.records.push_back(r);
        job.passes.push_back({p, (threads_x + 7) / 8, (threads_y + 7) / 8, static_cast<std::uint32_t>(job.records.size() - 1)});
    };
    if (debug != 1u) {
        pass(kDepth, hw, hh, 0);
        pass(gtao ? kAoGtao : kAoMain, hw, hh, 0);
        for (int i = gtao ? high ? 3 : 2 : high ? 2 : 1; i > 0; --i) pass(kAoBlur, hw, hh, 0), pass(kAoBlur, hw, hh, 1);
    }
    if (temporal) {
        static Before was;
        static std::uint32_t ping = 0;  // which of the two history planes (4/5, their depth 6/7) is read; the other is written
        const std::uint32_t same[13] = {static_cast<std::uint32_t>(set.mode), static_cast<std::uint32_t>(set.quality), static_cast<std::uint32_t>(set.intensity),
                                        static_cast<std::uint32_t>(set.radius), debug, v[5], v[6], v[7], v[8], rows, s.zbp, scale, hw};
        const Pose &now = g_pose, &old = was.pose;
        double moved = 0.0;
        for (int i = 0; i < 3; ++i) moved += (now.eye[i] - old.eye[i]) * (now.eye[i] - old.eye[i]);
        const bool valid = was.have && was.frame + 1 == g_game_frame && std::memcmp(same, was.same, sizeof same) == 0 && now.ok && old.ok &&
                           std::sqrt(moved) <= 1.0 && rotation_degrees(now, old) <= 10.0 && g_cam == was.cam;
        // M = R_before R_now^T and b = t_before - M t_now: the view position now -> the view position before
        double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, b[3] = {};
        if (now.ok && old.ok) {
            for (int i = 0; i < 3; ++i)
                for (int c = 0; c < 3; ++c) {
                    m[3 * i + c] = 0.0;
                    for (int k = 0; k < 3; ++k) m[3 * i + c] += old.r[3 * i + k] * now.r[3 * c + k];
                }
            for (int i = 0; i < 3; ++i) b[i] = old.t[i] - (m[3 * i] * now.t[0] + m[3 * i + 1] * now.t[1] + m[3 * i + 2] * now.t[2]);
        }
        const float phase = rows == 2u && (g_game_frame & 1u) ? 0.5f : 0.0f;  // the picture of an odd field sits half a row lower
        v[36] = 1u, v[37] = fbits(std::clamp(env_float("REX_AO_TEMPORAL_ALPHA", 0.15f), 0.02f, 1.0f)), v[38] = fbits(phase), v[39] = fbits(was.phase);
        for (int i = 0; i < 9; ++i) v[40 + i] = fbits(static_cast<float>(m[i]));
        for (int i = 0; i < 3; ++i) v[49 + i] = fbits(static_cast<float>(b[i]));
        v[52] = fbits(was.cam.fx), v[53] = fbits(was.cam.fy), v[54] = valid ? 1u : 0u, v[55] = 2u;
        v[56] = 4u + ping, v[57] = 5u - ping, v[58] = 6u + ping, v[59] = 7u - ping;
        // the ReX's record keeps the clamp margin in word 60, which here is the scale (gerar_luz.py moves the margin to 29)
        v[29] = fbits(std::clamp(env_float("REX_AO_TEMPORAL_MARGIN", 0.02f), 0.0f, 1.0f)), v[61] = fbits(0.01f), v[62] = fbits(g_cam.fy);
        pass(kAoTemporal, hw, hh, 0);
        was.have = true, was.frame = g_game_frame, was.pose = now, was.cam = g_cam, was.phase = phase;
        std::memcpy(was.same, same, sizeof same);
        ping = 1u - ping;
    }
    pass(kAoApply, uw, uh, 0);
    return true;
}

bool run_wanted(const Scene &s, std::uint32_t scale, Job &job) { return luz::enabled() ? run(s, scale, job) : g_ao_on && run_ao(s, scale, job); }

struct Pack { float camera[::ps2::luz::kCutValues]; luz::MapLights lights; std::uint64_t frame, play_frame; int effect_count; luz::EffectLight effects[luz::kMaxEffects]; float player[4]; luz::Flames flames; int bright_count; float bright[::ps2::luz::kMaxBright][4]; };
static_assert(sizeof(Pack) <= 2304);  // gs.cpp carries it in pack[2304]
bool ao_wanted() { const auto s = ::ps2::rexao::get(); return s.mode != ::ps2::rexao::Mode::off || s.debug != ::ps2::rexao::Debug::none; }

}  // namespace

bool on() { return (luz::enabled() || g_ao_on) && !g_refused; }
bool wanted(std::uint32_t p) {  // the switches themselves
    if (p == kDepth) return ::ps2::luz::enabled() || ao_wanted();
    if (p < kAoMain) return ::ps2::luz::enabled();
    const auto s = ::ps2::rexao::get();
    return !::ps2::luz::enabled() && ao_wanted() && (p == kAoMain ? s.mode != ::ps2::rexao::Mode::gtao : p == kAoGtao ? s.mode == ::ps2::rexao::Mode::gtao : p != kAoTemporal || s.temporal);
}
bool smaa() { return (::ps2::video_options() & ::ps2::kVideoSMAA) != 0; }
void refused() { g_refused = true; }
void classic() { g_refused = false, ::ps2::luz::set_renderer_ready(false); }

std::uint32_t sample(std::uint8_t *out, std::uint32_t room) {
    Pack p{};
    if ((!::ps2::luz::enabled() && !ao_wanted()) || room < sizeof p) return 0;
    p.frame = ::ps2::frame_count();
    static std::uint64_t last = 0, held = 0;
    std::uint32_t menu = 0, level = 0;  // 1 the pause, 2 the inventory; it keeps its value after a quit, when no level is loaded (host/maximo_menu_mouse.cpp)
    std::memcpy(&menu, PS2_RAM + 0x32D1ECu, 4), std::memcpy(&level, PS2_RAM + 0x3455D4u, 4);
    if (p.frame < last) held = 0;  // a state was loaded
    else if (level && (menu == 1 || menu == 2)) held += p.frame - last;
    last = p.frame, p.play_frame = p.frame - std::min(held, p.frame);
    float *c = p.camera;
    if (!::ps2::luz::cut_camera(c)) {
        static constexpr std::uint32_t kAt[6] = {0x313780u, 0x313794u, 0x3137A0u, 0x3137A4u, 0x3137A8u, 0x3137B8u}, kPose[5] = {0x313800u, 0x313810u, 0x313820u, 0x313830u, 0x313840u};
        for (int i = 0; i < 6; ++i) std::memcpy(c + i, PS2_RAM + kAt[i], 4);
        for (int i = 0; i < 5; ++i) std::memcpy(c + 6 + 3 * i, PS2_RAM + kPose[i], 12);
    }
    p.lights.directional = -1;
    luz::parse_lights(PS2_RAM, kRamSize, p.lights);
    // a level indoors has lamps and no sun, and everything here is built round one: a light from straight above, with no colour, for the shadows alone
    if (luz::MapLights &l = p.lights; l.directional < 0 && l.count > 0 && l.count < static_cast<int>(std::size(l.light))) {
        l.light[l.count] = luz::MapLight{3, {}, {0.05f, -1.0f, 0.08f}, {}, 0.0f};
        l.directional = l.count++;
    }
    if (::ps2::luz::enabled()) p.effect_count = luz::effect_lights(PS2_RAM, kRamSize, p.camera, p.lights, p.effects, &p.flames), p.bright_count = ::ps2::luz::take_bright(p.bright);
    std::uint32_t at = 0;  // Camera at 32CED0, its CameraFollow, the position it follows: Maximo's
    std::memcpy(&at, PS2_RAM + 0x32CED0u + 188u, 4);
    if (at && at < kRamSize - 0x200u && !(at & 3)) {
        std::memcpy(&at, PS2_RAM + at + 0x180u, 4);
        if (at && at < kRamSize - 16u && !(at & 3)) std::memcpy(p.player, PS2_RAM + at, 12), p.player[3] = std::isfinite(p.player[0] + p.player[1] + p.player[2]) ? 1.0f : 0.0f;
    }
    std::memcpy(out, &p, sizeof p);
    return sizeof p;
}

void vblank(const void *pack, std::uint32_t bytes) {
    next_frame();
    Pack p{};
    p.lights.directional = -1;
    if (bytes == sizeof p) std::memcpy(&p, pack, sizeof p);
    g_game_frame = p.frame, g_play_frame = p.play_frame;
    set_camera(p.camera);
    if (std::memcmp(&g_lights, &p.lights, sizeof p.lights) != 0) luz::new_level(p.lights);
    g_lights = p.lights;
    ease_effects(p.effects, p.effect_count);
    ease_flames(p.flames);
    std::copy_n(p.player, 4, g_player);
    g_bright_count = p.bright_count, std::copy_n(&p.bright[0][0], 4 * ::ps2::luz::kMaxBright, &g_bright[0][0]);
    choose_caster(effect_strength());
    ::ps2::luz::set_renderer_ready(!g_refused && luz::enabled() && g_lights.directional >= 0 && g_cam_ok && g_pose.ok);
}

bool before(const Draw &d, std::uint32_t scale, Job &job) {
    const std::uint32_t prim = static_cast<std::uint32_t>(d.prim) & 7u, fbp = (static_cast<std::uint32_t>(d.frame) & 0x1FFu) * 32u, zbp = (static_cast<std::uint32_t>(d.zbuf) & 0x1FFu) * 32u;
    const std::uint32_t fbw = static_cast<std::uint32_t>(d.frame >> 16) & 63u, fpsm = static_cast<std::uint32_t>(d.frame >> 24) & 63u, zpsm = 0x30u | (static_cast<std::uint32_t>(d.zbuf >> 24) & 15u);
    const bool tme = (d.prim >> 4) & 1u, abe = (d.prim >> 6) & 1u, zmsk = (d.zbuf >> 32) & 1u, zte = (d.test >> 16) & 1u, ate = d.test & 1u;
    const std::uint32_t ztst = static_cast<std::uint32_t>(d.test >> 17) & 3u, atst = static_cast<std::uint32_t>(d.test >> 1) & 7u, afail = static_cast<std::uint32_t>(d.test >> 12) & 3u;
    Scene &sc = g_scene;
    const bool same = sc.valid && zbp == sc.zbp && fbp == sc.fbp;
    // B: the Z clear that ends the 3D scene
    if (same && prim == 6 && zte && ztst == 1 && !zmsk && ate && atst == 0 && afail == 2) {
        const long long area = static_cast<long long>(d.maxx - d.minx + 1) * (d.maxy - d.miny + 1), scene = static_cast<long long>(sc.x1 - sc.x0 + 1) * (sc.y1 - sc.y0 + 1);
        if (area * 10 >= scene * 9) {
            const bool due = run_wanted(sc, scale, job);
            luz::background_done(true);
            sc.valid = false;
            return due;
        }
    }
    // D: a distortion of the whole screen that clears the Z on its way
    if (same && prim == 4 && zte && ztst == 1 && !zmsk && tme && abe && d.tbp != sc.fbp && d.tbw == sc.fbw && d.tpsm <= 1u) {
        const bool due = run_wanted(sc, scale, job);
        luz::background_done(true);
        sc.valid = false;
        return due;
    }
    // A, C: the scene's depth is about to be read as a texture or overwritten as colour
    if (sc.valid && ((tme && d.tbp == sc.zbp) || (fbp == sc.zbp && fpsm < 0x30u))) return run_wanted(sc, scale, job);
    // the scene: depth-tested 3D that writes a 24/32-bit depth into a 24/32-bit colour buffer
    if (zte && !zmsk && ztst >= 2 && fpsm <= 1u && (zpsm == 0x30u || zpsm == 0x31u)) {
        if (!same) sc = Scene{true, fbp, fbw, fpsm, zbp, zpsm, d.sx0, d.sy0, d.sx1, d.sy1};
        else sc.x0 = std::min(sc.x0, d.sx0), sc.y0 = std::min(sc.y0, d.sy0), sc.x1 = std::max(sc.x1, d.sx1), sc.y1 = std::max(sc.y1, d.sy1);
    }
    return false;
}

void collect(const Draw &d, const Corner *corners, int triangles) {
    static State st{};
    st.prim = d.prim & ~(1ull << 9), st.prmodecont = 1;  // context 1 holds this draw's registers
    Context &c = st.ctx[0];
    c.frame = d.frame, c.zbuf = d.zbuf, c.test = d.test, c.xyoffset = d.xyoffset;
    if (!luz::enabled()) return;  // the occlusion needs no triangles
    find_water(d, corners, triangles);
    const luz::Projection p{g_cam.fx, g_cam.fy, g_cam.cx, g_cam.cy, g_cam.offset, g_cam.k};
    for (int i = 0; i < triangles; ++i, corners += 3) {
        Vertex v[3]{};
        for (int k = 0; k < 3; ++k) v[k].x = corners[k].x, v[k].y = corners[k].y, v[k].z = corners[k].z;
        luz::collect(st, v, 3, g_frame, g_cam_ok && g_pose.ok, p, g_pose_raw);
    }
}

bool is_mark(std::uint64_t value) { return (value & ~0xFFull) == ::ps2::luz::kLayerMark; }
void nop(std::uint64_t value) { luz::set_layer(static_cast<int>(value & 0xFFu)); }

}  // namespace ps2::gs::light
