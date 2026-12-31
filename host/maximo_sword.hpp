// The sword enchantments of Maximo: Ghosts to Glory (F1, tab "Mods"), on this game's first sword. The rules are the first game's, read in its
// code: 20 units at most, one for each blow that lands, two for a wave, four for a doomstrike, all of them in each pickup.
// Its models, sounds and program come from the player's own disc of the first game: the launcher (tab "Mods", encantamentos.py) makes the files.
#pragma once
#include "maximo_debug.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ps2 { struct Cpu; }

namespace maximo::sword {
constexpr int kMost = 20;
constexpr std::uint32_t kGlobalPack = 31651;  // the first sector of GLOBAL.PAK
enum Element { none, fire, ice, pure, armageddon, kElementsCount };
extern std::string g_file;                    // the first game's models; empty: the player did not import them
bool loaded(std::uint32_t model);  // a model of maximo1.bin is in the game
bool on();                                    // the chests and the enemies leave enchantments
void turn(bool on);
Element element();
bool in_hand();  // an enchanted sword, and its medal in the HUD
int units();
void enchant(Element e);                      // with all its units
bool has_items();                             // the pickups' models are in the game
void put_ahead(Element e);                    // the pickup of that enchantment, in front of the player
std::vector<std::uint8_t> pack(const std::vector<std::uint8_t> &own);  // GLOBAL.PAK with the first game's models; empty: as it is
bool busy();

void mix(std::int16_t *samples, std::size_t frames);  // 48000 Hz stereo, in place, on the sound device's thread

// From the emulation thread.
void play(int id);  // a sound of the first game
bool call(debug::Call &call, const debug::Snapshot &s);  // the next function of the game to call
bool called(std::uint32_t result, debug::Call &call);    // what the last one gave, and whether another follows it
void power(ps2::Cpu &cpu);     // 0x00161330, Player::SetPlayerAttack
void hit(ps2::Cpu &cpu);       // 0x00162A20, Player::OnAttackEvent
void wave(ps2::Cpu &cpu);      // 0x00169610, Projectile::InitProjectile
void wave_hit(ps2::Cpu &cpu);  // 0x00168610, Projectile::OnAttackEvent
bool freeze(ps2::Cpu &cpu);    // 0x0014FC20, EntityBaseClass::SetFreeze; true: not this time
void turn_begins(ps2::Cpu &cpu);  // 0x00165CA0, Player::Execute
void show(ps2::Cpu &cpu);  // 0x00166098, the end of it
void effects(ps2::Cpu &cpu, std::uint32_t depth);   // 0x001BB5C0, PParticleManager::Render
bool hear(ps2::Cpu &cpu);      // 0x001A8CD0, PSound::PlaySoundWPitch; true: not this game's sound
void chest(ps2::Cpu &cpu);     // 0x0014D5F0, EntityBaseClass::SpawnPickups
void enemy(ps2::Cpu &cpu);     // 0x0014DB30, EntityBaseClass::SpawnBonus
void pickup(ps2::Cpu &cpu);    // 0x0019ED40, Pickup::Execute
}  // namespace maximo::sword
