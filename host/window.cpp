#include "window.hpp"
#include "big_stack_thread.hpp"

#include "ps2/disc.hpp"
#include "ps2/pad_icons.hpp"
#include "ps2/luz.hpp"
#include "ps2/system.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iterator>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "keymap.hpp"
#include "maximo_weapons.hpp"
#include "maximo_actions.hpp"
#include "f1_game_art.hpp"
#include "maximo_camera.hpp"
#include "maximo_debug.hpp"
#include "maximo_models.hpp"
#include "maximo_random.hpp"
#include "maximo_sword.hpp"
#include "maximo_sword_hud.hpp"
#include "maximo_skin.hpp"
#include "maximo_hud.hpp"
#include "maximo_menu_aspect.hpp"
#include "maximo_menu_mouse.hpp"
#include "maximo_options.hpp"
#include "f1_text.hpp"
#include "f1_sounds.hpp"
#include "quickmenu.hpp"
#include "settings.hpp"
#include "ps2/crash.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/rexao.hpp"
#include "ps2/video.hpp"
#include "stretch.hpp"
#include "../runtime/src/gs/backend.hpp"  // PCSX2's renderer
#ifdef PS2_GPU
#include "../runtime/src/gs/gpu/overlay.hpp"  // the quick menu's panel in the WebGPU present pass
#endif

void while_window_answers(const std::function<void()> &work);

namespace {

using f1text::tr;


enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
SDL_AudioDeviceID g_audio = 0;
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::uint64_t g_last = 0;
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_legacy_keys = keymap::defaults(), g_keys = g_legacy_keys;
std::string g_keys_path;
std::filesystem::file_time_type g_keys_time{};
int g_mouse_sum_x = 0, g_mouse_sum_y = 0;  // mouse counts since the last sample (only while the mouse pushes a stick)
Uint32 g_mouse_sample = 0;
double g_mouse_vx = 0.0, g_mouse_vy = 0.0;  // counts per millisecond, smoothed
Uint32 g_wheel_up_until = 0, g_wheel_down_until = 0;

using rexsettings::Renderer;
using rexsettings::Sync;
using rexsettings::WeaponSwitch;
rexsettings::Preferences g_settings, g_draft;
std::string g_settings_path;

void apply_video_options() {
    std::uint32_t options = 0;
    if (maximo::menu_aspect_art()) options |= ps2::kVideoMenuArt;  // on_vblank() follows the forced state after this
    if (g_settings.fmv_aspect == rexsettings::MovieAspect::pillarbox) options |= ps2::kVideoMoviePillarbox;
    if (g_settings.fmv_aspect == rexsettings::MovieAspect::zoom) options |= ps2::kVideoMovieZoom;
    using rexsettings::AntiAliasing;
    if (g_settings.anti_aliasing == AntiAliasing::fxaa) options |= ps2::kVideoFXAA;
    if (g_settings.anti_aliasing == AntiAliasing::smaa) options |= ps2::kVideoSMAA;
    if (g_settings.cas) options |= static_cast<std::uint32_t>(g_settings.cas_strength) << ps2::kVideoCasShift;
    ps2::set_video_options(options);
    maximo::hud::g_size = g_settings.hud_size;
    maximo::hud::g_bars = g_settings.scene_bars;
    // PS2_CAMERA (modern|classic; anything else is classic) wins over the ini.
    const std::string camera = ps2::os::env("PS2_CAMERA");
    maximo::camera::set_mouse_sensitivity(g_settings.mouse_sensitivity);
    ps2::set_camera_modern(camera.empty() ? g_settings.camera_mode == rexsettings::CameraMode::modern : camera == "modern");
}

// menu-arte.png in the folder of rex-settings.ini: the picture behind the 4:3 menus (menu_aspect = art).
void load_menu_art() {
    if (g_gpu_present && maximo::menu_aspect_is_art())
        ps2::g_menu_art_path = ps2::os::utf8(ps2::os::path(g_settings_path).parent_path() / "menu-arte.png");
}

// ReX Lighting (experimental SSAO). REX_AO=0|1|gtao wins over ao_mode in rex-settings.ini and locks its F1 row; REX_AO_DEBUG=0|depth|ao
// (tests alone) shows the depth or the occlusion.
bool ao_mode_locked() { return !ps2::os::env("REX_AO").empty(); }
ps2::rexao::Mode ao_mode_now(const rexsettings::Preferences &p) {
    const std::string env = ps2::os::env("REX_AO");
    if (env.empty()) return p.ao_mode;
    return env == "gtao" ? ps2::rexao::Mode::gtao : env != "0" ? ps2::rexao::Mode::ssao : ps2::rexao::Mode::off;
}
ps2::rexao::Debug ao_debug_now() {
    const std::string env = ps2::os::env("REX_AO_DEBUG");
    if (env == "depth") return ps2::rexao::Debug::depth;
    if (env == "ao") return ps2::rexao::Debug::ao;
    return ps2::rexao::Debug::none;
}
// REX-LIGHTING-15: REX_AO_TEMPORAL=0|1 (diagnostics) wins over ao_temporal and locks the F1 row, like REX_AO.
bool ao_temporal_locked() { return !ps2::os::env("REX_AO_TEMPORAL").empty(); }
bool ao_temporal_now(const rexsettings::Preferences &p) {
    const std::string env = ps2::os::env("REX_AO_TEMPORAL");
    return env.empty() ? p.ao_temporal : env == "1";
}

// LUZ-01: REX_LUZ=0|1 wins over dyn_light and locks the F1 row.
bool dyn_light_now(const rexsettings::Preferences &p) { return ps2::luz::env_locked() ? ps2::luz::enabled() : p.dyn_light; }

// The Debug Menu's comparison: effects switched off for now, over the player's settings, which stay in the ini and in F1's other tabs.
// The names are the ones of the tab "Gráficos", in the order of the bits.
constexpr const char *kEffects[] = {"Anti-aliasing", "Nitidez adaptativa (CAS)", "Oclusão ambiente", "Iluminação dinâmica", "Luz rebatida", "Luz dos efeitos", "Brilho suave",
                                    "Correção de cor", "Névoa", "Partículas", "Reflexo na água", "Profundidade de campo"};
constexpr int kEffectCount = static_cast<int>(std::size(kEffects));
std::optional<rexsettings::Preferences> g_chosen;  // the player's settings while some effect is off
unsigned g_effects_off = 0;

const rexsettings::Preferences &chosen_settings() { return g_chosen ? *g_chosen : g_settings; }
bool effect_on(const rexsettings::Preferences &p, int effect) {
    const bool light = p.dyn_light;
    switch (effect) {
    case 0: return p.anti_aliasing != rexsettings::AntiAliasing::off;
    case 1: return p.cas;
    case 2: return p.ao_mode != ps2::rexao::Mode::off;
    case 3: return light;
    case 4: return light && p.bounce_light;
    case 5: return light && p.effect_light;
    case 6: return light && p.bloom_strength;
    case 7: return light && p.color_grade_strength;
    case 8: return light && p.fog;
    case 9: return light && p.particles;
    case 10: return light && p.water_reflection;
    default: return light && p.depth_of_field;
    }
}

void apply_lighting() {
    ps2::rexao::Settings s;
    s.mode = ao_mode_now(g_settings);
    s.quality = g_settings.ao_quality;
    s.intensity = g_settings.ao_intensity;
    s.radius = g_settings.ao_radius;
    s.debug = ao_debug_now();
    s.temporal = ao_temporal_now(g_settings);
    ps2::rexao::set(ps2::rexao::clamp(s));
    ps2::luz::set({g_settings.dyn_light, g_settings.bloom_strength, g_settings.color_grade_strength, g_settings.fog, g_settings.particles, g_settings.effect_light, g_settings.depth_of_field, g_settings.bounce_light, g_settings.water_reflection});
}

// The title shows the speed; for a few seconds after F5, F8 or F9 a message is put in front of it.
constexpr const char kBuildStamp[] = __DATE__ " " __TIME__;  // which build a report came from
std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
const char *const kStartNotice = "F1 = menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;

// The quick menu (F1, the extra menu key of keys.ini (none by default), the Guide button on a controller;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
quickmenu::DebugMenu g_debug_menu;
bool g_debug_open = false;  // the Debug Menu's panel takes the mouse (F1 with the mod on): the game goes on, with the keyboard and the controller
bool g_debug_pad = false;   // opened with L1 + R1 + Select: the controller moves in it, and the buttons that do so are kept from the game
bool g_menu_by_pad = false;  // which buttons the menu's help line names
maximo::WeaponSwitcher g_weapons;
bool g_menu_mouse_enabled = false, g_menu_pointer = false;  // a recognized game menu is up: the mouse points and clicks instead of playing
Uint32 g_menu_consumed_buttons = 0;  // mouse buttons pressed over a menu: the game does not see them until they are let go
bool g_block_input[2] = {};

void compare_effects(unsigned off) {
    const auto chosen = chosen_settings();
    auto &p = g_settings;
    p = chosen;
    const auto is_off = [&](int effect) { return (off & (1u << effect)) != 0; };
    if (is_off(0)) p.anti_aliasing = rexsettings::AntiAliasing::off;
    if (is_off(1)) p.cas = false;
    if (is_off(2)) p.ao_mode = ps2::rexao::Mode::off;
    if (is_off(3)) p.dyn_light = false;
    int *const strengths[] = {&p.bounce_light, &p.effect_light, &p.bloom_strength, &p.color_grade_strength, &p.fog, &p.particles, &p.water_reflection, &p.depth_of_field};
    for (int i = 0; i < static_cast<int>(std::size(strengths)); ++i)
        if (is_off(4 + i)) *strengths[i] = 0;
    g_effects_off = off;
    g_chosen = off ? std::optional(chosen) : std::nullopt;
    apply_video_options();
    apply_lighting();
}

std::string debug_changes() {  // what the Debug Menu changed in the picture
    std::string out;
    if (maximo::hud::g_hidden) out = tr("HUD escondida");
    if (g_effects_off == (1u << kEffectCount) - 1) return out + (out.empty() ? "" : ", ") + tr("Imagem sem efeitos");
    for (int i = 0; i < kEffectCount; ++i)
        if (g_effects_off & (1u << i) && effect_on(chosen_settings(), i)) out += (out.empty() ? "" : ", ") + std::string(tr(kEffects[i])) + " " + tr("fora");
    return out;
}

int g_debug_weapon = -1;  // the weapon asked for in F1, until the player holds it
void reset_debug() {
    maximo::debug::reset();
    g_debug_weapon = -1;
    maximo::hud::g_hidden = false;
    compare_effects(0);
}

struct Creation { maximo::debug::Group group = maximo::debug::Group::here; int kind = 0, variant = 0, count = 1, made = 0; maximo::debug::Where where = maximo::debug::Where::ahead; bool faces = true, parked = false; } g_creation;  // the choices of the tab "Create"
maximo::debug::Topic g_debug_topic = maximo::debug::Topic::all;
int first_variant(int kind) {  // that this level has, or the first one
    for (int v = 0; v < maximo::debug::kind_view(kind, 0).variants; ++v)
        if (maximo::debug::kind_view(kind, v).here) return v;
    return 0;
}
bool in_group(int kind) {
    using maximo::debug::Group;
    const auto k = maximo::debug::kind_view(kind, 0);
    if (g_creation.group != Group::here) return g_creation.group == Group::all || k.group == g_creation.group;
    return maximo::debug::kind_view(kind, first_variant(kind)).here;
}
void next_kind(int step) {  // to the next one of the group, or the first one if there is none like the present one
    const int n = maximo::debug::kind_count();
    for (int i = 1; i <= n; ++i)
        if (const int kind = ((g_creation.kind + i * step) % n + n) % n; in_group(kind)) {
            g_creation.kind = kind, g_creation.variant = first_variant(kind);
            return;
        }
}
int g_debug_level = -1;  // the level chosen in F1, or -1: the present one
int debug_level() { return g_debug_level >= 0 ? g_debug_level : std::clamp(maximo::debug::now().level, 0, maximo::debug::kLevels - 1); }

std::atomic<bool> g_menu_hold{false};
std::string g_key_note;
enum class Page { overview, keyboard, gamepad, debug_panel, debug_image, debug_level, debug_player, debug_world, debug_create, debug_models, debug_log };  // a tab, or what one of its rows opens
Page g_page = Page::overview;
bool g_quit_armed = false;
int g_key_capture = -1, g_pad_capture = -1;
std::array<std::array<bool, 2>, 2> g_trigger_capture_ready{};
maximo::options::Settings g_game_settings;  // the game's own OPTIONS, as F1 shows them
bool g_game_ready = false;
int g_music_was = 100;  // the music volume when F1 opened
std::atomic<float> g_music_gain{1.0f};  // the music volume chosen in F1, until the game takes it when F1 closes
quickmenu::Command g_menu_did = quickmenu::Command::none;  // what the last event did in the menu: it has a sound
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
SDL_Texture *g_menu_texture = nullptr;  // the panel for the SDL renderer (PS2_SDL_RENDERER=1)
int g_menu_texture_w = 0, g_menu_texture_h = 0;
Uint32 g_menu_opened_ticks = 0;
bool g_focus_suspended = false;
bool g_scripted = false;  // PS2_PAD_SCRIPT: the keys come from a file, so the window need not be the one in front
int g_stick_step[2] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle
// Video options latched before GS initialization.
int g_scale_now = 1, g_aniso_now = 1;
bool g_scale_locked = false, g_aniso_locked = false, g_renderer_locked = false, g_sync_locked = false;
bool g_reset_fps_sample = false;
std::string g_fps_text;
// A short note drawn over the picture for a moment after the menu is closed ("Saved", "Loaded"): the menu asked for a quick save or load
bool g_note_wanted = false;  // a save or load was asked by the menu: the next message about it is shown over the picture
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)
std::uint64_t g_script_extra = 0;  // the pad script's clock goes on while the menu is open (the game's frames stand still)

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

bool attach_gpu() {
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return false;
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
    default: return false;
    }
    const bool attached = ps2::attach_window(target);
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

constexpr int kTriggerThreshold = 2000;

int trigger_value(SDL_GameController *pad, int input) {
    const auto axis = input == rexsettings::kLeftTrigger ? SDL_CONTROLLER_AXIS_TRIGGERLEFT : SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
    return SDL_GameControllerGetAxis(pad, axis);
}

