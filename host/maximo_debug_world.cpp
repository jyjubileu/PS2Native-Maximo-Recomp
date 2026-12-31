// The Debug Menu's tab "World": the game held, one frame at a time or slowly, a free camera, the enemies held, and the shapes the game
// tests drawn over the picture. The game's code and numbers stay as they are: a held frame goes the way of the game's own pause.
#include "maximo_debug.hpp"

#include "f1_text.hpp"

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace maximo::debug {
namespace {

using f1text::tr;

// SLES_517.59 PAL
constexpr std::uint32_t kMain = 0x00313770, kState = kMain + 0x19A70;
constexpr std::uint32_t kPad = 0x0030FB00, kHeld = kPad + 268, kHeldBefore = kPad + 270, kPressed = kPad + 272;  // the first controller, a bit per button
constexpr std::uint32_t kPose = 0x00313800, kEye = 0x00313840;  // the view matrix the frame is drawn with, by columns, and where from
constexpr std::uint32_t kProjection[] = {0x00313780, 0x00313794, 0x003137A0, 0x003137A4};  // fx, fy, cx, cy
constexpr std::uint32_t kEntities = 0x00326F50, kAll = kEntities + 20600, kPlayerAt = kEntities + 20572, kSolid = kEntities + 20656, kTriggers = kEntities + 23392;
constexpr std::uint32_t kTypeAt = 8, kClassAt = 16, kAsleep = 28, kStateAt = 32, kNode = 60, kRadius = 260, kHeight = 264, kSpawn = 400;
constexpr std::uint32_t kEnemyClass = 3;
constexpr std::uint32_t kLevelWalls = 0x00345F70;  // the BGCollision: origin, +48 cell, +56 cells, +64 the grid, +112 the moving parts

struct Vec { float x = 0, y = 0, z = 0; };
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

bool pointer(std::uint32_t at) { return at >= 0x00080000 && at < ps2::kRamSize - 1024 && !(at & 3); }
float f32(std::uint32_t at) { return std::bit_cast<float>(ps2::ld32(at)); }
Vec vec(std::uint32_t at) { return {f32(at), f32(at + 4), f32(at + 8)}; }
void set_reg(ps2::Cpu &cpu, int r, std::uint32_t value) {
    cpu.r[r].d[0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));
}
Vec place_of(std::uint32_t entity) {
    const auto node = ps2::ld32(entity + kNode);
    return vec(pointer(node) ? node + 128 : entity + kSpawn);
}

// Time. Only the emulation thread but for the atomics.
std::atomic<int> g_steps{0};
bool g_holding = false, g_hud_goes_on = false;
unsigned g_count = 0, g_pressed = 0;  // the buttons pressed in the held frames: the next one that runs gets them

// The free camera.
std::mutex g_mutex;  // the input and the scene
struct Input { float side = 0, ahead = 0, up = 0, turn = 0, tilt = 0; bool fast = false; } g_input;
float g_mouse_x = 0, g_mouse_y = 0;
bool g_flying = false;  // the pose below is in use
Vec g_eye;
float g_yaw = 0, g_pitch = 0;
std::atomic<float> g_stick_turn{0};  // from the game's camera to the free one
constexpr std::uint32_t kPoseWords[] = {0, 1, 2, 12, 13, 14, 16, 17, 18, 20, 21, 22, 24, 25, 26};  // of the Camera: its place and its view matrix
std::uint32_t g_camera = 0, g_loads = 0;
std::array<std::uint32_t, std::size(kPoseWords)> g_games{}, g_ours{};

struct Turned { Vec right, down, ahead; };
// The free pose, moved once a frame; it begins where the game's camera is and looks.
Turned fly(Vec eye, Vec look) {
    static std::uint64_t moved = 0;
    if (const auto loads = ps2::state_loads(); !std::exchange(g_flying, true) || loads != g_loads) {
        g_loads = loads;
        g_eye = eye;
        g_yaw = std::atan2(look.x, look.z);
        g_pitch = std::asin(std::clamp(look.y / std::max(std::sqrt(dot(look, look)), 1e-6f), -1.0f, 1.0f));
        std::lock_guard lock(g_mutex);
        g_mouse_x = g_mouse_y = 0;
    }
    Input in;
    float mouse_x = 0, mouse_y = 0;
    if (std::exchange(moved, ps2::frames_run()) != ps2::frames_run()) {
        std::lock_guard lock(g_mutex);
        in = g_input;
        mouse_x = std::exchange(g_mouse_x, 0.0f), mouse_y = std::exchange(g_mouse_y, 0.0f);
    }
    if (g_fly_locked) in = {}, mouse_x = mouse_y = 0;
    constexpr float kTurn = 0.035f, kMouse = 0.0026f, kMove = 0.35f, kFast = 4.0f, kSteepest = 1.5f;
    g_yaw = std::remainder(g_yaw - in.turn * kTurn - mouse_x * kMouse, 6.2831853f);
    g_pitch = std::clamp(g_pitch + in.tilt * kTurn - mouse_y * kMouse, -kSteepest, kSteepest);  // as in first person: the stick down looks up, the mouse down looks down
    const Vec ahead{std::sin(g_yaw) * std::cos(g_pitch), std::sin(g_pitch), std::cos(g_yaw) * std::cos(g_pitch)}, right{-std::cos(g_yaw), 0, std::sin(g_yaw)};
    g_eye = g_eye + (ahead * in.ahead + right * in.side + Vec{0, in.up, 0}) * (kMove * (in.fast ? kFast : 1.0f));
    return {right, cross(ahead, right), ahead};
}

// The camera of a cut scene (PCutScenePlayer): its place, what it looks at and its roll, held here while the free one is in their place.
constexpr std::uint32_t kCutWords[] = {0xC0, 0xC4, 0xC8, 0xE0, 0xE4, 0xE8, 0xF0};
std::uint32_t g_cut = 0;
std::array<std::uint32_t, std::size(kCutWords)> g_cuts{};

Scene g_scene;

struct View {
    Vec right, down, ahead, move;
    float fx, fy, cx, cy, half_h;
    Vec to(Vec p) const { return {dot(right, p) + move.x, dot(down, p) + move.y, dot(ahead, p) + move.z}; }
    float across(Vec v) const { return (fx * v.x / v.z + cx - 2048.0f) / 320.0f; }
    float along(Vec v) const { return (fy * v.y / v.z + cy - 2048.0f) / half_h; }
};
View view() {
    const auto row = [](std::uint32_t r) { return Vec{f32(kPose + 4 * r), f32(kPose + 16 + 4 * r), f32(kPose + 32 + 4 * r)}; };
    return {row(0), row(1), row(2), vec(kPose + 48), f32(kProjection[0]), f32(kProjection[1]), f32(kProjection[2]), f32(kProjection[3]), ps2::g_options.pal ? 128.0f : 112.0f};
}

constexpr float kNear = 0.4f;
struct Pen {
    const View &view;
    Scene &out;
    void line(Vec a, Vec b, std::uint32_t color) const {
        constexpr std::size_t kMost = 12000;
        if (out.lines.size() >= kMost) return;
        Vec p = view.to(a), q = view.to(b);
        if (!(p.z > kNear) && !(q.z > kNear)) return;
        if (p.z < kNear) p = p + (q - p) * ((kNear - p.z) / (q.z - p.z));
        else if (q.z < kNear) q = q + (p - q) * ((kNear - q.z) / (p.z - q.z));
        const Scene::Line l{view.across(p), view.along(p), view.across(q), view.along(q), color};
        if (std::max(l.x0, l.x1) < -1 || std::min(l.x0, l.x1) > 1 || std::max(l.y0, l.y1) < -1 || std::min(l.y0, l.y1) > 1) return;
        out.lines.push_back(l);
    }
    void box(Vec centre, Vec a, Vec b, Vec c, std::uint32_t color) const {  // the half axes
        const auto corner = [&](int i) { return centre + a * (i & 1 ? 1.0f : -1.0f) + b * (i & 2 ? 1.0f : -1.0f) + c * (i & 4 ? 1.0f : -1.0f); };
        for (int i = 0; i < 8; ++i)
            for (const int bit : {1, 2, 4})
                if (!(i & bit)) line(corner(i), corner(i | bit), color);
    }
    void ring(Vec centre, Vec a, Vec b, std::uint32_t color) const {
        constexpr int kParts = 24;
        Vec last = centre + a;
        for (int i = 1; i <= kParts; ++i) {
            const float t = 6.2831853f * static_cast<float>(i) / kParts;
            const Vec next = centre + a * std::cos(t) + b * std::sin(t);
            line(last, next, color);
            last = next;
        }
    }
    void ball(Vec centre, float r, std::uint32_t color) const {
        ring(centre, {r, 0, 0}, {0, 0, r}, color), ring(centre, {r, 0, 0}, {0, r, 0}, color), ring(centre, {0, 0, r}, {0, r, 0}, color);
    }
    void label(Vec at, std::string text) const {
        const Vec p = view.to(at);
        if (p.z > kNear && out.labels.size() < 64) out.labels.push_back({view.across(p), view.along(p), std::move(text)});
    }
};

constexpr std::uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a = 255) { return r | g << 8 | b << 16 | a << 24; }
constexpr std::uint32_t kFloor = rgba(90, 230, 120), kWall = rgba(90, 160, 255), kOther = rgba(255, 220, 70), kBody = rgba(240, 240, 240), kSoft = rgba(70, 230, 230), kHit = rgba(255, 60, 50),
                        kTrigger = rgba(255, 150, 40), kSpent = rgba(150, 150, 150), kCameraArea = rgba(230, 90, 255);

