// The F1 menu drawn like the game's own OPTIONS screen, with the game's pictures (host/f1_game_art.cpp).
#include "quickmenu.hpp"

#include "f1_game_art.hpp"
#include "f1_text.hpp"
#include "ps2/pad_icons.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <map>
#include <string_view>

namespace quickmenu {

bool is_switch(Command c) {
    switch (c) {
    case Command::fps: case Command::scene_bars: case Command::cas: case Command::ao_temporal: case Command::dyn_light:
    case Command::invert: case Command::mouse_invert: case Command::rumble: case Command::game_vibration:
    case Command::sword_hud: case Command::random_enemies: case Command::sword_drops: case Command::debug_menu: case Command::debug_section: case Command::debug_hud: case Command::debug_plain: case Command::debug_effect: case Command::debug_god:
    case Command::debug_freeze: case Command::debug_fly: case Command::debug_show: case Command::debug_enemies: case Command::debug_parked: case Command::models_turn: return true;
    default: return false;
    }
}
namespace {

using f1art::Image;

constexpr std::uint32_t rgb(int r, int g, int b) { return std::uint32_t(r) | std::uint32_t(g) << 8 | std::uint32_t(b) << 16 | 0xFF000000u; }
// The game's own values: 0x80 leaves the texture as it is.
constexpr auto kBright = rgb(0x96, 0x96, 0x96), kGray = rgb(0x6C, 0x6C, 0x6C), kDim = rgb(0x44, 0x44, 0x44);
constexpr auto kGold = rgb(0xEA, 0xD1, 0x5E), kGreen = rgb(0x50, 0xFF, 0x50), kPlain = rgb(0x80, 0x80, 0x80);

struct Box { double x, y, w, h; };
struct Cell { int x, y, w, h, rise; };
struct Letter { int code; Cell cell; };
constexpr Letter kLetters[] = {
#include "f1_game_font.inc"
};
constexpr double kSpace = 9;   // texels
constexpr double kNarrow = .83;  // the game draws its letters this much narrower than they are in the texture
constexpr char kTriangle = 1, kCircle = 2, kL1 = 3, kR1 = 4;  // the pad's buttons inside a text
constexpr char kIconCodes[] = {'^', '[', '#', '{'};          // where the game's font keeps them
constexpr std::string_view kNotText = "#$[\\]^{|~";            // all of its pictures of buttons

struct Glyph {
    const Image *from = nullptr;
    Cell cell{};
    // a letter the font has not: the accent of another one, over this one
    Cell accent{};
};

std::uint32_t modulate(std::uint32_t p, std::uint32_t c) {
    const auto part = [&](int s) { return std::min(255u, ((p >> s) & 255) * ((c >> s) & 255) / 128); };
    const unsigned a = p >> 24;
    return std::min(part(0), a) | std::min(part(8), a) << 8 | std::min(part(16), a) << 16 | a << 24;
}

std::uint32_t mix(std::uint32_t a, std::uint32_t b, unsigned f) {
    const std::uint32_t even = (((a & 0xFF00FF) * (256 - f) + (b & 0xFF00FF) * f) >> 8) & 0xFF00FF;
    const std::uint32_t odd = (((a >> 8) & 0xFF00FF) * (256 - f) + ((b >> 8) & 0xFF00FF) * f) & 0xFF00FF00;
    return even | odd;
}

void over(std::uint32_t &dst, std::uint32_t src) {
    const unsigned rest = 255 - (src >> 24);
    if (!rest) dst = src;
    else if (src) dst = src + mix(0, dst, rest + (rest >> 7));
}

struct Theme {
    f1art::Art art;
    bool ready = false;
    bool pack_read = false, hd = false;  // hd: the texture pack is on, as for the game's own menus
    std::future<f1art::Art> reading;
    std::map<char32_t, Glyph> letters;
    std::map<char32_t, Image> drawn;  // letters from a system font, made when first needed

