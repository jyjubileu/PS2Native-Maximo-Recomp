// The light, fire, frost and lightning of the enchanted sword. The first game's own code makes them (maximo_first.cpp) from where this game's blade
// and shots are; its pictures and models come with maximo1.bin, and this game draws them, as particle systems of its own list and as its own
// one-shot models. When each is asked for, and with what, is what the first game was seen to do (maximo1/*.cha).
#include "maximo_sword_fx.hpp"
#include "maximo_first.hpp"
#include "maximo_camera.hpp"

#include "ps2/luz.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <random>
#include <utility>
#include <vector>

namespace maximo::sword::fx {
namespace {
// SLES_517.59 PAL
constexpr std::uint32_t kList = 0x0049F280, kNew = 0x0015A800, kAdd = 0x001BC5B0, kBase = 0x002B52D0, kNothing = 0x001B6770;
constexpr std::uint32_t kSplineTrail = 0x002B6270;
constexpr std::uint32_t kEffects = 0x004F7B90, kOneshot = 0x00158190, kPictures = 0x0049F1EC, kEntities = 0x00326F50 + 20600;
constexpr std::uint32_t kBlade = 0x284, kBody = 0x3C, kPlace = 0x190, kFacing = 0x1C4, kHidden = 0x33B, kAttack = 0x258, kClass = 0x10, kEnemy = 3;
constexpr std::uint32_t kSize = 0x140, kTable = 0xE0, kTag = 0x110, kOurs = 0x53584633, kWork = 0x120;  // after what the game's own class has: its functions, our mark, room for a call

using first::V;
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float length(V a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
using first::Color;
enum Layer { mist, smoke, puff, splash, bubble, bead, halo, spark, star, ray, flake, tongue, snow, sun, skull, kLayers };  // drawn in this order
struct Kind { std::uint32_t picture, mix, most; };  // the picture: its place in traz.py's list; 0x44 covers, 0x48 adds light
constexpr std::array<Kind, kLayers> kKinds{{{0, 0x44, 300}, {0, 0x46, 200}, {0, 0x48, 700}, {1, 0x48, 100}, {7, 0x48, 70}, {6, 0x48, 40}, {2, 0x48, 12}, {4, 0x48, 500}, {5, 0x48, 90}, {8, 0x48, 8}, {9, 0x48, 400}, {14, 0x48, 60}, {15, 0x48, 60}, {16, 0x48, 60}, {17, 0x48, 60}}};
struct Bit { V at, speed; float life, size, end, pull; Color from, to; int owner = 0; float age = 0; };
std::array<std::vector<Bit>, kLayers> g_bits;  // what is not the first game's code: over the items
std::array<std::vector<std::array<float, 8>>, kLayers> g_drawn;  // as both games keep them: place, size, colour

using Lights = std::array<first::Emitter, 2>;
struct Shot { std::uint32_t entity = 0, id = 0; Element e = none; int age = 0; V at, step; Lights lights{}; bool met = false; };
std::vector<Shot> g_shots;  // each with its own lights: one thrown before the last ended has to take them away too
first::Emitter g_fan = 0;
int g_fan_left = 0;
struct Piece { Element e; V at, speed; float pull, floor; int wait, life; std::uint32_t target = 0; Lights lights{}; };  // what falls or flies in a doomstrike
std::vector<Piece> g_pieces;
struct Model { std::uint32_t number; V at; float turn; int wait = 0; };
std::deque<Model> g_models;
int g_taken = 0;
struct Item { std::uint32_t entity; Element e; };
std::vector<Item> g_items;  // those in the level that had their turn since the last step

std::mt19937 g_dice{std::random_device{}()};
float any(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_dice); }
V around(float r) { return {any(-r, r), any(-r, r), any(-r, r)}; }

bool pointer(std::uint32_t at) { return at >= 0x00100000 && at < ps2::kRamSize - 1024 && !(at & 3); }
float ldf(std::uint32_t at) { return std::bit_cast<float>(ps2::ld32(at)); }
void stf(std::uint32_t at, float v) { ps2::st32(at, std::bit_cast<std::uint32_t>(v)); }
V ldv(std::uint32_t at) { return {ldf(at), ldf(at + 4), ldf(at + 8)}; }
V place(std::uint32_t entity) { const auto body = ps2::ld32(entity + kBody); return ldv(pointer(body) ? body + 0x70 : entity + kPlace); }

void put(Layer l, Bit b) { if (g_bits[l].size() < kKinds[l].most) g_bits[l].push_back(b); }
void mark(std::uint32_t number, V at, float turn = 0, int wait = 0) { if (g_models.size() < 32) g_models.push_back({number, at, turn, wait}); }

void rings(std::uint32_t number, V feet, float facing) {  // the first game draws them around where its sword sticks in the ground, which is not where this one does: around him
    const float s = std::sin(facing * .0174533f), c = std::cos(facing * .0174533f);
    mark(number, feet + V{1.45f * s - .27f * c, 0, 1.45f * c + .27f * s}, facing);
}

int lit(Layer l, int owner) { return static_cast<int>(std::count_if(g_bits[l].begin(), g_bits[l].end(), [&](const Bit &b) { return b.owner == owner; })); }
void sparks(Layer l, V at, int n, float size, float reach, float speed, float weight, Color c) {  // over an item that has just come out
    const float most = .01f + .005f * speed;
    for (int i = 0; i < n; ++i) {
        const float s = any(.5f, 1) * most;
        put(l, {at + around(reach / 10), V{any(-1, 1), any(-1, 1), any(-1, 1)} * s, reach / s, size, size, -any(.001f, .01f) * weight / 100, c, {0, 0, 0, 0}});
    }
}

constexpr Color kFlame{.9f, .5f, .2f, .75f}, kSmoke{.1f, .1f, .1f, 1}, kSun{.9f, .9f, .5f, 1}, kDust{.5f, .5f, .6f, .5f};
Lights orb(V at) { return {first::cloud(at, kSun), first::halo(at, kSun)}; }                                                                   // 0x139F10
Lights fireball(V at, V way) { return {first::tail(at, way, 30, .75f, .25f, 6, 100, kFlame, true), first::tail(at, way, 30, .5f, 1.5f, 6, 80, kSmoke, false)}; }  // 0x139900
void place(const Lights &l, V at) { for (const auto e : l) first::place(e, at); }
void stop(Lights &l) { for (auto &e : l) first::stop(std::exchange(e, 0)); }
struct Glare { V at; float radius; int left; };
std::deque<Glare> g_glares;  // what still shines after the blow that lit it is gone
void lands(Element e, V at) {
    g_glares.push_front({at, 12, 80});
    if (e == fire || e == armageddon) first::burst(at, 30, 2, 8, 40, {.9f, .5f, .2f, 1.5f}), first::burst(at, 20, 1, 8, 25, kSmoke, -1, true, true);  // 0x139C50
    if (e == ice) first::burst(at, 30, 3, 9, 50, {.7f, .8f, .9f, 1});                                                                        // 0x139E60
    if (e == pure) first::burst(at, 30, 2.5f, 9, 60, kSun, 0xD), first::burst(at, 60, .25f, 9, 80, kSun, 0xD);                                         // 0x13A170
}

// The mark the blade leaves in the air (0x157700, 0x157A70): ten places of two points of the blade, half a unit apart along its way, fainter to
// the hilt and to the oldest. It is a model of ours (0xF30 in traz.py) whose corners are written here, in the world's place.
constexpr std::uint32_t kStrip = 0xF30, kCorners = 24, kStripName = 0x7EF1004, kPlaces = 10;
struct Edge { V low, high; };
std::deque<Edge> g_edges;
Element g_colour = none;
void swing(V up, V axis, V root, Element e, bool blow) {
    static Edge old{};
    static float owed = 0;
    const Edge now{root + up * -.5f + axis * -.656f, root + up * -.5f + axis * -2.922f};  // 0x1E0080
    const Edge was = std::exchange(old, now);
    g_colour = e;
    if (!blow) {  // it goes two at a time
        for (int i = 0; i < 2 && !g_edges.empty(); ++i) g_edges.pop_front();
        owed = 0;
        return;
    }
    const float far = length(now.high - was.high);
    if (far > 7) return;  // he was moved
    for (owed += far; owed >= .5f; owed -= .5f) {
        const float t = 1 - std::min((owed - .5f) / std::max(far, .01f), 1.f);
        g_edges.push_back({was.low + (now.low - was.low) * t, was.high + (now.high - was.high) * t});
        if (g_edges.size() > kPlaces) g_edges.pop_front();
    }
}
std::uint32_t node_of(std::uint32_t name) {  // a model of ours among the game's effects
    const auto n = std::min(ps2::ld32(kEffects), 128u), list = ps2::ld32(kEffects + 8);
    if (!pointer(list)) return 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto effect = ps2::ld32(list + 4 * i), node = pointer(effect) ? ps2::ld32(effect + 4) : 0;
        if (pointer(node) && ps2::ld32(node + 8) == name) return node;
    }
    return 0;
}
std::uint32_t strip() {  // its corners in the game's memory, or 0
    if (const auto node = node_of(kStripName)) {
        const auto mesh = ps2::ld32(node + 0x10), part = pointer(mesh) ? ps2::ld32(mesh) : 0;
        if (!pointer(part)) return 0;
        for (std::uint32_t at = 0; at < 0x90; at += 4)
            if (const auto data = ps2::ld32(part + at) & 0x1FFFFFFF; pointer(data))
                for (std::uint32_t k = 0; k < 64; k += 4)
                    if (ps2::ld32(data + k) == (0x64008001u | kCorners << 16) && ldf(data + k + 8) == .53125f) return data + k + 4;
    }
    return 0;
}
void draw_strip() {
    const auto at = strip();
    if (!at) return;
    constexpr std::uint32_t kColours[] = {0, 0x0000FF, 0xFF0000, 0x00FFFF, 0xFF00FF};
    const auto colours = at + 8 * kCorners + 4, places = colours + 4 * kCorners + 4;
    for (std::uint32_t i = 0; i < kCorners; ++i) {
        const auto n = g_edges.size(), k = std::min<std::size_t>(i / 2, n ? n - 1 : 0);
        const V v = !n ? V{} : i % 2 ? g_edges[k].high : g_edges[k].low;
        const float light = (28 + 10 * static_cast<float>(k)) / 128 * (i % 2 ? 1 : .2f);
        stf(at + 8 * i, (.5f + 63 * light) / 64);
        ps2::st32(colours + 4 * i, 0x7F000000 | (kColours[g_colour] >> 1 & 0x7F7F7F));
        stf(places + 16 * i, v.x), stf(places + 16 * i + 4, v.y), stf(places + 16 * i + 8, v.z);
    }
}

// The cone of light behind the sword as it comes down (model 0x8D), along the blade.
constexpr std::uint32_t kConeName = 0x83FCA246;
bool g_falls = false;
void cone(V root, V axis) {
    const auto node = node_of(kConeName);
    if (!node) return;
    if (!g_falls) return stf(node + 0x84, -10000), ps2::st8(node + 0x3E, ps2::ld8(node + 0x3E) | 8);
    const V at = root, a = axis * (1 / std::max(length(axis), .01f));
    stf(node + 0x80, at.x), stf(node + 0x84, at.y), stf(node + 0x88, at.z);
    stf(node + 0x90, std::acos(std::clamp(a.y, -1.f, 1.f)) * 57.29578f), stf(node + 0x94, std::atan2(a.x, a.z) * 57.29578f), stf(node + 0x98, 0);
    ps2::st8(node + 0x3E, ps2::ld8(node + 0x3E) | 8);
}

std::uint32_t pictures(std::uint32_t which = 0) {  // the first game's, by the mark traz.py leaves in them: where they are in the game's list is not fixed
    const auto n = std::min(ps2::ld32(kPictures), 2048u), list = ps2::ld32(kPictures + 8);
    if (!pointer(list)) return 0;
    for (std::uint32_t i = 0; i < n; ++i)
        if (const auto at = ps2::ld32(list + 4 * i); pointer(at) && ps2::ld32(at + 0x10) == 0x58463247 && ps2::ld32(at + 0x14) == which) return 0x01000000 | i;
    return 0;
}

// The game marks a picture that is in the video memory (PTexture + 0xA8) and takes the mark away with the batch it went in; one whose mark stays is
// never sent again, and what is drawn with it shows whatever came after to its place. Between two pictures of the game none of ours has it.
void unstick() {
    const auto first = pictures() & 0xFFFFFF, list = ps2::ld32(kPictures + 8);
    if (!first) return;
    for (std::uint32_t i = first; i < std::min(first + 18, ps2::ld32(kPictures)); ++i)
        if (const auto at = ps2::ld32(list + 4 * i); pointer(at) && ps2::ld32(at + 0x10) == 0x58463247 && ps2::ld8(at + 0xA8)) {
            ps2::st8(at + 0xA8, 0);
            std::fprintf(stderr, "[sword] picture %u was not being sent\n", i - first);
        }
}

// The first game's medal in the HUD, with a mark for each unit left, under this game's emblem, which goes on showing its own power. It is drawn by the
// stone of the emblem, moved there. shortcut: the emblem has no light in its stone meanwhile, until the medal has a node of its own.
// What the disc has in the stone is seven pictures after its frame's.
constexpr std::uint32_t kEmblem = 0x00345410 + 0x22C + 0x10, kFrameName = 0x303B74C6, kStoneName = 0xE82A17F0, kStone = 7;
void medal(Element e) {
    const auto frame = ps2::ld32(kEmblem), kids = pointer(frame) && ps2::ld32(frame + 8) == kFrameName && ps2::ld32(frame + 0x14) ? ps2::ld32(frame + 0x1C) : 0, stone = pointer(kids) ? ps2::ld32(kids) : 0;
    if (!pointer(stone) || ps2::ld32(stone + 8) != kStoneName) return;
    const auto part = [](std::uint32_t node) { const auto mesh = ps2::ld32(node + 0x10); return pointer(mesh) && pointer(ps2::ld32(mesh)) ? ps2::ld32(mesh) : 0; };
    const auto from = part(frame), to = part(stone);
    if (!from || !to) return;
    // The stone's own picture is read from it before the medal takes its place: a level that loads fills free places in the list, in any order.
    const auto own = e == none ? 0 : pictures(9 + e), has = ps2::ld32(to + 0x2C), all = ps2::ld32(kPictures + 8);
    static std::uint32_t whose = 0, disc = 0;
    if (const auto at = pointer(all) && (has & 0xFFFFFF) < ps2::ld32(kPictures) ? ps2::ld32(all + 4 * (has & 0xFFFFFF)) : 0; pointer(at) && ps2::ld32(at + 0x10) != 0x58463247) {
        if (whose != to || disc != has) std::fprintf(stderr, "[sword] the emblem's stone has picture %08x, its frame %08x\n", has, ps2::ld32(from + 0x2C));
        whose = to, disc = has;
    }
    else if (whose != to) whose = to, disc = ps2::ld32(from + 0x2C) + kStone;  // shortcut: a state saved with the medal on; as the disc has it
    // HudGrim shows the emblem (PMeshNode + 0x0C) from 10 of power on. The medal goes with it, so below that the emblem is there but has no width.
    static bool shown = false;
    const bool power = static_cast<std::int16_t>(ps2::ld16(kEmblem - 0x10 + 0x0C)) >= 10;
    if (const auto data = ps2::ld32(from); pointer(data) && ps2::ld32(data + 0x64) == 0x6C05803D)
        for (std::uint32_t i = 0; i < 5; ++i) stf(data + 0x68 + 16 * i, own && !power ? -27.8f : i < 3 ? -25.81276f : -29.78711f);
    if (own) ps2::st32(frame + 0x0C, 1), shown = true;
    else if (std::exchange(shown, false)) ps2::st32(frame + 0x0C, power);
    const auto look = ps2::ld32(to + 0x0C), now = own ? own : disc, list = ps2::ld32(kPictures + 8);
    if (!pointer(look) || !pointer(list) || (now & 0xFFFFFF) >= ps2::ld32(kPictures)) return;
    ps2::st32(look + 4, ps2::ld32(list + 4 * (now & 0xFFFFFF)) + 0x40);  // PTexture's tagGsTextureEnvironment, as GetTexEnv gives it
    ps2::st32(to + 0x2C, now);
    // The disc's stone is light over the frame (Cs*As+Cd) whose strength the game moves up and down; ours is solid whatever that strength.
    ps2::st32(look + 0x20, own ? 0x64 : 0x48), ps2::st32(look + 0x24, own ? 0x80 : 0);  // ALPHA_1: Cs
    ps2::st32(look + 0x30, own ? 0x5000D : 0x50000), ps2::st8(to + 0x5C, own != 0);  // TEST_1, and what PShader::Render makes it from: not where the picture is clear
    if (const auto data = ps2::ld32(to); pointer(data) && ps2::ld32(data + 0x64) == 0x6C05803D)  // its corners
        for (std::uint32_t i = 0; i < 5; ++i) {
            const float half = own ? 3.3f : 1.7096f;
            stf(data + 0x68 + 16 * i, -27.8002f + (i < 3 ? half : -half)), stf(data + 0x6C + 16 * i, (own ? 12.3f : 18.9999f) + (i % 2 ? half : -half));
        }
    if (!own) return;
    const auto picture = ps2::ld32(look + 4) - 0x40;
    static std::uint32_t known = 0, colours = 0;
    const std::uint32_t first = 0x0000A2F1u | static_cast<std::uint32_t>(e) << 16;
    if (known != picture || !pointer(colours) || ps2::ld32(colours) != first) {
        known = picture, colours = 0;
        for (std::uint32_t i = 0; i < 0x80 && !colours; i += 4) {
            const auto data = i ? ps2::ld32(picture + i) & 0x1FFFFFFF : picture;
            for (std::uint32_t k = 0; pointer(data) && k < 0x80; k += 4)
                if (ps2::ld32(data + k) == first) { colours = data + k; break; }
        }
        if (!colours) return;
    }
    for (std::uint32_t i = 0; i < 40; ++i) {
        const auto n = 214 + i, at = (n & 0xE7) | (n & 8) << 1 | (n & 16) >> 1;
        ps2::st32(colours + 4 * at, static_cast<int>(i / 2) < 20 - units() ? 0x80081626u : i % 2 ? 0x80282DE1u : 0x80141996u);  // they go out clockwise from the top
    }
}

V ahead_of(std::uint32_t player) {
    const float a = ldf(player + kFacing) * .0174533f;
    return {-std::sin(a), 0, -std::cos(a)};
}
void along_blade(std::uint32_t player, Element e) {
    const auto node = ps2::ld32(player + kBlade);
    const bool seen = e != none && pointer(node) && !ps2::ld8(player + kHidden);
    std::array<float, 16> m{};
    for (std::uint32_t i = 0; seen && i < 16; ++i) m[i] = i % 4 == 3 ? i == 15 : ldf(node + 0x40 + 4 * i);
    first::sword(seen ? e : none, m);
    if (!seen) return g_edges.clear();
    const V up = ldv(node + 0x50), axis = ldv(node + 0x60), root = ldv(node + 0x70);
    cone(root, axis);
    if (g_taken && !--g_taken) {  // 0x139868: the first game shows the same blue light for all of them
        constexpr Color c{.2f, .7f, .8f, 1};
        const V up_there = place(player) + V{0, 5.5f, 0};  // where he holds it up in the first game
        first::burst(up_there, 30, 2, 6, 80, c, 0xD), first::burst(up_there, 60, .25f, 9, 80, c, 0xD, false);
        mark(0xF29, up_there);
    }
    const auto n = std::min(ps2::ld32(kList), 300u), list = ps2::ld32(kList + 8);
    for (std::uint32_t i = 0; pointer(list) && i < n; ++i)  // this game's own three grey trails on the blade: each blow turns them on again
        if (const auto at = ps2::ld32(list + 4 * i); pointer(at) && ps2::ld32(at) == kSplineTrail && length(ldv(at + 0x80) - root) < 4.5f) ps2::st8(at + 0x15, 0);
    for (const auto o : {0x23C8u, 0x23CCu}) if (const auto q = ps2::ld32(player + o); pointer(q)) if (const auto v = ps2::ld32(q + 0xC); pointer(v)) ps2::st8(v + 0x18, 0);  // no shadow of a burning blade: the game lays it after the light, over the blade itself
    const auto attack = ps2::ld32(player + kAttack);
    const auto body = ps2::ld32(player + 0x3C), action = ps2::ld32(player + 0x260);
    const bool winding = action == 0xE && pointer(body) && ldf(body + 0x34) < 11;  // the first game lights it on the way down, not while he winds up
    swing(up, axis, root, e, pointer(attack) && ps2::ld8(attack + 8) == 1 && action != 0xF && action != 0x10 && !winding);  // 1: a blow of the weapon itself; 0xF: the plunge leaves none
}

// What burns over an item that waits to be taken: the figure of its element, one over the other, going up from its stone. In the first game a script
// of the level has it done, with numbers this file does not have: these are measured on a video of it.
void burns(Item i) {
    constexpr Color kGlow[] = {{}, {1, .45f, .1f, .6f}, {.25f, .75f, 1, .6f}, {.85f, .85f, .15f, .6f}, {.75f, .15f, .9f, .6f}};
    const Color c = kGlow[i.e], out{c.r, c.g, c.b, 0};
    const auto l = static_cast<Layer>(tongue + i.e - fire);
    const int owner = static_cast<int>(i.entity);
    const V at = place(i.entity) + V{0, 2.9f, 0};
    const int n = lit(l, owner);
    if (!n) sparks(puff, at, 20, .8f, 3, 30, 0, c), sparks(spark, at, 20, .4f, 5, 40, 60, c);  // it has just come out
    for (int k = n; k < 7; ++k) {
        const float up = any(.025f, .06f);
        put(l, {at, {0, up, 0}, any(2, 3.2f) / up, 1, .35f, 0, c, out, owner});
    }
    const V away = at - ldv(0x00313840);
    put(halo, {at + V{0, .6f, 0} + away * (1.5f / std::max(length(away), .01f)), {}, 1, 9, 0, 0, c, c});  // behind the item, or it cuts it in two
}

std::uint32_t nearest(V at, float reach, const std::vector<std::uint32_t> &but, V ahead = {}) {  // the first game's "sun" goes after whom it sees
    std::uint32_t found = 0;
    const auto n = std::min(ps2::ld32(kEntities), 384u), list = ps2::ld32(kEntities + 8);
    if (!pointer(list)) return 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto one = ps2::ld32(list + 4 * i);
        if (!pointer(one) || ps2::ld32(one + kClass) != kEnemy || !pointer(ps2::ld32(one + kBody)) || std::find(but.begin(), but.end(), one) != but.end()) continue;
        const V way = place(one) - at;
        const float far = length(way);
        if (far >= reach || (length(ahead) > 0 && way.x * ahead.x + way.z * ahead.z < .5f * far)) continue;
        reach = far, found = one;
    }
    return found;
}

