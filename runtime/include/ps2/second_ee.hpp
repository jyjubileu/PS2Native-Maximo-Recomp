#pragma once

#include <array>
#include <cstdint>
#include <span>

// A second main processor with a memory of its own: runs functions of another game's program, one at a time, beside the game that is playing.
// It has no hardware and no system: a system call answers 0, an address outside its memory reads 0.
namespace ps2::second {
std::uint8_t *memory();  // 32 MiB; it exists from the first call on
void start(std::uint32_t gp, std::uint32_t stack);
struct Result { std::uint32_t v0 = 0; float f0 = 0; bool done = false; std::uint32_t steps = 0, at = 0; };  // at: where it stopped when not done
Result call(std::uint32_t function, std::span<const std::uint32_t> arguments, std::span<const float> floats = {}, std::uint32_t most = 20'000'000);
}  // namespace ps2::second
