#pragma once
// ReX Lighting (REX-LIGHTING-01): experimental screen-space ambient occlusion (SSAO or GTAO) computed from the game's own depth buffer.
// Display-only, like video.hpp: it never changes emulated state the game can observe, save states or timing. Off by default.
// The host (F1 menu, rex-settings.ini) sets it; the WebGPU renderer (runtime/src/gs/gpu/rexao.cpp) reads it once per frame.
#include <cstdint>

namespace ps2::rexao {

enum class Mode : std::uint8_t { off = 0, ssao = 1, gtao = 2 };
enum class Quality : std::uint8_t { low = 0, medium = 1, high = 2 };
enum class Debug : std::uint8_t { none = 0, depth = 1, ao = 2 };

struct Settings {
    Mode mode = Mode::off;
    Quality quality = Quality::medium;
    int intensity = 65;   // percent, 0..100 (how dark a fully occluded spot gets); 65 since REX-LIGHTING-05 (50 before)
    int radius = 100;     // percent of the base radius, 25..400
    Debug debug = Debug::none;
    bool temporal = false;  // REX-LIGHTING-15: ReX Temporal (F1 "Filtragem temporal"; REX_AO_TEMPORAL=0|1 wins)
};

// Limits the menu and the settings file clamp to.
inline constexpr int kIntensityMin = 0, kIntensityMax = 100, kIntensityStep = 10;
inline constexpr int kRadiusMin = 25, kRadiusMax = 400, kRadiusStep = 25;

Settings clamp(Settings s);
void set(const Settings &s);  // thread-safe; takes effect at the next frame
Settings get();

}  // namespace ps2::rexao
