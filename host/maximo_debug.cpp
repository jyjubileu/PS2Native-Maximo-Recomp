#include "maximo_debug.hpp"
#include "maximo_models.hpp"
#include "maximo_skin.hpp"
#include "maximo_sword.hpp"

#include "f1_text.hpp"
#include "maximo_actions.hpp"

#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <mutex>
#include <utility>

namespace maximo::debug {
namespace {

using f1text::tr;

// SLES_517.59 PAL
constexpr std::uint32_t kExecute = 0x00165CA0, kGameVarSet = 0x00167560, kGameVarAdd = 0x001677A0, kGameVarSub = 0x00167BF0;
constexpr std::uint32_t kAfterDeath = 0x0013DF80;  // (MaximoMain, 1): back to the last checkpoint, as after a death
constexpr std::uint32_t kQuitGame = 0x00139BD0;    // (MaximoMain): fades out and ends the level
constexpr std::uint32_t kMain = 0x00313770, kState = kMain + 0x19A70, kLoop = kMain + 0x19A74, kLevel = kMain + 0x19A78, kPaused = kMain + 0x19A7C;
constexpr std::uint32_t kPauseState = kMain + 0x19A84, kCheckpoint = kMain + 0x137E0 + 20576;  // EntityManager's "holy ground"
constexpr std::uint32_t kPlayer = 0x0032BFAC, kProfile = 0x00307FC8;
constexpr std::uint32_t kVars = 468, kArmourVar = 2, kLifeVar = 1, kShieldVar = 15, kWeaponVar = 10, kAction = 608, kBody = 60, kFacing = 420;
constexpr std::uint32_t kSlots[] = {0x22b, 0x22c, 0x23b, 0x23c};  // two swords, two hammers; 0xFF is empty
constexpr std::uint32_t kSetAbility = 0x0015C960;  // (Player, item, 2): what a shop does; 2: without the celebration
constexpr std::uint32_t kAddAbility = 0x00142B20, kInterface = 0x00345410;  // (Interface, item): owned and shown first in its group, not put on
constexpr std::uint32_t kAbilities = 0x1D0, kOwned = 0x22B, kStrengthVar = 12, kGaugeVar = 13, kPowerVar = 14, kShieldLossVar = 16;
constexpr int kGoldShield = 19, kGoldLoss = 106, kMostStrength = 40, kMostGauge = 4;
constexpr struct { std::uint32_t bit, item; } kBlows[] = {{0x100, 8}, {0x200, 9}, {0x1000, 7}, {0x400, 10}, {0x800, 11}, {0x2000, 13}, {0x4000, 14}, {0x20000, 12}, {0x8000, 15}, {0x10000, 16}, {0x10, 17}, {0x20, 20}};
constexpr struct { std::uint32_t group, item; } kWorn[] = {{0, 0}, {0, 1}, {1, 5}, {1, 6}, {2, 2}, {2, 3}, {3, 21}, {3, 22}, {3, 23}, {3, 24}, {3, 25}};  // 8 places in each group, the one in use first
constexpr std::uint32_t kTextCount = 0x0034558C, kTexts = kTextCount + 4, kFirstName = 624;
constexpr int kPlaying = 1, kOptions = 2;  // OPTIONS of the pause menu, which is F1
constexpr int kLifePiece = 200, kMostArmour = 4;  // one piece of armour holds 200 of life
constexpr struct { std::uint32_t var; int most; } kItemVars[kItems] = {{kLifeVar, kLifePiece * kMostArmour}, {9, 99}, {3, 9999}, {4, 9999}, {7, 9}, {14, 2560}};

std::mutex g_mutex;  // everything below
Snapshot g_now;
Pad g_pad;
std::string g_load;
std::array<int, kItems> g_wanted{-1, -1, -1, -1, -1, -1};
int g_tries = 0;
std::deque<Call> g_gifts;  // one call for each frame
bool g_all = false;
bool g_restart = false, g_unlock = false, g_return = false, g_leaving = false, g_calling = false, g_leave_pause = false;
int g_next_level = -1;
struct Place { int level = -1; std::array<float, 3> at{}; } g_place;
struct Event { Topic topic; std::string text; };
std::deque<Event> g_events;
std::vector<std::string> g_system;
std::deque<float> g_frames;
std::chrono::steady_clock::time_point g_last{};
std::uint64_t g_last_spike = 0;
std::atomic<bool> g_skip{true};

bool ram_pointer(std::uint32_t at) { return at >= 0x00100000 && at < ps2::kRamSize - 1024 && !(at & 3); }
float f32(std::uint32_t at) { return std::bit_cast<float>(ps2::ld32(at)); }
void set_reg(ps2::Cpu &cpu, int r, std::uint32_t value) {
    cpu.r[r].d[0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(value)));
}

bool owns(std::uint32_t player, std::uint32_t group, std::uint32_t item) {
    for (std::uint32_t i = 0; i < 8; ++i)
        if (ps2::ld8(player + kOwned + 8 * group + i) == item) return true;
    return false;
}
std::deque<Call> missing_items(std::uint32_t player) {
    std::deque<Call> out;
    const auto var = [&](std::uint32_t id) { return static_cast<int>(ps2::ld32(player + kVars + 4 * id)); };
    for (std::uint32_t group = 0; group < 4; ++group) {
        const auto had = out.size();
        for (const auto &w : kWorn)
            if (w.group == group && !owns(player, group, w.item)) out.push_back({kAddAbility, w.item, 0, 0, kInterface});
        if (const auto first = ps2::ld8(player + kOwned + 8 * group); out.size() != had && first < 0x25) out.push_back({kAddAbility, first, 0, 0, kInterface});
    }
    if (var(kShieldLossVar) > kGoldLoss) out.push_back({kSetAbility, kGoldShield, 2});
    for (const auto &b : kBlows)
        if (!(ps2::ld32(player + kAbilities) & b.bit)) out.push_back({kSetAbility, b.item, 2});
    if (var(kStrengthVar) < kMostStrength) out.push_back({kGameVarAdd, kStrengthVar, kMostStrength, 2});
    if (var(kGaugeVar) < kMostGauge) {
        out.push_back({kGameVarAdd, kGaugeVar, kMostGauge, 2});
        out.push_back({kGameVarAdd, kPowerVar, 640 * kMostGauge, 2});
    }
    return out;
}

Snapshot read() {
    Snapshot s;
    s.state = static_cast<int>(ps2::ld32(kState));
    const auto player = ps2::ld32(kPlayer);
    if (ps2::ld32(kExecute) != 0x27BDFFB0 || player < 0x00500000 || !ram_pointer(player) || ps2::ld32(kProfile) != player + 0x1D0) return s;
    s.level = static_cast<int>(ps2::ld32(kLevel));
    const bool paused = ps2::ld32(kPaused) & 3;
    s.player = s.level >= 0 && s.level < kLevels && (s.state == kPlaying || (s.state == kOptions && paused && ps2::ld32(kLoop) == 4));
    s.running = s.state == kPlaying && s.player && !paused;
    s.scene = s.state >= 3 && s.state <= 5 && !paused;  // waiting for it, its fade and the scene
    s.action = static_cast<int>(ps2::ld32(player + kAction));
    const auto var = [&](std::uint32_t id) { return static_cast<int>(ps2::ld32(player + kVars + 4 * id)); };
    s.weapon = var(kWeaponVar), s.armour = var(kArmourVar), s.shield = var(kShieldVar);
    for (int i = 0; i < kItems; ++i) s.items[i] = var(kItemVars[i].var);
    for (const auto slot : kSlots)
        if (const auto weapon = ps2::ld8(player + slot); weapon < 4) s.weapons |= 1u << weapon;
    s.all_items = s.player && missing_items(player).empty();
    if (const auto body = ps2::ld32(player + kBody); ram_pointer(body))
        for (int i = 0; i < 3; ++i) s.place[i] = f32(body + 128 + 4 * i);
    for (int i = 0; i < 3; ++i) s.checkpoint[i] = f32(kCheckpoint + 4 * i);
    s.facing = f32(player + 452);
    return s;
}

std::string text(const char *format, auto... values) {
    char out[256];
    std::snprintf(out, sizeof out, format, values...);
    return out;
}

void write_event(const std::string &event, Topic topic = Topic::level) {  // with g_mutex held
    const std::time_t t = std::time(nullptr);
    char stamp[24] = "";
    if (const std::tm *local = std::localtime(&t)) std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", local);
    const auto line = std::string(stamp) + text("  q%llu  ", static_cast<unsigned long long>(ps2::frames_run())) + event;
    std::fprintf(stderr, "[debug] %s\n", line.c_str());
    g_events.push_back({topic, line});
    if (g_events.size() > 200) g_events.pop_front();
    // Opened and closed for every line: what is there stays there if the game crashes.
    namespace fs = std::filesystem;
    std::error_code error;
    const auto file = ps2::os::path(ps2::quick_folder("reports")) / "debug.txt";
    fs::create_directories(file.parent_path(), error);
    if (const auto size = fs::file_size(file, error); !error && size > 1024 * 1024) fs::rename(file, file.parent_path() / "debug-antigo.txt", error);
    if (std::FILE *f = ps2::os::open(ps2::os::utf8(file), "a")) {
        std::fprintf(f, "%s\n", line.c_str());
        std::fclose(f);
    }
}
bool logs() { return g_sections.load(std::memory_order_relaxed) & kEvents; }

std::string place_text(const std::array<float, 3> &p) { return text("%.1f  %.1f  %.1f", p[0], p[1], p[2]); }

const char *action_name(int action) {
    switch (action) {
    case 0: return tr("parado");
    case 1: return tr("andando");
    case 2: return tr("correndo");
    case 45: return tr("loja");
    case 58: case 61: return tr("conversa");
    case 62: return tr("metralhadora");
    default: return nullptr;
    }
}
const char *weapon_name(int weapon) {
    constexpr const char *kNames[] = {"Espada normal", "Espada de fogo", "Martelo normal", "Martelo de gelo"};
    return weapon >= 0 && weapon < 4 ? tr(kNames[weapon]) : "?";
}

void follow(const Snapshot &before, const Snapshot &s) {  // what changed since the last frame; g_mutex held
    if (s.level != before.level && s.level >= 0) write_event("fase " + std::to_string(s.level + 1) + ": " + level_name(s.level));
    if (s.state != before.state) write_event(text("estado do jogo %d -> %d", before.state, s.state));
    if (!s.player || !before.player || s.level != before.level) return;
    if (s.checkpoint != before.checkpoint) write_event("checkpoint em " + place_text(s.checkpoint));
    if (s.items[life] != before.items[life]) write_event(text("vida %d -> %d (armadura %d), em ", before.items[life], s.items[life], s.armour) + place_text(s.place), Topic::player);
    if (s.items[lives] != before.items[lives]) write_event(text("vidas %d -> %d", before.items[lives], s.items[lives]), Topic::player);
    if (s.weapon != before.weapon) write_event(text("arma %d -> %d", before.weapon, s.weapon), Topic::player);
}

bool next_call(Call &call, const Snapshot &s) {  // the next request that needs one of the game's functions; g_mutex held
    if (g_restart) {
        g_restart = false;
        call = {kAfterDeath, 1, 0, 0, kMain};
        return true;
    }
    if (g_next_level >= 0 && !g_leaving) {
        g_leaving = true;
        call = {kQuitGame, 0, 0, 0, kMain};
        return true;
    }
    if (std::exchange(g_all, false)) g_gifts = missing_items(ps2::ld32(kPlayer));
    if (!g_gifts.empty()) {
        call = g_gifts.front();
        g_gifts.pop_front();
        if (logs() && g_gifts.empty()) write_event("todos os itens liberados", Topic::player);
        return true;
    }
    if (g_wanted[life] >= 0) {
        const int have = s.items[life], want = g_wanted[life], full = kLifePiece * s.armour;
        if (have == want || ++g_tries > 30) {
            g_wanted[life] = -1;
        } else {
            if (have > want) call = {kGameVarSub, kLifeVar, static_cast<std::uint32_t>(have - want)};
            else if (have >= full) call = {kGameVarAdd, kArmourVar, 1, 2};  // another piece of armour; 2: without the celebration
            else call = {kGameVarAdd, kLifeVar, static_cast<std::uint32_t>(std::min(want, full) - have), 2};
            return true;
        }
    }
    for (int i = lives; i < kItems; ++i) {
        if (g_wanted[i] < 0) continue;
        call = {kGameVarSet, kItemVars[i].var, static_cast<std::uint32_t>(g_wanted[i])};
        if (logs()) write_event(text("pedido no F1: item %d = %d", i, g_wanted[i]), Topic::player);
        g_wanted[i] = -1;
        return true;
    }
    return false;
}

}  // namespace