void rumble(int port) {
    static double last_strong[2] = {};
    static bool last_weak[2] = {};
    static Uint32 sent[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = g_settings.pad.rumble ? ps2::pad_rumble(port) : 0;
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// a new controller takes the first free port, the second one plugs in player 2
void open_pad(int device) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < 2; ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            if (g_pads[port]) std::fprintf(stderr, "[pad] %s (%s) in port %d\n", or_unknown(SDL_GameControllerName(g_pads[port])), pad_kind(g_pads[port]), port + 1);
            else std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is not used: both ports have a controller\n", or_unknown(SDL_GameControllerNameForIndex(device)));
}

void close_pad(SDL_JoystickID id) {
    for (int port = 0; port < 2; ++port) {
        SDL_GameController *&pad = g_pads[port];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged from port %d\n", or_unknown(SDL_GameControllerName(pad)), port + 1);
        SDL_GameControllerClose(pad);
        pad = nullptr;
        if (port == 0) g_weapons.cancel();
        g_stick_step[port] = 0;
    }
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
//   <frame> key <scancode>                   posts an SDL key event for a menu/host shortcut (e.g. F1, F5, F8, F9, Tab)
//   <frame> keydown / keyup <scancode>      press or release a held key, which the game sees too
//   <frame> click <x> <y>                  a click of the left button at that point of the window
// Lines starting with # are comments. These inputs still pass through the window's focus and menu routing.
struct Step {
    enum Kind { kPlug, kUnplug, kButton, kAxis, kKey, kKeyDown, kKeyUp, kClick };
    std::uint64_t frame = 0, frames = 0;
    Kind kind = kPlug;
    int pad = 0, control = 0, value = 0;
};

struct Hold {
    std::uint64_t until = 0;
    int pad = 0, control = 0;
    bool axis = false;
};

struct VirtualPad {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
};

std::vector<Step> g_script;
std::size_t g_next_step = 0;
std::vector<Hold> g_holds;
VirtualPad g_virtual[4];

int SDLCALL virtual_rumble(void *user, Uint16 low, Uint16 high) {
    const int n = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    VirtualPad &v = g_virtual[n];
    if (low != v.low || high != v.high)
        std::fprintf(stderr, "[pad] frame %llu virtual controller %d rumbles: low %u high %u\n", static_cast<unsigned long long>(ps2::frames_run()), n, low, high);
    v.low = low;
    v.high = high;
    return 0;
}

Sint16 raw_axis(int control, int value) {
    // the game controller layer maps a trigger's whole joystick range onto 0..32767, so a trigger at rest is the joystick minimum
    if (control == SDL_CONTROLLER_AXIS_TRIGGERLEFT || control == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        return static_cast<Sint16>(std::clamp(value * 2 - 32768, -32768, 32767));
    return static_cast<Sint16>(std::clamp(value, -32768, 32767));
}

void load_pad_script(const std::string &path) {
    std::FILE *f = ps2::os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[pad] cannot read %s\n", path.c_str());
        return;
    }
    char line[256];
    int number = 0;
    while (std::fgets(line, sizeof line, f)) {
        ++number;
        char what[32] = {}, name[32] = {};
        unsigned long long frame = 0, frames = 0;
        int pad = 0, value = 0;
        if (line[0] == '#') continue;
        const int fields = std::sscanf(line, "%llu %31s %d %31s", &frame, what, &pad, name);
        if (fields <= 0) continue;
        Step step;
        step.frame = frame;
        step.pad = pad;
        const std::string w = what;
        bool ok = fields >= 3 && pad >= 0 && pad < 4;
        if ((w == "key" || w == "keydown" || w == "keyup") && std::sscanf(line, "%*u %*s %31s", name) == 1) {
            step.kind = w == "key" ? Step::kKey : w == "keydown" ? Step::kKeyDown : Step::kKeyUp;
            step.control = SDL_GetScancodeFromName(name);
            ok = step.control != SDL_SCANCODE_UNKNOWN;
        } else if (w == "click" && std::sscanf(line, "%*u %*s %d %d", &step.control, &step.value) == 2) {
            step.kind = Step::kClick;
            ok = true;
        } else if (ok && (w == "plug" || w == "unplug")) step.kind = w == "plug" ? Step::kPlug : Step::kUnplug;
        else if (ok && w == "button" && std::sscanf(line, "%*u %*s %*d %*s %llu", &frames) == 1) {
            step.kind = Step::kButton;
            step.control = SDL_GameControllerGetButtonFromString(name);
            ok = step.control != SDL_CONTROLLER_BUTTON_INVALID;
        } else if (ok && w == "axis" && std::sscanf(line, "%*u %*s %*d %*s %d %llu", &value, &frames) == 2) {
            step.kind = Step::kAxis;
            step.control = SDL_GameControllerGetAxisFromString(name);
            step.value = value;
            ok = step.control != SDL_CONTROLLER_AXIS_INVALID;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "[pad] %s line %d is not a step: %s", path.c_str(), number, line);
            continue;
        }
        step.frames = frames;
        g_script.push_back(step);
    }
    std::fclose(f);
    std::stable_sort(g_script.begin(), g_script.end(), [](const Step &a, const Step &b) { return a.frame < b.frame; });
    std::fprintf(stderr, "[pad] playing %zu steps from %s on virtual controllers\n", g_script.size(), path.c_str());
}

void plug_virtual(int n, bool on) {
    VirtualPad &v = g_virtual[n];
    if (on == (v.joystick != nullptr)) return;
    if (!on) {
        const SDL_JoystickID id = SDL_JoystickInstanceID(v.joystick);
        SDL_JoystickClose(v.joystick);
        v.joystick = nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        return;
    }
    static const char *const kNames[4] = {"ps2run virtual controller 0", "ps2run virtual controller 1", "ps2run virtual controller 2",
                                          "ps2run virtual controller 3"};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
    desc.name = kNames[n];
    desc.userdata = reinterpret_cast<void *>(static_cast<std::intptr_t>(n));
    desc.Rumble = virtual_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    v.joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!v.joystick) {
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
}

// runs before SDL reads its events, which apply the values set here (and bring the plug and unplug events)
void play_pad_script() {
    static Uint32 last_ticks = SDL_GetTicks(), menu_ms = 0;
    const Uint32 ticks = SDL_GetTicks();
    if (g_menu.is_open()) {
        menu_ms += ticks - last_ticks;
        g_script_extra += menu_ms / 17;  // about one frame of the script per 1/60 s while the game waits
        menu_ms %= 17;
    }
    last_ticks = ticks;
    const std::uint64_t now = ps2::frames_run() + g_script_extra;
    for (auto h = g_holds.begin(); h != g_holds.end();) {
        if (now < h->until) {
            ++h;
            continue;
        }
        if (SDL_Joystick *j = g_virtual[h->pad].joystick) {
            if (h->axis) SDL_JoystickSetVirtualAxis(j, h->control, raw_axis(h->control, 0));
            else SDL_JoystickSetVirtualButton(j, h->control, SDL_RELEASED);
        }
        h = g_holds.erase(h);
    }
    for (; g_next_step < g_script.size() && g_script[g_next_step].frame <= now; ++g_next_step) {
        const Step &s = g_script[g_next_step];
        if (s.kind == Step::kClick) {
            SDL_Event e{};
            for (const auto type : {SDL_MOUSEMOTION, SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
                e.type = type;
                if (type == SDL_MOUSEMOTION) e.motion.x = s.control, e.motion.y = s.value;
                else e.button.x = s.control, e.button.y = s.value, e.button.button = SDL_BUTTON_LEFT;
                SDL_PushEvent(&e);
            }
            continue;
        }
        if (s.kind == Step::kKey || s.kind == Step::kKeyDown || s.kind == Step::kKeyUp) {
            const auto send = [&](bool down) {
                SDL_Event e{};
                e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
                e.key.windowID = SDL_GetWindowID(g_window);
                e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
                e.key.keysym.scancode = static_cast<SDL_Scancode>(s.control);
                SDL_PushEvent(&e);
                if (s.kind != Step::kKey) const_cast<Uint8 *>(SDL_GetKeyboardState(nullptr))[s.control] = down;  // held for the game too
            };
            send(s.kind != Step::kKeyUp);
            if (s.kind == Step::kKey) send(false);
            continue;
        }
        if (s.kind == Step::kPlug || s.kind == Step::kUnplug) {
            plug_virtual(s.pad, s.kind == Step::kPlug);
            continue;
        }
        SDL_Joystick *j = g_virtual[s.pad].joystick;
        if (!j) {
            std::fprintf(stderr, "[pad] frame %llu: virtual controller %d is not plugged in\n", static_cast<unsigned long long>(now), s.pad);
            continue;
        }
        if (s.kind == Step::kAxis) SDL_JoystickSetVirtualAxis(j, s.control, raw_axis(s.control, s.value));
        else SDL_JoystickSetVirtualButton(j, s.control, SDL_PRESSED);
        g_holds.push_back(Hold{now + s.frames, s.pad, s.control, s.kind == Step::kAxis});
    }
}

// --- the key file and the key card ---

void apply_mouse_mode() {
    // the mouse turns the camera (or pushes a stick): the pointer is locked in the window, else it runs into the window's edge
    const bool want = g_window && !g_menu.is_open() && !g_menu_pointer && !g_debug_open && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if ((SDL_GetRelativeMouseMode() == SDL_TRUE) != want) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_mouse_sum_x = g_mouse_sum_y = 0;
    g_mouse_vx = g_mouse_vy = 0.0;
    g_wheel_up_until = g_wheel_down_until = 0;
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// Reads keys.ini; writes it with the defaults when it is missing. A line that cannot be read is logged and ignored.
void load_keys() {
    std::string text;
    bool have = false;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
        have = true;
    } else {
        std::error_code error;
        const auto status = std::filesystem::status(ps2::os::path(g_keys_path), error);
        if (status.type() == std::filesystem::file_type::not_found) {
            const std::string defaults = keymap::default_file_text();
            if (auto *out = ps2::os::open(g_keys_path, "wb")) {
                std::fwrite(defaults.data(), 1, defaults.size(), out);
                std::fclose(out);
                std::fprintf(stderr, "[keys] wrote %s with the default keys\n", g_keys_path.c_str());
            }
        } else {
            std::fprintf(stderr, "[keys] cannot read %s: using defaults\n", g_keys_path.c_str());
        }
    }
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_legacy_keys = std::move(config);
    g_keys = rexsettings::keyboard(g_settings, g_legacy_keys);
    apply_video_options();
    apply_lighting();
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s; mouse stick %s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s", g_keys.mouse_stick == 0 ? "off" : g_keys.mouse_stick == 1 ? "left" : "right");
    apply_mouse_mode();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);

// what happens after the box: the cursor back, the mouse mode again, the button that was chosen
void key_card_answer(int chosen) {
    SDL_ShowCursor(g_menu.is_open() || g_debug_open ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        g_note_wanted = true;
        ps2::quick_request(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nRemap in OPTIONS > Controles. The base keyboard layout is read from:\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the box needs the pointer
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons)) - (keymap::test_keys() ? 0 : 2);  // the last two are for testing
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons)) - (keymap::test_keys() ? 0 : 2);  // the last two are for testing
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}

// A stick pushed by keys: all the way in a direction. Two keys make a diagonal in the corner, as a DualShock 2's left stick does
// (corners = true, see rexsettings::left_stick_values), or on the circle, as far from the middle as a straight push.
void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y, bool corners = false) {
    const bool diagonal = !corners && dx != 0 && dy != 0;
    if (dx) x = diagonal ? static_cast<std::uint8_t>(0x80 + dx * 90) : (dx < 0 ? 0x00 : 0xFF);
    if (dy) y = diagonal ? static_cast<std::uint8_t>(0x80 + dy * 90) : (dy < 0 ? 0x00 : 0xFF);
}

// first person has its own inversion, and the debug menu's free camera follows it
bool looking() { return maximo::camera::first_person() || maximo::debug::flying(); }
bool mouse_inverted(int axis) { return g_settings.mouse_invert[axis + (looking() ? 2 : 0)]; }

// the mouse as a stick: how fast it moves, sampled every 16 ms (the window thread runs more often than the game's frames)
void mouse_stick_value(std::uint8_t &x, std::uint8_t &y) {
    const Uint32 now = SDL_GetTicks();
    const Uint32 dt = now - g_mouse_sample;
    if (dt >= 16) {
        g_mouse_vx = g_mouse_vx * 0.5 + 0.5 * g_mouse_sum_x / dt;
        g_mouse_vy = g_mouse_vy * 0.5 + 0.5 * g_mouse_sum_y / dt;
        g_mouse_sum_x = g_mouse_sum_y = 0;
        g_mouse_sample = now;
    }
    const auto level = [&](double v) {
        double d = v * 60.0 * g_keys.mouse_speed;
        // past the game's own dead zone at once, so slow mouse moves still turn the camera
        if (std::abs(d) > 2.0) d += std::copysign(g_keys.mouse_deadzone * 127.0, d);
        return static_cast<std::uint8_t>(std::clamp(128.0 + d, 0.0, 255.0));
    };
    const bool camera = g_keys.mouse_stick == 2;  // the F1 inversion is the camera's, not the walk's
    x = level(((g_keys.mouse_invert & 1) != 0) != (camera && mouse_inverted(0)) ? -g_mouse_vx : g_mouse_vx);
    y = level(((g_keys.mouse_invert & 2) != 0) != (camera && mouse_inverted(1)) ? -g_mouse_vy : g_mouse_vy);
}

// the key that does what a pad button does, for the texts of the game
std::string key_for_text(unsigned button, bool menu) {
    if (button == maximo::actions::kStick) {
        std::string keys;
        for (int a : {keymap::LeftUp, keymap::LeftLeft, keymap::LeftDown, keymap::LeftRight}) keys += keymap::short_name(g_keys, a);
        return keys.size() == 4 ? keys : "";  // four letters, WASD
    }
    static constexpr struct {
        unsigned button;
        int play, menu;
    } kKeys[] = {{kCross, keymap::Cross, keymap::Confirm}, {kTriangle, keymap::Triangle, keymap::Back}, {kSquare, keymap::Square, keymap::Square},
                 {kCircle, keymap::Circle, keymap::Circle}, {kL1, keymap::L1, keymap::L1}, {kR1, keymap::R1, keymap::R1}, {kL2, keymap::L2, keymap::L2},
                 {kR2, keymap::R2, keymap::R2}, {kStart, keymap::Confirm, keymap::Confirm},  // only the title and the memory card ask for it
                 {kSelect, keymap::Select, keymap::Select}};
    for (const auto &k : kKeys)
        if (k.button == button) return keymap::short_name(g_keys, menu ? k.menu : k.play);
    return "";
}

// The pictures of buttons in the texts: a PlayStation controller keeps the game's own.
void follow_pad(SDL_GameController *pad) {
    static bool other = false;
    if (pad) {
        const auto type = SDL_GameControllerGetType(pad);
        other = type != SDL_CONTROLLER_TYPE_PS3 && type != SDL_CONTROLLER_TYPE_PS4 && type != SDL_CONTROLLER_TYPE_PS5;
    }
    using rexsettings::Icons;
    ps2::pad_icons::g_on = g_settings.pad.icons == Icons::automatic ? other : g_settings.pad.icons == Icons::xbox;
    static bool looked = false;  // for the font, once the game has opened its disc
    if (!looked && ps2::pad_icons::g_on && ps2::disc::is_open()) {
        looked = true;
        if (f1art::Art art; f1art::load(art)) ps2::pad_icons::g_font = art.font.pixels_hash;
    }
}

// The texts of the game follow what the player used last.
void note_device(const SDL_Event &e) {
    switch (e.type) {
    case SDL_KEYDOWN: case SDL_MOUSEBUTTONDOWN: maximo::actions::show_keys(key_for_text); break;
    case SDL_CONTROLLERBUTTONDOWN: maximo::actions::show_keys(nullptr); follow_pad(SDL_GameControllerFromInstanceID(e.cbutton.which)); break;
    case SDL_CONTROLLERAXISMOTION:
        if (std::abs(e.caxis.value) > 16000) maximo::actions::show_keys(nullptr), follow_pad(SDL_GameControllerFromInstanceID(e.caxis.which));
        break;
    default: break;
    }
}

// the keyboard and the mouse as the first controller
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    static const std::uint16_t kDpad[] = {kUp, kDown, kLeft, kRight};
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    // mouse buttons only count while the window is the one in front (a click on another window is not for the game)
    const bool focus = !g_window || g_scripted || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if (!focus) return;
    const Uint32 mouse = g_menu_pointer || g_debug_open ? 0 : SDL_GetMouseState(nullptr, nullptr) & ~g_menu_consumed_buttons;
    const Uint32 now = SDL_GetTicks();
    const auto down = [&](int input) {
        switch (input) {
        case keymap::kMouseLeft: return (mouse & SDL_BUTTON_LMASK) != 0;
        case keymap::kMouseMiddle: return (mouse & SDL_BUTTON_MMASK) != 0;
        case keymap::kMouseRight: return (mouse & SDL_BUTTON_RMASK) != 0;
        case keymap::kMouseX1: return (mouse & SDL_BUTTON_X1MASK) != 0;
        case keymap::kMouseX2: return (mouse & SDL_BUTTON_X2MASK) != 0;
        case keymap::kWheelUp: return static_cast<Sint32>(g_wheel_up_until - now) > 0;
        case keymap::kWheelDown: return static_cast<Sint32>(g_wheel_down_until - now) > 0;
        default: return input > 0 && input < SDL_NUM_SCANCODES && keys[input] != 0;
        }
    };
    const auto any = [&](int action) {
        for (int input : g_keys.inputs[action])
            if (down(input)) return true;
        return false;
    };
    for (int i = 0; i < 4; ++i)
        if (any(keymap::DpadUp + i)) pressed |= kDpad[i];
    static const struct {
        int action;
        std::uint16_t mask;
    } kButtons[] = {{keymap::L1, kL1}, {keymap::R1, kR1}, {keymap::L2, kL2}, {keymap::R2, kR2}, {keymap::L3, kL3}, {keymap::R3, kR3}};
    for (const auto &b : kButtons)
        if (any(b.action)) pressed |= b.mask;

    // The keys whose meaning depends on the moment. One that is held when the moment changes does nothing until it is let go: the Esc
    // that leaves a menu does not pause the game as well.
    using maximo::actions::Moment;
    const Moment moment = maximo::actions::moment();
    static const bool log = ps2::os::env("PS2_MENU_LOG") == "1";
    static int logged = -1;
    if (log && std::exchange(logged, static_cast<int>(moment)) != static_cast<int>(moment))
        std::fprintf(stderr, "[keys] f=%llu moment %d\n", static_cast<unsigned long long>(ps2::frames_run()), logged);
    const auto on = [&](int action) {
        static bool was[keymap::ActionCount] = {};
        static Moment since[keymap::ActionCount] = {};
        const bool held = any(action);
        if (held && !was[action]) since[action] = moment;
        was[action] = held;
        return held && since[action] == moment;
    };
    const bool jump = on(keymap::Cross), shield = on(keymap::Circle), slash = on(keymap::Square), heavy = on(keymap::Triangle);
    const bool pause = on(keymap::Start), inventory = on(keymap::Select);
    const bool interact = on(keymap::Interact), confirm = on(keymap::Confirm), back = on(keymap::Back), skip = on(keymap::Skip);
    const auto press = [&](bool held, std::uint16_t mask) { if (held) pressed |= mask; };
    switch (moment) {
    case Moment::play:
    case Moment::gun:
        press(jump, kCross), press(shield, kCircle), press(slash, kSquare), press(heavy, kTriangle), press(pause, kStart), press(inventory, kSelect);
        press(interact, moment == Moment::gun ? kCross : kSquare);
        if (interact) maximo::actions::pressed_by(maximo::actions::Source::interact_key);
        else if (shield || slash || heavy)  // with no key to interact, the attack keys do both, as on the console
            maximo::actions::pressed_by(g_keys.inputs[keymap::Interact].empty() ? maximo::actions::Source::pad : maximo::actions::Source::attack_key);
        break;
    case Moment::talk: press(confirm || slash, kCross), press(back, kTriangle); break;
    case Moment::menu: press(confirm, kCross), press(back, maximo::menu_mouse().back()), press(inventory, kSelect); break;
    case Moment::screen: press(confirm || slash, kCross | kStart), press(back, kTriangle), press(skip, kSelect); break;
    case Moment::scene: press(skip, kSelect); break;
    }
    // two opposite keys together cancel each other
    int ldx = (any(keymap::LeftRight) ? 1 : 0) - (any(keymap::LeftLeft) ? 1 : 0);
    int ldy = (any(keymap::LeftDown) ? 1 : 0) - (any(keymap::LeftUp) ? 1 : 0);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    if (moment == Moment::menu || moment == Moment::screen) {  // the menus want the D-pad
        press(ldy < 0, kUp), press(ldy > 0, kDown), press(ldx < 0, kLeft), press(ldx > 0, kRight);
        ldx = ldy = 0;
    }
    push_stick(ldx, ldy, lx, ly, true);
    if (any(keymap::Walk)) lx = static_cast<std::uint8_t>(0x80 + (lx - 0x80) / 2), ly = static_cast<std::uint8_t>(0x80 + (ly - 0x80) / 2);
    push_stick(rdx, rdy, rx, ry);
    static bool weapon_held[6] = {};
    for (int i = 0; i < 6; ++i) {
        const bool held = any(keymap::Weapon1 + i), pressed_now = held && !weapon_held[i];
        weapon_held[i] = held;
        if (!pressed_now || g_menu.is_open() || g_focus_suspended || g_block_input[0]) continue;
        if (i < 4) g_weapons.request_weapon(i);
        else g_weapons.step_weapon(i == 4 ? 1 : -1);
    }
    if (g_keys.mouse_stick && !g_menu_pointer && !g_debug_open) {
        std::uint8_t mx = 0x80, my = 0x80;
        mouse_stick_value(mx, my);
        std::uint8_t &sx = g_keys.mouse_stick == 1 ? lx : rx, &sy = g_keys.mouse_stick == 1 ? ly : ry;
        if (sx == 0x80) sx = mx;
        if (sy == 0x80) sy = my;
    }
}

void filter_weapon_dpad(std::uint16_t &pressed) {
    constexpr std::uint16_t directions = kUp | kRight | kDown | kLeft;
    static std::uint16_t held = 0;
    static std::uint16_t captured = 0;
    const auto down = static_cast<std::uint16_t>(pressed & directions);
    const auto newly_pressed = down & ~held;
    held = down;
    captured &= down;

    if (down && g_settings.pad.weapon_switch == WeaponSwitch::dpad &&
        !(pressed & (kSelect | kStart)) && g_weapons.can_capture_dpad()) {
        captured |= down;
        int weapon = -1;
        switch (newly_pressed) {
        case kUp: weapon = 0; break;
        case kRight: weapon = 1; break;
        case kDown: weapon = 3; break;
        case kLeft: weapon = 2; break;
        default: break;
        }
        if (weapon >= 0) {
            std::fprintf(stderr, "[dpad-input] press f=%llu ms=%llu weapon=%d\n",
                         static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<unsigned long long>(SDL_GetTicks64()), weapon);
            g_weapons.request_weapon(weapon);
        }
    }
    // A direction consumed during gameplay must be released before the menus see it.
    pressed &= ~captured;
}

// The buttons of the Debug Menu's panel while the controller is in it.
bool debug_button(int input) {
    switch (input) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP: case SDL_CONTROLLER_BUTTON_DPAD_DOWN: case SDL_CONTROLLER_BUTTON_DPAD_LEFT: case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: case SDL_CONTROLLER_BUTTON_BACK:
    case SDL_CONTROLLER_BUTTON_A: case SDL_CONTROLLER_BUTTON_B: return true;
    default: return false;
    }
}

// L1 + R1 is the game's own transformation: with the Debug Menu on, the second of the two waits a moment for the Select that opens the panel.
bool waits_for_select(int port, SDL_GameController *pad, int input) {
    static struct { Uint64 since = 0; int second = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER; } both[2];
    if (!maximo::debug::g_on) return false;
    const bool l1 = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER), r1 = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    if (input == SDL_CONTROLLER_BUTTON_BACK) return l1 && r1;
    auto &b = both[port];
    if (!l1 || !r1) {
        b.since = 0;
        if (l1 || r1) b.second = l1 ? SDL_CONTROLLER_BUTTON_RIGHTSHOULDER : SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
        return false;
    }
    if (!b.since) b.since = SDL_GetTicks64();
    return input == b.second && SDL_GetTicks64() - b.since < 300;
}