    Theme() {
        const auto choice = ps2::os::env("PS2_MAXIMO_F1_THEME");
        if (!choice.empty() && choice != "game") return;
        ready = f1art::load(art);
        std::fprintf(stderr, ready ? "[menu] F1 drawn with the game's own pictures\n" : "[menu] the disc has no known OPTIONS pictures; using the other F1 theme\n");
        if (!ready) return;
        for (auto l : kLetters) {
            for (int i = 0; i < 4; ++i)
                if (l.code == kIconCodes[i]) letters[i + 1] = {&art.font, l.cell, {}};
            if (l.code < 128 && kNotText.find(char(l.code)) != kNotText.npos) continue;
            l.cell.rise = std::min(l.cell.rise, l.code < 128 ? 25 : 30);  // the quotes would float over the line
            // The game sets these a little under their neighbours, which shows in Portuguese and French.
            if (l.code == 0xC7) l.cell.rise = 23;
            else if (l.code >= 0xC0 && l.code <= 0xDC) l.cell.rise = 28;
            else if (l.code == 0xE7) l.cell.rise = 18;
            else if (l.code == 'g' || l.code == 'p' || l.code == 'q' || l.code == 'y') l.cell.rise = 16;
            letters[l.code == 0x9C ? 0x153 : l.code] = {&art.font, l.cell, {}};
        }
        // {letter, base, the letter that lends its accent, the height of the accent}
        constexpr struct { char32_t made, base, lender; int rows; } kMade[] = {
            {0xC0, 'A', 0xC8, 5}, {0xC2, 'A', 0xEA, 7}, {0xC3, 'A', 0xF1, 6}, {0xCA, 'E', 0xEA, 7}, {0xCB, 'E', 0xC4, 5}, {0xCE, 'I', 0xEA, 7},
            {0xCF, 'I', 0xC4, 5}, {0xD1, 'N', 0xF1, 6}, {0xD2, 'O', 0xC8, 5}, {0xD4, 'O', 0xEA, 7}, {0xD5, 'O', 0xF1, 6}, {0xD6, 'O', 0xC4, 5},
            {0xDB, 'U', 0xEA, 7}, {0xE3, 'a', 0xF1, 6}, {0xEB, 'e', 0xE4, 6}, {0xF5, 'o', 0xF1, 6}};
        for (const auto &m : kMade) {
            if (letters.count(m.made)) continue;
            Glyph g = letters[m.base];
            g.accent = letters[m.lender].cell;
            g.accent.h = m.rows;
            letters[m.made] = g;
        }
    }

    // Reading a pack takes most of a second: it goes on behind the menu, which has the game's pictures until then.
    void follow_pack() {
        const bool on = ps2::tex_pack_loaded() && ps2::tex_pack_on();
        if (on && !pack_read) {
            pack_read = true;
            reading = std::async(std::launch::async, [copy = art]() mutable {
                const int found = f1art::load_pack(copy, ps2::os::env("PS2_TEX_PACK"));
                clean_letters(copy.font);
                std::fprintf(stderr, "[menu] F1 pictures in the texture pack: %d of 3\n", found);
                return copy;
            });
        }
        if (reading.valid() && reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto made = reading.get();
            art.gears.hd = std::move(made.gears.hd), art.frame.hd = std::move(made.frame.hd), art.font.hd = std::move(made.font.hd);
        }
        hd = on && !reading.valid();
    }

    // Painted letters are not exactly where the game's are, and a sliver of one shows beside its neighbour: in the box of a letter,
    // a loose piece on the edge that is at most two texels deep goes.
    static void clean_letters(Image &font) {
        constexpr unsigned kSolid = 96;
        for (std::size_t level = 0; level < font.hd.size(); ++level)
            for (const auto &l : kLetters) {
                const int k = 1 << level, w = l.cell.w * k, h = l.cell.h * k, deep = 2 * k;
                const auto at = [&](int n) -> std::uint32_t & {
                    return font.hd[level][std::size_t(l.cell.y * k + n / w) * font.w * k + l.cell.x * k + n % w];
                };
                std::vector<char> seen(std::size_t(w) * h);
                for (int first = 0; first < w * h; ++first) {
                    if (seen[first] || at(first) >> 24 < kSolid) continue;
                    std::vector<int> piece{first};
                    seen[first] = 1;
                    int x0 = w, x1 = 0, y0 = h, y1 = 0;
                    const auto around = [&](int n, int reach, const auto &visit) {
                        for (int y = std::max(0, n / w - reach); y <= std::min(h - 1, n / w + reach); ++y)
                            for (int x = std::max(0, n % w - reach); x <= std::min(w - 1, n % w + reach); ++x) visit(y * w + x);
                    };
                    for (std::size_t i = 0; i < piece.size(); ++i) {
                        const int n = piece[i];
                        x0 = std::min(x0, n % w), x1 = std::max(x1, n % w), y0 = std::min(y0, n / w), y1 = std::max(y1, n / w);
                        around(n, 1, [&](int m) {
                            if (!seen[m] && at(m) >> 24 >= kSolid) seen[m] = 1, piece.push_back(m);
                        });
                    }
                    if (!(x1 < deep || x0 >= w - deep || y1 < deep || y0 >= h - deep)) continue;
                    for (const int n : piece) at(n) = 0;
                    for (const int n : piece)  // and its soft edge
                        around(n, k, [&](int m) {
                            if (at(m) >> 24 < kSolid) at(m) = 0;
                        });
                }
            }
    }

