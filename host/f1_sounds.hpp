#pragma once

#include "f1_game_art.hpp"

#include <cstddef>
#include <cstdint>

// The sounds of the game's own OPTIONS screen, for the F1 menu. Like its pictures, they are read from the player's disc.
namespace f1sound {

enum class Sound { move, confirm, level, preview };  // `preview` goes on while the effects volume is the chosen row, `level` as it changes

bool load(const f1art::ReadFile &read);  // not while a sound plays; false: another game or an unknown file, the menu stays silent
bool load();                             // from the open disc
void play(Sound sound);
void preview(bool on);
void volume(int percent);
void mix(std::int16_t *samples, std::size_t frames);  // 48000 Hz stereo, in place, on the sound device's thread

}  // namespace f1sound