constexpr std::uint32_t kTimeLeft = 0x1B4;  // of a projectile: at its end the game takes it away
std::function<float(V, V)> g_open;  // share of the way that no wall is in
void fly(Shot &shot) {
    if (!shot.id) shot.id = ps2::ld32(shot.entity + 4);
    const auto body = ps2::ld32(shot.entity + kBody), player = ps2::ld32(0x0032BFAC);
    const bool there = ps2::ld32(shot.entity + 4) == shot.id && pointer(body) && !shot.met && ++shot.age < 240;  // one that ended keeps its number, not its body
    if (!there) {
        if (shot.met && ps2::ld32(shot.entity + 4) == shot.id) stf(shot.entity + kTimeLeft, .001f);
        auto done = std::exchange(shot, {});  // no entity: step() forgets it
        stop(done.lights);
        if (done.e == armageddon || done.e == ice) return;
        lands(done.e, done.at);
        play(done.e == fire ? 17 : 26);
        if (done.e == fire) mark(0xF21, done.at);
        return;
    }
    // What moves is the second child, the drawing: the root stays where it was thrown (the ice is the game's own model and stays too).
    const auto list = ps2::ld32(body + 0x1C), drawn = shot.e != ice && ps2::ld32(body + 0x14) > 1 && pointer(list) ? ps2::ld32(list + 4) : 0;
    const V now = pointer(drawn) ? ldv(drawn + 0x70) : place(shot.entity), ahead = ahead_of(player), feet = place(player);
    if (shot.age > 1 && (shot.e == fire || shot.e == pure)) {  // against a wall it ends there; it begins inside him
        const V from = shot.at, way = now - from;
        const float far = length(way), open = far > .01f ? g_open(from, now + way * (1 / far)) : 1;  // it is one unit thick
        if (open < 1) {
            shot.at = from + way * (std::max(open * (far + 1) - .5f, 0.f) / far), shot.met = true;
            std::fprintf(stderr, "[sword] the shot meets a wall after %d steps\n", shot.age);
            return fly(shot);
        }
    }
    shot.step = now - shot.at, shot.at = now;
    if (shot.age > 1) return place(shot.lights, now);
    if (shot.e == fire) shot.lights = fireball(now, ahead);
    if (shot.e == ice) first::stop(g_fan), g_fan = first::fan(feet + V{0, 3, 0} + ahead * 3, feet + V{0, 3, 0} + ahead * std::max(30 * g_open(feet + V{0, 3, 0}, feet + V{0, 3, 0} + ahead * 30), 4.f)), g_fan_left = 98;  // 0x173B50, from 0x1E0B40 to 0x1E0B50
    if (shot.e == armageddon)
        for (int i = 0; i < 5 && g_open(feet + V{0, 3, 0}, feet + V{0, 3, 0} + ahead * static_cast<float>(4 * i + 1)) >= 1; ++i) mark(0xF28, feet + ahead * static_cast<float>(4 * i), ldf(player + kFacing), 12 * i);  // 0x134C60
    if (shot.e != pure) return;
    first::burst(feet + V{0, 3, 0} + ahead * 3, 30, .5f, 2, 4, {.9f, .9f, .5f, .25f}, 3, false);  // 0x18A640
    mark(0xF2A, feet + V{0, 3, 0} + ahead * 3, ldf(player + kFacing));
    shot.lights = orb(now);
    if (const auto whom = nearest(now, 30, {}, ahead)) {
        const V to = place(whom) - now;
        stf(body + 0x94, std::atan2(-to.x, -to.z) * 57.29578f);
        ps2::st8(body + 0x3E, ps2::ld8(body + 0x3E) | 8);
    }
}