    const Glyph &glyph(char32_t c) {
        if (const auto found = letters.find(c); found != letters.end()) return found->second;
        Glyph g;
        if (Image &made = drawn[c]; system_letter(c, made)) g = {&made, {0, 0, made.w, made.h, 25}, {}};
        else g = letters['.'];
        return letters[c] = g;
    }

    // The names of keys can have letters the game never needed: [ ] \ = and other alphabets.
    static bool system_letter(char32_t c, Image &out) {
#ifdef _WIN32
        if (c > 0xFFFF) return false;
        const wchar_t text[2] = {wchar_t(c), 0};
        constexpr int kSide = 48;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), kSide, -kSide, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        std::uint32_t *bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&bits), nullptr, 0);
        HFONT face = CreateFontW(-28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, VARIABLE_PITCH | FF_ROMAN, L"Georgia");
        bool ok = false;
        if (dc && bitmap && face) {
            const auto old_bitmap = SelectObject(dc, bitmap);
            const auto old_face = SelectObject(dc, face);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            SIZE size{};
            TEXTMETRICW metric{};
            GetTextExtentPoint32W(dc, text, 1, &size);
            GetTextMetricsW(dc, &metric);
            TextOutW(dc, 0, 25 - metric.tmAscent + 1, text, 1);
            GdiFlush();
            out.w = std::clamp(int(size.cx), 1, kSide);
            out.h = 34;
            out.rgba.resize(std::size_t(out.w) * out.h);
            for (int y = 0; y < out.h; ++y)
                for (int x = 0; x < out.w; ++x) {
                    const unsigned a = bits[y * kSide + x] & 255, v = a * 0x76 / 255;  // the gray of the game's letters
                    out.rgba[std::size_t(y) * out.w + x] = v | v << 8 | v << 16 | a << 24;
                }
            ok = true;
            SelectObject(dc, old_bitmap);
            SelectObject(dc, old_face);
        }
        if (face) DeleteObject(face);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return ok;
#else
        (void)c, (void)out;
        return false;
#endif
    }
};

std::u32string decode(std::string_view s, bool capitals) {
    std::u32string out;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char b = s[i++];
        char32_t c = b < 0x80 ? b : b < 0xE0 ? b & 0x1F : b < 0xF0 ? b & 0x0F : b & 7;
        for (int more = b < 0xC0 ? 0 : b < 0xE0 ? 1 : b < 0xF0 ? 2 : 3; more && i < s.size(); --more) c = c << 6 | (s[i++] & 0x3F);
        if (c == 0x2014 || c == 0x2013) c = '-';
        if (c == 0x2019) c = '\'';
        if (capitals && ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))) c -= 32;
        out += c;
    }
    return out;
}

class Brush {
public:
    Brush(Picture &p, Theme &theme, double scale, double x, double y) : p_(p), theme_(theme), scale_(scale), x_(x), y_(y) {}

