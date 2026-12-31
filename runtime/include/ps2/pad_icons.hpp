#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

// The buttons of an Xbox controller, drawn over the PlayStation's in Maximo's font (512x256 texels, SLES_517.59; the same places in
// every language of the disc). The renderer paints them on its own copy of the texture: the game's memory never changes.
namespace ps2::pad_icons {

inline std::atomic<bool> g_on{false};           // what the player should see now (host/window.cpp)
inline std::atomic<bool> g_drawn{false};        // the same, taken up by the renderer between two pictures
inline std::atomic<std::uint64_t> g_font{0};    // the hash of the font's pixels, as in a PCSX2 texture pack; 0: not known

enum Icon { kA, kB, kX, kY, kLB, kRB, kLT, kRT, kIcons };
struct Cell { int x, y, w, h; };
inline constexpr int kFontWidth = 512, kFontHeight = 256;
inline constexpr Cell kCells[kIcons] = {{86, 96, 26, 26}, {161, 93, 26, 26}, {136, 101, 26, 26}, {111, 101, 26, 26},   // cross, circle, square, triangle
                                        {186, 94, 23, 20}, {230, 104, 23, 20}, {208, 94, 23, 20}, {252, 113, 23, 20}};  // L1, R1, L2, R2

struct Colour { float r, g, b, a; };  // 0 to 1, not premultiplied

namespace detail {
struct Line { float x0, y0, x1, y1; };
struct Letter { int count; Line lines[11]; };
// In a box from -1 to 1, y down.
inline constexpr Letter kLetterA{3, {{-.66f, .8f, 0, -.8f}, {0, -.8f, .66f, .8f}, {-.4f, .28f, .4f, .28f}}};
inline constexpr Letter kLetterB{11, {{-.52f, -.8f, -.52f, .8f}, {-.52f, -.8f, .12f, -.8f}, {.12f, -.8f, .42f, -.6f}, {.42f, -.6f, .42f, -.27f}, {.42f, -.27f, .12f, -.06f},
                                      {-.52f, -.06f, .12f, -.06f}, {.12f, -.06f, .54f, .16f}, {.54f, .16f, .54f, .56f}, {.54f, .56f, .2f, .8f}, {.2f, .8f, -.52f, .8f}, {-.52f, .8f, -.52f, .8f}}};
inline constexpr Letter kLetterX{2, {{-.6f, -.8f, .6f, .8f}, {.6f, -.8f, -.6f, .8f}}};
inline constexpr Letter kLetterY{3, {{-.62f, -.8f, 0, .02f}, {.62f, -.8f, 0, .02f}, {0, .02f, 0, .8f}}};
inline constexpr Letter kLetterL{2, {{-.45f, -.8f, -.45f, .8f}, {-.45f, .8f, .5f, .8f}}};
inline constexpr Letter kLetterR{7, {{-.52f, -.8f, -.52f, .8f}, {-.52f, -.8f, .14f, -.8f}, {.14f, -.8f, .48f, -.56f}, {.48f, -.56f, .48f, -.22f}, {.48f, -.22f, .14f, 0}, {-.52f, 0, .14f, 0}, {.05f, 0, .55f, .8f}}};
inline constexpr Letter kLetterT{2, {{-.6f, -.8f, .6f, -.8f}, {0, -.8f, 0, .8f}}};

inline float distance(const Letter &letter, float x, float y) {
    float best = 1e9f;
    for (int i = 0; i < letter.count; ++i) {
        const Line &l = letter.lines[i];
        const float dx = l.x1 - l.x0, dy = l.y1 - l.y0, length = dx * dx + dy * dy;
        const float t = length > 0 ? std::clamp(((x - l.x0) * dx + (y - l.y0) * dy) / length, 0.0f, 1.0f) : 0.0f;
        best = std::min(best, std::hypot(x - l.x0 - t * dx, y - l.y0 - t * dy));
    }
    return best;
}
}  // namespace detail

// The colour of an icon at a point of its cell, in texels; `pixel` is the size of the pixel it is for, in texels (its edges fade over one).
inline Colour at(int icon, float x, float y, float pixel) {
    using namespace detail;
    const auto inside = [&](float distance) { return std::clamp(0.5f - distance / pixel, 0.0f, 1.0f); };
    const Cell &cell = kCells[icon];
    x -= cell.w * 0.5f, y -= cell.h * 0.5f;
    float shape, edge, ink;
    Colour letter;
    if (icon < kLB) {
        static constexpr const Letter *kLetters[] = {&kLetterA, &kLetterB, &kLetterX, &kLetterY};
        static constexpr Colour kColours[] = {{.42f, .82f, .22f, 1}, {.93f, .27f, .22f, 1}, {.24f, .56f, .98f, 1}, {1, .78f, .12f, 1}};
        const float d = std::hypot(x, y) - 11.6f;
        shape = inside(d), edge = inside(d + 1.3f), letter = kColours[icon];
        ink = inside((distance(*kLetters[icon], x / 7, y / 7)) * 7 - 1.65f);
    } else {
        const float qx = std::fabs(x) - 6.7f, qy = std::fabs(y) - 5.2f;  // a plate with round corners
        const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - 3.8f;
        shape = inside(d), edge = inside(d + 1.1f), letter = {.93f, .93f, .93f, 1};
        const bool left = icon == kLB || icon == kLT, trigger = icon == kLT || icon == kRT;
        ink = std::max(inside(distance(left ? kLetterL : kLetterR, (x + 4.4f) / 4.6f, y / 5.8f) * 5 - .95f),
                       inside(distance(trigger ? kLetterT : kLetterB, (x - 4.4f) / 4.6f, y / 5.8f) * 5 - .95f));
    }
    const float rim = .1f + .24f * edge;  // a dark line around a grey button, as the game's own
    const auto mix = [&](float to) { return rim + (to - rim) * ink; };
    return {mix(letter.r), mix(letter.g), mix(letter.b), shape};
}

// Over the whole font, `width` by `height` (512x256 or larger), as a PS2 texture: red in the low byte, 0x80 is full colour and opaque.
inline void paint(std::uint32_t *rgba, int width, int height) {
    const float sx = float(width) / kFontWidth, sy = float(height) / kFontHeight;
    for (int icon = 0; icon < kIcons; ++icon) {
        const Cell &c = kCells[icon];
        for (int v = int(c.y * sy); v < int((c.y + c.h) * sy); ++v)
            for (int u = int(c.x * sx); u < int((c.x + c.w) * sx); ++u) {
                const float x = (u + .5f) / sx - c.x, y = (v + .5f) / sy - c.y;
                if (x < .5f || y < .5f || x > c.w - .5f || y > c.h - .5f) continue;  // the cells share their outer texel
                const Colour p = at(icon, x, y, 1 / sx);
                // lighter than the texture's full colour: the game draws its texts, and the buttons in them, in grey
                const auto byte = [](float value) { return std::uint32_t(std::lround(value * 128)); };
                rgba[std::size_t(v) * width + u] = byte(p.r * 1.4f) | byte(p.g * 1.4f) << 8 | byte(p.b * 1.4f) << 16 | byte(p.a) << 24;
            }
    }
}

}  // namespace ps2::pad_icons