void doom(V at, float turn, Element e) {  // 0x134150
    g_glares.push_front({at, 40, 120});
    const float s = std::sin(turn), c = std::cos(turn);
    const auto from = [&](float x, float y, float z) { return at + V{x * c + z * s, y, z * c - x * s}; };
    const V ahead{-s, 0, -c};
    rings(e == fire ? 0xF26 : 0xF27, at, turn * 57.29578f);
    if (e == fire) first::landing(at, {.9f, .5f, .2f, .5f}, 100);
    else first::landing(at, kDust, 25);
    if (e == fire || e == pure) play(e == fire ? 339 : 24);
    if (e == armageddon) {  // 0x134E00: thirteen meteors, one each thirteen steps
        constexpr V kFrom[] = {{0, 20, 10}, {8, 20, 18}, {-8, 20, 10}, {8, 20, 10}, {-4, 20, 20}, {8, 20, 0}, {-4, 20, 8}, {0, 20, 0}, {-10, 20, 4}, {14, 20, -8}, {-10, 20, -10}, {0, 20, -8}, {8, 20, -14}};
        int n = 0;
        for (const auto &f : kFrom) g_pieces.push_back({e, from(f.x, f.y, f.z), (ahead + V{0, -1, 0}) * .177f, .03f, at.y, 13 * n++, 100});
    } else if (e == ice) {  // 0x135130: eight blocks around, one each ten steps
        int n = 0;
        for (const float a : {180.f, -135.f, 135.f, -90.f, 90.f, -45.f, 45.f, 0.f}) g_pieces.push_back({e, from(4 * std::sin(a * .0174533f), 20, 4 * std::cos(a * .0174533f)), {0, -.25f, 0}, .1f, at.y, 10 * n++, 100});
    } else if (e == pure) {  // three suns, each after an enemy of its own
        std::vector<std::uint32_t> taken;
        for (const V v : {V{.175f, 1.19f, .175f}, V{-.175f, 1.19f, .175f}, V{.175f, 1.19f, -.175f}}) {  // 0x1E08B0, as measured there: up for a quarter of a second, and down
            const auto whom = nearest(at, 20, taken);
            if (whom) taken.push_back(whom);
            g_pieces.push_back({e, at + V{0, 3, 0}, v, .071f, at.y + 1, 0, 120, whom});
        }
    }
}
void fall() {
    for (auto &p : g_pieces) {
        if (p.wait-- > 0) continue;
        if (p.wait == -1) {
            if (p.e != pure) play(p.e == ice ? 21 : 32);
            if (p.e == pure) p.lights = orb(p.at);
            else if (p.e == ice) p.lights = {first::tail(p.at, {}, 30, .75f, 0, 4, 100, {.6f, .7f, .9f, 1}, true), 0};  // 0x139D90
            else p.lights = {first::tail(p.at, p.speed, 40, 1, .25f, 8, 100, {.9f, .5f, .2f, .5f}, true), first::tail(p.at, p.speed, 20, .5f, 1.5f, 8, 80, kSmoke, false)};  // 0x139AF0
        }
        if (p.e == pure) {
            if (p.target && pointer(ps2::ld32(p.target + kBody))) {  // 0x135600: it goes after him along the ground, and comes down as it would alone
                const V to = place(p.target) + V{0, 2, 0} - p.at;
                if (length(to) < 2) p.life = 0;
                const float flat = std::max(std::hypot(to.x, to.z), .7f);
                p.speed.x = .7f * to.x / flat, p.speed.z = .7f * to.z / flat;
            }
        }
        p.speed.y -= p.pull;
        if (p.e == pure && g_open(p.at, p.at + p.speed) < 1) p.life = 0;
        else p.at = p.at + p.speed;
        if (--p.life <= 0 || p.at.y <= p.floor) {
            p.life = 0, p.at.y = std::max(p.at.y, p.floor);
            stop(p.lights);
            lands(p.e, p.at);
            play(p.e == ice ? 22 : p.e == pure ? 26 : 17);
            if (p.e != pure) mark(p.e == ice ? 0xF23 : 0xF24, p.at);
        } else {
            place(p.lights, p.at);
        }
    }
    std::erase_if(g_pieces, [](const Piece &p) { return p.life <= 0; });
}

