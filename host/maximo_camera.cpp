#include "maximo_camera.hpp"

#include "maximo_menu_mouse.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace maximo::camera {
namespace {

// SLES_517.59 PAL (ReverseEngineering/Controle/CAMERA-03-NATIVA.md): the static Camera (mode at +180, 0 = CameraFollow; the
// CameraFollow pointer at +188) and the CameraFollow fields. The labels are the hook sites of cmake/maximo-camera.cmake.
constexpr std::uint32_t kCamera = 0x0032CED0;
constexpr std::uint32_t kMode = 180, kFollow = 188;
constexpr std::uint32_t kEye = 32, kTarget = 64, kHeadcam = 280, kPitchRate = 428;  // CameraFollow offsets
constexpr std::uint32_t kApply = 0x0017831C;   // after CopyMatrix(sp+288, CameraFollow+96), before SetViewMatrix(camera, sp+288): the copy is rotated, not the persistent +96
constexpr std::uint32_t kL1 = 0x00178D4C;      // return of the L1 check (0x001789D0); v0 != 0 when the reorientation starts
constexpr std::uint32_t kHeadcamSite = 0x00177BF8;  // UpdateCameraPos, head camera branch
constexpr std::uint32_t kStartCut = 0x0017C700;     // CameraCutManager::StartCutCamera
constexpr std::uint32_t kInit = 0x001793C0, kReset = 0x00179600;  // CameraFollow::Init / Reset
constexpr std::uint32_t kMouse = 0x00178D0C;  // after ProcessPlayerIO returns in CameraFollow::Update
constexpr std::uint32_t kSites[] = {kMouse, kApply, kL1, kHeadcamSite, kStartCut, kInit, kReset};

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

// shortcut: fixed sensitivity (degrees per pixel, yaw and pitch), until a sensitivity option is asked for.
constexpr float kDegPerPixel = 0.15f;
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
// is written back like the native ProcessRightAnalogue does, so it persists; the pitch goes to g_pitch_deg. The head camera ignores the
// mouse for now (it reads +424/+428 as stick rates).
void mouse_look() {
    feed_script();
    const int dx = g_mx.exchange(0), dy = g_my.exchange(0);
    maximo::menu_mouse().observe();  // fresh even without the menu mouse installed
    if (!modern() || maximo::menu_mouse().active() || (dx == 0 && dy == 0)) return;  // dropped: a menu is up or the camera is classic
    const std::uint32_t follow = ps2::ld32(kCamera + kFollow);
    if (ps2::ld32(kCamera + kMode) != 0 || follow == 0 || ps2::ld32(follow + kHeadcam) == 1) return;
    const float a = kYawSign * dx * kDegPerPixel * 3.14159265358979f / 180.0f, c = std::cos(a), s = std::sin(a);
    const float ex = f32(follow + kEye) - f32(follow + kTarget), ez = f32(follow + kEye + 8) - f32(follow + kTarget + 8);
    put(follow + kEye, f32(follow + kTarget) + ex * c - ez * s);
    put(follow + kEye + 8, f32(follow + kTarget + 8) + ex * s + ez * c);
    g_pitch_deg = std::clamp(g_pitch_deg + dy * kDegPerPixel, kMinDeg, kMaxDeg);  // mouse down = stick down = camera up
}

}  // namespace

void mouse_motion(int dx, int dy) {
    g_mx.fetch_add(dx, std::memory_order_relaxed);
    g_my.fetch_add(dy, std::memory_order_relaxed);
}

bool modern() { return ps2::camera_modern(); }

void reset() { g_pitch_deg = 0.0f; }

void hook(ps2::Cpu &c, std::uint32_t, std::uint32_t site) {
    log_first(site);
    if (site == kMouse) {
        mouse_look();
        return;
    }
    if (!modern()) {
        g_pitch_deg = 0.0f;
        return;
    }
    switch (site) {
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
        const float y = f32(follow + kPitchRate);
        if (std::fabs(y) > kDeadZone) g_pitch_deg = std::clamp(g_pitch_deg - kDegPerFrame * y, kMinDeg, kMaxDeg);
        if (std::fabs(g_pitch_deg) > 1e-4f) apply(follow, c.r[29].w[0] + 288u);
        break;
    }
    default:  // head camera, StartCutCamera, CameraFollow::Init / Reset
        reset();
        break;
    }
}

}  // namespace maximo::camera

