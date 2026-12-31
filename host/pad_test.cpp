// Tests the game controller path without a controller: SDL virtual controllers go through host/window.cpp (the code a window
// run uses) into the console's controller ports (runtime/src/iop/sio2.cpp), and the test reads back the bytes a game's pad
// driver gets, the way the IOP asks for them. No game is needed.
//
//   ninja -C build/native-<game> ps2padtest && build/native-<game>/ps2padtest
//
// It prints every check and ends with "pad test: N checks, M failed"; the exit code is 1 when one failed.

#define SDL_MAIN_HANDLED
#include "maximo_debug.hpp"
#include "maximo_random.hpp"
#include "maximo_sword.hpp"
#include "maximo_sword_hud.hpp"
#include "maximo_hud.hpp"
#include "iop/sio2.hpp"
#include "ps2/system.hpp"
#include "../runtime/src/gs/gpu/pcsx2tex.hpp"
#include "f1_game_art.hpp"
#include "f1_sounds.hpp"
#include "f1_text.hpp"
#include "maximo_options.hpp"
#include "ps2/memory.hpp"
#include "quickmenu.hpp"
#include "window.hpp"
#include "settings.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

int g_checks = 0, g_failed = 0;

// One pass of the window's input code, then the frame boundary the emulation would reach: the host's pad state only goes on to the
// console's ports when the emulation takes it over once per frame (latch_pads in runtime/src/system.cpp, since 2026-10-25).
void pump() {
    poll_input();
    ps2::latch_pads_now();
}

void check(bool ok, const char *format, ...) {
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("  [%s] ", ok ? "ok" : "FAIL");
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::printf("\n");
}

// One exchange with the controller in `port` (0 or 1) as the IOP's pad driver makes it: the command bytes go into the SIO2
// FIFO and the same number of bytes comes back.
std::vector<std::uint8_t> exchange(int port, std::vector<std::uint8_t> command) {
    namespace sio2 = ps2::iop::sio2;
    sio2::write(0x1F808268u, 0xCu);
    const auto n = static_cast<std::uint32_t>(command.size());
    sio2::write(0x1F808200u, static_cast<std::uint32_t>(port) | (n << 8) | (n << 18));
    for (std::uint8_t b : command) sio2::write(0x1F808260u, b);
    std::vector<std::uint8_t> answer;
    for (std::uint32_t i = 0; i < n; ++i) answer.push_back(static_cast<std::uint8_t>(sio2::read(0x1F808264u)));
    return answer;
}

// the PS2 pad's state request (0x42) in pressure mode: 21 bytes back, buttons active low in 3 and 4, then the sticks (right
// x, right y, left x, left y) and twelve pressures (right left up down triangle circle cross square L1 R1 L2 R2)
std::vector<std::uint8_t> poll_state(int port, std::uint8_t small = 0, std::uint8_t large = 0) {
    std::vector<std::uint8_t> command(21, 0);
    command[0] = 0x01;
    command[1] = 0x42;
    command[3] = small;
    command[4] = large;
    return exchange(port, command);
}

std::uint16_t buttons(const std::vector<std::uint8_t> &a) { return static_cast<std::uint16_t>(~(a[3] | (a[4] << 8))); }

// what a game's pad library does at start: config mode, analog and locked, all pressures on, motors 0 and 1, config off
void set_up_pad(int port) {
    exchange(port, {0x01, 0x43, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00});
    exchange(port, {0x01, 0x44, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00});
    exchange(port, {0x01, 0x4F, 0x00, 0xFF, 0xFF, 0x03, 0x00, 0x00, 0x00});
    exchange(port, {0x01, 0x4D, 0x00, 0x00, 0x01, 0xFF, 0xFF, 0xFF, 0xFF});
    exchange(port, {0x01, 0x43, 0x00, 0x00, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A});
}

struct Virtual {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
    int rumbles = 0;
};
Virtual g_virtual[2];

int SDLCALL on_rumble(void *user, Uint16 low, Uint16 high) {
    Virtual &v = *static_cast<Virtual *>(user);
    v.low = low;
    v.high = high;
    ++v.rumbles;
    return 0;
}

void plug(int n) {
    g_virtual[n] = Virtual{};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = n ? "pad test controller B" : "pad test controller A";
    desc.userdata = &g_virtual[n];
    desc.Rumble = on_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    g_virtual[n].joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!g_virtual[n].joystick) {
        std::printf("cannot attach a virtual controller: %s\n", SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(g_virtual[n].joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(g_virtual[n].joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
}

void unplug(int n) {
    const SDL_JoystickID id = SDL_JoystickInstanceID(g_virtual[n].joystick);
    SDL_JoystickClose(g_virtual[n].joystick);
    g_virtual[n].joystick = nullptr;
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_JoystickGetDeviceInstanceID(i) == id) {
            SDL_JoystickDetachVirtual(i);
            break;
        }
}

void button(int n, SDL_GameControllerButton b, bool down) {
    SDL_JoystickSetVirtualButton(g_virtual[n].joystick, b, down ? SDL_PRESSED : SDL_RELEASED);
    pump();
}

void axis(int n, SDL_GameControllerAxis a, int value) {
    SDL_JoystickSetVirtualAxis(g_virtual[n].joystick, a, static_cast<Sint16>(value));
    pump();
}

// a trigger value as the game controller layer gives it (0..32767) set on the virtual joystick's whole range
void trigger(int n, SDL_GameControllerAxis a, int value) { axis(n, a, std::min(value * 2 - 32768, 32767)); }

struct Expect {
    SDL_GameControllerButton sdl;
    const char *name;
    int bit;
    int pressure;  // index in the pressure bytes, -1 for buttons without one
};

constexpr Expect kButtons[] = {
    {SDL_CONTROLLER_BUTTON_A, "A -> cross", 14, 6},
    {SDL_CONTROLLER_BUTTON_B, "B -> circle", 13, 5},
    {SDL_CONTROLLER_BUTTON_X, "X -> square", 15, 7},
    {SDL_CONTROLLER_BUTTON_Y, "Y -> triangle", 12, 4},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, "LB -> L1", 10, 8},
    {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, "RB -> R1", 11, 9},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, "left stick press -> L3", 1, -1},
    {SDL_CONTROLLER_BUTTON_RIGHTSTICK, "right stick press -> R3", 2, -1},
    {SDL_CONTROLLER_BUTTON_BACK, "Back/View -> select", 0, -1},
    {SDL_CONTROLLER_BUTTON_START, "Start/Menu -> start", 3, -1},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, "d-pad up -> up", 4, 2},
    {SDL_CONTROLLER_BUTTON_DPAD_DOWN, "d-pad down -> down", 6, 3},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, "d-pad left -> left", 7, 1},
    {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, "d-pad right -> right", 5, 0},
};

void send_key(SDL_Scancode key, Uint16 modifiers = 0) {
    SDL_Event e{};
    e.type = SDL_KEYDOWN;
    e.key.state = SDL_PRESSED;
    e.key.keysym.scancode = key;
    e.key.keysym.mod = modifiers;
    SDL_PushEvent(&e);
    e.type = SDL_KEYUP;
    e.key.state = SDL_RELEASED;
    SDL_PushEvent(&e);
    pump();
}

void focus(Uint8 event) {
    SDL_Event e{};
    e.type = SDL_WINDOWEVENT;
    e.window.event = event;
    SDL_PushEvent(&e);
    pump();
}