std::array<std::uint32_t, kLayers> systems() {  // ours in the game's list: a level that ends takes them away, a loaded state brings its own
    std::array<std::uint32_t, kLayers> found{};
    const auto n = std::min(ps2::ld32(kList), 300u), list = ps2::ld32(kList + 8);
    if (!pointer(list)) return found;
    for (std::uint32_t i = 0; i < n; ++i)
        if (const auto at = ps2::ld32(list + 4 * i); pointer(at) && ps2::ld32(at) == at + kTable && ps2::ld32(at + kTag) == kOurs && ps2::ld32(at + kTag + 4) < kLayers) found[ps2::ld32(at + kTag + 4)] = at;
    return found;
}
// What a layer still lacks is asked of the game one function at a time (see debug::spawn_call): two pieces of memory, and to add it to its list.
enum Stage { idle, asked_system, asked_bits, asked_add } g_stage = idle;
std::uint32_t g_layer = 0, g_system = 0, g_picture = 0;
void fill(std::uint32_t at, std::uint32_t bits, std::uint32_t layer) {  // as the constructor of the game's class leaves one, and what is ours
    const auto &k = kKinds[layer];
    const auto picture = ps2::ld32(ps2::ld32(kPictures + 8) + 4 * ((g_picture & 0xFFFFFF) + k.picture));
    const bool known = pointer(picture) && ps2::ld32(picture + 0x10) == 0x58463247 && ps2::ld32(picture + 0x14) == k.picture;  // a state saved with an older maximo1.bin has fewer
    for (std::uint32_t i = 0; i < kSize; i += 4) ps2::st32(at + i, 0);
    for (std::uint32_t i = 0; i < 12; ++i) ps2::st32(at + kTable + 4 * i, ps2::ld32(kBase + 4 * i));
    ps2::st32(at + kTable + 12, kNothing);  // Animate
    ps2::st32(at, at + kTable);
    ps2::st32(at + kTag, kOurs), ps2::st32(at + kTag + 4, layer);
    ps2::st32(at + 0x04, 1), ps2::st32(at + 0x08, bits), ps2::st32(at + 0x0C, 0x40 + layer), ps2::st32(at + 0x10, g_picture + (known ? k.picture : 4));
    ps2::st8(at + 0x14, 1), ps2::st8(at + 0x1A, 1);  // 0x1A: the memory of the particles is its own
    ps2::st32(at + 0x30, k.mix);
    for (std::uint32_t i = 0; i < 4; ++i) stf(at + 0x40 + 20 * i, 1);
    ps2::st32(at + 0xA4, 1), ps2::st32(at + 0xA8, ~0u), ps2::st32(at + 0xD4, 2);
    for (std::uint32_t i = 0; i < 6; ++i) stf(at + 0xB8 + 4 * i, 1);
}
void gather(V eye) {
    for (std::uint32_t l = 0; l < kLayers; ++l) {
        g_drawn[l].clear();
        for (const auto &b : g_bits[l]) {
            const float t = b.age / b.life, u = 1 - t;
            g_drawn[l].push_back({b.at.x, b.at.y, b.at.z, b.size * u + b.end * t, 255 * (b.from.r * u + b.to.r * t), 255 * (b.from.g * u + b.to.g * t), 255 * (b.from.b * u + b.to.b * t), std::min(128.f, 128 * (b.from.a * u + b.to.a * t))});
        }
    }
    first::step(eye);
    first::each([](int picture, std::uint32_t mix, const std::array<float, 8> &bit) {
        constexpr int kFiles[] = {2, 3, 4, 6, 13, 15, 16, 0, 5, 29};  // the pictures of traz.py, as the first game counts them
        const auto file = static_cast<std::uint32_t>(std::find(std::begin(kFiles), std::end(kFiles), picture) - std::begin(kFiles));
        for (std::uint32_t l = 0; l < kLayers; ++l)
            if (kKinds[l].picture == file && kKinds[l].mix == mix) {
                if (g_drawn[l].size() < kKinds[l].most) g_drawn[l].push_back(bit);
                return;
            }
        static std::vector<std::uint32_t> told;
        if (const auto one = mix << 16 | static_cast<std::uint32_t>(picture); std::find(told.begin(), told.end(), one) == told.end()) told.push_back(one), std::fprintf(stderr, "[sword] no layer for picture %d, mix %02x\n", picture, mix);
    });
}
void draw(V middle) {
    const auto ours = systems();
    for (std::uint32_t l = 0; l < kLayers; ++l) {
        const auto at = ours[l];
        if (!at) continue;
        ps2::st8(at + 0x15, !g_drawn[l].empty());
        if (g_drawn[l].empty()) continue;
        while (g_drawn[l].size() % 40 && g_drawn[l].size() % 40 < 5) g_drawn[l].push_back({middle.x, middle.y, middle.z});  // the game draws 40 at a time, and no group of fewer than 5: the halo of the hilt is one alone
        ps2::st32(at + 0x04, static_cast<std::uint32_t>(g_drawn[l].size()));
        const float box[] = {middle.x, middle.y, middle.z, 1, 60, 60, 60, 104};
        for (std::uint32_t i = 0; i < 8; ++i) stf(at + 0x80 + 4 * i, box[i]);
        auto to = ps2::ld32(at + 0x08);
        for (const auto &bit : g_drawn[l])
            for (const float v : bit) stf(to, v), to += 4;
    }
}
}  // namespace