void polygon(const Pen &pen, std::uint32_t poly, Vec near, const std::array<Vec, 4> *matrix) {
    constexpr float kReach = 30.0f;
    std::array<Vec, 3> p;
    bool close = false;
    for (std::uint32_t i = 0; i < 3; ++i) {
        const auto at = ps2::ld32(poly + 4 * i);
        if (!pointer(at)) return;
        p[i] = vec(at);
        if (matrix) p[i] = (*matrix)[0] * p[i].x + (*matrix)[1] * p[i].y + (*matrix)[2] * p[i].z + (*matrix)[3];
        const Vec d = p[i] - near;
        close |= dot(d, d) < kReach * kReach;
    }
    if (!close) return;
    const Vec n = cross(p[1] - p[0], p[2] - p[0]);
    const bool blocks_camera = ps2::ld32(poly + 12) & 2;  // the kind: without this bit, a surface of its own
    const auto color = !blocks_camera ? kOther : std::fabs(n.y) > 0.7f * std::sqrt(dot(n, n)) ? kFloor : kWall;
    for (int i = 0; i < 3; ++i) pen.line(p[i], p[(i + 1) % 3], color);
}

std::array<Vec, 4> matrix_of(std::uint32_t at) { return {vec(at), vec(at + 16), vec(at + 32), vec(at + 48)}; }

