#include "postaa.hpp"

#include <cstdio>
#include <cstring>
#include <initializer_list>

extern const char kPostAAShader[];
extern const unsigned char kSmaaArea[];
extern const unsigned char kSmaaSearch[];

namespace ps2::gs::gpu::aa {
namespace {

WGPUStringView view(const char *label) { return {label, std::strlen(label)}; }

struct Image {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;

    void release() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        view = nullptr;
        texture = nullptr;
    }
};

Image g_scene, g_edges, g_weights, g_area, g_search;
WGPUTextureView g_scene_linear = nullptr;
WGPUSampler g_bilinear = nullptr;
WGPUShaderModule g_shader = nullptr;
WGPURenderPipeline g_fxaa = nullptr, g_find_edges = nullptr, g_find_weights = nullptr, g_smaa = nullptr;
WGPUBindGroup g_edge_inputs = nullptr, g_weight_inputs = nullptr, g_final_inputs = nullptr;
Mode g_mode = Mode::off;
std::uint32_t g_width = 0, g_height = 0;
bool g_ready = false;

Image make_image(WGPUDevice device, WGPUTextureFormat format, WGPUTextureUsage usage,
                 std::uint32_t width, std::uint32_t height, const char *label, bool srgb_view = false) {
    WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
    d.label = view(label);
    d.dimension = WGPUTextureDimension_2D;
    d.size = {width, height, 1};
    d.format = format;
    d.usage = usage;
    const WGPUTextureFormat srgb = WGPUTextureFormat_RGBA8UnormSrgb;
    if (srgb_view) {
        d.viewFormatCount = 1;
        d.viewFormats = &srgb;
    }
    const auto texture = wgpuDeviceCreateTexture(device, &d);
    return {texture, texture ? wgpuTextureCreateView(texture, nullptr) : nullptr};
}

Image upload_table(WGPUDevice device, WGPUQueue queue, WGPUTextureFormat format, const unsigned char *data,
                   std::uint32_t width, std::uint32_t height, unsigned channels, const char *label) {
    auto image = make_image(device, format, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst,
                            width, height, label);
    if (!image.texture) return image;
    WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture = image.texture;
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = width * channels;
    layout.rowsPerImage = height;
    const WGPUExtent3D size{width, height, 1};
    wgpuQueueWriteTexture(queue, &dst, data, std::size_t(width) * height * channels, &layout, &size);
    return image;
}

WGPURenderPipeline pipeline(WGPUDevice device, WGPUTextureFormat format, const char *entry) {
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = g_shader;
    fragment.entryPoint = view(entry);
    fragment.targetCount = 1;
    fragment.targets = &target;
    WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.label = view(entry);
    desc.vertex.module = g_shader;
    desc.vertex.entryPoint = view("vs");
    desc.fragment = &fragment;
    return wgpuDeviceCreateRenderPipeline(device, &desc);
}

WGPUBindGroupEntry texture(std::uint32_t binding, WGPUTextureView image) {
    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
    e.binding = binding;
    e.textureView = image;
    return e;
}

WGPUBindGroup bind(WGPUDevice device, WGPURenderPipeline pass, std::initializer_list<WGPUBindGroupEntry> inputs) {
    if (!pass) return nullptr;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = wgpuRenderPipelineGetBindGroupLayout(pass, 0);
    d.entryCount = inputs.size();
    d.entries = inputs.begin();
    const auto group = wgpuDeviceCreateBindGroup(device, &d);
    wgpuBindGroupLayoutRelease(d.layout);
    return group;
}

void reset_images() {
    for (auto *group : {&g_edge_inputs, &g_weight_inputs, &g_final_inputs}) {
        if (*group) wgpuBindGroupRelease(*group);
        *group = nullptr;
    }
    if (g_scene_linear) wgpuTextureViewRelease(g_scene_linear);
    g_scene_linear = nullptr;
    g_edges.release();
    g_weights.release();
    g_scene.release();
}

bool build(WGPUDevice device, WGPUQueue queue, WGPUTextureFormat output) {
    constexpr auto usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    const bool smaa = g_mode == Mode::smaa;
    if (!g_shader) {
        WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
        source.code = view(kPostAAShader);
        WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &source.chain;
        md.label = view("output anti-aliasing");
        g_shader = wgpuDeviceCreateShaderModule(device, &md);
    }
    if (!g_bilinear) {
        WGPUSamplerDescriptor d = WGPU_SAMPLER_DESCRIPTOR_INIT;
        d.minFilter = d.magFilter = WGPUFilterMode_Linear;
        g_bilinear = wgpuDeviceCreateSampler(device, &d);
    }
    g_scene = make_image(device, WGPUTextureFormat_RGBA8Unorm, usage, g_width, g_height, "AA scene", smaa);
    if (!g_scene.view) return false;
    WGPUBindGroupEntry sampler = WGPU_BIND_GROUP_ENTRY_INIT;
    sampler.sampler = g_bilinear;
    if (!smaa) {
        if (!g_fxaa) g_fxaa = pipeline(device, output, "fxaa");
        g_final_inputs = bind(device, g_fxaa, {sampler, texture(1, g_scene.view)});
        return g_final_inputs != nullptr;
    }

    if (!g_find_edges) g_find_edges = pipeline(device, WGPUTextureFormat_RG8Unorm, "smaa_edges");
    if (!g_find_weights) g_find_weights = pipeline(device, WGPUTextureFormat_RGBA8Unorm, "smaa_weights");
    if (!g_smaa) g_smaa = pipeline(device, output, "smaa_neighborhood");
    if (!g_area.view) g_area = upload_table(device, queue, WGPUTextureFormat_RG8Unorm, kSmaaArea, 160, 80, 2, "SMAA area");
    if (!g_search.view) g_search = upload_table(device, queue, WGPUTextureFormat_R8Unorm, kSmaaSearch, 64, 16, 1, "SMAA search");
    g_edges = make_image(device, WGPUTextureFormat_RG8Unorm, usage, g_width, g_height, "SMAA edges");
    g_weights = make_image(device, WGPUTextureFormat_RGBA8Unorm, usage, g_width, g_height, "SMAA weights");
    WGPUTextureViewDescriptor linear = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    linear.format = WGPUTextureFormat_RGBA8UnormSrgb;
    g_scene_linear = wgpuTextureCreateView(g_scene.texture, &linear);
    g_edge_inputs = bind(device, g_find_edges, {texture(1, g_scene.view)});
    g_weight_inputs = bind(device, g_find_weights, {sampler, texture(2, g_edges.view), texture(3, g_area.view), texture(4, g_search.view)});
    g_final_inputs = bind(device, g_smaa, {sampler, texture(1, g_scene.view), texture(5, g_weights.view), texture(6, g_scene_linear)});
    return g_edge_inputs && g_weight_inputs && g_final_inputs;
}

void fullscreen(WGPURenderPassEncoder pass, WGPURenderPipeline pipeline, WGPUBindGroup inputs) {
    wgpuRenderPassEncoderSetPipeline(pass, pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, inputs, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
}

void render(WGPUCommandEncoder encoder, Image output, WGPURenderPipeline pipeline, WGPUBindGroup inputs, const char *label) {
    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = output.view;
    color.loadOp = WGPULoadOp_Clear;
    color.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.label = view(label);
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    const auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    fullscreen(pass, pipeline, inputs);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

}  // namespace

bool prepare(WGPUDevice device, WGPUQueue queue, WGPUTextureFormat output,
             std::uint32_t width, std::uint32_t height, Mode mode) {
    if (!width || !height) mode = Mode::off;
    if (mode == g_mode && (mode == Mode::off || (g_width == width && g_height == height))) return g_ready;
    reset_images();
    g_mode = mode;
    g_width = width;
    g_height = height;
    g_ready = mode != Mode::off && build(device, queue, output);
    if (mode != Mode::off && !g_ready)
        std::fprintf(stderr, "[gpu] output anti-aliasing unavailable; using the original presentation\n");
    return g_ready;
}

WGPUTextureView scene() { return g_scene.view; }

void weights(WGPUCommandEncoder encoder) {
    if (g_mode != Mode::smaa) return;
    render(encoder, g_edges, g_find_edges, g_edge_inputs, "SMAA edges");
    render(encoder, g_weights, g_find_weights, g_weight_inputs, "SMAA weights");
}

void draw(WGPURenderPassEncoder pass) {
    fullscreen(pass, g_mode == Mode::fxaa ? g_fxaa : g_smaa, g_final_inputs);
}

}  // namespace ps2::gs::gpu::aa
