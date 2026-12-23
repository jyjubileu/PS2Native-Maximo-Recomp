#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The pictures of the game's own OPTIONS screen, for the F1 menu. They are read from the player's disc when the menu first
// opens: nothing of the game travels with the program.
namespace f1art {

struct Image {
    int w = 0, h = 0;
    std::vector<std::uint32_t> rgba;  // premultiplied, red in the low byte
};
struct Art {
    Image gears, frame, font;  // 128x128 (tiles), 256x128, 512x256
};
using ReadFile = std::function<bool(const std::string &path, std::vector<std::uint8_t> &out)>;

bool load(Art &out, const ReadFile &read);  // false: another game or an unknown file, out is untouched
bool load(Art &out);                        // from the open disc
bool read_disc(const std::string &path, std::vector<std::uint8_t> &out);  // up to 1 MiB

}  // namespace f1art
