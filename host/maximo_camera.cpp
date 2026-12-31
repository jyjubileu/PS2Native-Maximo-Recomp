#include "maximo_camera.hpp"

#include "maximo_menu_mouse.hpp"
#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/luz.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace maximo::camera {
namespace {

// SLES_517.59 PAL (ReverseEngineering/Controle/CAMERA-03-NATIVA.md): the static Camera (mode at +180, 0 = CameraFollow; the
// CameraFollow pointer at +188) and the CameraFollow fields. The labels are the hook sites of cmake/maximo-camera.cmake.
constexpr std::uint32_t kCamera = 0x0032CED0;
constexpr std::uint32_t kMode = 180, kFollow = 188;
constexpr std::uint32_t kEye = 32, kTarget = 64, kHeadcam = 280, kPitchRate = 428, kHeadYaw = 432, kHeadPitch = 436;  // CameraFollow offsets
constexpr std::uint32_t kApply = 0x0017831C;   // after CopyMatrix(sp+288, CameraFollow+96), before SetViewMatrix(camera, sp+288): the copy is rotated, not the persistent +96
constexpr std::uint32_t kL1 = 0x00178D4C;      // return of the L1 check (0x001789D0); v0 != 0 when the reorientation starts
constexpr std::uint32_t kHeadcamSite = 0x00177BF8;  // UpdateCameraPos, head camera branch
constexpr std::uint32_t kStartCut = 0x0017C700;     // CameraCutManager::StartCutCamera
constexpr std::uint32_t kInit = 0x001793C0, kReset = 0x00179600;  // CameraFollow::Init / Reset
constexpr std::uint32_t kMouse = 0x00178D0C;  // after ProcessPlayerIO returns in CameraFollow::Update
constexpr std::uint32_t kTargetIn = 0x00178D74;   // CameraFollow::Update, before UpdateTargetPos when v0 != 0
constexpr std::uint32_t kTargetOut = 0x00178D84;  // UpdateTargetPos returned
constexpr std::uint32_t kOrbitIn = 0x00177BB0;   // CameraFollow::UpdateCameraPos, entry
constexpr std::uint32_t kNoPush = 0x00177C34;    // UpdateCameraPos: the eye has moved, the native collision is next
constexpr std::uint32_t kOrbitOut = 0x001780B8;  // UpdateCameraPos: the native collision is over, the look direction and the view matrix are next
constexpr std::uint32_t kUpdateIn = 0x00178B30, kUpdateOut = 0x00178FB4;  // CameraFollow::Update, entry and the one way out
constexpr std::uint32_t kSites[] = {kUpdateIn, kUpdateOut, kMouse, kApply, kL1, kHeadcamSite, kStartCut, kInit, kReset, kTargetIn, kTargetOut, kOrbitIn, kNoPush, kOrbitOut};

constexpr float kDegPerFrame = 1.5f, kDeadZone = 0.3f, kMinDeg = -30.0f, kMaxDeg = 60.0f;
// The view matrix rows are in the game's row vector convention (v_view = [v_world 1] * M, rows of 16 bytes in memory; row 3 is the
// translation) and view Y points down the screen (GS Y grows downwards, projection y = 2048 + fy*Y/Z), so a positive pitch (camera
// up) is a positive rotation about the view X axis through the target.
constexpr float kYawSign = -1.0f;  // mouse right turns like stick right (cam_check mouse-gira)
constexpr float kSign = 1.0f;

float g_pitch_deg = 0.0f;
std::uint32_t g_follow = 0, g_loads = 0;
float f32(std::uint32_t a) { return std::bit_cast<float>(ps2::ld32(a)); }
void put(std::uint32_t a, float v) { ps2::st32(a, std::bit_cast<std::uint32_t>(v)); }

void log_first(std::uint32_t site) {
    static const bool on = [] { const char *v = std::getenv("PS2_CAMERA_LOG"); return v && v[0] == '1'; }();
    static bool seen[std::size(kSites)] = {};
    if (!on) return;
    for (std::size_t i = 0; i < std::size(kSites); ++i)
        if (kSites[i] == site && !seen[i]) {
            seen[i] = true;
            std::fprintf(stderr, "[camera] hook %08X first hit (modern %d)\n", site, modern() ? 1 : 0);
        }
}

// V' = V * T(-tv) * Rx(pitch) * T(tv), tv = the target in view space: the camera turns about the target's screen point.
void apply(std::uint32_t follow, std::uint32_t view) {
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = f32(view + 4 * i);
    const float t[3] = {f32(follow + kTarget), f32(follow + kTarget + 4), f32(follow + kTarget + 8)};
    float tv[3];
    for (int j = 0; j < 3; ++j) tv[j] = t[0] * m[j] + t[1] * m[4 + j] + t[2] * m[8 + j] + m[12 + j];
    const float a = kSign * g_pitch_deg * 3.14159265358979f / 180.0f, c = std::cos(a), s = std::sin(a);
    const auto rot = [&](float *v) {  // v' = v * Rx
        const float y = v[1] * c - v[2] * s, z = v[1] * s + v[2] * c;
        v[1] = y;
        v[2] = z;
    };
    for (int r = 0; r < 3; ++r) rot(&m[4 * r]);
    float d[3] = {m[12] - tv[0], m[13] - tv[1], m[14] - tv[2]};
    rot(d);
    for (int j = 0; j < 3; ++j) m[12 + j] = d[j] + tv[j];
    for (int r = 0; r < 4; ++r)
        for (int j = 0; j < 3; ++j) put(view + 16 * r + 4 * j, m[4 * r + j]);
}

// The modern camera against the walls. The native collision puts the eye back where it was (the turn is lost) and blocks the stick while
// Maximo is within 2 units of a wall. Here the game moves a free eye that ignores the walls, and the eye it shows is that one, tilted by
// the pitch and brought towards the target up to what is in the way, so every direction stays open.
constexpr float kNear = 1.0f, kSide = 0.5f, kGap = 0.35f;  // shortest distance; half size kept clear around the eye; gap to the wall (the game's units)
constexpr float kBack = 0.12f, kIn = 0.3f;                  // share of the way out, and in ahead of a corner, done per frame
constexpr int kHold = 12, kRamp = 12;                       // after a wall pushed the eye in: frames without going back out, then frames to reach full speed
constexpr float kDistance = 13.0f, kElevation = 12.0f * 3.14159265358979f / 180.0f;  // the eye from the target with nothing in the way and no pitch, whatever the ground does
constexpr float kSettle = 0.05f;                            // share of the way from the game's own angle to kElevation, per frame, when the orbit starts
constexpr float kAimSide = 0.3f, kAimUp = 0.12f, kAimJump = 15.0f;  // share of the way to Maximo the target goes per frame; from kAimJump away it goes there at once
constexpr float kAhead = 30.0f;                             // degrees to each side where a corner starts to bring the eye in
constexpr float kMaxElevation = 80.0f, kDeg = 3.14159265358979f / 180.0f;
constexpr std::uint32_t kWalls = 0x00345F70, kFindIntersect = 0x001714A0, kCameraWalls = 2;  // the BGCollision, its ray test, the mask the camera uses
constexpr std::uint32_t kNearWall = 25328;                                  // u8: the target is near a wall, no stick turn
constexpr std::uint32_t kEyeBefore = 240;                                   // the eye SetHeadCam (0x00179220) kept to put back when the head camera ends
constexpr std::uint32_t kPlayerPos = 384;                                   // pointer to the position it follows
constexpr std::uint32_t kPush = 25184, kPushTimer = 25228, kPushOn = 25232;  // the native push out of a wall: vector, time left, u8 on

struct Vec { float x, y, z; };
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float length(Vec a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
Vec get(std::uint32_t a) { return {f32(a), f32(a + 4), f32(a + 8)}; }
void put(std::uint32_t a, Vec v) { put(a, v.x), put(a + 4, v.y), put(a + 8, v.z); }

Vec g_free{}, g_shown{};   // the eye without walls and the one left in CameraFollow+32
bool g_orbit = false;      // both are valid
float g_length = 0.0f;     // distance shown
std::uint8_t g_near_wall = 0;
int g_hold = -kRamp;       // > 0: held; 0 down to -kRamp: speeding up
float g_level = 0.0f;      // elevation without the pitch, radians
bool g_aiming = false;     // between kTargetIn and kTargetOut
bool g_restarted = false;  // for the trace
bool g_running = false;     // this UpdateCameraPos is ours

bool showing(std::uint32_t follow) {  // false once the game itself moved the eye (reset, camera box, loaded state): start again from its eye
    const Vec e = get(follow + kEye);
    return g_orbit && e.x == g_shown.x && e.y == g_shown.y && e.z == g_shown.z;
}

// Between two Updates the game reads its eye elsewhere: the head camera puts it back when it ends (0x00179220), and the return from a scripted
// camera takes its distance to the target for good (0x00177400). An eye brought in by a wall there left the camera stuck inside Maximo.
// During the Update it is the shown one again: the free eye may be behind a wall, and the game would push it into Maximo.
void park(std::uint32_t follow) {
    if (showing(follow)) put(follow + kEye, g_free);
}

void unpark(std::uint32_t follow) {
    const Vec e = get(follow + kEye);
    if (g_orbit && e.x == g_free.x && e.y == g_free.y && e.z == g_free.z) put(follow + kEye, g_shown);
}

// Share of the way from a to b that is free (1 = all of it): the game's own ray test, on scratch below the stack, with every register put back.
float clear_share(ps2::Cpu &c, std::uint32_t depth, Vec a, Vec b, std::uint32_t mask = kCameraWalls) {
    static ps2::Cpu saved;
    saved = c;
    constexpr std::uint32_t kReturn = kOrbitOut;
    const std::uint32_t sp = (c.r[29].w[0] - 64u) & ~15u;
    put(sp, a), put(sp + 12, 1.0f), put(sp + 16, b), put(sp + 28, 1.0f);
    ps2::set32(c.r[29], sp);
    ps2::set32(c.r[4], kWalls), ps2::set32(c.r[5], sp), ps2::set32(c.r[6], sp + 16), ps2::set32(c.r[7], mask), ps2::set32(c.r[8], 0);
    ps2::set32(c.r[31], kReturn);
    c.budget = 1 << 30;  // never preempted in the middle
    ps2::call(c, kFindIntersect, depth + 1);
    for (int i = 0; i < 1000 && c.pc != kReturn && !(c.pc & ps2::kUnwind); ++i) ps2::dispatch(c, 0, depth + 1);  // only near kMaxDepth
    const bool hit = c.pc == kReturn && c.r[2].w[0] != 0;
    const float share = hit ? length(get(sp + 16) - a) / std::max(length(b - a), 1e-3f) : 1.0f;
    c = saved;
    return std::min(share, 1.0f);
}

bool ours(std::uint32_t follow) { return modern() && ps2::ld32(kCamera + kMode) == 0 && ps2::ld32(follow + kHeadcam) != 1; }

// The game's target trails Maximo by up to 6 units and moves up and down to keep his head and feet on the screen, so his distance and the angle
// depended on where he ran and jumped. Here it is always the point kAimHeight above him, eased.
constexpr std::uint32_t kTargetBefore = 80;  // the target UpdateTargetPos started from
constexpr float kAimHeight = 5.0f;           // the game's own
constexpr float kAimSlack = 4.0f;            // the most a long fall leaves him behind
void aim(std::uint32_t follow) {
    const Vec old = get(follow + kTargetBefore), way = get(ps2::ld32(follow + kPlayerPos)) + Vec{0.0f, kAimHeight, 0.0f} - old;
    const bool far = length(way) > kAimJump;
    put(follow + kTarget, old + (far ? way : Vec{way.x * kAimSide, way.y - std::clamp(way.y * (1.0f - kAimUp), -kAimSlack, kAimSlack), way.z * kAimSide}));
}

void orbit_in(std::uint32_t follow) {
    g_restarted = !showing(follow);
    if (g_restarted) {
        g_free = get(follow + kEye);
        const Vec v = g_free - get(follow + kTarget);
        g_length = length(v);
        g_level = std::asin(v.y / std::max(g_length, 1e-3f));
        g_hold = -kRamp;
    }
    g_orbit = true;
    put(follow + kEye, g_free);
    g_near_wall = ps2::ld8(follow + kNearWall);
    ps2::st8(follow + kNearWall, 0);
}

void orbit_out(ps2::Cpu &c, std::uint32_t depth, std::uint32_t follow) {
    ps2::st8(follow + kNearWall, g_near_wall);
    const float rate = f32(follow + kPitchRate);
    if (std::fabs(rate) > kDeadZone) g_pitch_deg = std::clamp(g_pitch_deg - kDegPerFrame * rate, kMinDeg, kMaxDeg);
    g_free = get(follow + kEye);
    const Vec target = get(follow + kTarget), v = g_free - target;
    const float full = kDistance, flat = std::hypot(v.x, v.z);  // the free eye only gives the direction
    if (flat < 1e-3f) {
        g_orbit = false;
        return;
    }
    g_level += (kElevation - g_level) * kSettle;
    const float up = std::clamp(g_level + g_pitch_deg * kDeg, -kMaxElevation * kDeg, kMaxElevation * kDeg);
    const Vec dir{v.x / flat * std::cos(up), std::sin(up), v.z / flat * std::cos(up)};
    const Vec side{-v.z / flat * kSide, 0.0f, v.x / flat * kSide}, over = Vec{-v.x / flat * std::sin(up), std::cos(up), -v.z / flat * std::sin(up)} * kSide;
    const Vec eye = target + dir * full;
    float share = clear_share(c, depth, target, eye);
    for (const Vec &corner : {side, side * -1.0f, over, over * -1.0f}) share = std::min(share, clear_share(c, depth, target, eye + corner));
    float room = share < 1.0f ? share * full - kGap : full;
    float soft = full;  // corners the turn may reach soon count in part, so the eye is already close when it gets there
    for (const float deg : {-20.0f, -10.0f, 10.0f, 20.0f}) {
        const float c0 = std::cos(deg * kDeg), s0 = std::sin(deg * kDeg);
        const float s1 = clear_share(c, depth, target, target + Vec{dir.x * c0 - dir.z * s0, dir.y, dir.x * s0 + dir.z * c0} * full);
        soft = std::min(soft, full * (1.0f - (1.0f - s1) * (1.0f - std::fabs(deg) / kAhead)));
    }
    if (room < g_length) g_hold = kHold;
    else if (g_hold > -kRamp) --g_hold;
    const float ease = soft < g_length ? kIn : kBack * static_cast<float>(std::max(0, -g_hold)) / kRamp;
    g_length = std::clamp(std::min(room, g_length + (soft - g_length) * ease), kNear, full);
    static const bool trace = [] { const char *v = std::getenv("PS2_CAMERA_LOG"); return v && v[0] == '2'; }();
    if (trace)
        std::fprintf(stderr, "[orbit] %llu full %.3f room %.3f soft %.3f length %.3f up %.2f yaw %.2f target %.3f %.3f %.3f restart %d player %.3f real %.2f\n", static_cast<unsigned long long>(ps2::frames_run()),
                     full, room, soft, g_length, up / kDeg, std::atan2(v.x, v.z) / kDeg, target.x, target.y, target.z, g_restarted ? 1 : 0, f32(ps2::ld32(follow + kPlayerPos) + 4), length(target + dir * g_length - get(ps2::ld32(follow + kPlayerPos)) - Vec{0.0f, 5.0f, 0.0f}));
    g_shown = target + dir * g_length;
    put(follow + kEye, g_shown);
}

// The game eases the look direction with a quaternion slerp (1, x, y, z), but never sets the 1 of the eased one: it starts as whatever the memory
// had. From 0, a level that began with a turn of more than 90 degrees settled on the opposite direction (-1, -x, -y, -z) for good, with the
// camera's back to Maximo: it looked like a broken first person. With the 1 there, the slerp always goes to the right side, also from such a state.
constexpr std::uint32_t kLookOne = 25480;

constexpr float kDegPerPixel = 0.15f;  // yaw and pitch at 100%
std::atomic<int> g_sensitivity{100};
std::atomic<int> g_mx{0}, g_my{0};  // pixels since the last poll: the window thread adds, the poll takes

struct Burst { std::uint64_t start, count; int dx, dy; };

// PS2_CAMERA_MOUSE_SCRIPT, headless only: "start:count:dx:dy;..." adds dx,dy pixels once per frame in [start, start+count)
void feed_script() {
    static const std::vector<Burst> script = [] {
        std::vector<Burst> v;
        const char *s = std::getenv("PS2_CAMERA_MOUSE_SCRIPT");
        while (s && *s) {
            unsigned long long a, b;
            int dx, dy, n = 0;
            if (std::sscanf(s, "%llu:%llu:%d:%d%n", &a, &b, &dx, &dy, &n) != 4) break;
            v.push_back({a, b, dx, dy});
            s += n;
            if (*s == ';') ++s;
        }
        return v;
    }();
    static std::uint64_t last = ~0ull;
    const std::uint64_t frame = ps2::frames_run();
    if (frame == last) return;  // once per frame, however many polls it has
    last = frame;
    for (const Burst &b : script)
        if (frame >= b.start && frame < b.start + b.count) mouse_motion(b.dx, b.dy);
}

// Once per frame, after ProcessPlayerIO and before the eye and the view matrix are built. The yaw turns the eye about the target in XZ and
// is written back like the native ProcessRightAnalogue does, so it persists; the pitch goes to g_pitch_deg. The head camera keeps
// its own angles, which ProcessHeadCam builds the view from.
void mouse_look() {
    feed_script();
    const int dx = g_mx.exchange(0), dy = g_my.exchange(0);
    maximo::menu_mouse().observe();  // fresh even without the menu mouse installed
    if (maximo::menu_mouse().active() || (dx == 0 && dy == 0)) return;  // dropped: a menu is up
    const std::uint32_t follow = ps2::ld32(kCamera + kFollow);
    if (ps2::ld32(kCamera + kMode) != 0 || follow == 0) return;
    const float deg = kDegPerPixel * g_sensitivity.load(std::memory_order_relaxed) / 100.0f;
    if (ps2::ld32(follow + kHeadcam) == 1) {  // the game's own limits
        put(follow + kHeadYaw, std::clamp(f32(follow + kHeadYaw) - dx * deg, -90.0f, 90.0f));
        put(follow + kHeadPitch, std::clamp(f32(follow + kHeadPitch) + dy * deg, -45.0f, 45.0f));
        return;
    }
    const float a = kYawSign * dx * deg * 3.14159265358979f / 180.0f, c = std::cos(a), s = std::sin(a);
    const Vec t = get(follow + kTarget), e = (modern() && showing(follow) ? g_free : get(follow + kEye)) - t;
    const Vec turned{t.x + e.x * c - e.z * s, t.y + e.y, t.z + e.x * s + e.z * c};
    if (modern() && showing(follow)) g_free = turned;
    else put(follow + kEye, turned);
    g_pitch_deg = std::clamp(g_pitch_deg + dy * deg, kMinDeg, kMaxDeg);  // mouse down = stick down = camera up
}

}  // namespace

void mouse_motion(int dx, int dy) {
    g_mx.fetch_add(dx, std::memory_order_relaxed);
    g_my.fetch_add(dy, std::memory_order_relaxed);
}

bool first_person() {
    const std::uint32_t follow = ps2::ld32(kCamera + kFollow);
    return ps2::ld32(kCamera + kMode) == 0 && follow && !(follow & 3u) && follow < ps2::kRamSize - 1024u && ps2::ld32(follow + kHeadcam) == 1;
}

void set_mouse_sensitivity(int percent) { g_sensitivity.store(percent, std::memory_order_relaxed); }

float way_open(ps2::Cpu &c, std::uint32_t depth, const float (&a)[3], const float (&b)[3]) { return clear_share(c, depth, {a[0], a[1], a[2]}, {b[0], b[1], b[2]}); }

float fall(ps2::Cpu &c, std::uint32_t depth, const float (&from)[3], float most) {
    constexpr std::uint32_t kGround = 0x40;  // the mask of BGCollision::GetGroundPos (0x001709A0)
    const float share = clear_share(c, depth, {from[0], from[1] + 1.0f, from[2]}, {from[0], from[1] - most, from[2]}, kGround);
    return share < 1.0f ? std::max(share * (most + 1.0f) - 1.0f, 0.0f) : -1.0f;
}

bool modern() { return ps2::camera_modern(); }

void reset() { g_pitch_deg = 0.0f; }  // the free eye resets itself (showing)

static bool g_scripted = false;  // the last RenderWorld was a cut scene's

bool skip_player_shadow(std::uint32_t volume) {
    if (!ps2::luz::enabled() || !ps2::luz::renderer_ready()) return false;
    // LUZ-RT2 round 2: the rays shadow every caster drawn in the scene (enemies, projectiles), so every volume of PShadowBuffer::Render is skipped
    if (ps2::luz::rt2_env()) return volume != 0;
    // [0x32BFAC] = Player, +212 = its Shadow, +12 = the shadow's volume (DL02); 0 for anything outside RAM
    const auto word = [](std::uint32_t a) { return a && !(a & 3u) && a <= ps2::kRamSize - 4u ? ps2::ld32(a) : 0u; };
    const std::uint32_t player = word(0x0032BFAC);
    const std::uint32_t shadow = player && player < ps2::kRamSize ? word(player + 212u) : 0u;
    return shadow && shadow < ps2::kRamSize && volume && word(shadow + 12u) == volume;
}

void note_layer(std::uint32_t site, std::uint32_t engine) {
    if (!ps2::luz::rt2_env() || !ps2::luz::enabled()) {
        ps2::luz::set_cut_camera(nullptr);  // (the light may go off in the middle of a cut scene)
        return;
    }
    // [0x0049F000] = the frame's display list (0x00181DB0): quadwords from +64, at most 0x8000 of them, the count used at +0xA3340
    constexpr std::uint32_t kList = 0x0049F000, kData = 64, kUsed = 0x000A3340, kQuadwords = 0x8000;
    static std::uint32_t from_list = 0, from = 0;
    static int layer = 0;
    const std::uint32_t list = ps2::ld32(kList) & 0x1FFFFFFFu;
    if (!list || list >= ps2::kRamSize - kUsed - 4) return;
    const std::uint32_t at = list + kData + std::min(ps2::ld32(list + kUsed), kQuadwords) * 16;
    if (site == 0x00132070 || site == 0x00132120) {
        from_list = list, from = at;
        // engine +0x8720: a cut scene is on: it draws its actors at the end of RenderWorld (0x0019C8D0), with its own camera
        const std::uint32_t scene = (engine & 0x1FFFFFFFu) + 0x8720u;
        if (site == 0x00132070) {
            g_scripted = scene < ps2::kRamSize && ps2::ld8(scene);
            if (!g_scripted) ps2::luz::set_cut_camera(nullptr);  // else note_cut_camera, later in this same call
        }
        layer = site == 0x00132120 ? ps2::luz::kLayerSky : ps2::luz::kLayerWorld;
        return;
    }
    if (site == 0x0019C8D0 && !g_scripted) return;
    if (from_list == list) ps2::luz::mark_layer(layer, list + kData, list + kData + kQuadwords * 16, from, at);
    from_list = 0;
}

void note_cut_camera(std::uint32_t sp) {
    if (!ps2::luz::rt2_env() || !ps2::luz::enabled() || (sp &= 0x1FFFFFFFu) >= ps2::kRamSize - 160u) return;
    const auto f = [&](std::uint32_t at) { const std::uint32_t w = ps2::ld32(sp + at); float v; std::memcpy(&v, &w, 4); return v; };
    const auto view = [&](int column, int row) { return f(32u + 16u * static_cast<std::uint32_t>(column) + 4u * static_cast<std::uint32_t>(row)); };
    const auto proj = [&](std::uint32_t i) { return f(96u + 4u * i); };
    // The projection is Maya's: the camera looks along -Z with Y up (w = -Z). Turned to the game's own form (Z ahead, Y down): both rows negated.
    const float s = proj(11) < 0.0f ? -1.0f : 1.0f;
    float v[ps2::luz::kCutValues] = {proj(0), s * proj(5), s * proj(8), s * proj(9), s * proj(10), proj(14)};
    float *r = v + 6;
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 3; ++row) r[3 * column + row] = (row ? s : 1.0f) * view(column, row);
    for (int k = 0; k < 3; ++k) r[12 + k] = -(r[3 * k] * r[9] + r[3 * k + 1] * r[10] + r[3 * k + 2] * r[11]);
    static int logs = 0;
    if (logs++ % 60 == 0 && logs < 1200) std::fprintf(stderr, "[luz-rt2] cut camera: fx %g fy %g centre %g,%g offset %g K %g w %g eye %.1f %.1f %.1f\n", v[0], v[1], v[2], v[3], v[4], v[5], proj(11), r[12], r[13], r[14]);
    ps2::luz::set_cut_camera(v);
}

