// ReX Lighting (REX-LIGHTING-01): programs and buffer of the experimental ambient occlusion. See rexao.wgsl for the passes and
// REX-LIGHTING-01.md for the evidence behind the depth reconstruction.
#include "rexao.hpp"

#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>  // wgpuDevicePoll
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

extern const char kGsShader[];
extern const char kRexAoShader[];

namespace ps2::gs::gpu::rexao {
namespace {

constexpr const char *kEntries[kPasses] = {"rexao_depth", "rexao_main", "rexao_blur", "rexao_apply", "rexao_temporal", "rexao_gtao", "luz_rt2_trace", "luz_rt2_blur", "luz_rt2_bloom"};
// 3 planes of 640 x 512 pixels at scale 4, halved each way: 1280 x 1024 floats per plane (15 MB in all)
constexpr std::uint64_t kMaxFloatsPerPlane = 1280ull * 1024ull;

bool g_built = false, g_usable = false;
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBuffer g_buffer = nullptr;
WGPUBindGroup g_group = nullptr;
std::uint64_t g_capacity = 0;  // floats, all planes
std::uint32_t g_generation = 0;
WGPUBuffer g_luz_map = nullptr, g_luz_dummy_map = nullptr, g_luz_params = nullptr;  // not owned: the shadow map (luzmap.cpp), a 16 byte stand-in, the light block
std::uint64_t g_luz_map_bytes = 0;
bool g_luz_bindings = false;  // the layout has bindings 1 and 2 (the device allows a 9th storage buffer)

// Cuts //<tag>-BEGIN .. //<tag>-END out of the shader text.
void cut(std::string &text, const char *tag) {
    const std::string begin = std::string("//") + tag + "-BEGIN", end = std::string("//") + tag + "-END";
    const std::size_t a = text.find(begin), b = text.find(end);
    if (a != std::string::npos && b != std::string::npos && b > a) text.erase(a, b + end.size() - a);
}

WGPUStringView view(const char *s) { return WGPUStringView{s, std::strlen(s)}; }

// wgpu-native hands back an invalid object, not null, for a shader or pipeline that fails validation; used in a pass it would spoil
// the whole submit (the picture of that frame). An error scope around the creation tells, as hwdraw.cpp does for its pipelines.
void push_scope(WGPUDevice device) {
#ifndef __EMSCRIPTEN__
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_OutOfMemory);
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
#else
    (void)device;
#endif
}

bool pop_scope_failed(WGPUDevice device, const char *what) {
#ifndef __EMSCRIPTEN__
    bool bad = false;
    for (int i = 0; i < 2; ++i) {
        bool done = false;
        struct Scope { bool *done, *bad; const char *what; } scope{&done, &bad, what};
        WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUPopErrorScopeStatus, WGPUErrorType type, WGPUStringView message, void *u1, void *) {
            Scope *s = static_cast<Scope *>(u1);
            if (type != WGPUErrorType_NoError) {
                *s->bad = true;
                std::fprintf(stderr, "[rexao] %s: %.*s\n", s->what, static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
            }
            *s->done = true;
        };
        cb.userdata1 = &scope;
        wgpuDevicePopErrorScope(device, cb);
        while (!done) wgpuDevicePoll(device, true, nullptr);
    }
    return bad;
#else
    (void)device, (void)what;
    return false;
#endif
}

}  // namespace