void shot(std::uint32_t entity, Element e, bool doomstrike) {
    const auto player = ps2::ld32(0x0032BFAC);
    if (doomstrike) doom(place(player), ldf(player + kFacing) * .0174533f, e);
    else g_shots.push_back({entity, 0, e}), play(e == pure ? 437 : e == armageddon ? 30 : 190);
}
void met(std::uint32_t entity) {
    for (auto &s : g_shots)
        if (s.entity == entity && (s.e == fire || s.e == pure) && !std::exchange(s.met, true)) std::fprintf(stderr, "[sword] the shot meets a body after %d steps\n", s.age);
}
void taken() { g_taken = 20; }  // until his arm is up
void waits(std::uint32_t entity, Element e) {
    if (std::none_of(g_items.begin(), g_items.end(), [&](const Item &i) { return i.entity == entity; })) g_items.push_back({entity, e});
}
void landed(std::uint32_t player) {  // 0x1DFA80, what every fall leaves
    rings(0xF27, place(player), ldf(player + kFacing));
    first::landing(place(player), kDust, 25);
}
static void falls(std::uint32_t player, bool enchanted) {  // the blow of the double jump
    const auto node = ps2::ld32(player + kBlade);
    const bool now = enchanted && ps2::ld32(player + 0x260) == 0x10 && pointer(node);
    if (now && !g_falls) mark(0xF25, ldv(node + 0x70));
    g_falls = now;
}