void walls(const Pen &pen, Vec near) {
    const float cell_x = f32(kLevelWalls + 48), cell_z = f32(kLevelWalls + 52);
    const int across = static_cast<int>(ps2::ld32(kLevelWalls + 56)), along = static_cast<int>(ps2::ld32(kLevelWalls + 60));
    const auto grid = ps2::ld32(kLevelWalls + 64);
    if (!(cell_x > 1.0f) || !(cell_z > 1.0f) || across <= 0 || along <= 0 || across > 1024 || along > 1024 || !pointer(grid)) return;
    const Vec origin = vec(kLevelWalls);
    const int x = static_cast<int>(std::floor((near.x - origin.x) / cell_x)), z = static_cast<int>(std::floor((near.z - origin.z) / cell_z));
    std::unordered_set<std::uint32_t> seen;  // a polygon is in every cell it touches
    for (int j = std::max(0, z - 2); j <= std::min(along - 1, z + 2); ++j)
        for (int i = std::max(0, x - 2); i <= std::min(across - 1, x + 2); ++i) {
            const auto cell = ps2::ld32(grid + 4 * static_cast<std::uint32_t>(j * across + i));
            if (!pointer(cell)) continue;
            for (std::uint32_t k = 0, n = std::min(ps2::ld32(cell + 8), 4096u); k < n; ++k)
                if (const auto poly = ps2::ld32(cell + 12 + 4 * k); pointer(poly) && seen.insert(poly).second) polygon(pen, poly, near, nullptr);
        }
    const auto moving = ps2::ld32(kLevelWalls + 120);
    if (!pointer(moving)) return;
    for (std::uint32_t i = 0, n = std::min(ps2::ld32(kLevelWalls + 112), 512u); i < n; ++i) {
        const auto node = ps2::ld32(moving + 4 * i), list = pointer(node) ? ps2::ld32(node + 260) : 0;
        if (!pointer(list) || f32(node + 44) < 0.5f || ps2::ld8(node + 62) & 32) continue;
        const auto matrix = matrix_of(node + 64);
        for (std::uint32_t k = 0, m = std::min(ps2::ld32(list + 8), 4096u); k < m; ++k)
            if (const auto poly = ps2::ld32(list + 12 + 4 * k); pointer(poly)) polygon(pen, poly, near, &matrix);
    }
}

