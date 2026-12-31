// The particles of the first game, made by its own code (SLES_507.03) on a memory of its own: it is given where the blade and the shots are, and
// gives back every particle it would draw.
// That memory is built from the program on the player's own disc (maximo1.bin.elf), which the launcher takes from it.
#pragma once
#include <array>
#include <cstdint>
#include <functional>

namespace maximo::first {
struct V { float x = 0, y = 0, z = 0; };
struct Color { float r, g, b, a; };  // 1 is whole
using Emitter = std::uint32_t;       // 0: none
bool ready();
void sword(int kind, const std::array<float, 16> &blade);  // 0: none; each step
Emitter tail(V at, V way, int n, float size, float end, float reach, float speed, Color c, bool light);
Emitter cloud(V at, Color c);
Emitter halo(V at, Color c);
void burst(V at, int n, float size, float reach, float speed, Color c, int picture = -1, bool grows = true, bool smoke = false);  // picture: of the first game's; -1: its own
void landing(V feet, Color c, float drift);  // the cloud a fall leaves
Emitter fan(V at, V to);  // it burns until it is stopped
void place(Emitter e, V at);
void stop(Emitter e);
void ends(Emitter e);
void step(V eye);
void each(const std::function<void(int picture, std::uint32_t mix, const std::array<float, 8> &)> &draw);  // place, size, colour 0-255, 128 is solid
}  // namespace maximo::first
