#include "maximo_menu_aspect.hpp"

#include "maximo_menu_mouse.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "settings.hpp"

#include <atomic>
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

}  // namespace

bool menu_wants_43() {
    if (!pal_menus() || ps2::ld32(kMode) != ps2::ld32(kNextMode)) return false;
    const auto mode = ps2::ld32(kMode);
    // 0x1ffe890 is a stack slot of the running loop: 0x50000 in the title demo (logos, intro, "press start", in modes 0 and 1),
    // 1..4 in the title menu (1 fade-in, 2 main menu, 3 fade-out, 4 difficulty) and a return address (0x19d9bc) in play
    const auto step = ps2::ld32(kTitleStep);
    if ((mode == 0 || mode == 1) && step == 0x50000 && ps2::ld32(kLevel) != 0) return true;  // a loading screen can show 0x50000 too, without a level
    if (mode == 3 && step >= 1 && step <= 4) return true;
    if (ps2::ld32(kLevel) == 0) return mode == 0xC || mode == 0xE || mode == 0x12 || mode == 0x17;
    // 0x32d1ec turns 2 when Select is pressed: the inventory slides in for ~20 frames in mode 0 before mode 1
    // (5: an item's hint box; 3: the hint box of some items, such as the Iron Key and Spark Aura)
    return (mode == 0 || mode == 1 || mode == 3 || mode == 5) && ps2::ld32(kPauseOrInventory) == 2;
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
