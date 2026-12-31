// The room of models: the level of the first boss without him and with the characters' pack of any world, and any model of the pack
// on show with any of its animations. All of it is the game's own data, read from the player's disc.
#pragma once
#include "maximo_debug.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ps2 { struct Cpu; }

namespace maximo::models {
constexpr int kRoomLevel = 3;  // The House Crasher
int worlds();
const char *world_name(int world);
int world();  // the chosen one
void set_world(int world);
bool in_room();
bool world_loaded();        // ... is the one in memory
void enter();               // from a level, and again for another world
void enter_from_title();    // ... the game's variables are set by title_room
void leave();               // the title, or another level
bool just_entered();        // once each time: the window opens the tab

enum class Kind { characters, objects, global, kKinds };  // global: what the game keeps in memory in every level
struct View { Kind kind; int model = 0, models = 0, motion = 0, motions = 0, bones = 0; std::uint32_t id = 0, motion_id = 0; std::string who; bool shown = false, turns = true; };
View view();
void next_kind(int step);
void next_model(int step);
void next_motion(int step);
void toggle_turn();
void hide();

// From the emulation thread.
void frame(const debug::Snapshot &s);
bool call(debug::Call &call, std::uint32_t record, const debug::Snapshot &s);  // the next function of the game to call
void called(std::uint32_t result);
void keep_point(ps2::Cpu &cpu);  // 0x00157E50, the end of an effect whose animation is over: not the one on show, nor one without animation
std::uint32_t pack_sector(std::uint32_t sector);  // of the pack that `file` gives there; 0: it is not a pack
bool file(std::uint32_t sector, std::vector<std::uint8_t> &out);  // true: `out` is given in the place of the file that starts there
}  // namespace maximo::models