void hit_boxes(const Pen &pen, std::uint32_t node, int depth) {  // as EntityBaseClass::MeshNodeCollision and SkeletonCollision go down the tree
    if (!pointer(node) || depth > 24) return;
    const auto box = ps2::ld32(node + 40);
    if (const auto kind = ps2::ld8(node + 60); kind && pointer(box)) {
        const auto m = matrix_of(node + 64);
        const Vec c = vec(box), half = vec(box + 16);
        pen.box(m[0] * c.x + m[1] * c.y + m[2] * c.z + m[3], m[0] * half.x, m[1] * half.y, m[2] * half.z, kind & 0x80 ? kHit : kSoft);
    }
    const auto list = node + (ps2::ld32(node + 4) == 2 ? 336u : 20u), children = ps2::ld32(list + 8);
    if (!pointer(children)) return;
    for (std::uint32_t i = 0, n = std::min(ps2::ld32(list), 64u); i < n; ++i) hit_boxes(pen, ps2::ld32(children + 4 * i), depth + 1);
}

void hits(const Pen &pen) {
    const auto list = ps2::ld32(kSolid + 8);
    if (!pointer(list)) return;
    for (std::uint32_t i = 0, n = std::min(ps2::ld32(kSolid), 384u); i < n; ++i) {
        const auto entity = ps2::ld32(list + 4 * i);
        if (!pointer(entity)) continue;
        const auto flags = ps2::ld32(entity + 268);
        const float r = f32(entity + kRadius), h = f32(entity + kHeight);
        if (flags & 0x01000000 && r > 0 && r < 100) {  // the cylinder that keeps two bodies apart
            const Vec foot = place_of(entity), up{0, h, 0};
            for (const Vec at : {foot, foot + up}) pen.ring(at, {r, 0, 0}, {0, 0, r}, kBody);
            for (const Vec side : {Vec{r, 0, 0}, Vec{-r, 0, 0}, Vec{0, 0, r}, Vec{0, 0, -r}}) pen.line(foot + side, foot + side + up, kBody);
        }
        if (flags & 0x06000000) hit_boxes(pen, ps2::ld32(entity + kNode), 0);
    }
}

template <class Visit> void each_entity(Visit visit) {
    const auto list = ps2::ld32(kAll + 8);
    if (!pointer(list)) return;
    for (std::uint32_t i = 0, n = std::min(ps2::ld32(kAll), 384u); i < n; ++i)
        if (const auto entity = ps2::ld32(list + 4 * i); pointer(entity)) visit(entity);
}

