#include "maximo_hud.hpp"

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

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
};
constexpr std::array<Widget, 11> kWidgets{{
    {0x1cc, Anchor::left, false},    // HudMeterBlocks (segmented bar by the portrait)
    {0x1dc, Anchor::left, false},    // HudMeter
    {0x1ec, Anchor::right, false},   // counter (souls)
    {0x1fc, Anchor::right, false},   // counter (Koins)
    {0x20c, Anchor::right, false},   // counter (lives)
    {0x21c, Anchor::right, false},   // counter (key)
    {0x22c, Anchor::left, true},     // HudFx: portrait / emblem
    {0x250, Anchor::center, false},  // HudBossMeter: the boss's health, across the middle of the screen
    {0x270, Anchor::center, false},  // HudBossMeter: Tinker's health, in the same place
    {0x290, Anchor::center, false},  // two-digit counter
    {0x2e8, Anchor::center, false},  // cursor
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
    std::uint32_t address;  // node + kWorldX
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

void move_tree(std::uint32_t node, float dx, unsigned depth) {
    if (!scene_node(node) || depth > kMaxDepth) return;
    if (seen(node)) {
        ++g_state.shared;
        return;
    }
    if (g_state.visited.size() >= kMaxNodes) return;
    g_state.visited.push_back(node);
    const std::uint32_t at = node + kWorldX;
    const std::uint32_t original = ps2::ld32(at);
    const std::uint32_t written = std::bit_cast<std::uint32_t>(std::bit_cast<float>(original) + dx);
    ps2::st32(at, written);
    g_state.moved.push_back({at, original, written});
    const std::uint32_t count = ps2::ld32(node + kChildCount);
    const std::uint32_t children = ps2::ld32(node + kChildren);
    if (count == 0 || count > 256 || !ram_pointer(children)) return;
    for (std::uint32_t i = 0; i < count; ++i) move_tree(ps2::ld32(children + 4 * i), dx, depth + 1);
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
            std::fprintf(stderr, "[hud]   node %08x x %g -> %g\n", m.address - kWorldX, std::bit_cast<float>(m.original),
                         std::bit_cast<float>(m.written));
    ++g_state.frames_traced;
    g_state.last_moved = moved;
    g_state.last_shared = g_state.shared;
    g_state.last_widgets = g_state.widgets;
}

// The move of one anchor unit, in HUD world units (before B), or 0 when the HUD is not in the anchored 16:9 layout.
float anchor_unit(const ps2::Cpu &cpu) {
    if (!enabled() || !ps2::widescreen() || cpu.r[19].w[0] != kInterface) return 0.0f;
    const float scale = f32(kViewMatrix);
    const float pixels_per_unit = f32(kScreenMatrix);
    if (std::fabs(scale - kLayout.scale_x) > 1e-6f || !(pixels_per_unit > 0.0f) || !ram_pointer(ps2::ld32(kSceneRoot))) return 0.0f;
    // Screen move anchor * half width * (1 - scale), taken back through B's scale: the world matrices are before B.
    return (kHalfWidthPixels / pixels_per_unit) * (1.0f - scale) / scale;
}

// The ring of the charged ability (HUD-FIX-06): 40 sprites around the emblem, an effect of its own (class 0x002b6d10, render
// layer 3) that HudFx keeps at widget+0x20. It is not a SceneNode of the HUD scene: Interface::Render draws it after the HUD
// flush, with 0x001bba10 (layer 3) and then 0x001869a0 (layer 3), which loads its model matrix (node+0x40, identity, never
// recomposed). Its points are fixed around the emblem's 4:3 place, so in 16:9 it is moved with the emblem, around that draw only.
constexpr std::uint32_t kRingApply = 0x00147008, kRingRestore = 0x00147030;  // after 0x001bba10 / where both paths meet again
constexpr std::uint32_t kHudFx = 0x22c, kHudFxRing = 0x20, kRingVtable = 0x002b6d10, kRingLayer = 0xd4;
struct Ring {
    bool moved = false;
    std::uint32_t address = 0, original = 0, written = 0;
    unsigned frames = 0;  // frames the ring was moved since the last trace line
} g_ring;

void ring_restore() {
    if (!g_ring.moved) return;
    if (ps2::ld32(g_ring.address) == g_ring.written) ps2::st32(g_ring.address, g_ring.original);
    g_ring.moved = false;
}

void ring_apply(const ps2::Cpu &cpu) {
    ring_restore();  // a restore that never came (a state was loaded in between)
    const float unit = anchor_unit(cpu);
    if (unit == 0.0f) return;
    const std::uint32_t node = ps2::ld32(kInterface + kHudFx + kHudFxRing);
    if (!ram_pointer(node) || ps2::ld32(node) != kRingVtable || ps2::ld32(node + kRingLayer) != 3) return;
    float anchor = 0.0f;
    for (const Widget &w : kWidgets)
        if (w.offset == kHudFx) anchor = anchor_value(w.anchor);  // the ring goes where the emblem goes
    if (anchor == 0.0f) return;
    g_ring.address = node + kWorldX;
    g_ring.original = ps2::ld32(g_ring.address);
    g_ring.written = std::bit_cast<std::uint32_t>(std::bit_cast<float>(g_ring.original) + anchor * unit);
    ps2::st32(g_ring.address, g_ring.written);
    g_ring.moved = true;
    if (trace_level() > 0 && ++g_ring.frames <= 4)
        std::fprintf(stderr, "[hud] f=%llu ring %08x x %g -> %g\n", static_cast<unsigned long long>(ps2::frame_count()), node,
                     std::bit_cast<float>(g_ring.original), std::bit_cast<float>(g_ring.written));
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
    const auto change = [](std::uint32_t at, float by, float plus) {
        const std::uint32_t original = ps2::ld32(at), written = std::bit_cast<std::uint32_t>(std::bit_cast<float>(original) * by + plus);
        ps2::st32(at, written);
        g_state.moved.push_back({at, original, written});
    };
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

constexpr std::uint32_t kPauseOrInventory = 0x0032d1ec, kInventoryChoice = 0x00345738, kInventoryCursor = kInterface + 0x320;

void apply(const ps2::Cpu &cpu) {
    if (!g_state.moved.empty()) restore();  // a restore that never came (a state was loaded in between)
    const float unit = anchor_unit(cpu);
    if (unit == 0.0f) return;

    g_state.visited.clear();
    g_state.widgets = g_state.shared = 0;
    for (const Widget &w : kWidgets) {
        const float anchor = anchor_value(w.anchor);
        if (anchor == 0.0f) continue;
        const std::uint32_t widget = kInterface + w.offset;
        const std::uint32_t root = ps2::ld32(widget + 4);
        if (!scene_node(root)) continue;
        ++g_state.widgets;
        g_state.dx = anchor * unit;
        move_tree(root, anchor * unit, 0);
        if (w.extra_nodes) {
            // The HudFx nodes at widget+0x10..+0x1c hang from a node of their own under the scene root (the emblem, with
            // its mesh): move that node with all of them.
            const std::uint32_t first = ps2::ld32(widget + 0x10);
            const std::uint32_t parent = scene_node(first) ? parent_in_scene(first) : 0;
            if (parent) move_tree(parent, anchor * unit, 0);
            for (std::uint32_t o = 0x10; o <= 0x1c; o += 4) {
                const std::uint32_t node = ps2::ld32(widget + o);
                if (!seen(node)) move_tree(node, anchor * unit, 0);
            }
        }
    }
    // the inventory's cursor on a counter (31 to 35: maximo_menu_mouse.cpp) goes with the counters
    if (ps2::ld32(kPauseOrInventory) == 2 && ps2::ld32(kInventoryChoice) - 31u <= 4u)
        move_tree(ps2::ld32(kInventoryCursor), kLayout.right * unit, 0);
    enlarge_backgrounds(ps2::ld32(kSceneRoot), 0);
    g_state.dx = unit;
    report();
}

}  // namespace

bool anchor_point(ps2::Cpu &cpu, std::uint32_t, std::uint32_t site) {
    if (site == kApply) apply(cpu);
    else if (site == kRestore && !g_state.moved.empty()) restore();
    else if (site == kRingApply) ring_apply(cpu);
    else if (site == kRingRestore) ring_restore();
    return false;
}

}  // namespace maximo::hud
