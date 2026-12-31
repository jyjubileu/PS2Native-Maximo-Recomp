#include "settings.hpp"

#include "f1_text.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string_view>
#include <utility>

namespace rexsettings {
namespace {

constexpr const char *kRenderers[] = {"auto", "dx12", "vulkan", "cpu"};
constexpr const char *kSync[] = {"auto", "fifo", "immediate"};
constexpr const char *kAntiAliasing[] = {"off", "fxaa", "smaa"};
constexpr const char *kMovieAspects[] = {"stretch", "pillarbox", "zoom"};
constexpr const char *kMenuAspects[] = {"stretch", "pillarbox", "art"};
constexpr const char *kCameraModes[] = {"classic", "modern"};
constexpr const char *kAoModes[] = {"off", "ssao", "gtao"};
constexpr const char *kAoQualities[] = {"low", "medium", "high"};
constexpr const char *kIcons[] = {"auto", "xbox", "playstation"};
constexpr const char *kWeaponSwitches[] = {"original", "dpad"};
constexpr const char *kPadKeys[] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                   "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
constexpr const char *kPadLabels[] = {"Select", "L3", "R3", "Start", "Direcional cima", "Direcional direita", "Direcional baixo",
                                     "Direcional esquerda", "L2", "R2", "L1", "R1", "Triângulo", "Círculo", "X", "Quadrado"};
constexpr const char *kAxes[] = {"invert_lx", "invert_ly", "invert_rx", "invert_ry", "invert_first_x", "invert_first_y"};

std::string_view trim(std::string_view s) {
    const auto a = s.find_first_not_of(" \t\r");
    if (a == s.npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

bool number(std::string_view s, int min, int max, int &out) {
    if (s.empty()) return false;
    int value = 0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (error != std::errc{} || end != s.data() + s.size() || value < min || value > max) return false;
    out = value;
    return true;
}

bool flag(std::string_view s, bool &out) {
    if (s != "on" && s != "off") return false;
    out = s == "on";
    return true;
}

template <class E, std::size_t N>
bool option(std::string_view s, const char *const (&words)[N], E &out) {
    for (std::size_t i = 0; i < N; ++i) {
        if (s != words[i]) continue;
        out = static_cast<E>(i);
        return true;
    }
    return false;
}

bool valid_pad_input(int input) {
    return input >= SDL_CONTROLLER_BUTTON_A && input <= kRightTrigger && input != SDL_CONTROLLER_BUTTON_GUIDE;
}

const char *pad_word(int input) {
    if (input == kLeftTrigger) return "lefttrigger";
    if (input == kRightTrigger) return "righttrigger";
    return SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(input));
}

int pad_input(std::string_view word) {
    for (int i = SDL_CONTROLLER_BUTTON_A; i <= kRightTrigger; ++i) {
        if (!valid_pad_input(i)) continue;
        const auto *name = pad_word(i);
        if (name && word == name) return i;
    }
    return -1;
}

bool read_key(Preferences &p, std::string_view key, std::string_view value) {
    for (int action = 0; action < keymap::kChangeableCount; ++action) {
        if (key != keymap::action_name(action)) continue;
        std::vector<int> inputs;
        while (true) {
            if (value.empty()) break;
            const auto comma = value.find(',');
            int input = 0;
            const auto token = trim(value.substr(0, comma));
            if (!number(token, 1, keymap::kWheelDown, input) || keymap::is_reserved(input) ||
                (input >= SDL_NUM_SCANCODES && !(input >= keymap::kMouseLeft && input <= keymap::kMouseX2) &&
                 input != keymap::kWheelUp && input != keymap::kWheelDown)) return false;
            if (std::find(inputs.begin(), inputs.end(), input) == inputs.end()) inputs.push_back(input);
            if (comma == value.npos) break;
            value.remove_prefix(comma + 1);
        }
        p.keys[action] = std::move(inputs);
        return true;
    }
    return false;
}

bool read_pad(Pad &pad, std::string_view key, std::string_view value) {
    if (key == "weapon_wheel" || key == "l2_mode" || (key == "weapon_switch" && value == "radial")) return true;  // the weapon wheel of older versions: as on the PS2
    if (key == "weapon_switch") return option(value, kWeaponSwitches, pad.weapon_switch);
    if (key == "icons") return option(value, kIcons, pad.icons);
    if (key == "deadzone") return number(value, 0, 40, pad.deadzone);
    if (key == "sensitivity") return number(value, 50, 150, pad.sensitivity);
    if (key == "left_reference_gain") {  // the 133% option before the square left stick; launcher 0.6.0 still writes it
        bool ignored = false;
        return flag(value, ignored);
    }
    if (key == "rumble") return flag(value, pad.rumble);
    for (int i = 0; i < static_cast<int>(std::size(kAxes)); ++i)
        if (key == kAxes[i]) return flag(value, pad.invert[i]);
    for (int bit = 0; bit < kPadButtons; ++bit) {
        if (key != kPadKeys[bit]) continue;
        const int input = pad_input(value);
        if (!valid_pad_input(input)) return false;
        pad.buttons[bit] = input;
        return true;
    }
    return false;
}

bool read_option(Preferences &p, std::string_view key, std::string_view value) {
    if (key == "renderer") return option(value, kRenderers, p.renderer);
    if (key == "sync") return option(value, kSync, p.sync);
    if (key == "scale") return number(value, 0, 4, p.scale);
    if (key == "anisotropic") {
        int taps = 0;
        if (!number(value, 1, 16, taps) || (taps & (taps - 1))) return false;
        p.anisotropic = taps;
        return true;
    }
    if (key == "fullscreen") return flag(value, p.fullscreen);
    if (key == "fps") return flag(value, p.fps);
    if (key == "scene_bars") return flag(value, p.scene_bars);
    // Picture choices of older versions: accepted and dropped, the presentation picks the clean picture by itself.
    if (key == "sharp_2d" || key == "look" || key == "current_field" || key == "align_fields" || key == "motion_fields" ||
        key == "dual_motion_fields" || key == "area_reduction" || key == "sharp_reduction") return true;
    if (key == "anti_aliasing") return option(value, kAntiAliasing, p.anti_aliasing);
    if (key == "fmv_aspect") return option(value, kMovieAspects, p.fmv_aspect);
    if (key == "menu_aspect") return option(value, kMenuAspects, p.menu_aspect);
    if (key == "skin") return number(value, 0, 0xFFFF, p.skin);
    if (key == "debug_menu") return flag(value, p.debug_menu);
    if (key == "sword_hud") return flag(value, p.sword_hud);
    if (key == "random_enemies") return flag(value, p.random_enemies);
    if (key == "sword_drops") return flag(value, p.sword_drops);
    if (key == "hud_size") return number(value, 50, 150, p.hud_size);
    if (key == "camera_mode") return option(value, kCameraModes, p.camera_mode);
    if (key == "mouse_invert_x") return flag(value, p.mouse_invert[0]);
    if (key == "mouse_invert_y") return flag(value, p.mouse_invert[1]);
    if (key == "mouse_invert_first_x") return flag(value, p.mouse_invert[2]);
    if (key == "mouse_invert_first_y") return flag(value, p.mouse_invert[3]);
    if (key == "mouse_sensitivity") return number(value, 20, 300, p.mouse_sensitivity);
    if (key == "texture_pack") return flag(value, p.texture_pack);
    if (key == "cas") return flag(value, p.cas);
    if (key == "cas_strength" || key == "bloom_strength" || key == "color_grade_strength" || key == "fog" || key == "particles" || key == "effect_light" || key == "depth_of_field" || key == "bounce_light" || key == "water_reflection") {
        int percent = 0;
        if (!number(value, 0, 100, percent)) return false;
        (key == "cas_strength" ? p.cas_strength : key == "bloom_strength" ? p.bloom_strength : key == "fog" ? p.fog : key == "particles" ? p.particles : key == "effect_light" ? p.effect_light : key == "depth_of_field" ? p.depth_of_field : key == "bounce_light" ? p.bounce_light : key == "water_reflection" ? p.water_reflection : p.color_grade_strength) = (percent + 2) / 5 * 5;
        return true;
    }
    if (key == "ao_mode") return option(value, kAoModes, p.ao_mode);
    if (key == "ao_quality") return option(value, kAoQualities, p.ao_quality);
    if (key == "ao_intensity") return number(value, ps2::rexao::kIntensityMin, ps2::rexao::kIntensityMax, p.ao_intensity);
    if (key == "ao_radius") return number(value, ps2::rexao::kRadiusMin, ps2::rexao::kRadiusMax, p.ao_radius);
    if (key == "ao_debug") return true;  // a test view of older versions: accepted and dropped
    if (key == "ao_temporal") return flag(value, p.ao_temporal);
    if (key == "dyn_light") return flag(value, p.dyn_light);
    if (key == "bloom" || key == "color_grade") return true;  // switches of the test versions, never released: the strengths alone, 0 = off
    if (key == "language") {
        static constexpr const char *kLanguages[] = {"english", "french", "spanish", "german", "italian", "portuguese"};
        if (std::find(std::begin(kLanguages), std::end(kLanguages), value) == std::end(kLanguages)) return false;
        p.language = value;
        return true;
    }
    if (key == "ui_language") {
        const auto *end = std::end(f1text::kLanguageCodes);
        if (std::find(std::begin(f1text::kLanguageCodes), end, value) == end) return false;
        p.ui_language = value;
        return true;
    }
    if (key == "aspect") {
        if (value != "4:3" && value != "16:9") return false;
        p.aspect = value == "16:9" ? 1 : 0;
        return true;
    }
    if (key == "default_keys") return flag(value, p.default_keys);
    if (key == "key.roll" || key == "key.rage") return true;  // keys of older versions for moves this game does not have
    if (key.starts_with("key.")) return read_key(p, key.substr(4), value);
    if (key.starts_with("pad.")) return read_pad(p.pad, key.substr(4), value);
    return false;
}

}  // namespace

const char *renderer_word(Renderer renderer) { return kRenderers[static_cast<int>(renderer)]; }
const char *sync_word(Sync sync) { return kSync[static_cast<int>(sync)]; }

Preferences load(const std::string &path) {
    Preferences preferences;
    std::FILE *file = ps2::os::open(path, "rb");
    if (!file) return preferences;
    std::string text;
    char buffer[4096];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, file)) > 0;) {
        text.append(buffer, n);
        if (text.size() > 64 * 1024) break;
    }
    const bool failed = std::ferror(file) != 0 || text.size() > 64 * 1024;
    std::fclose(file);
    if (failed) {
        std::fprintf(stderr, "[settings] cannot read %s; using defaults\n", path.c_str());
        return preferences;
    }
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
    std::istringstream lines(text);
    int line_number = 0;
    for (std::string line; std::getline(lines, line);) {
        ++line_number;
        const auto content = trim(std::string_view(line).substr(0, line.find('#')));
        if (content.empty()) continue;
        const auto delimiter = content.find('=');
        const auto key = trim(content.substr(0, delimiter));
        if (delimiter == content.npos || !read_option(preferences, key, trim(content.substr(delimiter + 1)))) {
            std::fprintf(stderr, "[settings] %s:%d: ignored invalid setting\n", path.c_str(), line_number);
            continue;
        }
    }
    auto ordered = preferences.pad.buttons;
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        preferences.pad.buttons = Pad{}.buttons;
        std::fprintf(stderr, "[settings] duplicate pad inputs; using the default pad layout\n");
    }
    std::fprintf(stderr, "[settings] loaded %s\n", path.c_str());
    return preferences;
}

