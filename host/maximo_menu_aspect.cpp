#include "maximo_menu_aspect.hpp"

#include "maximo_menu_mouse.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "settings.hpp"

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace maximo {

namespace {

constexpr std::uint32_t kMode = 0x00345490, kNextMode = kMode + 4, kLevel = 0x003455d4, kPauseOrInventory = 0x0032d1ec, kTitleStep = 0x01ffe890;

std::atomic<rexsettings::MenuAspect> g_aspect{rexsettings::MenuAspect::stretch};
std::atomic<bool> g_forced{false};
bool g_env_read = false;

rexsettings::MenuAspect env_or(rexsettings::MenuAspect a) {
    using rexsettings::MenuAspect;
    const std::string v = ps2::os::env("PS2_MENU_ASPECT");
    if (v == "stretch") return MenuAspect::stretch;
    if (v == "pillarbox") return MenuAspect::pillarbox;
    if (v == "art") return MenuAspect::art;
    return a;
}

// The gears behind the save, bonus and controls screens: a part, as large as a 4:3 screen, of the mesh of one of the interface's
// layers (Interface::AddMeshLayer, 0x00146550), with a repeating texture. For 16:9 its corners and their places in the texture go
// twice as far from the middle, so the same gears go on to the edges; the size of the part says in which of the two states it is
// (also after a state is loaded).
constexpr std::uint32_t kLayerCount = 0x00345814, kLayers = 0x0034581c;
constexpr std::uint32_t kHalfWidth = 0x42000000, kHalfHeight = 0x41b40000, kDouble = 0x00800000;  // 32.0, 22.5, one more in the exponent

bool ram_pointer(std::uint32_t p) { return p >= 0x00100000u && p < 0x01fff000u && (p & 3u) == 0; }

void scale_gears(std::uint32_t part, float by) {
    const auto change = [&](std::uint32_t at) { ps2::st32(at, std::bit_cast<std::uint32_t>(std::bit_cast<float>(ps2::ld32(at)) * by)); };
    const std::uint32_t begin = ps2::ld32(part), end = begin + ps2::ld32(part + 4);
    unsigned last = 0;
    for (std::uint32_t at = begin; at + 4 <= end;) {  // VIF codes: per batch a header, texture places (V4-32), colors (V4-8), corners (V4-32)
        const std::uint32_t code = ps2::ld32(at), command = code >> 24 & 0x7f, n = code >> 16 & 255;
        at += 4;
        if ((command & 0x60) == 0x60) {
            const std::uint32_t size = ((1 + (command >> 2 & 3)) * (32u >> (command & 3)) / 8 * n + 3) & ~3u;
            if (at + size > end) return;
            if (command == 0x6c && n > 1)
                for (std::uint32_t v = at; v < at + size; v += 16) {
                    change(v), change(v + 4);
                    if (last != 0x6e) change(v + 8), change(v + 12);  // the second layer's place
                }
            last = command, at += size;
        } else if (command == 0x20) at += 4;
        else if (command == 0x30 || command == 0x31) at += 16;
    }
    change(part + 0x80), change(part + 0x84);  // its box, half sizes
}

void gears_in(std::uint32_t list, std::uint32_t count, bool wide, int depth) {
    if (!ram_pointer(list) || count > 32) return;
    const std::uint32_t from = wide ? 0 : kDouble;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t node = ps2::ld32(list + 4 * i);
        if (!ram_pointer(node)) continue;
        const std::uint32_t mesh = ps2::ld32(node + 0x10), parts = ram_pointer(mesh) ? ps2::ld32(mesh) : 0;
        for (std::uint32_t n = 0; ram_pointer(parts) && n < ps2::ld32(mesh + 4) && n < 4; ++n) {
            const std::uint32_t part = parts + 0x90 * n, data = ps2::ld32(part);
            if (ps2::ld32(part + 0x80) != kHalfWidth + from || ps2::ld32(part + 0x84) != kHalfHeight + from) continue;
            if (!ram_pointer(data) || ps2::ld32(part + 4) > 0x4000) continue;
            // the texture of the first corner: a picture that does not repeat is left alone
            if (std::fabs(std::bit_cast<float>(ps2::ld32(data + 0x24))) > 1.5f) scale_gears(part, wide ? 2.0f : 0.5f);
        }
        if (depth < 5) gears_in(ps2::ld32(node + 0x1c), ps2::ld32(node + 0x14), wide, depth + 1);
    }
}

void gears_vblank() {
    if (pal_menus()) gears_in(ps2::ld32(kLayers), ps2::ld32(kLayerCount), ps2::widescreen(), 0);
}

}  // namespace

