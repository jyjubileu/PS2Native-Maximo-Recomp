#include "maximo_sword.hpp"
#include "maximo_sword_fx.hpp"
#include "maximo_options.hpp"

#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <cstdlib>
#include <random>
#include <utility>

namespace maximo::sword {
std::string g_file;
namespace {
// SLES_517.59 PAL
constexpr std::uint32_t kPlayer = 0x0032BFAC, kSetSword = 0x00161C60, kSpawnPickups = 0x0014D5F0;
constexpr std::uint32_t kAfterWave = 0x00163B14;  // where Player::SetShockwave has its projectile made
constexpr std::uint32_t kWeapon = 0x1FC, kForm = 0x229, kAttack = 0x258, kBlade = 0x284, kFlags = 0x15E, kIceLeft = 0xEC, kType = 8, kClass = 0x10, kShot = 0x1B0;
constexpr std::uint32_t kEnemy = 3, kTransformed = 4, kChest = 0xA;
constexpr std::uint32_t kBurn = 0x80, kIce = 0x100, kIceBlow = 0x140, kElements = 0x1C0;  // as the game's own hammer of ice has them
constexpr int kIceRow = 12;                                                 // from the first sword's projectiles to that hammer's
constexpr float kGameFreeze = 180, kFreeze = 200;                           // in 60ths of a second
constexpr std::uint32_t kGlobalModels = 0x0032C014;                         // how many, and at +8 their numbers
// The game's tables: the model of each weapon (16 bytes), its projectiles (36: model, animation, ..., +24 damage) and its pickups (24), with free rows.
constexpr std::uint32_t kSwords = 0x002568B0, kShots = 0x00256D60, kPickups = 0x00258350;
constexpr std::uint32_t kFirstKind = 0x1B, kFirstWords[] = {0x17, 0x19, 0x1F, 0x21};  // free rows of the pickups: four kinds, and what each of them does when it appears
constexpr std::uint32_t kOwnBlade = 0x81000001, kGlobal = 0x81000000, kMove = 0x82000000;

// What the player can do while the sword is enchanted: only what the first game has. The marks of the first sword's abilities are the charged
// blows, the double spin and the two shockwaves; they are put aside for the player's turn alone, so nothing that saves the game sees them gone.
constexpr std::uint32_t kMarks = 0x1D0, kSwordMarks = 0x1F00, kAction = 0x260, kBody = 0x3C, kFrame = 0x34, kSetShockwave = 0x001639D0;
constexpr std::uint32_t kOverhead = 0xE;  // the action of the blow from above, on the ground
constexpr std::uint32_t kHighPlunge = 0x10, kPressed = 0x1B2, kTriangle = 0x1000;
constexpr float kThrows = 14;             // the frame of it that throws the bolt

struct Look { std::uint32_t blade, item; std::uint32_t wave, doom; int damage, bolt; };  // damage: 50, a plain slash here, for each point of the first game, where it is 1
constexpr std::array<Look, kElementsCount> kLooks{{
    {1, 0, 0, 0, 0, 0},
    {0xE52, 0xE2F, 0xF01, 0xF11, 50, 150},
    {0xE53, 0xE31, 0xF04, 0xF14, 0, 0},  // its waves act as those of this game's hammer of ice
    {0xE54, 0xE3A, 0xF02, 0xF12, 100, 200},
    {0xE51, 0xE2A, 0xF03, 0xF13, 150, 200},
}};
constexpr const char *kNames[] = {"none", "Flame Tongue", "Frostbiter", "Pure Blade", "Armageddon"};

std::atomic<bool> g_on{false};
std::atomic<int> g_units{0}, g_element{none};
bool g_blow = false;  // the blow being given has the enchantment
std::uint32_t g_aside = 0;                                // the marks put aside
bool g_turn = false;                                      // the player had a turn since the last picture
constexpr std::uint32_t kSetPowerupMotion = 0x0015C7A0;  // what he does when he gets something: 0x39 is another weapon
std::atomic<bool> g_raise{false};
bool g_bolt = false, g_thrown = false;                    // the next wave is a bolt; this blow threw its own
bool g_again = false;                                     // Triangle, a second time in this action: what asks for the bolt and for the doomstrike
struct Drop { std::uint32_t from = 0, id = 0, kind = 0; } g_drop;
std::atomic<int> g_ahead{none};  // asked for in the Debug Menu
bool g_placing = false;
std::array<float, 3> g_place{};

// The first game's sounds, 12000 Hz, made by som.py: played by the host, over the game's own.
struct Sound { int id = 0; std::vector<std::int16_t> pcm; std::atomic<bool> wanted{false}; std::size_t at = SIZE_MAX; };
std::array<Sound, 16> g_sounds;
std::atomic<bool> g_ready{false};
std::atomic<int> g_volume{100};
bool g_hushed = false;  // the next sound of a wave is not this game's
void read_sounds() {
    std::FILE *in = g_file.empty() ? nullptr : ps2::os::open(g_file + ".som", "rb");
    if (!in) return;
    std::uint32_t n = 0, head[2];
    bool good = std::fread(&n, 4, 1, in) == 1 && n <= g_sounds.size();
    for (std::uint32_t i = 0; good && i < n; ++i) {
        good = std::fread(head, 4, 2, in) == 2 && head[1] < 1000000;
        if (!good) break;
        g_sounds[i].id = static_cast<int>(head[0]), g_sounds[i].pcm.resize(head[1]);
        good = std::fread(g_sounds[i].pcm.data(), 2, head[1], in) == head[1];
    }
    std::fclose(in);
    g_ready.store(good, std::memory_order_release);
}

bool pointer(std::uint32_t at) { return at >= 0x00100000 && at < ps2::kRamSize - 1024 && !(at & 3); }
void set(ps2::Cpu &cpu, int r, std::uint32_t v) { cpu.r[r].d[0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(v))); }
bool first_sword(std::uint32_t player) { return pointer(player) && ps2::ld32(player + kWeapon) == 0 && ps2::ld8(player + kForm) < kTransformed; }
bool ready(std::uint32_t player) { return g_units > 0 && first_sword(player); }
void spend(int n, const char *what) {
    g_units = std::max(g_units - n, 0);
    if (!g_units) g_element = none, play(438);
    std::fprintf(stderr, "[sword] %s, %d left\n", what, g_units.load());
}
std::uint32_t blade() {
    const auto &l = kLooks[g_element];
    return l.blade != 1 && loaded(l.blade) ? kGlobal | l.blade : kOwnBlade;
}
bool chance(int in) {
    static std::mt19937 dice{std::random_device{}()};
    static const bool always = !ps2::os::env("PS2_TEST_DROP").empty();
    return always || dice() % in == 0;
}
void leave(std::uint32_t entity) {
    if (!g_on || g_drop.from || !pointer(entity) || !loaded(kLooks[fire].item)) return;
    static std::mt19937 dice{std::random_device{}()};
    static std::discrete_distribution<int> kinds{17, 6, 7, 4};  // the sums of the first game's 24 tables of what a level drops
    static int turn = std::max(0, std::atoi(ps2::os::env("PS2_TEST_DROP").c_str()) - 1);
    static const bool each = !ps2::os::env("PS2_TEST_DROP").empty();
    g_drop = {entity, ps2::ld32(entity + 4), kFirstKind + (each ? turn++ : kinds(dice)) % 4};
}
}  // namespace

