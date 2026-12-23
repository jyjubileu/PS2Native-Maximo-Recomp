#pragma once

#include "keymap.hpp"
#include "ps2/rexao.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include <SDL.h>

namespace rexsettings {

enum class Renderer { automatic, d3d12, vulkan, cpu };
enum class Sync { automatic, fifo, immediate };
enum class AntiAliasing { off, fxaa, smaa };
enum class MovieAspect { stretch, pillarbox, zoom };  // films (IPU) in a 16:9 game
enum class MenuAspect { stretch, pillarbox, art };  // menus shown 4:3 in a 16:9 game
enum class CameraMode { classic, modern };  // F1: "Câmera"
enum class WeaponSwitch { original, radial, dpad };

constexpr int kLeftTrigger = SDL_CONTROLLER_BUTTON_MAX, kRightTrigger = kLeftTrigger + 1;
constexpr int kPadButtons = 16;

struct Pad {
    // SDL inputs in the order of the PS2 pad bits.
    std::array<int, kPadButtons> buttons = {
        SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_START,
        SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
        kLeftTrigger, kRightTrigger, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
        SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_X,
    };
    int weapon_wheel = -1;  // physical button without an assigned game action
    WeaponSwitch weapon_switch = WeaponSwitch::original;
    int deadzone = 0;
    int sensitivity = 100;
    std::array<bool, 4> invert{};  // LX, LY, RX, RY.
    bool rumble = true;
};

struct Preferences {
    Renderer renderer = Renderer::automatic;
    Sync sync = Sync::automatic;
    int scale = 0;      // 0 uses the value from keys.ini, then the runtime default.
    int anisotropic = 1;  // 1 = off, 2, 4, 8 or 16
    int sharp_2d = -1;  // -1 uses the value from keys.ini.
    int look = -1;
    bool fullscreen = false;
    bool fps = false;
    bool current_field = false;
    bool align_fields = false;
    bool motion_fields = false;
    bool dual_motion_fields = true;
    AntiAliasing anti_aliasing = AntiAliasing::off;
    bool cas = false;
    int cas_strength = 30;
    bool area_reduction = false;
    bool sharp_reduction = true;  // stage 11B: sharpen a reduced picture with the sharp look (F1: "Nitidez na redução")
    MovieAspect fmv_aspect = MovieAspect::pillarbox;  // F1: "Vídeos em 16:9"
    MenuAspect menu_aspect = MenuAspect::stretch;  // F1: "Menus em 16:9"
    CameraMode camera_mode = CameraMode::classic;  // F1: "Câmera"; PS2_CAMERA=modern|classic wins
    std::array<bool, 2> mouse_invert{};  // X, Y of the mouse that turns the camera (F1: "Inverter câmera do mouse")
    bool texture_pack = false;  // PCSX2 pack in <install>\texturas (next to saves\, where the ini is); read only when the game opens
    // ReX Lighting (experimental SSAO from the game's depth); defaults come from ps2::rexao::Settings (off).
    ps2::rexao::Mode ao_mode = ps2::rexao::Settings{}.mode;
    ps2::rexao::Quality ao_quality = ps2::rexao::Settings{}.quality;
    int ao_intensity = ps2::rexao::Settings{}.intensity;
    int ao_radius = ps2::rexao::Settings{}.radius;
    ps2::rexao::Debug ao_debug = ps2::rexao::Settings{}.debug;
    bool ao_temporal = ps2::rexao::Settings{}.temporal;  // REX-LIGHTING-15 (F1: "Filtragem temporal")
    bool dyn_light = false;  // LUZ-01 (F1: "Iluminação dinâmica")
    bool bloom = true, color_grade = true;  // LUZ-RT2 round 6 (F1: "Brilho suave", "Correção de cor"): only drawn with dyn_light on
    int aspect = -1;  // -1 not chosen (4:3), 0 4:3, 1 16:9: only a build that can change the shape in play uses it
    std::string ui_language = "pt-BR";  // F1 menu language (f1text codes); PS2_UI_LANGUAGE wins; the launcher writes it too
    std::string language;  // empty: not chosen; english, french, spanish, german or italian (only a modern boot build uses it)
    bool default_keys = false;
    std::array<std::optional<std::vector<int>>, keymap::kChangeableCount> keys;
    Pad pad;
};

Preferences load(const std::string &path);
bool save(const std::string &path, const Preferences &preferences, std::string &why);
const char *renderer_word(Renderer renderer);
const char *sync_word(Sync sync);
keymap::Config keyboard(const Preferences &preferences, const keymap::Config &base);
const char *ps2_button_label(int bit);
std::string pad_input_name(int input);
bool assign_weapon_wheel(Pad &pad, int input, std::string &message);
bool weapon_wheel_button(const Pad &pad, int input);
bool assign_pad(Pad &pad, int bit, int input, std::string &message);
std::uint8_t stick_value(int raw, const Pad &pad, int axis);
void left_stick_values(int raw_x, int raw_y, const Pad &pad, std::uint8_t &x, std::uint8_t &y);

}  // namespace rexsettings
