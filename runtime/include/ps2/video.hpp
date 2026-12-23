#pragma once
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// Bits 0-7 and 17 were picture choices that no longer exist (the presentation picks the clean picture by itself).
// At most one output-resolution GPU filter is selected.
inline constexpr std::uint32_t kVideoFXAA = 1u << 8;
inline constexpr std::uint32_t kVideoSMAA = 1u << 9;
// Bits 10–16 hold the effective CAS strength from 0 to 100 percent.
inline constexpr unsigned kVideoCasShift = 10;
inline constexpr std::uint32_t kVideoCasMask = 127u << kVideoCasShift;
// bits 18 and 19: a film (IPU picture) in a 16:9 game is shown 4:3 with side bars (18) or 4:3 zoomed to the width (19, cuts the top and bottom
// eighth); with neither the film is stretched. Zoom wins over bars.
inline constexpr std::uint32_t kVideoMoviePillarbox = 1u << 18;
inline constexpr std::uint32_t kVideoMovieZoom = 1u << 19;
// bit 20: behind a menu the game forced to 4:3 in a 16:9 window, draw the user's picture (set_menu_art) instead of black bars.
inline constexpr std::uint32_t kVideoMenuArt = 1u << 20;
// Modern camera (host/maximo_camera.hpp): set by the window from PS2_CAMERA > rex-settings.ini; without a window it is PS2_CAMERA=modern.
void set_camera_modern(bool modern);
bool camera_modern();
void set_video_options(std::uint32_t options);
std::uint32_t video_options();
}