bool ask_model(debug::Call &call) {
    const auto room = systems()[0];
    for (std::size_t i = 0; room && i < g_models.size();) {
        const auto m = g_models[i];
        if (m.wait > 0) { ++i; continue; }
        g_models.erase(g_models.begin() + static_cast<std::ptrdiff_t>(i));
        if (!loaded(m.number) || ps2::ld32(kEffects) > 100) continue;  // the game stops at 128
        const float where[] = {m.at.x, m.at.y, m.at.z, 1, 0, m.turn, 0, 0};
        for (std::uint32_t i = 0; i < 8; ++i) stf(room + kWork + 4 * i, where[i]);
        call = {kOneshot, 0x81000000 | m.number, 0x82000000 | m.number, room + kWork, kEffects, room + kWork + 16, .5f};
        return true;
    }
    return false;
}
bool call(debug::Call &call) {
    g_stage = idle;  // one that did not come back: a state was loaded in the middle of it
    if (ps2::ld32(kList) > 280) return false;  // the game stops at 300
    const auto ours = systems();
    if (!g_edges.empty() && g_models.empty() && loaded(kStrip) && !strip()) g_models.push_back({kStrip, {}, 0});
    if (ask_model(call)) return true;
    if (g_models.empty() && std::all_of(g_drawn.begin(), g_drawn.end(), [](const auto &bits) { return bits.empty(); })) return false;
    for (g_layer = 0; g_layer < kLayers; ++g_layer)  // all of them and in this order, which is how the game draws them: the smoke under the fire
        if (!ours[g_layer]) {
            if (!(g_picture = pictures())) return false;
            call = {kNew, 0, 0, 0, kSize};
            g_stage = asked_system;
            return true;
        }
    return false;
}
bool called(std::uint32_t result, debug::Call &call) {
    switch (std::exchange(g_stage, idle)) {
    case asked_system:
        if (!pointer(g_system = result)) return false;
        call = {kNew, 0, 0, 0, 32 * kKinds[g_layer].most};
        g_stage = asked_bits;
        return true;
    case asked_bits:
        if (!pointer(result)) return false;  // shortcut: the first piece stays until the level ends; free it if memory ever runs out here
        fill(g_system, result, g_layer);
        call = {kAdd, g_system, 0, 0, kList};
        g_stage = asked_add;
        return true;
    default: return false;
    }
}

