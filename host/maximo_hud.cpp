#include "maximo_hud.hpp"
#include "maximo_sword.hpp"
#include "maximo_sword_hud.hpp"

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace maximo::hud {
namespace {

// SLES_517.59 PAL (ReverseEngineering/HUD/HUD-INVESTIGACAO-01.md, -02.md, -04.md).
constexpr std::uint32_t kInterface = 0x00345410;            // gInterface (s3 in Interface::Render)
constexpr std::uint32_t kScreenMatrix = kInterface + 0x00;  // A: HUD units -> GS pixels (m00 = pixels per unit)
constexpr std::uint32_t kViewMatrix = kInterface + 0x40;    // B: HUD view, m00 = 0.75 in 16:9 (patches.txt, place 2)
constexpr std::uint32_t kSceneRoot = kInterface + 0x1c4;    // root of the HUD scene, rendered at 0x00146F1C
// SceneNode and its subclass (digit clones, parts of the bars): same Render (0x001935d0) and Draw (0x00195780).
constexpr std::uint32_t kSceneNodeVtable = 0x002b4a40, kSceneNodeCloneVtable = 0x002b4a80;
constexpr std::uint32_t kApply = 0x00146f00, kRestore = 0x00146f28;
constexpr float kHalfWidthPixels = 320.0f;                  // half of the 640-pixel GS frame the HUD is laid out on

// SceneNode fields: children count and array, world matrix (its translation x at +0x70).
constexpr std::uint32_t kChildCount = 0x14, kChildren = 0x1c, kNameHash = 0x08, kWorld = 0x40, kWorldX = 0x70;
constexpr std::size_t kMaxNodes = 1024;
constexpr unsigned kMaxDepth = 16;

enum class Anchor { left, right, center };

float anchor_value(Anchor a) {
    switch (a) {
    case Anchor::left: return kLayout.left;
    case Anchor::right: return kLayout.right;
    default: return kLayout.center;
    }
}

// The widgets in gInterface: model at widget+0x4; the HudFx (0x22c) also owns the nodes at widget+0x10..+0x1c.
struct Widget {
    std::uint32_t offset;
    Anchor anchor;
    bool extra_nodes;
    float edge = 1.0f;  // where it stays put when its size changes: 1 the top of the screen, -1 the bottom; 0: it keeps its size
};
constexpr std::uint32_t kHudCombo = 0x290, kMeterBlocks = 0x1cc, kMeter = 0x1dc, kHudFx = 0x22c;
constexpr std::array<Widget, 11> kWidgets{{
    {kMeterBlocks, Anchor::left, false},    // HudMeterBlocks (segmented bar by the portrait)
    {kMeter, Anchor::left, false},    // HudMeter
    {0x1ec, Anchor::right, false},   // counter (souls)
    {0x1fc, Anchor::right, false},   // counter (Koins)
    {0x20c, Anchor::right, false},   // counter (lives)
    {0x21c, Anchor::right, false},   // counter (key)
    {kHudFx, Anchor::left, true},     // HudFx: portrait / emblem
    {0x250, Anchor::center, false, -1.0f},  // HudBossMeter: the boss's health, across the middle of the screen
    {0x270, Anchor::center, false, -1.0f},  // HudBossMeter: Tinker's health, in the same place
    {kHudCombo, Anchor::left, false},    // HudCombo: the hits and their word
    {0x2e8, Anchor::center, false, 0.0f},  // cursor of the menus, which keeps its size
}};

float f32(std::uint32_t address) { return std::bit_cast<float>(ps2::ld32(address)); }

bool ram_pointer(std::uint32_t p) { return p >= 0x00100000u && p < 0x02000000u && (p & 3u) == 0; }
bool scene_node(std::uint32_t p) {
    if (!ram_pointer(p)) return false;
    const std::uint32_t vtable = ps2::ld32(p);
    return vtable == kSceneNodeVtable || vtable == kSceneNodeCloneVtable;
}

const char *env(const char *name) { return std::getenv(name); }
bool enabled() {
    static const bool on = [] { const char *v = env("PS2_MAXIMO_HUD_ANCHOR"); return !(v && v[0] == '0'); }();
    return on;
}
// Diagnostics (off by default). PS2_MAXIMO_HUD_TRACE=1: one line per frame for the first frames and whenever the counts
// change. PS2_MAXIMO_HUD_TRACE=2: also every moved node, on the first traced frame only.
int trace_level() {
    static const int level = [] { const char *v = env("PS2_MAXIMO_HUD_TRACE"); return v ? std::atoi(v) : 0; }();
    return level;
}

struct Moved {
    std::uint32_t address;  // in a node's world matrix
    std::uint32_t original;
    std::uint32_t written;
};

struct State {
    std::vector<Moved> moved;
    std::vector<std::uint32_t> visited;
    unsigned widgets = 0, shared = 0, restored = 0, changed = 0;
    float dx = 0.0f;
    unsigned frames_traced = 0;
    unsigned last_moved = ~0u, last_shared = ~0u, last_widgets = ~0u;
} g_state;

bool seen(std::uint32_t node) {
    for (std::uint32_t v : g_state.visited)
        if (v == node) return true;
    return false;
}

// What happens to a world matrix: its x and y times `size`, then plus x and y.
struct Move {
    float size, x, y;
    bool none() const { return size == 1.0f && x == 0.0f && y == 0.0f; }
};

void change(std::uint32_t at, float by, float plus) {
    const std::uint32_t original = ps2::ld32(at), written = std::bit_cast<std::uint32_t>(std::bit_cast<float>(original) * by + plus);
    ps2::st32(at, written);
    g_state.moved.push_back({at, original, written});
}

void move_node(std::uint32_t node, const Move &m) {
    if (m.size != 1.0f) {
        for (std::uint32_t row = 0; row < 3; ++row)
            for (std::uint32_t column = 0; column < 2; ++column) change(node + kWorld + 16 * row + 4 * column, m.size, 0);
    }
    if (m.size != 1.0f || m.y != 0.0f) change(node + kWorldX + 4, m.size, m.y);
    change(node + kWorldX, m.size, m.x);
}

void move_tree(std::uint32_t node, const Move &m, unsigned depth) {
    if (!scene_node(node) || depth > kMaxDepth) return;
    if (seen(node)) {
        ++g_state.shared;
        return;
    }
    if (g_state.visited.size() >= kMaxNodes) return;
    g_state.visited.push_back(node);
    move_node(node, m);
    const std::uint32_t count = ps2::ld32(node + kChildCount);
    const std::uint32_t children = ps2::ld32(node + kChildren);
    if (count == 0 || count > 256 || !ram_pointer(children)) return;
    for (std::uint32_t i = 0; i < count; ++i) move_tree(ps2::ld32(children + 4 * i), m, depth + 1);
}

// The direct child of the HUD scene root that has `node` among its children; 0 when there is none.
std::uint32_t parent_in_scene(std::uint32_t node) {
    const std::uint32_t root = ps2::ld32(kSceneRoot);
    const std::uint32_t count = ps2::ld32(root + kChildCount), children = ps2::ld32(root + kChildren);
    if (!scene_node(root) || count == 0 || count > 256 || !ram_pointer(children)) return 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t top = ps2::ld32(children + 4 * i);
        if (!scene_node(top)) continue;
        const std::uint32_t n = ps2::ld32(top + kChildCount), list = ps2::ld32(top + kChildren);
        if (n == 0 || n > 256 || !ram_pointer(list)) continue;
        for (std::uint32_t j = 0; j < n; ++j)
            if (ps2::ld32(list + 4 * j) == node) return top;
    }
    return 0;
}

// Puts back every value written by apply that nothing else has changed since (a node that was recomposed in between
// keeps its new matrix).
void restore() {
    for (auto it = g_state.moved.rbegin(); it != g_state.moved.rend(); ++it) {
        if (ps2::ld32(it->address) == it->written) {
            ps2::st32(it->address, it->original);
            ++g_state.restored;
        } else {
            ++g_state.changed;
        }
    }
    g_state.moved.clear();
}

void report() {
    const int level = trace_level();
    if (level <= 0) return;
    const unsigned moved = static_cast<unsigned>(g_state.visited.size());
    const bool changed = moved != g_state.last_moved || g_state.shared != g_state.last_shared || g_state.widgets != g_state.last_widgets;
    if (g_state.frames_traced >= 8 && !changed) return;
    std::fprintf(stderr, "[hud] f=%llu widgets=%u moved=%u shared=%u dx=%g restored(before)=%u changed(before)=%u\n",
                 static_cast<unsigned long long>(ps2::frame_count()), g_state.widgets, moved, g_state.shared, g_state.dx,
                 g_state.restored, g_state.changed);
    g_state.restored = g_state.changed = 0;
    if (level >= 2 && g_state.frames_traced == 0)
        for (const Moved &m : g_state.moved)
            std::fprintf(stderr, "[hud]   at %08x %g -> %g\n", m.address, std::bit_cast<float>(m.original),
                         std::bit_cast<float>(m.written));
    ++g_state.frames_traced;
    g_state.last_moved = moved;
    g_state.last_shared = g_state.shared;
    g_state.last_widgets = g_state.widgets;
}

// The move of one anchor unit, in HUD world units (before B), or 0 when the HUD is not in the anchored 16:9 layout.
float anchor_unit() {
    if (!enabled() || !ps2::widescreen()) return 0.0f;
    const float scale = f32(kViewMatrix);
    const float pixels_per_unit = f32(kScreenMatrix);
    if (std::fabs(scale - kLayout.scale_x) > 1e-6f || !(pixels_per_unit > 0.0f)) return 0.0f;
    // Screen move anchor * half width * (1 - scale), taken back through B's scale: the world matrices are before B.
    return (kHalfWidthPixels / pixels_per_unit) * (1.0f - scale) / scale;
}

float anchor_unit(const ps2::Cpu &cpu) { return cpu.r[19].w[0] == kInterface && ram_pointer(ps2::ld32(kSceneRoot)) ? anchor_unit() : 0.0f; }

constexpr std::uint32_t kPauseOrInventory = 0x0032d1ec, kInventoryChoice = 0x00345738, kInventoryCursor = kInterface + 0x320;

// Where a widget goes: to its side of the 16:9 screen, then its size, with its corner of the screen (the middle of the top or bottom
// edge for a centred one) staying where it is.
Move widget_move(const ps2::Cpu &cpu, const Widget &w) {
    Move move{1.0f, anchor_value(w.anchor) * anchor_unit(cpu), 0.0f};
    const bool taken = swordhud::replaces() && (w.offset == kMeterBlocks || w.offset == kMeter || w.offset == kHudFx);
    if (((g_hidden.load(std::memory_order_relaxed) && ps2::ld32(kPauseOrInventory) != 2) || taken) && enabled() && cpu.r[19].w[0] == kInterface && ram_pointer(ps2::ld32(kSceneRoot)))
        return {1.0f, 10000.0f, 0.0f};  // far beside the screen
    float size = g_size.load(std::memory_order_relaxed) / 100.0f;
    const float view = f32(kViewMatrix), pixels_per_unit = f32(kScreenMatrix);
    if (size == 1.0f || w.edge == 0.0f || !enabled() || cpu.r[19].w[0] != kInterface || ps2::ld32(kPauseOrInventory) == 2 || !(view > 0.0f) ||
        !(pixels_per_unit > 0.0f) || !ram_pointer(ps2::ld32(kSceneRoot))) return move;
    const float half_width = kHalfWidthPixels / pixels_per_unit;
    const float chosen = size;
    if (w.edge < 0.0f) size = std::min(size, 1.15f / view);                 // the bosses' bar is nearly as wide as a 4:3 screen
    if (w.anchor == Anchor::right) size = std::min(size, 1.1f / view);      // four counters side by side, up to the word PAUSE
    const float side = anchor_value(w.anchor) / view;
    move.size = size;
    move.x = move.x * size + side * half_width * (1.0f - size);
    move.y = w.edge * half_width * 0.75f * (1.0f - size);
    if (w.anchor == Anchor::right && chosen * view > 1.0f) move.y -= 4.5f * chosen;  // no room beside a full health bar: under it
    return move;
}

// The ring of the charged ability (HUD-FIX-06): 40 sprites around the emblem, an effect of its own (class 0x002b6d10, render
// layer 3) that HudFx keeps at widget+0x20. It is not a SceneNode of the HUD scene: Interface::Render draws it after the HUD
// flush, with 0x001bba10 (layer 3) and then 0x001869a0 (layer 3), which loads its model matrix (node+0x40, identity, never
// recomposed). Its points are fixed around the emblem's 4:3 place, so in 16:9 it is moved with the emblem, around that draw only.
constexpr std::uint32_t kRingApply = 0x00147008, kRingRestore = 0x00147030;  // after 0x001bba10 / where both paths meet again
constexpr std::uint32_t kHudFxRing = 0x20, kRingVtable = 0x002b6d10, kRingLayer = 0xd4, kRingSprite = 0xa0;

// The sprites do not follow the matrix: closer together at the same size, their lights would add up brighter. This frame's list of them
// (node+0x08, 0x20 bytes each, the size at +0x0c) was just made from the size at node+0xa0, and is made again for the next frame.
void resize_sprites(std::uint32_t node, float by) {
    const std::uint32_t count = ps2::ld32(node + 0x04), list = ps2::ld32(node + 0x08) & 0x1fffffffu, size = ps2::ld32(node + kRingSprite);
    if (!ram_pointer(list) || count > 256) return;
    for (std::uint32_t at = list + 0x0c; at < list + 0x20 * count; at += 0x20)
        if (ps2::ld32(at) == size) ps2::st32(at, std::bit_cast<std::uint32_t>(std::bit_cast<float>(size) * by));
}

void ring_apply(const ps2::Cpu &cpu) {
    if (!g_state.moved.empty()) restore();  // a restore that never came (a state was loaded in between)
    const std::uint32_t node = ps2::ld32(kInterface + kHudFx + kHudFxRing);
    if (!ram_pointer(node) || ps2::ld32(node) != kRingVtable || ps2::ld32(node + kRingLayer) != 3) return;
    for (const Widget &w : kWidgets) {
        if (w.offset != kHudFx) continue;  // the ring goes where the emblem goes
        const Move move = widget_move(cpu, w);
        if (move.none()) return;
        move_node(node, move);
        if (move.size != 1.0f) resize_sprites(node, move.size);
        static unsigned traced = 0;
        if (trace_level() > 0 && ++traced <= 4)
            std::fprintf(stderr, "[hud] f=%llu ring %08x x %g -> %g\n", static_cast<unsigned long long>(ps2::frame_count()), node,
                         std::bit_cast<float>(g_state.moved.back().original), std::bit_cast<float>(g_state.moved.back().written));
    }
}

// The menus' backgrounds only reach the edges of a 4:3 screen: in 16:9 they are drawn larger, and the logo, the lists and the
// icons stay as they are. Scene nodes by the hash of their name (+0x08), read from saved states of the title and the inventory.
struct Background {
    std::uint32_t hash;
    float size;
    float still;  // the height that does not move, in HUD units (0 is the middle of the screen)
    bool tree;    // with everything that hangs from it
};
constexpr Background kBackgrounds[] = {
    {0x28cbcdc0, 1.34f, 0, false},                                 // title: the sky
    {0x9fdfeb6d, 1.34f, 0, true}, {0x518e3ea5, 1.34f, 0, true},    // title: the meteors
    {0x502b9713, 1.34f, 0, true}, {0x5453cb11, 1.34f, 0, true}, {0x55f662a7, 1.34f, 0, true},
    {0x1b7e0a02, 1.15f, -13.3f, true},                             // title: the army, up from the line of the menu's text
    {0x7bdfb173, 1.2f, 0, false}, {0xca435c86, 1.2f, 0, false},    // inventory: the two halves of the background
};

void enlarge(std::uint32_t node, const Background &b, unsigned depth) {
    if (!scene_node(node) || depth > kMaxDepth || g_state.moved.size() > 8 * kMaxNodes) return;
    for (std::uint32_t row = 0; row < 4; ++row) {
        change(node + kWorld + 16 * row, b.size, 0);
        change(node + kWorld + 16 * row + 4, b.size, row == 3 ? b.still * (1 - b.size) : 0);
    }
    const std::uint32_t count = ps2::ld32(node + kChildCount), children = ps2::ld32(node + kChildren);
    if (!b.tree || count == 0 || count > 256 || !ram_pointer(children)) return;
    for (std::uint32_t i = 0; i < count; ++i) enlarge(ps2::ld32(children + 4 * i), b, depth + 1);
}

void enlarge_backgrounds(std::uint32_t node, unsigned depth) {
    if (!scene_node(node) || depth > 4) return;
    for (const Background &b : kBackgrounds)
        if (ps2::ld32(node + kNameHash) == b.hash) enlarge(node, b, 0);
    const std::uint32_t count = ps2::ld32(node + kChildCount), children = ps2::ld32(node + kChildren);
    if (count == 0 || count > 256 || !ram_pointer(children)) return;
    for (std::uint32_t i = 0; i < count; ++i) enlarge_backgrounds(ps2::ld32(children + 4 * i), depth + 1);
}

// The map's chest and memory card (pBonusIcon and pSaveIcon in MapScreen, 0x0013AD00) are at the two sides of a 4:3 screen. They are not in
// the HUD scene, which the map does not have, but among the Interface's own layers (AddMeshLayer), rendered right after it.
// They stay where they are put: the game places the card once, and the chest every frame (maximo::options::map_chest).
constexpr std::uint32_t kMapChest = 0x253cdd7d, kMapCard = 0xe5353136, kLayerCount = kInterface + 0x404, kLayers = kInterface + 0x40c;

void map_apply(const ps2::Cpu &cpu) {
    if (cpu.r[19].w[0] != kInterface) return;
    const std::uint32_t count = ps2::ld32(kLayerCount), layers = ps2::ld32(kLayers);
    if (count > 256 || !ram_pointer(layers)) return;
    g_state.visited.clear();
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t node = ps2::ld32(layers + 4 * i);
        if (!scene_node(node)) continue;
        const std::uint32_t name = ps2::ld32(node + kNameHash);
        if (name != kMapChest && name != kMapCard) continue;
        const bool right = name == kMapCard;
        const float by = (right ? 30.0f : -30.0f) + side_move(right) - f32(node + kWorldX);
        if (std::fabs(by) > 0.001f) move_tree(node, {1.0f, by, 0.0f}, 0);
    }
    g_state.moved.clear();  // nothing to put back
}

