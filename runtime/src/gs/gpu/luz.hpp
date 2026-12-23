#pragma once
// LUZ-01 (dynamic light and shadows, display-only): the frame's own 3D triangles in the game's world space. The projection is
// the game camera's (CAMERA-PROJECAO.md, the one rexao uses): x = cx + fx X/Z, y = cy + fy Y/Z (GS pixels, before XYOFFSET),
// z = K/Z + offset, so the view depth is K / (z - offset); view = R world + t, i.e. world = eye + R^T view.
#include "../luz_map.hpp"
#include "../gs.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace ps2::gs::luz {

struct Projection {
    float fx, fy, cx, cy, offset, K;
};

// The pose as gs.cpp reads it (0x313800..0x31383F, 0x313840): R by columns at [0..8] (column c = [3c..3c+2]), t at [9..11], eye at [12..14].
inline constexpr int kPoseValues = 15;

// (sx, sy) in primitive coordinates (vertex x/16, y/16), z the raw depth. Needs z != offset.
std::array<float, 3> to_world(float sx, float sy, std::uint32_t z, const Projection &p, const float pose[kPoseValues]);
// The inverse: {sx, sy, z}. z is NaN when the point is not in front of the camera.
std::array<float, 3> to_screen(const std::array<float, 3> &world, const Projection &p, const float pose[kPoseValues]);

// A depth-tested, depth-writing triangle/strip/fan (never a sprite or line) drawn into the scene's colour/depth pair: the filter that
// leaves out the HUD, the sky and the 2D (ZTST ALWAYS, no Z write, other buffers). `fbp`/`zbp` are in words (FBP*32, ZBP*32).
bool eligible(const State &s, std::uint32_t scene_fbp, std::uint32_t scene_zbp);

struct Tri {
    float p[3][3];  // world positions
};
inline constexpr std::size_t kMaxTris = 131072;

// Per frame: the eligible triangles of the scene pair (the pair of the latest eligible draw, as rexao's scene; a change of pair
// starts the list again). `proj`/`pose` null or `valid` false: nothing is kept and the frame is marked invalid.
void collect(const State &s, const Vertex *v, int count, std::uint64_t frame, bool valid, const Projection &proj, const float pose[kPoseValues]);
const std::vector<Tri> &tris();
void set_layer(int layer);  // round 4: the part of the game that draws what comes next (ps2/luz.hpp, Layer); the sky is no caster
void new_level(const MapLights &lights);  // another level: nothing kept from the last one casts a shadow
// (round 4: also a line for each point that changed: how far the blocker is, its layer, and whether the game stopped sending it)
// REX_LUZ_RT2_PROBE=1 (diagnostic): up to 64 surface points in view, tested against the sun again in the next frame. A point of the world that
// changes between lit and dark while still in view is a shadow that follows the camera, not the scene. One log line a frame.
void rt2_probe(const std::vector<Tri> &list, std::size_t current, int x0, int y0, int x1, int y1, const Projection &proj, const float pose[kPoseValues], const float dir[3], std::uint64_t frame);
// LUZ-RT2 round 3: a layer ended with more scene to come. The game draws the sky first (a dome and painted hills centred on the eye, writing Z),
// (round 4: told by its layer now, see set_layer; REX_LUZ_RT2_RULE=3 brings the draw order rule back)
// solid and then blended without Z write, then the scene, in some levels with a Z clear between. The dome would shade whatever the camera turns
// to, so it leaves the list: at a Z clear (rexao's trigger B) or where solid drawing resumes after the first blended run (collect).
void background_done(bool z_cleared);
bool frame_valid();      // the camera was usable for this frame's collected triangles
std::uint64_t dropped(); // triangles over the cap, this frame
// XYOFFSET of the scene pair's draws, in pixels (x, y), for turning a framebuffer pixel into primitive coordinates.
std::array<float, 2> scene_offset();