void tap(SDL_GameControllerButton b) {
    button(0, b, true);
    button(0, b, false);
}

int settings_test(const std::string &path) {
    namespace fs = std::filesystem;
    std::error_code error;
    if (!fs::create_directories(ps2::os::path(path), error)) {
        std::fprintf(stderr, "Use a new directory for --settings.\n");
        return 1;
    }
    const auto ini = path + "/rex-settings.ini", legacy = path + "/keys.ini";
    const std::string legacy_text = "# Custom base layout\ncross = P\nroll = Left Ctrl\nrage = V\nmenu = F10\n";
    std::ofstream(ps2::os::path(legacy)) << legacy_text;
    std::ofstream(ps2::os::path(ini)) << "renderer = nonexistent\nscale = 91\nfps = maybe\npad.deadzone = 90\npad.weapon_switch = invalid\n";
    const auto fallback = rexsettings::load(ini);
    check(fallback.renderer == rexsettings::Renderer::automatic && !fallback.scale && !fallback.fps && !fallback.scene_bars && !fallback.pad.deadzone &&
          fallback.pad.weapon_switch == rexsettings::WeaponSwitch::original, "invalid values recover safe defaults");
    const auto composition_ini = path + "/composition.ini";
    std::ofstream(ps2::os::path(composition_ini)) << "sharp_2d = 0\nlook = 1\ncurrent_field = on\nalign_fields = on\nmotion_fields = on\n"
        "dual_motion_fields = off\narea_reduction = on\nsharp_reduction = off\nkey.roll = 224\nkey.rage = 25\ncas = on\n";
    auto dropped = rexsettings::load(composition_ini);
    std::string dropped_why;
    check(dropped.cas && rexsettings::save(composition_ini, dropped, dropped_why), "a profile with the old picture choices still loads and saves");
    {
        std::ifstream saved(ps2::os::path(composition_ini));
        const std::string text(std::istreambuf_iterator<char>(saved), {});
        check(text.find("\nlook") == text.npos && text.find("_fields") == text.npos && text.find("_reduction") == text.npos &&
              text.find("sharp_2d") == text.npos && text.find("cas = on") != text.npos, "saving drops the old picture choices and keeps CAS");
        check(text.find("key.roll") == text.npos && text.find("key.rage") == text.npos, "saving drops the roll and rage keys");
    }
    const auto switch_path = path + "/weapon-switch-roundtrip.ini";
    check(rexsettings::load(switch_path).pad.weapon_switch == rexsettings::WeaponSwitch::original, "missing weapon switch preference defaults to PS2");
    std::ofstream(ps2::os::path(switch_path)) << "pad.weapon_switch = radial\npad.weapon_wheel = 16\npad.deadzone = 10\n";
    auto settings = rexsettings::load(switch_path);
    check(settings.pad.weapon_switch == rexsettings::WeaponSwitch::original && settings.pad.deadzone == 10, "a profile with the old weapon wheel goes back to the PS2's switch");
    std::string why;
    settings.pad.weapon_switch = rexsettings::WeaponSwitch::dpad;
    check(rexsettings::save(switch_path, settings, why) && rexsettings::load(switch_path).pad.weapon_switch == rexsettings::WeaponSwitch::dpad,
          "D-pad mode survives saving and loading the preferences");
    check(rexsettings::save(switch_path, fallback, why) && rexsettings::load(switch_path).pad.weapon_switch == rexsettings::WeaponSwitch::original,
          "original L2 can be restored in the preferences");
    {
        const auto aspect_path = path + "/aspect-roundtrip.ini";
        check(rexsettings::load(aspect_path).aspect == -1, "a profile without a shape choice leaves it undefined");
        auto wide = rexsettings::Preferences{};
        wide.aspect = 1;
        check(rexsettings::save(aspect_path, wide, why) && rexsettings::load(aspect_path).aspect == 1, "aspect = 16:9 survives saving and loading");
        wide.aspect = 0;
        check(rexsettings::save(aspect_path, wide, why) && rexsettings::load(aspect_path).aspect == 0, "aspect = 4:3 survives saving and loading");
        std::ofstream(ps2::os::path(aspect_path)) << "aspect = 21:9\n";
        check(rexsettings::load(aspect_path).aspect == -1, "an invalid aspect value is ignored");
    }
    {
        const auto tex_path = path + "/texture-pack-roundtrip.ini";
        check(!rexsettings::load(tex_path).texture_pack, "texture_pack is off by default");
        std::ofstream(ps2::os::path(tex_path)) << "texture_pack = on\n";
        check(rexsettings::load(tex_path).texture_pack, "texture_pack = on is read");
        auto tex = rexsettings::load(tex_path);
        check(rexsettings::save(tex_path, tex, why) && rexsettings::load(tex_path).texture_pack, "texture_pack survives saving and loading");
        std::ofstream(ps2::os::path(tex_path)) << "anisotropic = 8\n";
        tex = rexsettings::load(tex_path);
        check(tex.anisotropic == 8 && rexsettings::save(tex_path, tex, why) && rexsettings::load(tex_path).anisotropic == 8, "anisotropic = 8 survives saving and loading");
        std::ofstream(ps2::os::path(tex_path)) << "anisotropic = 3\n";
        check(rexsettings::load(tex_path).anisotropic == 1, "an anisotropic that is no power of two falls back to off");
        std::ofstream(ps2::os::path(tex_path)) << "texture_pack = banana\n";
        check(!rexsettings::load(tex_path).texture_pack, "an unknown texture_pack falls back to off");
    }
    {
        // The F1 menu's pictures come from the player's disc: a file that is not the known one leaves the other theme.
        std::vector<std::uint8_t> screen(42452), letters(108320);
        const auto head = [](std::vector<std::uint8_t> &file, std::size_t at, int w, int h, int format) {
            file[at] = std::uint8_t(w), file[at + 1] = std::uint8_t(h), file[at + 2] = std::uint8_t(format);
        };
        head(screen, 60, 7, 7, 0x14), head(screen, 8584, 8, 7, 0x13), head(letters, 0xA5D4, 9, 8, 0x14);
        const std::uint8_t color[4] = {200, 100, 50, 0x80};
        std::copy(color, color + 4, letters.begin() + 0xA5D4 + 60 + 4);  // palette entry 1
        letters[0xA5D4 + 60 + 256 + 16] = 1;                             // the first pixel uses it
        const auto disc = [&](const std::string &name, std::vector<std::uint8_t> &out) {
            out = name.find("FONT") != name.npos ? letters : screen;
            return !out.empty();
        };
        f1art::Art art;
        check(f1art::load(art, disc) && art.gears.w == 128 && art.frame.w == 256 && art.font.h == 256, "the F1 pictures load from known files");
        check(art.font.rgba[0] == 0xFF3264C8u && art.font.rgba[1] == 0, "a pixel of the F1 letters takes its color from the palette");
        {
            namespace tex = ps2::gs::gpu::pcsx2tex;
            const auto folder = std::filesystem::temp_directory_path() / ("ps2padtest-pack-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::filesystem::create_directories(folder);
            check(f1art::load_pack(art, ps2::os::utf8(folder)) == 0 && art.font.hd.empty(), "an empty texture pack leaves the F1 pictures");
            // twice the size, red, opaque in the GS's units
            std::vector<std::uint32_t> dds(32 + 1024 * 512, 0x800000FFu);
            std::fill_n(dds.begin(), 32, 0u);
            dds[0] = 0x20534444, dds[1] = 124, dds[2] = 0x100F, dds[3] = 512, dds[4] = 1024, dds[5] = 4096;
            dds[19] = 32, dds[20] = 0x41, dds[22] = 32, dds[23] = 0xFF, dds[24] = 0xFF00, dds[25] = 0xFF0000, dds[26] = 0xFF000000, dds[27] = 0x1000;
            const auto file = folder / (tex::filename({art.font.pixels_hash, art.font.colors_hash, art.font.bits}, true) + ".dds");
            std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char *>(dds.data()), std::streamsize(dds.size() * 4));
            check(f1art::load_pack(art, ps2::os::utf8(folder)) == 1 && art.gears.hd.empty() && art.font.hd.size() == 2, "the F1 letters come from the texture pack");
            check(art.font.hd.size() == 2 && art.font.hd[1].size() == 1024 * 512 && art.font.hd[1][0] == 0xFF0000FFu, "at its size and colors");
            check(art.font.rgba[0] == 0xFF3264C8u, "and the game's own letters stay for when the pack is off");
            std::error_code error;
            std::filesystem::remove(file, error), std::filesystem::remove(folder, error);
        }
        letters.pop_back();
        check(!f1art::load(art, disc), "a cut font file is refused");
        letters.push_back(0), screen[8586] = 0;
        check(!f1art::load(art, disc) && art.font.w == 512, "a file of another format is refused and the pictures stay");
        letters.clear();
        check(!f1art::load(art, disc), "a missing file is refused");
    }
    {
        // The sounds of the game's OPTIONS: a bank with the four of them, one block of ADPCM each.
        std::vector<std::uint8_t> bank(32 + 4 * 24 + 16 + 4 * 16);
        const auto put = [&](std::size_t at, std::uint32_t v) { std::memcpy(bank.data() + at, &v, 4); };
        put(4, 4);
        for (std::uint32_t i = 0; i < 4; ++i) {
            constexpr std::uint32_t kIds[] = {0x40, 0x41, 0x1C5, 0x1C7};
            put(32 + i * 24, kIds[i]), put(36 + i * 24, i * 16), put(40 + i * 24, 4096 << 16 | 4096), put(48 + i * 24, 75);
            const std::size_t block = 32 + 4 * 24 + 16 + i * 16;
            bank[block + 1] = i == 3 ? 7 : 1, bank[block + 2] = 1;  // its first sample is 4096, the others 0
        }
        const auto disc = [&](const std::string &, std::vector<std::uint8_t> &out) { return !(out = bank).empty(); };
        std::int16_t out[128] = {};
        check(f1sound::load(disc), "the F1 sounds load from a known bank");
        f1sound::mix(out, 64);
        check(!out[0] && !out[56], "the F1 menu is silent until something happens in it");
        f1sound::play(f1sound::Sound::move), f1sound::mix(out, 64);
        check(out[0] > 0 && out[1] == out[0] && !out[2] && !out[56], "a sound of F1 plays once, on both sides");
        std::fill(std::begin(out), std::end(out), std::int16_t{0});
        f1sound::preview(true), f1sound::mix(out, 64), f1sound::preview(false);
        check(out[0] > 0 && out[56] == out[0], "the effects volume's own sound goes on");
        std::fill(std::begin(out), std::end(out), std::int16_t{0});
        f1sound::volume(0), f1sound::play(f1sound::Sound::move), f1sound::mix(out, 64), f1sound::volume(100);
        check(!out[0], "the effects volume counts for F1 too");
        put(36, 0xFFFFFF0);
        check(!f1sound::load(disc), "a bank that points outside itself is refused");
        bank.resize(20);
        check(!f1sound::load(disc), "a cut bank is refused");
    }
    {
        // The game's own options as F1 reads them from its memory (MemorySetting, 10 bytes; the default ones are in the program).
        using namespace maximo::options;
        constexpr std::uint8_t kGame[] = {7, 0, 0, 1, 40, 70, 0xFE, 0xFF, 4, 0};
        const auto put = [&](std::uint32_t at, int music) {
            for (std::uint32_t i = 0; i < 10; ++i) ps2::st8(at + i, i == 4 ? static_cast<std::uint8_t>(music) : kGame[i]);
        };
        Settings got;
        check(!current(got) && !defaults(got), "no game in memory: F1 has no game options");
        put(0x00253CA8, 50), put(0x003463D8, 40);
        check(current(got) && got == Settings{false, true, 40, 70, -2, 4}, "the game's options are read from its memory");
        check(defaults(got) && got.music == 50, "the game's default options are read");
        put(0x003463D8, 101);
        check(!current(got) && got.music == 50, "a volume out of range is refused");
        change({true, false, 10, 20, 0, 0});
        check(current(got) && got.music == 10, "a change shows before the game takes it");
    }
    {
        const auto fmv_path = path + "/fmv-aspect-roundtrip.ini";
        using rexsettings::MovieAspect;
        check(rexsettings::load(fmv_path).fmv_aspect == MovieAspect::pillarbox, "a profile without a choice shows films 4:3 with bars (default)");
        auto fmv = rexsettings::Preferences{};
        for (const auto mode : {MovieAspect::stretch, MovieAspect::zoom, MovieAspect::pillarbox}) {
            fmv.fmv_aspect = mode;
            check(rexsettings::save(fmv_path, fmv, why) && rexsettings::load(fmv_path).fmv_aspect == mode, "fmv_aspect survives saving and loading");
        }
        std::ofstream(ps2::os::path(fmv_path)) << "fmv_aspect = zoom\n";
        check(rexsettings::load(fmv_path).fmv_aspect == MovieAspect::zoom, "fmv_aspect = zoom is read");
        std::ofstream(ps2::os::path(fmv_path)) << "fmv_aspect = banana\n";
        check(rexsettings::load(fmv_path).fmv_aspect == MovieAspect::pillarbox, "an unknown fmv_aspect falls back to the default");
    }
    {
        const auto menu_path = path + "/menu-aspect-roundtrip.ini";
        using rexsettings::MenuAspect;
        check(rexsettings::load(menu_path).menu_aspect == MenuAspect::stretch, "a profile without a choice stretches the menus (default)");
        auto menu = rexsettings::Preferences{};
        for (const auto mode : {MenuAspect::art, MenuAspect::pillarbox, MenuAspect::stretch}) {
            menu.menu_aspect = mode;
            check(rexsettings::save(menu_path, menu, why) && rexsettings::load(menu_path).menu_aspect == mode, "menu_aspect survives saving and loading");
        }
        std::ofstream(ps2::os::path(menu_path)) << "menu_aspect = banana\n";
        check(rexsettings::load(menu_path).menu_aspect == MenuAspect::stretch, "an unknown menu_aspect falls back to the default");
    }
    {
        const auto cam_path = path + "/camera-mode-roundtrip.ini";
        using rexsettings::CameraMode;
        check(rexsettings::load(cam_path).camera_mode == CameraMode::classic, "a profile without a choice keeps the classic camera (default)");
        auto cam = rexsettings::Preferences{};
        for (const auto mode : {CameraMode::modern, CameraMode::classic}) {
            cam.camera_mode = mode, cam.scene_bars = true, cam.hud_size = 75, cam.pad.icons = rexsettings::Icons::xbox;
            check(rexsettings::save(cam_path, cam, why) && rexsettings::load(cam_path).camera_mode == mode && rexsettings::load(cam_path).scene_bars && rexsettings::load(cam_path).hud_size == 75 && rexsettings::load(cam_path).pad.icons == rexsettings::Icons::xbox, "camera_mode, hud_size and pad.icons survive saving and loading");
        }
        for (const std::array<bool, 4> invert : {std::array{true, false, false, true}, std::array{false, true, true, false}, std::array{false, false, false, false}}) {
            cam.mouse_invert = invert, cam.pad.invert[4] = invert[2], cam.pad.invert[5] = invert[3];
            check(rexsettings::save(cam_path, cam, why) && rexsettings::load(cam_path).mouse_invert == invert && rexsettings::load(cam_path).pad.invert == cam.pad.invert, "the mouse inversion survives saving and loading");
        }
        std::ofstream(ps2::os::path(cam_path)) << "camera_mode = modern\nhud_size = 400\n";
        check(rexsettings::load(cam_path).camera_mode == CameraMode::modern && rexsettings::load(cam_path).hud_size == 100, "camera_mode = modern is read, a hud_size out of range is not");
        std::ofstream(ps2::os::path(cam_path)) << "camera_mode = banana\n";
        check(rexsettings::load(cam_path).camera_mode == CameraMode::classic, "an unknown camera_mode falls back to classic");
    }
    {
        const auto ao_path = path + "/ao-roundtrip.ini";
        const auto none = rexsettings::load(ao_path);
        check(none.ao_mode == ps2::rexao::Mode::off && none.ao_intensity == ps2::rexao::Settings{}.intensity, "a profile without a choice leaves ReX Lighting off");
        auto ao = rexsettings::Preferences{};
        ao.ao_mode = ps2::rexao::Mode::ssao;
        ao.ao_quality = ps2::rexao::Quality::high;
        ao.ao_intensity = 70;
        ao.ao_radius = 150;
        check(!none.ao_temporal, "a profile without a choice leaves the temporal filter off");
        ao.ao_temporal = true;
        check(rexsettings::save(ao_path, ao, why), "ReX Lighting settings save");
        const auto back = rexsettings::load(ao_path);
        check(back.ao_mode == ps2::rexao::Mode::ssao && back.ao_quality == ps2::rexao::Quality::high && back.ao_intensity == 70 &&
                  back.ao_radius == 150 && back.ao_temporal,
              "ao_mode, ao_quality, ao_intensity, ao_radius and ao_temporal survive saving and loading");
        ao.ao_mode = ps2::rexao::Mode::gtao;
        check(rexsettings::save(ao_path, ao, why) && rexsettings::load(ao_path).ao_mode == ps2::rexao::Mode::gtao, "ao_mode = gtao survives saving and loading");
        check(!none.dyn_light, "a profile without a choice leaves the dynamic light off");
        ao.dyn_light = true;
        check(rexsettings::save(ao_path, ao, why) && rexsettings::load(ao_path).dyn_light, "dyn_light = on survives saving and loading");
        check(!none.dyn_light && none.effect_light == 100, "a profile without a choice leaves the light off, its effects at full");
        check(none.bloom_strength == 60 && none.color_grade_strength == 60, "a profile without the strengths keeps the picture it had (60%)");
        ao.bloom_strength = 35, ao.color_grade_strength = 100, ao.fog = 45, ao.particles = 70, ao.effect_light = 30, ao.depth_of_field = 25, ao.bounce_light = 35, ao.water_reflection = 45;
        check(rexsettings::save(ao_path, ao, why) && rexsettings::load(ao_path).bloom_strength == 35 && rexsettings::load(ao_path).color_grade_strength == 100 && none.fog == 50 && rexsettings::load(ao_path).fog == 45 && none.particles == 50 && rexsettings::load(ao_path).particles == 70 && rexsettings::load(ao_path).effect_light == 30 && none.depth_of_field == 0 && rexsettings::load(ao_path).depth_of_field == 25 && none.bounce_light == 50 && rexsettings::load(ao_path).bounce_light == 35 && none.water_reflection == 50 && rexsettings::load(ao_path).water_reflection == 45, "the bloom, colour, fog and particle strengths survive saving and loading");
        ao.bloom_strength = 0;
        check(rexsettings::save(ao_path, ao, why) && rexsettings::load(ao_path).bloom_strength == 0 && rexsettings::load(ao_path).color_grade_strength == 100, "bloom at 0% (off) survives saving and loading, alone");
        ao.ao_temporal = false;
        check(rexsettings::save(ao_path, ao, why) && !rexsettings::load(ao_path).ao_temporal, "ao_temporal = off survives saving and loading");
        std::ofstream(ps2::os::path(ao_path)) << "ao_mode = hbao\nao_intensity = 900\n";
        const auto bad = rexsettings::load(ao_path);
        check(bad.ao_mode == ps2::rexao::Mode::off && bad.ao_intensity == ps2::rexao::Settings{}.intensity, "invalid ReX Lighting values fall back to the defaults");
    }
    {
        // The F1 menu language (F1IDIOMA-01): ui_language in rex-settings.ini and the table behind f1text::tr.
        const auto ui_path = path + "/ui-language-roundtrip.ini";
        check(rexsettings::load(ui_path).ui_language == "pt-BR", "a profile without ui_language shows the menu in pt-BR");
        for (const char *code : f1text::kLanguageCodes) {
            auto chosen = rexsettings::Preferences{};
            chosen.ui_language = code;
            check(rexsettings::save(ui_path, chosen, why) && rexsettings::load(ui_path).ui_language == code, "ui_language survives saving and loading");
        }
        std::ofstream(ps2::os::path(ui_path)) << "ui_language = klingon\n";
        check(rexsettings::load(ui_path).ui_language == "pt-BR", "an unknown ui_language falls back to pt-BR");
        f1text::set_language("en");
        check(std::string(f1text::tr("Aplicar")) == "Apply" && f1text::language() == "en", "tr gives the English text after set_language(en)");
        check(std::string(f1text::tr("Texto fora da tabela")) == "Texto fora da tabela", "tr keeps an unknown text as it is");
        f1text::set_language("klingon");
        check(f1text::language() == "pt-BR" && std::string(f1text::tr("Aplicar")) == "Aplicar", "an unknown menu language is pt-BR");
        bool complete = f1text::row_count() > 0;
        for (std::size_t row = 0; row < f1text::row_count(); ++row)
            for (int lang = 0; lang < f1text::kLanguageCount; ++lang)
                if (!*f1text::cell(row, lang)) {
                    complete = false;
                    std::fprintf(stderr, "[f1text] row %zu has an empty cell for %s\n", row, f1text::kLanguageCodes[lang]);
                }
        check(complete, "every F1 text row has six non-empty cells");
    }    {
        // The launcher writes `language = ...` before starting the game (docs/maximo-rex/boot-moderno.md).
        const auto language_path = path + "/language-roundtrip.ini";
        check(rexsettings::load(language_path).language.empty(), "a profile without a language leaves it to the default (English)");
        std::ofstream(ps2::os::path(language_path)) << "fps = on\nlanguage = german\n";
        auto chosen = rexsettings::load(language_path);
        check(chosen.language == "german" && chosen.fps, "language = german is read next to other settings");
        chosen.fps = false;
        check(rexsettings::save(language_path, chosen, why) && rexsettings::load(language_path).language == "german",
              "saving other preferences keeps the language line");
        std::ofstream(ps2::os::path(language_path)) << "language = portuguese\n";
        check(rexsettings::load(language_path).language == "portuguese", "language = portuguese, the fan translation, is read");
        std::ofstream(ps2::os::path(language_path)) << "language = klingon\n";
        check(rexsettings::load(language_path).language.empty(), "an unknown language is ignored");
    }
    {
        keymap::Config old = keymap::defaults(), own = old;
        std::vector<std::string> problems;
        keymap::parse("cross = Space, Enter, Keypad Enter\ncircle = E, Middle Mouse\nselect = Tab, Backspace\nl1 = Left Shift, Mouse X2\nr2 = R\nroll = Left Ctrl\nrage = V\n", old, problems);
        keymap::yield_taken_keys(old);
        check(problems.empty() && [&] { const auto now = keymap::defaults(); return std::equal(std::begin(old.inputs), std::end(old.inputs), std::begin(now.inputs)); }() && old.inputs[keymap::R2] == keymap::defaults().inputs[keymap::R2] && old.inputs[keymap::L1] == keymap::defaults().inputs[keymap::L1],
              "a keys.ini with the older defaults follows the new ones");
        keymap::parse("l1 = Left Shift\nr2 = R\ncross = 1\n", own, problems);
        keymap::yield_taken_keys(own);
        check(own.inputs[keymap::R2] == std::vector<int>{SDL_SCANCODE_R} && own.inputs[keymap::Weapon1].empty() && own.inputs[keymap::Weapon2].size() == 1,
              "a layout of the player's own stays, and a weapon key gives way to it");
        std::vector<int> changed;
        std::string message;
        keymap::Config shared = keymap::defaults();
        check(keymap::assign_input(shared, keymap::Confirm, SDL_SCANCODE_SPACE, changed, message) && shared.inputs[keymap::Cross] == std::vector<int>{SDL_SCANCODE_SPACE} &&
              keymap::assign_input(shared, keymap::Interact, SDL_SCANCODE_SPACE, changed, message) && shared.inputs[keymap::Cross] == std::vector<int>{SDL_SCANCODE_E},
              "a key serves two actions of different moments, and swaps within one");
        shared.inputs[keymap::Triangle] = {SDL_SCANCODE_LEFTBRACKET};
        check(keymap::short_name(shared, keymap::Back) == "Esc" && keymap::short_name(shared, keymap::Square) == "Mouse 1" &&
              keymap::short_name(shared, keymap::Triangle).empty(), "the names of keys in the game's texts, but for the signs its font lacks");
    }
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    ps2::g_options.quick_dir = path;
    if (!open_window(false)) return 1;
    ps2::iop::sio2::reset();
    pump();
    focus(SDL_WINDOWEVENT_FOCUS_GAINED);
    plug(0);
    pump();
    set_up_pad(0);

    putenv(const_cast<char *>("REX_TESTE=0"));
    send_key(SDL_SCANCODE_F1);
    button(0, SDL_CONTROLLER_BUTTON_A, true);
    check(buttons(poll_state(0)) == 1u << 14, "F1 opens nothing in a released version: the game still has the pad");
    button(0, SDL_CONTROLLER_BUTTON_A, false);
    putenv(const_cast<char *>("REX_TESTE=1"));
    send_key(SDL_SCANCODE_F1);
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 23600);
    button(0, SDL_CONTROLLER_BUTTON_A, true);
    check(!buttons(poll_state(0)) && poll_state(0)[7] == 128, "F1: buttons and sticks are neutral in the menu");
    send_key(SDL_SCANCODE_F1);
    button(0, SDL_CONTROLLER_BUTTON_A, false);
    check(poll_state(0)[7] == 128, "an axis held through menu closure remains blocked");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);
    button(0, SDL_CONTROLLER_BUTTON_A, true);
    check(buttons(poll_state(0)) == 1u << 14, "the first fresh input reaches the PS2 after release");
    button(0, SDL_CONTROLLER_BUTTON_A, false);

    send_key(SDL_SCANCODE_F1);
    for (int i = 0; i < 3; ++i) send_key(SDL_SCANCODE_TAB);
    send_key(SDL_SCANCODE_RETURN);  // controller page
    send_key(SDL_SCANCODE_RIGHT);  // dead zone
    send_key(SDL_SCANCODE_F1);
    check(!rexsettings::load(ini).pad.deadzone, "F1 cancels an unapplied edit");
    send_key(SDL_SCANCODE_F1);
    for (int i = 0; i < 3; ++i) send_key(SDL_SCANCODE_TAB);
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RETURN);  // keyboard and mouse page
    send_key(SDL_SCANCODE_RIGHT);   // mouse sensitivity
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);   // invert the mouse's Y
    for (int i = 0; i < 3; ++i) send_key(SDL_SCANCODE_DOWN);  // past the two of first person
    send_key(SDL_SCANCODE_RETURN);  // walk forward
    send_key(SDL_SCANCODE_P);       // partner action Cross in the custom layout
    send_key(SDL_SCANCODE_RETURN, KMOD_CTRL);
    const auto after_keys = rexsettings::load(ini);
    const auto base = keymap::defaults();
    const auto keys = rexsettings::keyboard(after_keys, base);
    check(keys.inputs[keymap::LeftUp] == std::vector<int>{SDL_SCANCODE_P} &&
          keys.inputs[keymap::Cross] == std::vector<int>{SDL_SCANCODE_W}, "keyboard tab captures and swaps conflicting keys");
    check(after_keys.mouse_sensitivity == 110, "the keyboard and mouse page changes the mouse sensitivity");
    check(!after_keys.mouse_invert[0] && after_keys.mouse_invert[1], "the keyboard and mouse page inverts the mouse camera");

    send_key(SDL_SCANCODE_F1);
    for (int i = 0; i < 3; ++i) tap(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);  // Controls
    tap(SDL_CONTROLLER_BUTTON_A);              // Controller
    for (int i = 0; i < 24; ++i) tap(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    tap(SDL_CONTROLLER_BUTTON_A);  // capture Cross
    tap(SDL_CONTROLLER_BUTTON_B);  // physical B moves to Cross, physical A moves to Circle
    tap(SDL_CONTROLLER_BUTTON_Y);  // Apply
    button(0, SDL_CONTROLLER_BUTTON_B, true);
    check(buttons(poll_state(0)) == 1u << 14, "the remapped SDL button reaches SIO2");
    button(0, SDL_CONTROLLER_BUTTON_B, false);
    button(0, SDL_CONTROLLER_BUTTON_A, true);
    check(buttons(poll_state(0)) == 1u << 13, "the gamepad conflict swaps the other binding");
    button(0, SDL_CONTROLLER_BUTTON_A, false);

    send_key(SDL_SCANCODE_F1);
    for (int i = 0; i < 3; ++i) send_key(SDL_SCANCODE_TAB);
    send_key(SDL_SCANCODE_RETURN);  // Controller
    send_key(SDL_SCANCODE_RIGHT);  // 5% dead zone
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);  // 110% sensitivity
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);  // invert LX
    for (int i = 0; i < 7; ++i) send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);  // disable rumble
    send_key(SDL_SCANCODE_RETURN, KMOD_CTRL);
    const auto after_pad = rexsettings::load(ini);
    check(after_pad.pad.buttons[14] == SDL_CONTROLLER_BUTTON_B && after_pad.pad.deadzone == 5 &&
          after_pad.pad.sensitivity == 110 && after_pad.pad.invert[0] && !after_pad.pad.rumble,
          "gamepad map and tuning were saved together");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 1000);
    check(poll_state(0)[7] == 128, "configured dead zone centers a small deflection");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 16384);
    check(poll_state(0)[7] >= 58 && poll_state(0)[7] <= 64, "configured sensitivity and inversion reach SIO2");
    poll_state(0, 1, 0xC0);
    pump();
    check(g_virtual[0].low == 0 && g_virtual[0].high == 0, "the rumble preference suppresses motor output");

    focus(SDL_WINDOWEVENT_FOCUS_LOST);
    check(poll_state(0)[7] == 128, "loss of focus neutralizes a moving stick");
    focus(SDL_WINDOWEVENT_FOCUS_GAINED);
    check(poll_state(0)[7] == 128, "refocus keeps the held stick blocked");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 16384);
    check(poll_state(0)[7] < 128, "a fresh deflection works after refocus");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);

    // The tab "Mods": the Debug Menu's switch is saved at once, and the rest of the draft is not.
    send_key(SDL_SCANCODE_F1);
    send_key(SDL_SCANCODE_TAB);
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);  // scale, never applied
    const int scale_before = rexsettings::load(ini).scale;
    for (int i = 0; i < 3; ++i) send_key(SDL_SCANCODE_TAB);
    send_key(SDL_SCANCODE_RETURN);
    check(rexsettings::load(ini).debug_menu && maximo::debug::g_on && rexsettings::load(ini).scale == scale_before, "the Debug Menu is switched on at once, by itself");
    send_key(SDL_SCANCODE_F1);  // the OPTIONS close: the panel is over the game from here on. The left stick is inverted and B is cross since above
    {
        const auto tap = [](SDL_GameControllerButton b) { button(0, b, true), button(0, b, false); };
        const auto chord = [] {
            for (const auto b : {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_BACK}) button(0, b, true);
            const bool quiet = !buttons(poll_state(0));
            for (const auto b : {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_BACK}) button(0, b, false);
            return quiet;
        };
        const auto *panel = debug_panel();
        check(!panel, "the panel starts closed");
        const bool quiet = chord();
        panel = debug_panel();
        check(panel && panel->tab == 0 && quiet, "L1 + R1 + Select opens the Debug Menu's panel, and the game sees none of them");
        tap(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
        check(panel->tab == 1 && panel->hover == 0, "R1: the next tab, on its first row");
        tap(SDL_CONTROLLER_BUTTON_LEFTSHOULDER), tap(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
        check(panel->tab == std::ssize(panel->tabs) - 1, "L1 goes back, and around");
        tap(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
        tap(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        const int down = panel->hover;
        tap(SDL_CONTROLLER_BUTTON_DPAD_UP), tap(SDL_CONTROLLER_BUTTON_DPAD_UP);
        check(down == 1 && panel->hover == std::ssize(panel->rows) - 1, "the D-pad moves over the rows, and around");
        button(0, SDL_CONTROLLER_BUTTON_A, true), button(0, SDL_CONTROLLER_BUTTON_X, true);
        axis(0, SDL_CONTROLLER_AXIS_LEFTX, 32767);
        check(buttons(poll_state(0)) == 1u << 15 && poll_state(0)[7] == 0, "in the panel, A stays out of the game; the attack and the stick go on (%04X, %02X)", buttons(poll_state(0)), poll_state(0)[7]);
        button(0, SDL_CONTROLLER_BUTTON_A, false), button(0, SDL_CONTROLLER_BUTTON_X, false);
        axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);
        button(0, SDL_CONTROLLER_BUTTON_B, true);
        check(!debug_panel() && !buttons(poll_state(0)), "B closes it, and the game does not see that B");
        button(0, SDL_CONTROLLER_BUTTON_B, false);
        button(0, SDL_CONTROLLER_BUTTON_B, true);
        check(buttons(poll_state(0)) == 1u << 14, "closed, B is the game's again (%04X)", buttons(poll_state(0)));
        button(0, SDL_CONTROLLER_BUTTON_B, false);
        chord(), chord();
        check(!debug_panel(), "the same three buttons close it");
        button(0, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, true), button(0, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, true);
        const auto at_once = buttons(poll_state(0));
        SDL_Delay(350);
        pump();
        check(at_once == 1u << 10 && buttons(poll_state(0)) == (1u << 10 | 1u << 11), "L1 + R1 alone reach the game, the second one a moment later (%04X, %04X)", at_once, buttons(poll_state(0)));
        button(0, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, false), button(0, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, false);
        maximo::debug::g_on = false;
        chord();
        check(!debug_panel(), "with the Debug Menu off, they do nothing");
        maximo::debug::g_on = true;
    }
    button(0, SDL_CONTROLLER_BUTTON_GUIDE, true), button(0, SDL_CONTROLLER_BUTTON_GUIDE, false);
    for (int i = 0; i < 4; ++i) send_key(SDL_SCANCODE_TAB);
    maximo::hud::g_hidden = true;  // as the panel over the game does
    send_key(SDL_SCANCODE_RETURN);  // off
    check(!rexsettings::load(ini).debug_menu && !maximo::debug::g_on && !maximo::hud::g_hidden, "switched off, the Debug Menu undoes what it changed");
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RETURN);
    check(rexsettings::load(ini).sword_hud && maximo::swordhud::g_on, "the sword's HUD is switched on at once, by itself");
    send_key(SDL_SCANCODE_RETURN);
    check(!rexsettings::load(ini).sword_hud && !maximo::swordhud::g_on, "and off");
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RETURN);
    check(rexsettings::load(ini).random_enemies && maximo::random::g_on && !maximo::debug::g_on, "the random enemies are switched on at once, by themselves");
    send_key(SDL_SCANCODE_RETURN);
    check(!rexsettings::load(ini).random_enemies && !maximo::random::g_on, "and off");
    send_key(SDL_SCANCODE_F1);
    maximo::sword::g_file = "imported";
    send_key(SDL_SCANCODE_F1);  // the row is there from the opening on
    for (int i = 0; i < 4; ++i) send_key(SDL_SCANCODE_TAB);
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RETURN);
    check(rexsettings::load(ini).sword_drops && maximo::sword::on(), "once they are imported, the first Maximo's pickups are switched on and kept");
    send_key(SDL_SCANCODE_RETURN);
    check(!rexsettings::load(ini).sword_drops && !maximo::sword::on(), "and off");
    maximo::sword::g_file.clear();
    send_key(SDL_SCANCODE_F1);
    maximo::debug::g_on = true;
    send_key(SDL_SCANCODE_F2);
    check(!maximo::debug::g_fly_locked, "F2 does nothing without the free camera");
    maximo::debug::g_fly = true;
    send_key(SDL_SCANCODE_F2);
    const bool locked = maximo::debug::g_fly_locked;
    send_key(SDL_SCANCODE_F2);
    check(locked && !maximo::debug::g_fly_locked, "F2 locks the free camera and lets it go");
    maximo::debug::g_on = maximo::debug::g_fly = false;

    send_key(SDL_SCANCODE_F1);
    send_key(SDL_SCANCODE_UP);    // Apply in the footer
    send_key(SDL_SCANCODE_RIGHT); // Defaults (wrap)
    send_key(SDL_SCANCODE_RETURN);
    send_key(SDL_SCANCODE_RETURN, KMOD_CTRL);
    const auto restored = rexsettings::load(ini);
    check(restored.default_keys && !restored.keys[keymap::DpadUp] && restored.pad.buttons[14] == SDL_CONTROLLER_BUTTON_A &&
          restored.pad.deadzone == 0 && restored.pad.rumble && restored.scale == 2, "Defaults and Apply restore both control layouts and video");
    struct Direction { int x, y, lx, ly; };
    for (const auto c : {Direction{0, -32768, 128, 0}, Direction{23170, -23170, 255, 0},
                         Direction{32767, 0, 255, 128}, Direction{23170, 23170, 255, 255},
                         Direction{0, 32767, 128, 255}, Direction{-23170, 23170, 0, 255},
                         Direction{-32768, 0, 0, 128}, Direction{-23170, -23170, 0, 0}}) {
        axis(0, SDL_CONTROLLER_AXIS_LEFTX, c.x);
        axis(0, SDL_CONTROLLER_AXIS_LEFTY, c.y);
        const auto state = poll_state(0);
        check(state[7] == c.lx && state[8] == c.ly, "square left stick at (%d, %d): SIO2 left stick %u %u", c.x, c.y, state[7], state[8]);
    }
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, -22272);
    axis(0, SDL_CONTROLLER_AXIS_LEFTY, -24192);
    const auto northwest = poll_state(0);
    check(northwest[7] == 10 && northwest[8] == 0, "the GameSir north-west example reaches 10, 0 at SIO2 (square, same direction)");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, -8192);
    axis(0, SDL_CONTROLLER_AXIS_LEFTY, 0);
    axis(0, SDL_CONTROLLER_AXIS_RIGHTX, 16384);
    const auto partial = poll_state(0);
    check(partial[7] == 96 && partial[8] == 128 && partial[5] == 192, "partially deflected left and right input stay analog");
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);
    axis(0, SDL_CONTROLLER_AXIS_RIGHTX, 0);

    send_key(SDL_SCANCODE_F1);
    send_key(SDL_SCANCODE_UP);
    send_key(SDL_SCANCODE_RIGHT);
    send_key(SDL_SCANCODE_RETURN);
    send_key(SDL_SCANCODE_RETURN, KMOD_CTRL);
    std::ifstream file(ps2::os::path(legacy));
    check(std::string(std::istreambuf_iterator<char>(file), {}) == legacy_text, "legacy keys.ini remains unchanged");

    // The unified build (a place-3 patch is loaded): the F1 menu changes the shape. Row 5 of Screen is "Proporção" (navigation by index).
    check(!ps2::aspect_switchable(), "without place-2/3 patches the shape cannot be switched");
    ps2::g_options.patches.push_back({3, 4, 0x313854u, (std::uint64_t{0x3F100000u} << 32) | 0x3F800000u});
    check(ps2::aspect_switchable(), "a place-3 patch makes the build switchable");
    send_key(SDL_SCANCODE_F1);
    send_key(SDL_SCANCODE_TAB);
    for (int i = 0; i < 5; ++i) send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);  // 16:9 in the draft
    send_key(SDL_SCANCODE_F1);     // cancel
    check(rexsettings::load(ini).aspect == -1 && ps2::aspect_requested() < 0, "F1 discards an unapplied shape choice");
    send_key(SDL_SCANCODE_F1);
    send_key(SDL_SCANCODE_TAB);
    for (int i = 0; i < 5; ++i) send_key(SDL_SCANCODE_DOWN);
    send_key(SDL_SCANCODE_RIGHT);
    send_key(SDL_SCANCODE_RETURN, KMOD_CTRL);  // Apply
    check(rexsettings::load(ini).aspect == 1 && ps2::aspect_requested() == 1, "Apply saves aspect = 16:9 and asks for the change");
    unplug(0);
    pump();
    SDL_Quit();
    std::printf("settings test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

}

