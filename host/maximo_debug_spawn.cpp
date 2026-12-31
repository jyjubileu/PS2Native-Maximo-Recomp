// The Debug Menu's tab "Create": enemies and people made by the game's own EntityManager::Spawn, as its EnemyGenerator does, and the
// player's appearance, by its own Player::SetMaximo. What each kind needs comes from the levels' EIF files: a world keeps in memory only
// its own models and code, so a kind exists in the levels whose resource pack has it.
#include "maximo_debug.hpp"
#include "maximo_models.hpp"
#include "maximo_random.hpp"
#include "maximo_skin.hpp"
#include "maximo_sword.hpp"

#include "f1_text.hpp"

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <utility>

namespace maximo::debug {
namespace {

using f1text::tr;

// SLES_517.59 PAL
constexpr std::uint32_t kEntities = 0x00326F50, kAll = kEntities + 20600, kSpawnEntity = 0x0014AE50, kSetState = 0x00150690, kSetMaximo = 0x00161FA0, kPlayer = 0x0032BFAC;
constexpr std::uint32_t kIdAt = 4, kTypeAt = 8, kClassAt = 16, kStateAt = 32, kSpawnAt = 400, kTurnAt = 416, kValuesAt = 432, kForm = 553, kNode = 60;
constexpr std::uint32_t kMost = 340;  // the game's list holds 384

// Levels, by their number in the game: the ones that load each resource pack. The ship (F_BOSS.PAK) has the first two Reapers and nobody else of the forest.
constexpr unsigned kVillage = 0x7, kForest = 0x70, kShip = 0x100, kCrystal = 0xE00, kVault = 0x2000, kSea = 0x1C000, kSoul = 0x60000, kUsual = kVillage | kForest | kCrystal | kVault | kSea | kSoul;

// The values the level's editor gives to each kind, in the order of its EIF record (all of them words).
enum : std::uint32_t { V = 0xFFFF0001, NotV, Ball, Here, kNone = 0xFFFFFFFF };  // the variant, 1 - the variant, the sphere it watches (4 words), its place (4 words)
constexpr std::uint32_t f(float v) { return std::bit_cast<std::uint32_t>(v); }

struct Variant { std::uint32_t value; unsigned levels; };
struct Kind {
    int type;
    const char *name;  // the game's own, from the EIF files: the same in every language
    Group group;
    std::vector<Variant> variants;
    std::vector<std::uint32_t> values;
    const char *missing = nullptr;  // why it cannot be created
};
const std::vector<Kind> &kinds() {
    static const char *const kArena = "Chefe: precisa da arena e dos eventos da própria fase.", *const kScenery = "Preso a uma animação do cenário da fase.";
    static const std::vector<Kind> list = {
        {23, "Clockwork Reaper", Group::enemy, {{0, kUsual | kShip}, {1, kUsual | kShip}, {2, kUsual & ~(kVillage | kForest)}}, {V, 0, Ball, Ball, 0, 0, 0, Here, 0, f(0.1f), 0, 0, 0}},
        {34, "Clockwork Puncher", Group::enemy, {{0, kVillage | kCrystal | kVault | kSea | kSoul}}, {0, 0, Ball, Ball, 0, 0, 0, Here, 0, f(0.1f)}},
        {55, "Clockwork Stinger", Group::enemy, {{0, kVillage | kForest | kVault | kSoul}, {1, kVillage | kForest | kSoul}}, {V, 0, Ball, Ball, 0, 0, 0, Here, 0, f(0.1f)}},
        {54, "Clockwork Stalker", Group::enemy, {{0, kForest}}, {0, 0, Ball, Ball, 0, 0, 0, Here, 0, f(0.1f)}},
        {43, "Clockwork Flyer", Group::enemy, {{0, kCrystal | kVault | kSea | kSoul}, {2, kCrystal}}, {V, 0, 0, Ball, Ball, 0, 0, 0, Here, 0, f(0.1f), kNone}},
        {107, "Clockwork Soulsucker", Group::enemy, {{0, kSea | kSoul}, {1, kSea | kSoul}}, {V, 0, Ball, Ball, 0, 0, 0, Here, 0}},
        {114, "Clockwork Maximo", Group::enemy, {{0, kSoul}, {1, kSoul}}, {0, 0, Ball, Ball, 0, 0, 0, V, NotV}},
        {83, "Highwayman", Group::enemy, {{0, kForest}}, {Ball, Ball, 0, 0, 3, 10}},
        {84, "Pumpkin Head", Group::enemy, {{0, kForest}, {1, kForest}}, {0, 0, Ball, Ball, 0, V}},
        {42, "Rabite", Group::enemy, {{1, kVillage | kForest}, {0, kVillage | kForest}}, {Ball, Ball, 0, 0, V, kNone}},
        {36, "Raven", Group::enemy, {{0, kVillage | kForest}, {2, kSea}}, {Ball, V}},
        {74, "Bore Beetle", Group::enemy, {{0, kCrystal}}, {0, 0, Ball, Ball, 0, 0}},
        {56, "Sulfur Monster", Group::enemy, {{0, kCrystal}}, {Ball, Ball, 0}},
        {115, "Triton", Group::enemy, {{0, kSea}}, {0, 0, Ball, Ball, 0, 0, 0, 0}},
        {108, "Gun Turret", Group::enemy, {{0, kSoul}}, {100, 1, f(80.0f), Ball}},
        {14, "Spitter", Group::enemy, {{0, kForest}, {1, kSea}, {2, kCrystal}, {3, kSea}}, {Ball, V, f(1.0f), 3, f(3.0f), 0, 0, f(-0.7f), f(0.1f), kNone, 0, kNone}},
        {28, "Magic Eye", Group::enemy, {{0, 0}}, {}, kScenery},
        {15, "Zin Shell", Group::enemy, {{0, 0}}, {}, kScenery},
        {47, "House Crasher", Group::boss, {{0, 0}}, {}, kArena},
        {92, "Cyclocks", Group::boss, {{0, 0}}, {}, kArena},
        {27, "Baron", Group::boss, {{0, 0}}, {}, kArena},
        {119, "Sea Serpent", Group::boss, {{0, 0}}, {}, kArena},
        {117, "Bane", Group::boss, {{0, 0}}, {}, kArena},
        {122, "Achille", Group::boss, {{0, 0}}, {}, kArena},
        {7, "Innocent", Group::person, {{0, kVillage}, {1, kVillage}, {2, kVillage}, {3, kCrystal}, {4, kCrystal}, {5, kForest}, {6, kForest}, {7, kForest}, {8, kSea}, {9, kSea}}, {V, 0, 4, kNone, Ball, Ball, 0, 0, 0, 0, 0, 0, kNone, 0, 0, 0, 0, 0, 0, 0, 0}},
        {31, "Peddler", Group::person, {{0, kUsual & ~kVault}, {1, kUsual & ~kVault}}, {5, 11, 9, 0, 0, V, 0, 4, kNone, Ball, Ball, 0, 0, 0, 0, kNone, 0, 18, 18, 1}},
        // One class for four people; the last two have no name in the EIF files, only in the game's code.
        {72, "Tinker", Group::person, {{0, kSoul}}, {V, 0, 4, kNone, Ball, Ball, 0, 0, 0, 0, 0, 0, 0, 0, kNone, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}},
        {72, "Baron (Vault)", Group::person, {{1, kVault}}, {V, 0, 4, kNone, Ball, Ball, 0, 0, 0, 0, 0, 0, 0, 0, kNone, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}},
        {72, "Manda", Group::person, {{2, kCrystal}}, {V, 0, 4, kNone, Ball, Ball, 0, 0, 0, 0, 0, 0, 0, 0, kNone, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}},
        {72, "Baron Guard", Group::person, {{3, kCrystal}}, {V, 0, 4, kNone, Ball, Ball, 0, 0, 0, 0, 0, 0, 0, 0, kNone, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}},
    };
    return list;
}
const Kind *kind_of(int type) {
    for (const auto &k : kinds())
        if (k.type == type) return &k;
    return nullptr;
}

std::mutex g_mutex;  // everything below
struct Order { int kind = 0, variant = 0, left = 0, total = 0; Where where = Where::ahead; bool faces = true, parked = false; } g_order;
struct Made { std::uint32_t entity, id; int kind, variant; std::uint64_t born; bool parked, leaving = false; };
std::vector<Made> g_made;
std::atomic<int> g_parked{0};
int g_stage = 0;  // of the call that player_point is making
std::uint32_t g_new = 0, g_loads = 0;
int g_level = -1, g_natural = -1, g_wanted_form = -1;
std::atomic<int> g_skin{-1};

bool pointer(std::uint32_t at) { return at >= 0x00100000 && at < ps2::kRamSize - 1024 && !(at & 3); }
float f32(std::uint32_t at) { return std::bit_cast<float>(ps2::ld32(at)); }
void put(std::uint32_t at, const std::array<float, 3> &v, float w) {
    for (std::uint32_t i = 0; i < 3; ++i) ps2::st32(at + 4 * i, f(v[i]));
    ps2::st32(at + 12, f(w));
}

bool alive(const Made &m) {
    const auto list = ps2::ld32(kAll + 8);
    if (!pointer(list)) return false;
    for (std::uint32_t i = 0, n = std::min(ps2::ld32(kAll), 384u); i < n; ++i)
        if (ps2::ld32(list + 4 * i) == m.entity) return ps2::ld32(m.entity + kIdAt) == m.id && static_cast<int>(ps2::ld32(m.entity + kTypeAt)) == kinds()[m.kind].type;
    return false;
}

std::string named(int kind, int variant) {
    const auto &k = kinds()[kind];
    return std::string(k.name) + (k.variants.size() > 1 ? " " + std::to_string(variant + 1) : "");
}

// Fills the record of the kind's values, and puts the new entity in its place.
void place(std::uint32_t entity, std::uint32_t record, const Snapshot &s) {
    const float turn = s.facing, spread = 3.0f * static_cast<float>((g_order.total - g_order.left + 1) / 2) * ((g_order.total - g_order.left) & 1 ? 1.0f : -1.0f);
    std::array<float, 3> at = s.place;
    if (g_order.where == Where::kept) at = kept_place();
    if (g_order.where == Where::camera) at = camera_place();
    const float ahead = g_order.where == Where::ahead ? 8.0f : 0.0f;
    at[0] += std::sin(turn) * ahead + std::cos(turn) * spread;
    at[2] += std::cos(turn) * ahead - std::sin(turn) * spread;
    at[1] += 0.5f;
    std::uint32_t word = record;
    const auto add = [&](std::uint32_t v) { ps2::st32(std::exchange(word, word + 4), v); };
    for (const auto v : kinds()[g_order.kind].values) {
        if (v == V) add(kinds()[g_order.kind].variants[g_order.variant].value);
        else if (v == NotV) add(1 - kinds()[g_order.kind].variants[g_order.variant].value);
        else if (v == Ball || v == Here) put(word, at, v == Ball ? 60.0f : 1.0f), word += 16;
        else add(v);
    }
    while (word < record + kRecord) add(0);
    put(entity + kSpawnAt, at, 1);
    put(entity + kTurnAt, {0, g_order.faces ? turn + 3.14159265f : turn, 0}, 0);
}

// Is it in the level? A drawn level (Mods, "Inimigos aleatórios") has other enemies than its own list says.
bool in_level(const Kind &k, int variant, int level) {
    if (k.missing || level < 0) return false;
    const bool usual = k.variants[variant].levels & (1u << level);
    const int drawn = maximo::random::entity_here(k.type);
    return drawn < 0 ? usual : drawn && (usual || variant == 0);
}

}  // namespace

int kind_count() { return static_cast<int>(kinds().size()); }
KindView kind_view(int kind, int variant) {
    const auto &k = kinds()[kind];
    KindView out{k.name, k.type, k.group, static_cast<int>(k.variants.size()), false, ""};
    const int level = now().level;
    const unsigned levels = k.variants[variant].levels;
    out.here = in_level(k, variant, level);
    if (k.missing) out.why = tr(k.missing);
    else if (!out.here && maximo::random::entity_here(k.type) == 0) out.why = tr("Ficou fora do sorteio desta fase.");
    else if (!out.here) {
        out.why = std::string(tr("Modelo e código só nas fases")) + ":";
        for (int i = 0; i < kLevels; ++i)
            if (levels & (1u << i)) out.why += " " + std::to_string(i + 1);
    }
    return out;
}

void create(int kind, int variant, int count, Where where, bool faces, bool parked) {
    std::lock_guard lock(g_mutex);
    if (!g_order.left) g_order = {kind, variant, count, count, where, faces, parked};
}
bool creating() {
    std::lock_guard lock(g_mutex);
    return g_order.left > 0 || g_wanted_form >= 0 || std::any_of(g_made.begin(), g_made.end(), [](const Made &m) { return m.leaving; });
}
std::vector<std::string> created() {
    std::lock_guard lock(g_mutex);
    std::vector<std::string> out;
    for (const auto &m : g_made) out.push_back(named(m.kind, m.variant) + " #" + std::to_string(m.id));
    return out;
}
void remove_created(int which) {
    std::lock_guard lock(g_mutex);
    for (int i = 0; i < std::ssize(g_made); ++i)
        if (which < 0 || which == i) g_made[i].leaving = true;
}

int skin() { return g_skin; }
void set_skin(int form) {
    const auto player = ps2::ld32(kPlayer);
    if (!now().player || !pointer(player)) return;
    std::lock_guard lock(g_mutex);
    const int worn = ps2::ld8(player + kForm);
    if (g_skin < 0 && worn < kSkins) g_natural = worn;
    g_skin = form;
    if (worn < kSkins) g_wanted_form = form >= 0 ? form : g_natural;  // else the transformation ends in it
}
void skin_point(ps2::Cpu &cpu) {  // entry of Player::SetMaximo: a change of armour keeps the chosen appearance
    const auto form = cpu.r[5].w[0] & 0xFF;
    if (!g_on || form >= static_cast<unsigned>(kSkins)) return;
    std::lock_guard lock(g_mutex);
    if (g_stage != 3) g_natural = static_cast<int>(form);
    if (g_skin >= 0) cpu.r[5].d[0] = static_cast<std::uint64_t>(g_skin.load());
}

bool spawn_call(Call &call, std::uint32_t result, std::uint32_t record, const Snapshot &s, bool first) {
    std::lock_guard lock(g_mutex);
    if (first) g_stage = 0;
    if (g_stage == 5) models::called(result);
    if (g_stage == 6) skin::called(result);
    if (g_stage == 7 && sword::called(result, call)) return true;
    if (g_stage == 1) {
        if (!pointer(result)) {
            note(std::string("criar: o jogo não fez ") + kinds()[g_order.kind].name, Topic::error);
            g_order.left = 0, g_stage = 0;
            return false;
        }
        g_new = result;
        place(result, record, s);
        g_stage = 2;
        call = {ps2::ld32(ps2::ld32(result) + 28), record, 0, 0, result};
        return true;
    }
    if (g_stage == 2) {
        for (const auto at : {27u, 28u, 29u}) ps2::st8(g_new + at, 0);  // awake, and not put to sleep by the distance
        g_made.push_back({g_new, ps2::ld32(g_new + kIdAt), g_order.kind, g_order.variant, ps2::frames_run(), g_order.parked});
        char where[64];
        std::snprintf(where, sizeof where, " em %.1f  %.1f  %.1f", f32(g_new + kSpawnAt), f32(g_new + kSpawnAt + 4), f32(g_new + kSpawnAt + 8));
        note("criou " + named(g_order.kind, g_order.variant) + " (tipo " + std::to_string(kinds()[g_order.kind].type) + ", id " + std::to_string(g_made.back().id) + ")" + where, Topic::created);
        --g_order.left;
    }
    g_stage = 0;
    if (g_wanted_form >= 0) {
        g_stage = 3;
        call = {kSetMaximo, static_cast<std::uint32_t>(std::exchange(g_wanted_form, -1)), 1, 0, 0};
        return true;
    }
    for (auto &m : g_made) {
        if (!std::exchange(m.leaving, false)) continue;
        if (!alive(m)) continue;
        m.parked = false;
        g_stage = 4;
        call = {kSetState, static_cast<std::uint32_t>(-2), 0, 0, m.entity};  // its last turn: the game takes it out of its lists after it
        note("removeu " + named(m.kind, m.variant) + " id " + std::to_string(m.id), Topic::created);
        return true;
    }
    if (g_order.left <= 0) {
        if (g_on && models::call(call, record, s)) return g_stage = 5, true;
        if (skin::call(call, record, s)) return g_stage = 6, true;
        return sword::call(call, s) ? g_stage = 7, true : false;
    }
    const auto &k = kinds()[g_order.kind];
    if (!in_level(k, g_order.variant, s.level) || ps2::ld32(kAll) >= kMost) {
        note(std::string("criar: ") + k.name + (ps2::ld32(kAll) >= kMost ? ", a lista do jogo está cheia" : ", não existe nesta fase"), Topic::error);
        g_order.left = 0;
        return false;
    }
    g_stage = 1;
    call = {kSpawnEntity, static_cast<std::uint32_t>(k.type), 0, 0, kEntities};
    return true;
}

void spawn_frame(const Snapshot &s) {
    // For tests without a window: PS2_TEST_LEVEL=<number from 0>[,...] goes there; PS2_TEST_SPAWN=<type>:<variant>[,...] or "all", what the level has: one after the other.
    static const auto level = ps2::os::env("PS2_TEST_LEVEL"), text = ps2::os::env("PS2_TEST_SPAWN");
    static const char *next = level.c_str();
    static std::uint32_t since = 0;  // more levels after commas: each of them after 900 frames of the one before
    if (!s.running) since = 0;
    else if (*next && (next == level.c_str() || ++since > 900)) {
        char *end = nullptr;
        go_to_level(static_cast<int>(std::strtol(next, &end, 10)));
        next = *end == ',' ? end + 1 : "", since = 0;
    }
    static std::vector<std::pair<int, int>> test = [] {
        std::vector<std::pair<int, int>> list;
        if (text == "all") return list;
        for (const char *at = text.c_str(); *at;) {
            char *end = nullptr;
            const int type = static_cast<int>(std::strtol(at, &end, 10)), variant = *end == ':' ? static_cast<int>(std::strtol(end + 1, &end, 10)) : 0;
            for (int i = 0; i < kind_count(); ++i)
                if (kinds()[i].type == type && (type != 72 || kinds()[i].variants[0].value == static_cast<std::uint32_t>(variant))) list.emplace_back(i, std::clamp(variant, 0, static_cast<int>(kinds()[i].variants.size()) - 1));
            at = *end == ',' ? end + 1 : "";
        }
        return list;
    }();
    static std::size_t tested = 0;
    if (text == "all" && test.empty() && s.running && (level.empty() || s.level == std::atoi(level.c_str())))
        for (int i = 0; i < kind_count(); ++i)
            for (int v = 0; v < std::ssize(kinds()[i].variants); ++v)
                if (!kinds()[i].missing && kinds()[i].variants[v].levels & (1u << s.level)) test.emplace_back(i, v);
    if (tested < test.size() && s.running && ps2::frames_run() % 120 == 0) remove_created(-1), create(test[tested].first, test[tested].second, 1, Where::ahead, true, false), ++tested;

    std::lock_guard lock(g_mutex);
    const auto loads = ps2::state_loads();
    if (loads != std::exchange(g_loads, loads) || s.level != std::exchange(g_level, s.level)) g_made.clear(), g_order.left = 0, g_wanted_form = -1;
    if (s.player) std::erase_if(g_made, [](const Made &m) { return !alive(m); });
    g_parked = static_cast<int>(std::count_if(g_made.begin(), g_made.end(), [](const Made &m) { return m.parked; }));
}
bool parked(std::uint32_t entity) {
    if (!g_parked) return false;
    std::lock_guard lock(g_mutex);
    return std::any_of(g_made.begin(), g_made.end(), [&](const Made &m) { return m.entity == entity && m.parked && ps2::frames_run() > m.born + 90; });  // after its arrival
}
void reset_spawn() {
    if (g_skin >= 0) set_skin(-1);
    std::lock_guard lock(g_mutex);
    g_order.left = 0;
    for (auto &m : g_made) m.leaving = true;
}

std::string spawn_changes() {
    std::string out;
    if (g_skin >= 0) out = std::string(tr("Aparência")) + " " + std::to_string(g_skin + 1);
    std::lock_guard lock(g_mutex);
    if (!g_made.empty()) out += (out.empty() ? "" : ", ") + std::string(tr("Criados")) + " " + std::to_string(g_made.size());
    return out;
}

bool reach_of(std::uint32_t entity, std::array<std::array<float, 4>, 2> &balls) {
    const auto *k = kind_of(static_cast<int>(ps2::ld32(entity + kTypeAt)));
    if (!k) return false;
    int found = 0;
    std::uint32_t at = entity + kValuesAt;
    for (const auto v : k->values) {
        if (v == Ball && found < 2) {
            for (std::uint32_t i = 0; i < 4; ++i) balls[found][i] = f32(at + 4 * i);
            ++found;
        }
        at += v == Ball || v == Here ? 16 : 4;
    }
    if (found == 1) balls[1] = balls[0];
    return found > 0;
}

}  // namespace maximo::debug