Snapshot now() {
    std::lock_guard lock(g_mutex);
    return g_now;
}

std::string level_name(int level) {
    const auto table = ps2::ld32(kTexts);
    if (level < 0 || level >= kLevels || ps2::ld32(kTextCount) < kFirstName + kLevels || !ram_pointer(table) || table > ps2::kRamSize - 4096 * 12) return "?";
    std::string out;
    for (auto at = ps2::ld32(table + 12 * (kFirstName + level)); out.size() < 48 && at >= 0x00100000 && at < ps2::kRamSize; ++at) {
        const auto c = ps2::ld8(at);
        if (!c) break;
        if (c < 0x80) out += static_cast<char>(c);
        else out += static_cast<char>(0xC0 | (c >> 6)), out += static_cast<char>(0x80 | (c & 0x3F));  // Latin-1
    }
    return out;
}

void pad(const Pad &from) {
    std::lock_guard lock(g_mutex);
    g_pad = from;
}
void load(const std::string &text) {
    std::lock_guard lock(g_mutex);
    g_load = text;
}
void note(const std::string &event, Topic topic) {
    if (!g_on || !logs()) return;
    std::lock_guard lock(g_mutex);
    write_event(event, topic);
}
void system(const std::vector<std::string> &lines) {
    std::lock_guard lock(g_mutex);
    g_system = lines;
}
std::vector<std::string> events(Topic topic, std::size_t most) {
    std::lock_guard lock(g_mutex);
    std::vector<std::string> out;
    for (auto e = g_events.rbegin(); e != g_events.rend() && out.size() < most; ++e)
        if (topic == Topic::all || e->topic == topic) out.push_back(e->text.substr(std::min<std::size_t>(11, e->text.size())));  // without the day
    std::reverse(out.begin(), out.end());
    return out;
}