// Orthographic box of the directional light: light space u = right.p, v = up.p, w = fwd.p (fwd = the direction the light travels). The map
// covers u in [umin, umin + texel*map) and v likewise; w in [wmin, wmax] is the depth range.
struct LightBox {
    float right[3], up[3], fwd[3];
    float umin, vmin, wmin, wmax, texel;
};
// Fits the box around the 8 frustum corners (world). The texel size is rounded up to a quarter octave and umin/vmin snapped to whole texels,
// so a camera move leaves the texel grid fixed in the world (no shimmer).
LightBox fit_light_box(const float frustum_world[8][3], const float dir[3], int map = 2048);
// The scene rect (framebuffer pixels, inclusive) at the near/far view depth of this frame's triangles (far clamped to kShadowFar), then fitted.
// False when the frame has no triangles or no usable depth.
// shortcut: one map, so shadows end here (the receiver fades them out from 80%); cascades if far shadows are ever wanted. At 1200 (the Z24 range)
// a texel was 0.84 units, wider than 80 image pixels at Maximo's depth.
inline constexpr float kShadowFar = 150.0f;
bool build_box(int x0, int y0, int x1, int y1, const Projection &proj, const float pose[kPoseValues], const float dir[3], int map, LightBox &out);
int map_size();  // REX_LUZ_MAPA = 1024 | 2048 | 4096, default 2048