bool build(WGPUDevice device, WGPUBindGroupLayout group0, std::uint32_t scale, WGPUComputePipeline out[kPasses], bool luz_bindings) {
    for (int i = 0; i < kPasses; ++i) out[i] = nullptr;
    if (g_built) return g_usable;
    g_built = true;
    push_scope(device);

    g_luz_bindings = luz_bindings;
    WGPUBindGroupLayoutEntry entry[3];
    for (int i = 0; i < 3; ++i) {  // 0 the planes, 1 LUZ-01's shadow map, 2 LUZ-01's light block (a uniform)
        entry[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry[i].binding = i;
        entry[i].visibility = WGPUShaderStage_Compute;
        entry[i].buffer.type = i == 2 ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_Storage;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = luz_bindings ? 3 : 1;
    ld.entries = entry;
    g_layout = wgpuDeviceCreateBindGroupLayout(device, &ld);
    const WGPUBindGroupLayout layouts[2] = {group0, g_layout};
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 2;
    pld.bindGroupLayouts = layouts;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pld);

    // gs.wgsl's helpers and bindings, then the passes. Always the built-in gs.wgsl (PS2_GS_SHADER experiments do not reach here),
    // and always with wgpu's run-time checks.
    std::string text = std::string(kGsShader) + "\n" + kRexAoShader;
    if (!luz_bindings) {  // the shader as it was before LUZ-01
        cut(text, "LUZ-A");
        cut(text, "LUZ-B");
        for (std::size_t at; (at = text.find("luz_apply(gid, x, y, k, psm, d);  //LUZ-C")) != std::string::npos;) text.erase(at, 41);
    }
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = WGPUStringView{text.data(), text.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device, &md);
    if (!module) {
        pop_scope_failed(device, "shader module");
        std::fprintf(stderr, "[rexao] shader module FAILED: ambient occlusion stays off\n");
        return false;
    }
    bool ok = true;
    for (int i = 0; i < kPasses; ++i) {
        if (!luz_bindings && i >= 6) continue;  // LUZ-RT2's passes live in the LUZ-B region (cut without the light bindings)
        WGPUConstantEntry constant = WGPU_CONSTANT_ENTRY_INIT;
        constant.key = view("SCALE");
        constant.value = static_cast<double>(scale);
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_pipeline_layout;
        cd.compute.module = module;
        cd.compute.entryPoint = view(kEntries[i]);
        cd.compute.constantCount = 1;
        cd.compute.constants = &constant;
        out[i] = wgpuDeviceCreateComputePipeline(device, &cd);
        if (!out[i]) ok = false;
    }
    wgpuShaderModuleRelease(module);
    if (pop_scope_failed(device, "shader or programs did not build")) ok = false;
    if (!ok) {
        for (int i = 0; i < kPasses; ++i)
            if (out[i]) wgpuComputePipelineRelease(out[i]), out[i] = nullptr;
        std::fprintf(stderr, "[rexao] programs FAILED: ambient occlusion stays off\n");
        return false;
    }
    g_usable = true;
    std::fprintf(stderr, "[rexao] ambient occlusion programs built (scale %u)\n", scale);
    return true;
}

namespace {
// the planes, the shadow map (or its stand-in) and the light block, as one group
bool make_group(WGPUDevice device) {
    if (g_group) wgpuBindGroupRelease(g_group), g_group = nullptr;
    if (!g_buffer || !g_layout) return false;
    if (!g_luz_bindings) {  // the planes alone
        WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
        e.binding = 0, e.buffer = g_buffer, e.size = g_capacity * 4;
        WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        gd.layout = g_layout, gd.entryCount = 1, gd.entries = &e;
        g_group = wgpuDeviceCreateBindGroup(device, &gd);
        return g_group != nullptr;
    }
    if (!g_luz_dummy_map) {
        WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.size = 16;
        bd.usage = WGPUBufferUsage_Storage;
        g_luz_dummy_map = wgpuDeviceCreateBuffer(device, &bd);
        bd.size = 1536;
        bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        g_luz_params = wgpuDeviceCreateBuffer(device, &bd);
    }
    WGPUBindGroupEntry e[3];
    for (int i = 0; i < 3; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = i;
    }
    e[0].buffer = g_buffer, e[0].size = g_capacity ? g_capacity * 4 : WGPU_WHOLE_SIZE;
    e[1].buffer = g_luz_map ? g_luz_map : g_luz_dummy_map, e[1].size = g_luz_map ? g_luz_map_bytes : 16;
    e[2].buffer = g_luz_params, e[2].size = 1536;
    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout = g_layout;
    gd.entryCount = 3;
    gd.entries = e;
    g_group = wgpuDeviceCreateBindGroup(device, &gd);
    return g_group != nullptr;
}
}  // namespace

bool bind_luz_map(WGPUDevice device, WGPUBuffer map, std::uint64_t bytes) {
    if (!g_luz_bindings || (map == g_luz_map && bytes == g_luz_map_bytes)) return g_luz_bindings;
    g_luz_map = map, g_luz_map_bytes = bytes;
    return !g_buffer || make_group(device);  // (no planes yet: ensure() builds the group with the new map)
}

void write_luz_params(WGPUQueue queue, const float values[384]) {
    if (g_luz_bindings && g_luz_params) wgpuQueueWriteBuffer(queue, g_luz_params, 0, values, 1536);
}

bool built() { return g_built; }
bool luz_bound() { return g_luz_bindings; }
bool usable() { return g_usable; }
std::uint64_t capacity() { return g_capacity; }
WGPUBindGroup group() { return g_group; }
WGPUBuffer buffer() { return g_buffer; }

std::uint32_t generation() { return g_generation; }

bool ensure(WGPUDevice device, std::uint64_t floats_per_plane, std::uint64_t planes) {
    if (!g_usable || floats_per_plane == 0 || floats_per_plane > kMaxFloatsPerPlane || planes == 0) return false;
    // round up so a small change of picture size does not make a new buffer every time
    const std::uint64_t floats = ((std::max<std::uint64_t>(floats_per_plane, 320ull * 128ull) + 4095ull) & ~4095ull) * planes;
    if (floats <= g_capacity && g_group) return true;
    if (g_group) wgpuBindGroupRelease(g_group), g_group = nullptr;
    if (g_buffer) wgpuBufferRelease(g_buffer), g_buffer = nullptr;
    ++g_generation;  // the planes start empty: a temporal history kept in them is gone
    push_scope(device);
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = floats * 4;
    bd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc;  // CopySrc: REX-LIGHTING-05 raw Z dump (investigation only)
    g_buffer = wgpuDeviceCreateBuffer(device, &bd);
    if (!g_buffer) {
        pop_scope_failed(device, "planes");
        g_capacity = 0;
        return false;
    }
    g_capacity = floats;  // (make_group sizes the planes' binding from it)
    make_group(device);
    if (pop_scope_failed(device, "planes or their group") || !g_group) {
        // the effect stays off from here on: a failure to make 15 MB is not worth a retry every frame
        if (g_group) wgpuBindGroupRelease(g_group), g_group = nullptr;
        if (g_buffer) wgpuBufferRelease(g_buffer), g_buffer = nullptr;
        g_capacity = 0;
        g_usable = false;
        std::fprintf(stderr, "[rexao] planes FAILED: ambient occlusion stays off\n");
        return false;
    }
    return true;
}

void release() {
    if (g_group) wgpuBindGroupRelease(g_group), g_group = nullptr;
    if (g_buffer) wgpuBufferRelease(g_buffer), g_buffer = nullptr;
    if (g_pipeline_layout) wgpuPipelineLayoutRelease(g_pipeline_layout), g_pipeline_layout = nullptr;
    if (g_layout) wgpuBindGroupLayoutRelease(g_layout), g_layout = nullptr;
    if (g_luz_dummy_map) wgpuBufferRelease(g_luz_dummy_map), g_luz_dummy_map = nullptr;
    if (g_luz_params) wgpuBufferRelease(g_luz_params), g_luz_params = nullptr;
    g_luz_map = nullptr, g_luz_map_bytes = 0;
    g_capacity = 0;
    g_built = g_usable = false;
}

}  // namespace ps2::gs::gpu::rexao
