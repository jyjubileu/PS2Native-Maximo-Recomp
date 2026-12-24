#pragma once

#include <cstdint>

namespace ps2 {
struct Cpu;
}

namespace maximo::hud {

// Layout of the in-game HUD of SLES_517.59 PAL when the screen is 16:9 (ReverseEngineering/HUD/HUD-INVESTIGACAO-02.md, -04.md).
// The 16:9 patch keeps the HUD at its 4:3 size by scaling the HUD view matrix B (0x00345450, m00) by scale_x; the widgets
// that sit by a side of the screen are then moved by anchor * (half width of the HUD) * (1 - scale_x) on the screen, which
// puts them as far from the 16:9 edge as they were from the 4:3 edge. left/right/center are those anchors, in units of that
// distance.
struct AnchorLayout {
    float scale_x;
    float left;
    float right;
    float center;
};
inline constexpr AnchorLayout kLayout{0.75f, -1.0f, 1.0f, 0.0f};
// How far the counters at the top right go, in the 640 pixels across the 4:3 box of the menus.
inline constexpr double kCounterShift = kLayout.right * 320.0 * (1.0 - kLayout.scale_x) / kLayout.scale_x;

// Called by the generated code of Interface::Render (0x00146D00, cmake/maximo-hud-anchor.cmake) at 0x00146F00, just before
// the HUD scene root is rendered (SceneNode::Render copies every node's world matrix, node+0x40, into the render list), and
// at 0x00146F28, where the paths with and without that render meet again. The first moves the world matrices of the anchored
// widgets, the second puts every one of them back. No guest code is called; always returns false.
bool anchor_point(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t site);

}  // namespace maximo::hud
