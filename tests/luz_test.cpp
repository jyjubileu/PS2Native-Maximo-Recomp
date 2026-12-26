// LUZ-01: the stage light reader (runtime/src/gs/luz_map.cpp) against a synthetic RAM, no game needed: ninja ps2luztest
#include "ps2/luz.hpp"
#include "../runtime/src/gs/gpu/luz.hpp"
#include "../runtime/src/gs/luz_map.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

using namespace ps2::gs;
using namespace ps2::gs::luz;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static constexpr std::uint32_t kSize = 0x2000000u, kMgr = 0x313960u, kList = 0x400000u;
static void put(std::vector<std::uint8_t> &r, std::uint32_t at, const void *p, unsigned n) { std::memcpy(&r[at], p, n); }
static void put32(std::vector<std::uint8_t> &r, std::uint32_t at, std::uint32_t v) { put(r, at, &v, 4); }
static void light(std::vector<std::uint8_t> &r, std::uint32_t at, std::uint32_t type, float k, std::uint8_t active) {
    const float pos[3] = {k, k + 1, k + 2}, dir[3] = {-k, 0, 1}, rgb[3] = {0.25f * k, 0.5f, 0.75f}, radius = 10 * k;
    put(r, at, pos, 12); put(r, at + 32, dir, 12); put(r, at + 48, rgb, 12); put(r, at + 64, &radius, 4);
    put32(r, at + 68, type); r[at + 72] = active;
}

