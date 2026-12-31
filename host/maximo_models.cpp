#include "maximo_models.hpp"

#include "maximo_random.hpp"
#include "maximo_skin.hpp"
#include "ps2/cpu.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace maximo::models {
namespace {
// SLES_517.59 PAL
constexpr std::uint32_t kGlobal = 0x0032C014, kLocal = 0x0032C07C;  // PResourceManager: the models (count, objects, numbers), and at +12 the animations
constexpr std::uint32_t kPackName = 0x0032C0C4;                     // empty: the next level reads its pack again
constexpr std::uint32_t kEffects = 0x004F7B90, kCreateOneshot = 0x00158190, kDeleteEffect = 0x00158980, kLoopCount = 0x00195360;
constexpr std::uint32_t kWorld = 0x00313770, kFrames = 0x002B49F0, kHill = 0xA5EDDC26;  // the world's root node, PAnimFrame's table of functions, and the hill of the room
constexpr struct { const char *name; std::uint32_t sector, size; } kWorlds[] = {
    {"Vila", 99759, 4863372}, {"Chefe da vila", 102134, 2676264}, {"Floresta", 92044, 5138896}, {"Navio", 94554, 5167188}, {"Cristal", 83866, 4974668},
    {"Cristal 5", 86296, 3026348}, {"Chefe do cristal", 87774, 2809224}, {"Mar Morto", 89146, 5933112}, {"Almas", 97078, 5489492}, {"Batalha final", 80853, 6169884}};
constexpr std::uint32_t kRoomPack = 102134, kRoomList = 44852, kRoomListSize = 20932;

struct Model { std::uint32_t id, object; bool global, skeleton; int bones; };
struct Motion { std::uint32_t id, object; bool global; };

std::mutex g_mutex;  // everything below
std::atomic<bool> g_room{false}, g_entered{false};
int g_world = 0, g_loaded = -1;
std::vector<Model> g_models;     // of the chosen kind
std::vector<Motion> g_motions;   // that fit the chosen model
std::uint64_t g_signature = 0;
Kind g_kind = Kind::characters;
int g_model = 0, g_motion = 0;
bool g_on_show = false, g_turns = true, g_fresh = true;  // fresh: the list changed under the choice
enum class Stage { idle, creating, removing, looping } g_stage = Stage::idle;
std::uint32_t g_effect = 0, g_node = 0;  // the game's number of the effect, and its model
std::pair<std::uint32_t, std::uint32_t> g_made{};  // model and animation of it
std::array<float, 3> g_spot{};
float g_angle = 0;

bool pointer(std::uint32_t at) { return at >= 0x00100000 && at < ps2::kRamSize - 1024 && !(at & 3); }
void put(std::uint32_t at, float v) { ps2::st32(at, std::bit_cast<std::uint32_t>(v)); }
float f32(std::uint32_t at) { return std::bit_cast<float>(ps2::ld32(at)); }

// The names of a model's nodes, as the game's PMNode::Find goes through them.
void names(std::uint32_t node, std::unordered_set<std::uint32_t> &out, int depth = 0) {
    if (!pointer(node) || depth > 40 || out.size() > 400) return;
    out.insert(ps2::ld32(node + 8));
    const auto n = std::min(ps2::ld32(node + 0x14), 128u), list = ps2::ld32(node + 0x1C);
    if (pointer(list))
        for (std::uint32_t i = 0; i < n; ++i) names(ps2::ld32(list + 4 * i), out, depth + 1);
}
// The game makes an effect with one pass of its drawing only: all of them, as in an enemy.
void whole(std::uint32_t node, int depth = 0) {
    if (!pointer(node) || depth > 40) return;
    ps2::st8(node + 0x3E, ps2::ld8(node + 0x3E) & 0x7F);
    const auto n = std::min(ps2::ld32(node + 0x14), 128u), list = ps2::ld32(node + 0x1C);
    if (pointer(list))
        for (std::uint32_t i = 0; i < n; ++i) whole(ps2::ld32(list + 4 * i), depth + 1);
}
// The level's second look: the hill sinks and its house goes, a movement of the world that a trigger starts when the boss wakes.
void sink(std::uint32_t node, int depth = 0) {
    if (!pointer(node) || depth > 8) return;
    if (const auto anim = ps2::ld32(node + 0x24); pointer(anim) && ps2::ld32(anim) == kFrames && ps2::ld16(anim + 0x24)) {
        put(anim + 0x2C, static_cast<float>(ps2::ld16(anim + 0x24)) - 0.5f);  // almost at its end: the game itself does the last step
        ps2::st16(anim + 0x20, 1), ps2::st8(anim + 0x2A, 1);
    }
    const auto n = std::min(ps2::ld32(node + 0x14), 64u), list = ps2::ld32(node + 0x1C);
    if (pointer(list))
        for (std::uint32_t i = 0; i < n; ++i) sink(ps2::ld32(list + 4 * i), depth + 1);
}
// The scenery's blocks, each with a mesh of pieces of 0x90 bytes, one texture a piece, the see-through ones last.
template <typename F> void each_block(std::uint32_t block, F &&f, int depth = 0) {
    if (!pointer(block) || depth > 12) return;
    if (const auto mesh = ps2::ld32(block); pointer(mesh) && pointer(ps2::ld32(mesh))) f(mesh);
    for (std::uint32_t k = 0; k < 4; ++k) each_block(ps2::ld32(block + 8 + 4 * k), f, depth + 1);
}
int fell_trees() {
    constexpr std::uint32_t kPiece = 0x90, kTexture = 0x18, kLeaves = 11, kTrunk = 12;  // their places among the level's textures
    const auto tree = ps2::ld32(kWorld + 8);
    if (!pointer(tree)) return 0;
    const auto root = ps2::ld32(tree);
    std::uint32_t first = ~0u;  // the level's first texture is its grass, which the scenery uses
    each_block(root, [&](std::uint32_t mesh) {
        for (std::uint32_t i = 0; i < ps2::ld32(mesh + 4); ++i) first = std::min(first, ps2::ld32(ps2::ld32(mesh) + i * kPiece + kTexture));
    });
    int felled = 0;
    each_block(root, [&](std::uint32_t mesh) {
        const auto pieces = ps2::ld32(mesh);
        for (std::uint32_t i = 0; i < ps2::ld32(mesh + 4);) {
            const auto count = ps2::ld32(mesh + 4), clear = std::uint32_t{ps2::ld16(mesh + 8)}, texture = ps2::ld32(pieces + i * kPiece + kTexture) - first;
            if ((texture != kLeaves && texture != kTrunk) || count < 2) { ++i; continue; }  // the game wants one piece at least
            for (auto k = i; k + 1 < count; ++k)  // to the end, past the count, where the game still frees it
                for (std::uint32_t at = pieces + k * kPiece, e = at + kPiece; at < e; at += 4) {
                    const auto kept = ps2::ld32(at);
                    ps2::st32(at, ps2::ld32(at + kPiece)), ps2::st32(at + kPiece, kept);
                }
            if (i >= count - clear) ps2::st16(mesh + 8, static_cast<std::uint16_t>(clear - 1));
            ps2::st32(mesh + 4, count - 1), ++felled;
        }
    });
    return felled;
}
bool clear_field() {  // false: the world is not there yet
    const auto world = ps2::ld32(kWorld);
    if (!pointer(world)) return false;
    const auto n = std::min(ps2::ld32(world + 0x14), 256u), list = ps2::ld32(world + 0x1C);
    if (pointer(list))
        for (std::uint32_t i = 0; i < n; ++i)
            if (const auto node = ps2::ld32(list + 4 * i); pointer(node) && ps2::ld32(node + 8) == kHill) {
                const auto parts = std::min(ps2::ld32(node + 0x14), 64u), of = ps2::ld32(node + 0x1C);
                for (std::uint32_t k = 1; pointer(of) && k < parts; ++k)  // after the ground itself: the house, whole and broken, and its dust, far below
                    if (const auto part = ps2::ld32(of + 4 * k); pointer(part)) put(part + 0x84, f32(part + 0x84) - 500);
                std::fprintf(stderr, "[models] %d pieces of trees out\n", fell_trees());
                return sink(node), true;
            }
    return false;
}
template <typename F> void each(std::uint32_t table, F f) {
    const auto n = std::min(ps2::ld32(table), 1024u), objects = ps2::ld32(table + 4), ids = ps2::ld32(table + 8);
    if (pointer(objects) && pointer(ids))
        for (std::uint32_t i = 0; i < n; ++i)
            if (const auto o = ps2::ld32(objects + 4 * i); pointer(o)) f(ps2::ld32(ids + 4 * i), o);
}

void find_motions() {
    g_motions.clear(), g_motion = 0;
    if (g_models.empty()) return;
    std::unordered_set<std::uint32_t> bones;
    names(g_models[g_model].object, bones);
    bones.erase(0);
    std::vector<std::pair<int, Motion>> found;  // the share of its tracks that have a node in the model
    for (const bool global : {false, true})
        each((global ? kGlobal : kLocal) + 12, [&](std::uint32_t id, std::uint32_t object) {
            const auto n = std::min(ps2::ld32(object + 8), 256u), tracks = ps2::ld32(object + 12);
            if (!n || !pointer(tracks)) return;
            int hits = 0;
            for (std::uint32_t i = 0; i < n; ++i) hits += static_cast<int>(bones.count(ps2::ld32(tracks + 24 * i)));
            if (hits * 10 >= static_cast<int>(n) * 6) found.push_back({hits * 100 / static_cast<int>(n), {id, object, global}});
        });
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (const auto &f : found) g_motions.push_back(f.second);
}
void find_models() {
    g_models.clear(), g_model = 0;
    const bool global = g_kind == Kind::global;
    each(global ? kGlobal : kLocal, [&](std::uint32_t id, std::uint32_t object) {
        const bool skeleton = ps2::ld32(object + 4) == 2;
        if (!global && skeleton != (g_kind == Kind::characters)) return;
        std::unordered_set<std::uint32_t> bones;
        names(object, bones);
        g_models.push_back({id, object, global, skeleton, static_cast<int>(bones.size())});
    });
    std::stable_sort(g_models.begin(), g_models.end(), [](const Model &a, const Model &b) { return a.skeleton > b.skeleton || (a.skeleton == b.skeleton && a.bones > b.bones); });
    find_motions();
}
std::pair<std::uint32_t, std::uint32_t> chosen() {
    if (g_models.empty()) return {};
    const auto &m = g_models[g_model];
    const auto motion = g_motions.empty() ? 0 : (g_motions[g_motion].global ? 0x82000000u : 0x02000000u) | g_motions[g_motion].id;
    return {(m.global ? 0x81000000u : 0x01000000u) | m.id, motion};
}
std::uint32_t node_of(std::uint32_t effect) {  // 0: the game has taken it away
    const auto n = std::min(ps2::ld32(kEffects), 128u), list = ps2::ld32(kEffects + 8);
    if (effect && pointer(list))
        for (std::uint32_t i = 0; i < n; ++i)
            if (const auto e = ps2::ld32(list + 4 * i); pointer(e) && ps2::ld32(e + 8) == effect) return ps2::st8(e + 12, 1), ps2::ld32(e + 4);  // 12: with the level's lights
    return 0;
}
template <typename N> void step_in(int &at, N count, int step) {
    const int n = static_cast<int>(count);
    at = n ? ((at + step) % n + n) % n : 0;
}
}  // namespace

