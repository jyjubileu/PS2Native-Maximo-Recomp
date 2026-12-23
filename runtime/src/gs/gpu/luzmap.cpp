// LUZ-01 task 3: programs and buffers of the shadow map pass. See luz.wgsl.
#include "luzmap.hpp"

#include <cstdio>
#include <cstring>

extern const char kLuzShader[];

namespace ps2::gs::gpu::luzmap {
namespace {

bool g_tried = false, g_ok = false;
WGPUBindGroupLayout g_layout = nullptr;
WGPUComputePipeline g_raster = nullptr, g_view = nullptr;
WGPUBuffer g_params = nullptr, g_tris = nullptr, g_map = nullptr;
std::uint64_t g_map_bytes = 0, g_built_frame = ~0ull;

WGPUStringView view(const char *s) { return WGPUStringView{s, std::strlen(s)}; }

WGPUBuffer make(WGPUDevice d, std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = size;
    bd.usage = usage;
    return wgpuDeviceCreateBuffer(d, &bd);
}

bool build(WGPUDevice d) {
    WGPUBindGroupLayoutEntry e[4];
    for (int i = 0; i < 4; ++i) {
        e[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        e[i].binding = i;
        e[i].visibility = WGPUShaderStage_Compute;
        e[i].buffer.type = i == 0 ? WGPUBufferBindingType_Uniform : i == 1 ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 4;
    ld.entries = e;
    g_layout = wgpuDeviceCreateBindGroupLayout(d, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(d, &pld);
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kLuzShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(d, &md);
    if (!module) return false;
    const char *names[2] = {"luz_raster", "luz_view"};
    WGPUComputePipeline *out[2] = {&g_raster, &g_view};
    for (int i = 0; i < 2; ++i) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = pl;
        cd.compute.module = module;
        cd.compute.entryPoint = view(names[i]);
        *out[i] = wgpuDeviceCreateComputePipeline(d, &cd);
        if (!*out[i]) return false;
    }
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pl);
    g_params = make(d, 80, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    g_tris = make(d, luz::kMaxTris * sizeof(luz::Tri), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    return g_params && g_tris;
}

}  // namespace

bool valid_this_frame(std::uint64_t frame) { return g_built_frame == frame; }
WGPUBuffer map_buffer() { return g_map; }
std::uint64_t map_bytes() { return g_map_bytes; }

bool upload(WGPUDevice d, WGPUQueue q, std::uint64_t frame, const std::uint32_t *words, std::size_t count) {
    const std::uint64_t bytes = count * 4;
    if (bytes > g_map_bytes) {
        const std::uint64_t size = (bytes + (4u << 20)) & ~std::uint64_t((1u << 20) - 1);  // some slack: not a new buffer every frame
        if (g_map) wgpuBufferRelease(g_map);
        g_map = make(d, size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        g_map_bytes = g_map ? size : 0;
    }
    g_built_frame = g_map ? frame : ~0ull;
    if (g_map) wgpuQueueWriteBuffer(q, g_map, 0, words, bytes);
    return g_map != nullptr;
}

bool render(WGPUDevice d, WGPUQueue q, std::uint64_t frame, const luz::LightBox &box, int map, const luz::Tri *tris, std::size_t count, WGPUBuffer viz) {
    if (!g_tried) {
        g_tried = true;
        g_ok = build(d);
        std::fprintf(stderr, "[luz] shadow map programs %s\n", g_ok ? "built" : "FAILED: the map stays off");
    }
    g_built_frame = ~0ull;
    if (!g_ok || !viz || count == 0) return false;  // (binding 3 must hold a real buffer, even when the debug view is off)
    const std::uint64_t bytes = static_cast<std::uint64_t>(map) * map * 4;
    if (bytes != g_map_bytes) {
        if (g_map) wgpuBufferRelease(g_map);
        g_map = make(d, bytes, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        g_map_bytes = bytes;
        if (!g_map) return g_ok = false;
    }
    const std::size_t n = count < luz::kMaxTris ? count : luz::kMaxTris;
    const float params[16] = {box.right[0], box.right[1], box.right[2], box.umin, box.up[0], box.up[1], box.up[2], box.vmin,
                              box.fwd[0], box.fwd[1], box.fwd[2], box.wmin, box.texel, box.wmax, 0.0f, 0.0f};
    std::uint32_t ints[4] = {static_cast<std::uint32_t>(map), static_cast<std::uint32_t>(n), 0, 0};
    std::uint8_t blob[80];
    std::memcpy(blob, params, 64);
    std::memcpy(blob + 64, ints, 16);
    wgpuQueueWriteBuffer(q, g_params, 0, blob, sizeof blob);
    wgpuQueueWriteBuffer(q, g_tris, 0, tris, n * sizeof(luz::Tri));
    WGPUBindGroupEntry be[4];
    WGPUBuffer bufs[4] = {g_params, g_tris, g_map, viz};
    for (int i = 0; i < 4; ++i) {
        be[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        be[i].binding = i;
        be[i].buffer = bufs[i];
        be[i].size = i == 0 ? 80 : i == 1 ? n * sizeof(luz::Tri) : i == 2 ? bytes : 256ull * 256 * 4;
    }
    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout = g_layout;
    gd.entryCount = 4;
    gd.entries = be;
    WGPUBindGroup group = wgpuDeviceCreateBindGroup(d, &gd);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(d, nullptr);
    wgpuCommandEncoderClearBuffer(enc, g_map, 0, bytes);  // every frame starts empty: nothing of an earlier camera survives
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, g_raster);
    wgpuComputePassEncoderDispatchWorkgroups(pass, n < 65535 ? static_cast<std::uint32_t>(n) : 65535u, static_cast<std::uint32_t>((n + 65534) / 65535), 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    if (luz::debug_mapa()) {
        pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
        wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, g_view);
        wgpuComputePassEncoderDispatchWorkgroups(pass, 32, 32, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(q, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    wgpuBindGroupRelease(group);
    g_built_frame = frame;
    return true;
}

void release() {
    for (WGPUBuffer *b : {&g_params, &g_tris, &g_map})
        if (*b) wgpuBufferRelease(*b), *b = nullptr;
    if (g_raster) wgpuComputePipelineRelease(g_raster), g_raster = nullptr;
    if (g_view) wgpuComputePipelineRelease(g_view), g_view = nullptr;
    if (g_layout) wgpuBindGroupLayoutRelease(g_layout), g_layout = nullptr;
    g_map_bytes = 0;
    g_built_frame = ~0ull;
    g_tried = g_ok = false;
}

}  // namespace ps2::gs::gpu::luzmap