void poll_port(int port) {
    static bool plugged[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    static std::uint64_t last[2] = {~0ull, ~0ull};
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    const bool back = pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK);
    const bool start = pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
    const bool in_modal = g_menu.is_open() || g_focus_suspended;
    if (in_modal) g_block_input[port] = true;
    if (g_block_input[port]) {
        bool held = pressed || lx != 0x80 || ly != 0x80 || rx != 0x80 || ry != 0x80;
        if (pad && !in_modal) {
            held |= back || start;
            for (int b = 0; b < rexsettings::kPadButtons; ++b) {
                const int input = g_settings.pad.buttons[b];
                if (input >= rexsettings::kLeftTrigger) held |= trigger_value(pad, input) > kTriggerThreshold;
                else held |= SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(input)) != 0;
            }
            // Check physical deflection before sensitivity/dead-zone transforms, allowing small idle drift.
            for (int a = SDL_CONTROLLER_AXIS_LEFTX; a <= SDL_CONTROLLER_AXIS_RIGHTY; ++a)
                held |= std::abs(SDL_GameControllerGetAxis(pad, static_cast<SDL_GameControllerAxis>(a))) > 2048;
        }
        if (!in_modal && !held) g_block_input[port] = false;
        pressed = 0;
        lx = ly = rx = ry = 0x80;
    } else {
        if (pad) {
            for (int b = 0; b < rexsettings::kPadButtons; ++b) {
                const auto bit = static_cast<std::uint16_t>(1u << b);
                if (pressed & bit) continue;  // The keyboard takes precedence for the remaining buttons.
                const int input = g_settings.pad.buttons[b];
                if ((g_debug_open && g_debug_pad && debug_button(input)) || waits_for_select(port, pad, input)) continue;
                if (input >= rexsettings::kLeftTrigger) {
                    const int raw = trigger_value(pad, input);
                    if (raw <= kTriggerThreshold) continue;
                    pressed |= bit;
                    const auto pressure = static_cast<std::uint8_t>(std::max(1, raw * 255 / 32767));
                    if (bit == kL2) l2 = pressure;
                    if (bit == kR2) r2 = pressure;
                } else {
                    const bool down = SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(input)) != 0;
                    if (down) pressed |= bit;
                    if (down && port == 0 && (bit & (kSquare | kCircle | kTriangle))) maximo::actions::pressed_by(maximo::actions::Source::pad);
                }
            }
            std::uint8_t *axes[] = {&lx, &ly, &rx, &ry};
            const bool left_free = lx == 0x80 && ly == 0x80;  // the keys push nothing on the left stick
            if (left_free)  // both axes together, onto the DualShock 2's square
                rexsettings::left_stick_values(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX),
                                               SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY), g_settings.pad, lx, ly);
            auto sticks = g_settings.pad;
            if (port == 0 && looking()) sticks.invert[2] = sticks.invert[4], sticks.invert[3] = sticks.invert[5];
            for (int a = left_free ? 2 : 0; a < 4; ++a) {
                if (*axes[a] != 0x80) continue;
                const auto raw = SDL_GameControllerGetAxis(pad, static_cast<SDL_GameControllerAxis>(SDL_CONTROLLER_AXIS_LEFTX + a));
                *axes[a] = rexsettings::stick_value(raw, sticks, a);
            }
        }
        rumble(port);
    }
    // PS2_TEST_SWORD without the Debug Menu, where now() stays empty: ask for the sword blindly during the first seconds.
    if (static int left = ps2::os::env("PS2_TEST_SWORD").empty() ? 0 : 40; left > 0 && port == 0 && !maximo::debug::g_on) {
        static std::uint64_t last = 0;
        if (ps2::frames_run() - last > 30) last = ps2::frames_run(), g_weapons.request_weapon(0), --left;
    }
    if (port == 0 && maximo::debug::g_on) {  // what F1's Mods tab asked for while the game was paused
        if (maximo::debug::presses_start()) pressed |= kStart;
        static std::uint64_t asked = 0;
        if (const auto now = maximo::debug::now(); g_debug_weapon >= 0 && now.running && !g_menu.is_open()) {
            if (now.weapon == g_debug_weapon) g_debug_weapon = -1;
            else if (maximo::debug::let_run(); ps2::frames_run() - asked > 30) asked = ps2::frames_run(), g_weapons.request_weapon(g_debug_weapon);
        }
    }
    if (port == 0) filter_weapon_dpad(pressed);
    if (port == 0 && maximo::debug::g_on) {
        maximo::debug::Pad now;
        for (int b = 0; b < rexsettings::kPadButtons; ++b)
            if (pressed & (1u << b)) now.held += (now.held.empty() ? "" : " + ") + std::string(tr(rexsettings::ps2_button_label(b)));
        for (int a = 0; a < 4 && pad; ++a) now.raw[a] = SDL_GameControllerGetAxis(pad, static_cast<SDL_GameControllerAxis>(SDL_CONTROLLER_AXIS_LEFTX + a));
        now.sent = {lx, ly, rx, ry};
        if (pad) now.device = or_unknown(SDL_GameControllerName(pad));
        now.deadzone = g_settings.pad.deadzone;
        maximo::debug::pad(now);
    }
    if (port == 0 && maximo::debug::flying()) {  // the controls move the free camera; the game keeps only the two that open menus
        maximo::debug::fly_pad(lx, ly, rx, ry, pressed & kCross, pressed & kCircle, pressed & kR1);
        pressed &= kStart | kSelect;
        lx = ly = rx = ry = 0x80;
    }
    if (port == 0) maximo::debug::turn_stick(lx, ly);
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

constexpr int kFactoryScale = 2;  // and 16:9: what a player who chose nothing gets (the launcher's configuracoes.py says the same)

int internal_scale(const rexsettings::Preferences &p) {
    return p.scale ? p.scale : g_keys.scale ? g_keys.scale : kFactoryScale;
}

const char *renderer_name() {
    if (ps2::gs::backend_on()) return "PCSX2";
    return g_gpu_present && ps2::os::env("PS2_GS") != "cpu" ? "WebGPU" : "CPU";
}

bool gpu_choices() {
#ifdef PS2_GPU
    return g_renderer_locked ? std::string_view(renderer_name()) != "CPU" : g_draft.renderer != Renderer::cpu;
#else
    return false;
#endif
}

// the internal resolution can change without closing the game
bool scale_live() {  // the internal resolution and the anisotropic filtering change without a restart
    return g_gpu_present && ps2::gs::backend_on();
}

bool immediate_present_available() {
    return ps2::gs::backend_on();
}

const char *current_sync_name() {
    if (ps2::gs::backend_on()) {
        const std::string mode = ps2::os::env("PS2_PRESENT_MODE");
        return mode == "fifo" ? "FIFO" : mode == "immediate" ? "Immediate" : "Mailbox";
    }
    return g_gpu_present ? "WebGPU" : "SDL";
}

// PS2_UI_LANGUAGE (tests) wins over rex-settings.ini.
void apply_ui_language() {
    const auto forced = ps2::os::env("PS2_UI_LANGUAGE");
    f1text::set_language(forced.empty() ? g_settings.ui_language : forced);
}

bool save_preferences(const rexsettings::Preferences &p) {
    std::string why;
    if (!rexsettings::save(g_settings_path, p, why)) {
        g_key_note = tr("Falha ao salvar as preferências.");
        std::fprintf(stderr, "[settings] %s\n", why.c_str());
        return false;
    }
    g_settings = p;
    g_chosen.reset();
    g_effects_off = 0;
    apply_ui_language();
    return true;
}

bool fullscreen() {
    return g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN);
}

bool set_fullscreen(bool full) {
    if (full == fullscreen()) return true;
    if (SDL_SetWindowFullscreen(g_window, full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) == 0) return true;
    std::fprintf(stderr, "[window] fullscreen: %s\n", SDL_GetError());
    return false;
}

void toggle_fullscreen() {
    if (!set_fullscreen(!fullscreen())) {
        g_key_note = tr("O SDL recusou a mudança de modo da janela.");
    } else if (g_menu.is_open()) {
        g_draft.fullscreen = fullscreen();
    }
}

void cycle_renderer(int step) {
#ifdef PS2_GPU
#ifdef _WIN32
    constexpr Renderer choices[] = {Renderer::automatic, Renderer::d3d12, Renderer::vulkan, Renderer::cpu};
#elif defined(__linux__)
    constexpr Renderer choices[] = {Renderer::automatic, Renderer::vulkan, Renderer::cpu};
#else
    constexpr Renderer choices[] = {Renderer::automatic, Renderer::cpu};
#endif
    if (g_renderer_locked) return;
    const auto it = std::find(std::begin(choices), std::end(choices), g_draft.renderer);
    const int count = static_cast<int>(std::size(choices));
    const int index = it == std::end(choices) ? 0 : static_cast<int>(it - std::begin(choices));
    g_draft.renderer = choices[(count + index + step) % count];
#else
    (void)step;
#endif
}

