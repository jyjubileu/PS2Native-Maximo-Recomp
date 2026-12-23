#include "keymap.hpp"

#include "f1_text.hpp"
#include "ps2/pace.hpp"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace keymap {
namespace {

struct Info {
    const char *name;     // the word in keys.ini
    const char *comment;  // the line in keys.ini
};

// One row for every Action, in the order of the enum.
constexpr Info kInfo[ActionCount] = {
    {"dpad_up", "D-pad: the menus, and whatever the game does with it"},
    {"dpad_down", ""},
    {"dpad_left", ""},
    {"dpad_right", ""},
    {"left_up", "left stick (walking): all the way in one direction; two keys make a diagonal"},
    {"left_down", ""},
    {"left_left", ""},
    {"left_right", ""},
    {"right_up", "right stick: the camera"},
    {"right_down", ""},
    {"right_left", ""},
    {"right_right", ""},
    {"cross", "in play: jump, throw the shield, horizontal and vertical slash"},
    {"circle", ""},
    {"square", ""},
    {"triangle", ""},
    {"l1", "the four shoulder buttons"},
    {"r1", ""},
    {"l2", ""},
    {"r2", ""},
    {"l3", "the sticks pressed in"},
    {"r3", ""},
    {"start", "Start and Select"},
    {"select", ""},
    {"walk", "held: walk instead of running"},
    {"weapon_1", "the four weapons, and the next and previous one you have"},
    {"weapon_2", ""},
    {"weapon_3", ""},
    {"weapon_4", ""},
    {"weapon_next", ""},
    {"weapon_previous", ""},
    {"interact", "in play: open, talk, pull a lever (the attack keys do not)"},
    {"confirm", "in menus and conversations"},
    {"back", ""},
    {"skip", "films and cut scenes"},
    {"help", "a key that shows the key card at once (none by default: OPTIONS has it too)"},
    {"menu", "another key for the quick menu (none by default: the game's OPTIONS opens it; on a controller: hold Select, then press Start, or press the Guide button)"},
};

constexpr int kScancodes = SDL_NUM_SCANCODES;

std::string squash(const std::string &text) {
    std::string out;
    for (unsigned char c : text)
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    return out;
}

std::string trim(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// every name a key or mouse button may be written with, squashed (lower case, letters and digits only) -> input
const std::map<std::string, int> &names() {
    static const std::map<std::string, int> table = [] {
        std::map<std::string, int> t;
        for (int sc = 1; sc < kScancodes; ++sc) {
            const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
            if (name && *name && !squash(name).empty()) t.emplace(squash(name), sc);
        }
        const auto add = [&](const char *name, int input) { t[squash(name)] = input; };
        add("Ctrl", SDL_SCANCODE_LCTRL), add("Control", SDL_SCANCODE_LCTRL), add("Strg", SDL_SCANCODE_LCTRL);
        add("LCtrl", SDL_SCANCODE_LCTRL), add("RCtrl", SDL_SCANCODE_RCTRL);
        add("Shift", SDL_SCANCODE_LSHIFT), add("LShift", SDL_SCANCODE_LSHIFT), add("RShift", SDL_SCANCODE_RSHIFT);
        add("Alt", SDL_SCANCODE_LALT), add("LAlt", SDL_SCANCODE_LALT), add("RAlt", SDL_SCANCODE_RALT);
        add("Enter", SDL_SCANCODE_RETURN), add("Esc", SDL_SCANCODE_ESCAPE), add("Leertaste", SDL_SCANCODE_SPACE);
        add("KPEnter", SDL_SCANCODE_KP_ENTER), add("NumEnter", SDL_SCANCODE_KP_ENTER), add("NumpadEnter", SDL_SCANCODE_KP_ENTER);
        add("Del", SDL_SCANCODE_DELETE), add("Ins", SDL_SCANCODE_INSERT), add("PgUp", SDL_SCANCODE_PAGEUP), add("PgDn", SDL_SCANCODE_PAGEDOWN);
        add("Caps", SDL_SCANCODE_CAPSLOCK), add("Comma", SDL_SCANCODE_COMMA), add("Period", SDL_SCANCODE_PERIOD);
        add("Semicolon", SDL_SCANCODE_SEMICOLON), add("Minus", SDL_SCANCODE_MINUS), add("Plus", SDL_SCANCODE_EQUALS);
        add("Left Mouse", kMouseLeft), add("LMB", kMouseLeft), add("Mouse1", kMouseLeft), add("MouseLeft", kMouseLeft);
        add("Right Mouse", kMouseRight), add("RMB", kMouseRight), add("Mouse2", kMouseRight), add("MouseRight", kMouseRight);
        add("Middle Mouse", kMouseMiddle), add("MMB", kMouseMiddle), add("Mouse3", kMouseMiddle), add("MouseMiddle", kMouseMiddle);
        add("Wheel Click", kMouseMiddle);
        add("Mouse X1", kMouseX1), add("Mouse4", kMouseX1), add("MouseBack", kMouseX1), add("Mouse Side 1", kMouseX1);
        add("Mouse X2", kMouseX2), add("Mouse5", kMouseX2), add("MouseForward", kMouseX2), add("Mouse Side 2", kMouseX2);
        add("Wheel Up", kWheelUp), add("Mouse Wheel Up", kWheelUp), add("Wheel Down", kWheelDown), add("Mouse Wheel Down", kWheelDown);
        return t;
    }();
    return table;
}

bool lookup(const std::string &text, int &input) {
    const std::string key = squash(text);
    if (key.empty()) return false;
    const auto it = names().find(key);
    if (it == names().end()) {
        // "key 123": a key by its SDL scancode number, which is how keys.ini holds a key that has no name (written by the quick menu's Change keys)
        if (key.size() > 3 && key.size() <= 6 && key.compare(0, 3, "key") == 0 && std::all_of(key.begin() + 3, key.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
            const int number = std::atoi(key.c_str() + 3);
            if (number > 0 && number < kScancodes) {
                input = number;
                return true;
            }
        }
        return false;
    }
    input = it->second;
    return true;
}

}  // namespace

const char *action_name(int action) { return kInfo[action].name; }

namespace {
// keys.ini text with its `name` line set to `line` (other lines untouched; the line is added at the end when missing). When the name
// stands on several lines the last one is replaced, because the reader lets a later line win.

}  // namespace

bool is_reserved(int input) {
    return input == SDL_SCANCODE_F1 || input == SDL_SCANCODE_F5 || input == SDL_SCANCODE_F8 || input == SDL_SCANCODE_F9 || input == SDL_SCANCODE_F11;
}

Config defaults() {
    Config c;
    const auto set = [&](Action a, std::vector<int> inputs) { c.inputs[a] = std::move(inputs); };
    set(DpadUp, {SDL_SCANCODE_UP}), set(DpadDown, {SDL_SCANCODE_DOWN}), set(DpadLeft, {SDL_SCANCODE_LEFT}), set(DpadRight, {SDL_SCANCODE_RIGHT});
    set(LeftUp, {SDL_SCANCODE_W}), set(LeftDown, {SDL_SCANCODE_S}), set(LeftLeft, {SDL_SCANCODE_A}), set(LeftRight, {SDL_SCANCODE_D});
    set(RightUp, {SDL_SCANCODE_I}), set(RightDown, {SDL_SCANCODE_K}), set(RightLeft, {SDL_SCANCODE_J}), set(RightRight, {SDL_SCANCODE_L});
    set(Cross, {SDL_SCANCODE_SPACE});
    set(Circle, {kMouseMiddle, SDL_SCANCODE_G});
    set(Square, {kMouseLeft});
    set(Triangle, {kMouseRight});
    set(L1, {SDL_SCANCODE_R});
    set(R1, {SDL_SCANCODE_F});
    set(L2, {SDL_SCANCODE_Q});
    set(R2, {SDL_SCANCODE_LSHIFT, kMouseX2});  // R2 is the block of this game
    set(L3, {SDL_SCANCODE_X});
    set(R3, {SDL_SCANCODE_C});
    set(Start, {SDL_SCANCODE_ESCAPE});
    set(Select, {SDL_SCANCODE_TAB});
    set(Walk, {SDL_SCANCODE_LCTRL});
    for (int i = 0; i < 4; ++i) c.inputs[Weapon1 + i] = {SDL_SCANCODE_1 + i};
    set(WeaponNext, {kWheelDown}), set(WeaponPrevious, {kWheelUp});
    set(Interact, {SDL_SCANCODE_E});
    set(Confirm, {SDL_SCANCODE_E, SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER});
    set(Back, {SDL_SCANCODE_ESCAPE, SDL_SCANCODE_BACKSPACE});
    set(Skip, {SDL_SCANCODE_ESCAPE});
    set(Help, {});  // H used to be the key card; it was easy to hit by mistake, F1 opens the quick menu now
    set(Menu, {});
    return c;
}

std::string input_name(int input) {
    switch (input) {
    case kMouseLeft: return "Left Mouse";
    case kMouseRight: return "Right Mouse";
    case kMouseMiddle: return "Middle Mouse";
    case kMouseX1: return "Mouse X1";
    case kMouseX2: return "Mouse X2";
    case kWheelUp: return "Wheel Up";
    case kWheelDown: return "Wheel Down";
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_KP_ENTER: return "Keypad Enter";
    default: break;
    }
    if (input > 0 && input < kScancodes) {
        const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
        if (name && *name) return name;
    }
    return "key " + std::to_string(input);
}

void parse(const std::string &text, Config &config, std::vector<std::string> &problems) {
    std::map<std::string, int> actions;
    for (int a = 0; a < ActionCount; ++a) actions[kInfo[a].name] = a;
    // a few spellings people will try
    actions["jump"] = Cross, actions["x"] = Cross, actions["pause"] = Start, actions["keycard"] = Help;
    int number = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++number;
        const auto bad = [&](const std::string &why) { problems.push_back("line " + std::to_string(number) + " (" + line + "): " + why); };
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        // a comment after the value: " # ..."
        if (const std::size_t hash = line.find(" #"); hash != std::string::npos) line = trim(line.substr(0, hash));
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            bad("not 'name = keys', ignored");
            continue;
        }
        const std::string name = squash(line.substr(0, eq));
        std::string name_with_underscore;
        for (char c : trim(line.substr(0, eq))) name_with_underscore += c == ' ' || c == '-' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string value = trim(line.substr(eq + 1));
        if (name == "mousestick") {
            const std::string v = squash(value);
            if (v == "off" || v == "no" || v == "none" || v == "0") config.mouse_stick = 0;
            else if (v == "left") config.mouse_stick = 1;
            else if (v == "right") config.mouse_stick = 2;
            else bad("mouse_stick is off, left or right, ignored");
            continue;
        }
        if (name == "mouseinvert") {
            const std::string v = squash(value);
            if (v == "off" || v == "no" || v == "none" || v == "0") config.mouse_invert = 0;
            else if (v == "x") config.mouse_invert = 1;
            else if (v == "y") config.mouse_invert = 2;
            else if (v == "both" || v == "xy") config.mouse_invert = 3;
            else bad("mouse_invert is off, x, y or both, ignored");
            continue;
        }
        if (name == "mousedeadzone") {
            char *tail = nullptr;
            const double v = std::strtod(value.c_str(), &tail);
            if (value.empty() || *tail || !(v >= 0 && v <= 90)) bad("mouse_deadzone is a number from 0 to 90 (percent), ignored");
            else config.mouse_deadzone = v / 100.0;
            continue;
        }
        if (name == "look" || name == "sharp2d" || name == "roll" || name == "rage") continue;  // choices of older versions
        if (name == "scale") {
            const std::string v = squash(value);
            if (v == "1" || v == "2" || v == "3" || v == "4") config.scale = v[0] - '0';
            else bad("scale is 1, 2, 3 or 4, ignored");
            continue;
        }
        if (name == "pace") {
            if (ps2::pace::parse(value)) config.pace = value;
            else bad("pace is 30, 20, 15, 60 or off, ignored");
            continue;
        }
        if (name == "mousespeed") {
            char *tail = nullptr;
            const double v = std::strtod(value.c_str(), &tail);
            if (value.empty() || *tail || !(v >= 0.1 && v <= 10.0)) bad("mouse_speed is a number from 0.1 to 10, ignored");
            else config.mouse_speed = v;
            continue;
        }
        auto it = actions.find(name_with_underscore);
        if (it == actions.end()) it = actions.find(name);
        if (it == actions.end()) {
            bad("unknown name '" + trim(line.substr(0, eq)) + "', ignored");
            continue;
        }
        std::vector<int> inputs;
        // 'help = H' and 'menu = M' were the keys of earlier versions (H showed the key card and was easy to hit by mistake): files
        // that still have them from the old default are not honoured; any other key written there is
        if (squash(value) == "h" && it->second == Help) continue;
        if (squash(value) == "m" && it->second == Menu) continue;
        const bool none = squash(value) == "none" || value.empty();
        std::size_t from = 0;
        while (!none && from <= value.size()) {
            std::size_t comma = value.find(',', from);
            if (comma == std::string::npos) comma = value.size();
            std::string token = trim(value.substr(from, comma - from));
            from = comma + 1;
            if (token.empty()) continue;  // the comma key itself is written "Comma"
            int input = 0;
            if (!lookup(token, input)) {
                bad("'" + token + "' is not a key or mouse button, that one is ignored");
            } else if (is_reserved(input)) {
                bad("'" + token + "' is one of the program's own keys (F1, F2, F5, F8, F9, F11), that one is ignored");
            } else if (std::find(inputs.begin(), inputs.end(), input) == inputs.end()) {
                inputs.push_back(input);
            }
        }
        if (inputs.empty() && !none) {
            problems.push_back("line " + std::to_string(number) + ": nothing usable for " + kInfo[it->second].name + ", the default stays");
            continue;
        }
        config.inputs[it->second] = inputs;
    }
    // A file from before the actions (it has no `interact` line) holds the older defaults: the lines the player never changed follow the new ones.
    if (text.find("interact") != std::string::npos) return;
    const Config now = defaults();
    const auto follow = [&](int action, const std::vector<int> &old) {
        if (config.inputs[action] == old) config.inputs[action] = now.inputs[action];
    };
    follow(Cross, {SDL_SCANCODE_SPACE, SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER});
    follow(Circle, {SDL_SCANCODE_E, kMouseMiddle});
    follow(Select, {SDL_SCANCODE_TAB, SDL_SCANCODE_BACKSPACE});
    if (config.inputs[L1] == std::vector<int>{SDL_SCANCODE_LSHIFT, kMouseX2} && config.inputs[R2] == std::vector<int>{SDL_SCANCODE_R})
        std::swap(config.inputs[L1], config.inputs[R2]);
}

