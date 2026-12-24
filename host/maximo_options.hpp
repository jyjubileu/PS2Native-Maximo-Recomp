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
bool title_step(ps2::Cpu &cpu);  // up or down: true when it chose the line among the four
void title_exit();               // the fourth line was chosen and the screen has faded out

}  // namespace maximo::options