bool save(const std::string &path, const Preferences &p, std::string &why) {
    if (path.empty()) {
        why = "settings path is empty";
        return false;
    }
    std::error_code error;
    const auto dir = ps2::os::path(path).parent_path();
    if (!dir.empty()) std::filesystem::create_directories(dir, error);
    if (error) {
        why = "cannot create settings folder: " + error.message();
        return false;
    }
    ps2::os::FileLock lock;
    bool busy = false;
    if (!lock.take(path + ".lock", busy, why)) {
        if (busy) why = "settings are being saved by another process";
        return false;
    }
    std::ostringstream out;
    out << "# Maximo Rex Settings\n"
        << "renderer = " << renderer_word(p.renderer) << '\n'
        << "sync = " << sync_word(p.sync) << '\n'
        << "scale = " << p.scale << '\n'
        << "anisotropic = " << p.anisotropic << '\n'
        << "fullscreen = " << (p.fullscreen ? "on" : "off") << '\n'
        << "fps = " << (p.fps ? "on" : "off") << '\n'
        << "scene_bars = " << (p.scene_bars ? "on" : "off") << '\n'
        << "anti_aliasing = " << kAntiAliasing[static_cast<int>(p.anti_aliasing)] << '\n'
        << "fmv_aspect = " << kMovieAspects[static_cast<int>(p.fmv_aspect)] << '\n'
        << "menu_aspect = " << kMenuAspects[static_cast<int>(p.menu_aspect)] << '\n'
        << "skin = " << p.skin << '\n'
        << "debug_menu = " << (p.debug_menu ? "on" : "off") << '\n'
        << "sword_hud = " << (p.sword_hud ? "on" : "off") << '\n'
        << "random_enemies = " << (p.random_enemies ? "on" : "off") << '\n'
        << "sword_drops = " << (p.sword_drops ? "on" : "off") << '\n'
        << "hud_size = " << p.hud_size << '\n'
        << "camera_mode = " << kCameraModes[static_cast<int>(p.camera_mode)] << '\n'
        << "mouse_invert_x = " << (p.mouse_invert[0] ? "on" : "off") << '\n'
        << "mouse_invert_y = " << (p.mouse_invert[1] ? "on" : "off") << '\n'
        << "mouse_invert_first_x = " << (p.mouse_invert[2] ? "on" : "off") << '\n'
        << "mouse_invert_first_y = " << (p.mouse_invert[3] ? "on" : "off") << '\n'
        << "mouse_sensitivity = " << p.mouse_sensitivity << '\n'
        << "texture_pack = " << (p.texture_pack ? "on" : "off") << '\n'
        << "cas = " << (p.cas ? "on" : "off") << '\n'
        << "cas_strength = " << p.cas_strength << '\n'
        << "ao_mode = " << kAoModes[static_cast<int>(p.ao_mode)] << '\n'
        << "ao_quality = " << kAoQualities[static_cast<int>(p.ao_quality)] << '\n'
        << "ao_intensity = " << p.ao_intensity << '\n'
        << "ao_radius = " << p.ao_radius << '\n'
        << "ao_temporal = " << (p.ao_temporal ? "on" : "off") << '\n'
        << "dyn_light = " << (p.dyn_light ? "on" : "off") << '\n'
        << "bloom_strength = " << p.bloom_strength << '\n'
        << "color_grade_strength = " << p.color_grade_strength << '\n'
        << "fog = " << p.fog << '\n'
        << "particles = " << p.particles << '\n'
        << "effect_light = " << p.effect_light << '\n'
        << "depth_of_field = " << p.depth_of_field << '\n'
        << "bounce_light = " << p.bounce_light << '\n'
        << "water_reflection = " << p.water_reflection << '\n'
        << "default_keys = " << (p.default_keys ? "on" : "off") << '\n';
    if (p.aspect >= 0) out << "aspect = " << (p.aspect ? "16:9" : "4:3") << '\n';
    out << "ui_language = " << p.ui_language << '\n';
    if (!p.language.empty()) out << "language = " << p.language << '\n';
    if (std::any_of(p.keys.begin(), p.keys.end(), [](const auto &keys) { return keys.has_value(); })) {
        out << "\n# Keyboard overrides (SDL scancodes and mouse codes)\n";
        for (int action = 0; action < keymap::kChangeableCount; ++action) {
            if (!p.keys[action]) continue;
            const auto &keys = *p.keys[action];
            out << "# " << keymap::action_label(action);
            for (const auto input : keys) out << "  " << keymap::input_name(input);
            out << '\n' << "key." << keymap::action_name(action) << " = ";
            for (std::size_t i = 0; i < keys.size(); ++i) out << (i ? ", " : "") << keys[i];
            out << '\n';
        }
    }
    out << "\n# Gamepad inputs after SDL's device mapping\n"
        << "pad.deadzone = " << p.pad.deadzone << '\n'
        << "pad.sensitivity = " << p.pad.sensitivity << '\n'
        << "pad.rumble = " << (p.pad.rumble ? "on" : "off") << '\n'
        << "pad.icons = " << kIcons[static_cast<int>(p.pad.icons)] << '\n'
        << "pad.weapon_switch = " << kWeaponSwitches[static_cast<int>(p.pad.weapon_switch)] << '\n';
    for (int i = 0; i < static_cast<int>(std::size(kAxes)); ++i) out << "pad." << kAxes[i] << " = " << (p.pad.invert[i] ? "on" : "off") << '\n';
    for (int bit = 0; bit < kPadButtons; ++bit) out << "pad." << kPadKeys[bit] << " = " << pad_word(p.pad.buttons[bit]) << '\n';
    const auto text = out.str();
    return ps2::os::replace_file(path, text.data(), text.size(), &why);
}

