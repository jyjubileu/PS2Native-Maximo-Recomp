// LUZ-01: the frame's triangles in world space (see luz.hpp). Display-only: nothing here touches the game's memory.
#include "luz.hpp"
#include "ps2/luz.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

namespace ps2::gs::luz {
namespace {

std::vector<Tri> g_tris;
std::vector<std::uint8_t> g_layers;  // of each of g_tris
std::vector<Tri> g_sky, g_removed;  // the probe's: what the layer left out this frame, and the scene the draw order rule dropped
int g_layer = 0;
std::uint64_t g_frame = ~0ull, g_dropped = 0;
bool g_have = false, g_valid = false, g_logged_drop = false;
std::uint32_t g_fbp = 0, g_zbp = 0;
bool g_blend_run = false;  // the last triangles did not write Z
std::size_t g_last_size = 0, g_peak = 0;  // the longest the list was in the last frame and so far in this one
struct Kept {
    Tri t;
    std::uint64_t seen;  // the last frame it was drawn
    std::uint8_t layer;
};
std::vector<Kept> g_cache;  // rt2_list's
std::array<float, 2> g_offset{};
// Round 5: the scenery in reach of the level's lamps seen so far, by position: kept for the whole level once it stood still for kStillFrames.
struct Still {
    Tri t;
    float c[3], radius;  // centroid, and the distance to the farthest corner
    std::uint32_t lamps;  // bit per lamp of the level that reaches it
    std::uint64_t first, seen, view;  // frames: first drawn here, last drawn, last drawn in view (0: never)
    int next;  // in its cell's chain, or in the free chain; kFreeEntry
    bool used;
};
std::vector<Still> g_still;
std::vector<int> g_cells;  // hash of the cell -> first entry
int g_free = -1;
std::size_t g_still_count = 0;
MapLights g_level{};
constexpr float kCell = 2.0f, kSamePlace = 0.25f;  // (the rebuild from 1/16 pixel moves a corner by under 0.1 at 400 units)
constexpr std::uint32_t kCellMask = 0xFFFFu;

std::uint32_t cell_hash(int x, int y, int z) { return (static_cast<std::uint32_t>(x) * 73856093u ^ static_cast<std::uint32_t>(y) * 19349663u ^ static_cast<std::uint32_t>(z) * 83492791u) >> 4 & kCellMask; }
int cell_of(float v) { return static_cast<int>(std::floor(v / kCell)); }

void centroid(const Tri &t, float c[3]) {
    for (int k = 0; k < 3; ++k) c[k] = (t.p[0][k] + t.p[1][k] + t.p[2][k]) / 3.0f;
}

int find_still(const Tri &t, const float c[3]) {
    int lo[3], hi[3];
    for (int k = 0; k < 3; ++k) lo[k] = cell_of(c[k] - kSamePlace), hi[k] = cell_of(c[k] + kSamePlace);
    for (int x = lo[0]; x <= hi[0]; ++x)
        for (int y = lo[1]; y <= hi[1]; ++y)
            for (int z = lo[2]; z <= hi[2]; ++z)
                for (int i = g_cells[cell_hash(x, y, z)]; i >= 0; i = g_still[i].next) {
                    const float *a = &g_still[i].t.p[0][0], *b = &t.p[0][0];
                    int k = 0;
                    while (k < 9 && std::fabs(a[k] - b[k]) < kSamePlace) ++k;
                    if (k == 9) return i;
                }
    return -1;
}

void forget_still(int i) {
    Still &e = g_still[i];
    int *at = &g_cells[cell_hash(cell_of(e.c[0]), cell_of(e.c[1]), cell_of(e.c[2]))];
    while (*at != i) at = &g_still[*at].next;
    *at = e.next;
    e.used = false, e.next = g_free, g_free = i, --g_still_count;
}

std::uint32_t lamps_near(const float c[3], float radius) {  // bit per lamp whose light reaches the sphere
    std::uint32_t m = 0;
    for (int l = 0; l < g_level.count; ++l) {
        const MapLight &p = g_level.light[l];
        const float d[3] = {p.pos[0] - c[0], p.pos[1] - c[1], p.pos[2] - c[2]}, reach = p.radius + radius;
        if (p.type == 2 && d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < reach * reach) m |= 1u << l;
    }
    return m;
}

// Notes a triangle of the scenery that a lamp reaches. The known ones first (nearly all, thousands per frame). Its entry while it has not stood still yet:
// those want to know when they were last in view.
Still *see_still(const Tri &t) {
    float c[3];
    centroid(t, c);
    if (g_cells.empty()) g_cells.assign(kCellMask + 1u, -1);
    int i = find_still(t, c);
    if (i < 0) {
        float radius = 0.0f;
        for (const auto &p : t.p) radius = std::max(radius, std::hypot(p[0] - c[0], p[1] - c[1], p[2] - c[2]));
        const std::uint32_t lamps = lamps_near(c, radius);
        if (!lamps) return nullptr;
        if (g_free >= 0) i = g_free, g_free = g_still[i].next;
        else if (g_still.size() < kStillMax) i = static_cast<int>(g_still.size()), g_still.emplace_back();
        else return nullptr;  // full: this one stops no lamp's ray
        g_still[i] = {t, {c[0], c[1], c[2]}, radius, lamps, g_frame, g_frame, 0, 0, true};
        int &head = g_cells[cell_hash(cell_of(c[0]), cell_of(c[1]), cell_of(c[2]))];
        g_still[i].next = head, head = i, ++g_still_count;
    }
    Still &e = g_still[i];
    e.seen = g_frame;
    return e.seen - e.first <= kStillFrames ? &e : nullptr;
}
std::vector<Tri> g_lamp_list;
std::uint64_t g_lamp_key = 0;  // of what is in it
std::vector<std::uint8_t> g_out_layers;  // of each of rt2_list's

const Context &context(const State &s) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    return s.ctx[(attr >> 9) & 1u];
}

std::uint32_t fbp_of(const Context &c) { return (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u; }
std::uint32_t zbp_of(const Context &c) { return (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u; }

bool env_is(const char *name, const char *value) {
    const char *v = std::getenv(name);
    return v && std::strcmp(v, value) == 0;
}

bool probe_on() {
    static const bool on = env_is("REX_LUZ_RT2_PROBE", "1");
    return on;
}
bool order_rule() {  // round 3's, for the comparison
    static const bool on = rt2() && env_is("REX_LUZ_RT2_RULE", "3");
    return on;
}

enum Why { kOk, kPrim, kTest, kZmsk, kPsm, kPair, kWhyCount };
struct Stats {  // REX_LUZ_DEBUG=stats: one line per frame
    std::uint64_t arrived = 0, why[kWhyCount] = {}, invalid = 0, nan = 0, cap = 0, restarts = 0, kept = 0, offscreen = 0;
    struct Pair { std::uint32_t fbp, zbp; std::uint64_t n; } pair[8] = {};
    int pairs = 0;
} g_st;

bool stats_on() {
    static const bool on = env_is("REX_LUZ_DEBUG", "stats") || std::getenv("REX_LUZ_STATS") != nullptr;  // (the second one lets it run next to REX_LUZ_DEBUG=world)
    return on;
}

void stats_flush(std::uint64_t frame) {
    if (g_st.arrived) {
        std::fprintf(stderr, "[luz] stats frame %llu: arrived %llu rej prim %llu test %llu zmsk %llu psm %llu pair %llu, camera %llu nan %llu cap %llu, restarts %llu, offscreen %llu, final list %zu; pairs",
                     static_cast<unsigned long long>(frame), static_cast<unsigned long long>(g_st.arrived), static_cast<unsigned long long>(g_st.why[kPrim]), static_cast<unsigned long long>(g_st.why[kTest]),
                     static_cast<unsigned long long>(g_st.why[kZmsk]), static_cast<unsigned long long>(g_st.why[kPsm]), static_cast<unsigned long long>(g_st.why[kPair]), static_cast<unsigned long long>(g_st.invalid),
                     static_cast<unsigned long long>(g_st.nan), static_cast<unsigned long long>(g_st.cap), static_cast<unsigned long long>(g_st.restarts), static_cast<unsigned long long>(g_st.offscreen), g_tris.size());
        for (int i = 0; i < g_st.pairs; ++i) std::fprintf(stderr, " (fbp %u zbp %u: %llu)", g_st.pair[i].fbp, g_st.pair[i].zbp, static_cast<unsigned long long>(g_st.pair[i].n));
        std::fprintf(stderr, "\n");
    }
    g_st = Stats{};
}

Why why_not(const State &s, std::uint32_t scene_fbp, std::uint32_t scene_zbp) {
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(attr) & 7u;
    if (prim < 3 || prim > 5) return kPrim;  // triangle, strip, fan: no sprites (HUD, 2D), points or lines
    const Context &c = context(s);
    if (!((c.test >> 16) & 1u) || ((c.test >> 17) & 3u) < 2u) return kTest;  // ZTE with GEQUAL or GREATER (not ALWAYS, not NEVER)
    if ((c.zbuf >> 32) & 1u) return kZmsk;                                  // ZMSK: it does not write depth (transparencies, effects)
    const std::uint32_t fpsm = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu, zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    if (!(fpsm == PSMCT32 || fpsm == PSMCT24) || !(zpsm == PSMZ32 || zpsm == PSMZ24)) return kPsm;
    return fbp_of(c) == scene_fbp && zbp_of(c) == scene_zbp ? kOk : kPair;
}

}  // namespace

std::array<float, 3> to_world(float sx, float sy, std::uint32_t z, const Projection &p, const float pose[kPoseValues]) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double den = static_cast<double>(z) - p.offset;
    if (!(den > 0.0)) return {static_cast<float>(nan), static_cast<float>(nan), static_cast<float>(nan)};
    const double d = p.K / den;
    const double v[3] = {(sx - p.cx) / p.fx * d, (sy - p.cy) / p.fy * d, d};
    std::array<float, 3> w;
    for (int i = 0; i < 3; ++i) w[i] = static_cast<float>(pose[12 + i] + pose[3 * i] * v[0] + pose[3 * i + 1] * v[1] + pose[3 * i + 2] * v[2]);  // eye + R^T view
    return w;
}

std::array<float, 3> to_screen(const std::array<float, 3> &world, const Projection &p, const float pose[kPoseValues]) {
    const double dw[3] = {world[0] - pose[12], world[1] - pose[13], world[2] - pose[14]};
    double v[3];
    for (int r = 0; r < 3; ++r) v[r] = pose[r] * dw[0] + pose[3 + r] * dw[1] + pose[6 + r] * dw[2];  // R (world - eye)
    if (!(v[2] > 0.0)) return {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};
    return {static_cast<float>(p.cx + p.fx * v[0] / v[2]), static_cast<float>(p.cy + p.fy * v[1] / v[2]), static_cast<float>(p.K / v[2] + p.offset)};
}

bool eligible(const State &s, std::uint32_t scene_fbp, std::uint32_t scene_zbp) { return why_not(s, scene_fbp, scene_zbp) == kOk; }

void collect(const State &s, const Vertex *v, int count, std::uint64_t frame, bool valid, const Projection &proj, const float pose[kPoseValues]) {
    if (frame != g_frame) {
        if (stats_on()) stats_flush(g_frame);
        g_frame = frame;
        g_last_size = std::max(g_peak, g_tris.size()), g_peak = 0;
        g_tris.clear(), g_layers.clear();
        g_sky.clear(), g_removed.clear();
        g_have = false;
        g_blend_run = false;
        g_dropped = 0;
    }
    g_valid = valid;
    if (stats_on()) ++g_st.arrived;
    if (count < 3) return void(stats_on() ? ++g_st.why[kPrim] : 0);  // a sprite (2 vertices), a line or a point
    if (!valid) return void(stats_on() ? ++g_st.invalid : 0);
    const Context &c = context(s);
    const std::uint32_t fbp = fbp_of(c), zbp = zbp_of(c);
    const Why why = why_not(s, fbp, zbp);  // the basic filter, against the draw's own pair
    if (stats_on()) ++g_st.why[why];
    if (why == kZmsk) g_blend_run = true;
    if (why != kOk) return;
    if (g_blend_run) {  // solid drawing starts again after a run of blended triangles: the sky, solid then blended, comes before the scene
        g_blend_run = false;
        if (order_rule()) background_done(false);
    }
    if (stats_on()) {
        int k = 0;
        while (k < g_st.pairs && !(g_st.pair[k].fbp == fbp && g_st.pair[k].zbp == zbp)) ++k;
        if (k == g_st.pairs && k < 8) g_st.pair[g_st.pairs++] = {fbp, zbp, 0};
        if (k < 8) ++g_st.pair[k].n;
    }
    if (!g_have || fbp != g_fbp || zbp != g_zbp) {  // like rexao's scene: the latest pair wins, the list starts again
        if (stats_on() && g_have) ++g_st.restarts;
        g_have = true, g_fbp = fbp, g_zbp = zbp;
        g_tris.clear(), g_layers.clear();
        g_dropped = 0;
        g_offset = {static_cast<float>(c.xyoffset & 0xFFFFu) / 16.0f, static_cast<float>((c.xyoffset >> 32) & 0xFFFFu) / 16.0f};
    }
    if (g_tris.size() >= kMaxTris) {
        ++g_dropped;
        if (stats_on()) ++g_st.cap;
        if (!g_logged_drop) {
            g_logged_drop = true;
            std::fprintf(stderr, "[luz] more than %zu triangles in a frame (frame %llu): the rest are dropped\n", kMaxTris, static_cast<unsigned long long>(frame));
        }
        return;
    }
    Tri t;
    for (int i = 0; i < 3; ++i) {
        const auto w = to_world(static_cast<float>(v[i].x) / 16.0f, static_cast<float>(v[i].y) / 16.0f, v[i].z, proj, pose);
        if (!std::isfinite(w[0]) || !std::isfinite(w[1]) || !std::isfinite(w[2])) return void(stats_on() ? ++g_st.nan : 0);
        for (int k = 0; k < 3; ++k) t.p[i][k] = w[k];
    }
    const bool sky = g_layer == ::ps2::luz::kLayerSky;  // (never set without REX_LUZ_RT2=1)
    if (sky && probe_on()) g_sky.push_back(t);
    if (sky && !order_rule()) return;  // round 4: the sky goes with the eye and is no caster
    g_tris.push_back(t);
    g_layers.push_back(static_cast<std::uint8_t>(g_layer));
}

const std::vector<Tri> &tris() { return g_tris; }
void set_layer(int layer) { g_layer = layer; }
void new_level(const MapLights &l) {
    g_level = l;
    g_cache.clear(), g_still.clear(), g_cells.clear();
    g_free = -1, g_still_count = 0, g_lamp_key = 0;
}
const std::vector<Tri> &lamp_list() { return g_lamp_list; }
void background_done(bool z_cleared) {
    static const bool keep = env_is("REX_LUZ_RT2_SKY", "1");  // diagnostic: the list as in round 2
    g_peak = std::max(g_peak, g_tris.size());
    if (keep || g_tris.empty()) return;
    // shortcut: without a Z clear the sky is told from a blended object in the middle of the scene by its size; a scene that draws one before a
    // quarter of its triangles would lose the casters before it
    if (!z_cleared && g_tris.size() * 4 > g_last_size) return;
    if (probe_on())
        for (std::size_t i = 0; i < g_tris.size(); ++i)
            if (g_layers[i] != ::ps2::luz::kLayerSky) g_removed.push_back(g_tris[i]);
    g_tris.clear(), g_layers.clear();
    // Round 3 only. Every frame ends with such a clear (before the HUD), so this emptied the cache each time and nothing out of view cast a shadow.
    if (order_rule()) std::erase_if(g_cache, [](const Kept &k) { return k.seen == g_frame; });  // (a light pass may have run on the layer: its triangles were noted)
}
void rt2_probe(const std::vector<Tri> &list, std::size_t current, int x0, int y0, int x1, int y1, const Projection &proj, const float pose[kPoseValues], const float dir[3], std::uint64_t frame) {
    if (!probe_on() || current == 0 || frame % 4 != 0) return;
    struct Hit {
        std::ptrdiff_t index = -1;  // the largest triangle between the point and the sun, or -1
        double dist = 0, size = 0;  // the nearest one's distance; the largest one's edge
        int layer = 0;              // the nearest one's
    };
    struct Point { std::array<float, 3> w; Hit hit; Tri by; };
    static std::vector<Point> last;
    static std::vector<Tri> last_list, last_removed;
    const auto in_view = [&](const std::array<float, 3> &w) {
        const auto s = to_screen(w, proj, pose);
        return s[0] - g_offset[0] >= x0 && s[0] - g_offset[0] <= x1 && s[1] - g_offset[1] >= y0 && s[1] - g_offset[1] <= y1;
    };
    const auto blocker = [&](const std::array<float, 3> &w, const std::vector<Tri> &in, const std::vector<std::uint8_t> *layers) {
        Hit best;
        best.dist = 1e30;
        const double d[3] = {-dir[0], -dir[1], -dir[2]}, o[3] = {w[0] + 0.2 * d[0], w[1] + 0.2 * d[1], w[2] + 0.2 * d[2]};
        for (std::size_t i = 0; i < in.size(); ++i) {
            const auto &p = in[i].p;
            const double a[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, b[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
            const double h[3] = {d[1] * b[2] - d[2] * b[1], d[2] * b[0] - d[0] * b[2], d[0] * b[1] - d[1] * b[0]};
            const double det = a[0] * h[0] + a[1] * h[1] + a[2] * h[2];
            if (std::fabs(det) < 1e-12) continue;
            const double t[3] = {o[0] - p[0][0], o[1] - p[0][1], o[2] - p[0][2]}, u = (t[0] * h[0] + t[1] * h[1] + t[2] * h[2]) / det;
            if (u < 0 || u > 1) continue;
            const double q[3] = {t[1] * a[2] - t[2] * a[1], t[2] * a[0] - t[0] * a[2], t[0] * a[1] - t[1] * a[0]}, v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det;
            const double far = (b[0] * q[0] + b[1] * q[1] + b[2] * q[2]) / det;
            if (v < 0 || u + v > 1 || far <= 0) continue;
            const double s = std::sqrt(std::max(a[0] * a[0] + a[1] * a[1] + a[2] * a[2], b[0] * b[0] + b[1] * b[1] + b[2] * b[2]));
            if (far < best.dist) best.dist = far, best.layer = layers && i < layers->size() ? (*layers)[i] : 0;
            if (s > best.size) best.size = s, best.index = static_cast<std::ptrdiff_t>(i);
        }
        return best;
    };
    const auto holds = [](const std::vector<Tri> &in, const Tri &t) {  // the same triangle, up to the rebuild's rounding
        for (const Tri &o : in) {
            bool same = true;
            for (int i = 0; same && i < 9; ++i) same = std::fabs(o.p[i / 3][i % 3] - t.p[i / 3][i % 3]) < 0.5f;
            if (same) return true;
        }
        return false;
    };
    const auto ll = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    int same = 0, darker = 0, lighter = 0;
    std::ptrdiff_t cause = -1;
    double cause_size = 0;
    for (const Point &p : last) {
        if (!in_view(p.w)) continue;
        ++same;
        const Hit b = blocker(p.w, list, &g_out_layers);
        if ((b.index >= 0) == (p.hit.index >= 0)) continue;
        const bool dark = b.index >= 0;
        ++(dark ? darker : lighter);
        const Hit &h = dark ? b : p.hit;
        const Tri &t = dark ? list[static_cast<std::size_t>(b.index)] : p.by;
        if (dark && b.size >= cause_size) cause_size = b.size, cause = b.index;
        // now dark: what was it 4 frames ago? now lit: what is it now?
        const char *why = holds(dark ? last_removed : g_removed, t) ? "tirado" : holds(dark ? last_list : list, t) ? "presente" : "nao-enviado";
        std::fprintf(stderr, "[luz-rt2] swap frame %llu %s layer %d dist %.1f size %.1f %s at %.1f %.1f %.1f by (%.1f %.1f %.1f) in-view %d eye %.1f %.1f %.1f\n", ll(frame), dark ? "dark" : "lit", h.layer, h.dist, h.size, why,
                     p.w[0], p.w[1], p.w[2], t.p[0][0], t.p[0][1], t.p[0][2], in_view({t.p[0][0], t.p[0][1], t.p[0][2]}) ? 1 : 0, pose[12], pose[13], pose[14]);
    }
    last.clear();
    int dark = 0, bins[5][8] = {};  // nearest blocker of the dark points by layer, [3] = the world in a cut scene, [4] = the sky the layer left out: under 5, 10, 20, 40, 80, 160, 320, more
    const auto bin = [](double d) { int b = 0; while (b < 7 && d >= 5.0 * (1 << b)) ++b; return b; };
    for (std::size_t i = 0, step = std::max<std::size_t>(current / 2048, 1); i < current && last.size() < 64; i += step) {
        const Tri &t = list[(i * 7919) % current];
        const auto &p = t.p;
        const std::array<float, 3> c{(p[0][0] + p[1][0] + p[2][0]) / 3, (p[0][1] + p[1][1] + p[2][1]) / 3, (p[0][2] + p[1][2] + p[2][2]) / 3};
        if (std::hypot(p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]) < 2.0 || !in_view(c)) continue;  // small triangles are the characters, which do move
        const Hit h = blocker(c, list, &g_out_layers);
        last.push_back({c, h, h.index >= 0 ? list[static_cast<std::size_t>(h.index)] : t});
        dark += h.index >= 0;
        if (h.index >= 0) ++bins[h.layer][bin(h.dist)];
        if (const Hit k = blocker(c, g_sky, nullptr); k.index >= 0) ++bins[4][bin(k.dist)];
    }
    last_list = list, last_removed = g_removed;
    std::size_t n[4] = {};
    for (std::size_t i = 0; i < current; ++i) ++n[g_layers[i]];
    std::fprintf(stderr, "[luz-rt2] probe frame %llu light %llu: list %zu current %zu, points %zu dark %d, again %d darker %d lighter %d", ll(frame), ll(g_frame), list.size(), current, last.size(), dark, same, darker, lighter);
    if (cause >= 0) {
        const auto &q = list[static_cast<std::size_t>(cause)].p;
        std::fprintf(stderr, ", by #%td (%.1f %.1f %.1f) (%.1f %.1f %.1f) (%.1f %.1f %.1f) eye %.1f %.1f %.1f", cause, q[0][0], q[0][1], q[0][2], q[1][0], q[1][1], q[1][2], q[2][0], q[2][1], q[2][2], pose[12], pose[13], pose[14]);
    }
    std::fprintf(stderr, " | layers %zu %zu %zu sky %zu removed %zu | dist", n[0], n[1], n[2] + n[3], g_sky.size(), g_removed.size());
    for (int b = 0; b < 8; ++b) bins[2][b] += bins[3][b];
    for (int l : {0, 1, 2, 4})
        for (int b = 0; b < 8; ++b) std::fprintf(stderr, "%c%d", b ? ',' : ' ', bins[l][b]);
    std::fputc('\n', stderr);
}
bool frame_valid() { return g_valid; }
std::uint64_t dropped() { return g_dropped; }
std::array<float, 2> scene_offset() { return g_offset; }

namespace {
bool &latched() {
    static bool on = ::ps2::luz::enabled();
    return on;
}
}  // namespace
bool enabled() { return latched(); }
void latch() { latched() = ::ps2::luz::enabled(); }
bool debug_mapa() {
    static const bool on = env_is("REX_LUZ_DEBUG", "mapa");
    return on;
}
int map_size() {
    static const int m = [] {
        const char *e = std::getenv("REX_LUZ_MAPA");
        const int v = e ? std::atoi(e) : 0;
        return v == 1024 || v == 4096 ? v : 2048;
    }();
    return m;
}

LightBox fit_light_box(const float frustum_world[8][3], const float dir[3], int map) {
    LightBox b{};
    double f[3] = {dir[0], dir[1], dir[2]};
    const double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (double &c : f) c /= fl > 0 ? fl : 1.0;
    const double ref[3] = {std::fabs(f[1]) > 0.99 ? 1.0 : 0.0, std::fabs(f[1]) > 0.99 ? 0.0 : 1.0, 0.0};
    double r[3] = {ref[1] * f[2] - ref[2] * f[1], ref[2] * f[0] - ref[0] * f[2], ref[0] * f[1] - ref[1] * f[0]};  // ref x fwd
    const double rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (double &c : r) c /= rl;
    const double u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};  // fwd x right
    for (int i = 0; i < 3; ++i) b.right[i] = static_cast<float>(r[i]), b.up[i] = static_cast<float>(u[i]), b.fwd[i] = static_cast<float>(f[i]);
    double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
    for (int i = 0; i < 8; ++i) {
        const double p[3] = {frustum_world[i][0], frustum_world[i][1], frustum_world[i][2]};
        const double c[3] = {r[0] * p[0] + r[1] * p[1] + r[2] * p[2], u[0] * p[0] + u[1] * p[1] + u[2] * p[2], f[0] * p[0] + f[1] * p[1] + f[2] * p[2]};
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], c[k]), hi[k] = std::max(hi[k], c[k]);
    }
    const double extent = std::max(std::max(hi[0] - lo[0], hi[1] - lo[1]), 1e-3);
    // a texel that only changes in quarter-octave steps (and never shrinks below extent / (map - 2): the floor snap can cost a texel at each end): the grid stays put while the frustum breathes
    const double texel = std::exp2(std::ceil(std::log2(extent / (map - 2)) * 4.0 - 1e-9) / 4.0);
    const double um = std::floor(lo[0] / texel) * texel, vm = std::floor(lo[1] / texel) * texel;
    const double pad = std::max(hi[2] - lo[2], 1.0) * 0.1;  // slack for the float quantisation and for casters just outside the frustum
    b.umin = static_cast<float>(um), b.vmin = static_cast<float>(vm), b.texel = static_cast<float>(texel);
    b.wmin = static_cast<float>(lo[2] - pad), b.wmax = static_cast<float>(hi[2] + pad);
    return b;
}

