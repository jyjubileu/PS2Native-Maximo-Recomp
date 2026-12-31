// The game reads its resource pack and its list of entities as always; what it reads is put together here, in memory, from the
// player's own disc.
#include "maximo_camera.hpp"
#include "maximo_random.hpp"
#include "maximo_models.hpp"
#include "maximo_skin.hpp"
#include "maximo_sword.hpp"

#include "ps2/cpu.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "../runtime/src/iop/iop.hpp"
#include "../runtime/src/iop/spu2.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace maximo::random {
namespace {
constexpr std::uint32_t kNowhere = 0xFFFFFFFF;
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t kPackFile = 0x004FCCC0, kSector = 0x10000, kAt = 0x10038;  // gPFile: the file's first sector and the place of the next byte
constexpr std::uint32_t kPackName = 0x0032C0C4, kDrawn = kPackName + 1, kModelsLoaded = 0x0032C07C;        // the pack in memory (its byte 1 is 1 behind an empty name: the level was drawn); its models: how many, and at +8 their numbers
constexpr std::size_t kPoolBytes = 6'380'000;  // of a pack, at most
constexpr std::size_t kMostBytes = 6'100'000;  // of a pack: it takes about 1.15 times that of a pool of 7,340,032

struct Span { std::uint32_t from, to; };
struct Record { std::uint32_t id; Span span; };
struct Fix { std::uint32_t at, texture; };
struct File { std::uint32_t sector, size; };
struct Pack { const char *name; std::uint32_t sector, size, textures_at, textures_end, models_at, motions_at; std::vector<Span> textures; std::vector<Record> models, motions; std::vector<File> levels; };
struct Type { int entity; const char *name; int source; std::vector<std::uint32_t> models, motions; };
struct Skin { int pack, type; std::vector<std::uint32_t> textures; };
struct Scene { int pack; std::vector<std::uint32_t> models; };
struct Bank { std::uint32_t sector, size; };
struct Model { int source; std::uint32_t id; std::vector<Fix> fixes; };
struct Code {
    std::uint32_t sector, size, zeros, at;
    std::vector<std::uint32_t> calls;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> halves;
    std::vector<std::uint32_t> words;
    struct Table { std::uint32_t high, low, at; };
    std::vector<Table> tables;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> changes;  // instructions of ours in the place of the file's
};
#include "maximo_random.inc"
// The files that the tables here and in maximo_models.cpp name by their first sector on the original disc: a translated disc has them elsewhere.
constexpr struct { std::uint32_t sector, size; const char *name; } kFiles[] = {
    {31651, 8401812, "RESOURCE/GLOBAL.PAK"}, {80756, 39552, "OVERLAY/CRYSTALR.BIN"}, {80794, 74240, "OVERLAY/FORESTR.BIN"}, {80776, 35584, "OVERLAY/DEADSEAR.BIN"}, {80727, 58880, "OVERLAY/BATTLER.BIN"}, {80839, 27008, "OVERLAY/VILLAGER.BIN"}, {111520, 1670864, "SOUND/ENGLISH/BATTLE.BD"}, {112336, 1170960, "SOUND/ENGLISH/CBOSS.BD"}, {37483, 1133776, "SOUND/ENGLISH/VBOSS.BD"}, {114554, 1388608, "SOUND/ENGLISH/FBOSS.BD"},
    {38037, 1616272, "SOUND/ENGLISH/VILLAGE.BD"}, {39264, 185172, "VILLAGE/VILLAGE2.EIF"}, {41085, 260488, "VILLAGE/VILLAGE3.EIF"}, {42870, 107220, "VILLAGE/VILLAGE4.EIF"},
    {44852, 20932, "VILLAGE/V_BOSS.EIF"}, {48558, 256524, "CRYSTAL/CRYSTAL1.EIF"}, {50254, 207812, "CRYSTAL/CRYSTAL2.EIF"}, {52009, 278468, "CRYSTAL/CRYSTAL3.EIF"},
    {55032, 81372, "CRYSTAL/CRYSTAL5.EIF"}, {56580, 247736, "DEADSEA/DEADSEA1.EIF"}, {58223, 302264, "DEADSEA/DEADSEA2.EIF"}, {60131, 254480, "FOREST/FOREST1.EIF"},
    {61823, 263924, "FOREST/FOREST2.EIF"}, {63770, 252316, "FOREST/FOREST3.EIF"}, {66080, 23596, "FOREST/FOREST5.EIF"}, {80853, 6169884, "RESOURCE/BATTLE.PAK"},
    {83866, 4974668, "RESOURCE/CRYSTAL.PAK"}, {86296, 3026348, "RESOURCE/CRYSTAL5.PAK"}, {87774, 2809224, "RESOURCE/C_BOSS.PAK"}, {89146, 5933112, "RESOURCE/DEADSEA.PAK"},
    {92044, 5138896, "RESOURCE/FOREST.PAK"}, {94554, 5167188, "RESOURCE/F_BOSS.PAK"}, {97078, 5489492, "RESOURCE/SOUL.PAK"}, {99759, 4863372, "RESOURCE/VILLAGE.PAK"},
    {102134, 2676264, "RESOURCE/V_BOSS.PAK"}, {103441, 1679040, "SOUND/ENGLISH/SOUL1.BD"}, {104261, 1685056, "SOUND/ENGLISH/SOUL2.BD"}, {105294, 296612, "SOUL/SOUL1.EIF"},
    {108160, 249208, "SOUL/SOUL2.EIF"}, {112908, 1683792, "SOUND/ENGLISH/CRYSTAL.BD"}, {113731, 1685312, "SOUND/ENGLISH/DEADSEA.BD"}, {115233, 1687440, "SOUND/ENGLISH/FOREST.BD"}, {110798, 1476656, "SOUND/ENGLISH/ACHILLE.BD"}};
constexpr int kEnemies = 13, kBoss = 13, kBaron = 14, kCrusher = 15, kCyclocks = 16, kBane = 17, kAll = 18;  // from kBoss on: the bosses, one of them now and then and once in a level: Achille, made small, and the Baron, who is not much taller than Maximo
constexpr float kBossSize = 0.84f, kCrusherSize = 0.43f, kCyclocksSize = 0.42f;  // as tall as a Clockwork Puncher: Achille in his armour, the serpent without its house
constexpr float kBaneSize = 0.86f / 1.2f;  // as tall as one too: his own code has the first number, in the place of its 1.2

// What the level's editor gives each enemy, in the order of its record.
enum Field { kType, kDifficulty, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers, kVelocity, kKey, kZero, kNoGroup, kHammer, kShield, kSkip, kHidden, kGold, kChance, kPath, kFields };  // kHidden: it comes out of the water or the sulphur
const std::vector<Field> kShapes[kAll] = {
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers, kVelocity, kKey, kZero, kZero},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers, kVelocity},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers, kVelocity},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers, kVelocity},
    {kType, kDifficulty, kZero, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers, kVelocity, kNoGroup},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kContainer, kShell, kTriggers},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kKey, kHammer, kShield},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken},
    {kUse, kAttack, kWave, kWoken, kGold, kChance},
    {kType, kDifficulty, kUse, kAttack, kZero, kHammer},
    {kUse, kAttack, kHidden},
    {kType, kDifficulty, kUse, kAttack, kWave, kWoken, kHidden, kKey},
    {kUse, kAttack, kWave, kWoken, kHammer, kNoGroup},
    {kPath, kAttack}, {}, {}, {}, {}};  // kHammer: here, which of its two kinds

// The enemies of one world only, as the levels have them. The first ones are types too, their code brought along; the last two need a place of their own.
struct Local { int entity; const char *name; std::vector<Field> shape; bool high = false; int one_in = 1; };  // high: it flies or sits somewhere; one_in: of a swarm, the others become plain Reapers
const Local kLocals[] = {
    {42, "Rabite", {kUse, kAttack, kWave, kWoken, kSkip, kSkip}},
    {83, "Highwayman", {kUse, kAttack, kWave, kWoken, kSkip, kSkip}},
    {84, "Pumpkin Head", {kSkip, kDifficulty, kUse, kAttack, kSkip, kSkip}},
    {74, "Bore Beetle", {kSkip, kDifficulty, kUse, kAttack, kWave, kWoken}, false, 3},
    {56, "Sulfur Monster", {kUse, kAttack, kHidden}},
    {115, "Triton", {kSkip, kDifficulty, kUse, kAttack, kWave, kWoken, kHidden, kKey}},
    {36, "Raven", {kUse, kSkip}, true},
    {14, "Spitter", {kUse, kSkip, kSkip, kSkip, kSkip, kSkip, kSkip, kSkip, kWoken, kSkip}, true}};
constexpr int kFlyer = 4;
constexpr float kDrop = 12.0f;  // the ground must be this near below the place of one that flies or sits somewhere