void set_item(Item item, int value) {
    std::lock_guard lock(g_mutex);
    g_wanted[item] = std::clamp(value, item == life ? 1 : 0, std::max(kItemVars[item].most, g_now.items[item]));
    g_tries = 0;
}
int wanted(Item item) {
    std::lock_guard lock(g_mutex);
    return g_wanted[item] >= 0 ? g_wanted[item] : g_now.items[item];
}
void unlock_weapons() {
    std::lock_guard lock(g_mutex);
    g_unlock = true;
}
void unlock_items() {
    std::lock_guard lock(g_mutex);
    g_all = true;
}
void restart_checkpoint() {
    back_to_normal_time();
    std::lock_guard lock(g_mutex);
    g_restart = true;
}
void go_to_level(int level) {
    back_to_normal_time();
    std::lock_guard lock(g_mutex);
    g_next_level = level;
}
void keep_place() {
    std::lock_guard lock(g_mutex);
    if (g_now.player) g_place = {g_now.level, g_now.place};
}
bool can_return() {
    std::lock_guard lock(g_mutex);
    return g_now.player && g_place.level == g_now.level;
}
std::array<float, 3> kept_place() {
    std::lock_guard lock(g_mutex);
    return g_place.at;
}
void return_to_place() {
    std::lock_guard lock(g_mutex);
    g_return = true;
}
void reset() {
    g_god = false;
    g_sections = kAtFirst;
    reset_world();
    reset_spawn();
    std::lock_guard lock(g_mutex);
    g_wanted.fill(-1);
    g_restart = g_unlock = g_return = g_leave_pause = g_all = false;
    g_gifts.clear();
    if (!g_leaving) g_next_level = -1;
    g_place = {};
}
bool waiting() {
    if (creating()) return true;
    std::lock_guard lock(g_mutex);
    return g_restart || g_unlock || g_all || !g_gifts.empty() || g_return || (g_next_level >= 0 && !g_leaving) || std::any_of(g_wanted.begin(), g_wanted.end(), [](int v) { return v >= 0; });
}