keymap::Config keyboard(const Preferences &p, const keymap::Config &base) {
    auto config = base;
    if (p.default_keys) {
        std::vector<int> changed;
        keymap::restore_default_inputs(config, changed);
    }
    for (int action = 0; action < keymap::kChangeableCount; ++action)
        if (p.keys[action]) config.inputs[action] = *p.keys[action];
    keymap::yield_taken_keys(config);
    return config;
}

const char *ps2_button_label(int bit) { return kPadLabels[bit]; }

std::string pad_input_name(int input) {
    switch (input) {
    case kLeftTrigger: return "LT";
    case kRightTrigger: return "RT";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "L3";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "R3";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return f1text::tr("D-pad cima");
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return f1text::tr("D-pad baixo");
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return f1text::tr("D-pad esquerda");
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return f1text::tr("D-pad direita");
    default: break;
    }
    if (const auto *word = pad_word(input)) {
        std::string name = word;
        if (!name.empty() && name[0] >= 'a' && name[0] <= 'z') name[0] -= 'a' - 'A';
        return name;
    }
    return {};
}

bool assign_pad(Pad &pad, int bit, int input, std::string &message) {
    if (bit < 0 || bit >= kPadButtons || !valid_pad_input(input)) return false;
    Pad draft = pad;
    int &binding = draft.buttons[bit];
    const auto other = std::find(draft.buttons.begin(), draft.buttons.end(), input);
    message = std::string(f1text::tr(ps2_button_label(bit))) + " " + f1text::tr("usa") + " " + pad_input_name(input) + ".";
    if (other != draft.buttons.end() && other != draft.buttons.begin() + bit) {
        *other = binding;
        message += std::string(" ") + f1text::tr("Trocado com") + " " + f1text::tr(ps2_button_label(static_cast<int>(other - draft.buttons.begin()))) + ".";
    }
    binding = input;
    pad = draft;
    return true;
}