// LUZ-RT prototype (REX_LUZ_RT=1): the sun's shadow by one ray per pixel against the frame's triangles, instead of the shadow map.
// The rays are all parallel, so the structure is a 2D grid over the light's (u, v), with a k x k sub-grid in each cell (the frame's
// extent is hundreds of units, a character's mesh is thousands of triangles in two). `out` (u32 words, floats by bit cast):
// [0] n, [1] 0, [2] first triangle word, [3] umin, [4] vmin, [5] cells per unit in u, [6] in v, [7] 0; [8 .. 8+2*n*n] per cell
// (table word, k); per cell a table of k*k+1 starts (word offsets) followed by its indices; per triangle 12 words: (u0, v0, w0, wmin),
// (e1 uvw, 1/det), (e2 uvw, 0).
// A ray of constant (u, v) travelling to -w is Moller-Trumbore with the direction on an axis, hence the precomputed edges.
struct RtStats {
    int n = 0;
    std::size_t tris = 0, refs = 0, max_cell = 0, over = 0;  // over: sub-cells with more than kRtCellCap triangles (the shader drops the rest)
    float extent_u = 0, extent_v = 0;
};
inline constexpr std::size_t kRtCellCap = 1024;          // the same number is in rexao.wgsl luz_rt_shadow
inline constexpr std::size_t kRtPerCell = 16;           // a cell of more triangles than this is split
inline constexpr int kRtMaxSub = 64;
inline constexpr std::size_t kRtMaxRefs = 8u << 20;     // 32 MiB of indices; above it the grid is halved
RtStats build_rt_grid(const Tri *tris, std::size_t count, const LightBox &axes, int n, std::vector<std::uint32_t> &out);
// LUZ-RT2 prototype (REX_LUZ_RT2=1): a BVH of the frame's triangles for shadow rays in any direction (sun and point lights). LBVH: the
// triangles sorted by the Morton code of their centroid, split at the highest differing bit (Karras 2012; equal codes split in the middle),
// leaves of up to kBvhLeaf triangles. `out` (u32 words, floats by bit cast): [0] node count, [1] first node word (8), [2] first triangle word,
// [3] triangle count; per node 8 words (min xyz, a, max xyz, b): a leaf has a = 0x80000000 | first triangle, b = count; an inner node
// a = left, b = right (node indices); node 0 is the root. Per triangle 9 words: v0, e1 = v1 - v0, e2 = v2 - v0 (world).
struct BvhStats {
    std::size_t tris = 0, nodes = 0;
    int depth = 0;
};
inline constexpr int kBvhLeaf = 4;
inline constexpr int kBvhStack = 64;  // the same number is in rexao.wgsl luz_bvh_hit; a deeper tree is cut to leaves at this depth
// REX_LUZ_RT2_BVH=sah: a binned SAH split (12 bins, widest centroid axis) instead; measured: no GPU gain in the forest, 4.5 ms of CPU instead of 0.8.
BvhStats build_bvh(const Tri *tris, std::size_t count, std::vector<std::uint32_t> &out);
bool bvh_sah();      // REX_LUZ_RT2_BVH=sah
bool rt2();          // REX_LUZ_RT2=1
// LUZ-RT2 round 2: the game only draws what the camera sees, so a caster above or behind the camera (canopy, trunk) leaves the list and its
// shadow vanishes. The ray list = this frame's triangles + the earlier frames' triangles that now lie wholly outside the view frustum (one
// plane has all three corners outside), each kept kCacheFrames after it was last drawn, at most kCacheMax, all dropped at a camera cut.
// Triangles in view always come from this frame only; only those in view enter the cache. `x0..y1` is the scene rect (framebuffer pixels, inclusive), as build_box.
// REX_LUZ_RT2_CACHE=0 turns it off; =only gives the rays the kept triangles alone (evidence: what the cache brings back).
struct CacheStats {
    std::size_t current = 0, kept = 0, expired = 0, in_view = 0, over = 0;
    std::size_t still = 0, lamp = 0, level = 0;  // round 5: remembered scenery added for the lamps, all their scenery, all that is remembered
    bool cut = false;
    bool lamp_changed = true;  // lamp_list() is another than last frame's
};
inline constexpr std::uint64_t kCacheFrames = 90;  // 1.5 s at 60
inline constexpr std::size_t kCacheMax = 65536;
// Round 4 (the user's choice): what RenderWorld draws is no caster, so only characters and objects are in the list.
// Round 5: the lamps' rays also stop at the scenery in their reach (the lamp's own frame, the wall behind it): lamp_list(), filled by rt2_list. The
// sun's rays never see it. The game only draws what the camera shows, so that scenery is remembered by position for the whole level once drawn at
// the same place for kStillFrames; it leaves when its place is in view and the game has not drawn it for kGoneFrames.
inline constexpr std::uint64_t kStillFrames = 16, kGoneFrames = 8;
// Scenery at a place for less than this is moving (V_BOSS's ground rolls): each frame's shape would stay as one more caster over the new one.
inline constexpr std::uint64_t kMovedFrames = 4;
inline constexpr std::uint64_t kLampFrames = 8;  // between two trees of the lamps' scenery
inline constexpr std::size_t kFreshMax = 256;  // more new ones than this in a frame: a new place
inline constexpr std::size_t kStillMax = 262144;
const std::vector<Tri> &lamp_list();
const std::vector<Tri> &rt2_list(int x0, int y0, int x1, int y1, const Projection &proj, const float pose[kPoseValues], CacheStats &st);
int rt2_cache();     // REX_LUZ_RT2_CACHE: 1 (default), 0 off, 2 = only
// Round 2 root cause: the game sends casters off the screen (about 1750 eligible triangles a frame in the forest clearing), and the GS dropped
// them before collect because they lie wholly outside the scissor. With the rays they are collected (REX_LUZ_OFFSCREEN=0 turns it off;
// =1 does it in the other modes too); REX_LUZ_STATS counts them (offscreen). The cache above keeps what the game stops sending.
void note_offscreen(const State &s);
bool collect_offscreen();
bool rt();           // REX_LUZ_RT=1
int rt_grid();       // REX_LUZ_RT_GRID = 16..1024 cells a side, default 128

bool enabled();      // ps2::luz::enabled() (ps2/luz.hpp: REX_LUZ, REX_LUZ_DEBUG, F1) as latched at the last vblank
void latch();        // called at the vblank, so a switch never changes in the middle of a frame
bool debug_world();  // REX_LUZ_DEBUG=world
bool debug_mapa();   // REX_LUZ_DEBUG=mapa: the shadow depth map in a corner of the scene
inline bool debug_any() { return debug_world() || debug_mapa(); }
bool debug_stats();  // REX_LUZ_DEBUG=stats or REX_LUZ_STATS: log lines about the triangles and about when the light is applied (the picture is not touched)
float debug_period();  // REX_LUZ_DEBUG_PERIOD, world units per colour cycle (default 32: the scene spans a few tens of units)

}  // namespace ps2::gs::luz