void leave_pause() {
    std::lock_guard lock(g_mutex);
    g_leave_pause = true;
}
bool presses_start() {
    if (!g_on) return false;
    const bool asked = waiting();
    std::lock_guard lock(g_mutex);
    return (asked || g_leave_pause) && g_now.state == kPlaying && g_now.player && !g_now.running && ps2::frames_run() % 24 < 6;
}

void skip_frame() { g_skip = true; }

void frame() {
    if (!g_on) {
        g_skip = true;
        return;
    }
    const auto time = std::chrono::steady_clock::now();
    const auto s = read();
    world_frame(s.player);
    spawn_frame(s);
    models::frame(s);
    std::lock_guard lock(g_mutex);
    if (s.level != g_now.level) back_to_normal_time();
    const float ms = std::chrono::duration<float, std::milli>(time - g_last).count(), target = ps2::g_options.pal ? 20.0f : 1001.0f / 60.0f;
    g_last = time;
    const bool counts = !g_skip.exchange(false);
    if (counts) {
        g_frames.push_back(ms);
        if (g_frames.size() > 180) g_frames.pop_front();
        if (logs() && s.running && g_now.running && ms > 1.5f * target && ps2::frames_run() - g_last_spike > 10) {
            g_last_spike = ps2::frames_run();
            write_event(text("pico de %.1f ms (alvo %.1f), fase %d, ação %d, em ", ms, target, s.level + 1, s.action) + place_text(s.place) + (g_load.empty() ? "" : ", " + g_load), Topic::speed);
        }
    }
    if (logs()) follow(g_now, s);
    if (s.running) g_leave_pause = false;
    g_now = s;
}