void hook(ps2::Cpu &c, std::uint32_t depth, std::uint32_t site) {
    log_first(site);
    if (site == kMouse) {
        mouse_look();
        return;
    }
    static bool was_modern = modern();
    if (was_modern != modern()) {  // F1 changed it: the classic stick could not undo the tilt
        was_modern = !was_modern;
        reset();
    }
    switch (site) {
    case kUpdateIn:
        unpark(c.r[4].w[0]);
        break;
    case kUpdateOut:
        park(c.r[16].w[0]);
        break;
    case kTargetIn:
        g_aiming = c.r[2].w[0] != 0 && ours(c.r[16].w[0]);
        break;
    case kTargetOut:
        if (g_aiming) aim(c.r[16].w[0]);
        g_aiming = false;
        break;
    case kOrbitIn:
        g_running = ours(c.r[4].w[0]);
        if (g_running) {
            orbit_in(c.r[4].w[0]);
        } else {  // head camera or classic from now on: the game gets its eye back, without the pitch
            const std::uint32_t follow = c.r[4].w[0];
            if (showing(follow)) {
                put(follow + kEye, g_free);
                if (ps2::ld32(follow + kHeadcam) == 1) put(follow + kEyeBefore, g_free);
            }
            g_orbit = g_orbit && ps2::ld32(follow + kHeadcam) == 1;  // Maximo stands still in the head camera: the orbit goes on after it
        }
        break;
    case kNoPush:
        if (g_running) {  // an empty push that ends now: the game skips its own collision
            const std::uint32_t follow = c.r[16].w[0];
            put(follow + kPush, Vec{}), put(follow + kPush + 12, 0.0f), put(follow + kPushTimer, 0.0f);
            ps2::st8(follow + kPushOn, 1);
        }
        break;
    case kOrbitOut:
        if (g_running) orbit_out(c, depth, c.r[16].w[0]);
        put(c.r[16].w[0] + kLookOne, 1.0f);
        break;
    case kL1:
        if (c.r[2].w[0] != 0) reset();
        break;
    case kApply: {
        const std::uint32_t follow = c.r[16].w[0];
        const std::uint32_t loads = ps2::state_loads();
        if (follow != g_follow || loads != g_loads) {  // another CameraFollow (level change) or a loaded state
            g_follow = follow;
            g_loads = loads;
            reset();
        }
        if (ps2::ld32(kCamera + kMode) != 0) break;  // scripted camera (cut scene, boss): left alone
        if (ps2::ld32(follow + kHeadcam) == 1) {
            reset();
            break;
        }
        const bool tilted = !g_orbit && std::fabs(g_pitch_deg) > 1e-4f;  // the modern eye already has the pitch in it
        ps2::luz::set_camera_tilted(tilted);
        if (tilted) apply(follow, c.r[29].w[0] + 288u);
        break;
    }
    default:  // head camera, StartCutCamera, CameraFollow::Init / Reset
        reset();
        break;
    }
}

}  // namespace maximo::camera