// The shape of the picture changes at the next frame boundary; a window that is not full screen follows it (height kept).
void apply_aspect() {
    if (!ps2::aspect_switchable() || ps2::g_options.aspect_forced) return;
    const bool wide = g_settings.aspect != 0;
    if (wide == ps2::widescreen() && ps2::aspect_requested() < 0) return;
    ps2::request_widescreen(wide);
    if (fullscreen() || (SDL_GetWindowFlags(g_window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) return;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_GetWindowPosition(g_window, &x, &y);
    SDL_GetWindowSize(g_window, &w, &h);
    const int nw = wide ? h * 16 / 9 : h * 4 / 3;
    SDL_SetWindowSize(g_window, nw, h);
    SDL_SetWindowPosition(g_window, x + (w - nw) / 2, y);
}

void menu_paint(bool show_again = true);
void menu_show_again();

// Changes the internal resolution of the running game, on the window thread between two pictures. False: the card had no room and it stays as it was.
bool change_scale(int scale, int aniso) {
    ps2::set_video_scale(static_cast<std::uint32_t>(scale));  // from the next picture of the game on (gs.cpp, backend_vsync)
    ps2::g_video_aniso = static_cast<std::uint32_t>(aniso);
    g_scale_now = scale, g_aniso_now = aniso;
    return true;
}

// The panel to the one who draws the window, null: none.
void show_panel(const quickmenu::Picture *p) {
    const std::uint32_t *rgba = p ? p->rgba.data() : nullptr;
    const std::uint32_t w = p ? static_cast<std::uint32_t>(p->width) : 0, h = p ? static_cast<std::uint32_t>(p->height) : 0;
    const std::uint32_t x = p ? static_cast<std::uint32_t>(p->x) : 0, y = p ? static_cast<std::uint32_t>(p->y) : 0;
    if (const ps2::gs::Backend *b = ps2::gs::backend()) {
        b->overlay(rgba, w, h, x, y);
        return;
    }
#ifdef PS2_GPU
    ps2::gs::gpu::set_overlay(rgba, w, h, x, y);
#endif
}

bool apply_preferences() {
    const bool old_fullscreen = fullscreen();
    const auto old_weapon_switch = g_settings.pad.weapon_switch;
    const int old_aspect = g_settings.aspect;
    if (!set_fullscreen(g_draft.fullscreen)) {
        g_key_note = tr("O SDL recusou a mudança de modo da janela.");
        return false;
    }
    if (!save_preferences(g_draft)) {
        set_fullscreen(old_fullscreen);
        return false;
    }
    apply_video_options();
    apply_lighting();
    follow_pad(nullptr);
    maximo::menu_aspect_set(g_settings.menu_aspect);
    load_menu_art();
    if (g_settings.aspect != old_aspect) maximo::menu_aspect_user_choice();  // the player's shape wins over a menu's
    apply_aspect();
    g_keys = rexsettings::keyboard(g_settings, g_legacy_keys);
    // Clear the old pad sample while F1 still holds the game.
    if (old_weapon_switch != g_settings.pad.weapon_switch) poll_port(0);
    if (!g_settings.fps) g_fps_text.clear();
    if (scale_live() && !change_scale(g_scale_locked ? g_scale_now : internal_scale(g_settings), g_aniso_locked ? g_aniso_now : g_settings.anisotropic)) {  // last: the programs are built for the lighting chosen above
        g_draft = g_settings;
        if (!g_scale_locked) g_draft.scale = g_scale_now;
        if (!g_aniso_locked) g_draft.anisotropic = g_aniso_now;
        save_preferences(g_draft);
        g_key_note = tr("Sem memória na placa de vídeo para essa resolução.");
        return false;
    }
    return true;
}

void window_pixels(int &w, int &h) {
    w = h = 0;
    if (g_renderer) SDL_GetRendererOutputSize(g_renderer, &w, &h);
    else SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

int ui_language_index(const std::string &code) {
    for (int i = 0; i < f1text::kLanguageCount; ++i)
        if (code == f1text::kLanguageCodes[i]) return i;
    return 0;
}

bool wants_wide(const rexsettings::Preferences &p) { return p.aspect == 1 || (p.aspect < 0 && ps2::widescreen()); }

quickmenu::Row aspect_row() {
    using quickmenu::Command;
    if (!ps2::aspect_switchable())
        return {Command::none, tr("Proporção"), ps2::widescreen() ? "16:9" : "4:3",
                tr("Esta build tem proporção fixa; use a build unificada para alternar no jogo."), false, false};
    if (ps2::g_options.aspect_forced)
        return {Command::none, tr("Proporção"), ps2::widescreen() ? "16:9" : "4:3", tr("Definida pela linha de comando (--aspect)."), false, false};
    const bool wide = g_menu.is_open() ? g_draft.aspect == 1 : wants_wide(chosen_settings());  // the Debug Menu's panel has no draft
    return {Command::aspect, tr("Proporção"), wide || maximo::menu_aspect_forced() ? "16:9" : "4:3",
            tr("Aplicar troca no próximo quadro: câmera, HUD e imagem. Também salva para o próximo início."), true, true};
}

// It is saved at once, as the Debug Menu's own switch.
quickmenu::Row skin_row() {
    namespace skin = maximo::skin;
    const bool later = maximo::debug::now().player && !skin::ready();
    return {quickmenu::Command::skin, tr("Skin do Maximo"), tr(skin::name(skin::chosen())),
            later ? tr("Aparece na próxima fase, ou ao reiniciar esta.") : tr("Só o visual: golpes, vida e armas são os do Maximo."), true};
}
void wear(int choice) {
    maximo::skin::choose(choice);
    auto p = chosen_settings();
    p.skin = g_draft.skin = maximo::skin::id();
    save_preferences(p);
}

constexpr const char *kEnchantments[] = {"Nenhum", "Língua de Fogo", "Escarcha", "Lâmina Pura", "Armagedom"};
int g_debug_sword = maximo::sword::fire;  // the pickup that the Debug Menu makes

// The rows of the Debug Menu, the panel that F1 opens over the running game.
void debug_view(Page page, quickmenu::View &v) {
    using quickmenu::Command;
    namespace debug = maximo::debug;
    const auto flag = [](bool on) { return on ? tr("Ligado") : tr("Desligado"); };
    const auto now = debug::now();
    const char *nowhere = tr("Só durante uma fase.");
    const auto need = [&](const char *detail) { return now.player ? detail : nowhere; };
    if (page == Page::debug_panel) {
        constexpr const char *kSections[] = {"FPS e tempo por quadro", "Estado do jogo", "Comandos recebidos", "Registro de picos e eventos", "Sistema e animação"};
        const char *const details[] = {tr("Gráfico dos últimos 3 segundos. A linha é o tempo certo de um quadro."), tr("Fase, posição, checkpoint, vida e arma."),
                                       tr("Botões, analógicos antes e depois da zona morta, e quem recebe."), tr("Fica em reports\\debug.txt, na pasta dos saves."),
                                       tr("Versão, renderizador, resolução, texturas, objetos da fase e animação do Maximo.")};
        for (int i = 0; i < 5; ++i) v.rows.push_back({Command::debug_section, tr(kSections[i]), flag(debug::g_sections & (1u << i)), details[i], true, true, i});
    } else if (page == Page::debug_image) {
        const auto &mine = chosen_settings();
        v.rows.push_back({Command::debug_plain, tr("Imagem sem efeitos"), flag(g_effects_off == (1u << kEffectCount) - 1),
                          tr("Desliga todos os efeitos abaixo, para saber se um defeito é do jogo ou de um deles."), true});
        v.rows.push_back({Command::debug_hud, tr("Esconder a HUD"), flag(maximo::hud::g_hidden), tr("Tira vida, contadores e arma da tela."), true});
        v.rows.push_back(aspect_row());
        v.rows.push_back({Command::debug_show, tr("Linhas de enquadramento"), flag(debug::g_show & debug::kShowFrame), tr("Branco: centro. Verde: 90% da tela. Amarelo: o 4:3 dentro do 16:9."), true, true, 5});
        for (int i = 0; i < kEffectCount; ++i) {
            const bool has = effect_on(mine, i);
            v.rows.push_back({Command::debug_effect, tr(kEffects[i]), flag(has && !(g_effects_off & (1u << i))),
                              has ? tr("Desliga só por agora. As suas opções não mudam.") : tr("Desligado nas suas opções, na aba Gráficos."), true, has, i});
        }
    } else if (page == Page::debug_level) {
        const int level = debug_level();
        v.rows = {
            {Command::debug_checkpoint, tr("Reiniciar do checkpoint"), "", need(tr("Volta ao último checkpoint sem perder uma vida.")), false, now.player},
            {Command::debug_again, tr("Reiniciar a fase"), "", need(""), false, now.player},
            {Command::debug_level, tr("Fase"), std::to_string(level + 1) + ". " + debug::level_name(level), tr("Escolha aqui e use a linha de baixo para ir."), true, now.player},
            {Command::debug_go, tr("Ir para a fase escolhida"), "", need(tr("Se salvar depois, o seu save fica nessa fase.")), false, now.player},
            {Command::debug_keep, tr("Guardar a posição"), "", need(tr("Marca o lugar em que o Maximo está.")), false, now.player},
            {Command::debug_return, tr("Voltar à posição guardada"), "", debug::can_return() ? "" : tr("Guarde uma posição nesta fase primeiro."), false, debug::can_return()},
        };
    } else if (page == Page::debug_player) {
        v.rows.push_back({Command::debug_god, tr("Invencível"), flag(debug::g_god), tr("Golpes não tiram vida. Cair num buraco ainda mata."), true});
        constexpr const char *kItems[] = {"Vida", "Vidas", "Koins", "Almas", "Chaves", "Poder"};
        const char *const details[] = {tr("200 por peça de armadura. O jogo troca a armadura sozinho."), "", "", "", "", tr("O medidor da transformação.")};
        for (int i = 0; i < debug::kItems; ++i)
            v.rows.push_back({Command::debug_item, tr(kItems[i]), std::to_string(debug::wanted(static_cast<debug::Item>(i))), need(details[i]), true, now.player, i});
        constexpr const char *kWeapons[] = {"Espada normal", "Espada de fogo", "Martelo normal", "Martelo de gelo"};
        const int weapon = g_debug_weapon >= 0 ? g_debug_weapon : now.weapon;
        v.rows.push_back({Command::debug_weapon, tr("Arma"), weapon >= 0 && weapon < 4 ? tr(kWeapons[weapon]) : "-", need(tr("Entre as que o Maximo tem.")), true, now.player});
        const int skin = debug::skin();
        v.rows.push_back({Command::debug_skin, tr("Aparência"), skin < 0 ? tr("A do jogo") : std::to_string(skin + 1) + " / " + std::to_string(debug::kSkins), need(tr("Só o visual: vida, armadura e arma não mudam. Não vai para o save.")), true, now.player});
        v.rows.push_back({Command::debug_weapons, tr("Liberar as quatro armas"), now.weapons == 15 ? tr("Feito") : "", need(tr("Se salvar depois, elas ficam no seu save.")), false,
                          now.player && now.weapons != 15});
        v.rows.push_back({Command::debug_all_items, tr("Liberar todos os itens"), now.all_items ? tr("Feito") : "",
                          need(tr("Armas, golpes, escudo de ouro, auras, cuecas, força e medidor de poder. Se salvar depois, ficam no seu save.")), false, now.player && !now.all_items});
    } else if (page == Page::debug_create) {
        using debug::Group;
        if (!in_group(g_creation.kind)) next_kind(1);
        const auto kind = debug::kind_view(g_creation.kind, g_creation.variant);
        const auto made = debug::created();
        const bool can = now.player && kind.here;
        const char *const groups[] = {tr("Todos"), tr("Inimigos"), tr("Chefes"), tr("NPCs"), tr("Os desta fase")};
        const char *const wheres[] = {tr("Na frente do Maximo"), tr("Posição guardada"), tr("Câmera livre")};
        v.rows.push_back({Command::debug_group, tr("Mostrar"), groups[static_cast<int>(g_creation.group)], tr("Os que a fase não tem continuam na lista, com o motivo."), true});
        v.rows.push_back({Command::debug_kind, tr("Personagem"), kind.name, "ID " + std::to_string(kind.type) + ". " + (kind.here ? tr("Existe nesta fase.") : kind.why), true});
        v.rows.push_back({Command::debug_variant, tr("Variante"), std::to_string(g_creation.variant + 1) + " / " + std::to_string(kind.variants), tr("As versões que o próprio jogo usa."), true, kind.variants > 1});
        v.rows.push_back({Command::debug_count, tr("Quantidade"), std::to_string(g_creation.count), tr("De 1 a 8, lado a lado."), true});
        v.rows.push_back({Command::debug_where, tr("Lugar"), wheres[static_cast<int>(g_creation.where)], tr("A posição guardada é a da aba Fase."), true});
        v.rows.push_back({Command::debug_faces, tr("Virado para"), g_creation.faces ? tr("O Maximo") : tr("O mesmo lado"), "", true});
        v.rows.push_back({Command::debug_parked, tr("Começar parado"), flag(g_creation.parked), tr("Chega, e não pensa nem ataca. Para olhar de perto."), true});
        v.rows.push_back({Command::debug_create, tr("Criar"), kind.here ? "" : tr("Indisponível"), can ? tr("Clique de novo para repetir.") : now.player ? kind.why : nowhere, false,
                          can && (g_creation.where != debug::Where::kept || debug::can_return())});
        g_creation.made = std::clamp(g_creation.made, 0, std::max(0, static_cast<int>(made.size()) - 1));
        v.rows.push_back({Command::debug_made, tr("Criados"), made.empty() ? "0" : std::to_string(g_creation.made + 1) + " / " + std::to_string(made.size()) + "  " + made[g_creation.made], tr("Os que o menu fez e ainda estão na fase."), true, made.size() > 1});
        v.rows.push_back({Command::debug_remove, tr("Remover este"), "", "", false, !made.empty()});
        v.rows.push_back({Command::debug_remove_all, tr("Remover todos os criados"), "", tr("Os personagens da fase ficam."), false, !made.empty()});
        v.rows.push_back({Command::debug_show, tr("Alcance dos inimigos"), flag(debug::g_show & debug::kShowReach), need(tr("Amarelo: onde ele percebe o Maximo. Vermelho: onde ataca.")), true, now.player, 4});
        if (maximo::sword::g_file.empty()) return;
        const bool items = maximo::sword::has_items();
        v.rows.push_back({Command::debug_sword, tr("Item do primeiro Maximo"), tr(kEnchantments[g_debug_sword]), tr("Escolha aqui e use a linha de baixo para criar."), true});
        v.rows.push_back({Command::debug_sword_put, tr("Criar o item na frente"), items ? "" : tr("Indisponível"), need(tr("Clique de novo para repetir.")), false, now.player && items});
    } else if (page == Page::debug_models) {
        namespace models = maximo::models;
        const auto m = models::view();
        const bool room = models::in_room(), have = now.player && m.models;
        const char *const kinds[] = {tr("Personagens"), tr("Objetos"), tr("Os de todas as fases")};
        const auto place = [](int at, int of) { return of ? std::to_string(at + 1) + " / " + std::to_string(of) : std::string("-"); };
        if (!room) v.rows.push_back({Command::models_enter, tr("Ir para a sala de modelos"), "", need(tr("A arena do primeiro chefe, vazia, com os personagens de qualquer mundo.")), false, now.player});
        v.rows.push_back({Command::models_world, tr("Mundo"), tr(models::world_name(models::world())), room ? tr("Escolha aqui e use a linha de baixo para carregar.") : tr("Fora da sala aparecem os modelos desta fase."), true, room});
        v.rows.push_back({Command::models_load, tr("Carregar este mundo"), room && models::world_loaded() ? tr("Carregado") : "", tr("A sala abre de novo com os modelos dele."), false, room && now.player && !models::world_loaded()});
        v.rows.push_back({Command::models_kind, tr("Mostrar"), kinds[static_cast<int>(m.kind)], "", true, now.player});
        v.rows.push_back({Command::models_model, tr("Modelo"), place(m.model, m.models) + (m.id ? "   #" + std::to_string(m.id) + (m.who.empty() ? "" : "  " + m.who) : ""),
                          m.bones > 1 ? std::to_string(m.bones) + " " + tr("partes") : "", true, have});
        v.rows.push_back({Command::models_motion, tr("Animação"), place(m.motion, m.motions) + (m.motion_id ? "   #" + std::to_string(m.motion_id) : ""),
                          m.motions ? tr("As que servem nos ossos dele.") : tr("Este modelo não tem animação."), true, have && m.motions});
        v.rows.push_back({Command::models_turn, tr("Girar"), flag(m.turns), "", true, have});
        v.rows.push_back({Command::models_hide, tr("Tirar da sala"), "", "", false, m.shown});
        const int choice = maximo::skin::choice_of(m.id);
        v.rows.push_back({Command::skin_wear, tr("Vestir no Maximo"), choice > 0 && choice == maximo::skin::chosen() ? tr("Vestido") : "",
                          choice > 0 ? tr("Usa este personagem como skin, aqui e nas fases.") : tr("Só personagens com corpo de gente."), false, have && choice > 0, static_cast<int>(m.id)});
        v.rows.push_back(skin_row());
    } else if (page == Page::debug_log) {
        const char *const topics[] = {tr("Todos"), tr("Fase"), tr("Jogador"), tr("Desempenho"), tr("Criados"), tr("Erros")};
        v.rows.push_back({Command::debug_topic, tr("Mostrar"), topics[static_cast<int>(g_debug_topic)], tr("Os últimos eventos, abaixo. O arquivo completo é o reports\\debug.txt."), true});
        v.rows.push_back({Command::report, tr("Gerar relatório"), "F9", tr("Imagem, save do momento, opções e últimos eventos.")});
    } else {
        v.rows.push_back({Command::debug_freeze, tr("Congelar o jogo"), flag(debug::g_frozen), need(tr("Tudo para, menos a câmera. A música continua.")), true, now.player});
        v.rows.push_back({Command::debug_step, tr("Avançar um quadro"), "", debug::g_frozen ? tr("Segure um botão do controle para o quadro usar.") : tr("Só com o jogo congelado."), false, now.player && debug::g_frozen});
        v.rows.push_back({Command::debug_speed, tr("Velocidade"), std::to_string(100 / debug::g_slow) + "%", need(tr("Câmera lenta. O som continua normal.")), true, now.player && !debug::g_frozen});
        v.rows.push_back({Command::debug_fly, tr("Câmera livre"), flag(debug::g_fly), now.scene ? tr("Com o menu fechado, pular sobe, escudo desce, R1 corre. F2 trava e controla o Maximo. F3 liga e desliga.") : need(tr("Com o menu fechado, pular sobe, escudo desce, R1 corre. F2 trava e controla o Maximo. F3 liga e desliga.")), true, now.player || now.scene});
        constexpr const char *kShows[] = {"Colisão do cenário", "Áreas de golpe", "Gatilhos", "Dados dos inimigos"};
        const char *const details[] = {tr("Verde: chão. Azul: parede. Amarelo: não segura a câmera."), tr("Vermelho: ataca. Ciano: leva o golpe. Branco: o corpo."),
                                       tr("Laranja: gatilho. Cinza: já usado. Roxo: área de câmera."), tr("Tipo, vida e estado sobre cada inimigo acordado.")};
        for (int i = 0; i < 4; ++i) v.rows.push_back({Command::debug_show, tr(kShows[i]), flag(debug::g_show & (1u << i)), need(details[i]), true, now.player, i});
        v.rows.push_back({Command::debug_enemies, tr("Inimigos parados"), flag(debug::g_enemies_held), need(tr("Eles não pensam, não andam e não atacam.")), true, now.player});
    }
}

quickmenu::View menu_view(int w, int h) {
    using quickmenu::Command;
    using quickmenu::Tab;
    quickmenu::View v;
    v.profile = ps2::aspect_switchable() ? (std::string(tr("Proporção")) + (ps2::widescreen() ? " 16:9" : " 4:3"))
                                         : ps2::g_options.widescreen ? tr("Perfil 16:9 widescreen") : tr("Perfil 4:3 original");
    const auto render_now = std::string_view(renderer_name());
    v.profile += "  |  " + std::string(render_now) + "  " + std::to_string(render_now == "CPU" ? 1 : g_scale_now) + "x";
    v.settings = true;
    v.pad = g_menu_by_pad;
    v.note = g_key_note;
    if (v.note.empty()) {
        if (g_key_capture >= 0) v.note = tr("Pressione uma tecla ou botão do mouse. Esc cancela.");
        if (g_pad_capture >= 0) v.note = tr("Pressione um botão ou gatilho do controle. Esc cancela.");
    }
    switch (g_menu.tab()) {
    case Tab::screen: {
        const char *const kRendererLabels[] = {tr("Automático"), "Direct3D 12", "Vulkan", "CPU"};
        const char *const kSyncLabels[] = {tr("Automática"), tr("Ligada (FIFO)"), tr("Imediata")};
        const char *const kMovieAspects[] = {tr("Esticar"), tr("4:3 com faixas"), tr("4:3 com zoom")};
        const char *const kMenuAspects[] = {tr("Tela cheia"), tr("4:3 com faixas"), tr("4:3 com arte")};
        const bool gpu = gpu_choices(), here = maximo::options::from_game();
        const char *elsewhere = tr("Escolha OPTIONS no menu do jogo para usar esta tela.");
#ifdef PS2_GPU
        const bool change_renderer = !g_renderer_locked;
#else
        const bool change_renderer = false;
#endif
        const auto scale = g_scale_locked ? g_scale_now : internal_scale(g_draft);
        v.rows = {
            {Command::renderer, tr("Renderizador"),
             change_renderer ? kRendererLabels[static_cast<int>(g_draft.renderer)] : renderer_name(),
             change_renderer ? tr("Reinicie para aplicar o renderizador escolhido.") : tr("Renderizador definido na inicialização."), true, change_renderer},
            {Command::scale, tr("Resolução interna"), std::to_string(640 * (gpu ? scale : 1)) + " x " + std::to_string(448 * (gpu ? scale : 1)),
             !gpu ? tr("A renderização CPU usa 640 x 448.") : g_scale_locked ? tr("Controlada por PS2_SCALE.") : scale_live() ? tr("Aplica ao sair do menu; a imagem para alguns segundos.") : tr("Reinicie para aplicar a escala interna."),
             true, gpu && !g_scale_locked},
            {Command::fullscreen, tr("Modo da janela"), g_draft.fullscreen ? tr("Tela cheia") : tr("Janela"),
             tr("Aplicação imediata. F11 alterna o modo da sessão."), true},
            {Command::sync, tr("Sincronização vertical"), g_sync_locked ? current_sync_name() : kSyncLabels[static_cast<int>(g_draft.sync)],
             !gpu ? tr("Disponível no caminho de apresentação WebGPU.")
                  : g_sync_locked ? tr("Controlada por PS2_PRESENT_MODE.") : tr("Reinicie para aplicar. Atual: ") + std::string(current_sync_name()),
             true, gpu && !g_sync_locked},
            {Command::none, tr("Saída"), std::to_string(w) + " x " + std::to_string(h), tr("Redimensione a janela para ajustar a saída."), false, false},
            aspect_row(),
            {Command::fmv_aspect, tr("Vídeos em 16:9"), kMovieAspects[static_cast<int>(g_draft.fmv_aspect)],
             g_gpu_present ? tr("Como as cenas pré-renderizadas (4:3) aparecem com o jogo em 16:9. Aplicação imediata.")
                           : tr("Disponível com apresentação WebGPU."), true, g_gpu_present},
            {Command::menu_aspect, tr("Menus em 16:9"), kMenuAspects[static_cast<int>(g_draft.menu_aspect)],
             tr("Como o menu inicial e o inventário aparecem com o jogo em 16:9. Em 4:3 com arte, use a imagem do launcher."),
             true, true},
            {Command::scene_bars, tr("Barras pretas nas cenas"), g_draft.scene_bars ? tr("Ligado") : tr("Desligado"),
             tr("As faixas de cima e de baixo das cenas do jogo. Desligado, a cena ocupa a tela toda."), true},
            {Command::hud_size, tr("Tamanho da HUD"), std::to_string(g_draft.hud_size) + "%",
             tr("Vida, contadores e barra dos chefes, de 50% a 150%. O inventário não muda."), true, true},
            {Command::fps, tr("FPS e tempo por quadro"), g_draft.fps ? tr("Ligado") : tr("Desligado"),
             tr("Mostra a cadência do host durante o jogo."), true},
            {Command::game_adjust, tr("Posição da tela"), here ? tr("Abrir") : "", here ? tr("Abre a tela SCREEN ADJUST do jogo.") : elsewhere, false, here},
            {Command::game_tv, tr("Ajuste da TV"), here ? tr("Abrir") : "", here ? tr("Abre a tela TV ADJUST do jogo.") : elsewhere, false, here},
        };
        break;
    }
    case Tab::graphics: {
        const char *const kAntiAliasing[] = {tr("Desligado"), "FXAA", "SMAA 1x"};
        const bool gpu = gpu_choices();
        const int aniso = g_aniso_locked ? g_aniso_now : g_draft.anisotropic;
        v.rows = {
            {Command::anisotropic, tr("Filtro anisotrópico"), aniso > 1 ? std::to_string(aniso) + "x" : tr("Desligado"),
             g_aniso_locked ? tr("Controlado por PS2_ANISO.") : scale_live() ? tr("Chão e paredes vistos de longe ficam mais nítidos. Aplica ao sair do menu.") : tr("Chão e paredes vistos de longe ficam mais nítidos. Requer reiniciar."),
             true, gpu && !g_aniso_locked},
            {Command::anti_aliasing, "Anti-aliasing", kAntiAliasing[static_cast<int>(g_draft.anti_aliasing)],
             g_gpu_present ? tr("FXAA e SMAA substituem o tratamento de contornos na saída. Aplicação imediata.")
                           : tr("Disponível com apresentação WebGPU."), true, g_gpu_present},
            {Command::cas, tr("Nitidez adaptativa (CAS)"), g_draft.cas ? tr("Ligado") : tr("Desligado"),
             g_gpu_present ? tr("AMD FidelityFX CAS aplica nitidez após o anti-aliasing. Aplicação imediata.")
                           : tr("Disponível com apresentação WebGPU."), true, g_gpu_present},
            {Command::cas_strength, tr("Intensidade do CAS"), std::to_string(g_draft.cas_strength) + "%",
             tr("Ajuste em passos de 5%. 0% equivale a CAS desligado."), true, g_gpu_present && g_draft.cas},
        };
        {
            const char *const kAoQualityLabels[] = {tr("Baixa"), tr("Média"), tr("Alta")};
            const char *const kAoModeLabels[] = {tr("Desligada"), "SSAO", "GTAO"};
            const char *help = tr("Experimental. Calculada a partir da profundidade real do jogo; desligada por padrão.");
            const bool ao_on = ao_mode_now(g_draft) != ps2::rexao::Mode::off;
            const bool ao_free = g_gpu_present && !ao_mode_locked();
            v.rows.push_back({Command::none, "ReX Lighting", "", tr("Iluminação experimental calculada pelo ReX."), false, false});
            v.rows.push_back({Command::ao_mode, tr("Oclusão ambiente"), kAoModeLabels[static_cast<int>(ao_mode_now(g_draft))],
                              ao_mode_locked() ? tr("Controlada por REX_AO.") : !g_gpu_present ? tr("Disponível com apresentação WebGPU.") : help,
                              true, ao_free});
            v.rows.push_back({Command::ao_quality, tr("Qualidade da oclusão"), kAoQualityLabels[static_cast<int>(g_draft.ao_quality)],
                              tr("Mais amostras por pixel: mais suave e mais pesada para a GPU."), true, g_gpu_present && ao_on});
            v.rows.push_back({Command::ao_intensity, tr("Intensidade da oclusão"), std::to_string(g_draft.ao_intensity) + "%",
                              tr("Quanto escurece um ponto totalmente ocluído. Passos de ") + std::to_string(ps2::rexao::kIntensityStep) + "%.",
                              true, g_gpu_present && ao_on});
            v.rows.push_back({Command::ao_radius, tr("Raio da oclusão"), std::to_string(g_draft.ao_radius) + "%",
                              tr("Alcance da busca por oclusão. Passos de ") + std::to_string(ps2::rexao::kRadiusStep) + "%.",
                              true, g_gpu_present && ao_on});
            v.rows.push_back({Command::ao_temporal, tr("Filtragem temporal"), ao_temporal_now(g_draft) ? tr("Ligada") : tr("Desligada"),
                              ao_temporal_locked() ? tr("Controlada por REX_AO_TEMPORAL.") :
                              tr("Experimental. Combina a oclusão com a dos quadros anteriores: menos cintilação, sobretudo parado."),
                              true, g_gpu_present && ao_on && !ao_temporal_locked()});
            v.rows.push_back({Command::dyn_light, tr("Iluminação dinâmica"), dyn_light_now(g_draft) ? tr("Ligada") : tr("Desligada"),
                              ps2::luz::env_locked() ? tr("Controlada por REX_LUZ.") : !g_gpu_present ? tr("Disponível com apresentação WebGPU.") :
                              tr("Experimental. A luz principal da fase projeta sombras dinâmicas; desligada por padrão."),
                              true, g_gpu_present && !ps2::luz::env_locked()});
            if (ps2::luz::rt2_env()) {  // the finish is drawn with the rays' light
                const bool light_on = g_gpu_present && dyn_light_now(g_draft);
                v.rows.push_back({Command::bounce_light, tr("Luz rebatida"), g_draft.bounce_light ? std::to_string(g_draft.bounce_light) + "%" : std::string(tr("Desligada")),
                                  tr("A luz que bate no chão e nas paredes e volta, com a cor deles. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::effect_light, tr("Luz dos efeitos"), g_draft.effect_light ? std::to_string(g_draft.effect_light) + "%" : std::string(tr("Desligada")),
                                  tr("Luz e sombra que vêm dos checkpoints, inimigos, almas e explosões. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::bloom_strength, tr("Brilho suave"), g_draft.bloom_strength ? std::to_string(g_draft.bloom_strength) + "%" : std::string(tr("Desligado")),
                                  tr("Experimental. As partes mais claras da cena brilham de leve. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::color_grade_strength, tr("Correção de cor"), g_draft.color_grade_strength ? std::to_string(g_draft.color_grade_strength) + "%" : std::string(tr("Desligada")),
                                  tr("Experimental. Mais contraste e profundidade, sombras frias e luzes quentes. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::fog, tr("Névoa"), g_draft.fog ? std::to_string(g_draft.fog) + "%" : std::string(tr("Desligada")),
                                  tr("Experimental. Névoa ao longe e junto ao chão, iluminada pelas tochas. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::particles, tr("Partículas"), g_draft.particles ? std::to_string(g_draft.particles) + "%" : std::string(tr("Desligadas")),
                                  tr("Experimental. Brasas que sobem do fogo e poeira no ar, vista perto das luzes. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::water_reflection, tr("Reflexo na água"), g_draft.water_reflection ? std::to_string(g_draft.water_reflection) + "%" : std::string(tr("Desligado")),
                                  tr("Experimental. Rios, lagos e poças refletem o que aparece na tela. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
                v.rows.push_back({Command::depth_of_field, tr("Profundidade de campo"), g_draft.depth_of_field ? std::to_string(g_draft.depth_of_field) + "%" : std::string(tr("Desligada")),
                                  tr("O que está longe fica desfocado, com o foco no Maximo. 0% desliga. Requer a iluminação dinâmica."), true, light_on});
            }
            v.rows.push_back({Command::reset_lighting, tr("Restaurar padrões da iluminação"), "",
                              tr("Volta as opções de iluminação aos padrões. Use Aplicar para salvar."), false, true});
        }
        break;
    }
    case Tab::controls: {
        const auto flag = [](bool on) { return on ? tr("Ligado") : tr("Desligado"); };
        if (g_page == Page::keyboard) {
            v.rows.push_back({Command::mouse_sensitivity, tr("Sensibilidade do mouse"), std::to_string(g_draft.mouse_sensitivity) + "%",
                              tr("Velocidade da câmera com o mouse."), true});
            const char *const mouse[] = {tr("Inverter câmera do mouse: X"), tr("Inverter câmera do mouse: Y"), tr("Primeira pessoa: inverter X"), tr("Primeira pessoa: inverter Y")};
            for (int axis = 0; axis < 4; ++axis)
                v.rows.push_back({Command::mouse_invert, mouse[axis], flag(g_draft.mouse_invert[axis]),
                                  axis < 2 ? tr("Troca o sentido do mouse na câmera.") : tr("Vale na visão em primeira pessoa (R3) e na câmera livre do debug."), true, true, axis});
            const auto keys = rexsettings::keyboard(g_draft, g_legacy_keys);
            using namespace keymap;
            static constexpr int kOrder[] = {LeftUp, LeftDown, LeftLeft, LeftRight, Walk, Cross, Interact, Square, Triangle, R2, Circle, R1,
                                             L2, Weapon1, Weapon2, Weapon3, Weapon4, WeaponNext, WeaponPrevious, L1, R3,
                                             RightUp, RightDown, RightLeft, RightRight, Select, Start, Confirm, Back, Skip, DpadUp, DpadDown, DpadLeft, DpadRight, L3};
            static_assert(std::size(kOrder) == kChangeableCount);
            for (int a : kOrder)
                v.rows.push_back({Command::key_edit, keymap::action_label(a), keymap::keys_text(keys, a), tr("Escolha para remapear."), false, true, a});
            v.rows.push_back({Command::reset_keys, tr("Restaurar teclado e mouse"), "", tr("Recupera as teclas padrão. Use Aplicar para salvar.")});
        } else if (g_page == Page::gamepad) {
            const char *invert[] = {tr("Inverter X esquerdo"), tr("Inverter Y esquerdo"), tr("Inverter X direito"), tr("Inverter Y direito"), tr("Primeira pessoa: inverter X"), tr("Primeira pessoa: inverter Y")};
            v.rows = {
                {Command::deadzone, tr("Zona morta"), std::to_string(g_draft.pad.deadzone) + "%", tr("Ignora pequenas deflexões perto do centro."), true},
                {Command::sensitivity, tr("Sensibilidade geral"), std::to_string(g_draft.pad.sensitivity) + "%",
                 tr("Ajusta os analógicos sem ganho próprio."), true},
            };
            if (g_weapons.supported()) {
                const char *const kMethods[] = {tr("Original do PS2"), tr("D-Pad")};
                const char *const kDetails[] = {
                    tr("L2 alterna a família da arma."),
                    tr("Troca instantânea pelo direcional no jogo. L2 mantém a função original."),
                };
                const auto method = static_cast<int>(g_draft.pad.weapon_switch);
                v.rows.push_back({Command::weapon_switch, tr("Método de troca de armas"), kMethods[method], kDetails[method], true});
            }
            for (int axis = 0; axis < 6; ++axis)
                v.rows.push_back({Command::invert, invert[axis], flag(g_draft.pad.invert[axis]), axis < 4 ? tr("Inverte o eixo indicado.") : tr("Vale na visão em primeira pessoa (R3) e na câmera livre do debug."), true, true, axis});
            const char *const kIcons[] = {tr("Automático"), "Xbox", "PlayStation"};
            v.rows.push_back({Command::pad_icons, tr("Botões na tela"), kIcons[static_cast<int>(g_draft.pad.icons)],
                              tr("Desenho dos botões nos textos do jogo. Automático segue o controle em uso."), true});
            v.rows.push_back({Command::rumble, tr("Vibração"), flag(g_draft.pad.rumble), tr("Envia vibração a controles compatíveis com SDL."), true});
            const bool connected = g_pads[0] || g_pads[1];
            for (int bit = 0; bit < rexsettings::kPadButtons; ++bit)
                v.rows.push_back({Command::pad_edit, tr(rexsettings::ps2_button_label(bit)), rexsettings::pad_input_name(g_draft.pad.buttons[bit]),
                                  connected ? tr("Escolha e pressione o botão físico.") : tr("Conecte um gamepad para remapear."), false, connected, bit});
            v.rows.push_back({Command::reset_pad, tr("Restaurar gamepad"), "", tr("Recupera o mapeamento e ajustes padrão.")});
        } else {
            v.rows = {
                {Command::gamepad, tr("Controle"), tr("Configurar"), tr("Botões, analógicos, troca de armas e vibração.")},
                {Command::keyboard, tr("Teclado e mouse"), tr("Configurar"), tr("Teclas do jogo e sentido da câmera no mouse.")},
                {Command::camera_mode, tr("Câmera"), g_draft.camera_mode == rexsettings::CameraMode::modern ? tr("Moderna") : tr("Clássica"),
                 tr("Moderna: o analógico direito também inclina a câmera. O mouse funciona nas duas."), true},
            };
            for (int port = 0; port < 2; ++port) {
                auto *pad = g_pads[port];
                v.rows.push_back({Command::none, tr("Controle ") + std::to_string(port + 1),
                                  pad ? or_unknown(SDL_GameControllerName(pad)) : tr("Desconectado"),
                                  pad && SDL_GameControllerHasRumble(pad) ? tr("Detectado pelo SDL. Oferece vibração.") : tr("Detecção de dispositivo pelo SDL."),
                                  false, false});
            }
        }
        break;
    }
    case Tab::game: {
        const bool here = maximo::options::from_game();
        const char *elsewhere = tr("Escolha OPTIONS no menu do jogo para usar esta tela.");
        const char *at_once = tr("Vale ao fechar o menu, sem Aplicar. Fica guardado quando você salva o jogo.");
        const auto &s = g_game_settings;
        v.rows = {
            {Command::game_sound, tr("Som"), s.mono ? tr("Mono") : tr("Estéreo"), at_once, true, g_game_ready},
            {Command::game_music, tr("Volume da música"), std::to_string(s.music) + "%", at_once, true, g_game_ready},
            {Command::game_effects, tr("Volume dos efeitos"), std::to_string(s.effects) + "%", at_once, true, g_game_ready},
            {Command::game_vibration, tr("Vibração do jogo"), s.vibration ? tr("Ligada") : tr("Desligada"),
             tr("A opção do próprio jogo. A do controle fica em Controles."), true, g_game_ready},
            {Command::game_controls, tr("Controles do jogo"), here ? tr("Abrir") : "", here ? tr("Abre a tela CONTROLS do jogo.") : elsewhere, false, here},
            {Command::game_defaults, tr("Restaurar opções do jogo"), "", tr("Volta som, volumes, vibração e posição da tela ao padrão do jogo."), false, g_game_ready},
        };
        break;
    }
    case Tab::mods: {
        v.rows.push_back({Command::debug_menu, tr("Menu de debug"), maximo::debug::g_on ? tr("Ligado") : tr("Desligado"), tr("Ligado, F1 ou L1 + R1 + Select abre as ferramentas por cima do jogo."), true});
        v.rows.push_back({Command::sword_hud, tr("HUD da espada"), maximo::swordhud::g_on ? tr("Ligado") : tr("Desligado"),
                          tr("Vida, poder e cargas na espada do Maximo, com a cara de cada encantamento. Vale na hora."), true});
        v.rows.push_back({Command::random_enemies, tr("Inimigos aleatórios"), maximo::random::g_on ? tr("Ligado") : tr("Desligado"),
                          tr("Sorteia inimigos de todos os mundos. Vale na próxima fase que abrir."), true});
        if (maximo::sword::g_file.empty()) break;  // the launcher imports them from the first game's disc
        v.rows.push_back({Command::sword_drops, tr("Itens do primeiro Maximo"), maximo::sword::on() ? tr("Ligado") : tr("Desligado"),
                          tr("Baús e inimigos deixam encantamentos para a primeira espada: cada um dá as 20 cargas."), true});
        v.rows.push_back({Command::sword, tr("Encantamento da espada"), tr(kEnchantments[maximo::sword::element()]),
                          (maximo::sword::units() ? std::to_string(maximo::sword::units()) + "/" + std::to_string(maximo::sword::kMost) + ". " : std::string()) +
                              tr("Escolher um dá as 20 cargas. Golpe gasta 1, onda 2, golpe final 4."), true});
        break;
    }
    case Tab::system:
        v.rows = {
            {Command::resume, tr("Voltar ao jogo"), "Esc", tr("Fecha o menu e continua a execução.")},
            {Command::save, tr("Salvar estado"), "F5", tr("Salva no slot rápido.")},
            {Command::load, tr("Carregar estado"), "F8", tr("Carrega o slot rápido.")},
            {Command::report, tr("Gerar relatório"), "F9", tr("Captura o estado de diagnóstico do jogo.")},
            {Command::keys, tr("Atalhos e teclas"), tr("Ver"), tr("Mostra o mapa de teclas ativo.")},
            {Command::ui_language, tr("Idioma do menu"), f1text::kLanguageNames[ui_language_index(g_draft.ui_language)],
             tr("Idioma dos menus do ReX. Valem depois de Aplicar."), true},
            {Command::quit, tr("Sair do jogo"), g_quit_armed ? tr("Confirme") : "", tr("Grava os seus saves antes de fechar.")},
        };
        if (!keymap::test_keys()) std::erase_if(v.rows, [](const auto &row) { return row.command == Command::save || row.command == Command::load; });
        break;
    }
    return v;
}

constexpr Page kDebugPages[] = {Page::debug_panel, Page::debug_image, Page::debug_level, Page::debug_player, Page::debug_world, Page::debug_create, Page::debug_models, Page::debug_log};

// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
void menu_paint(bool show_again) {
    if (show_again) g_menu_redraw = true;
    if (maximo::debug::g_on && maximo::models::just_entered()) {
        g_debug_open = true;
        g_debug_menu.tab = static_cast<int>(std::find(std::begin(kDebugPages), std::end(kDebugPages), Page::debug_models) - std::begin(kDebugPages));
        SDL_ShowCursor(SDL_ENABLE);
    }
    const bool sword_hud = !g_menu.is_open() && maximo::swordhud::showing();
    g_overlay_on = g_menu.is_open() || !g_note_text.empty() || (g_settings.fps && !g_fps_text.empty()) || maximo::debug::g_on || sword_hud;
    if (!g_overlay_on) {
        if (g_gpu_present) show_panel(nullptr);
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (g_menu.is_open()) {
        g_menu.draw(w, h, menu_view(w, h), g_menu_picture);
    } else if (maximo::debug::g_on && (g_debug_open || g_note_text.empty())) {
        if (g_debug_open) {
            auto panel = maximo::debug::panel(debug_changes());
            quickmenu::View v;
            debug_view(kDebugPages[g_debug_menu.tab], v);
            if (g_debug_menu.tab == 0) {
                v.rows.push_back({quickmenu::Command::report, tr("Gerar relatório"), "F9", tr("Imagem, save do momento, opções e últimos eventos.")});
                v.rows.push_back({quickmenu::Command::debug_reset, tr("Restaurar padrões de debug"), "", tr("Desfaz tudo o que foi mudado nesta aba.")});
            }
            if (kDebugPages[g_debug_menu.tab] == Page::debug_log) {  // the log takes the panel's place
                panel.lines = maximo::debug::events(g_debug_topic, 16);
                for (auto &line : panel.lines) line = line.substr(0, 88);
                if (panel.lines.empty()) panel.lines.push_back(tr("Nada registrado."));
                panel.ms.clear();
            }
            g_debug_menu.rows = std::move(v.rows);
            g_debug_menu.hover = std::min(g_debug_menu.hover, static_cast<int>(g_debug_menu.rows.size()) - 1);
            g_debug_menu.tabs = {tr("Painel"), tr("Imagem"), tr("Fase"), tr("Jogador"), tr("Mundo"), tr("Criar"), tr("Modelos"), tr("Registro")};
            const bool xbox = ps2::pad_icons::g_on;
            g_debug_menu.help = !g_debug_pad ? tr("F1 fecha. O jogo continua.")
                                             : std::string(tr("L1/R1: abas. Direcional: escolhe e muda.")) + (xbox ? " A: " : " X: ") + tr("ativa") + (xbox ? ". B: " : ". O: ") + tr("fecha") + ".";
            quickmenu::draw_debug(w, h, panel.lines, panel.ms, panel.target, g_menu_picture, &g_debug_menu);
        } else quickmenu::Menu::draw_note(w, h, g_settings.fps ? g_fps_text : "", g_menu_picture, false);  // closed, only what it draws in the scene stays
        if (const auto scene = maximo::debug::scene(); w > 0 && h > 0 && (!scene.lines.empty() || !scene.labels.empty())) {
            std::vector<quickmenu::Stroke> strokes;
            strokes.reserve(scene.lines.size());
            for (const auto &l : scene.lines) strokes.push_back({l.x0, l.y0, l.x1, l.y1, l.color});
            std::vector<quickmenu::Caption> captions;
            for (const auto &l : scene.labels) captions.push_back({l.x, l.y, l.text});
            quickmenu::draw_over_picture(w, h, ps2::widescreen(), strokes, captions, g_menu_picture);
        }
        if (g_menu_picture.rgba.empty() && !sword_hud) {
            g_overlay_on = false;
            if (g_gpu_present) show_panel(nullptr);
            return;
        }
    } else {
        const bool notice = !g_note_text.empty();
        quickmenu::Menu::draw_note(w, h, notice ? g_note_text : g_settings.fps ? g_fps_text : "", g_menu_picture, notice);
    }
    if (!g_menu.is_open()) maximo::swordhud::paint(w, h, ps2::widescreen(), g_settings.hud_size, g_menu_picture);
    if (g_menu_picture.rgba.empty()) {  // the HUD went away in between
        g_overlay_on = false;
        if (g_gpu_present) show_panel(nullptr);
        return;
    }
    const quickmenu::Picture &p = g_menu_picture;
    if (g_gpu_present) {
        show_panel(&p);
        return;
    }
    if (!g_renderer || p.rgba.empty()) return;
    if (!g_menu_texture || g_menu_texture_w != p.width || g_menu_texture_h != p.height) {
        if (g_menu_texture) SDL_DestroyTexture(g_menu_texture);
        // ABGR8888 is a packed format: red in the low byte of the 32-bit value, as the panel is made
        g_menu_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, p.width, p.height);
        if (g_menu_texture) SDL_SetTextureBlendMode(g_menu_texture, SDL_BLENDMODE_BLEND);
        g_menu_texture_w = p.width;
        g_menu_texture_h = p.height;
    }
    if (g_menu_texture) SDL_UpdateTexture(g_menu_texture, nullptr, p.rgba.data(), p.width * 4);
}

// the SDL renderer: the panel on top of the game's picture, in window pixels (the game's picture is drawn with a logical size)
void draw_menu_sdl() {
    if (!g_overlay_on || !g_menu_texture) return;
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(g_renderer, &lw, &lh);
    SDL_RenderSetLogicalSize(g_renderer, 0, 0);
    const SDL_Rect place{g_menu_picture.x, g_menu_picture.y, g_menu_picture.width, g_menu_picture.height};
    SDL_RenderCopy(g_renderer, g_menu_texture, nullptr, &place);
    if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
    g_menu_redraw = false;
    if (g_gpu_present) {
        if (const ps2::gs::Backend *b = ps2::gs::backend()) {
            b->present_again();
            return;
        }
#ifdef PS2_GPU
        ps2::gs::gpu::present_again();
#endif
        return;
    }
    if (!g_renderer || !g_texture) return;
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void open_menu(const char *why) {
    if (g_menu.is_open()) return;
    g_weapons.cancel();
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_draft = chosen_settings();
    g_draft.fullscreen = fullscreen();
    if (g_draft.aspect < 0 && ps2::widescreen()) g_draft.aspect = 1;  // the shape of this run, when it was not saved
    g_menu.open();
    if (maximo::options::wanted()) maximo::options::opened();
    g_game_ready = maximo::options::current(g_game_settings);
    static const bool sounds = f1sound::load();
    if (!sounds) std::fprintf(stderr, "[menu] the sounds of the game's OPTIONS are not on this disc: F1 makes none\n");
    f1sound::volume(g_game_ready ? g_game_settings.effects : 100);
    g_music_was = g_game_settings.music;
    if (g_menu_mouse_enabled) maximo::menu_mouse().cancel();
    g_page = Page::overview;
    g_quit_armed = false;
    g_key_capture = g_pad_capture = -1;
    for (int port = 0; port < 2; ++port) {
        const int y = g_pads[port] ? SDL_GameControllerGetAxis(g_pads[port], SDL_CONTROLLER_AXIS_LEFTY) : 0;
        g_stick_step[port] = y < -8000 ? -1 : y > 8000 ? 1 : 0;
    }
    g_menu_hold.store(true, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the pointer can click the entries
    SDL_ShowCursor(SDL_ENABLE);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint();
}

void close_menu(const char *why, maximo::options::Screen next = maximo::options::Screen::none) {
    if (!g_menu.is_open()) return;
    g_menu.close();
    maximo::options::closed(next);
    g_reset_fps_sample = true;
    g_debug_level = -1;
    maximo::debug::skip_frame();
    g_block_input[0] = g_block_input[1] = true;
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    SDL_ShowCursor(g_debug_open ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    f1sound::preview(false);
    g_music_gain = 1.0f;
    g_menu_hold.store(false, std::memory_order_release);
}

void close_menu_if_open(const char *why) { close_menu(why); }

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

void cancel_capture() {
    g_key_capture = g_pad_capture = -1;
    g_key_note.clear();
    menu_paint();
}

bool capture_event(const SDL_Event &e) {
    if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
        cancel_capture();
        return true;
    }
    if (g_key_capture >= 0) {
        int input = 0;
        switch (e.type) {
        case SDL_KEYDOWN: if (!e.key.repeat) input = e.key.keysym.scancode; break;
        case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
        case SDL_MOUSEWHEEL: input = e.wheel.y > 0 ? keymap::kWheelUp : e.wheel.y < 0 ? keymap::kWheelDown : 0; break;
        default: break;
        }
        if (input) {
            auto keys = rexsettings::keyboard(g_draft, g_legacy_keys);
            const auto uses = [&](int action) {
                const auto &v = keys.inputs[action];
                return std::find(v.begin(), v.end(), input) != v.end();
            };
            if (uses(keymap::Help) || uses(keymap::Menu)) {
                g_key_note = tr("Esta tecla está reservada a um atalho de keys.ini.");
            } else {
                std::vector<int> changed;
                if (keymap::assign_input(keys, g_key_capture, input, changed, g_key_note)) {
                    for (int action : changed) g_draft.keys[action] = keys.inputs[action];
                    g_key_capture = -1;
                }
            }
            menu_paint();
        }
    } else if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERAXISMOTION) {
        const auto id = e.type == SDL_CONTROLLERBUTTONDOWN ? e.cbutton.which : e.caxis.which;
        for (int port = 0; port < 2; ++port) {
            if (!g_pads[port] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[port])) != id) continue;
            int input = -1;
            if (e.type == SDL_CONTROLLERBUTTONDOWN) input = e.cbutton.button;
            else if (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                const int trigger = e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? 0 : 1;
                auto &ready = g_trigger_capture_ready[port][trigger];
                ready |= e.caxis.value <= kTriggerThreshold;
                if (ready && e.caxis.value > 12000) input = rexsettings::kLeftTrigger + trigger;
            }
            if (input >= 0) {
                if (rexsettings::assign_pad(g_draft.pad, g_pad_capture, input, g_key_note)) g_pad_capture = -1;
                menu_paint();
            }
            break;
        }
    }
    switch (e.type) {
    case SDL_KEYDOWN: case SDL_KEYUP: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL:
    case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION: return true;
    default: return false;
    }
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void update_game_volume() {
    f1sound::volume(g_game_settings.effects);
    // shortcut: music that was at 0 is heard only after F1 closes; send the volume to the sound program itself if that bothers anyone
    g_music_gain = g_music_was ? static_cast<float>(g_game_settings.music) / static_cast<float>(g_music_was) : 1.0f;
}

void menu_command(quickmenu::Selection choice) {
    using quickmenu::Command;
    const int step = choice.step;
    g_menu_did = choice.command;
    if (choice.command != Command::quit) g_quit_armed = false;
    switch (choice.command) {
    case Command::none: menu_paint(); return;
    case Command::apply:
        if (apply_preferences()) {
            close_menu("Apply settings");
            return;
        }
        break;
    case Command::cancel:
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        close_menu("Quick save");
        g_note_wanted = true;  // the answer ("Saved") is shown over the picture
        ps2::quick_request(ps2::QuickKey::save);
        return;
    case Command::load:
        close_menu("Quick load");
        g_note_wanted = true;
        ps2::quick_request(ps2::QuickKey::load);
        return;
    case Command::report:
        close_menu("F9");
        ps2::quick_request(ps2::QuickKey::report);
        return;
    case Command::renderer: cycle_renderer(step); break;
    case Command::scale:
        g_draft.scale = (internal_scale(g_draft) - 1 + step + 4) % 4 + 1;
        break;
    case Command::anisotropic: {
        int at = std::countr_zero(static_cast<unsigned>(g_draft.anisotropic));  // 1, 2, 4, 8, 16
        at = (at + step + 5) % 5;
        g_draft.anisotropic = 1 << at;
        break;
    }
    case Command::fullscreen: g_draft.fullscreen = !g_draft.fullscreen; break;
    case Command::sync: {
        const int count = immediate_present_available() ? 3 : 2;
        g_draft.sync = static_cast<Sync>((static_cast<int>(g_draft.sync) + step + count) % count);
        break;
    }
    case Command::fps: g_draft.fps = !g_draft.fps; break;
    case Command::scene_bars: g_draft.scene_bars = !g_draft.scene_bars; break;
    case Command::anti_aliasing:
        g_draft.anti_aliasing = static_cast<rexsettings::AntiAliasing>((static_cast<int>(g_draft.anti_aliasing) + step + 3) % 3);
        break;
    case Command::cas: g_draft.cas = !g_draft.cas; break;
    case Command::aspect:
        if (g_menu.is_open()) {
            g_draft.aspect = g_draft.aspect == 1 ? 0 : 1;
        } else {  // the Debug Menu's panel: at once, there is no Apply there
            auto p = chosen_settings();
            p.aspect = wants_wide(p) ? 0 : 1;
            if (!save_preferences(p)) break;
            maximo::menu_aspect_user_choice();
            apply_aspect();
        }
        break;
    case Command::fmv_aspect:
        g_draft.fmv_aspect = static_cast<rexsettings::MovieAspect>((static_cast<int>(g_draft.fmv_aspect) + step + 3) % 3);
        break;
    case Command::menu_aspect:
        g_draft.menu_aspect = static_cast<rexsettings::MenuAspect>((static_cast<int>(g_draft.menu_aspect) + step + 3) % 3);
        break;
    case Command::hud_size: g_draft.hud_size = std::clamp(g_draft.hud_size + 5 * step, 50, 150); break;
    case Command::cas_strength: g_draft.cas_strength = std::clamp(g_draft.cas_strength + 5 * step, 0, 100); break;
    case Command::ao_mode:
        g_draft.ao_mode = static_cast<ps2::rexao::Mode>((static_cast<int>(g_draft.ao_mode) + step + 3) % 3);
        break;
    case Command::ao_quality:
        g_draft.ao_quality = static_cast<ps2::rexao::Quality>((static_cast<int>(g_draft.ao_quality) + step + 3) % 3);
        break;
    case Command::ao_intensity:
        g_draft.ao_intensity = std::clamp(g_draft.ao_intensity + ps2::rexao::kIntensityStep * step, ps2::rexao::kIntensityMin, ps2::rexao::kIntensityMax);
        break;
    case Command::ao_radius:
        g_draft.ao_radius = std::clamp(g_draft.ao_radius + ps2::rexao::kRadiusStep * step, ps2::rexao::kRadiusMin, ps2::rexao::kRadiusMax);
        break;
    case Command::ao_temporal: g_draft.ao_temporal = !g_draft.ao_temporal; break;
    case Command::dyn_light: g_draft.dyn_light = !g_draft.dyn_light; break;
    case Command::effect_light: g_draft.effect_light = std::clamp(g_draft.effect_light + 5 * step, 0, 100); break;
    case Command::bloom_strength: g_draft.bloom_strength = std::clamp(g_draft.bloom_strength + 5 * step, 0, 100); break;
    case Command::color_grade_strength: g_draft.color_grade_strength = std::clamp(g_draft.color_grade_strength + 5 * step, 0, 100); break;
    case Command::fog: g_draft.fog = std::clamp(g_draft.fog + 5 * step, 0, 100); break;
    case Command::particles: g_draft.particles = std::clamp(g_draft.particles + 5 * step, 0, 100); break;
    case Command::water_reflection: g_draft.water_reflection = std::clamp(g_draft.water_reflection + 5 * step, 0, 100); break;
    case Command::bounce_light: g_draft.bounce_light = std::clamp(g_draft.bounce_light + 5 * step, 0, 100); break;
    case Command::depth_of_field: g_draft.depth_of_field = std::clamp(g_draft.depth_of_field + 5 * step, 0, 100); break;
    case Command::reset_lighting: {
        const ps2::rexao::Settings d;
        g_draft.ao_mode = d.mode;
        g_draft.ao_quality = d.quality;
        g_draft.ao_intensity = d.intensity;
        g_draft.ao_radius = d.radius;
        g_draft.ao_temporal = d.temporal;
        g_draft.dyn_light = false, g_draft.effect_light = 100, g_draft.depth_of_field = 0, g_draft.bounce_light = 50, g_draft.water_reflection = 50;
        g_draft.bloom_strength = g_draft.color_grade_strength = 60, g_draft.fog = g_draft.particles = 50;
        g_key_note = tr("Padrões da iluminação selecionados. Use Aplicar para salvar.");
        break;
    }
    case Command::keyboard:
    case Command::gamepad:
        g_page = choice.command == Command::keyboard ? Page::keyboard : Page::gamepad;
        g_menu.reset_selection();
        g_key_note.clear();
        break;
    case Command::key_edit:
        g_key_capture = choice.index;
        g_key_note.clear();
        break;
    case Command::pad_edit:
        g_pad_capture = choice.index;
        g_key_note.clear();
        for (int port = 0; port < 2; ++port)
            for (int t = 0; t < 2; ++t)
                g_trigger_capture_ready[port][t] = g_pads[port] && trigger_value(g_pads[port], rexsettings::kLeftTrigger + t) <= kTriggerThreshold;
        break;
    case Command::camera_mode:
        g_draft.camera_mode = g_draft.camera_mode == rexsettings::CameraMode::modern ? rexsettings::CameraMode::classic : rexsettings::CameraMode::modern;
        break;
    case Command::weapon_switch:
        g_draft.pad.weapon_switch = g_draft.pad.weapon_switch == WeaponSwitch::dpad ? WeaponSwitch::original : WeaponSwitch::dpad;
        break;
    case Command::deadzone:
        g_draft.pad.deadzone = std::clamp(g_draft.pad.deadzone + 5 * step, 0, 40);
        break;
    case Command::sensitivity:
        g_draft.pad.sensitivity = std::clamp(g_draft.pad.sensitivity + 10 * step, 50, 150);
        break;
    case Command::invert: g_draft.pad.invert[choice.index] = !g_draft.pad.invert[choice.index]; break;
    case Command::mouse_invert: g_draft.mouse_invert[choice.index] = !g_draft.mouse_invert[choice.index]; break;
    case Command::mouse_sensitivity: g_draft.mouse_sensitivity = std::clamp(g_draft.mouse_sensitivity + 10 * step, 20, 300); break;
    case Command::pad_icons: g_draft.pad.icons = static_cast<rexsettings::Icons>((3 + static_cast<int>(g_draft.pad.icons) + step) % 3); break;
    case Command::rumble: g_draft.pad.rumble = !g_draft.pad.rumble; break;
    case Command::reset_keys:
        g_draft.default_keys = true;
        g_draft.keys = {};
        g_draft.mouse_invert = {};
        g_draft.mouse_sensitivity = 100;
        g_key_note = tr("Teclado padrão selecionado. Use Aplicar para salvar.");
        break;
    case Command::reset_pad:
        g_draft.pad = {};
        g_key_note = tr("Gamepad padrão selecionado. Use Aplicar para salvar.");
        break;
    case Command::defaults: {
        const auto language = g_draft.ui_language;  // the menu keeps its language and Maximo his skin when the rest goes back to the defaults
        g_draft = {};
        g_draft.ui_language = language;
        g_draft.skin = chosen_settings().skin;
        g_draft.default_keys = true;
        g_draft.scale = kFactoryScale;
        if (ps2::aspect_switchable() && !ps2::g_options.aspect_forced) g_draft.aspect = 1;
        g_key_note = tr("Padrões selecionados. Use Aplicar para salvar.");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::ui_language:
        g_draft.ui_language = f1text::kLanguageCodes[(ui_language_index(g_draft.ui_language) + step + f1text::kLanguageCount) % f1text::kLanguageCount];
        break;
    case Command::game_sound: g_game_settings.mono = !g_game_settings.mono; maximo::options::change(g_game_settings); break;
    case Command::game_music:
    case Command::game_effects: {
        auto &volume = choice.command == Command::game_music ? g_game_settings.music : g_game_settings.effects;
        volume = std::clamp(volume + 5 * step, 0, 100);
        maximo::options::change(g_game_settings);
        update_game_volume();
        break;
    }
    case Command::game_vibration: g_game_settings.vibration = !g_game_settings.vibration; maximo::options::change(g_game_settings); break;
    case Command::game_defaults:
        if (maximo::options::defaults(g_game_settings)) maximo::options::change(g_game_settings);
        update_game_volume();
        break;
    case Command::game_adjust: close_menu("SCREEN ADJUST", maximo::options::Screen::adjust); return;
    case Command::game_tv: close_menu("TV ADJUST", maximo::options::Screen::tv); return;
    case Command::game_controls: close_menu("CONTROLS", maximo::options::Screen::controls); return;
    case Command::debug_menu: {
        auto p = chosen_settings();
        p.debug_menu = !p.debug_menu;
        if (!p.debug_menu) reset_debug();
        if (!save_preferences(p)) break;
        g_draft.debug_menu = p.debug_menu;
        maximo::debug::g_on = p.debug_menu;
        if (p.debug_menu) maximo::skin::choose(maximo::skin::chosen());  // the level's pack is read again, with the figure
        if (!p.debug_menu) g_debug_open = false;
        break;
    }
    case Command::sword_hud: {
        auto p = chosen_settings();
        p.sword_hud = !p.sword_hud;
        if (save_preferences(p)) maximo::swordhud::g_on = g_draft.sword_hud = p.sword_hud;
        break;
    }
    case Command::random_enemies: {
        auto p = chosen_settings();
        p.random_enemies = !p.random_enemies;
        if (save_preferences(p)) maximo::random::g_on = g_draft.random_enemies = p.random_enemies;
        break;
    }
    case Command::sword_drops: {
        auto p = chosen_settings();
        p.sword_drops = !p.sword_drops;
        if (save_preferences(p)) maximo::sword::turn(g_draft.sword_drops = p.sword_drops);
        break;
    }
    case Command::sword: maximo::sword::enchant(static_cast<maximo::sword::Element>((maximo::sword::element() + 1) % maximo::sword::kElementsCount)); break;
    case Command::debug_section: maximo::debug::g_sections ^= 1u << choice.index; break;
    case Command::debug_reset: reset_debug(); g_key_note = tr("Padrões de debug restaurados."); break;
    case Command::debug_hud: maximo::hud::g_hidden = !maximo::hud::g_hidden; break;
    case Command::debug_plain: {
        constexpr unsigned kEveryEffect = (1u << kEffectCount) - 1;
        compare_effects(g_effects_off == kEveryEffect ? 0 : kEveryEffect);
        break;
    }
    case Command::debug_effect: compare_effects(g_effects_off ^ (1u << choice.index)); break;
    case Command::debug_level: g_debug_level = (debug_level() + step + maximo::debug::kLevels) % maximo::debug::kLevels; break;
    case Command::debug_go:
    case Command::debug_again:
        if (choice.command == Command::debug_go) maximo::models::leave();
        maximo::debug::go_to_level(choice.command == Command::debug_go ? debug_level() : maximo::debug::now().level);
        close_menu("another level");
        return;
    case Command::debug_checkpoint:
        maximo::debug::restart_checkpoint();
        close_menu("the last checkpoint");
        return;
    case Command::debug_keep:
        maximo::debug::keep_place();
        g_key_note = tr("Posição guardada.");
        break;
    case Command::debug_return:
        maximo::debug::return_to_place();
        close_menu("the kept place");
        return;
    case Command::debug_god: maximo::debug::g_god = !maximo::debug::g_god; break;
    case Command::debug_item: {
        constexpr int kSteps[] = {200, 1, 100, 10, 1, 256};
        const auto item = static_cast<maximo::debug::Item>(choice.index);
        maximo::debug::set_item(item, maximo::debug::wanted(item) + step * kSteps[item]);
        break;
    }
    case Command::debug_weapon: {
        const auto now = maximo::debug::now();
        int weapon = g_debug_weapon >= 0 ? g_debug_weapon : now.weapon;
        if (!now.weapons || weapon < 0) break;
        do weapon = (weapon + step + 4) % 4;
        while (!(now.weapons & (1u << weapon)));
        g_debug_weapon = weapon;
        maximo::debug::leave_pause();
        break;
    }
    case Command::debug_freeze: maximo::debug::g_frozen = !maximo::debug::g_frozen; break;
    case Command::debug_step: maximo::debug::step(); break;
    case Command::debug_speed: {
        const int slow = maximo::debug::g_slow;  // 100, 50, 25 and 12%
        maximo::debug::g_slow = step > 0 ? std::max(1, slow / 2) : std::min(8, slow * 2);
        break;
    }
    case Command::debug_fly:
        maximo::debug::g_fly = !maximo::debug::g_fly;
        maximo::debug::g_fly_locked = false;
        g_weapons.cancel();
        break;
    case Command::debug_show: maximo::debug::g_show ^= 1u << choice.index; break;
    case Command::debug_group: {
        constexpr int n = static_cast<int>(maximo::debug::Group::kGroups);
        g_creation.group = static_cast<maximo::debug::Group>((static_cast<int>(g_creation.group) + step + n) % n);
        if (!in_group(g_creation.kind)) next_kind(1);
        break;
    }
    case Command::debug_kind: next_kind(step); break;
    case Command::debug_variant: {
        const int n = maximo::debug::kind_view(g_creation.kind, 0).variants;
        g_creation.variant = (g_creation.variant + step + n) % n;
        break;
    }
    case Command::debug_count: g_creation.count = std::clamp(g_creation.count + step, 1, 8); break;
    case Command::debug_where: g_creation.where = static_cast<maximo::debug::Where>((static_cast<int>(g_creation.where) + step + 3) % 3); break;
    case Command::debug_faces: g_creation.faces = !g_creation.faces; break;
    case Command::debug_parked: g_creation.parked = !g_creation.parked; break;
    case Command::debug_create: maximo::debug::create(g_creation.kind, g_creation.variant, g_creation.count, g_creation.where, g_creation.faces, g_creation.parked); break;
    case Command::debug_sword: g_debug_sword = (g_debug_sword - 1 + step + 4) % 4 + 1; break;
    case Command::debug_sword_put: maximo::sword::put_ahead(static_cast<maximo::sword::Element>(g_debug_sword)); break;
    case Command::debug_made: {
        const int n = std::max(1, static_cast<int>(maximo::debug::created().size()));
        g_creation.made = (g_creation.made + step + n) % n;
        break;
    }
    case Command::debug_remove: maximo::debug::remove_created(g_creation.made); break;
    case Command::debug_remove_all: maximo::debug::remove_created(-1); break;
    case Command::debug_skin: {
        constexpr int n = maximo::debug::kSkins + 1;  // and the game's own
        maximo::debug::set_skin((maximo::debug::skin() + 1 + step + n) % n - 1);
        break;
    }
    case Command::models_enter:
    case Command::models_load: maximo::models::enter(); close_menu("the room of models"); return;
    case Command::models_world: maximo::models::set_world(maximo::models::world() + step); break;
    case Command::models_kind: maximo::models::next_kind(step); break;
    case Command::models_model: maximo::models::next_model(step); break;
    case Command::models_motion: maximo::models::next_motion(step); break;
    case Command::models_turn: maximo::models::toggle_turn(); break;
    case Command::models_hide: maximo::models::hide(); break;
    case Command::skin: wear(maximo::skin::chosen() + step); break;
    case Command::skin_wear: maximo::models::hide(), wear(maximo::skin::choice_of(static_cast<std::uint32_t>(choice.index))); break;
    case Command::debug_topic: {
        constexpr int n = static_cast<int>(maximo::debug::Topic::kTopics);
        g_debug_topic = static_cast<maximo::debug::Topic>((static_cast<int>(g_debug_topic) + step + n) % n);
        break;
    }
    case Command::debug_enemies: maximo::debug::g_enemies_held = !maximo::debug::g_enemies_held; break;
    case Command::debug_all_items: maximo::debug::unlock_items(); close_menu("all the items"); return;
    case Command::debug_weapons: maximo::debug::unlock_weapons(); close_menu("all the weapons"); return;
    case Command::quit:
        if (!g_quit_armed) {
            g_quit_armed = true;
            break;
        }
        std::fprintf(stderr, "[menu] Quit the game: the memory card is written, the game ends\n");
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Quit the game");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return (k == SDL_SCANCODE_F1 && keymap::test_keys()) || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// the pointer in window pixels (events can be in the SDL renderer's logical units; the mouse state is not)
void menu_pointer(int &x, int &y) {
    int ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    x = x * pw / std::max(ww, 1);
    y = y * ph / std::max(wh, 1);
}

// the mouse over the game's own menus (host/maximo_menu_mouse.cpp): the pointer shows and clicks become pad pulses while one is up
void refresh_menu_pointer() {
    if (!g_menu_mouse_enabled) return;
    const bool show = maximo::menu_mouse().active() && !g_focus_suspended && !g_menu.is_open() && g_card.state.load() == 0 &&
                      (g_scripted || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS));
    if (show == g_menu_pointer) return;
    g_menu_pointer = show;
    if (!show) maximo::menu_mouse().cancel();
    if (!g_menu.is_open() && g_card.state.load() == 0) SDL_ShowCursor(show || g_debug_open ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
}

void post_menu_mouse(maximo::MenuMouse::Act act) {
    int x = 0, y = 0, pw = 0, ph = 0;
    menu_pointer(x, y);
    window_pixels(pw, ph);
    double fx = -1, fy = -1;
    maximo::MenuMouse::to_frame(x, y, pw, ph, pw, ph, ps2::widescreen(), fx, fy);  // outside the menu box the point hits nothing
    maximo::menu_mouse().post(act, fx, fy);
}

bool menu_mouse_event(const SDL_Event &e) {
    if ((e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) && (e.button.button == 0 || e.button.button > 32)) return false;
    if (e.type == SDL_MOUSEBUTTONUP) {
        const auto bit = Uint32{1} << (e.button.button - 1);
        const bool consumed = (g_menu_consumed_buttons & bit) != 0;
        g_menu_consumed_buttons &= ~bit;
        return consumed || g_menu_pointer;
    }
    if (!g_menu_pointer) return false;
    if (e.type == SDL_MOUSEBUTTONDOWN) {
        if (e.button.windowID != SDL_GetWindowID(g_window)) return false;
        g_menu_consumed_buttons |= Uint32{1} << (e.button.button - 1);
        if (e.button.button == SDL_BUTTON_LEFT) post_menu_mouse(maximo::MenuMouse::Act::left);
        return true;
    }
    if (e.type == SDL_MOUSEMOTION) post_menu_mouse(maximo::MenuMouse::Act::move);
    else if (e.type == SDL_MOUSEWHEEL && e.wheel.y != 0)
        post_menu_mouse(e.wheel.y > 0 ? maximo::MenuMouse::Act::wheel_up : maximo::MenuMouse::Act::wheel_down);
    return e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEWHEEL;
}

void debug_open(bool open, bool by_pad) {
    g_debug_open = open;
    g_debug_pad = by_pad;
    g_debug_menu.hover = open && by_pad ? 0 : -1;
    if (open) g_weapons.cancel();
    if (by_pad) g_block_input[0] = g_block_input[1] = true;  // until the buttons that did it are let go
    SDL_ShowCursor((open && !by_pad) || g_menu_pointer ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    menu_paint();
}

// The Debug Menu's panel by controller: L1 + R1 + Select, and then its own buttons.
bool debug_pad_event(const SDL_ControllerButtonEvent &e) {
    if (e.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || e.button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER || e.button == SDL_CONTROLLER_BUTTON_BACK) {
        auto *pad = SDL_GameControllerFromInstanceID(e.which);
        const auto held = [&](SDL_GameControllerButton b) { return pad && SDL_GameControllerGetButton(pad, b); };
        if (held(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) && held(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) && held(SDL_CONTROLLER_BUTTON_BACK)) {
            debug_open(!(g_debug_open && g_debug_pad), true);  // opened with F1, the controller only comes in
            return true;
        }
    }
    if (!g_debug_open || !g_debug_pad || !debug_button(e.button)) return false;
    auto &m = g_debug_menu;
    const int rows = static_cast<int>(m.rows.size()), tabs = static_cast<int>(std::size(kDebugPages));
    const int row = std::clamp(m.hover, -1, rows - 1);  // the rows come and go with the game
    const auto act = [&](int step, bool side) {
        if (row < 0 || !m.rows[row].enabled || (side && !m.rows[row].adjustable)) return;
        menu_command({m.rows[row].command, m.rows[row].index, step});
    };
    const auto tab = [&](int step) { m.tab = (m.tab + step + tabs) % tabs, m.hover = 0, menu_paint(); };
    const auto move = [&](int step) { if (rows) m.hover = row < 0 ? 0 : (row + step + rows) % rows, menu_paint(); };
    switch (e.button) {
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: tab(-1); break;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: tab(1); break;
    case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: act(-1, true); break;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: act(1, true); break;
    case SDL_CONTROLLER_BUTTON_A: act(1, false); break;
    case SDL_CONTROLLER_BUTTON_B: debug_open(false, true); break;
    default: break;
    }
    return true;
}

// F1 with the Debug Menu on: its panel over the running game takes the mouse.
bool debug_event(const SDL_Event &e) {
    if (!maximo::debug::g_on || g_menu.is_open() || g_focus_suspended) return false;
    if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F1) {
        debug_open(!g_debug_open, false);
        return true;
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN) return debug_pad_event(e.cbutton);
    if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F2 && maximo::debug::g_fly) {  // the free camera stays where it is and the controls go back to Maximo
        if (!e.key.repeat) maximo::debug::g_fly_locked = !maximo::debug::g_fly_locked;
        return true;
    }
    if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F3 && (maximo::debug::g_fly || maximo::debug::now().player || maximo::debug::now().scene)) {
        if (!e.key.repeat) menu_command({quickmenu::Command::debug_fly, 0, 1});
        return true;
    }
    if (!g_debug_open || (e.type != SDL_MOUSEMOTION && e.type != SDL_MOUSEBUTTONDOWN && e.type != SDL_MOUSEWHEEL)) return false;
    int x = e.button.x, y = e.button.y;  // of a test's click
    if (!g_scripted) menu_pointer(x, y);
    const auto &p = g_debug_menu;
    if (x < p.x || y < p.y || x >= p.x + p.w || y >= p.y + p.h) return !g_menu_pointer;  // the game's own menus keep the mouse
    const quickmenu::DebugMenu::Hit *hit = nullptr;
    for (const auto &h : g_debug_menu.hits)
        if (!hit && x >= h.x && y >= h.y && x < h.x + h.w && y < h.y + h.h) hit = &h;
    const int row = hit ? hit->row : -1;
    if (e.type == SDL_MOUSEMOTION) {
        if (const int now = std::max(row, -1); (hit || g_debug_menu.hover >= 0) && now != g_debug_menu.hover) g_debug_menu.hover = now, menu_paint();
        return true;
    }
    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button <= 32 && e.button.button) g_menu_consumed_buttons |= Uint32{1} << (e.button.button - 1);
    if (!hit) return true;
    int step = hit->step;
    if (e.type == SDL_MOUSEWHEEL) {
        if (row < 0 || !e.wheel.y || !g_debug_menu.rows[row].adjustable || quickmenu::is_switch(g_debug_menu.rows[row].command)) return true;
        step = e.wheel.y > 0 ? 1 : -1;
    } else if (e.button.button != SDL_BUTTON_LEFT) return true;
    if (row < 0) {
        g_debug_menu.tab = -1 - row;
        g_debug_menu.hover = -1;
        menu_paint();
        return true;
    }
    menu_command({g_debug_menu.rows[row].command, g_debug_menu.rows[row].index, step});
    return true;
}

bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    if (e.type == SDL_CONTROLLERBUTTONDOWN) g_menu_by_pad = true;
    else if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN) g_menu_by_pad = false;
    if (g_focus_suspended && (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP || e.type == SDL_MOUSEBUTTONDOWN ||
                              e.type == SDL_MOUSEBUTTONUP || e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEWHEEL ||
                              e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_CONTROLLERAXISMOTION)) return true;
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            open_menu((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode)).c_str());
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            if (e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) {
                open_menu("the controller's Guide button");
                return true;
            }
        }
        return false;
    }

    const auto move = [](int step) {
        g_quit_armed = false;
        g_key_note.clear();
        g_menu.move(step);
        menu_paint();
    };
    const auto tab = [](int step) {
        g_page = Page::overview;
        g_quit_armed = false;
        g_key_note.clear();
        g_menu.switch_tab(step);
        menu_paint();
    };
    const auto back = [](const char *why) {
        if (g_page == Page::overview) close_menu(why);
        else {
            g_page = Page::overview;
            g_menu.reset_selection();
            g_key_note.clear();
            menu_paint();
        }
    };
    // Keep the program's shortcuts reachable even while a row is capturing a binding.
    if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        const auto k = e.key.keysym.scancode;
        if (is_menu_key(k)) { close_menu("its key"); return true; }
        if (k == SDL_SCANCODE_F5 && keymap::test_keys()) { menu_command({Command::save}); return true; }
        if (k == SDL_SCANCODE_F8 && keymap::test_keys()) { menu_command({Command::load}); return true; }
        if (k == SDL_SCANCODE_F9) { menu_command({Command::report}); return true; }
        if (k == SDL_SCANCODE_F11) { toggle_fullscreen(); menu_paint(); return true; }
        if ((k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) && (e.key.keysym.mod & KMOD_CTRL) && g_key_capture < 0 && g_pad_capture < 0) {
            menu_command({Command::apply});
            return true;
        }
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) {
        close_menu("the Guide button");
        return true;
    }
    if (g_key_capture >= 0 || g_pad_capture >= 0) return capture_event(e);
    switch (e.type) {
    case SDL_KEYDOWN: {
        const auto k = e.key.keysym.scancode;
        switch (k) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move(-1); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move(1); break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: menu_command(g_menu.side(-1)); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: menu_command(g_menu.side(1)); break;
        case SDL_SCANCODE_TAB: if (!e.key.repeat) tab(e.key.keysym.mod & KMOD_SHIFT ? -1 : 1); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_E:
            if (!e.key.repeat) menu_command(g_menu.choose());
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: if (!e.key.repeat) back("Esc / Backspace"); break;
        default:
            if (!e.key.repeat && is_help_key(k)) menu_command({Command::keys});
            break;
        }
        return true;
    }
    case SDL_KEYUP: return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: menu_command(g_menu.side(-1)); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: menu_command(g_menu.side(1)); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: tab(-1); break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: tab(1); break;
        case SDL_CONTROLLER_BUTTON_A: menu_command(g_menu.choose()); break;
        case SDL_CONTROLLER_BUTTON_Y: menu_command({Command::apply}); break;
        case SDL_CONTROLLER_BUTTON_B: back("controller cancel"); break;
        case SDL_CONTROLLER_BUTTON_START: close_menu("Start"); break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP: return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            int &was = g_stick_step[g_pads[1] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[1])) == e.caxis.which ? 1 : 0];
            const int now = e.caxis.value < -20000 ? -1 : e.caxis.value > 20000 ? 1 : (std::abs(e.caxis.value) < 8000 ? 0 : was);
            if (now && now != was) move(now);
            was = now;
        }
        return true;
    case SDL_MOUSEMOTION: {
        int x = 0, y = 0;
        menu_pointer(x, y);
        const bool changed_button = g_menu.pointer_at(x, y, false);
        if ((e.motion.xrel || e.motion.yrel) && g_menu.select_at(x, y)) {
            g_quit_armed = false;
            g_key_note.clear();
            menu_paint();
        } else if (changed_button) menu_paint();
        return true;
    }
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT) {
            int x = 0, y = 0;
            menu_pointer(x, y);
            g_menu.pointer_at(x, y, true);
            const auto before = g_menu.tab();
            const auto choice = g_menu.click(x, y);
            if (g_menu.tab() != before) {
                g_page = Page::overview;
                g_key_note.clear();
            }
            menu_command(choice);
        }
        return true;
    case SDL_MOUSEBUTTONUP:
        if (e.button.button == SDL_BUTTON_LEFT && g_menu.release_pointer()) menu_paint();
        return true;
    case SDL_MOUSEWHEEL:
        if (e.wheel.y) move(e.wheel.y > 0 ? -1 : 1);
        return true;
    default: return false;
    }
}

// The sounds that the game's OPTIONS made: passing over an entry, choosing one, the effects volume.
bool menu_event_with_sound(const SDL_Event &e) {
    using quickmenu::Command;
    const bool was_open = g_menu.is_open();
    const auto tab = g_menu.tab();
    const int selected = g_menu.selected();
    g_menu_did = Command::none;
    const bool taken = menu_event(e);
    const bool open = g_menu.is_open();
    if (g_menu_did == Command::game_effects) {
        static Uint32 last = 0;  // the game leaves 15 frames between them
        if (const Uint32 now = SDL_GetTicks(); now - last >= 250) f1sound::play(f1sound::Sound::level), last = now;
    } else if (open != was_open || (g_menu_did != Command::none && g_menu_did != Command::game_music)) f1sound::play(f1sound::Sound::confirm);
    else if (open && (g_menu.tab() != tab || g_menu.selected() != selected)) f1sound::play(f1sound::Sound::move);
    f1sound::preview(open && g_menu.selected_command() == Command::game_effects);
    return taken;
}

void show_notice() {
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        g_notice_text = n.text;
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        if (g_note_wanted && n.kind > 0) {  // the answer to a save or load that the menu asked for: shown over the picture for a moment
            g_note_wanted = false;
            if (!g_menu.is_open()) {
                g_note_text = n.text;
                g_note_until = SDL_GetTicks() + 2500;
                menu_paint(false);
            }
        }
        if (n.kind == 2 && g_pipe) g_pipe->flush();  // the sound from before the load (the tone comes on top of the game's sound, so it stays)
        if (g_beep_on && n.kind > 0) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        if (!g_menu.is_open()) menu_paint(false);
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
// one event, took long (docs/hitches.md).
bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) return SDL_PollEvent(&e) != 0;
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    return got;
}

struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

void poll() {
    window_stage("window thread: starting a pass of poll()");
    if (!g_script.empty()) play_pad_script();
    ps2::quick_watchdog();
    take_key_card_answer();
    refresh_menu_pointer();
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        note_device(e);
        if (debug_event(e) || menu_event_with_sound(e) || (g_menu_mouse_enabled && menu_mouse_event(e))) continue;
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F11 && !e.key.repeat) toggle_fullscreen();
        // F1 the quick menu (menu_event), F5 quick save, F8 quick load, F9 "something is wrong here" (the game's own buttons: keys.ini,
        // host/keymap.cpp); a help key of the player's own shows the key card at once
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            if (e.key.keysym.scancode == SDL_SCANCODE_F5 && keymap::test_keys()) ps2::quick_request(ps2::QuickKey::save);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F8 && keymap::test_keys()) {
                if (g_menu_mouse_enabled) maximo::menu_mouse().cancel();
                ps2::quick_request(ps2::QuickKey::load);
            }
            else if (e.key.keysym.scancode == SDL_SCANCODE_F9) ps2::quick_request(ps2::QuickKey::report);
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && g_gpu_present) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (!g_scripted && e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            g_focus_suspended = e.window.event == SDL_WINDOWEVENT_FOCUS_LOST;
            g_block_input[0] = g_block_input[1] = true;
            if (g_focus_suspended) g_weapons.cancel();
            if (g_focus_suspended && g_menu.release_pointer() && g_menu.is_open()) menu_paint();
            if (g_focus_suspended && (g_key_capture >= 0 || g_pad_capture >= 0)) cancel_capture();
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            }
            refresh_menu_pointer();
            apply_mouse_mode();
        }
        if (e.type == SDL_MOUSEMOTION && SDL_GetRelativeMouseMode() == SDL_TRUE && maximo::debug::flying()) {
            maximo::debug::fly_mouse((mouse_inverted(0) ? -1.0f : 1.0f) * static_cast<float>(e.motion.xrel) * static_cast<float>(g_settings.mouse_sensitivity) / 100.0f,
                                     (mouse_inverted(1) ? -1.0f : 1.0f) * static_cast<float>(e.motion.yrel) * static_cast<float>(g_settings.mouse_sensitivity) / 100.0f);
            continue;
        }
        if (e.type == SDL_MOUSEMOTION && g_keys.mouse_stick) {
            g_mouse_sum_x += e.motion.xrel;
            g_mouse_sum_y += e.motion.yrel;
        }
        if (e.type == SDL_MOUSEMOTION && !g_keys.mouse_stick && SDL_GetRelativeMouseMode() == SDL_TRUE && !g_menu_pointer && !g_menu.is_open())
            maximo::camera::mouse_motion(mouse_inverted(0) ? -e.motion.xrel : e.motion.xrel, mouse_inverted(1) ? -e.motion.yrel : e.motion.yrel);  // dropped by the hook when a game menu is up
        if (e.type == SDL_MOUSEWHEEL) {
            // a turn of the wheel is a press of about a tenth of a second, which the game sees for a few frames
            (e.wheel.y > 0 ? g_wheel_up_until : g_wheel_down_until) = SDL_GetTicks() + 100;
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) {
            open_pad(e.cdevice.which);
            if (g_menu.is_open()) menu_paint();
        }
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
            close_pad(e.cdevice.which);
            if (g_menu.is_open()) {
                if (g_pad_capture >= 0 && !g_pads[0] && !g_pads[1]) cancel_capture();
                else menu_paint();
            }
        }
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
    }
    window_stage("reading the controllers");
    if (g_menu_consumed_buttons && !g_menu_pointer) g_menu_consumed_buttons &= SDL_GetMouseState(nullptr, nullptr);
    refresh_menu_pointer();
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    poll_port(0);
    poll_port(1);
    static std::uint64_t drawn = 0;
    if (maximo::debug::g_on && maximo::debug::g_show && !g_menu.is_open() && drawn != ps2::frames_run()) drawn = ps2::frames_run(), menu_paint();  // the lines follow the game
    int wide = 0, high = 0;
    window_pixels(wide, high);
    if (maximo::swordhud::due(wide, high, ps2::widescreen(), g_settings.hud_size) && !g_menu.is_open()) menu_paint(false);
    show_notice();
    if (maximo::options::wanted()) open_menu("OPTIONS in the game");
    static Uint32 next_step = 0;
    const bool step = g_menu.is_open() && g_menu.animated() && SDL_TICKS_PASSED(SDL_GetTicks(), next_step) &&
                      !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_MINIMIZED);
    const Uint32 step_began = SDL_GetTicks();
    if (step) menu_paint();
    if (g_menu_redraw) menu_show_again();
    if (step) next_step = SDL_GetTicks() + std::max<Uint32>(30, 2 * (SDL_GetTicks() - step_began));  // a slow PC gets fewer steps
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    static std::uint32_t seen_epoch = 0;
    const std::uint32_t epoch = ps2::aspect_epoch();
    const bool wide = ps2::widescreen();
    if (w != g_tex_w || h != g_tex_h) {
        if (g_texture) SDL_DestroyTexture(g_texture);
        g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
        g_tex_w = w;
        g_tex_h = h;
        seen_epoch = epoch - 1;  // the logical size follows below
    }
    if (epoch != seen_epoch) {  // the texture changed, or the screen shape did (ps2::request_widescreen)
        SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), static_cast<int>(w) * (wide ? 9 : 3) / (wide ? 16 : 4));
        seen_epoch = epoch;
    }
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void present() {
    if (g_gpu_present) {
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than kSteerMs is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

constexpr double kSteerMs = 90.0;  // the sound the clock-paced game keeps waiting for the device: enough that a device taking large blocks does not dip it under the stretcher's gap guard (~45 ms with a 20 ms frame), which would stretch the sound for no reason

// Waits until the performance counter reaches `target`: sleeps while more than 2 ms are left, then spins, for a frame edge within
// a few microseconds (SDL_Delay alone wakes up to a millisecond late, which is the unevenness this is meant to remove).
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / static_cast<double>(frequency);
        if (left_ms > 2.0) SDL_Delay(static_cast<Uint32>(left_ms - 1.5));
        else std::this_thread::yield();
    }
}