void set_arguments(ps2::Cpu &cpu, const Call &call, std::uint32_t player) {
    const std::uint32_t values[] = {call.a0 ? call.a0 : player, call.a1, call.a2, call.a3, call.a4, 0, 0, 0};
    for (int i = 0; i < 8; ++i) set_reg(cpu, 4 + i, values[i]);
    cpu.f[12] = std::bit_cast<std::uint32_t>(call.f12);
    cpu.f[13] = std::bit_cast<std::uint32_t>(call.f13);
}

bool player_point(ps2::Cpu &cpu, std::uint32_t depth) {
    constexpr std::uint32_t kFrame = 16 + kRecord;
    // The function called below gives the thread away at times: what must be remembered is on the game's stack, and the return
    // address, this very place, tells that it is over.
    if (cpu.r[31].w[0] == kExecute) {
        const auto sp = cpu.r[29].w[0];
        if (Call next{}; spawn_call(next, cpu.r[2].w[0], sp + 16, read(), false)) {
            set_arguments(cpu, next, ps2::ld32(sp + 4));
            ps2::call(cpu, next.function, depth);
            return true;
        }
        set_reg(cpu, 31, ps2::ld32(sp + 8));
        set_reg(cpu, 4, ps2::ld32(sp + 4));
        set_reg(cpu, 29, sp + kFrame);
        std::lock_guard lock(g_mutex);
        g_calling = false;
        return false;
    }
    if (!g_on && !skin::busy() && !sword::busy()) return false;
    const auto player = cpu.r[4].w[0];
    Call call{};
    const auto s = read();  // g_now stays: frame() finds in it what changed
    {
        std::lock_guard lock(g_mutex);
        g_calling = false;  // also after a state that was loaded in the middle of a call
        if (!s.running || player != ps2::ld32(kPlayer)) return false;
        if (std::exchange(g_unlock, false))
            for (std::uint32_t i = 0; i < 4; ++i) {  // each weapon that is missing goes to the empty slot of its pair
                const auto pair = player + kSlots[i / 2 * 2], other = player + kSlots[i / 2 * 2 + 1];
                if (ps2::ld8(pair) == i || ps2::ld8(other) == i) continue;
                if (const auto to = ps2::ld8(pair) == 0xFF ? pair : other; ps2::ld8(to) == 0xFF) ps2::st8(to, static_cast<std::uint8_t>(i));
            }
        if (const auto body = ps2::ld32(player + kBody); std::exchange(g_return, false) && g_place.level == s.level && ram_pointer(body))
            for (int i = 0; i < 3; ++i)
                for (const auto at : {112u, 128u}) ps2::st32(body + at + 4 * i, std::bit_cast<std::uint32_t>(g_place.at[i]));
        g_calling = next_call(call, s);
    }
    const auto sp = cpu.r[29].w[0] - kFrame;
    if (!call.function && !spawn_call(call, 0, sp + 16, s, true)) return false;
    ps2::st32(sp, 0);  // a ninth argument
    ps2::st32(sp + 8, cpu.r[31].w[0]);
    ps2::st32(sp + 4, player);
    set_reg(cpu, 29, sp);
    set_arguments(cpu, call, player);
    set_reg(cpu, 31, kExecute);
    ps2::call(cpu, call.function, depth);
    return true;
}

