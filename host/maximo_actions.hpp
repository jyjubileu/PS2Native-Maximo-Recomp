#pragma once

#include <cstdint>
#include <string>

// What the game is doing, so that one key can be one action of a PC game: Esc pauses, goes back or skips, E interacts or confirms.
namespace maximo::actions {

enum class Moment {
    play,
    gun,     // at the gun turret: Square fires, Cross leaves
    talk,    // a conversation or the shop: Cross goes on or buys, Triangle leaves
    menu,    // a menu that MenuMouse knows
    screen,  // any other screen: the title, the memory card, a result; some wait for Start instead of Cross
    scene,   // a film or a cut scene: only Select, which skips it
};
Moment moment();  // reads the game's memory (SLES_517.59 PAL); `play` when this is not that game

// Who pressed the last attack button. The game uses Square both to interact and to attack; the keyboard has a key for each.
enum class Source { pad, attack_key, interact_key };
void pressed_by(Source source);

// Called in Player::Execute around Player::PlingCheck, which starts every interaction and runs before Player::ButtonCheck, which starts
// every attack (cmake/maximo-camera.cmake). An attack key is hidden from the first, the interact key from the second.
void before_interaction(std::uint32_t player);
void after_interaction(std::uint32_t player);

// The buttons that the game's texts show ("Press X button to..."), as the keys that do the same. `name` gives the key of a pad button,
// in a menu or in play, of the left stick for kStick, or "" to leave the text; no function: the player holds a controller, and the texts stay as they are.
inline constexpr unsigned kStick = 0;
using KeyName = std::string (*)(unsigned button, bool menu);
void show_keys(KeyName name);
// Called where FontNode::FontNode starts, which every text of the game goes through: r6 is the text.
void name_keys(std::uint32_t &text, std::uint32_t sp);
const char *pause_text(int line);  // the pause menu's own lines, 0 to 2: save, load, leave to the title
const char *room_text();  // the fifth line, with the Debug Menu on
const char *exit_text();  // "EXIT GAME" in the language of the game's texts

}  // namespace maximo::actions