int main() {
    std::vector<std::uint8_t> ram(kSize, 0);
    MapLights o{};
    // (c) empty list
    put32(ram, kMgr, 0); put32(ram, kMgr + 8, kList);
    CHECK(parse_lights(ram.data(), kSize, o) && o.count == 0 && o.directional == -1);
    // (a) 1 directional + 2 point, (d) plus an inactive one
    put32(ram, kMgr, 4);
    const std::uint32_t at[4] = {0x500000, 0x500100, 0x500200, 0x500300};
    for (int i = 0; i < 4; ++i) put32(ram, kList + 4 * i, at[i]);
    light(ram, at[0], 2, 1, 1); light(ram, at[1], 3, 2, 1); light(ram, at[2], 2, 3, 1); light(ram, at[3], 2, 4, 0);
    CHECK(parse_lights(ram.data(), kSize, o));
    CHECK(o.count == 3 && o.directional == 1);
    CHECK(o.light[1].type == 3 && o.light[1].dir[0] == -2 && o.light[1].rgb[0] == 0.5f && o.light[1].radius == 20);
    CHECK(o.light[2].type == 2 && o.light[2].pos[0] == 3 && o.light[2].pos[2] == 5 && o.light[2].rgb[2] == 0.75f);
    {  // the green lamps of Village 2, where nothing is lit, are left out
        auto v2 = ram;
        const float green[3] = {0.0970279797911644f, 0.7639999985694885f, 0.11192364990711212f};
        put(v2, at[0] + 48, green, 12);
        CHECK(parse_lights(v2.data(), kSize, o) && o.count == 2 && o.directional == 0 && o.light[1].pos[0] == 3);
    }
    // (b) list pointer outside the RAM
    put32(ram, kMgr + 8, kSize - 4);
    CHECK(!parse_lights(ram.data(), kSize, o) && o.count == 0);
    put32(ram, kMgr + 8, 0xFFFFFFF0u);
    CHECK(!parse_lights(ram.data(), kSize, o));
    // a light pointer outside the RAM is skipped
    put32(ram, kMgr + 8, kList); put32(ram, kList, 0xFFFFFFF0u);
    CHECK(parse_lights(ram.data(), kSize, o) && o.count == 2);
    // Task 4: the point lights kept: finite and radius > 0, at most 7, the strongest (rgb sum x radius) first
    {
        MapLights l{};
        const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
        l.directional = -1;
        for (int i = 0; i < 12; ++i) {  // 12 valid points of power (i + 1) * 3 x radius 10, plus the bad ones below
            MapLight &m = l.light[l.count++];
            m = {};
            m.type = 2, m.radius = 10.0f, m.rgb[0] = m.rgb[1] = m.rgb[2] = static_cast<float>(i + 1);
        }
        l.light[l.count] = {}; l.light[l.count].type = 2; l.light[l.count].radius = 10; l.light[l.count].rgb[0] = nan; ++l.count;  // NaN colour
        l.light[l.count] = {}; l.light[l.count].type = 2; l.light[l.count].radius = nan; l.light[l.count].rgb[0] = 1000; ++l.count;  // NaN radius
        l.light[l.count] = {}; l.light[l.count].type = 2; l.light[l.count].radius = 0; l.light[l.count].rgb[0] = 1000; ++l.count;    // radius 0
        l.light[l.count] = {}; l.light[l.count].type = 2; l.light[l.count].radius = -5; l.light[l.count].rgb[0] = 1000; ++l.count;   // radius < 0
        l.light[l.count] = {}; l.light[l.count].type = 2; l.light[l.count].radius = 10; l.light[l.count].pos[1] = inf; l.light[l.count].rgb[0] = 1000; ++l.count;  // inf position
        l.light[l.count] = {}; l.light[l.count].type = 3; l.light[l.count].radius = 10; l.light[l.count].rgb[0] = 1000; ++l.count;  // directional: not a point
        MapLight out[kMaxPointLights];
        CHECK(pick_points(l, out) == 7);
        for (int i = 0; i < 7; ++i) CHECK(out[i].rgb[0] == static_cast<float>(12 - i));  // 12, 11, ... 6
        MapLights few{};
        few.light[0] = l.light[12]; few.light[1] = l.light[3]; few.count = 2;  // one NaN, one valid
        CHECK(pick_points(few, out) == 1 && out[0].rgb[0] == 4.0f);
        CHECK(pick_points(MapLights{}, out) == 0);
    }
    // Task 2: projection round trip and the eligibility filter
    {
        const luz::Projection pr{359.455f, 169.214f, 2048.0f, 2048.0f, -926.0f, 1054960.1f};
        // a rotation (yaw 0.7, pitch -0.3) by columns, t = -R eye
        const float cy = std::cos(0.7f), sy = std::sin(0.7f), cp = std::cos(-0.3f), sp = std::sin(-0.3f);
        const float r[3][3] = {{cy, 0, sy}, {sy * sp, cp, -cy * sp}, {-sy * cp, sp, cy * cp}};  // R[row][col]
        float pose[luz::kPoseValues];
        const float eye[3] = {1234.5f, -210.25f, 987.0f};
        for (int c = 0; c < 3; ++c)
            for (int rw = 0; rw < 3; ++rw) pose[3 * c + rw] = r[rw][c];
        for (int i = 0; i < 3; ++i) {
            pose[9 + i] = -(r[i][0] * eye[0] + r[i][1] * eye[1] + r[i][2] * eye[2]);
            pose[12 + i] = eye[i];
        }
        std::uint32_t seed = 12345;
        const auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
        double worst = 0, worst_z = 0;
        for (int i = 0; i < 1000; ++i) {
            const float sx = 2048 - 320 + 640 * rnd(), sy2 = 2048 - 112 + 224 * rnd();
            const std::uint32_t z = static_cast<std::uint32_t>(1054960.1f / (50.0f + 1050.0f * rnd()) - 926.0f + 1.0f);  // view depth 50..1100 (z >= 0 limits it to 1139)
            const auto w = luz::to_world(sx, sy2, z, pr, pose);
            const auto s = luz::to_screen(w, pr, pose);
            worst = std::max({worst, std::fabs(double(s[0] - sx)), std::fabs(double(s[1] - sy2))});
            worst_z = std::max(worst_z, std::fabs(double(s[2]) - z));
        }
        std::printf("round trip: worst %.5f px, worst z %.3f\n", worst, worst_z);
        CHECK(worst < 0.01 && worst_z < 1.0);
        // a point behind the camera has no screen position
        CHECK(std::isnan(luz::to_screen({eye[0] - r[2][0] * 100, eye[1] - r[2][1] * 100, eye[2] - r[2][2] * 100}, pr, pose)[2]));

        State st{};
        const std::uint64_t kFrame = 70, kZ = 100;  // FBP 70, ZBP 100 (x32 words)
        st.prim = 3;                                  // triangle
        st.prmodecont = 1;
        st.ctx[0].frame = kFrame;                     // PSMCT32
        st.ctx[0].zbuf = kZ | (1ull << 24);           // Z24 (PSMZ24 = 0x31), writes on
        st.ctx[0].test = (1ull << 16) | (2ull << 17); // ZTE, GEQUAL
        CHECK(luz::eligible(st, 70 * 32, 100 * 32));
        st.prim = 6;  // sprite
        CHECK(!luz::eligible(st, 70 * 32, 100 * 32));
        st.prim = 4;  // strip
        CHECK(luz::eligible(st, 70 * 32, 100 * 32));
        st.prim = 5;  // fan
        CHECK(luz::eligible(st, 70 * 32, 100 * 32));
        st.prim = 1;  // line
        CHECK(!luz::eligible(st, 70 * 32, 100 * 32));
        st.prim = 3;
        CHECK(!luz::eligible(st, 71 * 32, 100 * 32));  // another colour buffer
        CHECK(!luz::eligible(st, 70 * 32, 101 * 32));  // another depth buffer
        st.ctx[0].test = (1ull << 16) | (1ull << 17);  // ZTST ALWAYS
        CHECK(!luz::eligible(st, 70 * 32, 100 * 32));
        st.ctx[0].test = (2ull << 17);                 // ZTE off
        CHECK(!luz::eligible(st, 70 * 32, 100 * 32));
        st.ctx[0].test = (1ull << 16) | (3ull << 17);  // GREATER
        CHECK(luz::eligible(st, 70 * 32, 100 * 32));
        st.ctx[0].zbuf |= 1ull << 32;                  // ZMSK: no depth write (transparencies, effects)
        CHECK(!luz::eligible(st, 70 * 32, 100 * 32));
        // collect: a triangle with a non finite world position (inf pose) is dropped, a finite one is kept
        st.ctx[0].zbuf &= ~(1ull << 32);
        st.ctx[0].test = (1ull << 16) | (2ull << 17);
        Vertex tv[3] = {};
        for (int i = 0; i < 3; ++i) tv[i].x = 2048u * 16 + i * 160, tv[i].y = 2048u * 16 + (i & 1) * 160, tv[i].z = 500000;
        luz::collect(st, tv, 3, 1, true, pr, pose);
        CHECK(luz::tris().size() == 1);
        float bad[luz::kPoseValues];
        std::memcpy(bad, pose, sizeof bad);
        bad[12] = std::numeric_limits<float>::infinity();
        luz::collect(st, tv, 3, 2, true, pr, bad);
        CHECK(luz::tris().empty());
        // Task 4: a triangle at the far end of the Z range (~1139 units) does not stretch the shadow box past kShadowFar
        st.ctx[0].xyoffset = static_cast<std::uint64_t>((2048u - 320u) * 16) | (static_cast<std::uint64_t>((2048u - 112u) * 16) << 32);
        luz::collect(st, tv, 3, 3, true, pr, pose);
        for (int i = 0; i < 3; ++i) tv[i].z = 0;
        luz::collect(st, tv, 3, 3, true, pr, pose);
        CHECK(luz::tris().size() == 2);
        const float sun[3] = {0.0f, -1.0f, 0.0f};
        luz::LightBox fb{};
        CHECK(luz::build_box(0, 0, 639, 223, pr, pose, sun, 2048, fb));
        std::printf("far box: texel %.4f\n", fb.texel);
        CHECK(fb.texel < 0.4f);
        // LUZ-RT2 round 2: a triangle drawn earlier and now outside the view is kept for the rays until it expires; one in view is not
        for (int i = 0; i < 3; ++i) tv[i].z = 500000;  // framebuffer x ~ 320..330, y ~ 112..122 with the offset above
        luz::CacheStats cs;
        luz::collect(st, tv, 3, 10, true, pr, pose);
        CHECK(luz::rt2_list(0, 0, 639, 223, pr, pose, cs).size() == 1 && cs.kept == 0 && !cs.cut);
        luz::collect(st, tv, 3, 11, true, pr, pose);
        CHECK(luz::rt2_list(0, 0, 639, 223, pr, pose, cs).size() == 1 && cs.in_view == 1);  // in view: this frame's copy only
        luz::collect(st, tv, 3, 12, true, pr, pose);
        CHECK(luz::rt2_list(0, 0, 100, 223, pr, pose, cs).size() == 2 && cs.kept == 1);  // left of x 100: out of view, the frame 11 copy stays
        luz::collect(st, tv, 3, 11 + luz::kCacheFrames, true, pr, pose);
        CHECK(luz::rt2_list(0, 0, 100, 223, pr, pose, cs).size() == 2 && cs.kept == 1);  // seen at 11, 90 frames ago: kept
        luz::collect(st, tv, 3, 12 + luz::kCacheFrames, true, pr, pose);
        CHECK(luz::rt2_list(0, 0, 100, 223, pr, pose, cs).size() == 1 && cs.expired == 1);  // seen at 11, 91 frames ago: gone (the off-view copies of 12.. never entered)
        // round 3: a Z clear with more scene to come: what was drawn before it (the sky dome) is no caster, what comes after it is
        luz::background_done(false);
        CHECK(luz::tris().size() == 1);  // a depth read with most of the scene already drawn ends nothing
        luz::background_done(true);
        CHECK(luz::tris().empty());
        luz::collect(st, tv, 3, 12 + luz::kCacheFrames, true, pr, pose);
        CHECK(luz::tris().size() == 1);
        // round 4: the sky layer and the scenery are no casters
        luz::set_layer(::ps2::luz::kLayerSky);
        luz::collect(st, tv, 3, 1000, true, pr, pose);
        CHECK(luz::tris().empty());
        Vertex other[3];  // an object 200 px to the right, so that a frame always has something drawn
        for (int i = 0; i < 3; ++i) other[i] = tv[i], other[i].x += 200 * 16;
        const auto frame = [&](std::uint64_t f, bool scenery, int x1) {  // the list with the view cut at x1: 639 shows the scenery (x ~ 320), 100 does not
            luz::set_layer(::ps2::luz::kLayerWorld);
            if (scenery) luz::collect(st, tv, 3, f, true, pr, pose);
            luz::set_layer(::ps2::luz::kLayerOther);
            luz::collect(st, other, 3, f, true, pr, pose);
            return luz::rt2_list(0, 0, x1, 223, pr, pose, cs).size();
        };
        CHECK(frame(2000, true, 639) == 1);  // the scenery is no caster, in view
        CHECK(frame(2001, true, 100) == 2 && cs.kept == 1);  // nor out of it: the object now and the object remembered
        // round 5: scenery in a lamp's reach is for the lamps' rays alone; it is remembered out of view, unless it was moving
        luz::MapLights one{};
        const luz::Tri at = luz::tris()[0];
        one.count = 1, one.directional = -1, one.light[0].type = 2, one.light[0].radius = 5.0f;
        for (int k = 0; k < 3; ++k) one.light[0].pos[k] = at.p[0][k];
        luz::new_level(one);
        frame(2002, true, 100);
        CHECK(cs.kept == 0 && cs.level == 1 && cs.lamp == 0);  // another level; new, so it waits
        for (std::uint64_t f = 2100; f <= 2100 + luz::kStillFrames; ++f) CHECK(frame(f, true, 639) == 1 && cs.lamp == 1 && cs.lamp_changed == (f == 2100));  // and its tree is built once
        luz::rt2_list(0, 0, 639, 223, pr, pose, cs);
        frame(9000, false, 639);
        CHECK(cs.level == 0 && cs.lamp == 0);  // its place in view, not drawn: gone
        one.light[0].radius = 500.0f;
        luz::new_level(one);
        for (std::uint64_t f = 9100; f <= 9100 + luz::kStillFrames; ++f) frame(f, true, 639);
        frame(9900, false, 100);
        CHECK(cs.still == 1 && cs.lamp == 1);  // out of view long after: still there
        luz::new_level(one);
        for (std::uint64_t f = 10000; f <= 10000 + luz::kStillFrames; ++f) {
            for (auto &p : tv) p.x += 16 * 16;
            frame(f, true, 639);
        }
        frame(10020, false, 100);
        CHECK(cs.still == 0);  // no trail of old shapes
    }
    // Task 3: fit_light_box contains the 8 corners and is texel-snapped (half a texel of camera move does not shift the alignment)
    {
        const float f[8][3] = {{-50, -20, 10}, {50, -20, 10}, {-50, 20, 10}, {50, 20, 10}, {-400, -160, 900}, {400, -160, 900}, {-400, 160, 900}, {400, 160, 900}};
        const float dir[3] = {0.3f, -0.8f, 0.5f};
        const int kMap = 2048;
        const luz::LightBox b = luz::fit_light_box(f, dir, kMap);
        const auto dot = [](const float *a, const float *c) { return a[0] * c[0] + a[1] * c[1] + a[2] * c[2]; };
        CHECK(std::fabs(dot(b.right, b.up)) < 1e-4 && std::fabs(dot(b.right, b.fwd)) < 1e-4 && std::fabs(dot(b.up, b.fwd)) < 1e-4);
        CHECK(std::fabs(dot(b.fwd, dir) / std::sqrt(dot(dir, dir)) - 1.0f) < 1e-4);
        for (int i = 0; i < 8; ++i) {
            const float u = dot(b.right, f[i]), v = dot(b.up, f[i]), w = dot(b.fwd, f[i]);
            CHECK(u >= b.umin && u <= b.umin + b.texel * kMap);
            CHECK(v >= b.vmin && v <= b.vmin + b.texel * kMap);
            CHECK(w >= b.wmin && w <= b.wmax);
        }
        float g[8][3];
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 3; ++k) g[i][k] = f[i][k] + 0.5f * b.texel * b.right[k] + 0.5f * b.texel * b.up[k];
        const luz::LightBox c = luz::fit_light_box(g, dir, kMap);
        const double ru = c.umin / c.texel, rv = c.vmin / c.texel;
        std::printf("box: texel %.4f umin %.3f -> %.3f\n", b.texel, b.umin, c.umin);
        CHECK(c.texel == b.texel);
        CHECK(std::fabs(ru - std::round(ru)) < 1e-2 && std::fabs(rv - std::round(rv)) < 1e-2);
        CHECK(std::fabs(c.umin - b.umin) <= b.texel * 1.01f && std::fabs(c.vmin - b.vmin) <= b.texel * 1.01f);
    }
    // LUZ-RT: the grid lists a triangle in every cell its box covers, with the edges the shader's ray test reads
    {
        luz::LightBox axes{};
        axes.right[0] = axes.up[1] = axes.fwd[2] = 1.0f;
        const luz::Tri t[2] = {{{{0, 0, 5}, {4, 0, 5}, {0, 4, 5}}}, {{{3, 3, 1}, {4, 3, 1}, {3, 4, 1}}}};
        std::vector<std::uint32_t> g;
        const luz::RtStats st = luz::build_rt_grid(t, 2, axes, 4, g);
        CHECK(st.n == 4 && st.tris == 2 && st.refs == 17 && st.max_cell == 2 && st.over == 0);
        const std::uint32_t table = g[8 + 2 * 15];  // cell (3, 3): not split, both triangles in order
        CHECK(g[9 + 2 * 15] == 1 && g[table + 1] - g[table] == 2 && g[g[table]] == 0 && g[g[table] + 1] == 1);
        float e[12];
        std::memcpy(e, &g[g[2]], sizeof e);
        CHECK(e[3] == 5.0f && e[4] == 4.0f && e[9] == 4.0f && std::fabs(e[7] - 1.0f / 16.0f) < 1e-6f);
        // a crowded cell is split, and every sub-cell a triangle covers lists it
        const std::vector<luz::Tri> many(2000, t[0]);
        const luz::RtStats dense = luz::build_rt_grid(many.data(), many.size(), axes, 1, g);
        CHECK(g[9] > 1 && dense.max_cell == 2000 && dense.over == g[9] * g[9] && g[g[g[8]]] == 0);
    }
    // LUZ-RT2: every triangle lands in exactly one leaf, every box holds its children's, the stored edges are v1 - v0 and v2 - v0
    {
        std::vector<luz::Tri> t;
        for (int i = 0; i < 1000; ++i) {
            const float x = static_cast<float>(i % 10) * 3, y = static_cast<float>((i / 10) % 10) * 3, z = static_cast<float>(i / 100) * 3;
            t.push_back({{{x, y, z}, {x + 1, y, z}, {x, y + 1, z + 0.5f}}});
        }
        t.push_back(t[0]);  // equal Morton codes split in the middle
        std::vector<std::uint32_t> g;
        const luz::BvhStats st = luz::build_bvh(t.data(), t.size(), g);
        CHECK(st.tris == t.size() && g[0] == st.nodes && g[3] == t.size() && st.depth < luz::kBvhStack);
        std::vector<int> seen(t.size(), 0);
        bool boxes_ok = true;
        auto f = [&](std::uint32_t w) { float v; std::memcpy(&v, &g[w], 4); return v; };
        for (std::uint32_t n = 0; n < g[0]; ++n) {
            const std::uint32_t b = g[1] + 8 * n, a = g[b + 3], c = g[b + 7];
            if (a & 0x80000000u) {
                CHECK(c >= 1 && c <= static_cast<std::uint32_t>(luz::kBvhLeaf));
                for (std::uint32_t i = (a & 0x7FFFFFFFu); i < (a & 0x7FFFFFFFu) + c; ++i) {
                    ++seen[i];
                    for (int k = 0; k < 3; ++k) {
                        const float v0 = f(g[2] + 9 * i + k), v1 = v0 + f(g[2] + 9 * i + 3 + k), v2 = v0 + f(g[2] + 9 * i + 6 + k);
                        boxes_ok = boxes_ok && std::min({v0, v1, v2}) >= f(b + k) && std::max({v0, v1, v2}) <= f(b + 4 + k);
                    }
                }
            } else {
                CHECK(a > n && c > n && a < g[0] && c < g[0]);
                for (std::uint32_t ch : {a, c})
                    for (int k = 0; k < 3; ++k) boxes_ok = boxes_ok && f(g[1] + 8 * ch + k) >= f(b + k) && f(g[1] + 8 * ch + 4 + k) <= f(b + 4 + k);
            }
        }
        CHECK(boxes_ok && std::count(seen.begin(), seen.end(), 1) == static_cast<long>(t.size()));
        CHECK(f(g[1]) == 0.0f && f(g[1] + 4) == 28.0f && f(g[1] + 6) == 27.5f);  // the root holds the whole grid
    }
    {  // the lights of the game's effects: a list at 0x49F280, a camera at the origin looking down +z
        std::vector<std::uint8_t> r(kSize, 0);
        float cam[21] = {};
        cam[6] = cam[10] = cam[14] = 1.0f;
        const auto effect = [&](int i, std::uint32_t vtable, std::uint32_t colours, float x, float z, float red, float green, float blue) {
            const std::uint32_t e = 0x600000u + 0x400u * i;
            const float pos[3] = {x, 0, z}, size = 2.6f, rgb[3] = {red, green, blue};
            put32(r, 0x410000u + 4 * i, e), put32(r, e, vtable), put32(r, e + 0x30, 0x48), r[e + 0x14] = r[e + 0x15] = r[e + 0x18] = 1;
            put(r, e + 0x80, pos, 12), put(r, e + 0x9C, &size, 4), put(r, e + colours, rgb, 12), put(r, e + colours + 16, rgb, 12);
        };
        effect(0, 0x2B5D60u, 0xF0, 0, 20, 128, 185, 255), effect(1, 0x2B5D60u, 0xF0, 1, 20, 128, 185, 255);  // a checkpoint: two halos, one light
        effect(2, 0x2B5330u, 0x100, 40, 30, 168, 168, 168);   // smoke
        effect(3, 0x2B5330u, 0x100, 60, 30, 241, 106, 61);    // a fire
        effect(4, 0x2B5330u, 0x100, 0, -90, 241, 106, 61);    // behind the camera
        effect(5, 0x2B5300u, 0x130, 90, 30, 254, 149, 7), r[0x600000u + 0x400u * 5 + 0x15] = 0;  // an explosion that is over
        effect(6, 0x2B6380u, 0x130, -40, 30, 157, 112, 57), put32(r, 0x600000u + 0x400u * 6 + 0x30, 0x44);  // dust
        effect(7, 0x2B6380u, 0x130, 30, 60, 250, 128, 69), effect(8, 0x2B6380u, 0x130, 30, 60, 247, 97, 50);  // a blow; an explosion, half way
        const float blow[2] = {30, 5}, half[2] = {20, 10}, over[2] = {20, 21};
        put(r, 0x600000u + 0x400u * 7 + 0x190, blow, 8), put(r, 0x600000u + 0x400u * 8 + 0x190, half, 8);
        put32(r, 0x49F280u, 9), put32(r, 0x49F288u, 0x410000u);
        MapLights lamps{};
        EffectLight fx[kMaxEffects];
        CHECK(effect_lights(r.data(), kSize, cam, lamps, fx) == 3 && fx[2].pos[0] == 30 && fx[2].strength == 0.25f);
        put(r, 0x600000u + 0x400u * 8 + 0x190, over, 8);  // still in the list after its time
        CHECK(effect_lights(r.data(), kSize, cam, lamps, fx) == 2);
        CHECK(fx[0].pos[0] == 0.5f && fx[0].rgb[2] == 1.0f && fx[0].rgb[0] < 0.6f && std::fabs(fx[0].radius - 20.8f) < 0.01f && fx[1].pos[0] == 60);
        Flames flames;
        effect_lights(r.data(), kSize, cam, lamps, fx, &flames);
        CHECK(flames.count == 2 && flames.at[0].pos[0] == 60 && flames.at[1].pos[2] == -90);  // the nearest first, also behind the camera; the blue halo is no flame
        lamps.count = 1, lamps.light[0] = {2, {61, 0, 30}, {}, {1, 0.44f, 0.25f}, 20};
        CHECK(effect_lights(r.data(), kSize, cam, lamps, fx, &flames) == 1);  // the fire has its lamp
        CHECK(flames.count == 2);  // and is a flame all the same
        effect(3, 0x2B5330u, 0x100, 60, 30, 248, 192, 152);  // the same fire as a lantern's
        effect_lights(r.data(), kSize, cam, lamps, fx, &flames);
        CHECK(flames.count == 2 && flames.at[0].pos[0] == 60 && flames.at[0].size < 0 && flames.at[1].size > 0);
        effect(3, 0x2B5330u, 0x100, 60, 30, 241, 106, 61), effect(2, 0x2B5D60u, 0xF0, 60, 31, 252, 155, 97);  // a lantern not listed: a halo round it
        effect_lights(r.data(), kSize, cam, lamps, fx, &flames);
        CHECK(flames.count == 2 && flames.at[0].pos[0] == 60 && flames.at[0].size < 0 && flames.at[1].size > 0);
        effect(2, 0x2B5330u, 0x100, 40, 30, 168, 168, 168), effect(3, 0x2B5330u, 0x100, 60, 30, 255, 189, 157);  // a soul: blue light, no embers
        effect_lights(r.data(), kSize, cam, lamps, fx, &flames);
        CHECK(flames.count == 1 && (fx[0].pos[0] == 60 ? fx[0] : fx[1]).rgb[2] == 1.0f && (fx[0].pos[0] == 60 ? fx[0] : fx[1]).rgb[0] == 0.2f);
        effect(3, 0x2B5330u, 0x100, 60, 30, 241, 106, 61);
        put32(r, 0x410000u, 0xFFFFFFF0u);
        CHECK(effect_lights(r.data(), kSize, cam, lamps, fx) == 1);  // a bad pointer is skipped
        r[0x600000u + 0x400u + 0x17] = 1;  // the game puts the halo out
        CHECK(effect_lights(r.data(), kSize, cam, lamps, fx) == 0);
        put32(r, 0x49F280u, 301);
        CHECK(effect_lights(r.data(), kSize, cam, lamps, fx) == 0);
    }
    std::printf(g_failed ? "FAILED\n" : "ps2luztest PASS\n");
    return g_failed ? 1 : 0;
}