void areas(const Pen &pen, Vec near) {
    constexpr float kReach = 110.0f;
    const auto far = [&](Vec at) { return dot(at - near, at - near) > kReach * kReach; };
    const auto trigger = [&](Vec at, float r, bool spent) {
        if (!(r > 0) || r > 1000 || far(at)) return;
        pen.ball(at, r, spent ? kSpent : kTrigger);
        pen.label(at, tr(spent ? "gatilho já usado" : "gatilho"));
    };
    if (const auto list = ps2::ld32(kTriggers + 8); pointer(list))
        for (std::uint32_t i = 0, n = std::min(ps2::ld32(kTriggers), 512u); i < n; ++i)
            if (const auto t = ps2::ld32(list + 4 * i); pointer(t)) trigger(vec(t + 16), std::sqrt(std::max(0.0f, f32(t + 28))), ps2::ld8(t + 9) != 0);
    each_entity([&](std::uint32_t entity) {
        const auto type = ps2::ld32(entity + kTypeAt);
        if (ps2::ld32(entity + kClassAt) != 4) return;
        if (type == 4 || type == 20) return trigger(vec(entity + kSpawn), f32(entity + 432), false);
        if (type != 1) return;
        const auto shape = ps2::ld32(entity + 664);  // CamBox::PointInsideTriggerArea
        const Vec at = vec(entity + (shape ? 632 : 432));
        if (far(at)) return;
        if (shape == 0) {
            const Vec half = vec(entity + 448);
            const float t = f32(entity + 468) * 3.14159265f / 180.0f, c = std::cos(t), s = std::sin(t);  // shortcut: turned about Y only, as in the levels seen; the other two angles when a level uses them
            pen.box(at, Vec{c, 0, -s} * half.x, {0, half.y, 0}, Vec{s, 0, c} * half.z, kCameraArea);
        } else {
            pen.ball(at, f32(entity + 644), kCameraArea);
            if (shape == 2) pen.ball(vec(entity + 648), f32(entity + 660), kCameraArea), pen.line(at, vec(entity + 648), kCameraArea);
        }
        pen.label(at, tr("área de câmera"));
    });
}

int life_of(std::uint32_t enemy) {  // GetHealth, the 13th of its virtual functions, only reads a field: lw v0, n(a0)
    const auto table = ps2::ld32(enemy), function = pointer(table) ? ps2::ld32(table + 52) : 0;
    if (!pointer(function)) return -1;
    for (const auto word : {ps2::ld32(function), ps2::ld32(function + 4)})
        if (word >> 16 == 0x8C82) return static_cast<int>(ps2::ld32(enemy + (word & 0xFFFF)));
    return -1;
}

void enemies(const Pen &pen, Scene &out) {
    each_entity([&](std::uint32_t entity) {
        if (ps2::ld32(entity + kClassAt) != kEnemyClass) return;
        if (ps2::ld8(entity + kAsleep)) return void(++out.asleep);
        ++out.awake;
        const Vec at = place_of(entity);
        char text[96];
        std::snprintf(text, sizeof text, "%s %d  %s %d  %s %d", tr("Inimigo"), static_cast<int>(ps2::ld32(entity + kTypeAt)), tr("vida"), life_of(entity), tr("estado"), static_cast<int>(ps2::ld32(entity + kStateAt)));
        pen.label(at + Vec{0, f32(entity + kHeight) + 1.0f, 0}, text);
    });
}

void reaches(const Pen &pen) {
    each_entity([&](std::uint32_t entity) {
        std::array<std::array<float, 4>, 2> balls;
        if (ps2::ld32(entity + kClassAt) != kEnemyClass || ps2::ld8(entity + kAsleep) || !reach_of(entity, balls)) return;
        for (int i = 0; i < 2; ++i) {
            const auto &b = balls[i];
            if (!(b[3] > 0) || b[3] > 1000) continue;
            const Vec at{b[0], b[1], b[2]};
            pen.ring(at, {b[3], 0, 0}, {0, 0, b[3]}, i ? kHit : kOther);
            pen.line(place_of(entity), at, i ? kHit : kOther);
        }
    });
}

void framing(Scene &out) {  // the middle, the thirds, the safe area of a TV (90%) and, in 16:9, the 4:3 picture
    const auto line = [&](float x0, float y0, float x1, float y1, std::uint32_t c) { out.lines.push_back({x0, y0, x1, y1, c}); };
    const auto frame = [&](float x, float y, std::uint32_t c) { line(-x, -y, x, -y, c), line(-x, y, x, y, c), line(-x, -y, -x, y, c), line(x, -y, x, y, c); };
    for (const float t : {-1.0f / 3, 1.0f / 3}) line(t, -1, t, 1, kSpent), line(-1, t, 1, t, kSpent);
    line(0, -1, 0, 1, kBody), line(-1, 0, 1, 0, kBody);
    frame(0.9f, 0.9f, kFloor);
    if (ps2::widescreen()) frame(0.75f, 1, kOther);
}