void play(int id) {
    static const bool read = (read_sounds(), true);
    if (options::Settings s; read && options::current(s)) g_volume = s.effects;
    for (auto &sound : g_sounds)
        if (sound.id == id) sound.wanted = true;
}
void mix(std::int16_t *samples, std::size_t frames) {
    if (!g_ready.load(std::memory_order_acquire)) return;
    const float gain = .0049f * 75 * static_cast<float>(g_volume) / 100;  // as f1_sounds.cpp measured it, and 75 is what all of them have
    for (auto &s : g_sounds) {
        if (s.wanted.exchange(false)) s.at = 0;
        for (std::size_t i = 0; i < frames && s.at / 4 < s.pcm.size(); ++i, ++s.at) {  // four of the device's for each of its own
            const float a = s.pcm[s.at / 4], b = s.at / 4 + 1 < s.pcm.size() ? s.pcm[s.at / 4 + 1] : 0;
            const int v = static_cast<int>((a + (b - a) * static_cast<float>(s.at % 4) / 4) * gain);
            for (int ch = 0; ch < 2; ++ch) samples[2 * i + ch] = static_cast<std::int16_t>(std::clamp(samples[2 * i + ch] + v, -32768, 32767));
        }
    }
}
bool loaded(std::uint32_t model) {  // a state saved without them, or no file of the first game
    const auto n = std::min(ps2::ld32(kGlobalModels), 1024u), ids = ps2::ld32(kGlobalModels + 8);
    if (!pointer(ids)) return false;
    for (std::uint32_t i = 0; i < n; ++i)
        if (ps2::ld32(ids + 4 * i) == model) return true;
    return false;
}
bool on() { return g_on; }
void turn(bool on) { g_on = on; }
Element element() { return static_cast<Element>(g_element.load()); }
int units() { return g_units; }
bool in_hand() { return ready(ps2::ld32(kPlayer)); }
void enchant(Element e) {
    g_element = e, g_units = e == none ? 0 : kMost;
    if (e != none) g_raise = true;
}
bool has_items() { return loaded(kLooks[fire].item); }
void put_ahead(Element e) { g_ahead = e; }
bool busy() { return !ps2::os::env("PS2_TEST_AHEAD").empty() || g_ahead != none || g_on || g_units > 0 || ps2::ld32(kSwords) != kOwnBlade; }

