// What the enchanted sword looks like: flames, frost, light and lightning (see maximo_sword.hpp for the rules).
#pragma once
#include "maximo_sword.hpp"

namespace maximo::sword::fx {
void shot(std::uint32_t entity, Element e, bool doom);  // a wave or a doomstrike begins
void taken();                                           // a pickup
void landed(std::uint32_t player);  // an ordinary fall with the blade down
void waits(std::uint32_t entity, Element e);  // an item in the level, at each of its turns
bool call(debug::Call &call);                            // the next function of the game to call
bool called(std::uint32_t result, debug::Call &call);    // what the last one gave, and the next
void step(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t player, Element e);  // once for each turn of the player
void met(std::uint32_t shot);  // a wave struck an enemy or something of the level
}  // namespace maximo::sword::fx