// What the sword's HUD shows (maximo_sword_hud.cpp): the numbers that the game's own bars are showing, which follow the real ones a little at a time.
void tell_sword_hud(const ps2::Cpu &cpu) {
    if (!swordhud::g_on.load(std::memory_order_relaxed)) return;
    constexpr std::uint32_t kProfile = 0x00307fc8, kShown = 0x0c, kBlocks = 0x0c, kParts = 0x38;  // variables 2 and 13 of the player
    const auto profile = ps2::ld32(kProfile);
    const auto value = [](std::uint32_t widget) { return static_cast<int>(static_cast<std::int16_t>(ps2::ld16(kInterface + widget + kShown))); };
    swordhud::Now now;
    // r2: the HUD's scene is drawn in this frame
    now.shown = enabled() && (!g_hidden.load(std::memory_order_relaxed) || ps2::ld32(kPauseOrInventory) == 2) && cpu.r[19].w[0] == kInterface && cpu.r[2].w[0] != 0 &&
                ram_pointer(profile) && scene_node(ps2::ld32(kInterface + kMeterBlocks + 4));
    if (now.shown) {
        now.life = std::max(value(kMeterBlocks), 0), now.power = std::max(value(kMeter), 0), now.charge = std::clamp(value(kHudFx), 0, 40);
        now.blocks = std::clamp(static_cast<int>(ps2::ld32(profile + kBlocks)), 1, 9), now.parts = std::clamp(static_cast<int>(ps2::ld32(profile + kParts)), 0, 9);
        static int frames = 0;
        if (ps2::ld32(kPauseOrInventory) == 0) ++frames;
        now.step = frames / 4 & 0xffff;
        // The game's fader (Interface + 0x418: speed, alpha now, alpha at the end; the colour's number at + 0x426).
        constexpr std::uint32_t kFader = kInterface + 0x418, kColours = 32632;  // below gp, three bytes for each
        now.fade = static_cast<int>(std::clamp(f32(kFader + 4) * 255 / 128, 0.0f, 255.0f));  // 128 covers all of the picture
        if (now.fade) {
            const auto colour = cpu.r[28].w[0] - kColours + 3 * (ps2::ld8(kFader + 0xe) & 1);
            now.fade_colour = ps2::ld8(colour) | ps2::ld8(colour + 1) << 8 | ps2::ld8(colour + 2) << 16;
        }
        if (sword::in_hand()) now.element = sword::element(), now.units = sword::units();
    }
    // The picture of this frame is on the screen some frames later, and the HUD goes over it at once: it waits as long.
    constexpr unsigned kLate = 3;  // measured on a fade of the screen
    static std::array<swordhud::Now, 8> late;
    static unsigned turn = 0;
    late[turn % late.size()] = now;
    now = late[(turn++ - kLate) % late.size()];
    const std::scoped_lock lock(swordhud::g_mutex);
    swordhud::g_now = now, swordhud::g_frame = ps2::frames_run();
}

