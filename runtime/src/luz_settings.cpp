// LUZ-01: the dynamic light's switch: the host writes it, the renderer and the shadow hook (host/maximo_camera.cpp) read it.
#include "ps2/luz.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <string_view>

namespace ps2::luz {
namespace {
std::atomic<bool> g_on{false}, g_ready{false};
std::atomic<int> g_bloom{0}, g_grade{0}, g_fog{0}, g_particles{0}, g_effects{100}, g_dof{0}, g_bounce{50}, g_water{50};

int forced() {  // REX_LUZ: 0, 1, or -1 (not set to either)
    static const int v = [] {
        const char *e = std::getenv("REX_LUZ");
        const std::string_view s = e ? e : "";
        return s == "1" ? 1 : s == "0" ? 0 : -1;
    }();
    return v;
}
}  // namespace

void set(const Settings &s) {
    g_on.store(s.on, std::memory_order_relaxed);
    g_bloom.store(s.bloom, std::memory_order_relaxed), g_grade.store(s.grade, std::memory_order_relaxed), g_fog.store(s.fog, std::memory_order_relaxed), g_particles.store(s.particles, std::memory_order_relaxed), g_effects.store(s.effects, std::memory_order_relaxed), g_dof.store(s.dof, std::memory_order_relaxed), g_bounce.store(s.bounce, std::memory_order_relaxed), g_water.store(s.water, std::memory_order_relaxed);
}
Settings get() { return {g_on.load(std::memory_order_relaxed), g_bloom.load(std::memory_order_relaxed), g_grade.load(std::memory_order_relaxed), g_fog.load(std::memory_order_relaxed), g_particles.load(std::memory_order_relaxed), g_effects.load(std::memory_order_relaxed), g_dof.load(std::memory_order_relaxed), g_bounce.load(std::memory_order_relaxed), g_water.load(std::memory_order_relaxed)}; }
namespace {
float g_bright[kMaxBright][4];
int g_bright_count = 0, g_bright_left = 0;
}  // namespace
void set_bright(const float (*at)[4], int count) {
    g_bright_count = std::clamp(count, 0, kMaxBright), g_bright_left = 6;
    std::copy_n(&at[0][0], 4 * g_bright_count, &g_bright[0][0]);
}
int take_bright(float out[kMaxBright][4]) {
    if (!g_bright_left || !g_bright_count) return 0;
    --g_bright_left;
    std::copy_n(&g_bright[0][0], 4 * g_bright_count, &out[0][0]);
    return g_bright_count;
}
bool env_locked() { return forced() >= 0; }

bool enabled() {
    static const bool debug = std::getenv("REX_LUZ_DEBUG") != nullptr;
    return forced() >= 0 ? forced() == 1 : debug || get().on;
}

void set_renderer_ready(bool ready) { g_ready.store(ready, std::memory_order_relaxed); }
bool renderer_ready() { return g_ready.load(std::memory_order_relaxed); }

bool rt2_env() {
    static const bool on = [] {
        const auto is = [](const char *name, std::string_view v) { const char *e = std::getenv(name); return e && v == e; };
        return !is("REX_LUZ_RT2", "0") && !is("REX_LUZ_RT", "1") && !is("REX_LUZ_DEBUG", "mapa");
    }();
    return on;
}
namespace {
float g_cut[kCutValues];
bool g_cut_on = false;
}  // namespace
static std::atomic<bool> g_tilted{false};
void set_camera_tilted(bool tilted) { g_tilted.store(tilted, std::memory_order_relaxed); }
bool camera_tilted() { return g_tilted.load(std::memory_order_relaxed); }
void set_cut_camera(const float *values) {
    if ((g_cut_on = values != nullptr)) std::copy(values, values + kCutValues, g_cut);
}
bool cut_camera(float out[kCutValues]) {
    if (g_cut_on) std::copy(g_cut, g_cut + kCutValues, out);
    return g_cut_on;
}
namespace {
struct Range { std::uint32_t begin = 0, end = 0; int layer = 0; };
Range g_buffers[2], g_ranges[8];  // the game's two display list buffers; the stretches noted in them
int g_next_buffer = 0, g_next_range = 0;
constexpr std::uint32_t kPhysical = 0x01FFFFF0u;
}  // namespace
void mark_layer(int layer, std::uint32_t buffer, std::uint32_t buffer_end, std::uint32_t begin, std::uint32_t end) {
    const Range b{buffer & kPhysical, buffer_end & kPhysical, 0}, r{begin & kPhysical, end & kPhysical, layer};
    if (g_buffers[0].begin != b.begin && g_buffers[1].begin != b.begin) g_buffers[g_next_buffer++ & 1] = b;
    for (Range &o : g_ranges)
        if (o.begin < r.end && r.begin < o.end) o = Range{};  // an earlier frame's, never sent
    if (r.begin < r.end) g_ranges[g_next_range++ & 7] = r;
}
int layer_at(std::uint32_t address) {
    static Range *in = nullptr;  // the stretch the last tag was in: used up once the list leaves it
    const std::uint32_t a = address & kPhysical;
    if (!((a >= g_buffers[0].begin && a < g_buffers[0].end) || (a >= g_buffers[1].begin && a < g_buffers[1].end))) return -1;
    if (in && a >= in->begin && a < in->end) return in->layer;
    if (in) *in = Range{}, in = nullptr;
    for (Range &r : g_ranges)
        if (a >= r.begin && a < r.end) return in = &r, r.layer;
    return kLayerOther;
}

}  // namespace ps2::luz
