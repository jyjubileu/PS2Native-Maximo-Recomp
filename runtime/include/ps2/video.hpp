#pragma once
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// bit 0: edge antialiasing.
// bit 2: sharp enlargement (cubic plus light contrast-adaptive sharpening), the other two bits are not used with it.
// bit 1: soft enlargement (a smooth blend everywhere) instead of the sharp one (hard pixels, only their borders blend).
// bit 3: present the current interlaced frame field without averaging the previous field.
inline constexpr std::uint32_t kVideoCurrentField = 1u << 3;
void set_video_options(std::uint32_t options);
std::uint32_t video_options();
}