std::vector<std::uint8_t> pack(const std::vector<std::uint8_t> &own) {
    using Bytes = std::vector<std::uint8_t>;
    std::FILE *in = g_file.empty() ? nullptr : ps2::os::open(g_file, "rb");
    if (!in) return {};
    Bytes f;
    for (std::uint8_t part[65536]; const auto n = std::fread(part, 1, sizeof part, in);) f.insert(f.end(), part, part + n);
    std::fclose(in);
    enum { magic, sector, size, textures_at, textures_end, models_at, first_model, models_end, motions_at, first_motion, motions_end, textures, texture_bytes, models, model_bytes, motions, motion_bytes, kWords };
    std::array<std::uint32_t, kWords> h{};
    if (f.size() < sizeof h) return {};
    std::memcpy(h.data(), f.data(), sizeof h);
    const std::uint64_t whole = sizeof h + 4ull * h[models] + 4ull * h[motions] + h[texture_bytes] + h[model_bytes] + h[motion_bytes];
    const bool ordered = std::is_sorted(h.begin() + textures_at, h.begin() + motions_end + 1) && h[motions_end] <= own.size();
    if (h[magic] != 0x31474145 || h[sector] != kGlobalPack || h[size] != own.size() || whole != f.size() || !ordered) {
        std::fprintf(stderr, "[sword] %s is not for this disc\n", g_file.c_str());
        return {};
    }
    const std::uint8_t *at = f.data() + sizeof h;
    const auto take = [&](std::size_t n) { return std::exchange(at, at + n); };
    const auto model_ids = take(4 * h[models]), motion_ids = take(4 * h[motions]), t = take(h[texture_bytes]), m = take(h[model_bytes]), a = take(h[motion_bytes]);
    Bytes b;
    b.reserve(own.size() + f.size());
    const auto old = [&](std::uint32_t from, std::uint32_t to) { b.insert(b.end(), own.begin() + from, own.begin() + to); };
    const auto count = [&](std::uint32_t from, std::uint32_t more) {
        std::uint32_t n;
        std::memcpy(&n, own.data() + from, 4), n += more;
        b.insert(b.end(), reinterpret_cast<const std::uint8_t *>(&n), reinterpret_cast<const std::uint8_t *>(&n) + 4);
    };
    old(0, h[textures_at]), count(h[textures_at], h[textures]), old(h[textures_at] + 4, h[textures_end]), b.insert(b.end(), t, t + h[texture_bytes]);
    old(h[textures_end], h[models_at]), count(h[models_at], h[models]), old(h[models_at] + 4, h[first_model]), b.insert(b.end(), model_ids, model_ids + 4 * h[models]);
    old(h[first_model], h[models_end]), b.insert(b.end(), m, m + h[model_bytes]);
    old(h[models_end], h[motions_at]), count(h[motions_at], h[motions]), old(h[motions_at] + 4, h[first_motion]), b.insert(b.end(), motion_ids, motion_ids + 4 * h[motions]);
    old(h[first_motion], h[motions_end]), b.insert(b.end(), a, a + h[motion_bytes]);
    old(h[motions_end], h[size]);
    std::fprintf(stderr, "[sword] the first game's models: %u bytes more\n", static_cast<unsigned>(b.size() - own.size()));
    return b;
}