void pace() {
    if (no_limit()) return;
    static bool stuck = false;  // the device took no sound for a second; the clock paces the game until it takes some again
    if (g_audio && !audio_paced() && !stuck) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
        const double steer = std::clamp((g_pipe->queued_ms() - kSteerMs) / kSteerMs * 0.02, -0.01, 0.01);
        const auto period = static_cast<std::uint64_t>(frequency / (ps2::g_options.pal ? 50.0 : 60000.0 / 1001.0) * (1.0 + steer));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        // more than two frames behind (a load, a hold): start counting again from now rather than rushing to catch up
        if (g_last && now < g_last + 2 * period) {
            g_last += period;
            wait_until(g_last);
        } else {
            g_last = now;
        }
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        while (g_pipe->queued_ms() > 3.0 * kSteerMs && audio_seconds() - hold < 1.0) SDL_Delay(1);
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (audio_seconds() - hold >= 1.0) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
            stuck = true;
        }
        return;
    }
    if (g_audio && !(stuck && g_pipe->full())) {
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        while (g_pipe->full() && audio_seconds() - started < 1.0) SDL_Delay(1);  // at most a second: a stopped device must not hold the game
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (!stuck && waited >= 1.0) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        stuck = waited >= 1.0;
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const std::uint64_t period = ps2::g_options.pal ? frequency / 50 : frequency * 1001 / 60000;  // NTSC fields are 59.94 a second (system.cpp, frame_cycles)
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (g_last && now - g_last < period) {
        SDL_Delay(static_cast<Uint32>((period - (now - g_last)) * 1000 / frequency));
        g_last += period;
    } else {
        g_last = now;
    }
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    static std::uint64_t start = 0, frames = 0;
    static double cpu_start = 0.0, gpu_start = 0.0;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (static Uint32 painted = 0; maximo::debug::g_on && !g_menu.is_open() && SDL_GetTicks() - painted >= 100) {
        painted = SDL_GetTicks();
        menu_paint(false);
    }
    if (!start || g_reset_fps_sample) {
        g_reset_fps_sample = false;
        frames = 0;
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
    }
    ++frames;
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms();
    char title[192];
    const double queued = queued_ms();
    char stretched[40] = "";  // "audio 62 ms" is the game's sound waiting; when it is played slower, by how much
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    // CPU as the Task Manager shows it (share of the whole machine), then the cores' worth the threads used together
    const double cores = (cpu - cpu_start) / seconds;
    std::snprintf(title, sizeof title, "ps2-native-recomp  %.1f fps  CPU %.0f%% (%.1f cores)  GPU %.0f%%  RAM %.0f MB  audio %.0f ms%s", static_cast<double>(frames) / seconds,
                  cores * 100.0 / std::max(1u, std::thread::hardware_concurrency()), cores, (gpu - gpu_start) / (seconds * 10.0), resident_mb(), queued, stretched);
    g_speed_title = title;
    refresh_title();
    if (maximo::debug::g_on) {
        std::snprintf(title, sizeof title, "CPU %.0f%%  GPU %.0f%%  RAM %.0f MB", cores * 100.0 / std::max(1u, std::thread::hardware_concurrency()), (gpu - gpu_start) / (seconds * 10.0), resident_mb());
        maximo::debug::load(title);
        int w = 0, h = 0;
        window_pixels(w, h);
        const int scale = std::string_view(renderer_name()) == "CPU" ? 1 : g_scale_now;
        maximo::debug::system({"MaximoRex " + std::string(kBuildStamp),
                               std::string(renderer_name()) + "  " + std::to_string(640 * scale) + " x " + std::to_string(448 * scale) + "  >  " + std::to_string(w) + " x " + std::to_string(h) + (ps2::widescreen() ? "  16:9" : "  4:3"),
                               std::string(tr("Pacote de texturas")) + ": " + (ps2::os::env("PS2_TEX_PACK").empty() ? tr("Desligado") : tr("Ligado"))});
    }
    if (g_settings.fps && !g_menu.is_open()) {
        char fps[64];
        std::snprintf(fps, sizeof fps, "%.1f FPS   %.1f ms", frames / seconds, seconds * 1000.0 / frames);
        g_fps_text = fps;
        if (g_note_text.empty()) menu_paint(false);
    }
    start = now;
    frames = 0;
    cpu_start = cpu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog g_waits;

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, vector programs run by the slow interpreter, sound queued (ms).
struct FrameLog {
    std::FILE *file = nullptr;
    std::uint64_t last_counter = 0, last_prims = 0, last_interpreted = 0;
    double last_cpu = 0;
    FrameLog() {
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (!path.empty()) {
            file = ps2::os::open(path, "w");
            if (file) std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n");
        }
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn(), interpreted = ps2::vu1_interpreted_calls();
        if (last_counter)
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %llu %.0f\n", static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), static_cast<unsigned long long>(interpreted - last_interpreted), queued_ms);
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        last_interpreted = interpreted;
        if (ps2::frames_run() % 60 == 0) std::fflush(file);
    }
};
FrameLog g_frame_log;

// menu_aspect_vblank() and the art bit of the video options, together (both vblank hooks)
void menu_aspect_frame() {
    maximo::debug::frame();
    maximo::menu_aspect_vblank();
    const auto video = ps2::video_options();
    if (((video & ps2::kVideoMenuArt) != 0) != maximo::menu_aspect_art())
        ps2::set_video_options(video ^ ps2::kVideoMenuArt);
}

void on_vblank() {
    menu_aspect_frame();
    g_weapons.frame();
    if (g_menu_mouse_enabled) maximo::menu_mouse().observe();
    show_speed();
    poll();
    present();
    pace();
    if (g_frame_log.file) g_frame_log.frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open()) {  // the quick menu: this thread is the window's too, so it answers the window while the game waits
        const double since = audio_seconds();
        const bool music = maximo::options::music_playing();
        while (g_menu.is_open()) {
            poll();
            if (music && !no_limit()) ps2::run_sound_frame(), pace();
            else SDL_Delay(10);
        }
        if (g_pipe && !music) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_last = 0;
    }
}

