#pragma once
// ReX Lighting (REX-LIGHTING-01): the WebGPU side of the experimental ambient occlusion (rexao.wgsl). gpu.cpp owns the command
// stream and decides when the passes run (rexao_hook in gpu.cpp); this file only builds the programs and the buffer they share.
#include <webgpu/webgpu.h>

#include <cstdint>

namespace ps2::gs::gpu::rexao {

inline constexpr int kPasses = 9;  // depth, main, blur, apply, temporal, gtao, LUZ-RT2 trace, blur and bloom (the order of the Pipeline enum in gpu.cpp; the last three only with the light bindings)

// Builds the four programs from gs.wgsl's text with rexao.wgsl appended (a module of its own; gs.wgsl's programs are not
// touched). `group0` is gpu.cpp's layout of group 0. False when the device refuses one: the effect then stays off.
// luz_bindings: the shadow map and light block are bound too (LUZ-01; needs a 9th storage buffer per stage). False: the programs and the group are the old ones.
bool build(WGPUDevice device, WGPUBindGroupLayout group0, std::uint32_t scale, WGPUComputePipeline out[kPasses], bool luz_bindings = false);
bool luz_bound();  // the programs were built with the light bindings
bool built();   // build() was tried (whatever it answered)
bool usable();  // build() succeeded

// The half-resolution planes for a picture of `floats` floats per plane (3 planes; REX-LIGHTING-10 ReX Temporal asks for 8); grows,
// never shrinks. False: too big.
bool ensure(WGPUDevice device, std::uint64_t floats_per_plane, std::uint64_t planes = 3);
std::uint64_t capacity();  // floats the buffer holds now (all planes)
std::uint32_t generation();  // counts the buffers made; the temporal history is void when it changes
WGPUBindGroup group();     // group 1 of the four programs (null until ensure succeeded)
WGPUBuffer buffer();       // the planes themselves (REX-LIGHTING-05 raw Z dump reads them back)

// LUZ-01 task 4: the light receiver (rexao_apply, debug 8) reads the shadow map and a uniform block of 512 bytes from group 1 (bindings 1 and 2).
// Until a map exists both are small dummies. map null: back to the dummy. Rebuilds the group when the map buffer changed.
bool bind_luz_map(WGPUDevice device, WGPUBuffer map, std::uint64_t bytes);
void write_luz_params(WGPUQueue queue, const float values[384]);  // 384 floats = 1536 bytes: v[32..95] are LUZ-RT2's lamps (luz.wgsl LuzP)

void release();

}  // namespace ps2::gs::gpu::rexao