bool build_box(int x0, int y0, int x1, int y1, const Projection &proj, const float pose[kPoseValues], const float dir[3], int map, LightBox &out) {
    // camera cut evidence (LUZ-01 task 3): a jump of the eye or of the view direction, once per frame
    static float last_pose[kPoseValues] = {};
    static std::uint64_t last_frame = ~0ull;
    if (g_frame != last_frame) {
        if (last_frame != ~0ull) {
            const double dx = pose[12] - last_pose[12], dy = pose[13] - last_pose[13], dz = pose[14] - last_pose[14];
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const double cosr = pose[2] * last_pose[2] + pose[5] * last_pose[5] + pose[8] * last_pose[8];  // the view z axis (R row 2) in world
            if (dist > 50.0 || cosr < 0.95)
                std::fprintf(stderr, "[luz] camera jump frame %llu: eye moved %.1f, view axis cos %.3f\n", static_cast<unsigned long long>(g_frame), dist, cosr);
        }
        std::memcpy(last_pose, pose, sizeof last_pose);
        last_frame = g_frame;
    }
    if (g_tris.empty() || !g_valid || !(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2] > 1e-12f)) return false;
    double near_d = 1e30, far_d = 0;
    for (const Tri &t : g_tris)
        for (int i = 0; i < 3; ++i) {
            const double d = pose[2] * t.p[i][0] + pose[5] * t.p[i][1] + pose[8] * t.p[i][2] + pose[11];  // view z = R row 2 . p + t.z
            if (d > 0.0) near_d = std::min(near_d, d), far_d = std::max(far_d, d);
        }
    if (!(far_d > 0.0)) return false;
    far_d = std::min(far_d, static_cast<double>(kShadowFar));
    near_d = std::max(std::min(near_d, far_d - 1.0), 1.0);
    const double sx[2] = {x0 + static_cast<double>(g_offset[0]), x1 + 1.0 + static_cast<double>(g_offset[0])};
    const double sy[2] = {y0 + static_cast<double>(g_offset[1]), y1 + 1.0 + static_cast<double>(g_offset[1])};
    float corners[8][3];
    for (int i = 0; i < 8; ++i) {
        const double d = (i & 4) ? far_d : near_d;
        const double v[3] = {(sx[i & 1] - proj.cx) / proj.fx * d, (sy[(i >> 1) & 1] - proj.cy) / proj.fy * d, d};
        for (int k = 0; k < 3; ++k) corners[i][k] = static_cast<float>(pose[12 + k] + pose[3 * k] * v[0] + pose[3 * k + 1] * v[1] + pose[3 * k + 2] * v[2]);
    }
    out = fit_light_box(corners, dir, map);
    return true;
}