// The ways of appearing (standing, out of a shell, out of the scenery...) that the game's own levels give each type, one bit each: with any other the game stops.
constexpr unsigned kWays[kAll] = {0xF7, 0x97, 0x17, 0x07, 0xB3, 0x93, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
// The kind of value of each field, as the game's own lists have it (EntityManager stops at a wrong one).
std::uint32_t kind_of(int t, Field field) {
    switch (field) {
    case kUse: case kAttack: case kShell: return 11;
    case kWoken: case kZero: case kHammer: case kShield: case kHidden: return 1;
    case kDifficulty: return t == 2 || t == 3 || t == 5 || t == 9 ? 4 : 5;
    case kTriggers: return t == 2 ? 5 : 4;
    case kNoGroup: return 4;
    case kPath: return 14;
    case kVelocity: return 6;
    default: return 5;
    }
}
std::uint32_t value_for(int t, Field field, const std::uint32_t (&words)[kFields], bool same_type, bool hammer) {
    const auto v = words[field];
    switch (field) {
    case kType: return same_type ? v : 0;
    case kDifficulty: return v > 1 ? 0 : v;
    case kWoken: return (v & 0xFF) != 0;
    case kZero: return same_type ? (v & 0xFF) != 0 : 0;
    case kContainer: return v < 32 && kWays[t] >> v & 1 ? v : 0;
    case kNoGroup: return 0xFFFFFFFF;
    case kHammer: return hammer;
    case kHidden: case kPath: return 0;
    case kGold: return 3;
    case kChance: return 10;
    case kShield: return !hammer;
    case kVelocity: return v ? v : 0x3DCCCCCD;
    default: return v;
    }
}

std::uint32_t word(const Bytes &b, std::size_t at) { std::uint32_t v; std::memcpy(&v, b.data() + at, 4); return v; }
void put(Bytes &b, std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
void add(Bytes &b, std::uint32_t v) { b.resize(b.size() + 4), put(b, b.size() - 4, v); }
void add(Bytes &b, const Bytes &from, Span s) { b.insert(b.end(), from.begin() + s.from, from.begin() + s.to); }
const std::vector<std::pair<std::uint32_t, std::uint32_t>> &places() {  // on the original disc, and on the player's
    static const auto all = [] {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> v;
        for (const auto &f : kFiles) {
            const auto e = ps2::disc::find(std::string("\\PSXDATA\\") + f.name + ";1");
            if (e && e->size == f.size) v.push_back({f.sector, e->sector});  // another size: the places inside it are not the ones of the tables
            else std::fprintf(stderr, "[random] %s is not the original one: left alone\n", f.name);
        }
        return v;
    }();
    return all;
}
std::uint32_t original(std::uint32_t here) {
    for (const auto &[from, at] : places())
        if (at == here) return from;
    return kNowhere;
}
Bytes load(std::uint32_t sector, std::uint32_t size, std::uint32_t magic) {
    Bytes b((size + 2047) / 2048 * 2048);
    if (!ps2::disc::read(on_disc(sector), static_cast<std::uint32_t>(b.size() / 2048), b.data()) || (magic && word(b, 0) != magic)) return {};
    b.resize(size);
    return b;
}
bool has(const std::vector<std::uint32_t> &v, std::uint32_t id) { return std::find(v.begin(), v.end(), id) != v.end(); }
bool has_type(const std::vector<int> &v, int t) { return std::find(v.begin(), v.end(), t) != v.end(); }
const Record *find(const std::vector<Record> &v, std::uint32_t id) {
    const auto at = std::find_if(v.begin(), v.end(), [&](const Record &r) { return r.id == id; });
    return at == v.end() ? nullptr : &*at;
}
std::mt19937 &dice() {
    static const auto seed = ps2::os::env("PS2_TEST_SEED");
    static std::mt19937 d(seed.empty() ? std::random_device{}() : static_cast<unsigned>(std::atoi(seed.c_str())));
    return d;
}
int type_of(std::uint32_t entity) {
    for (int t = 0; t < kEnemies; ++t)
        if (kTypes[t].entity == static_cast<int>(entity)) return t;
    return -1;
}

struct Enemy { std::size_t at, end; int type; bool stays, event = false, high = false; const Local *local = nullptr; std::uint32_t words[kFields] = {}; Span spheres[kFields] = {}; };
// The enemies of a level's list that are of the types that can be swapped. The ones an event of the level asks for, or that carry a key, stay.
std::vector<Enemy> enemies(const Bytes &b) {
    std::vector<Enemy> out;
    std::size_t at = word(b, 16) > 0 ? 36 + 536 : 36;
    for (auto groups = word(b, 12); groups; --groups) {
        auto n = word(b, at);
        at += 4 + 140 + 88 * std::size_t{word(b, at + 4 + 136)};
        for (; n; --n) {
            const auto count = word(b, at + 292);
            Enemy e{at, at + 296 + 56 * std::size_t{count}, type_of(word(b, at + 260)), false};
            for (const auto &l : kLocals)
                if (l.entity == static_cast<int>(word(b, at + 260))) e.local = &l, e.type = -1;
            if (e.type >= 0 || e.local) {
                const auto &shape = e.local ? e.local->shape : kShapes[e.type];
                e.high = e.local ? e.local->high : e.type == kFlyer;
                e.stays = shape.size() != count;
                for (std::size_t i = 0; !e.stays && i < count; ++i) {
                    const auto v = at + 296 + 56 * i;
                    e.words[shape[i]] = word(b, v + 8);
                    e.spheres[shape[i]] = {static_cast<std::uint32_t>(v + 8), static_cast<std::uint32_t>(v + 24)};
                }
                e.stays = e.stays || e.words[kKey] || (e.words[kHidden] & 0xFF);
                e.event = !e.stays && e.words[kTriggers];  // something of the level moves when it dies: it stays, or a reaper, who can do the same, takes its place
                out.push_back(e);
            }
            at = e.end;
        }
    }
    return out;
}

// The places that close until everybody of every wave in them is dead. An enemy without a wave number would not count there.
struct Arena { float x, z, radius; };
std::vector<Arena> arenas(const Bytes &b) {
    std::vector<Arena> out;
    std::size_t at = word(b, 16) > 0 ? 36 + 536 : 36;
    for (auto groups = word(b, 12); groups; --groups) {
        auto n = word(b, at);
        at += 4 + 140 + 88 * std::size_t{word(b, at + 4 + 136)};
        for (; n; --n, at += 296 + 56 * std::size_t{word(b, at + 292)})
            if (word(b, at + 260) == 63 && word(b, at + 292)) {
                Arena a;
                std::memcpy(&a.x, b.data() + at + 268, 4), std::memcpy(&a.z, b.data() + at + 276, 4), std::memcpy(&a.radius, b.data() + at + 304, 4);
                out.push_back(a);
            }
    }
    return out;
}
// Where a small boss can take somebody's place: not where the level waits for that enemy, or for everybody, to die.
bool for_boss(const Enemy &e, const std::vector<Arena> &closed, const Bytes &b) {
    float x, z;
    std::memcpy(&x, b.data() + e.at + 268, 4), std::memcpy(&z, b.data() + e.at + 276, 4);
    return !e.stays && !e.event && !e.high && !e.words[kWave] && std::none_of(closed.begin(), closed.end(), [&](const Arena &a) { return std::hypot(x - a.x, z - a.z) <= a.radius; });
}
bool has_wave(int t) { return std::find(kShapes[t].begin(), kShapes[t].end(), kWave) != kShapes[t].end(); }

// The pack with the figure the player wears, and these types' records added, and without the ones of the types that nobody of the level uses any more.
Bytes make_pack(const Pack &p, const std::vector<int> &in, const std::vector<int> &out_types) {
    const auto own = load(p.sector, p.size, 0xDECAFA);
    if (own.empty()) return {};
    std::vector<std::uint32_t> kept_models, kept_motions;
    for (const int t : in) {
        kept_models.insert(kept_models.end(), kTypes[t].models.begin(), kTypes[t].models.end());
        kept_motions.insert(kept_motions.end(), kTypes[t].motions.begin(), kTypes[t].motions.end());
    }
    std::vector<std::uint32_t> scene;
    for (const auto &s : kScenes)
        if (&kPacks[s.pack] == &p) scene = s.models;
    const auto goes = [&](const Record &r, bool model) {
        const auto id = r.id;
        if (model && has(scene, id)) return false;  // an actor of a scene
        if (r.span.to - r.span.from < 8192 || has(model ? kept_models : kept_motions, id)) return false;
        return std::any_of(out_types.begin(), out_types.end(), [&](int t) { return has(model ? kTypes[t].models : kTypes[t].motions, id); });
    };
    Bytes textures, models, motions;
    std::vector<std::uint32_t> model_ids, motion_ids;
    for (const auto &r : p.models)
        if (!goes(r, true)) model_ids.push_back(r.id), add(models, own, r.span);
    for (const auto &r : p.motions)
        if (!goes(r, false)) motion_ids.push_back(r.id), add(motions, own, r.span);
    auto count = static_cast<std::uint32_t>(p.textures.size());
    std::uint32_t cape = 0, cape_name = 0;  // the number of its texture: the code of the Baron and of Bane asks for it by a name, in a list behind the animations that is empty in the levels
    std::vector<Type> guests;
    for (const int t : in) guests.push_back(kTypes[t]);
    if (const auto wear = skin::source(); wear.pack >= 0) guests.push_back({0, "skin", wear.pack, {wear.model}, {}});
    for (const auto &type : guests) {
        const auto &source = kPacks[type.source];
        if (std::all_of(type.models.begin(), type.models.end(), [&](auto id) { return has(model_ids, id); }) && std::all_of(type.motions.begin(), type.motions.end(), [&](auto id) { return has(motion_ids, id); })) continue;
        const auto other = load(source.sector, source.size, 0xDECAFA);
        if (other.empty()) return {};
        std::vector<std::uint32_t> brought;  // the source's numbers of the textures that came
        for (const auto id : type.models) {
            if (has(model_ids, id)) continue;
            const auto start = models.size();
            model_ids.push_back(id), add(models, other, find(source.models, id)->span);
            for (const auto &m : kModels)
                if (m.source == type.source && m.id == id)
                    for (const auto f : m.fixes) {
                        const auto at = std::find(brought.begin(), brought.end(), f.texture);
                        put(models, start + f.at, count + static_cast<std::uint32_t>(at - brought.begin()));
                        if (at == brought.end()) brought.push_back(f.texture), add(textures, other, source.textures[f.texture]);
                    }
        }
        if (type.entity == 27 || type.entity == 117) {
            const std::uint32_t own_cape = type.entity == 27 ? 21 : 65;
            cape_name = type.entity == 27 ? 115 : 130;
            cape = count + static_cast<std::uint32_t>(brought.size()), brought.push_back(own_cape), add(textures, other, source.textures[own_cape]);
        }
        count += static_cast<std::uint32_t>(brought.size());
        for (const auto id : type.motions)
            if (!has(motion_ids, id)) motion_ids.push_back(id), add(motions, other, find(source.motions, id)->span);
    }
    Bytes b;
    // The others keep their numbers: in the place of a texture that goes, the pack's smallest one.
    const auto smallest = *std::min_element(p.textures.begin(), p.textures.end(), [](Span x, Span y) { return x.to - x.from < y.to - y.from; });
    std::vector<std::uint32_t> gone;
    for (const auto &s : kSkins)
        if (&kPacks[s.pack] == &p && has_type(out_types, s.type) && !has_type(in, s.type) && std::none_of(scene.begin(), scene.end(), [&](auto id) { return has(kTypes[s.type].models, id); })) gone.insert(gone.end(), s.textures.begin(), s.textures.end());
    add(b, own, {0, p.textures.front().from}), put(b, p.textures_at, count);
    for (std::uint32_t i = 0; i < p.textures.size(); ++i) add(b, own, has(gone, i) ? smallest : p.textures[i]);
    b.insert(b.end(), textures.begin(), textures.end());
    add(b, own, {p.textures_end, p.models_at});
    add(b, static_cast<std::uint32_t>(model_ids.size()));
    for (const auto id : model_ids) add(b, id);
    b.insert(b.end(), models.begin(), models.end());
    add(b, own, {p.models.back().span.to, p.motions_at});
    add(b, static_cast<std::uint32_t>(motion_ids.size()));
    for (const auto id : motion_ids) add(b, id);
    b.insert(b.end(), motions.begin(), motions.end());
    auto rest = p.motions.back().span.to;
    if (cape && word(own, rest + 8) == 4 && !word(own, rest + 12)) {
        add(b, own, {rest, rest + 12}), rest += 16;
        for (const auto v : {1u, cape_name, cape}) add(b, v);
    }
    add(b, own, {rest, p.size});
    return b;
}

// The code of the worlds' own enemies, for any other world: copies of the worlds' files in the console's first MiB (0x80000 to 0x100000), which is
// the system's and empty here, with their own addresses moved. A saved state brings them along.
constexpr std::uint32_t kCodeMade = 0x00515B00, kCodeMagic = 0x336F574D;  // linked for, and where the world's own is; "MWo3"
struct Guest { int entity; std::uint32_t size, made; int code; bool changed = false; };  // made: its constructor, where it was linked for; code: of kCodes; changed: its own world too has it from the copy
constexpr Guest kGuests[] = {{74, 592, 0x0051B150, 0}, {56, 624, 0x0051D9E0, 0}, {83, 656, 0x005202D0, 1}, {84, 576, 0x00522E90, 1}, {106, 464, 0x00523270, 1}, {115, 656, 0x0051D030, 2}, {122, 1888, 0x0051A780, 3}, {126, 544, 0x0051B740, 3}, {27, 8768, 0x00517A90, 0, true}, {89, 464, 0x00516220, 0, true}, {47, 1552, 0x0051A160, 4, true}, {52, 480, 0x0051AA90, 4, true}, {60, 480, 0x0051A560, 4, true}, {92, 1344, 0x0051C000, 1, true}, {95, 688, 0x0051D250, 1, true}, {117, 9200, 0x00521C80, 3, true}, {121, 480, 0x005221F0, 3, true}};  // 106: what the Pumpkin Head throws; 126: what Achille throws and carries; 89: the Baron's two weapons; 52: what the House Crusher spits; 60: where the shots of his cannons land; 95: the stones and the ray of the Cyclocks; 121: the shots of Bane and the wave where he strikes the ground
const Guest *guest(int entity) {
    const auto at = std::find_if(std::begin(kGuests), std::end(kGuests), [&](const Guest &g) { return g.entity == entity; });
    return at == std::end(kGuests) ? nullptr : at;
}
bool code_at(std::uint32_t at, const Code &c) {  // the start of the file says whose it is: its sizes
    static std::uint32_t starts[std::size(kCodes)][8];
    auto &start = starts[&c - kCodes];
    if (!start[0])
        if (const auto b = load(c.sector, c.size, kCodeMagic); !b.empty()) std::memcpy(start, b.data(), sizeof start);
    for (std::uint32_t i = 0; i < 8; ++i)
        if (!start[0] || ps2::ld32(at + 4 * i) != start[i]) return false;
    return true;
}
bool bring_code(const Code &c) {
    auto b = load(c.sector, c.size, kCodeMagic);
    if (b.empty()) return false;
    const std::uint32_t by = c.at - kCodeMade;
    for (const auto &[at, to] : c.changes) put(b, at, to);  // a call into the file itself is in the place of another one, and moves with it below
    static const int life = std::atoi(ps2::os::env("PS2_TEST_LIFE").c_str());  // for the tests: of the small boss
    if (life && &c == &kCodes[guest(kTypes[kBoss].entity)->code]) put(b, 0x0051A7D0 - kCodeMade, 0x24060000 | life);
    if (life && &c == &kCodes[guest(kTypes[kBaron].entity)->code]) put(b, 0x0051737C - kCodeMade, 0x24020000 | life);
    if (life && &c == &kCodes[guest(kTypes[kCrusher].entity)->code]) for (const std::uint32_t at : {0x005175D4, 0x00518C24, 0x00518E08}) put(b, at - kCodeMade, 0x24020000 | life);
    if (life && &c == &kCodes[guest(kTypes[kCyclocks].entity)->code]) for (const std::uint32_t at : {0x005176DC, 0x005184C4}) put(b, at - kCodeMade, 0x24030000 | life);
    if (life && &c == &kCodes[guest(kTypes[kBane].entity)->code]) for (const std::uint32_t at : {0x0051E1AC, 0x005214C8, 0x0051C56C}) put(b, at - kCodeMade, 0x24020000 | life), put(b, 0x0051C564 - kCodeMade, 0x28410000 | (life + 1));
    for (const auto at : c.calls) put(b, at, (word(b, at) & 0xFC000000) | ((word(b, at) + (by >> 2)) & 0x03FFFFFF));
    const auto split = [&](std::uint32_t high, std::uint32_t low, std::uint32_t to) {
        put(b, high, (word(b, high) & 0xFFFF0000) | ((to + 0x8000) >> 16)), put(b, low, (word(b, low) & 0xFFFF0000) | (to & 0xFFFF));
    };
    for (const auto &[high, low] : c.halves) split(high, low, (word(b, high) << 16) + static_cast<std::uint32_t>(static_cast<std::int16_t>(word(b, low))) + by);
    for (const auto at : c.words) put(b, at, word(b, at) + by);
    b.resize(c.size + c.zeros);
    // The classes' tables of functions are in the program, for the code in its usual place: copies of them, behind the code.
    std::vector<std::uint32_t> copied;
    for (const auto &[high, low, at] : c.tables) {
        const auto n = static_cast<std::uint32_t>(std::find(copied.begin(), copied.end(), at) - copied.begin());
        if (n == copied.size()) {
            copied.push_back(at);
            for (std::uint32_t i = 0; i < 128; i += 4) {
                const auto f = ps2::ld32(at + i);
                add(b, f >= kCodeMade && f < kCodeMade + c.size ? f + by : f);
            }
        }
        split(high, low, c.at + c.size + c.zeros + 128 * n);
    }
    for (std::uint32_t i = 0; i < b.size(); i += 4) ps2::st32(c.at + i, word(b, i));
    return true;
}
// A type whose code the world in memory has, or that has now been brought.
bool has_code(int t) {
    const auto *const g = guest(kTypes[t].entity);
    return !g || (!g->changed && code_at(kCodeMade, kCodes[g->code])) || bring_code(kCodes[g->code]);
}

int g_chief = 0;  // the boss of the last draw
// As many types as the world's fullest level has, and one more; fewer if they do not fit. The ones the world does not have come first.
Bytes draw_pack(const Pack &p) {
    std::vector<int> in, others, native, own;  // own: of this world only, never taken out
    std::size_t most = 2;  // the ship has no list: its lifts bring two types
    for (const auto level : p.levels) {
        const auto b = load(level.sector, level.size, 0x21464945);
        if (b.empty()) return {};
        std::vector<int> seen;
        for (const auto &e : enemies(b)) {
            if (e.local) {
                if (const int t = type_of(static_cast<std::uint32_t>(e.local->entity)); t >= 0) own.push_back(t);
                continue;
            }
            if (std::find(seen.begin(), seen.end(), e.type) == seen.end()) seen.push_back(e.type);
            if (std::find(native.begin(), native.end(), e.type) == native.end()) native.push_back(e.type);
            if ((e.stays || e.type == kFlyer) && std::find(in.begin(), in.end(), e.type) == in.end()) in.push_back(e.type);
        }
        most = std::max(most, seen.size());
    }
    Bytes made;
    for (int t = 0; t < kEnemies; ++t)
        if (std::find(in.begin(), in.end(), t) == in.end() && !has_type(own, t)) others.push_back(t);
    std::shuffle(others.begin(), others.end(), dice());
    const auto strangers = std::stable_partition(others.begin(), others.end(), [&](int t) { return std::find(native.begin(), native.end(), t) == native.end(); });
    static std::vector<std::pair<std::uint32_t, int>> last;  // who came first the last time, so that opening a level again brings somebody else
    if (strangers - others.begin() > 1) {
        auto before = std::find_if(last.begin(), last.end(), [&](const auto &l) { return l.first == p.sector; });
        if (before == last.end()) before = last.insert(last.end(), {p.sector, -1});
        if (others.front() == before->second) std::rotate(others.begin(), others.begin() + 1, strangers);
        before->second = others.front();
    }
    static const auto first = "," + ps2::os::env("PS2_TEST_TYPES") + ",";  // for the tests: the entities that come before the others, as 83,84
    std::stable_partition(others.begin(), others.end(), [&](int t) { return first.find("," + std::to_string(kTypes[t].entity) + ",") != std::string::npos; });
    auto want = most + 1;
    auto rest = others;
    made = make_pack(p, in, rest);
    static const auto test = ps2::os::env("PS2_TEST_BOSS");  // for the tests: 1: always; 0: never; 122, 27, 47, 92 or 117: always this one
    g_chief = 0;
    if (test.empty() ? dice()() % 3 == 0 : test != "0") {  // first of all, so that there is room
        auto with = in;
        int who = kBoss + static_cast<int>(dice()() % (kAll - kBoss));
        for (int t = kBoss; t < kAll; ++t)
            if (test == std::to_string(kTypes[t].entity)) who = t;
        with.push_back(who);
        if (auto next = make_pack(p, with, rest); !next.empty() && next.size() <= kMostBytes) in = with, made = std::move(next), ++want, g_chief = who;
        else std::fprintf(stderr, "[random] %s: %s does not fit, %zu bytes\n", p.name, kTypes[who].name, next.size());
    }
    for (const int t : others) {
        if (made.empty() || in.size() >= want) break;
        auto more = in;
        more.push_back(t);
        auto left = rest;
        std::erase(left, t);
        auto next = make_pack(p, more, left);
        if (next.empty() || next.size() > kMostBytes) {
            std::fprintf(stderr, "[random] %s: %s does not fit, %zu bytes\n", p.name, kTypes[t].name, next.size());
            continue;
        }
        in = more, rest = left, made = std::move(next);
    }
    std::string names;
    for (const int t : in) names += std::string(" ") + kTypes[t].name;
    std::fprintf(stderr, "[random] %s: %zu types,%s; %zu bytes, %u of the game\n", p.name, in.size(), names.c_str(), made.size(), p.size);
    return made;
}

// The sounds of all the worlds, each one once, in the memory the emulated sound chip has behind the console's 2 MB. A level's bank has about 320
// of the 599: the rest is what somebody of another world, and a blow on them, would sound like.
struct Sound { std::uint32_t id, address, rest[4]; };
constexpr std::uint32_t kSoundsAt = 0x200000, kSoundsEnd = 0x800000, kBankAt = 0x50010, kSecondPart = 0x18FFF0;
const std::vector<Sound> &sounds() {
    static const std::vector<Sound> all = [] {
        std::vector<Sound> out;
        auto *const to = reinterpret_cast<std::uint8_t *>(ps2::iop::spu2::ram());
        std::uint32_t at = kSoundsAt;
        for (const auto bank : kBanks) {
            const auto b = load(bank.sector, bank.size, 261);
            if (b.empty()) continue;
            const auto n = word(b, 4), first = word(b, 16), data = (48 + 24 * n) & ~15u;
            for (std::uint32_t i = 0; i < n; ++i) {
                Sound s;
                std::memcpy(&s, b.data() + 32 + 24 * i, sizeof s);
                if (std::any_of(out.begin(), out.end(), [&](const Sound &o) { return o.id == s.id; })) continue;
                const std::size_t start = data + (s.address < first ? s.address : first + s.address - kSecondPart);
                auto end = start;
                while (end + 16 <= b.size() && !(b[end + 1] & 1)) end += 16;  // up to the block marked as the last
                end += 16;
                if (end > b.size() || at + (end - start) > kSoundsEnd) continue;
                std::memcpy(to + at, b.data() + start, end - start);
                s.address = at, at += static_cast<std::uint32_t>(end - start);
                out.push_back(s);
            }
        }
        std::fprintf(stderr, "[random] %zu sounds of all the worlds, %u bytes\n", out.size(), at - kSoundsAt);
        return out;
    }();
    return all;
}
// The sound driver's own copy of the level's table: the same records, with the address in the chip's memory.
std::uint32_t driver_table(std::uint32_t table) {
    static std::uint32_t found = 0;
    const auto same = [&](std::uint32_t a) {
        for (std::uint32_t i = 0; i < 72; i += 24)
            if (ps2::iop::ram32(a + i) != ps2::ld32(table + i) || ps2::iop::ram32(a + i + 4) != ps2::ld32(table + i + 4) + kBankAt) return false;
        return true;
    };
    if (found && same(found)) return found;
    found = 0;
    for (std::uint32_t a = 0; !found && a + 9600 <= ps2::iop::kRamSize; a += 4)
        if (same(a)) found = a;
    return found;
}

bool drawn() { return !ps2::ld8(kPackName) && ps2::ld8(kDrawn) == 1; }
bool in_memory(std::uint32_t table, const std::vector<std::uint32_t> &wanted) {
    const auto n = std::min(ps2::ld32(table), 1024u), ids = ps2::ld32(table + 8);
    return std::all_of(wanted.begin(), wanted.end(), [&](std::uint32_t id) {
        for (std::uint32_t i = 0; i < n; ++i)
            if (ps2::ld32(ids + 4 * i) == id) return true;
        return false;
    });
}
// The animations too: of a type that is out, a model can stay for a scene.
bool loaded(int t) { return in_memory(kModelsLoaded, kTypes[t].models) && in_memory(kModelsLoaded + 12, kTypes[t].motions); }
// The level's list with other enemies in the same places, waves and events.
Bytes draw_level(File level, ps2::Cpu &cpu, std::uint32_t depth) {
    const auto own = load(level.sector, level.size, 0x21464945);
    if (own.empty()) return {};
    if (!ps2::os::env("PS2_TEST_SEED").empty())  // for the tests: nothing of the world before is left behind this one's code, to hide a call to it
        for (auto a = kCodeMade + 0x40 + ps2::ld32(kCodeMade + 12) + ps2::ld32(kCodeMade + 16) + ps2::ld32(kCodeMade + 20); a < 0x00527F80; a += 4) ps2::st32(a, 0);
    const auto all = enemies(own);
    const auto closed = arenas(own);
    std::vector<int> pool, seen, strangers;
    for (const auto &e : all)
        if (const int t = e.local ? type_of(static_cast<std::uint32_t>(e.local->entity)) : e.type; t >= 0 && !has_type(seen, t)) seen.push_back(t);
    for (int t = 0; t < kEnemies; ++t)
        if (loaded(t) && has_code(t)) {
            pool.push_back(t);
            if (std::find(seen.begin(), seen.end(), t) == seen.end()) strangers.push_back(t);
        }
    std::shuffle(pool.begin(), pool.end(), dice());
    if (pool.empty()) return {};
    std::vector<int> fighters;
    std::copy_if(pool.begin(), pool.end(), std::back_inserter(fighters), has_wave);
    Bytes b;
    std::size_t at = 0;
    int made[kAll] = {}, stayed = 0;
    std::vector<const Enemy *> places;
    int chief = kBoss;
    const auto at_home = [&](int t) {  // his models are there without the draw too: the ship has the pack of the Cyclocks
        const auto &levels = kPacks[kTypes[t].source].levels;
        return t != g_chief && std::any_of(levels.begin(), levels.end(), [&](const auto &l) { return l.sector == level.sector; });
    };
    while (chief < kAll && !(loaded(chief) && !at_home(chief) && has_code(chief))) ++chief;
    if (chief < kAll)
        for (const auto &e : all)
            if (for_boss(e, closed, own)) places.push_back(&e);
    const Enemy *const boss = places.empty() ? nullptr : places[dice()() % places.size()];
    static const int near = std::atoi(ps2::os::env("PS2_TEST_NEAR").c_str());  // for the tests: this many of them wait where the player starts, one type after the other
    static const int skip = std::atoi(ps2::os::env("PS2_TEST_SKIP").c_str());  // the first ones of the list that stay in their places
    Span start_place{};
    if (near) {
        std::size_t p = word(own, 16) > 0 ? 36 + 536 : 36;
        for (auto groups = word(own, 12); groups; --groups) {
            auto n = word(own, p);
            p += 4 + 140 + 88 * std::size_t{word(own, p + 4 + 136)};
            for (; n; --n, p += 296 + 56 * std::size_t{word(own, p + 292)})
                if (word(own, p + 260) == 3) start_place = {static_cast<std::uint32_t>(p + 268), static_cast<std::uint32_t>(p + 280)};
        }
    }
    int moved = 0, passed = 0, swarm = 0;
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    for (const auto &e : all) {
        const char *const who = e.local ? e.local->name : kTypes[e.type].name;
        float spot[3], down = 0;
        std::memcpy(spot, own.data() + e.at + 268, 12);
        if (e.high) down = camera::fall(cpu, depth, spot, trace ? 100.0f : kDrop);
        if (trace && (e.local || e.high)) std::fprintf(stderr, "[random] %s at %.1f %.1f %.1f, ground %.1f below\n", who, spot[0], spot[1], spot[2], down);
        if (e.stays || (e.event && loaded(e.type)) || down < 0 || down > kDrop) { ++stayed; continue; }
        const bool here = !e.event && passed++ >= skip && moved < near && start_place.to;
        const bool crowd = e.local && swarm++ % e.local->one_in;
        int t = e.event || (crowd && !here) ? 0 : here ? pool[moved % pool.size()] : !strangers.empty() && dice()() % 10 < 6 ? strangers[dice()() % strangers.size()] : pool[dice()() % pool.size()];
        const bool inside = e.words[kWave] || std::any_of(closed.begin(), closed.end(), [&](const Arena &a) { return std::hypot(spot[0] - a.x, spot[2] - a.z) <= a.radius; });
        if ((!has_wave(t) && inside && !here) || (kTypes[t].entity == 56 && made[t] >= 2)) t = fighters.empty() ? 0 : fighters[dice()() % fighters.size()];  // the Sulfur Monster fills a path, and the game too has two in a level
        if (near ? here && boss && !moved : &e == boss) t = chief;
        std::uint32_t place[4] = {0, 0, 0, 0x42C80000};
        if (here) std::memcpy(place, own.data() + start_place.from, 12);
        ++made[t];
        b.insert(b.end(), own.begin() + at, own.begin() + e.at + 296), at = e.end;
        put(b, b.size() - 36, static_cast<std::uint32_t>(kTypes[t].entity));
        put(b, b.size() - 4, static_cast<std::uint32_t>(kShapes[t].size()));
        if (here) std::memcpy(b.data() + b.size() - 28, place, 12), ++moved;
        const bool hammer = dice()() & 1;
        for (const auto field : kShapes[t]) {
            const bool sphere = field == kUse || field == kAttack || field == kShell;
            const auto start = b.size();
            b.resize(start + 56);
            put(b, start, kind_of(t, field));
            if (sphere && here) std::memcpy(b.data() + start + 8, place, 16);
            else if (sphere && e.spheres[field].to) std::copy_n(own.begin() + e.spheres[field].from, 16, b.begin() + start + 8);
            else if (sphere) std::copy_n(own.begin() + e.at + 268, 12, b.begin() + start + 8), put(b, start + 20, 0x3F800000);  // where it stands
            else if (here && (field == kWave || field == kWoken)) put(b, start + 8, 0);
            else put(b, start + 8, value_for(t, field, e.words, t == e.type, hammer));
        }
    }
    b.insert(b.end(), own.begin() + at, own.end());
    if (const auto to = ps2::os::env("PS2_TEST_AT"); !to.empty()) {  // for the tests: where the player starts
        float place[3];
        std::size_t p = word(b, 16) > 0 ? 36 + 536 : 36;
        if (std::sscanf(to.c_str(), "%f,%f,%f", &place[0], &place[1], &place[2]) == 3)
            for (auto groups = word(b, 12); groups; --groups) {
                auto n = word(b, p);
                p += 4 + 140 + 88 * std::size_t{word(b, p + 4 + 136)};
                for (; n; --n, p += 296 + 56 * std::size_t{word(b, p + 292)})
                    if (word(b, p + 260) == 3) std::memcpy(b.data() + p + 268, place, 12);
            }
    }
    if (const auto to = ps2::os::env("PS2_TEST_LIST"); !to.empty())
        if (auto *f = std::fopen(to.c_str(), "wb")) std::fwrite(b.data(), 1, b.size(), f), std::fclose(f);
    std::string text;
    for (int t = 0; t < kAll; ++t)
        if (made[t]) text += " " + std::to_string(made[t]) + " " + kTypes[t].name;
    std::fprintf(stderr, "[random] level:%s; %d stay\n", text.c_str(), stayed);
    return b;
}
}  // namespace

int entity_here(int entity) {
    const int t = type_of(static_cast<std::uint32_t>(entity));
    return t < 0 || !drawn() ? -1 : loaded(t);
}

void sound_point(ps2::Cpu &cpu) {
    const auto table = cpu.r[4].w[0] + 11956, id = cpu.r[5].w[0];
    if (!id || id >= 0x3FFD || !drawn()) return;
    const auto &all = sounds();  // first of all: a saved state brings the table, but not these sounds
    std::uint32_t end = 0;  // the record behind the last one
    for (; end < 400 && ps2::ld32(table + 24 * end) != 0xFFFFFFFF; ++end)
        if (ps2::ld32(table + 24 * end) == id) return;
    const auto sound = std::find_if(all.begin(), all.end(), [&](const Sound &s) { return s.id == id; });
    if (sound == all.end() || end < 100) return;  // the menus' bank is small, and nobody of the levels is there
    // shortcut: about 70 more sounds fit in a level; when a level needs more, take the place of the ones not heard for longest
    const auto driver = end < 399 ? driver_table(table) : 0;
    static int told = 0;
    if (!driver) {
        if (told++ < 20) std::fprintf(stderr, "[random] sound %X stays silent (%u in the table)\n", id, end);
        return;
    }
    const std::uint32_t words[6] = {id, sound->address, sound->rest[0], sound->rest[1], sound->rest[2], sound->rest[3]};
    ps2::st32(table + 24 * end + 24, 0xFFFFFFFF), ps2::iop::set_ram32(driver + 24 * end + 24, 0xFFFFFFFF);
    for (std::uint32_t i = 0; i < 6; ++i) {
        ps2::st32(table + 24 * end + 4 * i, i == 1 ? words[i] - kBankAt : words[i]);
        ps2::iop::set_ram32(driver + 24 * end + 4 * i, words[i]);
    }
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    if (trace) std::fprintf(stderr, "[random] sound %X brought, %u in the table\n", id, end + 1);
}

// The lifts of the ship and of the last world make their enemies themselves. From 11 on the game takes the number for the kind of entity.
void woken_point(ps2::Cpu &cpu) {
    if (!drawn()) return;
    std::fprintf(stderr, "[random] woken for good: instance %u, entity %u\n", cpu.r[5].w[0], cpu.r[7].w[0]);
    cpu.r[7].d[0] = 0;  // the game looks only through the groups of one kind, and here a group has several
}
void lift_point(ps2::Cpu &cpu) {
    if (!drawn()) return;
    std::vector<int> pool;
    for (int t = 0; t < kEnemies; ++t)
        if (loaded(t) && has_code(t)) pool.push_back(t);
    if (pool.empty()) return;
    const int t = pool[dice()() % pool.size()];
    static int told = 0;
    if (told++ < 40) std::fprintf(stderr, "[random] lift: %s\n", kTypes[t].name);
    cpu.r[5].d[0] = static_cast<std::uint32_t>(kTypes[t].entity);
}

// A function of the game, run to its end. An interrupt that is due makes its code return in the middle, to go on later from the main loop:
// what comes behind the call here must not run before, so it goes on at once and the interrupt waits.
void run(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t to) {
    constexpr std::uint32_t kReturn = 0x001B24D8;
    const auto sp = cpu.r[29].w[0];
    cpu.r[31].sd[0] = kReturn;
    ps2::call(cpu, to, depth + 1);
    while ((cpu.pc != kReturn || cpu.r[29].w[0] != sp) && cpu.pc != ps2::kIdle && !ps2::halted()) {
        cpu.pc &= ~ps2::kUnwind;
        ps2::dispatch(cpu, 0, depth + 1);
    }
}

bool guest_point(ps2::Cpu &cpu, std::uint32_t depth) {
    const auto *const g = guest(cpu.r[5].sd[0] >= 0 && cpu.r[5].sd[0] < 128 ? static_cast<int>(cpu.r[5].sd[0]) : -1);
    if (!g) return false;
    const auto &c = kCodes[g->code];
    if ((g->changed ? !drawn() : code_at(kCodeMade, c)) || (ps2::ld32(c.at) != kCodeMagic && !bring_code(c))) return false;
    const auto back = cpu.r[31];
    cpu.r[4].d[0] = g->size;
    run(cpu, depth, 0x0015A800);  // operator new
    if (const auto made = cpu.r[2]; made.w[0]) {
        cpu.r[4] = made;
        run(cpu, depth, g->made - kCodeMade + c.at);
        cpu.r[2] = made;
    }
    cpu.r[31] = back, cpu.pc = back.w[0];
    return true;
}

// Made from the copy of the code of this boss.
bool copied(std::uint32_t entity, int boss) {
    const auto &c = kCodes[guest(kTypes[boss].entity)->code];
    const auto table = ps2::ld32(entity);
    return table >= c.at + c.size && table < c.at + c.size + c.zeros + 128 * c.tables.size() && ps2::ld32(c.at) == kCodeMagic;
}
bool copied_baron(std::uint32_t entity) { return ps2::ld32(entity + 8) == 27 && copied(entity, kBaron); }
bool copied_crusher(std::uint32_t entity) { return ps2::ld32(entity + 8) == 47 && copied(entity, kCrusher); }
bool copied_cyclocks(std::uint32_t entity) { return ps2::ld32(entity + 8) == 92 && copied(entity, kCyclocks); }
bool copied_bane(std::uint32_t entity) { return ps2::ld32(entity + 8) == 117 && copied(entity, kBane); }
void call_with(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t to, std::initializer_list<std::int64_t> args) {
    int r = 4;
    for (const auto a : args) cpu.r[r++].sd[0] = a;
    run(cpu, depth, to);
}
// In his own level the fight starts at once: here he waits, on guard, until somebody comes near.
void baron_waits(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t entity, std::uint32_t node) {
    const auto player = ps2::ld32(0x0032BFAC), other = player ? ps2::ld32(player + 60) : 0;
    const auto state = static_cast<int>(ps2::ld32(entity + 32)), life = static_cast<int>(ps2::ld32(entity + 476));
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    static int was = 0, had = 0, calls = 0;
    const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
    if (trace && (was != state || had != life || !(++calls % 300))) std::fprintf(stderr, "[random] Baron: state %d, life %d, at %.1f %.1f %.1f\n", state, life, at(node, 0), at(node, 4), at(node, 8));
    was = state, had = life;
    if (!other || life <= 0 || (state != 0 && state != 5)) return;
    const bool far = std::hypot(at(node, 0) - at(other, 0), at(node, 8) - at(other, 8)) > 24 || std::abs(at(node, 4) - at(other, 4)) > 12;
    if (far == (state == 5)) return;
    const auto by = kCodes[guest(kTypes[kBaron].entity)->code].at - kCodeMade;
    const auto a0 = cpu.r[4], ra = cpu.r[31];
    const auto f12 = cpu.f[12];
    ps2::st32(entity + 32, far ? 5 : 0);  // 5: he does nothing
    if (far) call_with(cpu, depth, 0x00516580 + by, {entity, 0});  // his first movement: on guard
    else call_with(cpu, depth, 0x00516F00 + by, {entity}), call_with(cpu, depth, 0x005167A0 + by, {entity});  // his list of blows from the start, and its first one
    cpu.r[4] = a0, cpu.r[31] = ra, cpu.f[12] = f12;
}

std::uint32_t g_small = 0;  // the House Crusher, the Cyclocks or Bane, while he is there
float small_size() { return copied_crusher(g_small) ? kCrusherSize : copied_cyclocks(g_small) ? kCyclocksSize : copied_bane(g_small) ? kBaneSize : 0; }
void set_size(std::uint32_t node, float size) {
    for (std::uint32_t i = 160; i < 172; i += 4) ps2::st32(node + i, std::bit_cast<std::uint32_t>(size));
    ps2::st8(node + 62, ps2::ld8(node + 62) | 8);
}
bool part_of(std::uint32_t whole, std::uint32_t node, int &left) {
    if (whole == node) return true;
    if (whole < 0x100000 || whole >= 0x2000000 || --left < 0) return false;
    const auto parts = ps2::ld32(whole + 28);
    for (std::uint32_t i = 0; i < std::min(ps2::ld32(whole + 20), 64u); ++i)
        if (part_of(ps2::ld32(parts + 4 * i), node, left)) return true;
    return false;
}

// The game lets only his head be hurt: of the boxes of his bones, it alone has the mark for it. Small as he is, all of them get it. The two
// around the whole house lose it with the house.
void hurt_anywhere(std::uint32_t node, bool house, int &left) {
    if (node < 0x100000 || node >= 0x2000000 || --left < 0) return;
    const auto box = ps2::ld32(node + 40);
    if (ps2::ld32(node + 4) == 3 && box) {
        const bool whole = std::bit_cast<float>(ps2::ld32(box + 16)) > 8;
        const auto marks = ps2::ld8(node + 60);
        ps2::st8(node + 60, whole && !house ? marks & ~0x40 : marks | 0x40);
    }
    const auto parts = ps2::ld32(node + 28);
    for (std::uint32_t i = 0; i < std::min(ps2::ld32(node + 20), 64u); ++i) hurt_anywhere(ps2::ld32(parts + 4 * i), house, left);
}

// Of ten places around, the one farthest from the player that has ground at the same height and no wall on the way.
bool place_near(ps2::Cpu &cpu, std::uint32_t depth, float (&to)[3], float x, float z, float px, float pz) {
    const float y = to[1], from[3] = {x, y + 3, z};
    float best = -1;
    for (int i = 0; i < 10; ++i) {
        const float turn = static_cast<float>(dice()() % 628) / 100, step = 8.0f + static_cast<float>(dice()() % 9);
        const float spot[3] = {x + step * std::cos(turn), y + 3, z + step * std::sin(turn)}, past[3] = {x + (step + 3) * std::cos(turn), y + 3, z + (step + 3) * std::sin(turn)};
        const float away = std::hypot(spot[0] - px, spot[2] - pz);
        if (away <= best || away > 24 || camera::way_open(cpu, depth, from, past) < 1) continue;
        const float down = camera::fall(cpu, depth, spot, 6);
        if (down < 2 || down > 4) continue;
        best = away, to[0] = spot[0], to[2] = spot[2];
    }
    return best >= 0;
}

// His second part, the serpent without the house: it shoots from where it stands and leaps from place to place. In his arena the places are
// marked; here one is looked for, with ground at the same height and no wall on the way. It too leaves a player alone who is far or out of sight.
void serpent_waits(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t entity, std::uint32_t node, std::uint32_t other, int state) {
    static std::uint32_t whose = 0;
    static int was = 0, calls = 0;
    static bool hidden = false;
    if (whose != entity) whose = entity, was = 0, hidden = false;
    const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
    const float x = at(node, 0), y = at(node, 4), z = at(node, 8), px = at(other, 0), py = at(other, 4), pz = at(other, 8);
    const auto kept = std::pair{cpu.r[4], cpu.r[31]};
    const auto f12 = cpu.f[12];
    if (state != was && state != 25) {  // the next leap: of the places that will do, the one farthest from the player, as in his arena
        float to[3] = {x + 0.5f, y, z};
        place_near(cpu, depth, to, x, z, px, pz);
        for (std::uint32_t i = 0; i < 3; ++i) ps2::st32(entity + 720 + 4 * i, std::bit_cast<std::uint32_t>(to[i]));
    }
    was = state;
    if (state == 2 || state == 4 || state == 5 || state == 24 || state == 27) {
        const float eye[3] = {x, y + 4, z}, seen[3] = {px, py + 3, pz};
        if (!(++calls % 15)) {
            hidden = camera::way_open(cpu, depth, eye, seen) < 1;
            const float down = camera::fall(cpu, depth, seen, 12);
            // How high the shots land: the ground the player is on. The game takes the height he was made at, and here he falls from there.
            for (const std::uint32_t i : {1444, 1496}) ps2::st32(entity + i, std::bit_cast<std::uint32_t>(down < 0 ? py : seen[1] - down));
        }
        const bool far = hidden || std::hypot(x - px, z - pz) > (state == 2 ? 24 : 40) || std::abs(y - py) > 12;
        if (state == 27) {
            if (far) ps2::st32(entity + 1460, 0), ps2::st32(entity + 1464, 0x7FFFFFFF);  // the end of the shooting, as after a hit
        } else if (far != (state == 2)) {
            call_with(cpu, depth, 0x00150690, {entity, far ? 2 : 24});
            if (far) call_with(cpu, depth, 0x0014FB00, {entity, 0x0051B780 - kCodeMade + kCodes[guest(47)->code].at});  // PlaySequence: standing
        }
    }
    cpu.r[4] = kept.first, cpu.r[31] = kept.second, cpu.f[12] = f12;
}

// The House Crusher too waits, standing, and does not come from the other end of the level.
void crusher_waits(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t entity, std::uint32_t node) {
    const auto player = ps2::ld32(0x0032BFAC), other = player ? ps2::ld32(player + 60) : 0;
    const auto state = static_cast<int>(ps2::ld32(entity + 32)), life = static_cast<int>(ps2::ld32(entity + 544));
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    static int was = 0, had = 0, calls = 0;
    const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
    if (trace && (was != state || had != life || !(++calls % 30))) std::fprintf(stderr, "[random] House Crusher: state %d, life %d, at %.1f %.1f %.1f, player %.1f away\n", state, life, at(node, 0), at(node, 4), at(node, 8), other ? std::hypot(at(node, 0) - at(other, 0), at(node, 8) - at(other, 8)) : 0.0f);
    was = state, had = life;
    if (ps2::ld32(entity + 540) == 3 && other) return serpent_waits(cpu, depth, entity, node, other, state);
    if (!other || life <= 0 || (state != 2 && state != 4 && state != 5)) return;
    const bool far = std::hypot(at(node, 0) - at(other, 0), at(node, 8) - at(other, 8)) > (state == 2 ? 24 : 40) || std::abs(at(node, 4) - at(other, 4)) > 12;
    if (!far && state == 4) ps2::st8(entity + 596, dice()() & 1);  // to stand and spit, or to walk up: in his arena he mostly stands
    if (far == (state == 2)) return;
    const auto a0 = cpu.r[4], ra = cpu.r[31];
    const auto f12 = cpu.f[12];
    call_with(cpu, depth, 0x00150690, {entity, far ? 2 : 4});  // SetState; 2: he does nothing, 4: he chooses
    if (far) call_with(cpu, depth, 0x0014FB00, {entity, 0x0051B780 - kCodeMade + kCodes[guest(47)->code].at});  // PlaySequence: standing
    cpu.r[4] = a0, cpu.r[31] = ra, cpu.f[12] = f12;
}

// Achille in his armour floats, strikes from afar and backs away from who comes near. Far from the player he does nothing.
void achille_waits(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t entity, std::uint32_t node) {
    constexpr std::uint32_t kNever = 0x7FFFFFFF;  // in the place of a timer that never ends
    const auto player = ps2::ld32(0x0032BFAC), other = player ? ps2::ld32(player + 60) : 0;
    const auto state = static_cast<int>(ps2::ld32(entity + 32));
    static std::uint32_t whose = 0;
    static int was = 0, calls = 0, moving = 0;
    static bool hidden = false;
    if (whose != entity) whose = entity, was = 0, hidden = false;
    if (!other || !ps2::ld8(entity + 580)) return void(was = state);  // 580: he has it on
    const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
    const float x = at(node, 0), y = at(node, 4), z = at(node, 8), px = at(other, 0), py = at(other, 4), pz = at(other, 8);
    const auto kept = std::pair{cpu.r[4], cpu.r[31]};
    const auto f12 = cpu.f[12];
    const float above[3] = {x, y + 2, z};
    if (const float down = camera::fall(cpu, depth, above, 16); down >= 0)  // nothing pulls him down: he would hang where he was made
        ps2::st32(node + 132, std::bit_cast<std::uint32_t>(std::bit_cast<float>(ps2::ld32(node + 132)) - std::clamp(down - 2, -0.2f, 0.2f)));
    if (state == 4) {
        const float eye[3] = {x, y + 5, z}, seen[3] = {px, py + 3, pz};
        if (!(++calls % 15)) hidden = camera::way_open(cpu, depth, eye, seen) < 1;
        const bool far = hidden || std::hypot(x - px, z - pz) > 24 || std::abs(y - py) > 12;
        for (const std::uint32_t timer : {512, 520})  // until he strikes, until he backs away
            if (far && !ps2::ld32(entity + timer)) ps2::st32(entity + timer, kNever);
            else if (!far && ps2::ld32(entity + timer) == kNever) ps2::st32(entity + timer, 0);
    }
    if (state == 8) {
        if (was != 8) {
            float to[3] = {x, y, z};
            if (!place_near(cpu, depth, to, x, z, px, pz)) call_with(cpu, depth, 0x00150690, {entity, 3});  // nowhere to go: he strikes
            for (std::uint32_t i = 0; i < 3; ++i) ps2::st32(entity + 496 + 4 * i, std::bit_cast<std::uint32_t>(to[i]));
            moving = 0;
        } else if (++moving == 120) for (std::uint32_t i = 0; i < 3; ++i) ps2::st32(entity + 496 + 4 * i, ps2::ld32(node + 112 + 4 * i));  // something holds him: he is there
    }
    was = state;
    cpu.r[4] = kept.first, cpu.r[31] = kept.second, cpu.f[12] = f12;
}

// The Cyclocks has only his second part here, on foot: in the first one he stands behind the trees of his arena and breaks them. He too waits,
// standing, and gives up a player who is far or out of sight.
void cyclocks_waits(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t entity, std::uint32_t node) {
    constexpr std::uint32_t kSetState = 0x00150690;
    const auto player = ps2::ld32(0x0032BFAC), other = player ? ps2::ld32(player + 60) : 0;
    const auto state = static_cast<int>(ps2::ld32(entity + 32)), life = static_cast<int>(ps2::ld32(entity + 1220));
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    static std::uint32_t whose = 0;
    static int was = 0, had = 0, calls = 0;
    static bool hidden = false;
    if (whose != entity) whose = entity, was = 0, hidden = false;
    const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
    const float x = at(node, 0), y = at(node, 4), z = at(node, 8);
    if (trace && (was != state || had != life || !(++calls % 60))) std::fprintf(stderr, "[random] Cyclocks: state %d, life %d, at %.1f %.1f %.1f, player %.1f away\n", state, life, x, y, z, other ? std::hypot(x - at(other, 0), z - at(other, 8)) : 0.0f);
    const auto kept = std::pair{cpu.r[4], cpu.r[31]};
    const auto f12 = cpu.f[12];
    if (const auto spot = ps2::ld32(entity + 756); spot && was >= 35 && was <= 38 && (state < 35 || state > 38)) {  // where his ray falls: 38 takes it away, his death in the middle does not
        if (was != 38) call_with(cpu, depth, kSetState, {spot, -2});
        ps2::st32(entity + 756, 0);
    }
    was = state, had = life;
    if (other && life > 0 && (state == 1 || (state >= 18 && state <= 20)) && ps2::ld32(entity + 768)) {
        static int looks = 0;
        const float px = at(other, 0), py = at(other, 4), pz = at(other, 8), eye[3] = {x, y + 4, z}, seen[3] = {px, py + 3, pz};
        if (!(++looks % 15)) hidden = camera::way_open(cpu, depth, eye, seen) < 1;
        const bool far = hidden || std::hypot(x - px, z - pz) > (state == 1 ? 24 : 40) || std::abs(y - py) > 12;
        if (far != (state == 1)) call_with(cpu, depth, kSetState, {entity, far ? 1 : ps2::ld32(entity + 872) == 1 ? 17 : 18});  // 17: the second part begins
    }
    cpu.r[4] = kept.first, cpu.r[31] = kept.second, cpu.f[12] = f12;
}

// Bane has both his parts, on foot: he calls nobody, and flies only backwards, in the second one. The game looks around him here for those he
// called. He too waits, standing, and gives up a player who is far or out of sight.
void bane_turn(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t entity) {
    constexpr std::uint32_t kSetState = 0x00150690, kEffects = 0x004F7B90;
    const auto node = ps2::ld32(entity + 60), player = ps2::ld32(0x0032BFAC), other = player ? ps2::ld32(player + 60) : 0;
    if (!node) return;
    const auto state = static_cast<int>(ps2::ld32(entity + 32)), life = static_cast<int>(ps2::ld32(entity + 576));
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    static std::uint32_t whose = 0;
    static int was = 0, had = 0, calls = 0;
    static bool hidden = false;
    if (whose != entity) whose = entity, was = 0, hidden = false;
    const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
    const float x = at(node, 0), y = at(node, 4), z = at(node, 8);
    if (trace && (was != state || had != life || !(++calls % 60))) std::fprintf(stderr, "[random] Bane: state %d, life %d, part %d, at %.1f %.1f %.1f, player %.1f away\n", state, life, ps2::ld8(entity + 708) + 1, x, y, z, other ? std::hypot(x - at(other, 0), z - at(other, 8)) : 0.0f);
    was = state, had = life;
    int left = 300;
    hurt_anywhere(node, true, left);
    g_small = entity;
    ps2::st32(entity + 712, 0);  // how many he called
    for (const std::uint32_t mine : {528, 544})  // the trail of his sword, the wave around him
        if (const auto effect = ps2::ld32(entity + mine)) {
            call_with(cpu, depth, 0x00158870, {kEffects, effect});  // EffectValid
            if (const auto made = cpu.r[2].w[0]; made && ps2::ld32(made + 4)) set_size(ps2::ld32(made + 4), kBaneSize);
        }
    if (state != 24) {  // his blows carry him forward, over an edge too: the last place that held him takes him back, unless there is ground near below
        static float firm[3], last = 0;
        static std::uint32_t firm_of = 0;
        static int still = 0;
        still = std::abs(y - last) < 0.1f ? still + 1 : 0, last = y;
        const float here[3] = {x, y + 1, z};
        if (still >= 8 && state != 6 && state != 7 && state != 13 && state != 25) firm[0] = x, firm[1] = y, firm[2] = z, firm_of = entity;
        else if (firm_of == entity && y < firm[1] - 1 && camera::fall(cpu, depth, here, 14) < 0)
            for (std::uint32_t i = 0; i < 3; ++i) ps2::st32(node + 128 + 4 * i, std::bit_cast<std::uint32_t>(firm[i]));  // 112 follows it
    }
    if (!other || life <= 0) return;
    const float px = at(other, 0), py = at(other, 4), pz = at(other, 8);
    if (state == 0) {  // he flies back only if this place, the middle of his arena in the game, is near: with ground behind him and no wall on the way
        const float turn = std::bit_cast<float>(ps2::ld32(node + 148)) * 3.14159265f / 180, dx = -std::sin(turn), dz = -std::cos(turn);
        const float from[3] = {x, y + 3, z}, spot[3] = {x + 14 * dx, y + 3, z + 14 * dz}, past[3] = {x + 17 * dx, y + 3, z + 17 * dz};
        const float down = ps2::ld8(entity + 708) && camera::way_open(cpu, depth, from, past) >= 1 ? camera::fall(cpu, depth, spot, 6) : -1;
        ps2::st32(entity + 480, std::bit_cast<std::uint32_t>(down < 2 || down > 4 ? 1e6f : x)), ps2::st32(entity + 488, std::bit_cast<std::uint32_t>(z));
    }
    if (state == 0 || state == 2 || state == 8 || state == 15) {
        const float eye[3] = {x, y + 4, z}, seen[3] = {px, py + 3, pz};
        if (!(++calls % 15)) hidden = camera::way_open(cpu, depth, eye, seen) < 1;
        const bool far = hidden || std::hypot(x - px, z - pz) > (state == 15 ? 24 : 40) || std::abs(y - py) > 12;
        if (far != (state == 15)) call_with(cpu, depth, kSetState, {entity, far ? 15 : 5});  // 15: he stands; 5: he roars and begins
    }
}

// The scene behind the death of one of the four, asked for by the copy: coins instead, and he goes with all that is his. And the turn of Bane.
bool scene_point(ps2::Cpu &cpu, std::uint32_t depth) {
    const auto back = cpu.r[31];
    const auto from = [&](int boss) {
        const auto &c = kCodes[guest(kTypes[boss].entity)->code];
        return back.w[0] >= c.at && back.w[0] < c.at + c.size;
    };
    const bool crusher = from(kCrusher) && copied_crusher(cpu.r[17].w[0]);
    const bool cyclocks = from(kCyclocks) && copied_cyclocks(cpu.r[16].w[0]);
    if (from(kBane) && copied_bane(cpu.r[19].w[0])) {
        const auto bane = cpu.r[19].w[0];
        if (back.w[0] == 0x0051DBB4 - kCodeMade + kCodes[guest(kTypes[kBane].entity)->code].at) bane_turn(cpu, depth, bane);
        else {  // his own code removes him behind this
            call_with(cpu, depth, 0x0014D5F0, {bane, 0, 12, 0, 1});  // SpawnPickups
            for (const std::uint32_t mine : {528, 544})
                if (const auto effect = ps2::ld32(bane + mine)) call_with(cpu, depth, 0x00158980, {0x004F7B90, effect}), ps2::st32(bane + mine, 0);
            if (const auto light = ps2::ld32(bane + 912)) call_with(cpu, depth, 0x00150690, {light, -2});
            g_small = 0;
        }
        cpu.r[31] = back, cpu.pc = back.w[0];
        return true;
    }
    const auto entity = cpu.r[crusher ? 17 : 16].w[0];
    if (!crusher && !cyclocks && (!from(kBaron) || !copied_baron(entity))) return false;
    constexpr std::uint32_t kSetState = 0x00150690, kEffects = 0x004F7B90;
    call_with(cpu, depth, 0x0014D5F0, {entity, 0, 12, 0, 1});  // SpawnPickups
    if (crusher) {  // his own code removes him behind this
        for (std::uint32_t i = 0; i < 18; ++i)
            if (const auto shot = ps2::ld32(entity + 848 + 32 * i)) call_with(cpu, depth, kSetState, {shot, -2});
        if (const auto aim = ps2::ld32(entity + 1488)) call_with(cpu, depth, kSetState, {aim, -2});
        ps2::st32(entity + 1488, 0), ps2::st32(entity + 1492, 0);
        g_small = 0;
        cpu.r[31] = back, cpu.pc = back.w[0];
        return true;
    }
    if (cyclocks) {  // his stones go with him, in his own code
        if (const auto effect = ps2::ld32(entity + 1264)) call_with(cpu, depth, 0x00158980, {kEffects, effect});
        for (const std::uint32_t part : {1156, 1208})
            if (const auto e = ps2::ld32(entity + part)) call_with(cpu, depth, kSetState, {e, -2}), ps2::st32(entity + part, 0);
        ps2::st32(entity + 1264, 0);
        g_small = 0;
        cpu.r[31] = back, cpu.pc = back.w[0];
        return true;
    }
    if (const auto blur = ps2::ld32(entity + 492)) call_with(cpu, depth, 0x00158910, {kEffects, blur});
    if (const auto effect = ps2::ld32(entity + 496)) call_with(cpu, depth, 0x00158980, {kEffects, effect});
    for (const std::uint32_t weapon : {500, 504})
        if (const auto e = ps2::ld32(entity + weapon)) call_with(cpu, depth, kSetState, {e, -2});
    for (std::uint32_t i = 492; i < 508; i += 4) ps2::st32(entity + i, 0);
    call_with(cpu, depth, kSetState, {entity, -2});
    cpu.r[31] = back, cpu.pc = back.w[0];
    return true;
}

void size_point(ps2::Cpu &cpu, std::uint32_t depth) {
    const auto entity = cpu.r[4].w[0], node = ps2::ld32(entity + 60);
    if (node && copied_baron(entity)) return baron_waits(cpu, depth, entity, node);
    const auto type = ps2::ld32(entity + 8);
    if (node && type == 121 && copied(entity, kBane)) {  // a shot knows who made it: none outlives him, or flies on over a chasm
        const auto from = g_small && copied_bane(g_small) ? ps2::ld32(g_small + 60) : 0;
        const auto at = [](std::uint32_t n, std::uint32_t i) { return std::bit_cast<float>(ps2::ld32(n + 112 + i)); };
        if (ps2::ld32(entity + 32) == 2 && (!from || std::hypot(at(node, 0) - at(from, 0), at(node, 4) - at(from, 4), at(node, 8) - at(from, 8)) > 80)) {
            const auto a0 = cpu.r[4], ra = cpu.r[31];
            const auto f12 = cpu.f[12];
            call_with(cpu, depth, 0x00150690, {entity, -2});
            cpu.r[4] = a0, cpu.r[31] = ra, cpu.f[12] = f12;
        }
        return set_size(node, kBaneSize);
    }
    const bool crusher = copied(entity, kCrusher), cyclocks = (type == 92 || type == 95) && copied(entity, kCyclocks);  // others are made from this copy too
    if (!node || (!crusher && !cyclocks && !copied(entity, kBoss))) return;
    if (type == 92 && cyclocks) {
        int left = 300;
        hurt_anywhere(node, true, left);
        if (static_cast<int>(ps2::ld32(entity + 1220)) > 0) g_small = entity;
        cyclocks_waits(cpu, depth, entity, node);
    }
    if (crusher && copied_crusher(entity)) {
        int left = 300;
        hurt_anywhere(node, ps2::ld32(entity + 540) != 3, left);
        g_small = entity, crusher_waits(cpu, depth, entity, node);
    }
    if (crusher && ps2::ld32(entity + 8) == 60) return;  // where the shots land: they reach as far as in the game
    if (type == 122) achille_waits(cpu, depth, entity, node);
    set_size(node, crusher ? kCrusherSize : cyclocks ? kCyclocksSize : kBossSize);
    static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
    static std::uint32_t state = 0, life = 0, calls = 0;
    if (!trace || ps2::ld32(entity + 8) != 122 || (state == ps2::ld32(entity + 32) && life == ps2::ld32(entity + 480) && ++calls % 300)) return;
    state = ps2::ld32(entity + 32), life = ps2::ld32(entity + 480);
    std::fprintf(stderr, "[random] small boss: state %d, life %d, at %.1f %.1f %.1f\n", static_cast<int>(state), static_cast<int>(life), std::bit_cast<float>(ps2::ld32(node + 112)), std::bit_cast<float>(ps2::ld32(node + 116)), std::bit_cast<float>(ps2::ld32(node + 120)));
}

bool effect_point(ps2::Cpu &cpu, std::uint32_t depth) {
    static bool inside = false;
    const auto node = cpu.r[6].w[0];
    int left = 300;  // his parts are fewer
    if (inside || !g_small || !node || !drawn() || small_size() == 0 || !part_of(ps2::ld32(g_small + 60), node, left)) return false;
    const ps2::Cpu asked = cpu;
    call_with(cpu, depth, 0x00156210, {ps2::ld32(asked.r[4].w[0] + 64), asked.r[5].sd[0], 0});  // GetResource
    const auto effect = cpu.r[2].w[0], values = effect ? ps2::ld32(effect + 56) : 0;
    cpu = asked;
    std::vector<std::uint32_t> lengths;  // where each kind of effect has its lengths
    if (values) switch (ps2::ld32(effect)) {
    case 1: lengths = {64, 68, 72, 84, 88, 92, 96}; break;  // fire: the place it fills, its flames, how high they go
    case 2: lengths = {16, 20, 24, 32, 36, 40, 48, 52, 56, 64, 68, 72, 132, 136}; break;  // dust: the place, the speeds, the fall, the size
    case 3: lengths = {56, 60}; break;  // light: how far from the figure
    case 17: if (!copied_crusher(g_small)) lengths = {16, 20, 24, 32, 36, 40, 48, 52, 56, 64, 68, 72, 116, 120, 132}; break;  // sparks and streaks: the place, the speeds, the size, the fall
    }
    if (lengths.empty()) return false;
    std::vector<std::uint32_t> own;
    for (const auto at : lengths) own.push_back(ps2::ld32(values + at)), ps2::st32(values + at, std::bit_cast<std::uint32_t>(std::bit_cast<float>(own.back()) * small_size()));
    inside = true;
    run(cpu, depth, 0x001BAD70);
    inside = false;
    for (std::size_t i = 0; i < lengths.size(); ++i) ps2::st32(values + lengths[i], own[i]);
    cpu.r[31] = asked.r[31], cpu.pc = asked.r[31].w[0];
    return true;
}

bool told_point(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t made, std::uint32_t back) {
    const auto entity = cpu.r[2].w[0], table = entity ? ps2::ld32(entity) : 0;
    for (const auto &c : kCodes)
        if (table >= c.at && table < c.at + c.size + c.zeros + 128 * c.tables.size() && ps2::ld32(c.at) == kCodeMagic && table - c.at >= c.size) {
            static const bool trace = !ps2::os::env("PS2_TEST_SEED").empty();
            if (trace) std::fprintf(stderr, "[random] shot of the entity %u: %X\n", ps2::ld32(entity + 8), made);
            cpu.r[4] = cpu.r[2], cpu.r[31].sd[0] = static_cast<std::int32_t>(back);
            ps2::call(cpu, made - kCodeMade + c.at, depth + 1);
            return true;
        }
    return false;
}

void frame() {
    static bool was = false;
    if (was != g_on) was = g_on, ps2::st8(kPackName, 0);  // so that the next level reads its pack again, with the draw or without it
}

void resource_point(ps2::Cpu &cpu) {
    const auto id = cpu.r[5].w[0], kind = id >> 24;
    if ((kind != 1 && kind != 2) || (!drawn() && !models::in_room())) return;
    const auto table = kModelsLoaded + (kind == 2 ? 12 : 0);
    const auto n = std::min(ps2::ld32(table), 1024u), ids = ps2::ld32(table + 8);
    for (std::uint32_t i = 0; i < n; ++i)
        if (ps2::ld32(ids + 4 * i) == (id & 0xFFFFFF)) return;
    if (id == 0x01000340 && in_memory(kModelsLoaded, {833})) { cpu.r[5].d[0] = 0x01000341; return; }  // the big one of the pieces that fly around the Baron, 225 KB, stays out: one like it
    static std::vector<std::uint32_t> told;
    if (!has(told, id)) told.push_back(id), std::fprintf(stderr, "[random] missing %s %u, asked at %X\n", kind == 1 ? "model" : "animation", id & 0xFFFFFF, cpu.r[31].w[0]);
    if (kind == 1) cpu.r[5].d[0] = 0xFFFFFFFF81000033;  // a small model that is always there: a strange picture instead of the game's stop
}

std::string who_has(std::uint32_t model) {
    for (const auto &t : kTypes)
        if (has(t.models, model)) return t.name;
    return "";
}

std::uint32_t on_disc(std::uint32_t sector) {
    for (const auto &[from, here] : places())
        if (from == sector) return here;
    return kNowhere;
}

bool read_point(ps2::Cpu &cpu, std::uint32_t depth) {
    const auto file = cpu.r[4].w[0], to = cpu.r[5].w[0], size = cpu.r[6].w[0];
    if (file != kPackFile) return false;
    static const auto path = ps2::os::env("PS2_TRACE_PAK");
    if (!path.empty()) {
        static std::FILE *out = std::fopen(path.c_str(), "w");
        if (out) std::fprintf(out, "%u %u %X\n", ps2::ld32(file + kAt), size, cpu.r[31].w[0]), std::fflush(out);
    }
    static Bytes made;
    static std::uint32_t whose = 0;  // the first sector of the file that `made` stands for
    const auto sector = original(ps2::ld32(file + kSector)), at = ps2::ld32(file + kAt);
    if (at == 0) {
        made.clear(), whose = sector;
        const bool room = models::file(sector, made);
        const auto content = room ? models::pack_sector(sector) : sector;
        if (sector == sword::kGlobalPack) made = sword::pack(load(sector, 8401812, 0));
        for (const auto &p : kPacks) {
            if (room) break;
            if (g_on && p.sector == sector && !p.levels.empty()) made = draw_pack(p);
            for (const auto level : p.levels)
                if (level.sector == sector) {
                    if (g_on) made = draw_level(level, cpu, depth);
                    if (!made.empty()) ps2::st8(kPackName, 0), ps2::st8(kDrawn, 1);  // the empty name: the next level reads its pack, and draws, again
                }
        }
        if (skin::source().pack >= 0 && (room || made.empty()))
            for (const auto &p : kPacks)
                if (p.sector == content) {
                    auto with = make_pack(p, {}, {});
                    const bool fits = !with.empty() && with.size() <= kPoolBytes;
                    std::fprintf(stderr, "[skin] %s with the figure: %zu bytes%s\n", p.name, with.size(), fits ? "" : ", too many");
                    if (fits) made = std::move(with);
                }
    }
    if (whose != sector || made.empty()) return false;
    const auto n = at < made.size() ? std::min<std::size_t>(size, made.size() - at) : 0;
    for (std::size_t i = 0; i < n; ++i) ps2::st8(to + static_cast<std::uint32_t>(i), made[at + i]);
    ps2::st32(file + kAt, at + static_cast<std::uint32_t>(n));
    cpu.r[2].sd[0] = static_cast<std::int32_t>(n);
    cpu.pc = cpu.r[31].w[0];
    return true;
}
}  // namespace maximo::random