int main(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SDL_SetMainReady();
    if (argc == 3 && std::string_view(argv[1]) == "--settings") return settings_test(argv[2]);
    if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0) {
        std::printf("SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_version v;
    SDL_GetVersion(&v);
    std::printf("SDL %d.%d.%d\n", v.major, v.minor, v.patch);
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        std::printf("note: a real controller is connected (%s); the checks below assume it is idle\n", SDL_JoystickNameForIndex(i));
    ps2::iop::sio2::reset();
    pump();

    std::printf("port 1 with no controller (the keyboard drives it)\n");
    {
        const auto a = exchange(0, {0x01, 0x42, 0x00, 0x00, 0x00});
        check(a[1] == 0x41 && a[2] == 0x5A, "port 1 answers as a digital pad: %02X %02X", a[1], a[2]);
        check(buttons(a) == 0, "no button pressed: %04X", buttons(a));
    }

    std::printf("controller A plugged in\n");
    plug(0);
    pump();
    check(SDL_NumJoysticks() >= 1 && SDL_IsGameController(SDL_NumJoysticks() - 1), "SDL sees it as a game controller");
    set_up_pad(0);
    {
        const auto a = poll_state(0);
        check(a[1] == 0x79, "the pad driver switched port 1 to analog with pressure: mode %02X", a[1]);
        check(buttons(a) == 0 && a[5] == 0x80 && a[6] == 0x80 && a[7] == 0x80 && a[8] == 0x80, "at rest: buttons %04X, sticks %02X %02X %02X %02X",
              buttons(a), a[5], a[6], a[7], a[8]);
    }

    std::printf("each button\n");
    for (const Expect &e : kButtons) {
        button(0, e.sdl, true);
        const auto a = poll_state(0);
        const bool pressure_ok = e.pressure < 0 || a[9 + e.pressure] == 0xFF;
        int others = 0;
        for (int i = 0; i < 12; ++i)
            if (i != e.pressure && a[9 + i]) ++others;
        check(buttons(a) == (1u << e.bit) && pressure_ok && !others, "%-24s buttons %04X%s", e.name, buttons(a),
              e.pressure < 0 ? "" : (std::string(", pressure ") + std::to_string(a[9 + e.pressure])).c_str());
        button(0, e.sdl, false);
        check(buttons(poll_state(0)) == 0, "%-24s released", e.name);
    }
    button(0, SDL_CONTROLLER_BUTTON_BACK, true);
    button(0, SDL_CONTROLLER_BUTTON_START, true);
    check(buttons(poll_state(0)) == 0x9, "Select and Start together go to the game and open no menu");
    button(0, SDL_CONTROLLER_BUTTON_START, false);
    button(0, SDL_CONTROLLER_BUTTON_BACK, false);
    button(0, SDL_CONTROLLER_BUTTON_GUIDE, true);
    // the Guide / Xbox / PS button has no PS2 button; it opens the quick menu (since 2026-10-26), which keeps every button from the game
    // until it is closed, and pressing Guide again closes it
    check(buttons(poll_state(0)) == 0, "Guide/Xbox/PS button: no PS2 button (it has none; it opens the quick menu)");
    button(0, SDL_CONTROLLER_BUTTON_GUIDE, false);
    button(0, SDL_CONTROLLER_BUTTON_A, true);
    check(buttons(poll_state(0)) == 0, "quick menu open: the game gets no button");
    button(0, SDL_CONTROLLER_BUTTON_A, false);
    // SDL treats Guide release specially and may delay it for a short press.
    SDL_Delay(300);
    pump();
    button(0, SDL_CONTROLLER_BUTTON_GUIDE, true);
    button(0, SDL_CONTROLLER_BUTTON_GUIDE, false);

    std::printf("triggers (L2, R2) with pressure\n");
    for (const auto &[sdl, name, bit, index] : {std::tuple{SDL_CONTROLLER_AXIS_TRIGGERLEFT, "LT -> L2", 8, 19}, std::tuple{SDL_CONTROLLER_AXIS_TRIGGERRIGHT, "RT -> R2", 9, 20}}) {
        for (const int value : {1000, 8192, 16384, 32767}) {
            trigger(0, sdl, value);
            const auto a = poll_state(0);
            const bool down = value > 2000;
            const int want = down ? std::max(1, value * 255 / 32767) : 0;
            const int got = a[index];
            check(((buttons(a) >> bit) & 1u) == (down ? 1u : 0u) && std::abs(got - want) <= 2, "%s at %5d: %s, pressure %3d (expected about %d)", name, value,
                  (buttons(a) >> bit) & 1u ? "pressed" : "not pressed", got, want);
        }
        trigger(0, sdl, 0);
        check(buttons(poll_state(0)) == 0, "%s released", name);
    }

    std::printf("sticks\n");
    struct StickCase {
        SDL_GameControllerAxis sdl;
        const char *name;
        int byte;
    };
    for (const StickCase &s : {StickCase{SDL_CONTROLLER_AXIS_LEFTX, "left stick x", 7}, StickCase{SDL_CONTROLLER_AXIS_LEFTY, "left stick y", 8},
                               StickCase{SDL_CONTROLLER_AXIS_RIGHTX, "right stick x", 5}, StickCase{SDL_CONTROLLER_AXIS_RIGHTY, "right stick y", 6}}) {
        std::string seen;
        bool ok = true;
        for (const auto &[value, want] : {std::pair{-32768, 0x00}, std::pair{-16384, 0x40}, std::pair{0, 0x80}, std::pair{16384, 0xC0}, std::pair{32767, 0xFF}}) {
            axis(0, s.sdl, value);
            const auto a = poll_state(0);
            ok = ok && a[s.byte] == want && buttons(a) == 0;
            for (int b = 5; b <= 8; ++b)
                if (b != s.byte && a[b] != 0x80) ok = false;
            char text[16];
            std::snprintf(text, sizeof text, " %02X", a[s.byte]);
            seen += text;
        }
        axis(0, s.sdl, 0);
        check(ok, "%-14s from full left/up to full right/down:%s (expected 00 40 80 C0 FF, the others stay 80)", s.name, seen.c_str());
    }
    // A round gate onto the DualShock 2's square: full diagonals reach the corners, half a push stays half on both axes.
    struct Diagonal { int x, y, lx, ly; };
    for (const auto d : {Diagonal{23170, -23170, 0xFF, 0x00}, Diagonal{-23170, 23170, 0x00, 0xFF}, Diagonal{-23170, -23170, 0x00, 0x00},
                         Diagonal{23170, 23170, 0xFF, 0xFF}, Diagonal{11585, 11585, 0xC0, 0xC0}, Diagonal{-22272, -24192, 0x0A, 0x00}}) {
        axis(0, SDL_CONTROLLER_AXIS_LEFTX, d.x);
        axis(0, SDL_CONTROLLER_AXIS_LEFTY, d.y);
        const auto a = poll_state(0);
        check(a[7] == d.lx && a[8] == d.ly, "left stick diagonal (%d, %d): %02X %02X (expected %02X %02X)", d.x, d.y, a[7], a[8], d.lx, d.ly);
    }
    axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);
    axis(0, SDL_CONTROLLER_AXIS_LEFTY, 0);

    std::printf("rumble\n");
    {
        poll_state(0, 1, 0xC0);
        pump();
        check(g_virtual[0].rumbles > 0 && g_virtual[0].high == 0xFFFF && std::abs(g_virtual[0].low - static_cast<int>(std::sqrt(0xC0 / 255.0) * 65535.0)) < 64,
              "game asks for small motor on, large motor 0xC0: the controller gets low %u high %u", g_virtual[0].low, g_virtual[0].high);
        poll_state(0, 0, 0);
        pump();
        check(g_virtual[0].low == 0 && g_virtual[0].high == 0, "game stops the motors: low %u high %u", g_virtual[0].low, g_virtual[0].high);
        poll_state(0, 1, 0xFF);
        pump();
        unplug(0);
        pump();
        const int before = g_virtual[0].rumbles;
        poll_state(0, 1, 0xFF);
        pump();
        check(g_virtual[0].rumbles == before, "rumble request after the controller was pulled out: nothing sent, no crash");
        poll_state(0, 0, 0);
    }

    std::printf("hot-plug\n");
    {
        plug(0);
        pump();
        button(0, SDL_CONTROLLER_BUTTON_A, true);
        check(buttons(poll_state(0)) == (1u << 14), "plugged in again while running: A -> cross works");
        unplug(0);
        pump();
        const auto a = poll_state(0);
        check(buttons(a) == 0 && a[7] == 0x80, "pulled out while A was held: no button stays stuck (%04X)", buttons(a));
        plug(0);
        pump();
        axis(0, SDL_CONTROLLER_AXIS_LEFTX, -32768);
        check(poll_state(0)[7] == 0x00, "plugged in a third time: the left stick works");
        axis(0, SDL_CONTROLLER_AXIS_LEFTX, 0);
    }

    std::printf("second controller\n");
    {
        const auto before = exchange(1, {0x01, 0x42, 0x00, 0x00, 0x00});
        check(before[1] == 0xFF, "port 2 is empty before: %02X", before[1]);
        plug(1);
        pump();
        const auto digital = exchange(1, {0x01, 0x42, 0x00, 0x00, 0x00});
        check(digital[1] == 0x41, "controller B plugged in: port 2 answers (%02X)", digital[1]);
        set_up_pad(1);
        button(1, SDL_CONTROLLER_BUTTON_B, true);
        const auto a = poll_state(1), b = poll_state(0);
        check(buttons(a) == (1u << 13) && buttons(b) == 0, "B on controller B: port 2 circle (%04X), port 1 nothing (%04X)", buttons(a), buttons(b));
        button(1, SDL_CONTROLLER_BUTTON_B, false);
        button(0, SDL_CONTROLLER_BUTTON_Y, true);
        check(buttons(poll_state(0)) == (1u << 12) && buttons(poll_state(1)) == 0, "Y on controller A: port 1 triangle, port 2 nothing");
        button(0, SDL_CONTROLLER_BUTTON_Y, false);
        poll_state(1, 1, 0x80);
        pump();
        check(g_virtual[1].rumbles > 0 && g_virtual[0].low == 0, "rumble for port 2 goes to controller B only: B low %u high %u, A low %u", g_virtual[1].low,
              g_virtual[1].high, g_virtual[0].low);
        poll_state(1, 0, 0);
        unplug(1);
        pump();
        check(exchange(1, {0x01, 0x42, 0x00, 0x00, 0x00})[1] == 0xFF, "controller B pulled out: port 2 is empty again");
        check(buttons(poll_state(0)) == 0 && poll_state(0)[1] == 0x79, "port 1 is not disturbed");
    }

    unplug(0);
    pump();
    std::printf("pad test: %d checks, %d failed\n", g_checks, g_failed);
    SDL_Quit();
    return g_failed ? 1 : 0;
}