RtStats build_rt_grid(const Tri *tris, std::size_t count, const LightBox &axes, int n, std::vector<std::uint32_t> &out) {
    static std::vector<float> data;
    static std::vector<std::array<float, 4>> bounds;  // umin, vmin, umax, vmax per kept triangle
    static std::vector<std::array<int, 4>> cells;
    data.clear();
    bounds.clear();
    float lo_u = 1e30f, lo_v = 1e30f, hi_u = -1e30f, hi_v = -1e30f;
    for (std::size_t t = 0; t < count; ++t) {
        float p[3][3];  // (u, v, w) of the three corners
        for (int i = 0; i < 3; ++i) {
            const float *w = tris[t].p[i];
            p[i][0] = axes.right[0] * w[0] + axes.right[1] * w[1] + axes.right[2] * w[2];
            p[i][1] = axes.up[0] * w[0] + axes.up[1] * w[1] + axes.up[2] * w[2];
            p[i][2] = axes.fwd[0] * w[0] + axes.fwd[1] * w[1] + axes.fwd[2] * w[2];
        }
        float e1[3], e2[3];
        for (int k = 0; k < 3; ++k) e1[k] = p[1][k] - p[0][k], e2[k] = p[2][k] - p[0][k];
        const float det = e1[0] * e2[1] - e1[1] * e2[0];
        if (!(std::fabs(det) > 1e-8f)) continue;  // edge on to the sun: casts no area
        const std::array<float, 4> b{std::min({p[0][0], p[1][0], p[2][0]}), std::min({p[0][1], p[1][1], p[2][1]}),
                                     std::max({p[0][0], p[1][0], p[2][0]}), std::max({p[0][1], p[1][1], p[2][1]})};
        bounds.push_back(b);
        lo_u = std::min(lo_u, b[0]), lo_v = std::min(lo_v, b[1]), hi_u = std::max(hi_u, b[2]), hi_v = std::max(hi_v, b[3]);
        data.insert(data.end(), {p[0][0], p[0][1], p[0][2], std::min({p[0][2], p[1][2], p[2][2]}), e1[0], e1[1], e1[2], 1.0f / det, e2[0], e2[1], e2[2], 0.0f});
    }
    RtStats st;
    st.tris = bounds.size();
    if (bounds.empty()) lo_u = lo_v = 0.0f, hi_u = hi_v = 1.0f;
    float su = 0, sv = 0;
    cells.resize(bounds.size());
    for (;; n /= 2) {
        su = n / std::max(hi_u - lo_u, 1e-3f), sv = n / std::max(hi_v - lo_v, 1e-3f);
        st.refs = 0;
        for (std::size_t t = 0; t < bounds.size(); ++t) {
            auto cell = [n](float x) { return std::clamp(static_cast<int>(x), 0, n - 1); };
            cells[t] = {cell((bounds[t][0] - lo_u) * su), cell((bounds[t][1] - lo_v) * sv), cell((bounds[t][2] - lo_u) * su), cell((bounds[t][3] - lo_v) * sv)};
            st.refs += static_cast<std::size_t>(cells[t][2] - cells[t][0] + 1) * (cells[t][3] - cells[t][1] + 1);
        }
        if (st.refs <= kRtMaxRefs || n <= 16) break;
    }
    st.n = n;
    st.extent_u = hi_u - lo_u, st.extent_v = hi_v - lo_v;
    static std::vector<std::uint32_t> start, list, sub;
    static std::vector<std::array<int, 4>> in_sub;
    const std::size_t heads = static_cast<std::size_t>(n) * n + 1;
    start.assign(heads, 0u);
    list.resize(st.refs);
    // counting sort: count into start[c + 1], prefix, then fill (start[c] walks to the cell's end) and shift back
    for (const auto &c : cells)
        for (int y = c[1]; y <= c[3]; ++y)
            for (int x = c[0]; x <= c[2]; ++x) ++start[y * n + x + 1];
    for (std::size_t c = 1; c < heads; ++c) start[c] += start[c - 1];
    for (std::size_t t = 0; t < cells.size(); ++t)
        for (int y = cells[t][1]; y <= cells[t][3]; ++y)
            for (int x = cells[t][0]; x <= cells[t][2]; ++x) list[start[y * n + x]++] = static_cast<std::uint32_t>(t);
    std::memmove(start.data() + 1, start.data(), (heads - 1) * 4);
    start[0] = 0;
    out.assign(8 + 2 * (heads - 1), 0u);
    st.refs = 0;
    for (int cy = 0; cy < n; ++cy)
        for (int cx = 0; cx < n; ++cx) {  // each cell: the same counting sort over its k x k sub-cells, appended to `out`
            const std::size_t c = static_cast<std::size_t>(cy) * n + cx;
            const std::uint32_t first = start[c], count = start[c + 1] - first;
            const int k = count <= kRtPerCell ? 1 : std::min(kRtMaxSub, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count) / kRtPerCell) * 2.0)));
            in_sub.resize(count);
            sub.assign(static_cast<std::size_t>(k) * k + 1, 0u);
            auto cell = [k](float x) { return std::clamp(static_cast<int>(std::floor(x * k)), 0, k - 1); };
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto &b = bounds[list[first + i]];
                in_sub[i] = {cell((b[0] - lo_u) * su - cx), cell((b[1] - lo_v) * sv - cy), cell((b[2] - lo_u) * su - cx), cell((b[3] - lo_v) * sv - cy)};
                for (int y = in_sub[i][1]; y <= in_sub[i][3]; ++y)
                    for (int x = in_sub[i][0]; x <= in_sub[i][2]; ++x) ++sub[y * k + x + 1];
            }
            for (std::size_t s = 1; s < sub.size(); ++s) {
                st.max_cell = std::max<std::size_t>(st.max_cell, sub[s]);
                st.over += sub[s] > kRtCellCap;
                sub[s] += sub[s - 1];
            }
            const std::size_t table = out.size(), index0 = table + sub.size();
            st.refs += sub.back();
            out.resize(index0 + sub.back());
            out[8 + 2 * c] = static_cast<std::uint32_t>(table), out[9 + 2 * c] = static_cast<std::uint32_t>(k);
            for (std::size_t s = 0; s < sub.size(); ++s) out[table + s] = static_cast<std::uint32_t>(index0) + sub[s];
            for (std::uint32_t i = 0; i < count; ++i)
                for (int y = in_sub[i][1]; y <= in_sub[i][3]; ++y)
                    for (int x = in_sub[i][0]; x <= in_sub[i][2]; ++x) out[index0 + sub[y * k + x]++] = list[first + i];
        }
    const std::size_t tri0 = out.size();
    out.resize(tri0 + data.size());
    const float head[4] = {lo_u, lo_v, su, sv};
    out[0] = static_cast<std::uint32_t>(n), out[2] = static_cast<std::uint32_t>(tri0);
    std::memcpy(&out[3], head, sizeof head);
    if (!data.empty()) std::memcpy(&out[tri0], data.data(), data.size() * 4);
    return st;
}
BvhStats build_bvh(const Tri *tris, std::size_t count, std::vector<std::uint32_t> &out) {
    static std::vector<std::uint64_t> keys;  // Morton code << 32 | triangle
    static std::vector<float> box;           // per node: min xyz, max xyz (built with the nodes)
    BvhStats st;
    out.assign(8, 0u);
    keys.clear();
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (std::size_t t = 0; t < count; ++t)
        for (int k = 0; k < 3; ++k) {
            const float c = (tris[t].p[0][k] + tris[t].p[1][k] + tris[t].p[2][k]) / 3.0f;
            lo[k] = std::min(lo[k], c), hi[k] = std::max(hi[k], c);
        }
    auto spread = [](std::uint32_t v) {  // 10 bits -> every third bit
        v = (v * 0x00010001u) & 0xFF0000FFu;
        v = (v * 0x00000101u) & 0x0F00F00Fu;
        v = (v * 0x00000011u) & 0xC30C30C3u;
        return (v * 0x00000005u) & 0x49249249u;
    };
    for (std::size_t t = 0; t < count; ++t) {
        std::uint32_t q[3];
        for (int k = 0; k < 3; ++k) {
            const float c = (tris[t].p[0][k] + tris[t].p[1][k] + tris[t].p[2][k]) / 3.0f;
            q[k] = static_cast<std::uint32_t>(std::clamp((c - lo[k]) / std::max(hi[k] - lo[k], 1e-6f) * 1023.0f, 0.0f, 1023.0f));
        }
        keys.push_back(static_cast<std::uint64_t>(spread(q[0]) * 4 + spread(q[1]) * 2 + spread(q[2])) << 32 | t);
    }
    std::sort(keys.begin(), keys.end());
    st.tris = keys.size();
    if (keys.empty()) return st;
    const bool sah = bvh_sah();
    struct Node { std::uint32_t a, b; };
    // binned SAH (12 bins on the widest centroid axis); 0 when no bin boundary splits the range (equal centroids): the caller splits in the middle
    auto centroid = [&](std::uint64_t key, int k) { const Tri &t = tris[key & 0xFFFFFFFFu]; return t.p[0][k] + t.p[1][k] + t.p[2][k]; };  // (x3)
    auto sah_split = [&](std::uint32_t first, std::uint32_t last) -> std::uint32_t {
        float lo3[3] = {1e30f, 1e30f, 1e30f}, hi3[3] = {-1e30f, -1e30f, -1e30f};
        for (std::uint32_t i = first; i < last; ++i)
            for (int k = 0; k < 3; ++k) lo3[k] = std::min(lo3[k], centroid(keys[i], k)), hi3[k] = std::max(hi3[k], centroid(keys[i], k));
        int ax = 0;
        for (int k = 1; k < 3; ++k)
            if (hi3[k] - lo3[k] > hi3[ax] - lo3[ax]) ax = k;
        if (!(hi3[ax] - lo3[ax] > 1e-6f)) return 0;
        constexpr int kBins = 12;
        struct Bin {
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            std::uint32_t n = 0;
        } bin[kBins];
        const float scale = kBins / (hi3[ax] - lo3[ax]);
        auto which = [&](std::uint64_t key) { return std::min(kBins - 1, static_cast<int>((centroid(key, ax) - lo3[ax]) * scale)); };
        for (std::uint32_t i = first; i < last; ++i) {
            Bin &b = bin[which(keys[i])];
            const Tri &t = tris[keys[i] & 0xFFFFFFFFu];
            ++b.n;
            for (int v = 0; v < 3; ++v)
                for (int k = 0; k < 3; ++k) b.lo[k] = std::min(b.lo[k], t.p[v][k]), b.hi[k] = std::max(b.hi[k], t.p[v][k]);
        }
        auto area = [](const float *l, const float *h) { const float x = h[0] - l[0], y = h[1] - l[1], z = h[2] - l[2]; return x < 0 ? 0.0f : x * y + y * z + z * x; };
        float right_cost[kBins] = {};
        Bin acc;
        for (int s = kBins - 1; s > 0; --s) {
            acc.n += bin[s].n;
            for (int k = 0; k < 3; ++k) acc.lo[k] = std::min(acc.lo[k], bin[s].lo[k]), acc.hi[k] = std::max(acc.hi[k], bin[s].hi[k]);
            right_cost[s] = acc.n ? area(acc.lo, acc.hi) * acc.n : 0.0f;
        }
        acc = Bin{};
        int best = -1;
        float best_cost = 1e38f;
        for (int s = 1; s < kBins; ++s) {  // split before bin s
            acc.n += bin[s - 1].n;
            for (int k = 0; k < 3; ++k) acc.lo[k] = std::min(acc.lo[k], bin[s - 1].lo[k]), acc.hi[k] = std::max(acc.hi[k], bin[s - 1].hi[k]);
            if (!acc.n || acc.n == last - first) continue;
            const float c = area(acc.lo, acc.hi) * acc.n + right_cost[s];
            if (c < best_cost) best_cost = c, best = s;
        }
        if (best < 0) return 0;
        const auto mid = std::partition(keys.begin() + first, keys.begin() + last, [&](std::uint64_t key) { return which(key) < best; });
        return static_cast<std::uint32_t>(mid - keys.begin());
    };
    static std::vector<Node> nodes;
    nodes.clear();
    box.clear();
    // returns the node index; fills its box
    auto build = [&](auto &self, std::uint32_t first, std::uint32_t last, int depth) -> std::uint32_t {  // [first, last)
        const std::uint32_t me = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back({});
        box.insert(box.end(), {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f});
        st.depth = std::max(st.depth, depth);
        if (last - first <= static_cast<std::uint32_t>(kBvhLeaf) || depth >= kBvhStack - 2) {
            nodes[me] = {0x80000000u | first, last - first};
            for (std::uint32_t i = first; i < last; ++i) {
                const Tri &t = tris[keys[i] & 0xFFFFFFFFu];
                for (int v = 0; v < 3; ++v)
                    for (int k = 0; k < 3; ++k) box[6 * me + k] = std::min(box[6 * me + k], t.p[v][k]), box[6 * me + 3 + k] = std::max(box[6 * me + 3 + k], t.p[v][k]);
            }
            return me;
        }
        const std::uint32_t ca = static_cast<std::uint32_t>(keys[first] >> 32), cb = static_cast<std::uint32_t>(keys[last - 1] >> 32);
        std::uint32_t split = first + (last - first) / 2;
        if (sah) {
            if (const std::uint32_t s = sah_split(first, last)) split = s;
        } else if (ca != cb) {  // the first key whose code has the highest differing bit set
            const std::uint32_t bit = 31u - static_cast<std::uint32_t>(__builtin_clz(ca ^ cb));
            std::uint32_t l = first, r = last - 1;
            while (l + 1 < r) {
                const std::uint32_t m = (l + r) / 2;
                if ((keys[m] >> 32 >> bit) & 1u) r = m; else l = m;
            }
            split = r;
        }
        const std::uint32_t left = self(self, first, split, depth + 1), right = self(self, split, last, depth + 1);
        nodes[me] = {left, right};
        for (int k = 0; k < 3; ++k)
            box[6 * me + k] = std::min(box[6 * left + k], box[6 * right + k]), box[6 * me + 3 + k] = std::max(box[6 * left + 3 + k], box[6 * right + 3 + k]);
        return me;
    };
    build(build, 0, static_cast<std::uint32_t>(keys.size()), 0);
    st.nodes = nodes.size();
    const std::size_t tri0 = 8;  // triangles in leaf order (the SAH split reorders the keys), then the nodes
    out.resize(tri0 + 9 * keys.size());
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const Tri &t = tris[keys[i] & 0xFFFFFFFFu];
        float w[9];
        for (int k = 0; k < 3; ++k) w[k] = t.p[0][k], w[3 + k] = t.p[1][k] - t.p[0][k], w[6 + k] = t.p[2][k] - t.p[0][k];
        std::memcpy(&out[tri0 + 9 * i], w, sizeof w);
    }
    const std::size_t node0 = out.size();
    out.resize(node0 + 8 * nodes.size());
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        std::uint32_t *w = &out[node0 + 8 * n];
        std::memcpy(w, &box[6 * n], 12), w[3] = nodes[n].a;
        std::memcpy(w + 4, &box[6 * n + 3], 12), w[7] = nodes[n].b;
    }
    out[0] = static_cast<std::uint32_t>(nodes.size()), out[1] = static_cast<std::uint32_t>(node0), out[2] = static_cast<std::uint32_t>(tri0), out[3] = static_cast<std::uint32_t>(keys.size());
    return st;
}
bool bvh_sah() {
    static const bool on = env_is("REX_LUZ_RT2_BVH", "sah");
    return on;
}
bool rt2() {
    static const bool on = env_is("REX_LUZ_RT2", "1");
    return on;
}
int rt2_cache() {
    static const int m = env_is("REX_LUZ_RT2_CACHE", "0") ? 0 : env_is("REX_LUZ_RT2_CACHE", "only") ? 2 : 1;
    return m;
}
bool collect_offscreen() {
    static const bool on = rt2() ? !env_is("REX_LUZ_OFFSCREEN", "0") : env_is("REX_LUZ_OFFSCREEN", "1");  // round 2: on with the rays
    return on;
}
void note_offscreen(const State &s) {
    if (!stats_on()) return;
    const Context &c = context(s);
    if (why_not(s, fbp_of(c), zbp_of(c)) == kOk) ++g_st.offscreen;
}