bool life_point(ps2::Cpu &cpu) {
    if (!g_on || !g_god || cpu.r[5].w[0] != kLifeVar) return false;
    {
        std::lock_guard lock(g_mutex);
        if (g_calling) return false;  // asked for in F1
    }
    set_reg(cpu, 2, ps2::ld32(cpu.r[4].w[0] + 468 + 4 * kLifeVar));  // the life left: the callers take 0 for dead
    cpu.pc = cpu.r[31].w[0];
    return true;
}

bool level_point(ps2::Cpu &cpu) {
    std::lock_guard lock(g_mutex);
    if (!g_leaving || ps2::ld32(kLoop) != 6) return false;
    ps2::st32(kPauseState, 0);
    ps2::st32(cpu.r[28].w[0] - 0x7C10, 0);  // as after LOAD GAME, but straight to the level, without the map
    ps2::st32(kLevel, static_cast<std::uint32_t>(g_next_level));
    ps2::st32(kLoop, 4);
    ps2::st32(kState, 0);
    g_next_level = -1;
    g_leaving = false;
    return true;
}

Panel panel(const std::string &active) {
    Panel out;
    const auto sections = g_sections.load(std::memory_order_relaxed);
    const bool pending = waiting();
    const auto moment = actions::moment();
    auto world = world_changes();
    if (const auto made = spawn_changes(); !made.empty()) world += (world.empty() ? "" : ", ") + made;
    const auto seen = scene();
    std::lock_guard lock(g_mutex);
    const auto &s = g_now;
    if (sections & kSpeed && !g_frames.empty()) {
        out.ms.assign(g_frames.begin(), g_frames.end());
        out.target = ps2::g_options.pal ? 20.0f : 1001.0f / 60.0f;
        const auto from = out.ms.end() - std::min<std::ptrdiff_t>(60, std::ssize(out.ms));
        float sum = 0;
        for (auto i = from; i != out.ms.end(); ++i) sum += *i;
        const float mean = sum / static_cast<float>(out.ms.end() - from);
        out.lines.push_back(text("%.1f FPS   %.1f ms   ", 1000.0f / mean, mean) + tr("pior") + text(" %.1f ms", *std::max_element(out.ms.begin(), out.ms.end())));
        if (!g_load.empty()) out.lines.push_back(g_load);
    }
    if (sections & kGame) {
        if (s.level >= 0 && s.level < kLevels) out.lines.push_back(std::string(tr("Fase")) + " " + std::to_string(s.level + 1) + ": " + level_name(s.level));
        if (s.player) {
            out.lines.push_back(std::string(tr("Posição")) + "  " + place_text(s.place));
            out.lines.push_back("Checkpoint  " + place_text(s.checkpoint));
            out.lines.push_back(std::string(tr("Vida")) + text(" %d  ", s.items[life]) + tr("Armadura") + text(" %d  ", s.armour) + tr("Escudo") + text(" %d", s.shield));
            out.lines.push_back(std::string(tr("Arma")) + "  " + weapon_name(s.weapon));
        }
    }
    if (sections & kSystem) {
        out.lines.insert(out.lines.end(), g_system.begin(), g_system.end());
        out.lines.push_back(std::string(tr("Objetos")) + text(" %u / 384", s.player ? ps2::ld32(kMain + 0x137E0 + 20600) : 0u));
        const auto player = ps2::ld32(kPlayer), animation = s.player && ram_pointer(player) ? ps2::ld32(player + 596) : 0;
        if (ram_pointer(animation)) out.lines.push_back(std::string(tr("Animação")) + text("  %08X", ps2::ld32(animation)));
    }
    if (g_show & kShowEnemies) out.lines.push_back(std::string(tr("Inimigos")) + ": " + std::to_string(seen.awake) + " " + tr("acordados") + ", " + std::to_string(seen.asleep) + " " + tr("dormindo"));
    if (sections & kInput) {
        using actions::Moment;
        const char *who = moment == Moment::play ? tr("jogo") : moment == Moment::gun ? tr("metralhadora") : moment == Moment::talk ? tr("conversa")
                          : moment == Moment::scene ? tr("cena") : tr("menu do jogo");
        const char *action = action_name(s.action);
        out.lines.push_back(std::string(tr("Comandos para")) + ": " + who + (s.player ? "   " + std::string(tr("Ação")) + ": " + (action ? std::string(action) : std::to_string(s.action)) : ""));
        out.lines.push_back(std::string(tr("Botões")) + ": " + (g_pad.held.empty() ? "-" : g_pad.held));
        const auto stick = [&](const char *name, int a) {
            const auto sent = [&](int i) { return static_cast<float>(g_pad.sent[i] - 128) / (g_pad.sent[i] > 128 ? 127.0f : 128.0f); };
            out.lines.push_back(std::string(name) + text("  %+.2f %+.2f  >  %+.2f %+.2f", static_cast<float>(g_pad.raw[a]) / 32768.0f, static_cast<float>(g_pad.raw[a + 1]) / 32768.0f, sent(a), sent(a + 1)));
        };
        stick(tr("Analógico E"), 0);
        stick(tr("Analógico D"), 2);
        out.lines.push_back((g_pad.device.empty() ? std::string(tr("Teclado e mouse")) : g_pad.device) + "   " + tr("Zona morta") + text(" %d%%", g_pad.deadzone));
    }
    std::string changes = active;
    if (!world.empty()) changes = world + (changes.empty() ? "" : ", " + changes);
    if (g_god) changes = tr("Invencível") + (changes.empty() ? "" : ", " + changes);
    if (!changes.empty()) {  // broken at the commas, not to widen the panel
        std::string line = std::string(tr("Debug ativo")) + ": ";
        for (std::size_t at = 0; at < changes.size();) {
            const auto comma = std::min(changes.find(", ", at), changes.size() - 1);
            const auto part = changes.substr(at, comma + 1 - at);
            if (line.size() + part.size() > 48) out.lines.push_back("!" + line), line = "  ";
            line += part + " ";
            at = comma + 2;
        }
        out.lines.push_back("!" + line);
    }
    if (pending) out.lines.push_back(std::string("!") + tr("Esperando o jogo sair da pausa"));
    return out;
}

std::string report(const std::string &settings) {
    if (!g_on) return {};
    std::string out = "==== Debug Menu ====\n";
    for (const auto &made : created()) out += "criado: " + made + "\n";
    for (const auto &line : panel(settings).lines) out += line + "\n";
    std::lock_guard lock(g_mutex);
    out += "\nÚltimos eventos:\n";
    for (const auto &event : g_events) out += event.text + "\n";
    return out + "====================\n\n";
}

}  // namespace maximo::debug