bool call(debug::Call &call, const debug::Snapshot &s) {
    g_placing = false;
    const auto player = ps2::ld32(kPlayer);
    if (const auto want = blade(); ps2::ld32(kSwords) != want) {
        ps2::st32(kSwords, want);
        std::fprintf(stderr, "[sword] blade %08x, %s\n", want, kNames[g_element]);
        if (first_sword(player) && pointer(ps2::ld32(player + kBlade))) {
            call = {kSetSword};
            return true;
        }
    }
    if (g_raise && first_sword(player)) {  // only with the new blade in his hand
        g_raise = false;
        fx::taken();
        call = {kSetPowerupMotion, 0x39};
        return true;
    }
    if (g_bolt) {
        call = {kSetShockwave, 9};
        return true;
    }
    static const int ahead = std::atoi(ps2::os::env("PS2_TEST_AHEAD").c_str());  // for tests without a window: this one falls in front of him
    static int turns = 0;
    if (ahead && ++turns == 100) g_ahead = ahead;
    if (const int e = g_ahead.exchange(none); e != none && has_items() && pointer(player)) {
        g_drop = {player, ps2::ld32(player + 4), kFirstKind + e - fire};
        g_place = {s.place[0] + std::sin(s.facing) * 8, s.place[1] + 1, s.place[2] + std::cos(s.facing) * 8};
        g_placing = true;
    }
    if (const auto d = std::exchange(g_drop, {}); d.from && ps2::ld32(d.from + 4) == d.id) {
        for (std::uint32_t i = 0; i < 4; ++i) {
            const auto row = kPickups + 24 * (kFirstKind + i), words = kPickups + 24 * kFirstWords[i];
            const std::uint32_t kind[] = {0x000003FE, 0x000000FF, words, words, 0, 0x0B};  // as a coin, but worth nothing; 0x0B: its sound
            const std::uint32_t steps[] = {1, kGlobal | kLooks[fire + i].item, 2, kMove | 0xF00, 3, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 2, 0x80};  // the whole of a coin's: from the first to the last picture, over and over
            for (std::uint32_t w = 0; w < 6; ++w) ps2::st32(row + 4 * w, kind[w]);
            for (std::uint32_t w = 0; w < 12; ++w) ps2::st32(words + 4 * w, steps[w]);
        }
        std::fprintf(stderr, "[sword] %08x leaves %s\n", d.from, kNames[fire + d.kind - kFirstKind]);
        call = {kSpawnPickups, d.kind, 1, 0, d.from};
        return true;
    }
    return fx::call(call);
}
bool called(std::uint32_t result, debug::Call &call) {
    g_bolt = false;
    if (std::exchange(g_placing, false) && pointer(result)) {
        const auto node = ps2::ld32(result + 0x3C), at = pointer(node) ? node + 0x80 : result + 0x190;
        const auto put = [](std::uint32_t to, float v) { ps2::st32(to, std::bit_cast<std::uint32_t>(v)); };
        for (std::uint32_t i = 0; i < 3; ++i) put(at + 4 * i, g_place[i]), put(result + 0x1D0 + 4 * i, i == 1 ? .4f : 0);  // straight up, and down where it is
        if (pointer(node)) ps2::st8(node + 0x3E, ps2::ld8(node + 0x3E) | 8);
    }
    return fx::called(result, call);
}

void chest(ps2::Cpu &cpu) {
    const auto entity = cpu.r[4].w[0];
    if (!g_on || !pointer(entity) || ps2::ld32(entity + kType) != kChest || cpu.r[5].w[0] >= kFirstKind) return;
    // It is called for each thing a chest gives, over many frames: one chance for the whole chest.
    struct Open { std::uint32_t entity = 0, id = 0; long long frame = 0; };
    static std::array<Open, 16> open{};
    static std::size_t next = 0;
    const auto id = ps2::ld32(entity + 4);
    const auto now = static_cast<long long>(ps2::frames_run());
    for (auto &o : open)
        if (o.entity == entity && o.id == id && now >= o.frame && now - o.frame < 600) { o.frame = now; return; }
    open[next++ % open.size()] = {entity, id, now};
    if (chance(4)) leave(entity);
}
void enemy(ps2::Cpu &cpu) {
    const auto entity = cpu.r[4].w[0];
    if (g_on && pointer(entity) && ps2::ld32(entity + kClass) == kEnemy && chance(10)) leave(entity);
}
void pickup(ps2::Cpu &cpu) {
    if (g_file.empty()) return;
    const auto entity = cpu.r[4].w[0], kind = ps2::ld32(entity + 0x1B0) - kFirstKind;
    if (kind < 4 && ps2::ld32(entity + 0x20) != 2) fx::waits(entity, static_cast<Element>(fire + kind));
    if (kind >= 4 || ps2::ld32(entity + 0x20) != 2 || !ps2::ld8(entity + 0xE9)) return;  // 2: it was taken; 0xE9: only now
    g_element = static_cast<int>(fire + kind), g_units = kMost;
    g_raise = true;
    std::fprintf(stderr, "[sword] took %s, %d units\n", kNames[g_element], g_units.load());
}

