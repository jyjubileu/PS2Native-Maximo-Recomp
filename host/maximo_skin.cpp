#include "maximo_skin.hpp"

#include "ps2/memory.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <utility>
#include <vector>

namespace maximo::skin {
namespace {
// SLES_517.59 PAL
constexpr std::uint32_t kGlobal = 0x0032C014, kLocal = 0x0032C07C, kPackName = 0x0032C0C4, kPlayer = 0x0032BFAC;
constexpr std::uint32_t kEffects = 0x004F7B90, kCreateOneshot = 0x00158190, kDeleteEffect = 0x00158980;
constexpr std::uint32_t kBody = 60, kAlpha = 210, kForm = 553, kHidden = 620, kAway = 827, kTransformed = 4;  // the player
constexpr std::uint32_t kSword = 644, kShield = 652, kKeys = 664;
constexpr std::uint32_t kName = 8, kInView = 0x0C, kCount = 0x14, kList = 0x1C, kPasses = 0x3E, kMatrix = 0x40, kPlace = 0x80;  // a node

struct Choice { const char *name; int pack; std::uint32_t model; };  // pack: of maximo_random.inc
constexpr Choice kChoices[] = {
    {"Maximo", -1, 0}, {"Tinker", 4, 757}, {"Ceifador", -1, 354}, {"Barão", 5, 695}, {"Rei mecânico", 5, 836}, {"Rei de capa vermelha", 9, 969},
    {"Salteador", 1, 222}, {"Espantalho", 1, 223}, {"Fantasma", 1, 256}, {"Moça da vila", 0, 281}, {"Mulher da vila", 0, 291}, {"Rapaz da vila", 0, 280},
    {"Moça da floresta", 1, 552}, {"Rapaz da floresta", 1, 553}, {"Mulher do cristal", 2, 1095}, {"Mineiro", 2, 861}, {"Menina do porto", 3, 852},
    {"Rapaz do porto", 3, 846}, {"Maximo mecânico", 4, 965}, {"Homem mecânico", 5, 491}, {"Puncher", 0, 279}};

// The places of a body. The figures all rest with no turn in any bone, so that a bone turned as Maximo's is takes his pose.
enum Part { kHip, kTorso, kHead, kArm, kElbow, kHand, kArm2, kElbow2, kHand2, kLeg, kKnee, kFoot, kLeg2, kKnee2, kFoot2, kParts };
using Rig = std::array<std::uint32_t, kParts>;  // the names of the bones; 0: it has none
constexpr Rig kMaximo{0x72C7C29B, 0xDA46540E, 0x8EA3DD30, 0x7E976CF5, 0xE61A197A, 0xC3BE116B, 0x0CB915CD, 0x94346042, 0xB1906853, 0xF07A7CEA, 0x527659B3, 0x5B631677, 0x825405D2, 0x2058208B, 0x294D6F4F};
constexpr Rig kRigs[] = {
    kMaximo,
    {0xB679853D, 0x7A232ECE, 0x706198FB, 0x372B8A56, 0x263887B6, 0x363A0510, 0x4505F36E, 0x5416FE8E, 0x44147C28, 0xE57998EC, 0x0F4B7466, 0x391DA552, 0x9757E1D4, 0x7D650D5E, 0x4B33DC6A},  // people
    {0xC58578E0, 0x6E3E1E57, 0xD1A4A161, 0x55B2AD8E, 0xDF02F2E2, 0x5C804F8C, 0x741DAF48, 0xA18B2F53, 0xF0B38644, 0x9E9B311E, 0x3868C133, 0x2107C8F1, 0x3C32B3F8, 0x7395F95D, 0x70AA4ACB},  // 695
    {0xF3DAE688, 0x371E2F6F, 0x33BC17B4, 0x6F47529D, 0xC6C91E80, 0x472FBD0F, 0x7DED71F9, 0xD4633DE4, 0x55859E6B, 0x1B04B638, 0x37FA96F1, 0x42895A64, 0xED5A5D7B, 0x2550B595, 0x50237900},  // 836
    {0xA9D9067C, 0x9DDAF52C, 0x7A7CF756, 0x86D559D6, 0xE57ABB43, 0x98FCC351, 0x252394AD, 0x468C7638, 0x3B0A0E2A, 0x5F1EC761, 0xC289C961, 0x4299DD66, 0xFCE80A1A, 0x617F041A, 0xE16F101D},  // 969
    {0x69329C1F, 0xDA46540E, 0x5B977957, 0x8236355F, 0x53CF6030, 0x68CA3B3D, 0xF0184C67, 0x21E11908, 0x1AE44205, 0xFAA6DB78, 0x51BB4A4B, 0x67ED9B7F, 0xA7C2A656, 0x23953373, 0x15C3E247},  // 354
    {0x0E697059, 0x3C752D93, 0xE29CD938, 0xFB432FD8, 0x859B9F99, 0xBAC108E4, 0xE0C4802F, 0xE1612999, 0xE38FD343, 0x9B776617, 0xE5AFD656, 0, 0xE7F78F41, 0xE519759B, 0},  // 222
    {0xE7F78F41, 0xE519759B, 0x3DD08425, 0xC28F1E7D, 0x41E6CEBE, 0xFC7020B6, 0xE4BCDC2D, 0xE0C4802F, 0x3F3E7EFF, 0xFE9EDA6C, 0x80466A2D, 0xBF1CFD50, 0x42AD9DD2, 0x3C752D93, 0x9F0F3A15},  // 223
    {0x72C7C29B, 0xDA46540E, 0xFC7020B6, 0xFF3B73DA, 0x81E3C39B, 0xBB64A152, 0xE38FD343, 0xE22A7AF5, 0xEB7F6B47, 0xC7521EEC, 0xD1B69B25, 0x15C3E247, 0xB57C67D4, 0xA398E21D, 0x67ED9B7F},  // 491
    {0xFEE57AF8, 0xAB4BE7B1, 0x644EE897, 0x5795E4AE, 0xA82D011E, 0x8E07F545, 0x90E1BAD7, 0x6F595F67, 0x4973AB3C, 0x562CC04D, 0xB19470DD, 0xEC7C3B28, 0x91589E34, 0x76E02EA4, 0x2B086551}};  // 279
constexpr std::uint32_t kOwnArms[] = {0xA1EDEE90, 0x27AC7CC5};  // 354's scythe and 836's sword: the hand holds the player's weapon. 695's sword is one mesh with his hand

using Vec = std::array<float, 3>;
using Turn = std::array<Vec, 3>;  // the bone's own axes in the world, a row each, as in the game
struct Bone { std::uint32_t node; int parent; int part; Vec offset, rest; Turn fit; bool away; };

std::atomic<int> g_chosen{0};
std::atomic<bool> g_ready{true};
enum class Stage { idle, creating, removing } g_stage = Stage::idle;
std::uint32_t g_effect = 0, g_made = 0, g_node = 0;
std::vector<Bone> g_bones;  // of the figure at g_node
float g_height = 1;         // of its hip against Maximo's
std::vector<std::pair<std::uint32_t, std::uint32_t>> g_kept;  // the player's words that change only while he is drawn
std::uint32_t g_dressed = 0;                                  // the player whose alpha is 0 now
std::uint16_t g_alpha = 0;

bool pointer(std::uint32_t at) { return at >= 0x00100000 && at < ps2::kRamSize - 1024 && !(at & 3); }
float f32(std::uint32_t at) { return std::bit_cast<float>(ps2::ld32(at)); }
void put(std::uint32_t at, float v) { ps2::st32(at, std::bit_cast<std::uint32_t>(v)); }
Vec vec(std::uint32_t at) { return {f32(at), f32(at + 4), f32(at + 8)}; }
Vec operator+(Vec a, Vec b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec operator-(Vec a, Vec b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
float dot(Vec a, Vec b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec operator*(Vec v, const Turn &t) { return {v[0] * t[0][0] + v[1] * t[1][0] + v[2] * t[2][0], v[0] * t[0][1] + v[1] * t[1][1] + v[2] * t[2][1], v[0] * t[0][2] + v[1] * t[1][2] + v[2] * t[2][2]}; }
Turn operator*(const Turn &a, const Turn &b) { return {a[0] * b, a[1] * b, a[2] * b}; }
constexpr Turn kStill{Vec{1, 0, 0}, Vec{0, 1, 0}, Vec{0, 0, 1}};
Turn turn_of(std::uint32_t node) { return {vec(node + kMatrix), vec(node + kMatrix + 16), vec(node + kMatrix + 32)}; }
Vec unit(Vec v) { const float n = std::max(std::sqrt(dot(v, v)), 1e-6f); return {v[0] / n, v[1] / n, v[2] / n}; }
Turn from_to(Vec a, Vec b) {  // the shortest turn that takes a to b
    a = unit(a), b = unit(b);
    const float c = dot(a, b);
    if (c < -0.999f) return kStill;
    const Vec w{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    const float k = 1 / (1 + c);
    return {Vec{c + k * w[0] * w[0], k * w[0] * w[1] + w[2], k * w[0] * w[2] - w[1]}, Vec{k * w[0] * w[1] - w[2], c + k * w[1] * w[1], k * w[1] * w[2] + w[0]},
            Vec{k * w[0] * w[2] + w[1], k * w[1] * w[2] - w[0], c + k * w[2] * w[2]}};
}

template <typename F> void each_node(std::uint32_t node, F &&f, int parent = -1, int depth = 0) {  // f gives the number that its children get as their parent
    if (!pointer(node) || depth > 40) return;
    const int me = f(node, parent);
    const auto n = std::min(ps2::ld32(node + kCount), 128u), list = ps2::ld32(node + kList);
    if (pointer(list))
        for (std::uint32_t i = 0; i < n; ++i) each_node(ps2::ld32(list + 4 * i), f, me, depth + 1);
}
std::vector<Bone> bones_of(std::uint32_t root) {  // with their places at rest, without what the skeleton itself says
    std::vector<Bone> out;
    each_node(root, [&](std::uint32_t node, int parent) {
        const Vec offset = parent < 0 ? Vec{} : vec(node + kPlace);
        out.push_back({node, parent, -1, offset, parent < 0 ? offset : out[parent].rest + offset, kStill, false});
        return static_cast<int>(out.size()) - 1;
    });
    return out;
}
std::array<int, kParts> parts_in(const std::vector<Bone> &bones, const Rig &rig) {
    std::array<int, kParts> at;
    at.fill(-1);
    for (int i = 0; i < std::ssize(bones); ++i)
        for (int p = 0; p < kParts; ++p)
            if (rig[p] && at[p] < 0 && ps2::ld32(bones[i].node + kName) == rig[p]) at[p] = i;
    return at;
}
bool fits(const std::array<int, kParts> &at) { return at[kHip] >= 0 && at[kTorso] >= 0 && at[kHead] >= 0 && at[kElbow] >= 0 && at[kElbow2] >= 0; }

// Which bone follows which of Maximo's. An arm that rests stretched out is first brought down to the way his rests.
bool measure(std::uint32_t figure, const std::vector<Bone> &his, const std::array<int, kParts> &his_at) {
    auto bones = bones_of(figure);
    for (const auto &rig : kRigs) {
        const auto at = parts_in(bones, rig);
        if (!fits(at) || bones[at[kTorso]].parent != at[kHip]) continue;
        for (int p = 0; p < kParts; ++p)
            if (at[p] >= 0) bones[at[p]].part = p;
        for (const auto &[from, to] : {std::pair{kArm, kElbow}, {kElbow, kHand}, {kArm2, kElbow2}, {kElbow2, kHand2}}) {
            if (at[from] < 0 || at[to] < 0) continue;
            const Vec mine = bones[at[to]].rest - bones[at[from]].rest, model = his[his_at[to]].rest - his[his_at[from]].rest;
            if (dot(unit(mine), unit(model)) < 0.9f) bones[at[from]].fit = from_to(mine, model);
            bones[at[to]].fit = bones[at[from]].fit;  // the hand goes on as the arm
        }
        for (auto &b : bones) b.away = std::ranges::count(kOwnArms, ps2::ld32(b.node + kName)) || (b.parent >= 0 && bones[b.parent].away);
        g_height = bones[at[kHip]].rest[1] / std::max(his[his_at[kHip]].rest[1], 0.1f);
        g_bones = std::move(bones);
        return true;
    }
    return false;
}

std::uint32_t present(const Choice &c) {
    const auto table = c.pack < 0 ? kGlobal : kLocal;
    const auto n = std::min(ps2::ld32(table), 1024u), ids = ps2::ld32(table + 8);
    if (c.model && pointer(ids))
        for (std::uint32_t i = 0; i < n; ++i)
            if (ps2::ld32(ids + 4 * i) == c.model) return (c.pack < 0 ? 0x81000000u : 0x01000000u) | c.model;
    return 0;
}
std::uint32_t node_of(std::uint32_t effect) {  // 0: the game has taken it away
    const auto n = std::min(ps2::ld32(kEffects), 128u), list = ps2::ld32(kEffects + 8);
    if (effect && pointer(list))
        for (std::uint32_t i = 0; i < n; ++i)
            if (const auto e = ps2::ld32(list + 4 * i); pointer(e) && ps2::ld32(e + 8) == effect) return ps2::st8(e + 12, 1), ps2::ld32(e + 4);  // 12: with the level's lights
    return 0;
}
void keep_and_put(std::uint32_t at, float v) { g_kept.emplace_back(at, ps2::ld32(at)), put(at, v); }
void carry(std::uint32_t node, Vec by) {  // what he holds, to the figure's hand
    if (pointer(node))
        each_node(node, [&](std::uint32_t n, int) {
            for (std::uint32_t i = 0; i < 3; ++i) keep_and_put(n + kMatrix + 48 + 4 * i, f32(n + kMatrix + 48 + 4 * i) + by[i]);
            return 0;
        });
}
}  // namespace

int count() { return static_cast<int>(std::size(kChoices)); }
const char *name(int choice) { return kChoices[choice].name; }
int chosen() { return debug::g_on ? g_chosen.load() : 0; }  // a tool of the Debug Menu: without it, Maximo
int id() { return static_cast<int>(kChoices[chosen()].model); }
void choose(int choice) {
    g_chosen = (choice % count() + count()) % count();
    ps2::st8(kPackName, 0);  // the next level reads its pack again, now with the figure
}
int choice_of(std::uint32_t model) {
    for (int i = 1; i < count(); ++i)
        if (kChoices[i].model == model) return i;
    return -1;
}
void choose_id(int id) { g_chosen = std::max(choice_of(static_cast<std::uint32_t>(id)), 0); }
bool ready() { return g_ready; }
bool on() { return chosen() > 0; }
bool busy() { return on() || g_effect; }
Source source() { return {kChoices[chosen()].pack, kChoices[chosen()].model}; }

bool call(debug::Call &call, std::uint32_t record, const debug::Snapshot &s) {
    const auto want = present(kChoices[chosen()]);
    g_ready = !on() || want;
    const auto node = node_of(g_effect);
    if (!node) g_effect = 0;
    if (g_effect && want == g_made) return false;
    if (g_effect) {
        g_stage = Stage::removing, g_node = 0;
        call = {kDeleteEffect, std::exchange(g_effect, 0), 0, 0, kEffects};
        return true;
    }
    if (!want) return false;
    for (std::uint32_t i = 0; i < 4; ++i) put(record + 4 * i, i < 3 ? s.place[i] : 1.0f), put(record + 16 + 4 * i, 0);
    g_made = want, g_stage = Stage::creating;
    call = {kCreateOneshot, want, 0, record, kEffects, record + 16, 0.5f};
    return true;
}
void called(std::uint32_t result) {
    if (g_stage == Stage::creating) g_effect = result, g_node = 0, std::fprintf(stderr, "[skin] %s, model %u\n", name(chosen()), g_made & 0xFFFFFF);
    g_stage = Stage::idle;
}
bool owns(std::uint32_t effect) { return g_effect && effect == g_effect; }

void dress() {
    undress();
    const auto figure = node_of(g_effect), player = ps2::ld32(kPlayer);
    if (!figure || !pointer(player)) return;
    const auto body = ps2::ld32(player + kBody);
    if (!pointer(body)) return;
    const bool shown = on() && !ps2::ld8(player + kHidden) && !ps2::ld8(player + kAway) && ps2::ld8(player + kForm) != kTransformed;
    const auto his = bones_of(body);
    const auto his_at = parts_in(his, kMaximo);
    const bool whole = shown && std::all_of(his_at.begin(), his_at.end(), [](int i) { return i >= 0; });
    if (whole && (g_node != figure || g_bones.empty())) {
        g_node = figure, g_bones.clear();
        if (!measure(figure, his, his_at)) std::fprintf(stderr, "[skin] this figure has no body that fits\n");
    }
    const bool worn = whole && !g_bones.empty();
    for (std::uint32_t i = 0; i < 3; ++i) put(figure + kPlace + 4 * i, f32(body + kPlace + 4 * i));
    if (!worn) {
        each_node(figure, [](std::uint32_t n, int) { return ps2::st32(n + kInView, 0), 0; });
        return;
    }
    static std::vector<std::pair<Turn, Vec>> pose;
    pose.assign(g_bones.size(), {kStill, Vec{}});
    std::array<Vec, kParts> moved{};
    const Vec ground = vec(body + kMatrix + 48);
    const auto in_view = ps2::ld32(body + kInView);
    for (std::size_t i = 0; i < g_bones.size(); ++i) {
        const auto &b = g_bones[i];
        auto &[turn, place] = pose[i];
        if (b.parent < 0) turn = turn_of(body), place = ground;
        else turn = pose[b.parent].first, place = pose[b.parent].second + b.offset * turn;
        if (b.part >= 0) {
            const auto model = his[his_at[b.part]].node;
            turn = b.fit * turn_of(model);
            if (b.part == kHip) place = vec(model + kMatrix + 48), place[1] = ground[1] + (place[1] - ground[1]) * g_height;
            moved[b.part] = place - vec(model + kMatrix + 48);
        }
        for (std::uint32_t r = 0; r < 3; ++r)
            for (std::uint32_t c = 0; c < 4; ++c) put(b.node + kMatrix + 16 * r + 4 * c, c < 3 && !b.away ? turn[r][c] : 0);
        for (std::uint32_t c = 0; c < 4; ++c) put(b.node + kMatrix + 48 + 4 * c, c < 3 ? place[c] : 1);
        ps2::st32(b.node + kInView, in_view);
        ps2::st8(b.node + kPasses, ps2::ld8(b.node + kPasses) & 0x7F);  // an effect is made with one pass of its drawing only: all of them, as in an enemy
    }
    carry(ps2::ld32(player + kSword), moved[kHand2]);
    carry(ps2::ld32(player + kShield), moved[kElbow]);
    for (std::uint32_t i = 0; i < 3; ++i) carry(ps2::ld32(player + kKeys + 4 * i), moved[kHip]);
    g_dressed = player, g_alpha = ps2::ld16(player + kAlpha);
    ps2::st16(player + kAlpha, 0);
}
void undress() {
    if (!g_dressed) return;
    ps2::st16(std::exchange(g_dressed, 0) + kAlpha, g_alpha);
    for (const auto &[at, v] : g_kept) ps2::st32(at, v);
    g_kept.clear();
}
}  // namespace maximo::skin
