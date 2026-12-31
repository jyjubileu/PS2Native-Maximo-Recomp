#include "maximo_first.hpp"

#include "maximo_sword.hpp"
#include "ps2/os.hpp"
#include "ps2/second_ee.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace maximo::first {
namespace {
constexpr std::uint32_t kSize = 32u << 20;
constexpr std::uint32_t kGlobals = 0x00240770, kStack = 0x01FFF000, kRoom = 0x01FFF100;  // kRoom: for what a call is given by its address
constexpr std::uint32_t kPlayer = 0x00263540, kLights = kPlayer + 0x13C, kBlade = kPlayer + 0x118, kList = 0x00262320;
constexpr std::uint32_t kStep = 0x00172130, kRemove = 0x00171E50, kSeen = 0x001716E0, kEnchant = 0x001885E0;
constexpr std::uint32_t kTail = 0x00173440, kCloud = 0x001732F0, kHalo = 0x00172F70, kBurst = 0x001735B0, kFan = 0x00173B50, kHaloClass = 0x001EC500, kFanClass = 0x001EC700, kFirstPicture = 0xAAAA, kPicture = 0x00172540, kLanding = 0x00189120;
constexpr std::uint32_t kProgram = 1282480;  // SLES_507.03
constexpr std::uint32_t kHeap = 0x002393D0, kPool = 0x00181480, kSines = 0x00174610, kLookUp = 0x0015BA70, kSwordLights = 0x00187650, kCamera = 0x00239890, kNode = 0x01FFF400;
std::uint8_t *g_ram = nullptr;
int g_kind = 0;
V g_eye;

std::uint32_t get(std::uint32_t at) { std::uint32_t v; return std::memcpy(&v, g_ram + (at & (kSize - 4)), 4), v; }
float getf(std::uint32_t at) { float v; return std::memcpy(&v, g_ram + (at & (kSize - 4)), 4), v; }
void put(std::uint32_t at, std::uint32_t v) { std::memcpy(g_ram + at, &v, 4); }
void put(std::uint32_t at, std::initializer_list<float> v) { std::memcpy(g_ram + at, v.begin(), 4 * v.size()); }
std::uint32_t call(std::uint32_t f, std::initializer_list<std::uint32_t> a, std::initializer_list<float> x = {}) {
    const auto r = ps2::second::call(f, {a.begin(), a.size()}, {x.begin(), x.size()}, 2'000'000);
    if (!r.done) g_ram = nullptr;  // what it left behind cannot be trusted
    return r.done ? r.v0 : 0;
}
std::vector<std::uint32_t> list() {
    std::vector<std::uint32_t> all;
    for (auto k = get(kList + 4); k && all.size() < 400; k = get(k + 4)) all.push_back(get(k));
    return all;
}
Emitter show(Emitter e, int picture = -1) {  // what who asks for one does next: another picture, and lit
    if (!e) return 0;
    if (picture >= 0) put(e + 0x10, call(kPicture, {kList, 0x04000000u + static_cast<std::uint32_t>(picture)}));
    if (g_ram) call(get(get(e) + 0x20), {e});
    return g_ram ? e : 0;
}

// The memory as the first game has it with a sword in the hand, made by its own code from the program on the player's disc.
bool build(std::FILE *in) {
    std::vector<std::uint8_t> elf(4u << 20);
    elf.resize(std::fread(elf.data(), 1, elf.size(), in));
    const auto word = [&](std::size_t at) { std::uint32_t v = 0; return at + 4 <= elf.size() ? (std::memcpy(&v, elf.data() + at, 4), v) : 0; };
    const std::uint32_t head = word(28), from = word(head + 4), to = word(head + 8), size = word(head + 16);
    if (elf.size() != kProgram || word(0) != 0x464C457F || to != 0x00100000 || size > elf.size() || from > elf.size() - size) return false;
    g_ram = ps2::second::memory();
    std::memcpy(g_ram + to, elf.data() + from, size);
    ps2::second::start(kGlobals, kStack);
    // Every emitter is seen by the camera; and a picture's number is its place in FX.PRT, with no pack to look it up in.
    constexpr std::uint32_t kAll[] = {0x24020001, 0xAC820124, 0x3C033F80, 0x03E00008, 0xAC830144}, kNumber[] = {0x30A2FFFF, 0x34060000 | kFirstPicture, 0x03E00008, 0x00461021};
    for (std::uint32_t i = 0; i < 5; ++i) put(kSeen + 4 * i, kAll[i]);
    for (std::uint32_t i = 0; i < 4; ++i) put(kLookUp + 4 * i, kNumber[i]);
    call(kPool, {kHeap, 0x002F5E10, 0x0153D9C0});
    call(kSines, {});
    put(kList + 0x24, kCamera), put(kLights, kList), put(kBlade, kNode), put(kNode + 0x58, 0xFFFFFFFE);
    call(kSwordLights, {kLights});
    return g_ram && get(kLights + 0x1D8);
}
}  // namespace

bool ready() {
    static const bool once = [] {
        std::FILE *in = sword::g_file.empty() ? nullptr : ps2::os::open(sword::g_file + ".elf", "rb");
        if (!in) return false;
        const bool good = build(in);
        std::fclose(in);
        std::fprintf(stderr, "[sword] the first game's code: %s, %u emitters\n", good ? "ready" : "failed", good ? static_cast<unsigned>(list().size()) : 0);
        return good;
    }();
    return once && g_ram;
}

