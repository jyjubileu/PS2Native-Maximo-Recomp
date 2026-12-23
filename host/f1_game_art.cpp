#include "f1_game_art.hpp"

#include "ps2/disc.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace f1art {
namespace {

// Where a pixel lives in the GS's memory (the same tables as runtime/src/gs/gs.cpp). The files keep the 8-bit picture as a
// 32-bit upload and the 4-bit ones as 16-bit uploads, so they are put in that order and read back as what they are.
constexpr int kBlock32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
constexpr int kBlock16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
constexpr int kColumn32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
constexpr int kColumn16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
constexpr int kWord[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{8, 9, 12, 13, 0, 1, 4, 5}, {10, 11, 14, 15, 2, 3, 6, 7}}};
constexpr int kPage = 8192;

int at32(int x, int y, int bw) {
    const int page = y / 32 * bw + x / 64;
    x %= 64, y %= 32;
    return page * kPage + kBlock32[y / 8][x / 8] * 256 + y % 8 / 2 * 64 + kColumn32[y % 2][x % 8] * 4;
}
int at16(int x, int y, int bw) {
    const int page = y / 64 * bw + x / 64;
    x %= 64, y %= 64;
    return page * kPage + kBlock16[y / 8][x / 16] * 256 + y % 8 / 2 * 64 + kColumn16[y % 2][x % 16] * 2;
}
int at8(int x, int y, int bw) {
    const int page = y / 64 * (bw / 2) + x / 128;
    x %= 128, y %= 64;
    const int wx = x % 16, column = y % 16 / 4, wy = y % 4;
    return page * kPage + kBlock32[y / 16][x / 16] * 256 + column * 64 + kWord[(wy / 2) ^ (column & 1)][wy & 1][wx & 7] * 4 + (wx & 8) / 4 + wy / 2;
}
int nibble4(int x, int y, int bw) {
    const int page = y / 128 * (bw / 2) + x / 128;
    x %= 128, y %= 128;
    const int wx = x % 32, column = y % 16 / 4, wy = y % 4;
    return (page * kPage + kBlock16[y / 16][x / 32] * 256 + column * 64 + kWord[(wy / 2) ^ (column & 1)][wy & 1][wx & 7] * 4) * 2 +
           ((wx & 0x18) + (wy & 2) * 2) / 4;
}

// A texture record: log2 of the sizes and the format, the palette 60 bytes on, the pixels 16 bytes after the palette.
bool texture(const std::vector<std::uint8_t> &file, std::size_t at, int log_w, int log_h, bool eight_bits, Image &out) {
    const int w = 1 << log_w, h = 1 << log_h, bw = w / 64;
    const std::size_t palette = at + 60, palette_size = eight_bits ? 1024 : 256;
    const std::size_t pixels = palette + palette_size + 16, size = std::size_t(w) * h / (eight_bits ? 1 : 2);
    if (file.size() < pixels + size) return false;
    const std::uint8_t head[4] = {std::uint8_t(log_w), std::uint8_t(log_h), std::uint8_t(eight_bits ? 0x13 : 0x14), 0};
    if (std::memcmp(file.data() + at, head, 4) != 0) return false;

    std::vector<std::uint8_t> memory(size);
    const int step = eight_bits ? 4 : 2, upload_w = w / 2;
    for (std::size_t n = 0; n < size / step; ++n) {
        const int x = int(n % upload_w), y = int(n / upload_w), upload_bw = std::max(upload_w / 64, 1);
        const std::size_t to = eight_bits ? at32(x, y, upload_bw) : at16(x, y, upload_bw);
        if (to + step > size) return false;
        std::memcpy(memory.data() + to, file.data() + pixels + n * step, step);
    }
    std::uint32_t colors[256] = {};
    for (int i = 0; i < (eight_bits ? 256 : 16); ++i) {
        const int from = eight_bits ? (i & ~24) | (i & 8) << 1 | (i & 16) >> 1 : i;
        const std::uint8_t *c = file.data() + palette + from * 4;
        const unsigned a = std::min(255, c[3] * 2);  // 0x80 is opaque on the PS2
        colors[i] = c[0] * a / 255 | (c[1] * a / 255) << 8 | (c[2] * a / 255) << 16 | a << 24;
    }
    out.w = w, out.h = h;
    out.rgba.resize(std::size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int k = eight_bits ? at8(x, y, bw) : nibble4(x, y, bw);
            const int index = eight_bits ? memory[k] : memory[k / 2] >> k % 2 * 4 & 15;
            out.rgba[std::size_t(y) * w + x] = colors[index];
        }
    return true;
}

}  // namespace

bool read_disc(const std::string &path, std::vector<std::uint8_t> &out) {
    if (!ps2::disc::is_open()) return false;
    const auto entry = ps2::disc::find(path);
    if (!entry || entry->directory || !entry->size || entry->size > (1u << 20)) return false;
    const std::uint32_t sectors = (entry->size + ps2::disc::kSector - 1) / ps2::disc::kSector;
    out.resize(std::size_t(sectors) * ps2::disc::kSector);
    if (!ps2::disc::read(entry->sector, sectors, out.data())) return false;
    out.resize(entry->size);
    return true;
}

bool load(Art &out, const ReadFile &read) {
    std::vector<std::uint8_t> screen, letters;
    Art art;
    if (!read("PSXDATA\\GAME\\BONUSSCR.PAK", screen) || !read("PSXDATA\\RESOURCE\\FONT.PAK", letters)) return false;
    if (!texture(screen, 60, 7, 7, false, art.gears) || !texture(screen, 8584, 8, 7, true, art.frame) ||
        !texture(letters, 0xA5D4, 9, 8, false, art.font)) return false;
    out = std::move(art);
    return true;
}

bool load(Art &out) { return load(out, read_disc); }

}  // namespace f1art