// The quick menu with threads: the emulation thread waits here, at the end of its frame, until the menu closes.
void hold_for_menu() {
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    const double since = audio_seconds();
    const bool music = maximo::options::music_playing();
    while (g_menu_hold.load(std::memory_order_acquire)) {
        if (music && !no_limit()) ps2::run_sound_frame(), pace();
        else std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (g_pipe && !music) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_last = 0;
}

// PS2_AUDIO_DUMP=<file.wav>: the sound exactly as the stretcher hands it to the sound device (no silence where it ran short),
// PS2_AUDIO_HEARD=<file.wav>: what the speaker got, silence included. 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog g_pushlog;

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};
bool g_beep_running = false;

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    if (const int kind = g_beep_request.exchange(0)) {
        seq = kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    g_beep_running = seq != nullptr;
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                g_beep_running = false;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    g_pushlog.add(0, static_cast<int>(frames), now);
    if (const float gain = g_music_gain; gain != 1.0f) {
        static std::vector<std::int16_t> scaled;
        scaled.resize(frames * 2);
        for (std::size_t i = 0; i < scaled.size(); ++i) scaled[i] = static_cast<std::int16_t>(std::clamp(samples[i] * gain, -32768.0f, 32767.0f));
        g_pipe->push(scaled.data(), frames, now);
        return;
    }
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), [](std::int16_t *samples, std::size_t frames) {
        mix_beep(samples, frames);
        f1sound::mix(samples, frames);
        maximo::sword::mix(samples, frames);
    });
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    g_pushlog.add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->config().stretch ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    if (g_audio && g_pipe) {
        SDL_CloseAudioDevice(g_audio);  // the device thread stops here
        g_audio = 0;
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->config().stretch)
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        g_pushlog.write();
        g_dump.close();
        g_heard.close();
    }
}

}

