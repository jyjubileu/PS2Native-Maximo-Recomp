// "Inimigos aleatórios", a mod of the F1 menu (tab "Mods"): draws which enemies a level (SLES_517.59 PAL) gets, those of other worlds
// too, with their models, animations and sounds. It works from the next level that is loaded on. The hooks: cmake/maximo-options.cmake.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace ps2 { struct Cpu; }
namespace maximo::random {
inline std::atomic<bool> g_on{false};
int entity_here(int entity);  // is this kind of enemy in the level's draw? -1: the level was not drawn, or the kind is never drawn
std::string who_has(std::uint32_t model);  // the enemy it belongs to, or nothing
void frame();  // of the game: once in each
std::uint32_t on_disc(std::uint32_t sector);  // where the file that starts there on the original disc starts on the player's; past any disc: it is not there
bool read_point(ps2::Cpu &cpu, std::uint32_t depth);  // entry of PCDFile::Read; true: the read was answered here
void resource_point(ps2::Cpu &cpu);  // entry of PResourceManager::GetResource: a model the level does not have must not stop the game
void sound_point(ps2::Cpu &cpu);  // entry of PSound::GetSpotInfo: puts a sound the level does not have into its table
void lift_point(ps2::Cpu &cpu);  // entry of LiftOperator::SpawnEnemyType: draws who comes up
bool guest_point(ps2::Cpu &cpu, std::uint32_t depth);  // EntityAllocator: true: an enemy of another world was made here, with its code brought along
void size_point(ps2::Cpu &cpu, std::uint32_t depth);  // EntityBaseClass::Animate: the small boss, and what it throws, at its size; the Baron waits for the player
bool scene_point(ps2::Cpu &cpu, std::uint32_t depth);  // MaximoMain::StartCutScene: true: it was the one behind the Baron's death, in a level that is not his
bool effect_point(ps2::Cpu &cpu, std::uint32_t depth);  // PParticleManager::Create: the fire, dust and light of the small House Crusher, at his size
bool told_point(ps2::Cpu &cpu, std::uint32_t depth, std::uint32_t made, std::uint32_t back);  // Projectile tells who threw it (r2), with a call straight into a world's code: true: made where that code is now
void woken_point(ps2::Cpu &cpu);  // entry of EntityManager::SetEifWoken: finds the enemies that were swapped too
}