void sword(int kind, const std::array<float, 16> &blade) {
    if (!ready()) return;
    const auto node = get(kBlade);
    if (kind != g_kind) g_kind = kind, call(kEnchant, {kLights, node, kind ? static_cast<std::uint32_t>(kind) : 1u, kind ? 1u : 0u});
    if (!kind || !g_ram) return;
    std::memcpy(g_ram + kRoom, blade.data(), 64);
    for (std::uint32_t i = 0, n = std::min(get(node + 0x48), 16u), at = get(node + 0x50); g_ram && i < n; ++i)
        if (const auto e = get(at + 4 * i)) call(get(get(e) + 0x14), {e, kRoom});
}

Emitter tail(V at, V way, int n, float size, float end, float reach, float speed, Color c, bool light) {
    if (!ready()) return 0;
    put(kRoom, {at.x, at.y, at.z, 1, c.r, c.g, c.b, c.a, 0, 0, 0, 0, way.x, way.y, way.z, 0});
    return show(call(kTail, {kList, static_cast<std::uint32_t>(n), kRoom, kRoom + 16, kRoom + 32, kRoom + 48, 0, light}, {size, end, reach, speed}));
}
Emitter cloud(V at, Color c) {
    if (!ready()) return 0;
    put(kRoom, {at.x, at.y, at.z, 1, c.r, c.g, c.b, c.a});
    return show(call(kCloud, {kList, 60, kRoom, kRoom + 16, 1}, {.3f, 0, .25f, 0, 100}), 0xD);
}
Emitter halo(V at, Color c) {
    if (!ready()) return 0;
    put(kRoom, {0, 0, 0, 1, c.r, c.g, c.b, c.a});  // from what carries it: place() adds where that is
    const auto e = show(call(kHalo, {kList, kRoom, kRoom + 16, 0}, {3, 1, .25f}));
    place(e, at);
    return e;
}
void burst(V at, int n, float size, float reach, float speed, Color c, int picture, bool grows, bool smoke) {
    if (!ready()) return;
    put(kRoom, {at.x, at.y, at.z, 1, c.r, c.g, c.b, c.a, 0, 0, 0, 0});
    put(kStack, grows);  // the ninth, by the stack
    show(call(kBurst, {kList, static_cast<std::uint32_t>(n), kRoom, kRoom + 16, kRoom + 32, !smoke, smoke ? 0x46u : 0x48u, 1}, {size, reach, speed, 0}), picture);
}
void landing(V feet, Color c, float drift) {
    if (!ready()) return;
    put(kRoom, {feet.x, feet.y + 1.84f, feet.z, 1, c.r, c.g, c.b, c.a});
    call(kLanding, {kLights, kRoom, kRoom + 16, 1}, {1.5f, 7.361f, 7.361f, 75, drift});
}
Emitter fan(V at, V to) {
    if (!ready()) return 0;
    put(kRoom, {at.x, at.y, at.z, 1, to.x, to.y, to.z, 1, .2f, .5f, .7f, .3f, .2f, .5f, .7f, 0});
    return show(call(kFan, {kList, 200, kRoom, kRoom + 16, kRoom + 32, kRoom + 48, 0x48}, {.1f, 3, 60, 600}), 0x1D);
}
void place(Emitter e, V at) {
    if (!e || !ready()) return;
    put(kRoom, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, at.x, at.y, at.z, 1});
    call(get(get(e) + 0x14), {e, kRoom});
}
void stop(Emitter e) {
    if (e && ready()) call(kRemove, {kList, e});
}
void ends(Emitter e) {  // 0x194B30: it gives out no more, and what is in the air goes out by itself
    if (e && ready()) call(get(get(e) + 0x24), {e});
}
void step(V eye) {
    if (!ready()) return;
    g_eye = eye;
    call(kStep, {kList, 0});
}

void each(const std::function<void(int, std::uint32_t, const std::array<float, 8> &)> &draw) {
    if (!ready()) return;
    for (const auto e : list()) {
        if (!(get(e + 0xA0) >> 8 & 0xFF) || !get(e + 0x124)) continue;
        const int picture = static_cast<int>(get(e + 0x10) & 0xFFFF) - static_cast<int>(kFirstPicture);
        const auto n = std::min(get(e + 4), 1024u), bits = get(e + 8), mix = get(e + 0xA8);
        const bool halo = get(e) == kHaloClass;
        std::array<float, 16> m;
        std::memcpy(m.data(), g_ram + (e & (kSize - 4)) + 0xC0, 64);
        const float size = getf(e + 0x13C), light = getf(e + 0x144);
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto at = bits + 32 * i;
            const float x = getf(at), y = getf(at + 4), z = getf(at + 8), a = static_cast<float>(get(at + 28)) * light;
            if (getf(at + 12) <= (get(e) == kFanClass ? .101f : 0) || a < 1) continue;  // a flake as it is born, .1 wide: some twenty in one place made a bright dot
            std::array<float, 8> out{x * m[0] + y * m[4] + z * m[8] + m[12], x * m[1] + y * m[5] + z * m[9] + m[13], x * m[2] + y * m[6] + z * m[10] + m[14], getf(at + 12) * size};
            if (halo) {  // 0x17FBF0: two units nearer to the camera
                const V way{g_eye.x - x, g_eye.y - y, g_eye.z - z};
                const float far = std::max(std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z), .01f);
                out[0] = x + 2 * way.x / far, out[1] = y + 2 * way.y / far, out[2] = z + 2 * way.z / far;
            }
            for (std::uint32_t c = 0; c < 3; ++c) out[4 + c] = static_cast<float>(std::min(get(at + 16 + 4 * c), 255u));
            out[7] = std::min(a, 128.f);
            draw(picture, mix, out);
        }
    }
}
}  // namespace maximo::first