const quickmenu::DebugMenu *debug_panel() { return g_debug_open ? &g_debug_menu : nullptr; }

void poll_input() { poll(); }

// upstream 3816081: loading what earlier runs compiled (main.cpp) and the shader compile at the graphics start can take long; Windows
// marks a window that takes no message for 5 s "not responding" and ends it with CFFFFFFF when clicked. The work runs on a helper
// thread (the emulation's big stack) while this thread lets SDL queue the window's events; a close request waits for run_window.
void while_window_answers(const std::function<void()> &work) {
    std::atomic<bool> finished{false};
    ps2::host::BigStackThread helper([&] {
        work();
        finished.store(true);
    });
    while (!finished.load()) {
        SDL_PumpEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    helper.join();
}

bool open_window(bool fullscreen) {
    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    g_scripted = !script.empty();
    if (g_scripted) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    g_settings_path = ps2::quick_folder("rex-settings.ini");
    g_settings = rexsettings::load(g_settings_path);
    maximo::debug::g_on = g_settings.debug_menu && ps2::g_options.replay_path.empty();
    maximo::swordhud::g_on = g_settings.sword_hud;
    maximo::random::g_on = g_settings.random_enemies && ps2::g_options.replay_path.empty();
    std::error_code none;
    if (const auto file = ps2::os::path(g_settings_path).parent_path() / "encantamentos" / "maximo1.bin"; std::filesystem::exists(file, none)) maximo::sword::g_file = ps2::os::utf8(file);
    maximo::sword::turn(g_settings.sword_drops && !maximo::sword::g_file.empty() && ps2::g_options.replay_path.empty());
    if (ps2::g_options.replay_path.empty()) maximo::skin::choose_id(g_settings.skin);
    if (const auto test = ps2::os::env("PS2_TEST_SKIN"); !test.empty()) maximo::skin::choose_id(std::atoi(test.c_str()));
    if (!ps2::os::env("PS2_TEST_SWORD").empty()) maximo::debug::unlock_items(), maximo::debug::unlock_weapons(), g_debug_weapon = 0, maximo::sword::turn(true), maximo::sword::enchant(static_cast<maximo::sword::Element>(std::atoi(ps2::os::env("PS2_TEST_SWORD").c_str()) % maximo::sword::kElementsCount));
    if (static const auto log = ps2::g_options.recent_log; log)  // F9's log.txt starts with what the Debug Menu knows
        ps2::g_options.recent_log = [](std::size_t lines) { return maximo::debug::report(debug_changes()) + log(lines); };
    apply_ui_language();
    maximo::menu_aspect_set(g_settings.menu_aspect);
    if (g_settings.texture_pack && ps2::os::env("PS2_TEX_PACK").empty()) {
        const std::string pack = ps2::os::utf8(ps2::os::path(g_settings_path).parent_path().parent_path() / "texturas");  // the ini is in <install>\saves
        std::error_code error;
        if (std::filesystem::is_directory(ps2::os::path(pack), error)) {
            ps2::os::set_env("PS2_TEX_PACK", pack);
            std::fprintf(stderr, "[texrep] texture_pack = on: %s\n", pack.c_str());
        } else {
            std::fprintf(stderr, "[texrep] texture_pack = on, but %s does not exist\n", pack.c_str());
        }
    }
    // The language of a modern boot build (host/maximo_boot.cpp): PS2_MAXIMO_LANGUAGE wins over rex-settings.ini.
    if (!g_settings.language.empty() && ps2::os::env("PS2_MAXIMO_LANGUAGE").empty()) ps2::os::set_env("PS2_MAXIMO_LANGUAGE", g_settings.language);
    load_keys();
    g_renderer_locked = !ps2::os::env("PS2_GS").empty() || !ps2::os::env("PS2_GPU_BACKEND").empty();
    g_scale_locked = !ps2::os::env("PS2_SCALE").empty();
    g_aniso_locked = !ps2::os::env("PS2_ANISO").empty();
    g_sync_locked = !ps2::os::env("PS2_PRESENT_MODE").empty();
    if (!g_renderer_locked) {
        if (g_settings.renderer == Renderer::cpu) {
            ps2::os::set_env("PS2_GS", "cpu");
        } else if (const char *name = ps2::gs::offered_backend()) {
            ps2::os::set_env("PS2_GS", name);
            if (g_settings.renderer != Renderer::automatic) ps2::os::set_env("PS2_GS_API", g_settings.renderer == Renderer::vulkan ? "vulkan" : "d3d12");
        }
    }
    if (!g_scale_locked) ps2::os::set_env("PS2_SCALE", std::to_string(internal_scale(g_settings)));
    if (!g_sync_locked && g_settings.sync != Sync::automatic) ps2::os::set_env("PS2_PRESENT_MODE", rexsettings::sync_word(g_settings.sync));
    if (!g_aniso_locked) ps2::os::set_env("PS2_ANISO", std::to_string(g_settings.anisotropic));
    g_aniso_now = static_cast<int>(std::bit_floor(static_cast<unsigned>(std::clamp(std::atoi(ps2::os::env("PS2_ANISO").c_str()), 1, 16))));
    g_scale_now = std::clamp(std::atoi(ps2::os::env("PS2_SCALE").c_str()), 1, 4);
    ps2::set_video_scale(static_cast<std::uint32_t>(g_scale_now));
    ps2::g_video_aniso = static_cast<std::uint32_t>(g_aniso_now);
    // The 'pace' line of keys.ini is read by the existing runtime pacing.
    if (!g_keys.pace.empty() && ps2::os::env("PS2_PACE").empty()) {
        ps2::os::set_env("PS2_PACE", g_keys.pace);
        ps2::os::set_env("PS2_PACE_FROM", g_keys_path);
    }
    if (ps2::aspect_switchable() && !ps2::g_options.aspect_forced) ps2::g_options.widescreen = g_settings.aspect != 0;
    fullscreen = fullscreen || g_settings.fullscreen;
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    if (!std::getenv("PS2_SDL_RENDERER")) flags |= SDL_WINDOW_METAL;
#endif
    const bool hidden = ps2::os::env("PS2_WINDOW_HIDDEN") == "1";  // for tests while somebody works on the PC: the window is never shown
    if (hidden) flags |= SDL_WINDOW_HIDDEN;
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    const int tall = hidden && ps2::os::env("PS2_WINDOW_TALL") == "1080" ? 1080 : 720;  // for tests: what a full screen shows
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, tall * (ps2::widescreen() ? 16 : 12) / 9, tall, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    if (!hidden) {
        SDL_ShowWindow(g_window);
        SDL_RaiseWindow(g_window);
    }
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (!hidden && SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        ShowWindow(static_cast<HWND>(wm_info.info.win.window), SW_SHOWNORMAL);
        SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    // PS2_AUDIO_STRETCH=0 plays the sound as it comes (silence where it runs short); PS2_AUDIO_STRETCH_MAX=<ratio> changes the limit
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    config.stretch = stretch != "0";
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    want.callback = audio_callback;
    g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_audio) {
        // SDL converts the 48000 Hz stereo queue to whatever the device itself runs at
        SDL_AudioSpec device{};
        char *name = nullptr;
        if (SDL_GetDefaultAudioInfo(&name, &device, 0) == 0)
            std::fprintf(stderr, "[audio] sound device %s (%s): %d Hz, %d channels; the game's sound is 48000 Hz stereo\n", name ? name : "?",
                         SDL_GetCurrentAudioDriver(), device.freq, device.channels);
        SDL_free(name);
        const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
        if (!dump.empty() && g_dump.open(dump)) {
            g_pipe->device_tap.on = true;
            std::fprintf(stderr, "[audio] writing the sound that goes to the device to %s\n", dump.c_str());
        }
        const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
        if (!heard.empty() && g_heard.open(heard)) {
            g_pipe->heard_tap.on = true;
            std::fprintf(stderr, "[audio] writing what the speaker plays (silence included) to %s\n", heard.c_str());
        }
        std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                          : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
        SDL_PauseAudioDevice(g_audio, 0);
        ps2::set_audio_sink(queue_audio);
    } else {
        std::fprintf(stderr, "[audio] no sound device: %s\n", SDL_GetError());
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    if (!g_pads[0] && !g_pads[1]) maximo::actions::show_keys(key_for_text);
    follow_pad(g_pads[0] ? g_pads[0] : g_pads[1]);
    SDL_ShowCursor(SDL_DISABLE);  // no pointer over the game (the title bar and the window's edge still show it)
    if (keymap::test_keys()) g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: OPTIONS%s%s on the keyboard, Guide on a controller\n",
                 keymap::test_keys() ? " or F1" : "", g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    apply_mouse_mode();
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

#ifdef PS2_MAXIMO_STYLE_SWITCH
bool maximo::weapon_equipment_point(ps2::Cpu &cpu, std::uint32_t depth) {
    return g_weapons.equipment_point(cpu, depth);
}
#endif

int run_window(const std::function<int()> &emulate) {
#ifdef _WIN32
    // upstream 3f20af6: the shader compile at the graphics start (37 s with FXC on a weak PC) must not stop the window answering.
    // wgpu's device, queue and pipelines may be made on any thread; the surface is still made below (attach_gpu), on this thread.
    while_window_answers([] { ps2::init_graphics(); });
    ps2::g_options.while_busy = while_window_answers;
#else
    ps2::init_graphics();
#endif
    g_gpu_present = attach_gpu();
    load_menu_art();
    std::fprintf(stderr, "[window] %s, GS %s %dx\n", !g_gpu_present ? "presenting through SDL" : ps2::gs::backend_on() ? "presented by PCSX2's renderer" : "presenting through WebGPU",
                 renderer_name(), std::string_view(renderer_name()) == "CPU" ? 1 : g_scale_now);
    if (!g_gpu_present && !create_renderer()) return 1;
    g_menu_mouse_enabled = maximo::MenuMouse::install();
    if (ps2::g_options.replay_path.empty()) maximo::options::attach();
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        // The game runs on this thread, so while it waits for a live translation (15 to 35 s) it must still take the window's messages, or
        // Windows marks the window "not responding" and ends the program when it is clicked (ee_live.cpp, while_pumping).
        ps2::g_options.keep_alive = [] { poll(); };
        const int result = emulate();
        ps2::gs::close_backend();  // before its window and the libraries under it go
        finish_audio();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return result;
    }
    ps2::g_options.on_vblank = [] {
        menu_aspect_frame();
        g_weapons.frame();
        if (g_menu_mouse_enabled) maximo::menu_mouse().observe();
        const auto t0 = WaitLog::Clock::now();
        ps2::post_present();
        const auto t1 = WaitLog::Clock::now();
        pace();
        hold_for_menu();
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (g_frame_log.file)
            g_frame_log.frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), queued_ms());
        if (g_waits.on) {
            g_waits.post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            g_waits.sound += WaitLog::ms(t1);
            g_waits.emulation_frame();
        }
    };
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    // REX_SCALE_AT=<frame>,<scale>[x<anisotropic>][,<frame>,<scale>...]: the F1 change of internal resolution (and filter) without the menu (tests)
    std::vector<std::array<int, 3>> scale_at;
    for (std::stringstream list(ps2::os::env("REX_SCALE_AT")); list.good();) {
        std::string item;
        std::getline(list, item, ',');
        int frame = std::atoi(item.c_str()), scale = 0, aniso = 0;
        std::getline(list, item, ',');
        if (std::sscanf(item.c_str(), "%dx%d", &scale, &aniso) >= 1) scale_at.push_back({frame, scale, aniso});
    }
    while (!done.load()) {
        if (!scale_at.empty() && static_cast<int>(ps2::frames_run()) >= scale_at[0][0]) {
            change_scale(std::clamp(scale_at[0][1], 1, 4), scale_at[0][2] ? scale_at[0][2] : g_aniso_now);
            scale_at.erase(scale_at.begin());
        }
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
            const auto p0 = WaitLog::Clock::now();
            poll();
            const double p_ms = WaitLog::ms(p0);
            if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
        } else {
            poll();
        }
        window_stage("drawing the pictures of the emulation (render_pending)");
        if (!g_waits.on) {
            if (ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle) {
                window_stage("waiting for the emulation to post work (wait_render_work)");
                ps2::wait_render_work(4);
            }
            continue;
        }
        const auto t0 = WaitLog::Clock::now();
        const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle;
        const auto t1 = WaitLog::Clock::now();
        if (idle) {
            window_stage("waiting for the emulation to post work (wait_render_work)");
            ps2::wait_render_work(4);
        }
        g_waits.working.store(g_waits.working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
        if (idle) g_waits.idle.store(g_waits.idle.load() + WaitLog::ms(t1));
    }
    emulation.join();
    ps2::gs::close_backend();
    ps2::flush_memory_card();
    finish_audio();
#ifdef __APPLE__
    destroy_metal_view();
#endif
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    std::fflush(nullptr);
    std::_Exit(result);
}