bool held(std::uint32_t entity) { return g_on && ((g_enemies_held && ps2::ld32(entity + kClassAt) == kEnemyClass) || parked(entity)); }

}  // namespace

void step() { ++g_steps; }
void let_run() { g_steps = std::max(1, g_steps.load()); }

std::array<float, 3> camera_place() { return {f32(kEye), f32(kEye + 4), f32(kEye + 8)}; }
std::array<float, 3> camera_look() { return {f32(kPose + 8), f32(kPose + 24), f32(kPose + 40)}; }
bool flying() {
    const auto s = now();
    return g_on && g_fly && !g_fly_locked && (s.running || s.scene);
}
void turn_stick(std::uint8_t &x, std::uint8_t &y) {  // 0 to 255
    const float turn = g_stick_turn;
    if (!turn || !g_on || !g_fly || !g_fly_locked || !now().running) return;
    const float side = static_cast<float>(x - 128), ahead = static_cast<float>(128 - y), c = std::cos(turn), s = std::sin(turn);
    x = static_cast<std::uint8_t>(std::clamp(128 + static_cast<int>(std::lround(side * c - ahead * s)), 0, 255));
    y = static_cast<std::uint8_t>(std::clamp(128 - static_cast<int>(std::lround(side * s + ahead * c)), 0, 255));
}
void fly_mouse(float dx, float dy) {
    std::lock_guard lock(g_mutex);
    g_mouse_x += dx, g_mouse_y += dy;
}
void fly_pad(int lx, int ly, int rx, int ry, bool up, bool down, bool fast) {  // 0 to 255, as the game gets them
    const auto push = [](int v) { return std::abs(v - 128) < 16 ? 0.0f : static_cast<float>(v - 128) / 128.0f; };
    std::lock_guard lock(g_mutex);
    g_input = {push(lx), -push(ly), static_cast<float>(up) - static_cast<float>(down), push(rx), push(ry), fast};
}

void reset_world() {
    g_frozen = g_fly = g_enemies_held = false;
    g_slow = 1;
    g_show = 0;
    g_steps = 0;
}
void back_to_normal_time() { g_frozen = g_fly = false; }

void world_frame(bool playing) {
    Scene next;
    if (const unsigned show = g_show; playing && show) {
        const View v = view();
        const Pen pen{v, next};
        const auto player = ps2::ld32(kPlayerAt);
        const Vec near = g_fly || !pointer(player) ? vec(kEye) : place_of(player);
        if (show & kShowWalls) walls(pen, near);
        if (show & kShowAreas) areas(pen, near);
        if (show & kShowHits) hits(pen);
        if (show & kShowEnemies) enemies(pen, next);
        if (show & kShowReach) reaches(pen);
    }
    if (g_show & kShowFrame) framing(next);
    std::lock_guard lock(g_mutex);
    g_scene = std::move(next);
}
Scene scene() {
    std::lock_guard lock(g_mutex);
    return g_scene;
}

std::string world_changes() {
    std::string out;
    const auto add = [&](const std::string &what) { out += (out.empty() ? "" : ", ") + what; };
    if (g_frozen) add(tr("Jogo congelado"));
    else if (g_slow > 1) add(std::string(tr("Velocidade")) + " " + std::to_string(100 / g_slow) + "%");
    if (g_fly) add(tr("Câmera livre"));
    if (g_enemies_held) add(tr("Inimigos parados"));
    return out;
}

bool held_time(ps2::Cpu &cpu) {
    g_holding = false;
    if (!g_on || (!g_frozen && g_slow <= 1) || cpu.r[2].w[0] || cpu.r[17].w[0]) return false;  // paused, or the level is only starting
    const bool asked = waiting();
    bool run = asked || (!g_frozen && ++g_count % static_cast<unsigned>(g_slow) == 0);
    if (!run && g_steps > 0) --g_steps, run = true;
    if (run) {
        ps2::st16(kPressed, static_cast<std::uint16_t>(ps2::ld16(kPressed) | g_pressed));
        ps2::st16(kHeldBefore, static_cast<std::uint16_t>(ps2::ld16(kHeldBefore) & ~g_pressed));
        g_pressed = 0;
        return false;
    }
    g_pressed |= ps2::ld16(kPressed);
    if (g_frozen) g_pressed &= ps2::ld16(kHeld);  // what is still down when the next frame is let go
    g_holding = true;
    set_reg(cpu, 18, 0);
    return true;
}
bool held_frame(ps2::Cpu &cpu) {
    if (!std::exchange(g_holding, false)) return false;
    set_reg(cpu, 2, 1);
    set_reg(cpu, 17, 1);
    g_hud_goes_on = true;
    return true;
}
void held_hud(ps2::Cpu &cpu) {
    if (std::exchange(g_hud_goes_on, false)) set_reg(cpu, 17, 0);
}

