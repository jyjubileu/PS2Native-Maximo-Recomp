#pragma once
// LUZ-01 task 3: the WebGPU side of the directional light's shadow map (luz.wgsl). Display-only; gpu.cpp calls it from the rexao scene
// hook. Needs wgpu, so it lives apart from luz.cpp (which the builds without a GPU compile too).
#include "luz.hpp"

#include <webgpu/webgpu.h>

namespace ps2::gs::gpu::luzmap {

// Clears the map and rasterises `tris` into it (an own submission). `viz` (>= 256 x 256 floats) gets the reduced map when non-null.
// False when the programs or buffers are not available (the effect then stays off for the rest of the run).
bool render(WGPUDevice device, WGPUQueue queue, std::uint64_t frame, const luz::LightBox &box, int map, const luz::Tri *tris, std::size_t count, WGPUBuffer viz);
// LUZ-RT: the grid (luz::build_rt_grid) into the same buffer the receiver reads the map from (it only grows).
bool upload(WGPUDevice device, WGPUQueue queue, std::uint64_t frame, const std::uint32_t *words, std::size_t count);
// The map is only good in the frame that built it (a skipped pass leaves the last frame's map in the buffer): the debug view and the
// Task 4 receiver must check this before reading it.
bool valid_this_frame(std::uint64_t frame);
// The map's buffer and size in bytes (null / 0 until the first render): the receiver in rexao.wgsl reads it.
WGPUBuffer map_buffer();
std::uint64_t map_bytes();
void release();

}  // namespace ps2::gs::gpu::luzmap