void shine(std::uint32_t player, Element e) {  // where the fog of the dynamic light must leave our lights alone
    float at[ps2::luz::kMaxBright][4];
    int n = 0;
    const auto add = [&](V v, float radius) { if (n < ps2::luz::kMaxBright) at[n][0] = v.x, at[n][1] = v.y, at[n][2] = v.z, at[n++][3] = radius; };
    if (e != none) add(place(player) + V{0, 4, 0}, 14);
    for (auto &g : g_glares) add(g.at, g.radius), --g.left;
    std::erase_if(g_glares, [](const Glare &g) { return g.left <= 0; });
    for (const auto &s : g_shots) add(s.at, 10);
    for (const auto &i : g_items) add(place(i.entity), 10);
    for (const auto &p : g_pieces) add(p.at, 12);
    ps2::luz::set_bright(at, n);
}

void step(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t player, Element e) {
    g_open = [&](V a, V b) { return camera::way_open(cpu, depth, {a.x, a.y, a.z}, {b.x, b.y, b.z}); };
    shine(player, e);
    for (auto &m : g_models) m.wait -= m.wait > 0;
    for (auto &bits : g_bits) {
        for (auto &b : bits) b.age += 1, b.speed.y += b.pull, b.at = b.at + b.speed;
        std::erase_if(bits, [](const Bit &b) { return b.age >= b.life; });
    }
    falls(player, e != none);
    along_blade(player, e);
    for (const auto &i : std::exchange(g_items, {})) burns(i);
    unstick();
    medal(e);
    if (g_fan_left == 98 - 12) first::ends(g_fan);  // seen there: 12 steps of flakes, and they fade
    if (g_fan_left && !--g_fan_left) first::stop(std::exchange(g_fan, 0));
    for (auto &s : g_shots) fly(s);
    std::erase_if(g_shots, [](const Shot &s) { return !s.entity; });
    fall();
    gather(ldv(0x00313840));
    draw(place(player));
    draw_strip();
}
}  // namespace maximo::sword::fx