    // A part of a picture into a box of the 1440 x 1080 page.
    void stamp(const Image &from, Cell part, Box to, std::uint32_t color, bool mirror = false) {
        const double left = x_ + to.x * scale_, top = y_ + to.y * scale_, w = to.w * scale_, h = to.h * scale_;
        const int x0 = std::max(0, int(std::lround(left))), x1 = std::min(p_.width, int(std::lround(left + w)));
        const int y0 = std::max(0, int(std::lround(top))), y1 = std::min(p_.height, int(std::lround(top + h)));
        const auto [pixels, k] = finest(from, h / part.h);
        const int from_w = from.w * k;
        part.x *= k, part.y *= k, part.w *= k, part.h *= k;
        for (int y = y0; y < y1; ++y) {
            const double v = std::clamp((y + .5 - top) / h * part.h - .5, 0.0, part.h - 1.0);
            const int vi = int(v), vn = std::min(vi + 1, part.h - 1);
            const auto *a = &pixels[std::size_t(part.y + vi) * from_w + part.x], *b = &pixels[std::size_t(part.y + vn) * from_w + part.x];
            auto *row = &p_.rgba[std::size_t(y) * p_.width];
            for (int x = x0; x < x1; ++x) {
                double u = (x + .5 - left) / w;
                u = std::clamp((mirror ? 1 - u : u) * part.w - .5, 0.0, part.w - 1.0);
                const int ui = int(u), un = std::min(ui + 1, part.w - 1);
                const unsigned fu = unsigned((u - ui) * 256), fv = unsigned((v - vi) * 256);
                const auto pixel = mix(mix(a[ui], a[un], fu), mix(b[ui], b[un], fu), fv);
                if (pixel >> 24) over(row[x], modulate(pixel, color));
            }
        }
    }

    void gears(const Image &from, double size) {
        // The block drawn once at each quarter of a pixel: copying it is all a moving background costs.
        static struct { int side = 0; bool hd = false; std::vector<std::uint32_t> at[4]; } block;
        const int side = std::max(1, int(std::lround(size * scale_)));
        if (block.side != side || block.hd != theme_.hd) {
            block.side = side, block.hd = theme_.hd;
            const auto [pixels, k] = finest(from, double(side) / from.w);
            const int from_w = from.w * k;
            for (int q = 0; q < 4; ++q) {
                block.at[q].resize(std::size_t(side) * side);
                const auto place = [&](int i, int &a, int &b, unsigned &f) {
                    const double v = (i + .5 - q / 4.0) * from_w / side + from_w;
                    a = int(v) % from_w, b = (a + 1) % from_w, f = unsigned((v - std::floor(v)) * 256);
                };
                for (int y = 0; y < side; ++y) {
                    int va, vb, ua, ub;
                    unsigned fv, fu;
                    place(y, va, vb, fv);
                    const auto *a = &pixels[std::size_t(va) * from_w], *b = &pixels[std::size_t(vb) * from_w];
                    for (int x = 0; x < side; ++x) {
                        place(x, ua, ub, fu);
                        block.at[q][std::size_t(y) * side + x] = mix(mix(a[ua], a[ub], fu), mix(b[ua], b[ub], fu), fv) | 0xFF000000u;
                    }
                }
            }
        }
        // As in the game: right and down, one block in 1000 frames of 1/60 s.
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const int step = int(std::fmod(seconds * .06, 1.0) * side * 4), moved = step / 4;
        const auto &tile = block.at[step % 4];
        for (int y = 0; y < p_.height; ++y) {
            const auto *line = &tile[std::size_t((y + side - moved) % side) * side];
            auto *row = &p_.rgba[std::size_t(y) * p_.width];
            for (int x = 0, u = (side - moved) % side; x < p_.width;) {
                const int run = std::min(side - u, p_.width - x);
                std::copy_n(line + u, run, row + x);
                x += run, u = 0;
            }
        }
    }

    void fill(Box b, std::uint32_t color) {
        const int x0 = std::max(0, int(std::lround(x_ + b.x * scale_))), x1 = std::min(p_.width, int(std::lround(x_ + (b.x + b.w) * scale_)));
        const int y0 = std::max(0, int(std::lround(y_ + b.y * scale_))), y1 = std::min(p_.height, int(std::lround(y_ + (b.y + b.h) * scale_)));
        for (int y = y0; y < y1; ++y) std::fill(&p_.rgba[std::size_t(y) * p_.width + x0], &p_.rgba[std::size_t(y) * p_.width] + std::max(x0, x1), color);
    }

    double width(const std::u32string &s) {
        double w = 0;
        for (const auto c : s) w += c == ' ' ? kSpace : theme_.glyph(c).cell.w;
        return w * kNarrow;
    }

