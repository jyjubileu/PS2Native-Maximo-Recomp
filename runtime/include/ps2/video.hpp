#pragma once
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// bit 0: edge antialiasing.
// bit 2: sharp enlargement (cubic plus light contrast-adaptive sharpening), the other two bits are not used with it.
// bit 1: soft enlargement (a smooth blend everywhere) instead of the sharp one (hard pixels, only their borders blend).
// bit 3: present the current interlaced frame field without averaging the previous field.
inline constexpr std::uint32_t kVideoCurrentField = 1u << 3;
// bit 4: align opposite frame-mode fields in the WebGPU compositor before averaging.
inline constexpr std::uint32_t kVideoAlignedFields = 1u << 4;
// bit 5: use previous fields only where same-parity history indicates little motion.
inline constexpr std::uint32_t kVideoMotionFields = 1u << 5;
// bit 6: integrate the exact source footprint when reducing the WebGPU picture.
inline constexpr std::uint32_t kVideoAreaReduction = 1u << 6;
// bit 7: check motion in both parities before blending aligned fields.
inline constexpr std::uint32_t kVideoDualMotionFields = 1u << 7;
// At most one output-resolution GPU filter is selected.
inline constexpr std::uint32_t kVideoFXAA = 1u << 8;
inline constexpr std::uint32_t kVideoSMAA = 1u << 9;
// bit 17: after a reduction (the internal picture bigger than the window), sharpen the reduced picture the way the sharp look
// sharpens an enlargement. Only acts with the sharp look (bit 2) and when no CAS is chosen; the picture is the same without it.
// Bits 10–16 hold the effective CAS strength from 0 to 100 percent.
inline constexpr unsigned kVideoCasShift = 10;
inline constexpr std::uint32_t kVideoCasMask = 127u << kVideoCasShift;
inline constexpr std::uint32_t kVideoSharpReduction = 1u << 17;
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