int worlds() { return static_cast<int>(std::size(kWorlds)); }
const char *world_name(int world) { return kWorlds[world].name; }
int world() { std::lock_guard lock(g_mutex); return g_world; }
void set_world(int world) { std::lock_guard lock(g_mutex); g_world = (world + worlds()) % worlds(); }
bool in_room() { return g_room; }
bool world_loaded() { std::lock_guard lock(g_mutex); return g_loaded == g_world; }
void enter_from_title() { g_room = g_entered = true; }
void enter() {
    enter_from_title();
    ps2::st8(kPackName, 0);
    debug::go_to_level(kRoomLevel);
}
void leave() {
    if (g_room.exchange(false)) ps2::st8(kPackName, 0);
    std::lock_guard lock(g_mutex);
    g_loaded = -1;
}
bool just_entered() { return g_entered.exchange(false); }

View view() {
    std::lock_guard lock(g_mutex);
    View v{g_kind, g_model, static_cast<int>(g_models.size()), g_motion, static_cast<int>(g_motions.size())};
    if (!g_models.empty()) v.id = g_models[g_model].id, v.bones = g_models[g_model].bones, v.who = g_models[g_model].global ? "" : random::who_has(v.id);
    if (!g_motions.empty()) v.motion_id = g_motions[g_motion].id;
    v.shown = g_on_show, v.turns = g_turns;
    return v;
}
void next_kind(int step) {
    std::lock_guard lock(g_mutex);
    constexpr int n = static_cast<int>(Kind::kKinds);
    g_kind = static_cast<Kind>((static_cast<int>(g_kind) + step + n) % n), g_signature = 0;
}
void next_model(int step) {
    std::lock_guard lock(g_mutex);
    if (g_on_show) step_in(g_model, g_models.size(), step);
    g_on_show = g_fresh = true;
}
void next_motion(int step) {
    std::lock_guard lock(g_mutex);
    step_in(g_motion, g_motions.size(), step), g_on_show = true;
}
void toggle_turn() { std::lock_guard lock(g_mutex); g_turns = !g_turns; }
void hide() { std::lock_guard lock(g_mutex); g_on_show = false; }