    // A line on its base line, `size` page units per texel; a line longer than `room` is narrowed. align: 0 left, 1 middle, 2 right.
    // Gives the box of the text.
    Box text(double x, double base, double room, double size, const std::u32string &s, std::uint32_t color, int align = 0) {
        const double natural = width(s) * size;
        const double squeeze = natural > room ? room / natural : 1;
        const double w = natural * squeeze, sx = size * squeeze * kNarrow, sy = size * std::max(squeeze, .8);
        const double left = x + (room - w) * align / 2;
        double at = left;
        for (const auto c : s) {
            if (c == ' ') { at += kSpace * sx; continue; }
            const Glyph &g = theme_.glyph(c);
            const double top = base - g.cell.rise * sy;
            const bool icon = c <= 4;
            const Box place{at, top, g.cell.w * sx, g.cell.h * sy};
            if (icon && ps2::pad_icons::g_on) xbox_button(c, place);
            else stamp(*g.from, g.cell, place, icon ? kPlain : color);
            if (g.accent.h)
                stamp(*g.from, g.accent, {at + (g.cell.w - g.accent.w) * sx / 2, top - (g.accent.h - .5) * sy, g.accent.w * sx, g.accent.h * sy}, color);
            at += g.cell.w * sx;
        }
        return {left, base - 25 * sy, w, 33 * sy};
    }

private:
    void xbox_button(char32_t c, Box b) {
        const int icon = c == kTriangle ? ps2::pad_icons::kY : c == kCircle ? ps2::pad_icons::kB : c == kL1 ? ps2::pad_icons::kLB : ps2::pad_icons::kRB;
        const auto &cell = ps2::pad_icons::kCells[icon];
        const double left = x_ + b.x * scale_, top = y_ + b.y * scale_, w = b.w * scale_, h = b.h * scale_;
        for (int y = std::max(0, int(top)); y < std::min(p_.height, int(std::ceil(top + h))); ++y)
            for (int x = std::max(0, int(left)); x < std::min(p_.width, int(std::ceil(left + w))); ++x) {
                const auto p = ps2::pad_icons::at(icon, float((x + .5 - left) / w * cell.w), float((y + .5 - top) / h * cell.h), float(cell.h / h));
                const auto byte = [&](float v) { return std::uint32_t(std::lround(v * p.a * 255)); };
                over(p_.rgba[std::size_t(y) * p_.width + x], byte(p.r) | byte(p.g) << 8 | byte(p.b) << 16 | byte(1) << 24);
            }
    }
    struct Pixels { const std::uint32_t *at; int k; };
    // The texture pack's picture just finer than what is drawn (a larger one would flicker), or the game's.
    Pixels finest(const Image &from, double pixels_per_texel) const {
        if (!theme_.hd || from.hd.empty()) return {from.rgba.data(), 1};
        std::size_t i = 0;
        while (i + 1 < from.hd.size() && (1 << i) < pixels_per_texel) ++i;
        return {from.hd[i].data(), 1 << i};
    }

    Picture &p_;
    Theme &theme_;
    double scale_, x_, y_;
};

// The rows that are a plain yes or no, and the ones with a range.
double level(const Row &row) {  // 0 to 1, or -1: no bar (the same limits as menu_command in host/window.cpp)
    int low = 0, high = 100;
    switch (row.command) {
    case Command::cas_strength: case Command::bloom_strength: case Command::color_grade_strength: case Command::fog: case Command::particles: case Command::effect_light: case Command::depth_of_field: case Command::bounce_light: case Command::water_reflection: case Command::ao_intensity: case Command::game_music: case Command::game_effects: break;
    case Command::ao_radius: low = 25, high = 400; break;
    case Command::deadzone: high = 40; break;
    case Command::sensitivity: case Command::hud_size: low = 50, high = 150; break;
    case Command::mouse_sensitivity: low = 20, high = 300; break;
    default: return -1;
    }
    return std::clamp((std::atoi(row.value.c_str()) - low) / double(high - low), 0.0, 1.0);
}

}  // namespace