void apply(const ps2::Cpu &cpu) {
    if (!g_state.moved.empty()) restore();  // a restore that never came (a state was loaded in between)
    tell_sword_hud(cpu);
    const float unit = anchor_unit(cpu);
    g_state.visited.clear();
    g_state.widgets = g_state.shared = 0;
    for (const Widget &w : kWidgets) {
        Move move = widget_move(cpu, w);
        if (w.offset == kHudCombo && sword::in_hand() && !swordhud::replaces()) move.y -= 6.5f * move.size;  // the medal of the enchantment is in its place
        if (move.none()) continue;
        const std::uint32_t widget = kInterface + w.offset;
        const std::uint32_t root = ps2::ld32(widget + 4);
        if (!scene_node(root)) continue;
        ++g_state.widgets;
        g_state.dx = move.x;
        move_tree(root, move, 0);
        if (w.extra_nodes) {
            // The HudFx nodes at widget+0x10..+0x1c hang from a node of their own under the scene root (the emblem, with
            // its mesh): move that node with all of them.
            const std::uint32_t first = ps2::ld32(widget + 0x10);
            const std::uint32_t parent = scene_node(first) ? parent_in_scene(first) : 0;
            if (parent) move_tree(parent, move, 0);
            for (std::uint32_t o = 0x10; o <= 0x1c; o += 4) {
                const std::uint32_t node = ps2::ld32(widget + o);
                if (!seen(node)) move_tree(node, move, 0);
            }
        }
    }
    if (unit == 0.0f) return;  // the rest is for 16:9
    // the inventory's cursor on a counter (31 to 35: maximo_menu_mouse.cpp) goes with the counters
    if (ps2::ld32(kPauseOrInventory) == 2 && ps2::ld32(kInventoryChoice) - 31u <= 4u)
        move_tree(ps2::ld32(kInventoryCursor), {1.0f, kLayout.right * unit, 0.0f}, 0);
    enlarge_backgrounds(ps2::ld32(kSceneRoot), 0);
    g_state.dx = unit;
    report();
}

}  // namespace

float side_move(bool right) { return (right ? kLayout.right : kLayout.left) * anchor_unit(); }

bool anchor_point(ps2::Cpu &cpu, std::uint32_t, std::uint32_t site) {
    if (site == kApply) apply(cpu);
    else if (site == kRingApply) ring_apply(cpu);  // puts the map's pictures back first
    else {
        if (!g_state.moved.empty()) restore();
        if (site == kRestore) map_apply(cpu);
    }
    return false;
}

}  // namespace maximo::hud