bool menu_wants_43() {
    if (!pal_menus() || ps2::ld32(kMode) != ps2::ld32(kNextMode)) return false;
    const auto mode = ps2::ld32(kMode);
    // 0x1ffe890 is a stack slot of the running loop: 0x50000 in the title demo (logos, intro, "press start", in modes 0 and 1),
    // 1..4 in the title menu (1 fade-in, 2 main menu, 3 fade-out, 4 difficulty) and a return address (0x19d9bc) in play
    const auto step = ps2::ld32(kTitleStep);
    if ((mode == 0 || mode == 1) && step == 0x50000 && ps2::ld32(kLevel) != 0) return true;  // a loading screen can show 0x50000 too, without a level
    if ((mode == 3 || mode == 4) && step >= 1 && step <= 4) return true;  // (4 lines in the main menu, with EXIT GAME)
    if (ps2::ld32(kLevel) == 0) return mode == 0xC || mode == 0xE || mode == 0x12 || mode == 0x17;
    // 0x32d1ec turns 2 when Select is pressed. Not the mode: it is how many texts are on the screen, and each item's hint has its own
    return ps2::ld32(kPauseOrInventory) == 2;
}

void menu_aspect_set(rexsettings::MenuAspect a) {
    g_aspect = env_or(a);
    g_env_read = true;
}

bool menu_aspect_forced() { return g_forced.load(); }

bool menu_aspect_is_art() { return g_aspect.load() == rexsettings::MenuAspect::art; }

bool menu_aspect_art() { return menu_aspect_forced() && menu_aspect_is_art(); }

void menu_aspect_user_choice() { g_forced = false; }

void menu_aspect_vblank() {
    if (!g_env_read) menu_aspect_set(g_aspect);  // headless: no window ever called menu_aspect_set
    static std::uint64_t last_frame = ~0ull;  // once per frame whatever the wiring (window, headless, PS2_THREADS=1)
    if (ps2::frames_run() == last_frame) return;
    last_frame = ps2::frames_run();
    gears_vblank();
    static const bool trace = !ps2::os::env("PS2_MENU_ASPECT_TRACE").empty();  // diagnosis: the RAM the rules read, at each change
    if (trace) {
        static std::uint32_t seen[5] = {};
        const std::uint32_t now[5] = {ps2::ld32(kMode), ps2::ld32(kNextMode), ps2::ld32(kTitleStep), ps2::ld32(kPauseOrInventory), ps2::ld32(kLevel) != 0};
        if (std::memcmp(seen, now, sizeof now)) {
            std::memcpy(seen, now, sizeof now);
            std::fprintf(stderr, "[menu-aspect-trace] f=%llu mode=%x next=%x step=%x 32d1ec=%x level=%u want=%d\n",
                         static_cast<unsigned long long>(last_frame), now[0], now[1], now[2], now[3], now[4], menu_wants_43());
        }
    }
    // the change needs the same answer on 2 vblanks in a row: a mode transition frame does not flip the shape
    static int agree = 0;
    const bool forced = g_forced.load();
    const bool on = g_aspect.load() != rexsettings::MenuAspect::stretch;
    const bool want = on && ps2::aspect_switchable() && (forced || ps2::widescreen()) && menu_wants_43();
    if (want == forced) {
        agree = 0;
        return;
    }
    if (++agree < 2) return;
    agree = 0;
    g_forced = want;
    ps2::request_widescreen(!want);
    std::fprintf(stderr, "[menu-aspect] %s no quadro %llu (%s)\n", want ? "4:3" : "16:9", static_cast<unsigned long long>(ps2::frames_run()),
                 want ? "menu aberto" : on ? "menu fechado" : "opcao desligada");
}

}  // namespace maximo