bool Menu::draw_game(int width, int height, Picture &out, bool wide_canvas) {
    const double scale = std::min(width / 1440.0, height / 1080.0);
    if (scale < .4) return false;
    static Theme theme;
    if (!theme.ready) return false;
    theme.follow_pack();
    const double page_x = (width - 1440 * scale) / 2, page_y = (height - 1080 * scale) / 2;
    const int ox = wide_canvas ? 0 : int(page_x), oy = wide_canvas ? 0 : int(page_y);
    const auto hit = [&](Box b) -> Rect {
        return {int(std::lround(page_x + b.x * scale)), int(std::lround(page_y + b.y * scale)), int(std::lround(b.w * scale)), int(std::lround(b.h * scale))};
    };
    const auto caps = [](std::string_view s) { return decode(s, true); };

    out.x = ox, out.y = oy;
    out.width = wide_canvas ? width : std::min(width - ox, int(std::lround(1440 * scale)));
    out.height = wide_canvas ? height : std::min(height - oy, int(std::lround(1080 * scale)));
    out.rgba.resize(std::size_t(out.width) * out.height);
    Brush paint(out, theme, scale, page_x - ox, page_y - oy);
    paint.gears(theme.art.gears, 156);
    constexpr double k = 2.1;  // the skulls hold a bar
    const Cell skull{3, 65, 59, 61, 0}, bar{70, 65, 40, 24, 0};
    paint.stamp(theme.art.frame, bar, {80 + 58 * k, 150, 1280 - 116 * k, 24 * k}, kPlain);
    paint.stamp(theme.art.frame, skull, {80, 150, 59 * k, 61 * k}, kPlain);
    paint.stamp(theme.art.frame, skull, {1360 - 59 * k, 150, 59 * k, 61 * k}, kPlain, true);

    const int active_tab = static_cast<int>(tab_);
    paint.text(220, 98, 1000, 2.5, caps(f1text::tr(kTabs[active_tab])), kBright, 1);
    paint.text(220, 142, 1000, 1.05, decode(view_.profile, false), kGray, 1);

    paint.text(222, 258, 60, 1.8, view_.pad ? std::u32string(1, kL1) : U"", kPlain, 1);
    paint.text(1168, 258, 60, 1.8, view_.pad ? std::u32string(1, kR1) : U"", kPlain, 1);
    // The same gap between all the names, whatever their lengths; half of it at each end.
    constexpr double tabs_x = 285, tabs_w = 870, least_gap = 30;
    double names = 0;
    for (const auto *name : kTabs) names += paint.width(caps(f1text::tr(name)));
    const double tab_size = std::min(1.45, (tabs_w - least_gap * tabs_.size()) / names), gap = (tabs_w - names * tab_size) / tabs_.size();
    double tab_x = tabs_x;
    for (int i = 0; i < int(tabs_.size()); ++i) {
        const auto name = caps(f1text::tr(kTabs[i]));
        const double wide = paint.width(name) * tab_size;
        tabs_[i] = hit({tab_x, 215, wide + gap, 56});
        paint.text(tab_x + gap / 2, 256, wide + 1, tab_size, name, i == active_tab ? kGold : kGray);
        tab_x += wide + gap;
    }

    constexpr double row_y = 296, row_h = 60, label_x = 130, value_x = 820, value_w = 470, size = 1.5;
    const int n = static_cast<int>(view_.rows.size()), count = place_rows(8);
    for (int i = 0; i < count; ++i) {
        const auto &row = view_.rows[i + top_];
        const bool selected = selected_ == i + top_;
        const double y = row_y + i * row_h, base = y + 43;
        visible_.push_back(hit({label_x - 20, y, 1200, row_h}));
        const bool heading = row.command == Command::none && row.value.empty();
        paint.text(label_x, base, heading ? 1160 : 660, size, caps(row.label), selected ? kBright : heading ? kGold : row.enabled ? kGray : kDim);
        const auto value_color = row.enabled ? kGold : kDim;
        Rect less{};
        if (const double part = level(row); part >= 0) {
            const Cell frame{1, 37, 93, 24, 0}, fill{66, 112, 28, 16, 0};
            constexpr double kx = 3.1, ky = 2;
            const Box place{value_x, y + 6, frame.w * kx, frame.h * ky};
            const Box inside{value_x + 10 * kx, y + 6 + 4 * ky, 79 * kx, 11 * ky};
            const auto tint = row.enabled ? kPlain : kDim;
            paint.fill(inside, rgb(24, 17, 17));
            paint.stamp(theme.art.frame, fill, {inside.x, inside.y, inside.w * part, inside.h}, tint);
            paint.stamp(theme.art.frame, frame, place, tint);
            paint.text(place.x + place.w + 20, base, value_w - place.w - 20, 1.3, caps(row.value), value_color);
            if (row.enabled) less = hit({value_x, y, 10 * kx + inside.w * part, row_h});
        } else if (is_switch(row.command)) {
            const std::pair<const char *, const char *> kPairs[] = {{"Ligado", "Desligado"}, {"Ligada", "Desligada"}};
            const auto &words = row.value == f1text::tr(kPairs[0].first) || row.value == f1text::tr(kPairs[0].second) ? kPairs[0] : kPairs[1];
            const auto on = caps(f1text::tr(words.first)), off = caps(f1text::tr(words.second));
            const bool is_on = row.value == f1text::tr(words.first);
            const double fit = std::min(size, (value_w - 36) / (paint.width(on) + paint.width(off)));
            const auto first = paint.text(value_x, base, value_w, fit, on, is_on ? value_color : kDim);
            paint.text(first.x + first.w + 36, base, value_w, fit, off, is_on ? kDim : value_color);
        } else if (!row.value.empty()) {
            const bool arrows = selected && row.adjustable && row.enabled;
            const auto place = paint.text(value_x, base, value_w, size, caps(row.value), value_color);
            if (arrows)  // small gold arrows at the sides of what can change
                for (int step = 0; step < 14; ++step) {
                    paint.fill({place.x - 34 + step, y + 29 - step * .8, 1.5, step * 1.6 + 1}, kGold);
                    paint.fill({place.x + place.w + 34 - step, y + 29 - step * .8, 1.5, step * 1.6 + 1}, kGold);
                }
            if (row.adjustable && row.enabled) less = hit({value_x - 50, y, 50 + place.w / 2, row_h});
        }
        decrease_.push_back(less);
    }
    if (count && count < n) {
        const double rail = count * row_h - 8, thumb = std::max(40.0, rail * count / n);
        paint.fill({1326, row_y + 4, 8, rail}, rgb(24, 17, 17));
        paint.fill({1327, row_y + 4 + (rail - thumb) * top_ / (n - count), 6, thumb}, rgb(132, 96, 88));
    }

    std::string_view detail = view_.note;
    if (detail.empty() && selected_ < n) detail = view_.rows[selected_].detail;
    {
        constexpr double small = 1.2, room = 1200;
        const auto words = decode(detail, false);
        std::u32string lines[2];
        const auto cut = [&] {  // the last space that keeps the first line inside the room
            if (paint.width(words) * small <= room) return words.size();
            std::size_t best = 0;
            for (std::size_t i = words.find(U' '); i != words.npos; i = words.find(U' ', i + 1))
                if (paint.width(words.substr(0, i)) * small <= room) best = i;
            return best ? best : words.size();
        }();
        lines[0] = words.substr(0, cut);
        if (cut < words.size()) lines[1] = words.substr(cut + 1);
        const auto color = view_.note.empty() ? kBright : kGold;
        paint.text(120, lines[1].empty() ? 838 : 822, room, small, lines[0], color, 1);
        paint.text(120, 858, room, small, lines[1], color, 1);
    }

    if (view_.settings)
        for (int i = 0; i < 3; ++i) {
            const Box button{180.0 + 360 * i, 884, 360, 62};
            buttons_[i] = hit(button);
            const bool lit = selected_ == n + i || hover_button_ == i;
            paint.text(button.x + 15, button.y + 44 + (pressed_button_ == i ? 2 : 0), button.w - 30, size, caps(f1text::tr(kButtons[i])), lit ? kBright : kGray, 1);
        }

    const std::string space = "      ";
    const auto keys = view_.pad ? std::string(1, kTriangle) + " " + f1text::tr("aplicar") + space + kCircle + " " + f1text::tr("fechar")
                                : std::string("Tab: ") + f1text::tr("abas") + space + "Ctrl+Enter: " + f1text::tr("aplicar") + space + "Esc: " + f1text::tr("fechar");
    paint.text(120, 1010, 1200, 1.45, decode(keys, false), kGreen, 1);
    return true;
}

}  // namespace quickmenu
