#pragma once
// LUZ-01: the user's switch of the dynamic light and shadows (rexao.hpp's pattern). Display-only, off by default. The host (F1 menu,
// rex-settings.ini dyn_light) sets it; REX_LUZ=0|1 wins, else REX_LUZ_DEBUG turns it on.
#include <cstdint>
namespace ps2::luz {

struct Settings {
    bool on = false;
    int bloom = 0, grade = 0, fog = 0, particles = 0, effects = 100, dof = 0, bounce = 50, water = 50;  // percent, 0 = off; round 6: the picture's finish, only with the rays (rt2_env) and the light on
};

void set(const Settings &s);  // thread-safe; the renderer takes it at the next vblank
Settings get();
bool env_locked();  // REX_LUZ=0|1 is set
bool enabled();     // the effective switch

// Set by the renderer at every vblank: it can draw the dynamic shadow now (a WebGPU device with the 9th storage buffer, a level with a
// directional light, a valid camera and pose). When false (software renderer, menus, title...) the game keeps its own shadow.
void set_renderer_ready(bool ready);
bool renderer_ready();

// LUZ-RT2 round 4: which part of the game drew a triangle. The host notes the stretch of the display list that MaxEngine::RenderSkybox and
// RenderWorld wrote (mark_layer), the VIF1 DMA looks each tag up (layer_at) and, where the layer changes, sends a GS NOP that carries it
// (kLayerMark | layer) down the same road as the drawing. Host side only; nothing is sent with the light off or without the rays. Emulation thread.
enum Layer : int { kLayerOther = 0, kLayerSky = 1, kLayerWorld = 2 };
inline constexpr std::uint64_t kLayerMark = 0x4C555A5254320000ull;
bool rt2_env();  // the light is ray traced, unless REX_LUZ_RT2=0, REX_LUZ_RT=1 or REX_LUZ_DEBUG=mapa asks for an older way
// Round 5: a cut scene draws with its own camera (PWorld::Render, on its stack), not the one at 0x313770. The host hands it over in the same form
// (fx, fy, cx, cy, z offset, K, then the pose: R by columns, t, eye); null when the game's own camera is back. cut_camera() fills `out` if there is one.
inline constexpr int kCutValues = 21;
void set_cut_camera(const float *values);
bool cut_camera(float out[kCutValues]);
// The mouse or the modern camera tilts the view matrix alone: the eye the game keeps beside it is the one before the tilt.
void set_camera_tilted(bool tilted);
bool camera_tilted();
void mark_layer(int layer, std::uint32_t buffer, std::uint32_t buffer_end, std::uint32_t begin, std::uint32_t end);
// Where the host's own effects shine (x, y, z, radius). They write no depth, so the fog would cover them with that of what stands behind, most of all
// before the sky. Emulation thread; a list that is not renewed is gone after a few frames.
inline constexpr int kMaxBright = 8;
void set_bright(const float (*at)[4], int count);
int take_bright(float out[kMaxBright][4]);
int layer_at(std::uint32_t address);  // -1: outside the display lists (called data): the layer goes on

}  // namespace ps2::luz
