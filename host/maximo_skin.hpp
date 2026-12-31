// Another character in Maximo's place: only the look. The game keeps its own Maximo, with his moves, blows and hits; his body is not drawn, and the
// other figure, made with the game's own effects, takes the pose of his bones just before the drawing. Everything comes from the player's disc.
#pragma once
#include "maximo_debug.hpp"

#include <cstdint>

namespace ps2 { struct Cpu; }

namespace maximo::skin {
int count();
const char *name(int choice);  // 0: Maximo
int chosen();
int id();          // the model's number, for the settings file; 0: Maximo
void choose(int choice);
void choose_id(int id);
int choice_of(std::uint32_t model);  // -1: not one that can be worn
bool ready();      // the figure is in memory, or Maximo is chosen
bool on();
bool busy();       // on, or its figure is still to be taken away
struct Source { int pack; std::uint32_t model; };
Source source();   // where the figure comes from; pack -1: the game keeps it in memory in every level, or none

// From the emulation thread.
bool call(debug::Call &call, std::uint32_t record, const debug::Snapshot &s);  // the next function of the game to call
void called(std::uint32_t result);
bool owns(std::uint32_t effect);
void dress();    // 0x0014A630, EntityManager::Render: every pose of the frame is final
void undress();  // 0x00158B20, EffectAPI::Render: the entities are drawn, the effects are next
}  // namespace maximo::skin
