#pragma once
// ReX Lighting (REX-LIGHTING-01): the WebGPU side of the experimental ambient occlusion (rexao.wgsl). gpu.cpp owns the command
// stream and decides when the passes run (rexao_hook in gpu.cpp); this file only builds the programs and the buffer they share.
#include <webgpu/webgpu.h>

#include <cstdint>

namespace ps2::gs::gpu::rexao {

inline constexpr int kPasses = 6;  // depth, main, blur, apply, temporal, gtao (the order of the Pipeline enum in gpu.cpp)

// Builds the four programs from gs.wgsl's text with rexao.wgsl appended (a module of its own; gs.wgsl's programs are not
// touched). `group0` is gpu.cpp's layout of group 0. False when the device refuses one: the effect then stays off.
bool build(WGPUDevice device, WGPUBindGroupLayout group0, std::uint32_t scale, WGPUComputePipeline out[kPasses]);
bool built();   // build() was tried (whatever it answered)
bool usable();  // build() succeeded

// The half-resolution planes for a picture of `floats` floats per plane (3 planes; REX-LIGHTING-10 ReX Temporal asks for 8); grows,
// never shrinks. False: too big.
bool ensure(WGPUDevice device, std::uint64_t floats_per_plane, std::uint64_t planes = 3);
std::uint64_t capacity();  // floats the buffer holds now (all planes)
std::uint32_t generation();  // counts the buffers made; the temporal history is void when it changes
WGPUBindGroup group();     // group 1 of the four programs (null until ensure succeeded)
WGPUBuffer buffer();       // the planes themselves (REX-LIGHTING-05 raw Z dump reads them back)

void release();

}  // namespace ps2::gs::gpu::rexao
