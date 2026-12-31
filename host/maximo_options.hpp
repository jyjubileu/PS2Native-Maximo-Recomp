#pragma once

#include <cstdint>

namespace ps2 {
struct Cpu;
}

// The game's own OPTIONS inside the F1 menu (SLES_517.59 PAL). Choosing OPTIONS in the title or pause menu opens F1; what F1
// changes goes into the game with the game's own MemoryCard::SetSetting, so it is saved with the game as before.
namespace maximo::options {

struct Settings {
    bool vibration = true, mono = false;
    int music = 100, effects = 100;  // 0 to 100
    int x = 0, y = 0;                // the position of the picture, -32 to 32
    bool operator==(const Settings &) const = default;
};
enum class Screen { none, adjust, tv, controls };  // the game's screens that F1 can only open

// The window's side.
void attach();                       // there is a window: OPTIONS opens F1 from now on
bool wanted();                       // OPTIONS was chosen and F1 is not open for it yet
void opened();                       // F1 is open for it
bool from_game();                    // F1 is open because of OPTIONS: the game's screens can be reached
void closed(Screen next = Screen::none);
bool current(Settings &out);         // false: the game has no settings in memory yet
bool defaults(Settings &out);
bool music_playing();                // music, and no voice that the picture must keep up with
void change(const Settings &to);     // takes effect at the start of the game's next frame

// The game's side, called by the generated code (cmake/maximo-options.cmake). True: the generated function returns at once.
bool options_screen(ps2::Cpu &cpu, std::uint32_t depth);
bool frame_start(ps2::Cpu &cpu, std::uint32_t depth);
// The title's menu (0x00139270) with a fourth line, EXIT GAME.
bool title_lines(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t site);  // where its three lines were just made: adds the fourth
void title_place(ps2::Cpu &cpu);
bool title_step(ps2::Cpu &cpu);  // up or down: true when it chose the line among the four
bool title_room(ps2::Cpu &cpu);  // the title's answer 4: true when it is the room of models and not the demonstration
void title_exit();               // the fourth line was chosen and the screen has faded out
// The pause menu (PauseCheck, 0x0013FFC0): Save Game, Load Game and Exit to Menu where the disc has "Save and Exit".
bool pause_lines(ps2::Cpu &cpu, std::uint32_t depth);    // the menu is drawn: its five lines instead of three
enum class Pause { game, move, resume };
Pause pause_choice(ps2::Cpu &cpu);                       // the menu reads the pad: where the generated code goes on
bool pause_step(ps2::Cpu &cpu);                          // up or down: true when it chose the line among the five
bool pause_quit(ps2::Cpu &cpu, std::uint32_t depth);     // "quit game?" is about to be asked: takes the menu away first
bool pause_answer(ps2::Cpu &cpu, std::uint32_t depth, bool &stay);  // it was answered; stay: with NO, the menu is back
bool card_open(ps2::Cpu &cpu, std::uint32_t depth);      // the save screen opens or runs: the load screen in its place
bool card_run(ps2::Cpu &cpu, std::uint32_t depth);
bool card_done(ps2::Cpu &cpu, std::uint32_t depth);      // back from it: with a game loaded, the level ends
bool player_point(ps2::Cpu &cpu, std::uint32_t depth);  // the Debug Menu's two (maximo_debug.hpp)
bool life_point(ps2::Cpu &cpu, std::uint32_t depth);
void loaded_game(ps2::Cpu &cpu);                         // the level has ended: on to the map, as LOAD GAME in the title does
// The map: L1 and R1 are pushed into place by a letter "a" that a 4:3 screen leaves out, and 16:9 shows. It becomes invisible,
// and in 16:9 the buttons go to the corners.
void map_text(ps2::Cpu &cpu, std::uint32_t site);
void map_chest(ps2::Cpu &cpu);
// The loading screen: true when a disc read asks for it too soon after the last time (the read goes on without waiting for a frame).
bool loading_display(ps2::Cpu &cpu, std::uint32_t depth);

}  // namespace maximo::options