std::uint8_t stick_value(int raw, const Pad &pad, int axis) {
    if (pad.invert[axis]) raw = std::clamp(-raw, -32768, 32767);
    const int sensitivity = pad.sensitivity;
    if (pad.deadzone || sensitivity != 100) {
        const int limit = raw < 0 ? 32768 : 32767;
        const int deadzone = limit * pad.deadzone / 100;
        const int distance = std::max(0, std::abs(raw) - deadzone);
        const int scaled = std::min(limit, static_cast<int>(static_cast<double>(distance) / (limit - deadzone) * limit * sensitivity / 100.0));
        raw = raw < 0 ? -scaled : scaled;
    }
    return static_cast<std::uint8_t>((raw + 32768) >> 8);
}

// The DualShock 2's left stick reaches the corners of its square; a pad with a round gate stops at 0.71 on each axis in a diagonal,
// which the game reads as a partial push (Maximo walks slower on diagonals). Same direction, but the circle is stretched onto the
// square: the distance from the middle becomes max(|x|, |y|). Dead zone and sensitivity act on that distance, not per axis.
void left_stick_values(int raw_x, int raw_y, const Pad &pad, std::uint8_t &x, std::uint8_t &y) {
    if (pad.invert[0]) raw_x = std::clamp(-raw_x, -32768, 32767);
    if (pad.invert[1]) raw_y = std::clamp(-raw_y, -32768, 32767);
    const auto unit = [](int raw) { return raw < 0 ? raw / 32768.0 : raw / 32767.0; };
    const double ux = unit(raw_x), uy = unit(raw_y);
    const double r = std::min(1.0, std::hypot(ux, uy));
    const double deadzone = pad.deadzone / 100.0;
    const int sensitivity = pad.sensitivity;
    const double push = r <= deadzone ? 0.0 : std::min(1.0, (r - deadzone) / (1.0 - deadzone) * sensitivity / 100.0);
    const double longest = std::max(std::abs(ux), std::abs(uy));
    const auto byte = [&](double u) {
        const double v = push > 0.0 ? u / longest * push : 0.0;
        const long scaled = std::lround(v < 0 ? v * 32768.0 : v * 32767.0);
        return static_cast<std::uint8_t>((std::clamp(scaled, -32768L, 32767L) + 32768) >> 8);
    };
    x = byte(ux);
    y = byte(uy);
}

}  // namespace rexsettings
