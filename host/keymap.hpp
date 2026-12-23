#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card (the quick menu's Keys entry) made from what is in force.

#include <string>
#include <vector>

namespace keymap {

// What a key can do. The first 16 are the pad's buttons in the order of the controller layout in window.cpp.
enum Action {
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LeftUp, LeftDown, LeftLeft, LeftRight,      // left stick, pushed all the way
    RightUp, RightDown, RightLeft, RightRight,  // right stick, pushed all the way
    Cross, Circle, Square, Triangle,
    L1, R1, L2, R2, L3, R3,
    Start, Select,
    Walk,                                   // held: the walk keys push the left stick half way (the game walks instead of running)
    Weapon1, Weapon2, Weapon3, Weapon4,     // one weapon directly, in the order of WeaponWheel
    WeaponNext, WeaponPrevious,
    Interact, Confirm, Back, Skip,          // what Square, Cross, Triangle and Select also do, on keys of their own (host/maximo_actions.hpp)
    Help,  // a key for the key card (none by default; the quick menu's Keys entry shows it)
    Menu,  // another key for the quick menu (none by default; F1 always opens it), host/quickmenu.cpp
    ActionCount
};

// An input is a number: a keyboard scancode (SDL's, below 512: the key by its place on the keyboard), or one of these.
constexpr int kMouseLeft = 1000, kMouseMiddle = 1001, kMouseRight = 1002, kMouseX1 = 1003, kMouseX2 = 1004;
constexpr int kWheelUp = 1010, kWheelDown = 1011;

struct Config {
    std::vector<int> inputs[ActionCount];
    int mouse_stick = 0;       // 0 the mouse moves no stick, 1 it pushes the left stick, 2 the right stick
    double mouse_speed = 1.0;  // 0.1 to 10
    int mouse_invert = 0;      // 0 none, 1 left-right, 2 up-down, 3 both
    double mouse_deadzone = 0; // 0 to 0.9: how far the stick jumps out as soon as the mouse moves
    int scale = 0;             // the inner resolution (1 to 4 times the console's) used at the next start, 0 when the file has no 'scale' line
    std::string pace;          // the picture pace ('30', '60', 'off', ...; ps2/pace.hpp) used at the next start, "" when the file has no 'pace' line
};

const char *action_name(int action);  // the word used in keys.ini

// The quick menu's "Change keys" page (docs/keys.md): one line for every button of the controller, walking, the weapons and the actions, in the order of
// keys.ini (the actions 0 to kChangeableCount - 1; help and menu are left to the file).
constexpr int kChangeableCount = Skip + 1;
// Where an action works: two actions may share a key when they never work at the same time (Esc: pause, back, skip).
enum Where { kPlay = 1, kMenus = 2, kScenes = 4 };
unsigned where(int action);
// The first key of an action, short enough for a text of the game ("E", "Esc", "Mouse 1"); "" when the game's font cannot write it.
std::string short_name(const Config &config, int action);
const char *action_label(int action);                      // what it does in the game, in the F1 language: "Pular"
std::string keys_text(const Config &config, int action);   // for the F1 menu, in its language: "Mouse esquerdo", "Espaço, Enter", "Nenhuma"
// Gives `input` (a key or mouse button) to `action`, which loses the keys it had. A button that already had `input` swaps: it gets the keys
// `action` had. Returns false and a reason in `message` when the input belongs to the program. Otherwise `message` says what happened and
// `changed` holds every action whose keys are different now (the one asked for first).
bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message);
// The keys of all of them back to the defaults (the mouse and picture lines are not touched). `changed` as above.
void restore_default_inputs(Config &config, std::vector<int> &changed);
Config defaults();
// The actions this game got later (walking, weapons, Interact to Skip) leave a key to the older action a player already gave it to.
void yield_taken_keys(Config &config);

// Reads the text of a key file on top of `config` (which starts as defaults()). Every problem becomes a line in `problems`; the
// line it is about is ignored, the rest still counts.
void parse(const std::string &text, Config &config, std::vector<std::string> &problems);

std::string input_name(int input);              // "Left Shift", "Left Mouse"
std::string default_file_text();                // keys.ini as written on the first start
std::string card_text(const Config &config);    // the lines of the key card
// F1, F5 and F8 and their menu rows are for testing: they work only with REX_TESTE=1, so a released version has none of them.
bool test_keys();
// the program's own keys cannot be given to the game: F1, F2, F5, F8, F9, F11
bool is_reserved(int input);

}  // namespace keymap