void frame(const debug::Snapshot &s) {
    // For tests without a window: PS2_TEST_ROOM=<world>,<kind>,<model>,<frames for each>: from the title; that model and the next ones, one after the other.
    static const auto test = [] {
        std::array<int, 4> t{-1, 0, 0, 0};
        std::sscanf(ps2::os::env("PS2_TEST_ROOM").c_str(), "%d,%d,%d,%d", &t[0], &t[1], &t[2], &t[3]);
        return t;
    }();
    static bool ready = false;
    if (test[0] >= 0 && !g_room && s.running) set_world(test[0]), enter();
    if (g_room && s.player && s.level != kRoomLevel && !debug::waiting()) leave();
    std::lock_guard lock(g_mutex);
    if (!s.player) {
        g_effect = g_node = 0, g_stage = Stage::idle, g_signature = 0, g_on_show = false;
        return;
    }
    const auto signature = (std::uint64_t{ps2::ld32(kLocal + 4)} << 32 | ps2::ld32(kLocal)) ^ std::uint64_t{ps2::ld32(kGlobal + 4)} << 8 ^ (static_cast<std::uint64_t>(g_kind) + 1) << 60;
    if (signature != std::exchange(g_signature, signature)) {
        find_models(), g_fresh = false;
        if (g_room && s.level == kRoomLevel) g_on_show = true, std::fprintf(stderr, "[models] the field %s\n", clear_field() ? "is flat" : "was not found");
        std::fprintf(stderr, "[models] %zu of the kind %d; %u models and %u animations of the level, %u and %u of the game\n", g_models.size(), static_cast<int>(g_kind),
                     ps2::ld32(kLocal), ps2::ld32(kLocal + 12), ps2::ld32(kGlobal), ps2::ld32(kGlobal + 12));
    }
    if (std::exchange(g_fresh, false)) find_motions();
    if (test[0] >= 0 && g_room && s.level == kRoomLevel && s.running) {
        static std::uint64_t next = 0;
        if (!std::exchange(ready, true)) g_kind = static_cast<Kind>(test[1]), g_signature = 0, next = ps2::frame_count() + 60;
        else if (test[3] && ps2::frame_count() >= next && !g_models.empty()) {
            static int shown = test[2];
            if (shown >= static_cast<int>(g_models.size())) {  // the next kind
                std::fprintf(stderr, "[models] all of the kind %d shown\n", static_cast<int>(g_kind));
                g_kind = static_cast<Kind>((static_cast<int>(g_kind) + 1) % static_cast<int>(Kind::kKinds)), g_signature = 0, shown = 0;
                return;
            }
            g_model = shown++, g_on_show = true, next = ps2::frame_count() + test[3];
            find_motions();
            if (!g_motions.empty()) g_motion = shown % static_cast<int>(g_motions.size());
            std::fprintf(stderr, "[models] on show %d: %u, %d bones, %zu animations%s%s\n", g_model, g_models[g_model].id, g_models[g_model].bones, g_motions.size(), g_motions.empty() ? "" : ", first ",
                         g_motions.empty() ? "" : std::to_string(g_motions[0].id).c_str());
        }
    }
    if (!(g_node = node_of(g_effect))) return;
    if (g_turns && s.running) g_angle = std::remainder(g_angle + 1.0f, 360.0f);
    for (std::uint32_t i = 0; i < 3; ++i) put(g_node + 0x80 + 4 * i, g_spot[i]), put(g_node + 0x90 + 4 * i, i == 1 ? g_angle : 0.0f);
    ps2::st8(g_node + 0x3E, ps2::ld8(g_node + 0x3E) | 8);
    if (const auto list = ps2::ld32(g_node + 0x1C); ps2::ld32(g_node + 4) == 2 && pointer(list))  // a skeleton walks in its place
        if (const auto root = ps2::ld32(list); pointer(root) && ps2::ld32(root + 4) == 3) ps2::st8(root + 0x3D, ps2::ld8(root + 0x3D) & ~1);
}