bool enemy_turn(ps2::Cpu &cpu) { return held(cpu.r[17].w[0]); }
bool enemy_moves(ps2::Cpu &cpu) {
    if (!held(cpu.r[4].w[0])) return false;
    cpu.pc = cpu.r[31].w[0];
    return true;
}
void enemy_animates(ps2::Cpu &cpu) {
    if (held(cpu.r[4].w[0])) cpu.f[12] = 0;
}

void camera_in(ps2::Cpu &cpu) {  // the game goes on from its own pose
    const auto camera = cpu.r[4].w[0];
    if (!g_camera || camera != std::exchange(g_camera, 0)) return;
    for (std::size_t i = 0; i < std::size(kPoseWords); ++i)
        if (const auto at = camera + 4 * kPoseWords[i]; ps2::ld32(at) == g_ours[i]) ps2::st32(at, g_games[i]);  // else a loaded state
}
void camera_out(ps2::Cpu &cpu) {
    if (const auto state = ps2::ld32(kState); !g_on || !g_fly || (state != 1 && (state < 3 || state > 5))) {  // 3 to 5: a cut scene, from its fade on
        g_flying = false;
        g_stick_turn = 0;
        return;
    }
    const auto camera = cpu.r[16].w[0], pose = camera + 48;
    const auto [right, down, ahead] = fly(vec(camera), {f32(pose + 8), f32(pose + 24), f32(pose + 40)});
    const Vec at{-dot(right, g_eye), -dot(down, g_eye), -dot(ahead, g_eye)};
    const std::array<float, std::size(kPoseWords)> ours{g_eye.x, g_eye.y, g_eye.z, right.x, down.x, ahead.x, right.y, down.y, ahead.y, right.z, down.z, ahead.z, at.x, at.y, at.z};
    g_camera = camera;
    g_stick_turn = g_yaw - std::atan2(f32(pose + 8), f32(pose + 40));
    for (std::size_t i = 0; i < std::size(kPoseWords); ++i) {
        const auto word = camera + 4 * kPoseWords[i];
        g_games[i] = ps2::ld32(word);
        g_ours[i] = std::bit_cast<std::uint32_t>(ours[i]);
        ps2::st32(word, g_ours[i]);
    }
}

void cut_camera_in(ps2::Cpu &cpu) {
    cut_camera_out();
    if (!g_on || !g_fly) {
        g_flying = false;
        return;
    }
    const auto world = cpu.r[16].w[0], cut = world + 0x220 + ps2::ld32(world + 0x8724) * 0x2140;  // PWorld: its players and the one that is on
    if (!pointer(cut)) return;
    const auto ahead = fly(vec(cut + 0xC0), vec(cut + 0xE0) - vec(cut + 0xC0)).ahead;
    const Vec to = g_eye + ahead;
    const std::array<float, std::size(kCutWords)> ours{g_eye.x, g_eye.y, g_eye.z, to.x, to.y, to.z, 0};
    g_cut = cut;
    for (std::size_t i = 0; i < std::size(kCutWords); ++i) g_cuts[i] = ps2::ld32(cut + kCutWords[i]), ps2::st32(cut + kCutWords[i], std::bit_cast<std::uint32_t>(ours[i]));
}
void cut_camera_out() {
    if (const auto cut = std::exchange(g_cut, 0))
        for (std::size_t i = 0; i < std::size(kCutWords); ++i) ps2::st32(cut + kCutWords[i], g_cuts[i]);
}

}  // namespace maximo::debug
