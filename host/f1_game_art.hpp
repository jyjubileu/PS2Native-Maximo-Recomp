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
    std::vector<std::vector<std::uint32_t>> hd;  // the texture pack's picture at 1, 2 and 4 times w by h; empty: the pack has none
    std::uint64_t pixels_hash = 0, colors_hash = 0;  // the name PCSX2 gives it in a texture pack
    std::uint32_t bits = 0;
};
struct Art {
    Image gears, frame, font;  // 128x128 (tiles), 256x128, 512x256
};
using ReadFile = std::function<bool(const std::string &path, std::vector<std::uint8_t> &out)>;

bool load(Art &out, const ReadFile &read);  // false: another game or an unknown file, out is untouched
bool load(Art &out);                        // from the open disc
int load_pack(Art &art, const std::string &folder);  // fills `hd` from a PCSX2 texture pack; how many of the three it has
bool read_disc(const std::string &path, std::vector<std::uint8_t> &out);  // up to 1 MiB

}  // namespace f1art