bool call(debug::Call &call, std::uint32_t record, const debug::Snapshot &s) {
    std::lock_guard lock(g_mutex);
    const auto want = g_on_show ? chosen() : std::pair<std::uint32_t, std::uint32_t>{};
    g_node = node_of(g_effect);
    if (g_stage == Stage::looping) {
        g_stage = Stage::idle;
        whole(g_node);
        if (g_node && g_made.second) {
            call = {kLoopCount, 0, 1, 0, g_node};  // for ever
            return true;
        }
    }
    if (g_node && want == g_made) return false;
    if (g_node) {
        g_stage = Stage::removing;
        call = {kDeleteEffect, std::exchange(g_effect, 0), 0, 0, kEffects};
        return true;
    }
    if (!want.first) return false;
    if (want.first != g_made.first) {
        const auto eye = debug::camera_place(), look = debug::camera_look();
        const bool fly = debug::g_fly;  // with the game frozen too
        const float dx = fly ? look[0] : s.place[0] - eye[0], dz = fly ? look[2] : s.place[2] - eye[2], far = std::max(std::hypot(dx, dz), 0.001f), x = dx / far, z = dz / far;
        g_angle = std::atan2(-x, -z) * 57.29578f;  // turned to the camera
        if (fly) g_spot = {eye[0] + x * 8, eye[1] - 1.5f, eye[2] + z * 8};  // the free camera: in front of it, the body (not the feet) at its height
        else g_spot = {s.place[0] + x * 3 - z * 6, s.place[1], s.place[2] + z * 3 + x * 6};  // beyond the player and a little to the right
        std::fprintf(stderr, "[models] at %.1f %.1f %.1f, %s\n", g_spot[0], g_spot[1], g_spot[2], fly ? "by the free camera" : "by the player");
    }
    for (std::uint32_t i = 0; i < 4; ++i) put(record + 4 * i, i < 3 ? g_spot[i] : 1.0f), put(record + 16 + 4 * i, i == 1 ? g_angle : 0.0f);
    g_made = want, g_stage = Stage::creating;
    call = {kCreateOneshot, want.first, want.second, record, kEffects, record + 16, 0.5f};  // 0.5: the animation's own speed
    return true;
}
void called(std::uint32_t result) {
    std::lock_guard lock(g_mutex);
    if (g_stage == Stage::creating) g_effect = result, g_stage = Stage::looping;
    else if (g_stage == Stage::removing) g_stage = Stage::idle;
}