unsigned where(int action) {
    switch (action) {
    case Cross: case Circle: case Square: case Triangle: case Start: case Interact: return kPlay;
    case Confirm: case Back: return kMenus;
    case Skip: return kScenes;
    case Select: return kPlay | kMenus;
    default: return action >= Walk && action <= WeaponPrevious ? kPlay : kPlay | kMenus | kScenes;
    }
}

std::string short_name(const Config &config, int action) {
    if (config.inputs[action].empty()) return "";
    const int input = config.inputs[action].front();
    switch (input) {
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "Shift";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "Ctrl";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "Alt";
    case kMouseLeft: return "Mouse 1";
    case kMouseRight: return "Mouse 2";
    case kMouseMiddle: return "Mouse 3";
    case kMouseX1: return "Mouse 4";
    case kMouseX2: return "Mouse 5";
    default: break;
    }
    const std::string name = input_name(input);  // the game's font has pictures of buttons and colors in place of most signs
    const auto plain = [](unsigned char c) { return c == ' ' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
    return std::all_of(name.begin(), name.end(), plain) ? name : "";
}

void yield_taken_keys(Config &config) {
    for (int a = Walk; a < kChangeableCount; ++a)
        std::erase_if(config.inputs[a], [&](int input) {
            for (int older = 0; older < Walk; ++older) {
                const auto &keys = config.inputs[older];
                if ((where(a) & where(older)) && std::find(keys.begin(), keys.end(), input) != keys.end()) return true;
            }
            return false;
        });
}

namespace {

std::string list(const Config &c, int action) {
    std::string out;
    for (int input : c.inputs[action]) out += (out.empty() ? "" : ", ") + input_name(input);
    return out.empty() ? "none" : out;
}

}  // namespace

std::string default_file_text() {
    const Config c = defaults();
    std::string t =
        "# keys.ini: which key or mouse button works which button of the game's controller.\n"
        "#\n"
        "# Change a line, save the file, click back into the game window: the new keys are used at once.\n"
        "# Delete the file to get the original keys back (it is written again the next time the game starts).\n"
        "#\n"
        "# A line is   name = key, key, key   (several keys for one button are fine; 'none' means no key).\n"
        "# Keys are written the English way: Space, Enter, Esc, Tab, Left Shift, Left Ctrl, Backspace, Up, Down, A, B, 1, 2, ...\n"
        "# and mean the place on the keyboard, whatever is printed there: on a German keyboard 'Z' is the key labelled Y.\n"
        "# Mouse: Left Mouse, Right Mouse, Middle Mouse, Mouse X1 and Mouse X2 (the two side buttons), Wheel Up, Wheel Down.\n"
        "# F1, F2, F5, F8, F9 and F11 belong to the program and cannot be used here (F9 writes a problem report, F11 is\n"
        "# full screen). On some laptops they need the Fn key.\n"
        "# A line that cannot be read is ignored and written to the log (logs folder); the rest still works.\n"
        "\n";
    for (int a = 0; a < ActionCount; ++a) {
        if (kInfo[a].comment[0]) t += std::string(a ? "\n" : "") + "# " + kInfo[a].comment + "\n";
        t += std::string(kInfo[a].name) + std::string(12 - std::min<std::size_t>(11, std::strlen(kInfo[a].name)), ' ') + "= " + list(c, a) + "\n";
    }
    t +=
        "\n# The mouse can also push a stick (off, left or right). Off: the mouse only clicks. On: the pointer is locked in the window\n"
        "# and moving the mouse pushes that stick; mouse_speed is how far (1 is a good start). mouse_invert turns a direction\n"
        "# round: off, x (left and right), y (up and down) or both. mouse_deadzone (0 to 90 percent) pushes the stick that far\n"
        "# as soon as the mouse moves, for games that ignore a stick pushed only a little.\n"
        "mouse_stick = off\n"
        "mouse_speed = 1\n"
        "mouse_invert = off\n"
        "mouse_deadzone = 0\n"
        "\n# The inner resolution: 1, 2, 3 or 4 times the console's (sharper, and more work for the graphics chip). Used when the game\n"
        "# starts; the menu of OPTIONS writes it here. The environment variable PS2_SCALE, when it is set, wins over this line.\n"
        "# scale = 1\n"
        "\n# The picture pace, for a game that runs too fast because it moves on once per picture: 30 holds it to one new picture every\n"
        "# second TV refresh, as a real PS2 shows it (20: every third). 60 or off turns it off, also for a game the program paces by\n"
        "# itself. Used when the game starts. PS2_PACE, when it is set, wins over this line.\n"
        "# pace = 30\n";
    return t;
}

std::string card_text(const Config &c) {
    std::string t = "The game window must be in front.\n\n";
    const auto line = [&](const std::string &label, const std::string &keys) { t += label + ":  " + keys + "\n"; };
    line("Walk (up, left, down, right)", list(c, LeftUp) + ", " + list(c, LeftLeft) + ", " + list(c, LeftDown) + ", " + list(c, LeftRight));
    line("Cross (jump)", list(c, Cross));
    line("Square (horizontal slash)", list(c, Square));
    line("Triangle (vertical slash)", list(c, Triangle));
    line("Circle (throw shield)", list(c, Circle));
    line("L1 (reset camera)", list(c, L1));
    line("R1 (summon Grim)", list(c, R1));
    line("L2 (weapon change)", list(c, L2));
    line("R2 (block)", list(c, R2));
    line("Interact", list(c, Interact));
    line("Confirm, back (menus)", list(c, Confirm) + "; " + list(c, Back));
    line("Skip a scene", list(c, Skip));
    line("Start (pause)", list(c, Start));
    line("Select (inventory)", list(c, Select));
    line("Walk slowly (held)", list(c, Walk));
    line("Weapons 1 to 4", list(c, Weapon1) + ", " + list(c, Weapon2) + ", " + list(c, Weapon3) + ", " + list(c, Weapon4));
    line("Next, previous weapon", list(c, WeaponNext) + ", " + list(c, WeaponPrevious));
    line("D-pad (menus)", list(c, DpadUp) + ", " + list(c, DpadDown) + ", " + list(c, DpadLeft) + ", " + list(c, DpadRight));
    line("L3, R3 (sticks pressed in)", list(c, L3) + ", " + list(c, R3));
    t += "\nOPTIONS in the game: the menu (resolution, full screen, show or change keys, quit)";
    if (!c.inputs[Menu].empty()) t += "; also " + list(c, Menu);
    t += "\nOn a controller: hold Select, then press Start (or press the Guide button)\n";
    if (test_keys()) t += "F1 menu   F5 quick save   F8 quick load   ";
    t += "F9 something is wrong   F11 full screen\n";
    t += "On some laptops the F keys need the Fn key held down.\n";
    if (!c.inputs[Help].empty()) t += "This card at once: " + list(c, Help) + "\n";
    return t;
}

bool test_keys() {
    const char *v = std::getenv("REX_TESTE");
    return v && std::string_view(v) == "1";
}

const char *action_label(int action) {
    static const char *const labels[kChangeableCount] = {
        "D-pad cima", "D-pad baixo", "D-pad esquerda", "D-pad direita",
        "Andar para a frente", "Andar para trás", "Andar para a esquerda", "Andar para a direita",
        "Câmera para cima", "Câmera para baixo", "Câmera para a esquerda", "Câmera para a direita",
        "Pular", "Arremessar escudo", "Golpe horizontal", "Golpe vertical",
        "Realinhar câmera", "Chamar o Grim", "Trocar arma", "Defender", "L3", "Primeira pessoa", "Pausa", "Inventário",
        "Andar devagar (segurar)", "Arma 1", "Arma 2", "Arma 3", "Arma 4", "Próxima arma", "Arma anterior",
        "Interagir", "Confirmar (menus)", "Voltar (menus)", "Pular cena"};
    return action >= 0 && action < kChangeableCount ? f1text::tr(labels[action]) : action_name(action);
}

namespace {

std::string shown_name(int input) {  // input_name() is English, as keys.ini is written
    switch (input) {
    case kMouseLeft: return f1text::tr("Mouse esquerdo");
    case kMouseRight: return f1text::tr("Mouse direito");
    case kMouseMiddle: return f1text::tr("Mouse do meio");
    case kMouseX1: return f1text::tr("Mouse lateral 1");
    case kMouseX2: return f1text::tr("Mouse lateral 2");
    case kWheelUp: return f1text::tr("Rodinha para cima");
    case kWheelDown: return f1text::tr("Rodinha para baixo");
    case SDL_SCANCODE_SPACE: return f1text::tr("Espaço");
    case SDL_SCANCODE_LSHIFT: return f1text::tr("Shift esquerdo");
    case SDL_SCANCODE_RSHIFT: return f1text::tr("Shift direito");
    case SDL_SCANCODE_LCTRL: return f1text::tr("Ctrl esquerdo");
    case SDL_SCANCODE_RCTRL: return f1text::tr("Ctrl direito");
    case SDL_SCANCODE_KP_ENTER: return f1text::tr("Enter do numérico");
    case SDL_SCANCODE_UP: return f1text::tr("Seta para cima");
    case SDL_SCANCODE_DOWN: return f1text::tr("Seta para baixo");
    case SDL_SCANCODE_LEFT: return f1text::tr("Seta para a esquerda");
    case SDL_SCANCODE_RIGHT: return f1text::tr("Seta para a direita");
    default: return input_name(input);
    }
}

}  // namespace

std::string keys_text(const Config &config, int action) {
    std::string out;
    for (int input : config.inputs[action]) out += (out.empty() ? "" : ", ") + shown_name(input);
    return out.empty() ? f1text::tr("Nenhuma") : out;
}

namespace {

// the way a key is written in keys.ini: its name when reading that name gives the key back, else "key <scancode number>"
std::string file_name(int input) {
    const std::string name = input_name(input);
    int back = 0;
    if (lookup(name, back) && back == input) return name;
    return "key " + std::to_string(input);
}

}  // namespace

bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message) {
    changed.clear();
    if (action < 0 || action >= kChangeableCount) return false;
    if (is_reserved(input)) {
        message = f1text::tr("Esta tecla é do programa. Pressione outra.");
        return false;
    }
    const std::vector<int> old = config.inputs[action];
    if (old.size() == 1 && old[0] == input) {
        message = std::string(action_label(action)) + ": " + shown_name(input) + ".";
        return true;
    }
    // what moves to the other button: the keys this line had (without the one it takes)
    std::vector<int> moved;
    for (int k : old)
        if (k != input) moved.push_back(k);
    config.inputs[action] = {input};
    changed.push_back(action);
    std::string swapped;
    for (int other = 0; other < ActionCount; ++other) {
        if (other == action || !(where(other) & where(action))) continue;
        std::vector<int> &keys = config.inputs[other];
        if (std::find(keys.begin(), keys.end(), input) == keys.end()) continue;
        keys.erase(std::remove(keys.begin(), keys.end(), input), keys.end());
        if (other < kChangeableCount)  // (help and menu only lose the key)
            for (int k : moved)
                if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
        changed.push_back(other);
        swapped += std::string("  ") + action_label(other) + ": " + keys_text(config, other) + ".";
    }
    message = std::string(action_label(action)) + ": " + shown_name(input) + "." + swapped;
    return true;
}

void restore_default_inputs(Config &config, std::vector<int> &changed) {
    changed.clear();
    const Config d = defaults();
    for (int a = 0; a < kChangeableCount; ++a) {
        if (config.inputs[a] == d.inputs[a]) continue;
        config.inputs[a] = d.inputs[a];
        changed.push_back(a);
    }
}

}  // namespace keymap