const std::vector<Tri> &rt2_list(int x0, int y0, int x1, int y1, const Projection &proj, const float pose[kPoseValues], CacheStats &st) {
    static std::vector<Kept> next;
    std::vector<Kept> &cache = g_cache;
    static std::vector<Tri> out;
    static float last_pose[kPoseValues] = {};
    static bool have_pose = false;
    st = CacheStats{};
    const int mode = rt2_cache();
    // Only characters and objects cast; the scenery keeps the shadows the game painted on it.
    out.clear(), g_out_layers.clear();
    for (std::size_t i = 0; mode != 2 && i < g_tris.size(); ++i)
        if (g_layers[i] == ::ps2::luz::kLayerOther) out.push_back(g_tris[i]), g_out_layers.push_back(g_layers[i]);
    st.current = out.size();
    g_lamp_list.clear();
    if (mode == 0) return out;
    if (have_pose) {  // the camera cut test of build_box
        const double dx = pose[12] - last_pose[12], dy = pose[13] - last_pose[13], dz = pose[14] - last_pose[14];
        const double cosr = pose[2] * last_pose[2] + pose[5] * last_pose[5] + pose[8] * last_pose[8];
        st.cut = std::sqrt(dx * dx + dy * dy + dz * dz) > 50.0 || cosr < 0.95;
    }
    std::memcpy(last_pose, pose, sizeof last_pose);
    have_pose = true;
    if (st.cut || g_tris.empty()) cache.clear();
    // the view frustum as planes through the eye in view space: sx = (fx vx + cx vz) / vz in [X0, X1], likewise y, and vz > near
    const double X0 = x0 + static_cast<double>(g_offset[0]), X1 = x1 + 1.0 + static_cast<double>(g_offset[0]);
    const double Y0 = y0 + static_cast<double>(g_offset[1]), Y1 = y1 + 1.0 + static_cast<double>(g_offset[1]);
    const auto outside = [&](const Tri &t) {
        unsigned all = 31u;  // bit per plane: left, right, top, bottom, near
        for (int i = 0; i < 3; ++i) {
            const double dw[3] = {t.p[i][0] - pose[12], t.p[i][1] - pose[13], t.p[i][2] - pose[14]};
            double v[3];
            for (int r = 0; r < 3; ++r) v[r] = pose[r] * dw[0] + pose[3 + r] * dw[1] + pose[6 + r] * dw[2];
            const double nx = proj.fx * v[0] + proj.cx * v[2], ny = proj.fy * v[1] + proj.cy * v[2];
            const unsigned o = (nx - X0 * v[2] < 0 ? 1u : 0u) | (X1 * v[2] - nx < 0 ? 2u : 0u) | (ny - Y0 * v[2] < 0 ? 4u : 0u) | (Y1 * v[2] - ny < 0 ? 8u : 0u) | (v[2] < 0.5 ? 16u : 0u);
            all &= o;
        }
        return all != 0;
    };
    next.clear();
    for (const Kept &k : cache) {
        if (g_frame - k.seen > kCacheFrames) { ++st.expired; continue; }
        if (!outside(k.t)) { ++st.in_view; continue; }  // in view: this frame's own triangles stand for it
        next.push_back(k);
    }
    if (next.size() > kCacheMax) {  // the most recently drawn stay
        st.over = next.size() - kCacheMax;
        std::nth_element(next.begin(), next.begin() + static_cast<std::ptrdiff_t>(kCacheMax), next.end(), [](const Kept &a, const Kept &b) { return a.seen > b.seen; });
        next.resize(kCacheMax);
    }
    st.kept = next.size();
    for (const Kept &k : next) out.push_back(k.t), g_out_layers.push_back(k.layer);
    for (std::size_t i = 0; i < g_tris.size(); ++i)
        if (g_layers[i] == ::ps2::luz::kLayerWorld) {
            if (Still *e = see_still(g_tris[i]); e && !outside(g_tris[i])) e->view = g_frame;
        } else if (!outside(g_tris[i])) next.push_back({g_tris[i], g_frame, g_layers[i]});  // the ones drawn outside the scissor come again while the game sends them
    std::swap(cache, next);
    // Round 5: the scenery near the lamps in view that the game did not send now. The planes of `outside` as normals in the world (all through the eye), for spheres.
    double n[5][3], len[5];
    for (int k = 0; k < 3; ++k) {
        const double vx = pose[3 * k], vy = pose[3 * k + 1], vz = pose[3 * k + 2];  // the view axes' parts along world axis k
        n[0][k] = proj.fx * vx + (proj.cx - X0) * vz, n[1][k] = -proj.fx * vx + (X1 - proj.cx) * vz;
        n[2][k] = proj.fy * vy + (proj.cy - Y0) * vz, n[3][k] = -proj.fy * vy + (Y1 - proj.cy) * vz, n[4][k] = vz;
    }
    for (int k = 0; k < 5; ++k) len[k] = std::sqrt(n[k][0] * n[k][0] + n[k][1] * n[k][1] + n[k][2] * n[k][2]);
    const auto side = [&](const float c[3], int k) { return ((c[0] - pose[12]) * n[k][0] + (c[1] - pose[13]) * n[k][1] + (c[2] - pose[14]) * n[k][2]) / len[k]; };
    std::uint32_t lamps = 0;  // those that may light something in view
    for (int l = 0; l < g_level.count; ++l) {
        bool out_of_view = false;
        for (int k = 0; k < 5; ++k) out_of_view = out_of_view || side(g_level.light[l].pos, k) < -g_level.light[l].radius;
        if (!out_of_view) lamps |= 1u << l;
    }
    std::uint64_t key = 14695981039346656037ull;
    const auto add = [&](int i, const Still &e) {  // always as first seen, so a list of the same entries is the same list and its tree stays
        g_lamp_list.push_back(e.t);
        key = (key ^ (static_cast<std::uint64_t>(i) << 40 ^ e.first)) * 1099511628211ull;
    };
    // A few triangles are new in every frame (leaves that sway, shapes cut at the edge of the picture): they wait until they have stood still, or the
    // tree would be built again every frame. Many at once are a new place: they count from the first frame.
    std::size_t fresh = 0;
    for (const Still &e : g_still) fresh += e.used && e.seen == g_frame && g_frame - e.first < kMovedFrames;
    const bool new_place = fresh > kFreshMax;
    for (int i = 0; i < static_cast<int>(g_still.size()); ++i) {
        const Still &e = g_still[i];
        if (!e.used) continue;
        if (e.seen == g_frame) {
            if ((e.lamps & lamps) && (new_place || g_frame - e.first >= kMovedFrames)) add(i, e);
            continue;
        }
        bool centre_in = true;
        for (int k = 0; k < 5; ++k) centre_in = centre_in && side(e.c, k) > 1.0;
        const std::uint64_t age = g_frame - e.seen;
        if (centre_in) {  // its place is in view without it: a door, something broken; until then the ones drawn now stand for it
            if (age > kGoneFrames) ++st.in_view, forget_still(i);
            continue;
        }
        if (e.seen - e.first < kStillFrames && (e.seen - e.first < kMovedFrames || e.view == 0 || g_frame - e.view > kCacheFrames)) { ++st.expired, forget_still(i); continue; }
        if (!(e.lamps & lamps)) continue;
        ++st.still;
        add(i, e);
    }
    static std::uint32_t last_lamps = 0;
    static std::uint64_t built = 0;
    // far scenery comes back from the picture a little off, so the list is seldom twice the same while the camera walks: every 8th frame is enough
    st.lamp_changed = key != g_lamp_key && (g_lamp_key == 0 || new_place || lamps != last_lamps || g_frame - built >= kLampFrames);
    if (st.lamp_changed) g_lamp_key = key, last_lamps = lamps, built = g_frame;
    st.lamp = g_lamp_list.size(), st.level = g_still_count;
    // REX_LUZ_RT2_DUMP=f1,f2: that light frame's list to rt2list_<frame>.bin in the working folder (u32 of this frame, u32 all, eye, triangles)
    static const char *dump = std::getenv("REX_LUZ_RT2_DUMP");
    if (dump && ("," + std::string(dump) + ",").find("," + std::to_string(g_frame) + ",") != std::string::npos) {
        if (FILE *f = std::fopen(("rt2list_" + std::to_string(g_frame) + ".bin").c_str(), "wb")) {
            const std::uint32_t head[2] = {static_cast<std::uint32_t>(st.current), static_cast<std::uint32_t>(out.size())};
            std::fwrite(head, 4, 2, f), std::fwrite(pose, 4, kPoseValues, f), std::fwrite(out.data(), sizeof(Tri), out.size(), f);
            std::fclose(f);
        }
    }
    return out;
}
bool rt() {
    static const bool on = env_is("REX_LUZ_RT", "1");
    return on;
}
int rt_grid() {
    static const int n = [] {
        const char *e = std::getenv("REX_LUZ_RT_GRID");
        const int v = e ? std::atoi(e) : 0;
        return v >= 16 && v <= 1024 ? v : 128;
    }();
    return n;
}

bool debug_stats() { return stats_on(); }

bool debug_world() {
    static const bool on = env_is("REX_LUZ_DEBUG", "world");
    return on;
}
float debug_period() {
    static const float p = [] {
        const char *e = std::getenv("REX_LUZ_DEBUG_PERIOD");
        const float f = e ? static_cast<float>(std::atof(e)) : 0.0f;
        return f >= 1.0f ? f : 32.0f;
    }();
    return p;
}

}  // namespace ps2::gs::luz