void keep_point(ps2::Cpu &cpu) {
    const auto effect = ps2::ld32(cpu.r[16].w[0] + 8);
    if ((g_effect && effect == g_effect) || skin::owns(effect)) cpu.r[2].d[0] |= 1;
}

std::uint32_t pack_sector(std::uint32_t sector) { std::lock_guard lock(g_mutex); return sector == kRoomPack ? kWorlds[g_world].sector : 0; }
bool file(std::uint32_t sector, std::vector<std::uint8_t> &out) {
    if (!g_room || (sector != kRoomPack && sector != kRoomList)) return false;
    std::lock_guard lock(g_mutex);
    const auto from = sector == kRoomPack ? kWorlds[g_world].sector : kRoomList, size = sector == kRoomPack ? kWorlds[g_world].size : kRoomListSize;
    out.resize((size + 2047) / 2048 * 2048);
    if (!ps2::disc::read(random::on_disc(from), static_cast<std::uint32_t>(out.size() / 2048), out.data())) return out.clear(), false;
    out.resize(size);
    if (sector == kRoomPack) {
        g_loaded = g_world;
        std::fprintf(stderr, "[models] the room gets the characters of %s, %u bytes\n", kWorlds[g_world].name, size);
        return true;
    }
    // The level's list, with nobody but the player's start (the type 3).
    const auto word = [&](std::size_t at) { std::uint32_t v; std::memcpy(&v, out.data() + at, 4); return v; };
    if (word(0) != 0x21464945) return out.clear(), false;
    std::vector<std::uint8_t> b;
    const auto add = [&](std::size_t a, std::size_t z) { b.insert(b.end(), out.begin() + a, out.begin() + z); };
    std::size_t at = word(16) > 0 ? 36 + 536 : 36;
    add(0, at);
    int left = 0;
    std::uint32_t full = 0;
    for (auto groups = word(12); groups; --groups) {
        const auto n = word(at), head = static_cast<std::uint32_t>(b.size());
        const auto body = at + 4 + 140 + 88 * std::size_t{word(at + 4 + 136)};
        add(at, body), at = body;
        std::uint32_t kept = 0;
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto end = at + 296 + 56 * std::size_t{word(at + 292)};
            if (word(at + 260) == 3) {  // in the middle of the field, on its low ground
                constexpr float kStart[] = {0, -8, 12}, kTurn = 3.14159265f;
                std::memcpy(out.data() + at + 268, kStart, 12), std::memcpy(out.data() + at + 284, &kTurn, 4);
                add(at, end), ++kept;
            }
            else ++left;
            at = end;
        }
        if (kept) std::memcpy(b.data() + head, &kept, 4), ++full;
        else b.resize(head);  // the game refuses an empty group
    }
    std::memcpy(b.data() + 12, &full, 4);
    add(at, out.size());
    out = std::move(b);
    std::fprintf(stderr, "[models] the room's list: %d of the level left out\n", left);
    return true;
}
}  // namespace maximo::models