void power(ps2::Cpu &cpu) {
    g_blow = false;
    const auto player = cpu.r[4].w[0], attack = pointer(player) ? ps2::ld32(player + kAttack) : 0;
    if (!ready(player) || !cpu.r[5].w[0] || !pointer(attack) || ps2::ld8(attack + 8) != 1) return;  // 8: a blow of the weapon itself
    g_blow = true;
    if (cpu.r[6].w[0] & kElements) return;  // the game asks again with what the first time gave
    set(cpu, 5, (cpu.r[5].w[0] + kLooks[g_element].damage) & 0xFFFF);
    if (g_element == ice) set(cpu, 6, cpu.r[6].w[0] | kIceBlow);
    if (g_element == fire) set(cpu, 6, cpu.r[6].w[0] | kBurn);  // the game has whom it hits burn
}
void hit(ps2::Cpu &cpu) {
    const auto player = cpu.r[4].w[0], target = cpu.r[5].w[0], how = cpu.r[6].w[0];
    if (!g_blow || !ready(player) || !pointer(target) || ps2::ld32(target + kClass) != kEnemy || how < 1 || how > 3) return;
    spend(1, "blow");
}
void wave(ps2::Cpu &cpu) {
    static const bool test = ps2::os::env("PS2_TEST_SWORD").find("doom") != std::string::npos;  // every wave as a doomstrike
    if (g_file.empty() || cpu.r[31].w[0] != kAfterWave) return;
    // As in the first game (0x12EA68), the doomstrike comes only from a double jump, whose blow is an action of its own here.
    const auto action = ps2::ld32(ps2::ld32(kPlayer) + kAction);
    if (cpu.r[5].w[0] - 9 < 2 && !g_bolt && (test || (action == kHighPlunge && g_units >= 4)) && first_sword(ps2::ld32(kPlayer))) set(cpu, 5, 11);
    const auto shot = cpu.r[4].w[0];
    const int type = static_cast<int>(cpu.r[5].w[0]), cost = type == 11 ? 4 : 2;
    static std::array<std::array<std::uint32_t, 3>, 3> hammer{};  // what the hammer of ice itself shows, and how it begins
    for (std::uint32_t i = 0; i < 3; ++i) {
        const auto row = kShots + 36 * (9 + kIceRow + i);
        if (!hammer[i][0]) hammer[i] = {ps2::ld32(row), ps2::ld32(row + 4), ps2::ld32(row + 32)};
        ps2::st32(row, hammer[i][0]), ps2::st32(row + 4, hammer[i][1]), ps2::st32(row + 32, hammer[i][2]);
    }
    if (type < 9 || type > 11) return;
    constexpr std::uint32_t kOwn[][3] = {{0x33, 0x68, 0}, {0x6C, 0xC1, 0}, {0x4A, 0x81, 0x21C}};  // the game's own: model, animation, damage
    const auto row = kShots + 36 * type;
    const auto &l = kLooks[g_element];
    const bool fell = type != 11 && !g_bolt;  // an ordinary plunge: it costs nothing and hits around him
    const auto look = fell ? 0xF15u : type == 11 ? l.doom : l.wave;
    const bool goes = g_units >= (fell ? 1 : cost) && first_sword(ps2::ld32(kPlayer)), other = goes && look && loaded(look);
    ps2::st32(row, kGlobal | (other ? look : kOwn[type - 9][0]));
    ps2::st32(row + 4, kMove | (other ? look : kOwn[type - 9][1]));
    ps2::st16(row + 24, static_cast<std::uint16_t>(goes && type != 11 && !fell ? l.bolt : kOwn[type - 9][2]));
    if (!goes) return;
    g_hushed = true;
    if (fell) return fx::landed(ps2::ld32(kPlayer));
    fx::shot(shot, element(), type == 11);
    if (g_element == ice) {
        set(cpu, 5, static_cast<std::uint32_t>(type + kIceRow));
        if (other) ps2::st32(row + 36 * kIceRow, kGlobal | look), ps2::st32(row + 36 * kIceRow + 4, kMove | look);
        ps2::st32(row + 36 * kIceRow + 32, 2);  // as the sword's own: from 5 the hammer's doomstrike raises its spikes of ice
    }
    spend(cost, type == 11 ? "doomstrike" : "wave");
}
void wave_hit(ps2::Cpu &cpu) {
    if (g_file.empty()) return;
    const auto shot = cpu.r[4].w[0], type = ps2::ld32(shot + kShot);
    if ((type == 21 || type == 22) && first_sword(ps2::ld32(kPlayer))) ps2::st16(shot + kFlags, ps2::ld16(shot + kFlags) | kIce);
    fx::met(shot);
}
void show(ps2::Cpu &) {
    const auto player = ps2::ld32(kPlayer);
    if (!pointer(player)) return;
    ps2::st32(player + kMarks, ps2::ld32(player + kMarks) | std::exchange(g_aside, 0));
    const auto body = ps2::ld32(player + kBody);
    const float at = pointer(body) ? std::bit_cast<float>(ps2::ld32(body + kFrame)) : 0;
    if (ps2::ld32(player + kAction) != kOverhead || at < kThrows) {
        g_thrown = false;
    } else if (!std::exchange(g_thrown, true) && g_again && ready(player) && g_units >= 2) {
        g_bolt = true;
    }
    g_turn = true;
}
void effects(ps2::Cpu &cpu, std::uint32_t depth) {  // once for each turn, and only now, when the blade is where the picture shows it
    if (g_file.empty() || cpu.r[5].w[0] != 2 || !std::exchange(g_turn, false)) return;
    if (const auto player = ps2::ld32(kPlayer); pointer(player)) fx::step(cpu, depth, player, ready(player) ? element() : none);
}
void turn_begins(ps2::Cpu &cpu) {
    const auto player = cpu.r[4].w[0];
    if (player != ps2::ld32(kPlayer) || !ready(player)) return;
    static std::uint32_t action = 0;
    const auto now = ps2::ld32(player + kAction);
    if (std::exchange(action, now) != now) { if (now == kOverhead) g_again = false; }
    else if (now == kOverhead && ps2::ld16(player + kPressed) & kTriangle) g_again = true;
    const auto marks = ps2::ld32(player + kMarks) | g_aside;
    g_aside = marks & kSwordMarks;
    ps2::st32(player + kMarks, marks & ~kSwordMarks);
}
bool hear(ps2::Cpu &cpu) {  // the first game's sounds in the place of this one's; its own table of blows is at 0x1DFF20
    constexpr int kSwing[] = {0, 16, 19, 16, 28};
    const auto from = cpu.r[31].w[0], id = cpu.r[5].w[0];
    if (g_units > 0 && !g_ready) play(0);  // has them read
    const bool swing = from == 0x00161850 && id >= 41 && id <= 43 && ready(ps2::ld32(kPlayer)) && g_ready;
    if (!swing && (from != 0x00169A28 || !std::exchange(g_hushed, false) || !g_ready)) return false;
    if (swing) play(kSwing[g_element]);
    set(cpu, 2, 0);
    cpu.pc = from;
    return true;
}
bool freeze(ps2::Cpu &cpu) {
    if (g_file.empty() || !first_sword(ps2::ld32(kPlayer))) return false;  // the ice hammer stays as it is
    const auto entity = cpu.r[4].w[0];
    const float time = std::bit_cast<float>(cpu.f[12]), left = std::bit_cast<float>(ps2::ld32(entity + kIceLeft));
    if (time == kGameFreeze) {
        cpu.f[12] = std::bit_cast<std::uint32_t>(kFreeze);
        std::fprintf(stderr, "[sword] %08x freezes, %s\n", entity, ps2::ld8(entity + 0xEB) ? "yes" : "it cannot");
    } else if (time == 0 && left > kGameFreeze - 10 && left <= kFreeze - 10) {
        // The game keeps the ice whole for its first ten frames, and tells them by the time left.
        ps2::st32(entity + kIceLeft, std::bit_cast<std::uint32_t>(kGameFreeze - 10));
    }
    return false;
}
}  // namespace maximo::sword
