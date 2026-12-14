// Native Vulkan backend (docs/modern/02-vulkan-backend.md, stages 1-4).
//
// Drop-in Renderer behind MA_RENDERER=vulkan (default stays GLES/ANGLE; the
// orchestrator wires create_platform, NOT done here). Same command stream as
// renderer_gles.cpp: textures (BGRA native, BC CPU-decoded, staging ring),
// stream rings for UP draws, baked pipelines, tile-friendly load/store,
// FIFO swapchain on the ANativeWindow, offscreen path for headless tests.
//
// Two tiers chosen from caps at runtime:
//   - legacy: Vulkan 1.1 + VkRenderPass + fully static pipelines (vivo V2244 /
//     Adreno 619: no dynamic_rendering, no extended_dynamic_state).
//   - modern: dynamic rendering + extended_dynamic_state1 when present
//     (Adreno 740-class), cutting pipeline count.
// Push descriptors are used when available (present on the 619), with a
// per-frame pool fallback.vkValidate layers are enabled in debug builds when
// present; every message is counted (zero-error assertion in tests/gfx).
//
// shortcut: UP vertex/index data and staging uploads share host-visible
// coherent rings instead of device-local copies + staging; upgrade when a
// profile shows vertex fetch or upload bandwidth as the bottleneck.
// shortcut: no uniform dedup cache (GLES BoundUniforms); every draw writes all
// four blocks. Upgrade if uniform memcpy shows in profiles (it is ~11 KB).
// upscale(): Bilinear is a GPU blit; Bicubic/SGSR1 are one fullscreen quad,
// FSR1 is EASU into a scratch target then RCAS into the destination
// (shaders: gfx/upscale_shaders.hpp, shared with the GLES backend).
// shortcut: no glitch probe / trace / skip-mask (GLES diagnostic tooling, not
// Renderer semantics). shortcut: EDS2/3 detected and logged but unused (no
// PipelineKey state maps to them).
#include "gfx/vk/renderer_vulkan.hpp"
#ifdef __ANDROID__
#include <sys/system_properties.h>  // TEMP stencil probe
#endif
#include <cstdlib>

#include "gfx/bc_decode.hpp"
#include "gfx/ff.hpp"
#include "gfx/post.hpp"
#include "gfx/upscale_shaders.hpp"
#include "gfx/sgsr2_shaders.hpp"
#include "gfx/vk/vk_capabilities.hpp"
#include "gfx/vk/vk_shader.hpp"
#include "gfx/vk/vk_translate.hpp"

#ifdef __ANDROID__
#include "../../platform/android_bridge.h"

#include <android/native_window.h>
#endif

#ifdef __ANDROID__
#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR 1
#endif
#endif
#include <vulkan/vulkan.h>

#ifdef MA_ARM_ASR
#include <host/backends/vk/ffxm_vk.h>
#include <host/ffxm_fsr2.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// TEMP stencil probe: integer Android system property (0 elsewhere).
static int sdbg_prop(const char* name) {
#ifdef __ANDROID__
    char v[92] = {};
    __system_property_get(name, v);
    return std::atoi(v);
#else
    (void)name;
    return 0;
#endif
}
namespace ma::gfx {

namespace {

// MA_VK_OFFSCREEN=WxH selects the headless present path (Linux tests, no
// window needed); MA_VK_FORCE_TIER=legacy|modern overrides tier selection;
// MA_VK_VALIDATION=1/0 overrides the debug-build default.
constexpr uint32_t kMaxFlight = 2;
// 32 MB rings like the GLES backend (32/32/32 MB vertex/index/uniform):
// a gameplay frame writes ~10 MB of uniforms (every draw rewrites all four
// blocks, no BoundUniforms dedup) plus UP vertices/indices, so 8 MB wraps
// mid-frame and overwrites draws of the same unsubmitted command buffer
// (exploded geometry + wrong textures on the V2244; GLES never wraps).
constexpr size_t kRingBytes = 32u << 20;
constexpr size_t kStagingBytes = 32u << 20;

int g_vk_shader_failed = 0;

// Uniform block sizes in bind order (VSUB/VSCB/FSUB/PSCB); the set-0
// descriptors never change (dynamic offsets select the per-draw blocks),
// so they are written once per frame, not per draw.
const VkDeviceSize kUniformBlockSize[4] = {sizeof(VertexUniforms), sizeof(VertexConstants), sizeof(FragmentUniforms),
                                           sizeof(PixelConstants)};


bool env_flag(const char* name, bool def) {
    if (const char* v = std::getenv(name); v && *v) {
        return v[0] == '1' || v[0] == 't' || v[0] == 'T';
    }
    return def;
}

uint64_t fnv_bytes(const void* data, size_t size, uint64_t seed = 0xcbf29ce484222325ull) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = seed;
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

uint32_t full_mips(uint32_t w, uint32_t h) {
    uint32_t n = 1;
    while ((std::max(w, h) >> n) > 0) {
        ++n;
    }
    return n;
}

// Image format for a texture: render targets store RGBA8 (GLES parity —
// renderer_gles.cpp keeps CPU bytes + swizzle for plain textures but real
// RGBA8 for targets), plain BGRA textures are native B8G8R8A8 (like Metal),
// BC uploads hold CPU-decoded RGBA8.
VkFormat storage_format(const TextureInfo& info) {
    if (info.format == GpuFormat::bgra8 && info.render_target) {
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    return static_cast<VkFormat>(vk::sampled_format(info.format));
}

// Arm ASR depth input: the D32S8 depth copied texel-exact into an R32F
// colour target (ASR builds D32_SFLOAT views of depth inputs, which a
// D32S8/D24S8 image cannot provide). Same quad VS as the other aux passes.
constexpr const char* kAsrDepthFs = R"(#version 320 es
precision highp float;
layout(set = 1, binding = 0) uniform highp sampler2D T_depth;
layout(location = 0) in highp vec2 v_uv;
layout(location = 0) out vec4 o;
void main() { o = vec4(texelFetch(T_depth, ivec2(gl_FragCoord.xy), 0).r); }
)";

// Debug messenger: count errors, print everything once.
VkBool32 VKAPI_PTR debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                 const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    auto* errors = static_cast<std::atomic<int>*>(user);
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        ++*errors;
    }
    static std::atomic<int> shown{0};
    if (shown++ < 40 || severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        std::fprintf(stderr, "[vulkan] validation: %s\n", data && data->pMessage ? data->pMessage : "?");
    }
    return VK_FALSE;
}

struct VulkanTexture {
    TextureInfo info;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView sampled = VK_NULL_HANDLE;  // full view (2D or cube), opaque swizzle applied
    VkImageView depth_view = VK_NULL_HANDLE;
    struct RtView {
        uint32_t face = 0;
        uint32_t level = 0;
        VkImageView view = VK_NULL_HANDLE;
    };
    std::vector<RtView> rt_views;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool zeroed = false;
};

struct VulkanBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* ptr = nullptr;
    uint32_t size = 0;
};

const VulkanTexture* as_texture(const GpuTexture* t) { return reinterpret_cast<const VulkanTexture*>(t); }
VulkanTexture* as_texture(GpuTexture* t) { return reinterpret_cast<VulkanTexture*>(t); }
VulkanBuffer* as_buffer(GpuBuffer* b) { return reinterpret_cast<VulkanBuffer*>(b); }

}  // namespace

class VulkanRenderer final : public Renderer {
  public:
    static std::unique_ptr<VulkanRenderer> create(const PresentOptions& options) {
        auto r = std::unique_ptr<VulkanRenderer>(new (std::nothrow) VulkanRenderer(options));
        if (!r || !r->init()) {
            return nullptr;
        }
        return r;
    }

    ~VulkanRenderer() override { shutdown(); }

    void set_layer(void*) override {}
    GpuTexture* create_texture(const TextureInfo& info) override;
    void destroy_texture(GpuTexture* texture) override;
    const TextureInfo& texture_info(const GpuTexture* texture) const override { return as_texture(texture)->info; }
    void upload(GpuTexture* texture, uint32_t face, uint32_t level, const void* data, uint32_t pitch) override;
    GpuBuffer* create_buffer(uint32_t size) override;
    void destroy_buffer(GpuBuffer* buffer) override;
    void update_buffer(GpuBuffer* buffer, const uint8_t* contents, uint32_t begin, uint32_t end,
                       BufferWrite write) override;
    BufferStats buffer_stats() const override { return stats_; }
    void set_targets(RenderTarget color, GpuTexture* depth) override;
    void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color, float z,
               uint32_t stencil) override;
    void draw(const DrawCall& call) override;
    bool draw_light_pools(const LightPoolPass& pass) override;
    void stretch(RenderTarget src, const Rect& src_rect, RenderTarget dst, const Rect& dst_rect, bool linear) override;
    void generate_mipmaps(GpuTexture* texture) override;
    bool read_back(RenderTarget src, void* out, uint32_t pitch) override;
    bool upscale(GpuTexture* src, GpuTexture* dst, UpscaleFilter filter, float sharpness, bool fxaa) override;
    void present(GpuTexture* backbuffer) override;
    void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) override;
    uint64_t frame() const override { return frame_; }
    uint64_t image_frame() const override { return image_frame_; }

    // Test hooks (tests/gfx/vk_backend_test.cpp).
    bool snapshot(std::vector<uint8_t>& out, uint32_t& w, uint32_t& h) const {
        if (snapshot_.empty()) {
            return false;
        }
        out = snapshot_;
        w = snapshot_w_;
        h = snapshot_h_;
        return true;
    }
    int validation_errors() const { return validation_errors_.load(); }

  private:
    explicit VulkanRenderer(const PresentOptions& options) : options_(options) {}

    bool init();
    void shutdown();
    bool init_vulkan();
    bool init_device();
    void init_capabilities();
    bool init_resources();
    bool init_offscreen(uint32_t w, uint32_t h);
    bool ensure_frame();
    void end_pass();
    // Begins a pass on the current targets (LOAD or CLEAR per attachment).
    // CLEAR is the tile-friendly path: full-target clears begin the pass
    // with clear values instead of loading then clearing.
    bool ensure_pass(VkAttachmentLoadOp color_load = VK_ATTACHMENT_LOAD_OP_LOAD,
                      VkAttachmentLoadOp depth_load = VK_ATTACHMENT_LOAD_OP_LOAD,
                      const VkClearColorValue* clear_color = nullptr,
                      const VkClearDepthStencilValue* clear_depth = nullptr);
    void submit_frame(bool wait);
    void flush_for_transfer();
    VkCommandBuffer immediate_begin();
    void immediate_end(VkCommandBuffer cb, bool wait);
    void transition(VkCommandBuffer cb, VulkanTexture* t, VkImageLayout next, VkImageAspectFlags aspect);
    void blit_image(VkCommandBuffer cb, VulkanTexture* src, VulkanTexture* dst, const Rect& sr, const Rect& dr,
                    bool linear, uint32_t src_level, uint32_t dst_level, uint32_t src_face, uint32_t dst_face);
    VkImageView rt_view(VulkanTexture* t, uint32_t face, uint32_t level);
    bool recreate_swapchain(uint32_t w, uint32_t h);
    void destroy_swapchain();
#ifdef __ANDROID__
    bool acquire_window();
#endif
    struct PipeKey {
        PipelineKey pipeline{};
        DepthStencilDesc depth_stencil{};
        uint8_t cull = 0;
        uint8_t primitive = 0;
        uint8_t wireframe = 0;
        uint8_t pad = 0;
        uint32_t color_format = 0;
        uint32_t depth_format = 0;
        bool operator==(const PipeKey& o) const noexcept { return std::memcmp(this, &o, sizeof(*this)) == 0; }
    };
    struct PipeHash {
        size_t operator()(const PipeKey& k) const noexcept {
            return static_cast<size_t>(fnv_bytes(&k, sizeof k));
        }
    };
    VkDescriptorSet alloc_set1();
    void update_fps_counter();
    float fps_ = 0.0f;
    bool present_to_swapchain(VulkanTexture* bb);
    bool present_to_offscreen(VulkanTexture* bb);
    bool shader_modules(const ShaderKey& key, VkShaderModule& vs, VkShaderModule& fs);
    VkPipeline draw_pipeline(const DrawCall& c, VkFormat color_fmt, VkFormat depth_fmt);
    PipeKey baked_key(const DrawCall& c, VkFormat color_fmt, VkFormat depth_fmt);
    // Quad/pool helper pipelines; Easu..Fxaa are the spatial-upscaler passes,
    // Sgsr2* the temporal (SGSR2 2-pass-FS) ones.
    enum class Aux : uint8_t { Quad, Pool, Easu, Rcas, Sgsr1, Bicubic, Fxaa, Sgsr2Convert, Sgsr2Upscale, AsrDepth };
    VkPipeline aux_pipeline(Aux kind, VkFormat color_fmt, VkFormat depth_fmt);
    VkPipeline aux_pipeline_build(Aux kind, VkFormat color_fmt, VkFormat depth_fmt);
    uint32_t aux_failed_ = 0;  // bit per Aux kind whose shader/pipeline failed: never retried per frame
    // One fullscreen upscaler pass: dst <- kernel(src). a/b feed the FS push block.
    bool upscale_pass(Aux kind, GpuTexture* src, GpuTexture* dst, const upscale::Vec4f& a,
                      const upscale::Vec4f& b);
    GpuTexture* upscale_scratch(uint32_t w, uint32_t h);
    GpuTexture* upscale_temp_ = nullptr;
    // SGSR2 temporal targets: motion RGBA16F at render size, zero velocity
    // bgra8 at render size, history bgra8 at display size (pre-HUD). The
    // d3d9 hook owns the reset flag; recreation on size change drops history.
    GpuTexture* temporal_motion_ = nullptr;
    GpuTexture* temporal_vel_ = nullptr;
    GpuTexture* temporal_hist_ = nullptr;
    bool temporal_target(GpuTexture*& t, uint32_t w, uint32_t h, GpuFormat fmt);
    struct Sgsr2Push {
        float dst[4];
        float src[4];
        float p[32];  // convert: clip[16] + render[2] + rcp[2] + fov = 21 used (116 B); upscale: 12 used (80 B)
    };
    struct Sgsr2Input {
        GpuTexture* tex = nullptr;
        bool depth = false;  // depth-aspect transition + depth view
        bool linear = false;  // linear clamp sampler, else nearest clamp
    };
    bool sgsr2_pass(Aux kind, GpuTexture* dst, const Sgsr2Input* inputs, uint32_t count, const Sgsr2Push& push,
                    uint32_t push_bytes);
    bool upscale_temporal(const TemporalFrame& f) override;
    // Arm ASR (MA_ARM_ASR builds): FSR2-class upscale fed by the SGSR2
    // camera motion vectors. false + why => the caller runs SGSR2 instead.
    bool upscale_asr(const TemporalFrame& f, const char*& why);
    void destroy_asr();
    struct AsrState;
    AsrState* asr_ = nullptr;
    GpuTexture* asr_depth_ = nullptr;  // r32f copy of the D32S8 depth
    TemporalAlgo last_temporal_algo_ = TemporalAlgo::Sgsr2;

public:
    TemporalAlgo last_temporal_algo() const { return last_temporal_algo_; }
    bool asr_features() const { return asr_features_; }

private:
    bool asr_features_ = false;  // device created with ASR's shader features (fp16 + quad + extTypes + fragStores)
    bool asr_capable_ = false;   // features present and no ASR failure so far
    VkSampler sampler_for(const SamplerDesc& desc, bool mipmapped);
    VkSampler nearest_sampler() {
        SamplerDesc d{};
        d.address_u = d.address_v = d.address_w = 3;
        d.mag = d.min = 1;
        return sampler_for(d, false);
    }
    VkSampler linear_sampler() {
        SamplerDesc d{};
        d.address_u = d.address_v = d.address_w = 3;
        d.mag = d.min = 2;
        return sampler_for(d, false);
    }
    uint64_t write_uniforms(const DrawCall& c, VkDeviceSize offsets[4]);
    void bind_textures(const DrawCall& c, VkCommandBuffer cb, VkPipelineLayout layout, bool push);
    void apply_viewport_scissor(const DrawCall& c, const Viewport& vp, uint32_t tw, uint32_t th);
    void capture(GpuTexture* t, const std::filesystem::path& path);
    bool should_capture(uint64_t n) const;
    void report_progress();
    void garbage_collect(bool all);
    VkDeviceSize align_up(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) & ~(a - 1); }

    struct Ring {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        uint8_t* ptr = nullptr;
        size_t size = 0;
        size_t used = 0;
        uint64_t lap = 0;
        struct Fence {
            VkFence fence = VK_NULL_HANDLE;
            RingSpan span{};
            uint64_t submit = 0;
        };
        std::vector<Fence> fences;
    };
    bool ring_init(Ring& r, size_t bytes, VkBufferUsageFlags usage);
    void ring_destroy(Ring& r);
    // offset in bytes, or ~0u on overflow (caller drops the draw, like GLES
    // returning 0 from Ring::write when bytes > size... here wrap+wait).
    VkDeviceSize ring_write(Ring& r, const void* data, size_t bytes, size_t alignment);
    void ring_close(Ring& r, VkFence fence, uint64_t submit);

    struct Slot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquire = VK_NULL_HANDLE;
        VkSemaphore release = VK_NULL_HANDLE;
        bool recording = false;
        // True when `fence` is signaled or owned by a successful submit, so
        // waiting on it terminates. ensure_frame resets the fence; if the
        // frame is then abandoned (acquire/descriptor failure) it is never
        // submitted, and Turnip's KGSL backend blocks forever waiting on an
        // unsubmitted fence.
        bool fence_live = true;
    };
    struct FramebufferKey {
        VkImageView color = VK_NULL_HANDLE;
        VkImageView depth = VK_NULL_HANDLE;
        VkRenderPass pass = VK_NULL_HANDLE;
        auto operator<=>(const FramebufferKey&) const = default;
    };
    struct FramebufferHash {
        size_t operator()(const FramebufferKey& k) const noexcept {
            return std::hash<void*>{}(k.color) * 31 + std::hash<void*>{}(k.depth) * 131 +
                   std::hash<void*>{}(k.pass);
        }
    };

    PresentOptions options_;
    bool ok_ = false;
    // Instance/device.
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    PFN_vkCreateDebugUtilsMessengerEXT pfn_create_messenger_ = nullptr;
    PFN_vkDestroyDebugUtilsMessengerEXT pfn_destroy_messenger_ = nullptr;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    std::string driver_;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queue_family_ = 0;
    // Caps -> tiers.
    bool has_dynamic_ = false;
    bool has_eds1_ = false;
    bool has_eds2_ = false;
    bool has_eds3_ = false;
    bool has_push_ = false;
    bool wire_supported_ = false;
    bool d32_supported_ = true;
    bool anisotropy_ = false;
    uint32_t max_push_ = 0;
    bool blit_bgra_ = false;
    bool blit_rgba_ = false;
    bool blit_swap_ = false;
    VkDeviceSize ubo_align_ = 256;
    VkDeviceSize staging_align_ = 4;
    PFN_vkCmdBeginRenderingKHR pfn_begin_rendering_ = nullptr;
    PFN_vkCmdEndRenderingKHR pfn_end_rendering_ = nullptr;
    PFN_vkCmdPushDescriptorSetKHR pfn_push_set_ = nullptr;
    // EDS1 entry points are loaded by name (the instance stays 1.1 so core
    // 1.3 symbols may not be linked; EXT names resolve via the device).
    PFN_vkCmdSetCullMode pfn_set_cull_ = nullptr;
    PFN_vkCmdSetFrontFace pfn_set_front_face_ = nullptr;
    PFN_vkCmdSetPrimitiveTopology pfn_set_topology_ = nullptr;
    PFN_vkCmdSetDepthTestEnable pfn_set_depth_test_ = nullptr;
    PFN_vkCmdSetDepthWriteEnable pfn_set_depth_write_ = nullptr;
    PFN_vkCmdSetDepthCompareOp pfn_set_depth_compare_ = nullptr;
    PFN_vkCmdSetStencilTestEnable pfn_set_stencil_test_ = nullptr;
    PFN_vkCmdSetStencilOp pfn_set_stencil_op_ = nullptr;
    // Resources.
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    bool pipe_cache_dirty_ = false;
    std::string shader_cache_;
    VkDescriptorSetLayout set_layout0_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout1_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout push_layout1_ = VK_NULL_HANDLE;
    VkPipelineLayout game_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout aux_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool frame_pool_[kMaxFlight] = {};
    VkDescriptorSet frame_set0_[kMaxFlight] = {};
    Ring vertex_ring_{};
    Ring index_ring_{};
    Ring uniform_ring_{};
    Ring staging_ring_{};
    std::vector<uint8_t> scratch_;
    struct ShaderPair {
        VkShaderModule vs = VK_NULL_HANDLE;
        VkShaderModule fs = VK_NULL_HANDLE;
    };
    struct ShaderKeyHash {
        size_t operator()(const ShaderKey& k) const noexcept { return static_cast<size_t>(hash_key(k)); }
    };
    struct ShaderKeyEqual {
        bool operator()(const ShaderKey& a, const ShaderKey& b) const noexcept {
            return std::memcmp(&a, &b, sizeof a) == 0;
        }
    };
    std::unordered_map<ShaderKey, ShaderPair, ShaderKeyHash, ShaderKeyEqual> shaders_;
    std::unordered_map<PipeKey, VkPipeline, PipeHash> pipelines_;
    struct SamplerKey {
        SamplerDesc desc{};
        bool mipmapped = false;
        uint8_t pad[7] = {};
        bool operator==(const SamplerKey& o) const noexcept { return std::memcmp(this, &o, sizeof(*this)) == 0; }
    };
    struct SamplerKeyHash {
        size_t operator()(const SamplerKey& k) const noexcept {
            return static_cast<size_t>(fnv_bytes(&k, sizeof k));
        }
    };
    std::unordered_map<SamplerKey, VkSampler, SamplerKeyHash> samplers_;
    std::vector<VkDescriptorPool> overflow_pools_;
    std::unordered_set<VulkanTexture*> live_textures_;
    std::unordered_set<VulkanBuffer*> live_buffers_;
    std::map<uint64_t, VkRenderPass> render_passes_;
    std::unordered_map<FramebufferKey, VkFramebuffer, FramebufferHash> framebuffers_;
    VkBuffer dummy_uniform_ = VK_NULL_HANDLE;
    VkDeviceMemory dummy_uniform_mem_ = VK_NULL_HANDLE;
    VulkanTexture* dummy_texture_ = nullptr;
    VkSampler dummy_sampler_ = VK_NULL_HANDLE;
    // Frame state.
    Slot slots_[kMaxFlight]{};
    VkCommandPool transient_pool_ = VK_NULL_HANDLE;
    uint32_t slot_ = 0;
    uint64_t submit_id_ = 0;
    bool frame_has_work_ = false;
    bool pass_open_ = false;
    bool pass_dynamic_ = false;
    RenderTarget pass_color_{};
    GpuTexture* pass_depth_ = nullptr;
    VkRenderPass pass_render_pass_ = VK_NULL_HANDLE;
    VkFramebuffer pass_framebuffer_ = VK_NULL_HANDLE;
    uint32_t pass_w_ = 1;
    uint32_t pass_h_ = 1;
    VkPipeline last_pipeline_ = VK_NULL_HANDLE;
    // Targets.
    RenderTarget color_{};
    GpuTexture* depth_ = nullptr;
    // Swapchain / offscreen.
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
#ifdef __ANDROID__
    PFN_vkCreateAndroidSurfaceKHR pfn_create_android_surface_ = nullptr;
#endif
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchain_format_ = VK_FORMAT_UNDEFINED;
    uint32_t swapchain_w_ = 0;
    uint32_t swapchain_h_ = 0;
    VkSurfaceTransformFlagBitsKHR swapchain_transform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    // caps.currentTransform when the swapchain was created (the panel
    // rotation), distinct from the preTransform we chose.
    VkSurfaceTransformFlagBitsKHR swapchain_surface_transform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    bool swapchain_transform_logged_ = false;
    struct SwapImage {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    };
    std::vector<SwapImage> swap_images_;
    uint64_t surface_generation_ = ~0ull;
#ifdef __ANDROID__
    ANativeWindow* window_ = nullptr;
#endif
    bool offscreen_ = false;
    uint32_t offscreen_w_ = 0;
    uint32_t offscreen_h_ = 0;
    VulkanTexture* offscreen_image_ = nullptr;
    VkBuffer snapshot_buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory snapshot_mem_ = VK_NULL_HANDLE;
    void* snapshot_ptr_ = nullptr;
    std::vector<uint8_t> snapshot_;
    uint32_t snapshot_w_ = 0;
    uint32_t snapshot_h_ = 0;
    // Garbage retired after in-flight submits complete.
    struct Garbage {
        uint64_t submit = 0;
        std::vector<std::function<void()>> free;
    };
    std::vector<Garbage> garbage_;
    // Stats/diag.
    BufferStats stats_{};
    std::atomic<int> validation_errors_{0};
    GpuTexture* image_ = nullptr;
    uint64_t frame_ = 0;
    uint64_t image_frame_ = 0;
    uint64_t hidden_frames_ = 0;
    uint64_t draws_ = 0;
    uint64_t sdbg_[5] = {};
    int sdbg_cull_[2] = {-1, -1}; int sdbg_mode_ = 0; bool sdbg_clamp_ok_ = false; int sdbg_q_[4] = {};  // TEMP stencil-shadow probe: incr, decr, quad, no-depth, total stencil
    uint64_t programs_built_ = 0;
    uint64_t cache_hits_ = 0;
    uint64_t fps_frames_ = 0;
    std::chrono::steady_clock::time_point fps_since_{};
    std::chrono::steady_clock::time_point last_report_{};
    uint64_t reported_frames_ = 0;
};

// ---------------------------------------------------------------- init ---

bool VulkanRenderer::init() {
    if (const char* t = std::getenv("MA_VK_FORCE_TIER"); t && *t) {
        std::fprintf(stderr, "[vulkan] tier override: %s\n", t);
    }
    if (!init_vulkan()) {
        return false;
    }
    if (!init_device()) {
        return false;
    }
    init_capabilities();
    if (!init_resources()) {
        return false;
    }
    ok_ = true;
    std::fprintf(stderr, "[vulkan] backend ready (%s), MA_RENDERER=vulkan\n", driver_.c_str());
    set_renderer_label(driver_.find("Turnip") != std::string::npos ? "Vulkan (Turnip)" : "Vulkan");
    return true;
}

bool VulkanRenderer::init_vulkan() {
    if (const char* wh = std::getenv("MA_VK_OFFSCREEN"); wh && *wh) {
        if (std::sscanf(wh, "%ux%u", &offscreen_w_, &offscreen_h_) == 2 && offscreen_w_ > 0 && offscreen_h_ > 0) {
            offscreen_ = true;
        }
    }
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "ma-vulkan";
    // Highest instance version the loader supports (dynamic rendering and
    // EDS core entry points need 1.3+; a 1.0 loader keeps the 1.1 default and
    // the EXT proc-name path below still works).
    uint32_t want_instance = VK_API_VERSION_1_1;
    if (auto pfn_ver = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
            vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"))) {
        uint32_t loader = 0;
        if (pfn_ver(&loader) == VK_SUCCESS && loader > want_instance) {
            want_instance = std::min(loader, static_cast<uint32_t>(VK_API_VERSION_1_3));
        }
    }
    app.apiVersion = want_instance;
    std::vector<const char*> exts;
#ifdef __ANDROID__
    if (!offscreen_) {
        exts.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        exts.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
    }
#endif
    bool want_validation = false;
#ifndef NDEBUG
    want_validation = true;
#endif
    want_validation = env_flag("MA_VK_VALIDATION", want_validation);
    uint32_t layer_count = 0;
    vkEnumerateInstanceLayerProperties(&layer_count, nullptr);
    std::vector<VkLayerProperties> layers(layer_count);
    if (layer_count) {
        vkEnumerateInstanceLayerProperties(&layer_count, layers.data());
    }
    const char* validation_layer = "VK_LAYER_KHRONOS_validation";
    bool have_layer = false;
    for (const auto& l : layers) {
        if (std::strcmp(l.layerName, validation_layer) == 0) {
            have_layer = true;
        }
    }
    std::vector<const char*> layer_names;
    if (want_validation) {
        if (have_layer) {
            layer_names.push_back(validation_layer);
            exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        } else {
            std::fprintf(stderr, "[vulkan] validation requested but layer missing\n");
        }
    } else if (have_layer) {
        // Messenger without the layer still reports loader messages; keep it
        // debug-only to avoid release overhead.
    }
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ici.ppEnabledExtensionNames = exts.data();
    ici.enabledLayerCount = static_cast<uint32_t>(layer_names.size());
    ici.ppEnabledLayerNames = layer_names.data();
    if (vkCreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) {
        std::fprintf(stderr, "[vulkan] vkCreateInstance failed\n");
        return false;
    }
    pfn_create_messenger_ =
        reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
    pfn_destroy_messenger_ = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
    if (pfn_create_messenger_ && want_validation && have_layer) {
        VkDebugUtilsMessengerCreateInfoEXT mi{};
        mi.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        mi.pfnUserCallback = debug_callback;
        mi.pUserData = &validation_errors_;
        pfn_create_messenger_(instance_, &mi, nullptr, &messenger_);
    }
#ifdef __ANDROID__
    pfn_create_android_surface_ =
        reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(vkGetInstanceProcAddr(instance_, "vkCreateAndroidSurfaceKHR"));
#endif
    return true;
}

bool VulkanRenderer::init_device() {
    uint32_t nd = 0;
    vkEnumeratePhysicalDevices(instance_, &nd, nullptr);
    std::vector<VkPhysicalDevice> devs(nd);
    if (nd) {
        vkEnumeratePhysicalDevices(instance_, &nd, devs.data());
    }
    for (VkPhysicalDevice d : devs) {
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &nq, nullptr);
        std::vector<VkQueueFamilyProperties> q(nq);
        if (nq) {
            vkGetPhysicalDeviceQueueFamilyProperties(d, &nq, q.data());
        }
        for (uint32_t i = 0; i < nq; ++i) {
            if (q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                physical_ = d;
                queue_family_ = i;
                break;
            }
        }
        if (physical_) {
            break;
        }
    }
    if (!physical_) {
        std::fprintf(stderr, "[vulkan] no graphics queue found\n");
        return false;
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_, &props);
    driver_ = std::format("{}|{}", props.deviceName, props.driverVersion);
    // Device extensions: enable what is advertised (Vulkan 1.1 has none of
    // these in core; on 1.3+ the KHR ones may be absent as extensions).
    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &ne, nullptr);
    std::vector<VkExtensionProperties> exts(ne);
    if (ne) {
        vkEnumerateDeviceExtensionProperties(physical_, nullptr, &ne, exts.data());
    }
    auto has = [&](const char* name) {
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, name) == 0) {
                return true;
            }
        }
        return false;
    };
    std::vector<const char*> dev_exts;
#ifndef __ANDROID__
    (void)0;  // offscreen needs no device extensions
#else
    if (!offscreen_) {
        if (!has(VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            std::fprintf(stderr, "[vulkan] swapchain extension missing\n");
            return false;
        }
        dev_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
#endif
    bool want_dynamic = has(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) || props.apiVersion >= VK_API_VERSION_1_3;
    bool want_eds1 = has(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
    bool want_eds2 = has(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME);
    bool want_eds3 = has(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
    bool want_push = has(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
    if (want_dynamic && has(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
        // Enable the KHR alias when advertised (any device version) so the
        // KHR proc names resolve; core names are tried too at load time.
        dev_exts.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    }
    if (want_eds1) {
        dev_exts.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
    }
    if (want_eds2) {
        dev_exts.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME);
    }
    if (want_eds3) {
        dev_exts.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
    }
    if (want_push) {
        dev_exts.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
    }
    VkPhysicalDeviceFeatures feats{};
    vkGetPhysicalDeviceFeatures(physical_, &feats);
    anisotropy_ = feats.samplerAnisotropy != 0;
    // pNext feature chain, only for advertised extensions (unknown structs
    // fail device creation).
    VkPhysicalDeviceDynamicRenderingFeaturesKHR dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT eds1{};
    eds1.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT;
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT eds2{};
    eds2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT;
    // EDS3 has no single enable: its per-state features stay off (backend
    // only logs its presence); requesting none keeps device creation valid.
    void** tail = nullptr;
    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.features.samplerAnisotropy = feats.samplerAnisotropy;
    wire_supported_ = feats.fillModeNonSolid != 0;
    f2.features.fillModeNonSolid = feats.fillModeNonSolid;
    f2.features.depthClamp = feats.depthClamp;  // TEMP stencil-shadow probe
    sdbg_clamp_ok_ = feats.depthClamp != 0;
    f2.features.depthBiasClamp = VK_FALSE;
    f2.features.sampleRateShading = VK_FALSE;
    tail = &f2.pNext;
    *tail = nullptr;
    if ((props.apiVersion >= VK_API_VERSION_1_3 || has(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) && want_dynamic) {
        dyn.dynamicRendering = VK_TRUE;
        *tail = &dyn;
        tail = &dyn.pNext;
        has_dynamic_ = true;
    }
    if (want_eds1) {
        eds1.extendedDynamicState = VK_TRUE;
        *tail = &eds1;
        tail = &eds1.pNext;
        has_eds1_ = true;
    }
    if (want_eds2) {
        eds2.extendedDynamicState2 = VK_TRUE;
        *tail = &eds2;
        tail = &eds2.pNext;
        has_eds2_ = true;
    }
    // has_eds3_ records extension presence for logging only (see shortcut in
    // the header comment); no EDS3 dynamic state is used.
    has_eds3_ = want_eds3;
    has_push_ = want_push;
    // Arm ASR ships only 16-bit SPIR-V: Float16 + Int16 everywhere, quad
    // subgroup ops on fp16 and storage-image writes from its fragment
    // passes. Those need shaderSubgroupExtendedTypes (KHR on 1.1 devices)
    // and fragmentStoresAndAtomics on top of the float16 gate.
    VkPhysicalDeviceShaderFloat16Int8Features f16{};
    f16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;
    VkPhysicalDeviceShaderSubgroupExtendedTypesFeatures sext{};
    sext.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES;
    VkPhysicalDeviceSubgroupSizeControlFeatures ssc{};
    ssc.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
    if (props.apiVersion >= VK_API_VERSION_1_1 && feats.shaderInt16 && feats.fragmentStoresAndAtomics &&
        feats.shaderStorageImageExtendedFormats &&
        (props.apiVersion >= VK_API_VERSION_1_2 || has(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME)) &&
        (props.apiVersion >= VK_API_VERSION_1_2 ||
         has(VK_KHR_SHADER_SUBGROUP_EXTENDED_TYPES_EXTENSION_NAME))) {
        VkPhysicalDeviceFeatures2 q{};
        q.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        q.pNext = &f16;
        f16.pNext = &sext;
        vkGetPhysicalDeviceFeatures2(physical_, &q);
        f16.pNext = nullptr;
        VkPhysicalDeviceSubgroupProperties sg{};
        sg.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
        VkPhysicalDeviceProperties2 p2{};
        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &sg;
        vkGetPhysicalDeviceProperties2(physical_, &p2);
        const bool quad = (sg.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0 &&
                          (sg.supportedOperations & VK_SUBGROUP_FEATURE_QUAD_BIT) != 0;
        if (f16.shaderFloat16 && sext.shaderSubgroupExtendedTypes && quad) {
            if (props.apiVersion < VK_API_VERSION_1_2) {
                dev_exts.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
                dev_exts.push_back(VK_KHR_SHADER_SUBGROUP_EXTENDED_TYPES_EXTENSION_NAME);
            }
            f16.pNext = nullptr;
            f16.shaderInt8 = VK_FALSE;
            *tail = &f16;
            tail = &f16.pNext;
            sext.shaderSubgroupExtendedTypes = VK_TRUE;
            *tail = &sext;
            tail = &sext.pNext;
            // ASR pins wave64 on 32/64-lane GPUs (desktop RDNA), which needs
            // subgroupSizeControl enabled; harmless where it is never used.
            if (props.apiVersion >= VK_API_VERSION_1_3) {
                VkPhysicalDeviceSubgroupSizeControlFeatures ssc_q{};
                ssc_q.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
                VkPhysicalDeviceFeatures2 q2{};
                q2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                q2.pNext = &ssc_q;
                vkGetPhysicalDeviceFeatures2(physical_, &q2);
                if (ssc_q.subgroupSizeControl) {
                    ssc.subgroupSizeControl = VK_TRUE;
                    *tail = &ssc;
                    tail = &ssc.pNext;
                }
            }
            f2.features.shaderInt16 = VK_TRUE;
            f2.features.shaderStorageImageExtendedFormats = VK_TRUE;
            f2.features.fragmentStoresAndAtomics = VK_TRUE;
            asr_features_ = asr_capable_ = true;
        }
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi{};
    qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qi.queueFamilyIndex = queue_family_;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
    dci.ppEnabledExtensionNames = dev_exts.data();
    if (vkCreateDevice(physical_, &dci, nullptr, &device_) != VK_SUCCESS) {
        std::fprintf(stderr, "[vulkan] vkCreateDevice failed\n");
        return false;
    }
    vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
    auto load_device_fn = [&](const char* ext, const char* core) {
        if (void* p = reinterpret_cast<void*>(vkGetDeviceProcAddr(device_, ext))) {
            return p;
        }
        return reinterpret_cast<void*>(vkGetDeviceProcAddr(device_, core));
    };
    if (props.apiVersion >= VK_API_VERSION_1_3 || has(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
        // KHR name when the extension is enabled, core name on 1.3+ drivers.
        pfn_begin_rendering_ = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(
            load_device_fn("vkCmdBeginRenderingKHR", "vkCmdBeginRendering"));
        pfn_end_rendering_ = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(
            load_device_fn("vkCmdEndRenderingKHR", "vkCmdEndRendering"));
        if (!pfn_begin_rendering_ || !pfn_end_rendering_) {
            has_dynamic_ = false;
            pfn_begin_rendering_ = nullptr;
            pfn_end_rendering_ = nullptr;
        }
    } else {
        has_dynamic_ = false;
    }
    if (has_eds1_) {
        // EXT names work with the 1.1 instance; core names need 1.3+.
        pfn_set_cull_ = reinterpret_cast<PFN_vkCmdSetCullMode>(load_device_fn("vkCmdSetCullModeEXT", "vkCmdSetCullMode"));
        pfn_set_front_face_ = reinterpret_cast<PFN_vkCmdSetFrontFace>(
            load_device_fn("vkCmdSetFrontFaceEXT", "vkCmdSetFrontFace"));
        pfn_set_topology_ = reinterpret_cast<PFN_vkCmdSetPrimitiveTopology>(
            load_device_fn("vkCmdSetPrimitiveTopologyEXT", "vkCmdSetPrimitiveTopology"));
        pfn_set_depth_test_ = reinterpret_cast<PFN_vkCmdSetDepthTestEnable>(
            load_device_fn("vkCmdSetDepthTestEnableEXT", "vkCmdSetDepthTestEnable"));
        pfn_set_depth_write_ = reinterpret_cast<PFN_vkCmdSetDepthWriteEnable>(
            load_device_fn("vkCmdSetDepthWriteEnableEXT", "vkCmdSetDepthWriteEnable"));
        pfn_set_depth_compare_ = reinterpret_cast<PFN_vkCmdSetDepthCompareOp>(
            load_device_fn("vkCmdSetDepthCompareOpEXT", "vkCmdSetDepthCompareOp"));
        pfn_set_stencil_test_ = reinterpret_cast<PFN_vkCmdSetStencilTestEnable>(
            load_device_fn("vkCmdSetStencilTestEnableEXT", "vkCmdSetStencilTestEnable"));
        pfn_set_stencil_op_ = reinterpret_cast<PFN_vkCmdSetStencilOp>(
            load_device_fn("vkCmdSetStencilOpEXT", "vkCmdSetStencilOp"));
        if (!pfn_set_cull_ || !pfn_set_front_face_ || !pfn_set_topology_ || !pfn_set_depth_test_ ||
            !pfn_set_depth_write_ || !pfn_set_depth_compare_ || !pfn_set_stencil_test_ || !pfn_set_stencil_op_) {
            std::fprintf(stderr, "[vulkan] EDS1 entry points missing, using baked state\n");
            has_eds1_ = false;
        }
    }
    if (has_push_) {
        pfn_push_set_ = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(
            vkGetDeviceProcAddr(device_, "vkCmdPushDescriptorSetKHR"));
        if (!pfn_push_set_) {
            has_push_ = false;
        }
    }
    // Tier override for tests (exercises both paths on one GPU).
    if (const char* t = std::getenv("MA_VK_FORCE_TIER"); t && *t) {
        if (std::strcmp(t, "legacy") == 0) {
            has_dynamic_ = false;
            has_eds1_ = false;
            has_push_ = false;
            pfn_push_set_ = nullptr;
        } else if (std::strcmp(t, "modern") == 0 && (!has_dynamic_ || !pfn_begin_rendering_)) {
            std::fprintf(stderr, "[vulkan] modern tier forced but unavailable\n");
            return false;
        }
    }
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(physical_, VK_FORMAT_D32_SFLOAT_S8_UINT, &fp);
    d32_supported_ =
        (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0 &&
        (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    {  // TEMP stencil probe: setprop debug.ma.d24 1 forces D24_UNORM_S8 (read at init)
        if (sdbg_prop("debug.ma.d24") == 1) {
            d32_supported_ = false;
        }
        std::fprintf(stderr, "[vulkan] SDBG depth format %s\n", d32_supported_ ? "D32S8" : "D24S8");
    }
    auto blit_bits = [&](VkFormat f, VkFormatFeatureFlags need) {
        VkFormatProperties p{};
        vkGetPhysicalDeviceFormatProperties(physical_, f, &p);
        return (p.optimalTilingFeatures & need) == need;
    };
    blit_bgra_ = blit_bits(VK_FORMAT_B8G8R8A8_UNORM,
                           VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT);
    blit_rgba_ = blit_bits(VK_FORMAT_R8G8B8A8_UNORM,
                           VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT);
    ubo_align_ = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16);
    staging_align_ = std::max<VkDeviceSize>(props.limits.optimalBufferCopyOffsetAlignment, 4);
    return true;
}

void VulkanRenderer::init_capabilities() {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_, &props);
    uint32_t push_max = 0;
    if (has_push_) {
        VkPhysicalDevicePushDescriptorPropertiesKHR push{};
        push.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR;
        VkPhysicalDeviceProperties2 p2{};
        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &push;
        vkGetPhysicalDeviceProperties2(physical_, &p2);
        push_max = push.maxPushDescriptors;
    }
    max_push_ = push_max;
    std::fprintf(stderr,
                 "[vulkan] %s api=%u.%u.%u tier=%s eds1=%d eds2=%d eds3=%d push=%d(max %u) depth32=%d aniso=%d "
                 "ubo_align=%llu staging_align=%llu copy_row_pitch=%llu noncoherent=%llu storage_align=%llu\n",
                 props.deviceName, VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
                 VK_VERSION_PATCH(props.apiVersion), has_dynamic_ ? "modern" : "legacy", has_eds1_, has_eds2_,
                 has_eds3_, has_push_, push_max, d32_supported_ ? 1 : 0, anisotropy_ ? 1 : 0,
                 static_cast<unsigned long long>(ubo_align_),
                 static_cast<unsigned long long>(staging_align_),
                 static_cast<unsigned long long>(props.limits.optimalBufferCopyRowPitchAlignment),
                 static_cast<unsigned long long>(props.limits.nonCoherentAtomSize),
                 static_cast<unsigned long long>(props.limits.minStorageBufferOffsetAlignment));
    // Vertex formats the backend uses (D3DCOLOR etc.): log VERTEX_BUFFER_BIT
    // once, Adreno 619 may lack BGRA vertex fetch where RADV succeeds.
    for (uint32_t fmt : {44u, 37u, 41u, 82u, 96u, 78u, 92u, 77u, 91u, 64u, 65u, 83u, 97u, 100u, 103u, 106u, 109u}) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physical_, static_cast<VkFormat>(fmt), &fp);
        std::fprintf(stderr, "[vulkan] vertexfmt %u vertex=%d\n", fmt,
                     (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) != 0);
    }
}

// ------------------------------------------------------- memory/rings ---

namespace {

uint32_t memory_type(VkPhysicalDevice physical, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties m{};
    vkGetPhysicalDeviceMemoryProperties(physical, &m);
    for (uint32_t i = 0; i < m.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (m.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    return ~0u;
}

}  // namespace

bool VulkanRenderer::ring_init(Ring& r, size_t bytes, VkBufferUsageFlags usage) {
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = bytes;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bi, nullptr, &r.buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, r.buffer, &req);
    uint32_t type = memory_type(physical_, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type == ~0u) {
        return false;
    }
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (vkAllocateMemory(device_, &ai, nullptr, &r.memory) != VK_SUCCESS) {
        return false;
    }
    vkBindBufferMemory(device_, r.buffer, r.memory, 0);
    void* ptr = nullptr;
    if (vkMapMemory(device_, r.memory, 0, req.size, 0, &ptr) != VK_SUCCESS) {
        return false;
    }
    r.ptr = static_cast<uint8_t*>(ptr);
    r.size = static_cast<size_t>(req.size);
    return true;
}

void VulkanRenderer::ring_destroy(Ring& r) {
    if (r.ptr) {
        vkUnmapMemory(device_, r.memory);
        r.ptr = nullptr;
    }
    if (r.buffer) {
        vkDestroyBuffer(device_, r.buffer, nullptr);
        r.buffer = VK_NULL_HANDLE;
    }
    if (r.memory) {
        vkFreeMemory(device_, r.memory, nullptr);
        r.memory = VK_NULL_HANDLE;
    }
}

bool ring_span_overlaps(const RingSpan& span, uint64_t lap, size_t at, size_t bytes, size_t ring_size) {
    if (bytes == 0 || lap < span.start_lap) {
        return false;
    }
    // Two or more laps old: the data was necessarily reused since, unless the
    // submit is still in flight behind several wraps (pathological slow GPU +
    // huge frames); waiting is instant when it already completed.
    if (span.end_lap + 1 < lap) {
        return true;
    }
    // Current and previous generation slices: at generation `lap` only offsets
    // [0, at) were reused so far, so the span's slice at either generation
    // still holds live data where it intersects the write.
    for (uint64_t g = (lap > 0 ? lap - 1 : 0); g <= lap; ++g) {
        if (g < span.start_lap || g > span.end_lap) {
            continue;
        }
        size_t lo = (g == span.start_lap) ? span.start : 0;
        size_t hi = (g == span.end_lap) ? span.end : ring_size;
        if (lo < hi && at < hi && at + bytes > lo) {
            return true;
        }
    }
    return false;
}

VkDeviceSize VulkanRenderer::ring_write(Ring& r, const void* data, size_t bytes, size_t alignment) {
    if (!r.ptr || bytes == 0 || bytes > r.size) {
        return ~0ull;
    }
    VkDeviceSize at = align_up(r.used, alignment);
    if (at + bytes > r.size) {
        at = 0;
        ++r.lap;
    }
    // Never overwrite data a submitted frame may still read (same scheme as
    // the GLES Ring::wait_for, keyed on submit order instead of a GL sync).
    // A submit's footprint is the circular span between closes (it may cross
    // a lap when a frame wraps the ring), so every in-flight span this write
    // intersects must complete first; waiting on the oldest one only is not
    // enough. Signaled fences return at once.
    for (const auto& f : r.fences) {
        if (f.fence == VK_NULL_HANDLE) {
            continue;
        }
        if (!ring_span_overlaps(f.span, r.lap, static_cast<size_t>(at), bytes, r.size)) {
            continue;
        }
        if (vkWaitForFences(device_, 1, &f.fence, VK_TRUE, 2'000'000'000ull) != VK_SUCCESS) {
            vkDeviceWaitIdle(device_);  // never tear ring data the GPU reads
        }
    }
    std::memcpy(r.ptr + at, data, bytes);
    r.used = static_cast<size_t>(at + bytes);
    return at;
}

void VulkanRenderer::ring_close(Ring& r, VkFence fence, uint64_t submit) {
    // One entry per submit is enough (two slots in flight); drop the oldest.
    if (r.fences.size() >= 4) {
        r.fences.erase(r.fences.begin());
    }
    // The footprint starts where the previous submit's ended (empty when
    // nothing was written since: start == end on the same lap).
    RingSpan span{};
    if (!r.fences.empty()) {
        span.start = r.fences.back().span.end;
        span.start_lap = r.fences.back().span.end_lap;
    }
    span.end = r.used;
    span.end_lap = r.lap;
    r.fences.push_back({fence, span, submit});
}

// ---------------------------------------------------------- resources ---

bool VulkanRenderer::init_resources() {
    if (const char* dir = std::getenv("MA_SHADER_CACHE"); dir && *dir) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!ec) {
            shader_cache_ = dir;
        }
    }
    // Persistent pipeline cache namespaced by driver UUID + version (mirrors
    // the GLES program-binary cache keyed by driver + GLSL source).
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_, &props);
    std::vector<uint8_t> initial;
    if (!shader_cache_.empty()) {
        char name[64];
        uint64_t uuid_lo = 0;
        std::memcpy(&uuid_lo, props.pipelineCacheUUID, sizeof uuid_lo);
        std::snprintf(name, sizeof name, "vk_pcache_%016llx_%u.bin", static_cast<unsigned long long>(uuid_lo),
                      vk::kVkPipelineCacheVersion);
        FILE* f = std::fopen((std::filesystem::path(shader_cache_) / name).string().c_str(), "rb");
        if (f) {
            uint8_t chunk[1 << 16];
            size_t n;
            while ((n = std::fread(chunk, 1, sizeof chunk, f)) > 0) {
                initial.insert(initial.end(), chunk, chunk + n);
            }
            std::fclose(f);
            if (!initial.empty()) {
                ++cache_hits_;
            }
        }
    }
    VkPipelineCacheCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    pci.initialDataSize = initial.size();
    pci.pInitialData = initial.empty() ? nullptr : initial.data();
    if (vkCreatePipelineCache(device_, &pci, nullptr, &pipeline_cache_) != VK_SUCCESS) {
        return false;
    }
    // Descriptor set layouts: set 0 = VSUB/VSCB/FSUB/PSCB (bindings 0-3),
    // set 1 = 8 combined image samplers (game stages map 1:1 to bindings).
    VkDescriptorSetLayoutBinding b0[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        b0[i].binding = i;
        b0[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        b0[i].descriptorCount = 1;
        b0[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li0{};
    li0.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    li0.bindingCount = 4;
    li0.pBindings = b0;
    if (vkCreateDescriptorSetLayout(device_, &li0, nullptr, &set_layout0_) != VK_SUCCESS) {
        return false;
    }
    VkDescriptorSetLayoutBinding b1[8]{};
    for (uint32_t i = 0; i < 8; ++i) {
        b1[i].binding = i;
        b1[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b1[i].descriptorCount = 1;
        b1[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li1{};
    li1.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    li1.bindingCount = 8;
    li1.pBindings = b1;
    if (vkCreateDescriptorSetLayout(device_, &li1, nullptr, &set_layout1_) != VK_SUCCESS) {
        return false;
    }
    if (has_push_) {
        VkDescriptorSetLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        pli.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        pli.bindingCount = 8;
        pli.pBindings = b1;
        if (vkCreateDescriptorSetLayout(device_, &pli, nullptr, &push_layout1_) != VK_SUCCESS) {
            has_push_ = false;
            pfn_push_set_ = nullptr;
        }
    }
    if (has_push_ && max_push_ > 0 && max_push_ < 8) {
        // Push descriptors advertised but too few for the 8 stages.
        has_push_ = false;
        pfn_push_set_ = nullptr;
        vkDestroyDescriptorSetLayout(device_, push_layout1_, nullptr);
        push_layout1_ = VK_NULL_HANDLE;
    }
    VkDescriptorSetLayout game_sets[2] = {set_layout0_, has_push_ ? push_layout1_ : set_layout1_};
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 2;
    pli.pSetLayouts = game_sets;
    if (vkCreatePipelineLayout(device_, &pli, nullptr, &game_layout_) != VK_SUCCESS) {
        return false;
    }
    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pcr.size = 128;  // pool_fs Pc (mat4 + vec4) is 80; SGSR2 convert needs 116
    VkPipelineLayoutCreateInfo ali{};
    ali.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    ali.setLayoutCount = 2;
    ali.pSetLayouts = game_sets;
    ali.pushConstantRangeCount = 1;
    ali.pushConstantRangeCount = 1;
    ali.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(device_, &ali, nullptr, &aux_layout_) != VK_SUCCESS) {
        return false;
    }
    if (!ring_init(vertex_ring_, kRingBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        return false;
    }
    if (!ring_init(index_ring_, kRingBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        return false;
    }
    if (!ring_init(uniform_ring_, kRingBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) {
        return false;
    }
    if (!ring_init(staging_ring_, kStagingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        return false;
    }
    for (uint32_t s = 0; s < kMaxFlight; ++s) {
        Slot& slot = slots_[s];
        VkCommandPoolCreateInfo cpi{};
        cpi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpi.queueFamilyIndex = queue_family_;
        if (vkCreateCommandPool(device_, &cpi, nullptr, &slot.pool) != VK_SUCCESS) {
            return false;
        }
        VkCommandBufferAllocateInfo cai{};
        cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cai.commandPool = slot.pool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device_, &cai, &slot.cb) != VK_SUCCESS) {
            return false;
        }
        VkFenceCreateInfo fi{};
        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(device_, &fi, nullptr, &slot.fence) != VK_SUCCESS) {
            return false;
        }
        VkSemaphoreCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(device_, &si, nullptr, &slot.acquire) != VK_SUCCESS ||
            vkCreateSemaphore(device_, &si, nullptr, &slot.release) != VK_SUCCESS) {
            return false;
        }
        // Per-frame descriptor pool: 1x set0 + worst case 512x set1 draws.
        VkDescriptorPoolSize sizes[2]{};
        sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        sizes[0].descriptorCount = 4;
        sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sizes[1].descriptorCount = 512 * 8;
        VkDescriptorPoolCreateInfo dpi{};
        dpi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpi.maxSets = 513;
        dpi.poolSizeCount = 2;
        dpi.pPoolSizes = sizes;
        if (vkCreateDescriptorPool(device_, &dpi, nullptr, &frame_pool_[s]) != VK_SUCCESS) {
            return false;
        }
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = frame_pool_[s];
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &set_layout0_;
        if (vkAllocateDescriptorSets(device_, &ai, &frame_set0_[s]) != VK_SUCCESS) {
            return false;
        }
    }
    // Dummy 64-byte uniform + 1x1 white texture for statically-unused bindings
    // (validation stays silent without per-draw branching).
    {
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = 64;
        bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        if (vkCreateBuffer(device_, &bi, nullptr, &dummy_uniform_) != VK_SUCCESS) {
            return false;
        }
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, dummy_uniform_, &req);
        uint32_t type = memory_type(physical_, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        if (type == ~0u) {
            return false;
        }
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        if (vkAllocateMemory(device_, &ai, nullptr, &dummy_uniform_mem_) != VK_SUCCESS) {
            return false;
        }
        vkBindBufferMemory(device_, dummy_uniform_, dummy_uniform_mem_, 0);
    }
    dummy_texture_ = reinterpret_cast<VulkanTexture*>(create_texture(TextureInfo{}));
    if (!dummy_texture_) {
        return false;
    }
    {
        uint8_t white[4] = {255, 255, 255, 255};
        upload(reinterpret_cast<GpuTexture*>(dummy_texture_), 0, 0, white, 4);
        SamplerDesc d{};
        d.mag = d.min = 2;
        dummy_sampler_ = sampler_for(d, false);
        if (!dummy_sampler_) {
            return false;
        }
    }
    if (offscreen_ && !init_offscreen(offscreen_w_, offscreen_h_)) {
        return false;
    }
    {
        // Transient pool for synchronous transfer/readback work.
        VkCommandPoolCreateInfo cpi{};
        cpi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        cpi.queueFamilyIndex = queue_family_;
        if (vkCreateCommandPool(device_, &cpi, nullptr, &transient_pool_) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

void VulkanRenderer::garbage_collect(bool all) {
    // Retire resources once no in-flight submit can reference them (two
    // slots in flight: keep the last two submits' garbage unless all).
    uint64_t cutoff = all ? ~0ull : (submit_id_ >= 2 ? submit_id_ - 2 : 0);
    auto it = garbage_.begin();
    while (it != garbage_.end()) {
        bool done = all || it->submit <= cutoff;
        if (done) {
            for (auto& fn : it->free) {
                fn();
            }
            it = garbage_.erase(it);
        } else {
            ++it;
        }
    }
}

void VulkanRenderer::shutdown() {
    if (!ok_ && !device_) {
        if (instance_) {
            vkDestroyInstance(instance_, nullptr);
            instance_ = VK_NULL_HANDLE;
        }
        return;
    }
    if (device_) {
        vkDeviceWaitIdle(device_);
    }
    destroy_asr();
    garbage_collect(true);
    // User objects still alive at shutdown (game teardown order is not
    // guaranteed); destroy them now so no child outlives the device.
    for (VulkanTexture* t : live_textures_) {
        if (t == dummy_texture_ || t == offscreen_image_ ||
            (image_ && t == as_texture(image_))) {
            continue;
        }
        for (auto& rv : t->rt_views) {
            vkDestroyImageView(device_, rv.view, nullptr);
        }
        if (t->sampled) {
            vkDestroyImageView(device_, t->sampled, nullptr);
        }
        if (t->depth_view) {
            vkDestroyImageView(device_, t->depth_view, nullptr);
        }
        if (t->image) {
            vkDestroyImage(device_, t->image, nullptr);
        }
        if (t->memory) {
            vkFreeMemory(device_, t->memory, nullptr);
        }
        delete t;
    }
    live_textures_.clear();
    for (VulkanBuffer* b : live_buffers_) {
        if (b->ptr) {
            vkUnmapMemory(device_, b->memory);
        }
        vkDestroyBuffer(device_, b->buffer, nullptr);
        vkFreeMemory(device_, b->memory, nullptr);
        delete b;
    }
    live_buffers_.clear();
    // Persist the pipeline cache (namespaced by driver UUID + version).
    if (device_ && pipeline_cache_ && !shader_cache_.empty() && pipe_cache_dirty_) {
        size_t size = 0;
        if (vkGetPipelineCacheData(device_, pipeline_cache_, &size, nullptr) == VK_SUCCESS && size > 0) {
            std::vector<uint8_t> data(size);
            if (vkGetPipelineCacheData(device_, pipeline_cache_, &size, data.data()) == VK_SUCCESS) {
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(physical_, &props);
                char name[64];
                uint64_t uuid_lo = 0;
                std::memcpy(&uuid_lo, props.pipelineCacheUUID, sizeof uuid_lo);
                std::snprintf(name, sizeof name, "vk_pcache_%016llx_%u.bin",
                              static_cast<unsigned long long>(uuid_lo), vk::kVkPipelineCacheVersion);
                std::string tmp =
                    (std::filesystem::path(shader_cache_) / (std::string(name) + ".tmp")).string();
                if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
                    bool ok = std::fwrite(data.data(), 1, size, f) == size;
                    ok = std::fclose(f) == 0 && ok;
                    std::error_code ec;
                    if (ok) {
                        std::filesystem::rename(tmp, std::filesystem::path(shader_cache_) / name, ec);
                    }
                }
            }
        }
    }
    if (device_) {
        for (auto& [k, p] : pipelines_) {
            vkDestroyPipeline(device_, p, nullptr);
        }
        pipelines_.clear();
        for (auto& [k, sp] : shaders_) {
            if (sp.vs) {
                vkDestroyShaderModule(device_, sp.vs, nullptr);
            }
            if (sp.fs) {
                vkDestroyShaderModule(device_, sp.fs, nullptr);
            }
        }
        shaders_.clear();
        for (auto& [k, fb] : framebuffers_) {
            vkDestroyFramebuffer(device_, fb, nullptr);
        }
        framebuffers_.clear();
        for (auto& [h, rp] : render_passes_) {
            vkDestroyRenderPass(device_, rp, nullptr);
        }
        render_passes_.clear();
        for (auto& [k, s] : samplers_) {
            vkDestroySampler(device_, s, nullptr);
        }
        samplers_.clear();
        if (dummy_texture_) {
            VulkanTexture* t = dummy_texture_;
            dummy_texture_ = nullptr;
            if (t->sampled) {
                vkDestroyImageView(device_, t->sampled, nullptr);
            }
            if (t->image) {
                vkDestroyImage(device_, t->image, nullptr);
            }
            if (t->memory) {
                vkFreeMemory(device_, t->memory, nullptr);
            }
            delete t;
        }
        destroy_swapchain();
        if (offscreen_image_) {
            VulkanTexture* t = offscreen_image_;
            offscreen_image_ = nullptr;
            if (t->sampled) {
                vkDestroyImageView(device_, t->sampled, nullptr);
            }
            if (t->image) {
                vkDestroyImage(device_, t->image, nullptr);
            }
            if (t->memory) {
                vkFreeMemory(device_, t->memory, nullptr);
            }
            delete t;
        }
        if (snapshot_buffer_) {
            vkDestroyBuffer(device_, snapshot_buffer_, nullptr);
            snapshot_buffer_ = VK_NULL_HANDLE;
        }
        if (snapshot_mem_) {
            vkUnmapMemory(device_, snapshot_mem_);
            vkFreeMemory(device_, snapshot_mem_, nullptr);
            snapshot_mem_ = VK_NULL_HANDLE;
            snapshot_ptr_ = nullptr;
        }
        if (image_) {
            VulkanTexture* t = as_texture(image_);
            image_ = nullptr;
            if (pass_color_.texture == reinterpret_cast<GpuTexture*>(t)) {
                pass_color_ = RenderTarget{};
            }
            if (t->sampled) {
                vkDestroyImageView(device_, t->sampled, nullptr);
            }
            for (auto& rv : t->rt_views) {
                vkDestroyImageView(device_, rv.view, nullptr);
            }
            if (t->depth_view) {
                vkDestroyImageView(device_, t->depth_view, nullptr);
            }
            if (t->image) {
                vkDestroyImage(device_, t->image, nullptr);
            }
            if (t->memory) {
                vkFreeMemory(device_, t->memory, nullptr);
            }
            delete t;
        }
        ring_destroy(vertex_ring_);
        ring_destroy(index_ring_);
        ring_destroy(uniform_ring_);
        ring_destroy(staging_ring_);
        if (dummy_uniform_) {
            vkDestroyBuffer(device_, dummy_uniform_, nullptr);
            dummy_uniform_ = VK_NULL_HANDLE;
        }
        if (dummy_uniform_mem_) {
            vkFreeMemory(device_, dummy_uniform_mem_, nullptr);
            dummy_uniform_mem_ = VK_NULL_HANDLE;
        }
        for (uint32_t s = 0; s < kMaxFlight; ++s) {
            if (frame_pool_[s]) {
                vkDestroyDescriptorPool(device_, frame_pool_[s], nullptr);
                frame_pool_[s] = VK_NULL_HANDLE;
            }
            if (slots_[s].acquire) {
                vkDestroySemaphore(device_, slots_[s].acquire, nullptr);
            }
            if (slots_[s].release) {
                vkDestroySemaphore(device_, slots_[s].release, nullptr);
            }
            if (slots_[s].fence) {
                vkDestroyFence(device_, slots_[s].fence, nullptr);
            }
            if (slots_[s].pool) {
                vkDestroyCommandPool(device_, slots_[s].pool, nullptr);
            }
        }
        if (transient_pool_) {
            vkDestroyCommandPool(device_, transient_pool_, nullptr);
            transient_pool_ = VK_NULL_HANDLE;
        }
        for (VkDescriptorPool pool : overflow_pools_) {
            vkDestroyDescriptorPool(device_, pool, nullptr);
        }
        overflow_pools_.clear();
        if (game_layout_) {
            vkDestroyPipelineLayout(device_, game_layout_, nullptr);
        }
        if (aux_layout_) {
            vkDestroyPipelineLayout(device_, aux_layout_, nullptr);
        }
        if (set_layout0_) {
            vkDestroyDescriptorSetLayout(device_, set_layout0_, nullptr);
        }
        if (set_layout1_) {
            vkDestroyDescriptorSetLayout(device_, set_layout1_, nullptr);
        }
        if (push_layout1_) {
            vkDestroyDescriptorSetLayout(device_, push_layout1_, nullptr);
        }
        if (pipeline_cache_) {
            vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
#ifdef __ANDROID__
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
#endif
    if (messenger_ && pfn_destroy_messenger_) {
        pfn_destroy_messenger_(instance_, messenger_, nullptr);
        messenger_ = VK_NULL_HANDLE;
    }
    if (surface_) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (instance_) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

// ------------------------------------------------------- frame flow ---

bool VulkanRenderer::ensure_frame() {
    Slot& slot = slots_[slot_];
    if (slot.recording) {
        return true;
    }
    if (slot.fence_live &&
        vkWaitForFences(device_, 1, &slot.fence, VK_TRUE, 2'000'000'000ull) != VK_SUCCESS) {
        std::fprintf(stderr, "[vulkan] frame fence wait failed\n");
        return false;
    }
    // The slot fence is reused: ring spans from this slot's previous submit
    // still name it. It just signaled, so those spans are complete; retire
    // them before the reset, or a later ring_write would wait on a reset,
    // not-yet-submitted fence (2 s stalls on the Qualcomm driver, an endless
    // kgsl_syncobj_wait on Turnip: the V2244 hang at world load).
    for (Ring* r : {&vertex_ring_, &index_ring_, &uniform_ring_, &staging_ring_}) {
        for (auto& f : r->fences) {
            if (f.fence == slot.fence) {
                f.fence = VK_NULL_HANDLE;
            }
        }
    }
    vkResetFences(device_, 1, &slot.fence);
    slot.fence_live = false;
    vkResetCommandPool(device_, slot.pool, 0);
    vkResetDescriptorPool(device_, frame_pool_[slot_], 0);
    {
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = frame_pool_[slot_];
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &set_layout0_;
        if (vkAllocateDescriptorSets(device_, &ai, &frame_set0_[slot_]) != VK_SUCCESS) {
            return false;
        }
        // The UBO bindings never change (buffer + range fixed, dynamic
        // offsets select the per-draw blocks). Write once per frame: rewriting
        // after the set is bound invalidates the command buffer.
        VkDescriptorBufferInfo infos[4]{};
        VkWriteDescriptorSet writes[4]{};
        for (int i = 0; i < 4; ++i) {
            infos[i].buffer = uniform_ring_.buffer;
            infos[i].offset = 0;
            infos[i].range = kUniformBlockSize[i];
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = frame_set0_[slot_];
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            writes[i].pBufferInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device_, 4, writes, 0, nullptr);
    }
    garbage_collect(false);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(slot.cb, &bi) != VK_SUCCESS) {
        return false;
    }
    slot.recording = true;
    return true;
}

VkCommandBuffer VulkanRenderer::immediate_begin() {
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = transient_pool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device_, &ai, &cb) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return cb;
}

void VulkanRenderer::immediate_end(VkCommandBuffer cb, bool wait) {
    if (!cb) {
        return;
    }
    vkEndCommandBuffer(cb);
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fi{};
    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    vkCreateFence(device_, &fi, nullptr, &fence);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    vkQueueSubmit(queue_, 1, &si, fence);
    if (wait && fence) {
        vkWaitForFences(device_, 1, &fence, VK_TRUE, 5'000'000'000ull);
    }
    if (fence) {
        vkDestroyFence(device_, fence, nullptr);
    }
    vkFreeCommandBuffers(device_, transient_pool_, 1, &cb);
}

void VulkanRenderer::submit_frame(bool wait) {
    Slot& slot = slots_[slot_];
    if (!slot.recording) {
        return;
    }
    end_pass();
    vkEndCommandBuffer(slot.cb);
    slot.recording = false;
    last_pipeline_ = VK_NULL_HANDLE;  // binds belong to the submitted CB
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &slot.cb;
    // A failed submit never signals its fence; closing the spans with it
    // would stall every later overlapping write for the full 2 s timeout
    // (the observed ~1-frame-per-30 s trickle on a wedged queue). Record a
    // null fence instead: nothing was queued, so nothing needs protection,
    // and the next ensure_frame fails fast on the dead slot fence.
    VkFence f = VK_NULL_HANDLE;
    if (vkQueueSubmit(queue_, 1, &si, slot.fence) == VK_SUCCESS) {
        f = slot.fence;
        slot.fence_live = true;
    } else {
        std::fprintf(stderr, "[vulkan] vkQueueSubmit failed, dropping frame\n");
    }
    if (wait && f != VK_NULL_HANDLE) {
        vkWaitForFences(device_, 1, &slot.fence, VK_TRUE, 5'000'000'000ull);
    }
    ring_close(vertex_ring_, f, submit_id_);
    ring_close(index_ring_, f, submit_id_);
    ring_close(uniform_ring_, f, submit_id_);
    ring_close(staging_ring_, f, submit_id_);
    ++submit_id_;
    slot_ = (slot_ + 1) % kMaxFlight;
    frame_has_work_ = false;
}

// Submit pending draws and wait, so a transfer/readback sees final data.
void VulkanRenderer::flush_for_transfer() {
    if (frame_has_work_) {
        submit_frame(true);
    } else {
        end_pass();
    }
}

void VulkanRenderer::transition(VkCommandBuffer cb, VulkanTexture* t, VkImageLayout next,
                                VkImageAspectFlags aspect) {
    if (!t || t->image == VK_NULL_HANDLE || t->layout == next) {
        return;
    }
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = t->layout;
    barrier.newLayout = next;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = t->image;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = 0;
    // Old -> src access/stage.
    switch (t->layout) {
    case VK_IMAGE_LAYOUT_UNDEFINED: barrier.srcAccessMask = 0; break;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        break;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        break;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        break;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        break;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
        // Reads (shader sampling) or TRANSFER writes (an upload, mipmap or
        // stretch blit recorded earlier in this batch) — cover both, so a
        // same-batch blit/copy read never races a prior write. Attachment
        // writes are covered too: these layouts usually follow a render pass
        // (end_pass tracks them without a barrier), and on tile GPUs the
        // attachment writes are invisible to later transfer/shader reads
        // without the attachment masks.
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        break;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
        barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        break;
    default: break;
    }
    // New -> dst access/stage.
    switch (next) {
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        break;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        break;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        barrier.dstAccessMask =
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dst_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        break;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        barrier.dstAccessMask =
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dst_stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        break;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        break;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
        dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        break;
    default: break;
    }
    vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    t->layout = next;
}

// ------------------------------------------------------ textures ---

GpuTexture* VulkanRenderer::create_texture(const TextureInfo& info) {
    if (!device_) {
        return nullptr;
    }
    auto* t = new (std::nothrow) VulkanTexture;
    if (!t) {
        return nullptr;
    }
    t->info = info;
    uint32_t w = std::max<uint32_t>(info.width, 1);
    uint32_t h = std::max<uint32_t>(info.height, 1);
    bool is_depth = info.format == GpuFormat::depth;
    uint32_t max_levels = full_mips(w, h);
    uint32_t levels = std::clamp<uint32_t>(info.levels, 1, max_levels);
    VkFormat format = is_depth ? static_cast<VkFormat>(vk::depth_format(d32_supported_)) : storage_format(info);
    VkImageCreateInfo ii{};
    ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent = {w, h, 1};
    ii.mipLevels = is_depth ? 1 : levels;
    ii.arrayLayers = info.cube ? 6 : 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ii.usage |= is_depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (info.cube) {
        ii.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }
    if (vkCreateImage(device_, &ii, nullptr, &t->image) != VK_SUCCESS) {
        delete t;
        return nullptr;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, t->image, &req);
    uint32_t type = memory_type(physical_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == ~0u) {
        vkDestroyImage(device_, t->image, nullptr);
        delete t;
        return nullptr;
    }
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (vkAllocateMemory(device_, &ai, nullptr, &t->memory) != VK_SUCCESS) {
        vkDestroyImage(device_, t->image, nullptr);
        delete t;
        return nullptr;
    }
    vkBindImageMemory(device_, t->image, t->memory, 0);
    // Sampled view over all levels (2D or cube); opaque textures sample
    // alpha as 1 (GLES GL_TEXTURE_SWIZZLE_A=GL_ONE, :522-524).
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = t->image;
    vi.viewType = info.cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = is_depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.baseMipLevel = 0;
    vi.subresourceRange.levelCount = is_depth ? 1 : levels;
    vi.subresourceRange.baseArrayLayer = 0;
    vi.subresourceRange.layerCount = info.cube ? 6 : 1;
    if (!is_depth && info.opaque) {
        vi.components.a = VK_COMPONENT_SWIZZLE_ONE;
    }
    if (vkCreateImageView(device_, &vi, nullptr, &t->sampled) != VK_SUCCESS) {
        vkDestroyImage(device_, t->image, nullptr);
        vkFreeMemory(device_, t->memory, nullptr);
        delete t;
        return nullptr;
    }
    if (is_depth) {
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        if (vkCreateImageView(device_, &vi, nullptr, &t->depth_view) != VK_SUCCESS) {
            vkDestroyImageView(device_, t->sampled, nullptr);
            vkDestroyImage(device_, t->image, nullptr);
            vkFreeMemory(device_, t->memory, nullptr);
            delete t;
            return nullptr;
        }
    }
    // Like Metal's fresh pages / GLES glClearTexImage zeroing: a mip level
    // the guest never uploads samples as zero, not Adreno garbage.
    end_pass();
    if (!ensure_frame()) {
        destroy_texture(reinterpret_cast<GpuTexture*>(t));
        return nullptr;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               is_depth ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT);
    if (is_depth) {
        VkClearDepthStencilValue clear{0.0f, 0};
        VkImageSubresourceRange range{};
        range.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        range.levelCount = 1;
        range.layerCount = VK_REMAINING_ARRAY_LAYERS;
        vkCmdClearDepthStencilImage(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        transition(cb, t, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    } else {
        VkClearColorValue clear{};
        VkImageSubresourceRange range{};
        range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = VK_REMAINING_MIP_LEVELS;
        range.layerCount = VK_REMAINING_ARRAY_LAYERS;
        vkCmdClearColorImage(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        transition(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    t->zeroed = true;
    frame_has_work_ = true;
    live_textures_.insert(t);
    return reinterpret_cast<GpuTexture*>(t);
}

void VulkanRenderer::destroy_texture(GpuTexture* texture) {
    VulkanTexture* t = as_texture(texture);
    if (!t) {
        return;
    }
    live_textures_.erase(t);
    if (device_ && t->image != VK_NULL_HANDLE) {
        end_pass();
        // Textures may still be referenced by the in-flight slot; retire
        // after older submits complete (GLES relies on GL implicit sync).
        VkImage image = t->image;
        VkDeviceMemory memory = t->memory;
        VkImageView sampled = t->sampled;
        VkImageView depth_view = t->depth_view;
        std::vector<VulkanTexture::RtView> rt_views = std::move(t->rt_views);
        std::vector<std::pair<FramebufferKey, VkFramebuffer>> fbos;
        for (auto& [k, fb] : framebuffers_) {
            if (k.color == sampled || k.depth == depth_view) {
                fbos.emplace_back(k, fb);
            } else {
                for (auto& rv : rt_views) {
                    if (k.color == rv.view) {
                        fbos.emplace_back(k, fb);
                        break;
                    }
                }
            }
        }
        for (auto& [k, fb] : fbos) {
            framebuffers_.erase(k);
        }
        if (color_.texture == texture || pass_depth_ == texture || pass_color_.texture == texture) {
            pass_open_ = false;
        }
        uint64_t id = submit_id_;
        garbage_.push_back({id, {[this, image, memory, sampled, depth_view, rt_views, fbos]() mutable {
                                     for (auto& [k, fb] : fbos) {
                                         vkDestroyFramebuffer(device_, fb, nullptr);
                                     }
                                     for (auto& rv : rt_views) {
                                         vkDestroyImageView(device_, rv.view, nullptr);
                                     }
                                     if (sampled) {
                                         vkDestroyImageView(device_, sampled, nullptr);
                                     }
                                     if (depth_view) {
                                         vkDestroyImageView(device_, depth_view, nullptr);
                                     }
                                     if (image) {
                                         vkDestroyImage(device_, image, nullptr);
                                     }
                                     if (memory) {
                                         vkFreeMemory(device_, memory, nullptr);
                                     }
                                 }}});
        if (color_.texture == texture) {
            color_ = RenderTarget{};
        }
        if (depth_ == texture) {
            depth_ = nullptr;
        }
        if (image_ == texture) {
            image_ = nullptr;
        }
    }
    delete t;
}

VkImageView VulkanRenderer::rt_view(VulkanTexture* t, uint32_t face, uint32_t level) {
    for (auto& rv : t->rt_views) {
        if (rv.face == face && rv.level == level) {
            return rv.view;
        }
    }
    bool is_depth = t->info.format == GpuFormat::depth;
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = t->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = is_depth ? static_cast<VkFormat>(vk::depth_format(d32_supported_)) : storage_format(t->info);
    vi.subresourceRange.aspectMask =
        is_depth ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.baseMipLevel = level;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.baseArrayLayer = t->info.cube ? face : 0;
    vi.subresourceRange.layerCount = 1;
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(device_, &vi, nullptr, &view) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    t->rt_views.push_back({face, level, view});
    return view;
}

void VulkanRenderer::upload(GpuTexture* texture, uint32_t face, uint32_t level, const void* data, uint32_t pitch) {
    VulkanTexture* t = as_texture(texture);
    if (!device_ || !t || t->image == VK_NULL_HANDLE || t->info.format == GpuFormat::depth || !data) {
        return;  // depth uploads are a no-op in GLES too (:884)
    }
    uint32_t w = level_dim(t->info.width, level);
    uint32_t h = level_dim(t->info.height, level);
    if (w == 0 || h == 0) {
        return;
    }
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    if (t->info.format != GpuFormat::bgra8) {
        scratch_.resize(static_cast<size_t>(w) * h * 4);
        decode_bc(t->info.format, bytes, pitch, w, h, scratch_.data());
        bytes = scratch_.data();
    } else if (t->info.render_target) {
        // Render targets store RGBA8; the CPU converts BGRA->RGBA on upload,
        // mirroring renderer_gles.cpp:907-919.
        scratch_.resize(static_cast<size_t>(w) * h * 4);
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* src = bytes + static_cast<size_t>(y) * pitch;
            uint8_t* dst = scratch_.data() + static_cast<size_t>(y) * w * 4;
            for (uint32_t x = 0; x < w; ++x) {
                dst[4 * x] = src[4 * x + 2];
                dst[4 * x + 1] = src[4 * x + 1];
                dst[4 * x + 2] = src[4 * x];
                dst[4 * x + 3] = src[4 * x + 3];
            }
        }
        bytes = scratch_.data();
    } else if (pitch != static_cast<uint32_t>(w) * 4) {
        // Pitched CPU source: pack rows tightly; the copy below is always
        // tightly packed (bufferRowLength 0). A non-zero row length (pitch/4)
        // corrupts small textures on Adreno/Turnip (striped HUD/foliage,
        // black radar): the driver ignores or misaligns it for sub-256
        // uploads, while 0 is correct everywhere.
        size_t size = static_cast<size_t>(w) * h * 4;
        scratch_.resize(size);
        for (uint32_t y = 0; y < h; ++y) {
            std::memcpy(scratch_.data() + static_cast<size_t>(y) * w * 4, bytes + static_cast<size_t>(y) * pitch,
                        static_cast<size_t>(w) * 4);
        }
        bytes = scratch_.data();
    }
    size_t size = static_cast<size_t>(w) * h * 4;
    VkDeviceSize at = ring_write(staging_ring_, bytes, size, staging_align_);
    if (at == ~0ull) {
        return;
    }
    // VK-DEV: uploads must not share a command buffer with draws on Adreno/
    // Turnip (striped HUD/foliage, black radar). Same-CB barriers validate
    // clean but sample stale/zeroed data; a submit boundary fixes it (sync
    // waited upload like GLES glTexSubImage). Async submit (no wait) keeps
    // the boundary without stalling the game thread.
    if (frame_has_work_) {
        submit_frame(false);
    } else {
        end_pass();
    }
    if (!ensure_frame()) {
        return;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = at;
    copy.bufferRowLength = 0;  // always tightly packed (see packing above)
    copy.bufferImageHeight = 0;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.mipLevel = level;
    copy.imageSubresource.baseArrayLayer = t->info.cube ? face : 0;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cb, staging_ring_.buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    transition(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    frame_has_work_ = true;
}

// ------------------------------------------------------- buffers ---

GpuBuffer* VulkanRenderer::create_buffer(uint32_t size) {
    auto* b = new (std::nothrow) VulkanBuffer;
    if (!b || !device_) {
        delete b;
        return nullptr;
    }
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = std::max<uint32_t>(size, 16);
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device_, &bi, nullptr, &b->buffer) != VK_SUCCESS) {
        delete b;
        return nullptr;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, b->buffer, &req);
    uint32_t type = memory_type(physical_, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type == ~0u) {
        vkDestroyBuffer(device_, b->buffer, nullptr);
        delete b;
        return nullptr;
    }
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (vkAllocateMemory(device_, &ai, nullptr, &b->memory) != VK_SUCCESS) {
        vkDestroyBuffer(device_, b->buffer, nullptr);
        delete b;
        return nullptr;
    }
    vkBindBufferMemory(device_, b->buffer, b->memory, 0);
    if (vkMapMemory(device_, b->memory, 0, req.size, 0, &b->ptr) != VK_SUCCESS) {
        vkDestroyBuffer(device_, b->buffer, nullptr);
        vkFreeMemory(device_, b->memory, nullptr);
        delete b;
        return nullptr;
    }
    b->size = size;
    ++stats_.buffers;
    stats_.bytes += size;
    live_buffers_.insert(b);
    return reinterpret_cast<GpuBuffer*>(b);
}

void VulkanRenderer::destroy_buffer(GpuBuffer* buffer) {
    VulkanBuffer* b = as_buffer(buffer);
    if (!b) {
        return;
    }
    live_buffers_.erase(b);
    if (device_ && b->buffer != VK_NULL_HANDLE) {
        --stats_.buffers;
        stats_.bytes -= b->size;
        end_pass();
        VkBuffer buf = b->buffer;
        VkDeviceMemory mem = b->memory;
        void* ptr = b->ptr;
        uint64_t id = submit_id_;
        garbage_.push_back({id, {[this, buf, mem, ptr] {
                                 if (ptr) {
                                     vkUnmapMemory(device_, mem);
                                 }
                                 vkDestroyBuffer(device_, buf, nullptr);
                                 vkFreeMemory(device_, mem, nullptr);
                             }}});
    }
    delete b;
}

void VulkanRenderer::update_buffer(GpuBuffer* buffer, const uint8_t* contents, uint32_t begin, uint32_t end,
                                   BufferWrite write) {
    VulkanBuffer* b = as_buffer(buffer);
    end = std::min(end, b ? b->size : 0u);
    if (!b || !b->ptr || begin >= end || !contents) {
        return;
    }
    if (write == BufferWrite::discard) {
        // Orphan like GLES glBufferData(nullptr) / Metal rename: fresh
        // storage so queued draws keep reading the old one.
        end_pass();
        VkBuffer old_buf = b->buffer;
        VkDeviceMemory old_mem = b->memory;
        void* old_ptr = b->ptr;
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = std::max<uint32_t>(b->size, 16);
        bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VulkanBuffer fresh{};
        bool failed = vkCreateBuffer(device_, &bi, nullptr, &fresh.buffer) != VK_SUCCESS;
        VkMemoryRequirements req{};
        uint32_t type = ~0u;
        if (!failed) {
            vkGetBufferMemoryRequirements(device_, fresh.buffer, &req);
            type = memory_type(physical_, req.memoryTypeBits,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            failed = type == ~0u;
        }
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        if (!failed) {
            failed = vkAllocateMemory(device_, &ai, nullptr, &fresh.memory) != VK_SUCCESS;
        }
        if (!failed) {
            failed = vkBindBufferMemory(device_, fresh.buffer, fresh.memory, 0) != VK_SUCCESS ||
                     vkMapMemory(device_, fresh.memory, 0, req.size, 0, &fresh.ptr) != VK_SUCCESS;
        }
        if (failed) {
            if (fresh.ptr) {
                vkUnmapMemory(device_, fresh.memory);
            }
            if (fresh.memory) {
                vkFreeMemory(device_, fresh.memory, nullptr);
            }
            if (fresh.buffer) {
                vkDestroyBuffer(device_, fresh.buffer, nullptr);
            }
            return;
        }
        b->buffer = fresh.buffer;
        b->memory = fresh.memory;
        b->ptr = fresh.ptr;
        std::memcpy(b->ptr, contents, b->size);
        uint64_t id = submit_id_;
        garbage_.push_back({id, {[this, old_buf, old_mem, old_ptr] {
                                 if (old_ptr) {
                                     vkUnmapMemory(device_, old_mem);
                                 }
                                 vkDestroyBuffer(device_, old_buf, nullptr);
                                 vkFreeMemory(device_, old_mem, nullptr);
                             }}});
        ++stats_.renames;
        stats_.renamed_bytes += b->size;
        return;
    }
    std::memcpy(static_cast<uint8_t*>(b->ptr) + begin, contents + begin, end - begin);
    ++stats_.updates;
    stats_.updated_bytes += end - begin;
}

// -------------------------------------------------- shaders ---

bool VulkanRenderer::shader_modules(const ShaderKey& key, VkShaderModule& vs, VkShaderModule& fs) {
    ShaderKey k = key;
    for (auto& e : k.elements) {
        e.offset = 0;  // same normalization as GLES program_for (:1933-1936)
    }
    if (auto it = shaders_.find(k); it != shaders_.end()) {
        vs = it->second.vs;
        fs = it->second.fs;
        return vs != VK_NULL_HANDLE && fs != VK_NULL_HANDLE;
    }
    GlslSources src = generate_glsl(k);
    ShaderPair pair{};
    bool ok = false;
    if (!src.vertex.empty()) {
        std::string log;
        std::string vulkanized_vs = src.vertex;
        uint64_t h = 0;
        std::vector<uint32_t> spv;
        if (vk::vulkanize_vertex(vulkanized_vs, log)) {
            h = vk::spirv_key(driver_, true, vulkanized_vs);
            if (!vk::load_spirv(shader_cache_, h, spv)) {
                std::string compile_log;
                if (!vk::compile_stage(true, vulkanized_vs, "vs", spv, compile_log)) {
                    log += compile_log;
                } else {
                    vk::store_spirv(shader_cache_, h, spv);
                }
            } else {
                ++cache_hits_;
            }
        }
        if (!spv.empty()) {
            VkShaderModuleCreateInfo mi{};
            mi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            mi.codeSize = spv.size() * 4;
            mi.pCode = spv.data();
            if (vkCreateShaderModule(device_, &mi, nullptr, &pair.vs) != VK_SUCCESS) {
                pair.vs = VK_NULL_HANDLE;
                log += "vkCreateShaderModule(vs) failed; ";
            }
        }
        if (pair.vs == VK_NULL_HANDLE) {
            std::fprintf(stderr, "[vulkan] shader failed (vs %llx): %s\n--- vertex\n%s\n",
                         static_cast<unsigned long long>(vk::program_hash(driver_, src.vertex, src.fragment)),
                         log.c_str(), src.vertex.c_str());
        }
        std::string vulkanized_fs = src.fragment;
        std::string fs_log;
        std::vector<uint32_t> fspv;
        if (vk::vulkanize_fragment(vulkanized_fs, fs_log)) {
            uint64_t fh = vk::spirv_key(driver_, false, vulkanized_fs);
            if (!vk::load_spirv(shader_cache_, fh, fspv)) {
                std::string compile_log;
                if (!vk::compile_stage(false, vulkanized_fs, "fs", fspv, compile_log)) {
                    fs_log += compile_log;
                } else {
                    vk::store_spirv(shader_cache_, fh, fspv);
                }
            } else {
                ++cache_hits_;
            }
        } else {
            log += fs_log;
        }
        if (!fspv.empty()) {
            VkShaderModuleCreateInfo mi{};
            mi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            mi.codeSize = fspv.size() * 4;
            mi.pCode = fspv.data();
            if (vkCreateShaderModule(device_, &mi, nullptr, &pair.fs) != VK_SUCCESS) {
                pair.fs = VK_NULL_HANDLE;
                fs_log += "vkCreateShaderModule(fs) failed; ";
            }
        }
        if (pair.fs == VK_NULL_HANDLE) {
            std::fprintf(stderr, "[vulkan] shader failed (fs): %s\n--- fragment\n%s\n", fs_log.c_str(),
                         src.fragment.c_str());
        }
        ok = pair.vs != VK_NULL_HANDLE && pair.fs != VK_NULL_HANDLE;
        if (!ok) {
            ++g_vk_shader_failed;
            if (pair.vs) {
                vkDestroyShaderModule(device_, pair.vs, nullptr);
                pair.vs = VK_NULL_HANDLE;
            }
            if (pair.fs) {
                vkDestroyShaderModule(device_, pair.fs, nullptr);
                pair.fs = VK_NULL_HANDLE;
            }
        } else {
            ++programs_built_;
        }
    }
    shaders_[k] = pair;
    vs = pair.vs;
    fs = pair.fs;
    return ok;
}

VkSampler VulkanRenderer::sampler_for(const SamplerDesc& desc, bool mipmapped) {
    SamplerDesc k = desc;
    if (!mipmapped) {
        k.mip = 0;
        k.max_mip_level = 0;
    }
    SamplerKey key{k, mipmapped};
    if (auto it = samplers_.find(key); it != samplers_.end()) {
        return it->second;
    }
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = static_cast<VkFilter>(vk::mag_filter(k.mag));
    si.minFilter = static_cast<VkFilter>(vk::min_filter(k.min));
    si.mipmapMode = static_cast<VkSamplerMipmapMode>(vk::mipmap_mode(k.mip));
    si.addressModeU = static_cast<VkSamplerAddressMode>(vk::address_mode(k.address_u));
    si.addressModeV = static_cast<VkSamplerAddressMode>(vk::address_mode(k.address_v));
    si.addressModeW = static_cast<VkSamplerAddressMode>(vk::address_mode(k.address_w));
    si.mipLodBias = 0.0f;
    bool aniso = anisotropy_ && vk::anisotropy_enabled(k.min, k.mag);
    si.anisotropyEnable = aniso ? VK_TRUE : VK_FALSE;
    si.maxAnisotropy = aniso ? std::clamp<float>(static_cast<float>(k.max_anisotropy), 1.0f, 16.0f) : 1.0f;
    si.compareEnable = VK_FALSE;
    // D3DTEXF_NONE (k.mip == 0) disables mipmapping like Metal's
    // NotMipmapped (renderer_metal.mm:1367) and GLES's non-mipmap MIN_FILTER
    // (:2153-2161): pin the base level. (minFilter, mipmapMode) alone still
    // LOD-selects, sampling zeroed/foreign lower mips at minification (black
    // radar, dark distance).
    bool mipped = mipmapped && k.mip != 0;
    si.minLod = mipped ? static_cast<float>(k.max_mip_level) : 0.0f;
    si.maxLod = mipped ? VK_LOD_CLAMP_NONE : 0.0f;
    si.borderColor = static_cast<VkBorderColor>(vk::border_color(k.border_white != 0));
    si.unnormalizedCoordinates = VK_FALSE;
    VkSampler s = VK_NULL_HANDLE;
    if (vkCreateSampler(device_, &si, nullptr, &s) == VK_SUCCESS) {
        samplers_[key] = s;
    }
    return s;
}

// Pool-path set1 allocation with an overflow pool when a frame uses more
// than the budgeted 512 texture sets (overflow pools retire via garbage).
VkDescriptorSet VulkanRenderer::alloc_set1() {
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool = frame_pool_[slot_];
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set_layout1_;
    if (vkAllocateDescriptorSets(device_, &ai, &set) == VK_SUCCESS) {
        return set;
    }
    VkDescriptorPoolSize sizes[1]{};
    sizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sizes[0].descriptorCount = 8 * 64;
    VkDescriptorPoolCreateInfo dpi{};
    dpi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpi.maxSets = 64;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = sizes;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device_, &dpi, nullptr, &pool) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    overflow_pools_.push_back(pool);
    ai.descriptorPool = pool;
    if (vkAllocateDescriptorSets(device_, &ai, &set) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return set;
}

// Baked pipeline key: PipelineKey with the EDS-dynamic fields zeroed (they
// are set per draw instead), plus target formats. Same hash-stability idea
// as vk::pipeline_cache_key.
VulkanRenderer::PipeKey VulkanRenderer::baked_key(const DrawCall& c, VkFormat color_fmt, VkFormat depth_fmt) {
    PipeKey out{};
    out.pipeline = c.key;
    out.depth_stencil = c.depth_stencil;
    out.cull = c.cull;
    out.primitive = c.primitive;
    out.wireframe = c.wireframe ? 1 : 0;
    if (has_eds1_) {
        // EDS1 dynamic: cull/topology/depth/stencil are set per draw.
        out.cull = 0;
        out.primitive = 0;
        out.depth_stencil = DepthStencilDesc{};
    }
    out.color_format = static_cast<uint32_t>(color_fmt);
    out.depth_format = static_cast<uint32_t>(depth_fmt);
    return out;
}

VkPipeline VulkanRenderer::draw_pipeline(const DrawCall& c, VkFormat color_fmt, VkFormat depth_fmt) {
    PipeKey key = baked_key(c, color_fmt, depth_fmt);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) {
        return it->second;
    }
    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule fs = VK_NULL_HANDLE;
    if (!shader_modules(c.key.shader, vs, fs)) {
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    // Vertex input from ShaderKey.elements + baked strides (stride 0 =
    // per-instance like GLES divisor 1, :2076-2080).
    VkVertexInputBindingDescription bindings[kMaxStreams]{};
    VkVertexInputAttributeDescription attrs[kMaxElements]{};
    uint32_t used_streams = 0;
    uint32_t nb = 0;
    for (unsigned s = 0; s < kMaxStreams; ++s) {
        bool used = false;
        for (unsigned i = 0; i < c.key.shader.element_count; ++i) {
            if (c.key.shader.elements[i].stream == s) {
                used = true;
                break;
            }
        }
        if (!used) {
            continue;
        }
        bindings[nb].binding = s;
        bindings[nb].stride = c.key.strides[s] ? c.key.strides[s] : 16;
        bindings[nb].inputRate =
            c.key.strides[s] == 0 ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
        ++nb;
        used_streams |= 1u << s;
    }
    (void)used_streams;
    uint32_t na = 0;
    for (unsigned i = 0; i < c.key.shader.element_count; ++i) {
        const VertexElement& e = c.key.shader.elements[i];
        vk::VertexFormat vf = vk::vertex_format(e.type);
        attrs[na].location = i;
        attrs[na].binding = e.stream;
        attrs[na].format = static_cast<VkFormat>(vf.vk_format);
        attrs[na].offset = e.offset;
        ++na;
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = nb;
    vi.pVertexBindingDescriptions = bindings;
    vi.vertexAttributeDescriptionCount = na;
    vi.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = has_eds1_ ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
                            : static_cast<VkPrimitiveTopology>(vk::primitive_topology(c.primitive));
    ia.primitiveRestartEnable = VK_FALSE;
    VkViewport vp_full{0, 0, 8192, 8192, 0, 1};
    VkRect2D sc_full{{0, 0}, {8192, 8192}};
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1;
    vps.pViewports = &vp_full;
    vps.scissorCount = 1;
    vps.pScissors = &sc_full;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.depthClampEnable = (sdbg_mode_ == 4 && sdbg_clamp_ok_ && c.depth_stencil.stencil) ? VK_TRUE : VK_FALSE;  // TEMP
    rs.rasterizerDiscardEnable = VK_FALSE;
    rs.polygonMode =
        (c.wireframe && wire_supported_) ? VK_POLYGON_MODE_LINE : static_cast<VkPolygonMode>(vk::polygon_mode(false));
    rs.cullMode = has_eds1_ ? VK_CULL_MODE_NONE : static_cast<VkCullModeFlagBits>(vk::cull_mode(c.cull));
    // The shader y-mirror flips winding (D3D CW front becomes CCW in NDC),
    // but Vulkan framebuffer space is y-down, which flips it back: D3D front
    // faces are CLOCKWISE here, the opposite of the GLES backend's CCW.
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    DepthStencilDesc d = depth_fmt == VK_FORMAT_UNDEFINED ? DepthStencilDesc{} : c.depth_stencil;
    bool depth_test = !has_eds1_ && d.depth_test;
    ds.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = (!has_eds1_ && d.depth_write) ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = has_eds1_ ? VK_COMPARE_OP_ALWAYS : static_cast<VkCompareOp>(vk::compare_op(d.depth_func));
    ds.depthBoundsTestEnable = VK_FALSE;
    ds.stencilTestEnable = (!has_eds1_ && d.stencil) ? VK_TRUE : VK_FALSE;
    auto face = [&](const StencilFace& f) {
        VkStencilOpState s{};
        s.failOp = has_eds1_ ? VK_STENCIL_OP_KEEP : static_cast<VkStencilOp>(vk::stencil_op(f.fail));
        s.passOp = has_eds1_ ? VK_STENCIL_OP_KEEP : static_cast<VkStencilOp>(vk::stencil_op(f.pass));
        s.depthFailOp = has_eds1_ ? VK_STENCIL_OP_KEEP : static_cast<VkStencilOp>(vk::stencil_op(f.depth_fail));
        s.compareOp = static_cast<VkCompareOp>(vk::compare_op(f.func));
        s.compareMask = d.read_mask;
        s.writeMask = d.write_mask;
        s.reference = 0;  // dynamic (vkCmdSetStencilReference)
        return s;
    };
    ds.front = face(d.front);
    ds.back = face(d.back);
    VkPipelineColorBlendAttachmentState ba{};
    ba.blendEnable = c.key.blend_enable ? VK_TRUE : VK_FALSE;
    ba.srcColorBlendFactor = static_cast<VkBlendFactor>(vk::blend_factor(c.key.src_blend));
    ba.dstColorBlendFactor = static_cast<VkBlendFactor>(vk::blend_factor(c.key.dst_blend));
    ba.colorBlendOp = static_cast<VkBlendOp>(vk::blend_op(c.key.blend_op));
    ba.srcAlphaBlendFactor = static_cast<VkBlendFactor>(vk::blend_factor(c.key.src_blend_alpha));
    ba.dstAlphaBlendFactor = static_cast<VkBlendFactor>(vk::blend_factor(c.key.dst_blend_alpha));
    ba.alphaBlendOp = static_cast<VkBlendOp>(vk::blend_op(c.key.blend_op_alpha));
    uint32_t mask = vk::color_write_mask(c.key.write_mask);
    ba.colorWriteMask = mask;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = color_fmt == VK_FORMAT_UNDEFINED ? 0 : 1;
    cb.pAttachments = &ba;
    float blend_const[4] = {0, 0, 0, 0};
    std::memcpy(cb.blendConstants, c.blend_color, sizeof blend_const);
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT,
                            VK_DYNAMIC_STATE_SCISSOR,
                            VK_DYNAMIC_STATE_DEPTH_BIAS,
                            VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                            VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
                            VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
                            VK_DYNAMIC_STATE_STENCIL_REFERENCE,
                            VK_DYNAMIC_STATE_CULL_MODE,
                            VK_DYNAMIC_STATE_FRONT_FACE,
                            VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
                            VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
                            VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                            VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
                            VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
                            VK_DYNAMIC_STATE_STENCIL_OP};
    VkPipelineDynamicStateCreateInfo dyns{};
    dyns.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    if (has_eds1_) {
        dyns.dynamicStateCount = static_cast<uint32_t>(std::size(dyn));
    } else {
        dyns.dynamicStateCount = 7;  // viewport..stencil_reference (core)
    }
    dyns.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pi.stageCount = 2;
    pi.pStages = stages;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vps;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &dyns;
    pi.layout = game_layout_;
    VkPipelineRenderingCreateInfoKHR rendering{};
    if (has_dynamic_) {
        rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
        rendering.colorAttachmentCount = color_fmt == VK_FORMAT_UNDEFINED ? 0 : 1;
        rendering.pColorAttachmentFormats = color_fmt == VK_FORMAT_UNDEFINED ? nullptr : &color_fmt;
        rendering.depthAttachmentFormat = depth_fmt;
        rendering.stencilAttachmentFormat = depth_fmt;
        pi.pNext = &rendering;
    } else {
        VkAttachmentDescription descs[2]{};
        VkAttachmentReference color_ref{};
        VkAttachmentReference depth_ref{};
        uint32_t na_desc = 0;
        VkFormat color_format_native = color_fmt;
        if (color_fmt != VK_FORMAT_UNDEFINED) {
            descs[na_desc].format = color_format_native;
            descs[na_desc].samples = VK_SAMPLE_COUNT_1_BIT;
            descs[na_desc].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            descs[na_desc].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            descs[na_desc].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            descs[na_desc].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            color_ref.attachment = na_desc++;
            color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
        if (depth_fmt != VK_FORMAT_UNDEFINED) {
            descs[na_desc].format = depth_fmt;
            descs[na_desc].samples = VK_SAMPLE_COUNT_1_BIT;
            descs[na_desc].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            descs[na_desc].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            // Explicit (zero-init already means LOAD/STORE): keep the depth-
            // stencil attachment description in step with ensure_pass, which
            // clears stencil on a frame-start Z|STENCIL clear.
            descs[na_desc].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            descs[na_desc].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
            descs[na_desc].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            descs[na_desc].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            depth_ref.attachment = na_desc++;
            depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        }
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = color_fmt == VK_FORMAT_UNDEFINED ? 0 : 1;
        sub.pColorAttachments = color_fmt == VK_FORMAT_UNDEFINED ? nullptr : &color_ref;
        sub.pDepthStencilAttachment = depth_fmt == VK_FORMAT_UNDEFINED ? nullptr : &depth_ref;
        VkRenderPassCreateInfo rpi{};
        rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpi.attachmentCount = na_desc;
        rpi.pAttachments = descs;
        rpi.subpassCount = 1;
        rpi.pSubpasses = &sub;
        uint64_t key = static_cast<uint64_t>(color_fmt) | (static_cast<uint64_t>(depth_fmt) << 32);
        VkRenderPass rp = VK_NULL_HANDLE;
        if (auto it = render_passes_.find(key); it != render_passes_.end()) {
            rp = it->second;
        } else {
            if (vkCreateRenderPass(device_, &rpi, nullptr, &rp) != VK_SUCCESS) {
                return VK_NULL_HANDLE;
            }
            render_passes_[key] = rp;
        }
        pi.renderPass = rp;
    }
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &pi, nullptr, &pipeline) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    pipe_cache_dirty_ = true;
    pipelines_[key] = pipeline;
    return pipeline;
}

// All four uniform blocks are rewritten every draw (no dedup cache); the
// shader uses a subset. Sizes are the struct sizes the generators mirror.
uint64_t VulkanRenderer::write_uniforms(const DrawCall& c, VkDeviceSize offsets[4]) {
    static const uint8_t zeros_vs[sizeof(VertexConstants)] = {};
    static const uint8_t zeros_ps[sizeof(PixelConstants)] = {};
    struct Block {
        const void* data;
        size_t size;
    };
    Block blocks[4] = {{&c.vs, sizeof c.vs},
                        {c.vs_consts ? static_cast<const void*>(c.vs_consts) : zeros_vs, sizeof(VertexConstants)},
                        {&c.fs, sizeof c.fs},
                        {c.ps_consts ? static_cast<const void*>(c.ps_consts) : zeros_ps, sizeof(PixelConstants)}};
    for (int i = 0; i < 4; ++i) {
        uint64_t off = ring_write(uniform_ring_, blocks[i].data, blocks[i].size, ubo_align_);
        if (off == ~0ull) {
            return ~0ull;
        }
        offsets[i] = off;
    }
    return 0;
}

void VulkanRenderer::bind_textures(const DrawCall& c, VkCommandBuffer cb, VkPipelineLayout layout, bool push) {
    uint8_t stage_count = c.key.shader.stage_count;
    if (!push) {
        VkDescriptorSet set = alloc_set1();
        if (set == VK_NULL_HANDLE) {
            return;
        }
        VkDescriptorImageInfo images[kMaxStages]{};
        VkWriteDescriptorSet writes[kMaxStages]{};
        for (unsigned i = 0; i < kMaxStages; ++i) {
            bool used = i < stage_count && c.key.shader.stages[i].texture && c.textures[i];
            VulkanTexture* t = used ? as_texture(c.textures[i]) : dummy_texture_;
            VkSampler smp0 = sampler_for(c.samplers[i], t && t->info.levels > 1);
            images[i].sampler = smp0 ? smp0 : dummy_sampler_;
            images[i].imageView = t ? t->sampled : VK_NULL_HANDLE;
            images[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(device_, kMaxStages, writes, 0, nullptr);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &set, 0, nullptr);
        return;
    }
    VkDescriptorImageInfo images[kMaxStages]{};
    VkWriteDescriptorSet writes[kMaxStages]{};
    for (unsigned i = 0; i < kMaxStages; ++i) {
        bool used = i < stage_count && c.key.shader.stages[i].texture && c.textures[i];
        VulkanTexture* t = used ? as_texture(c.textures[i]) : dummy_texture_;
        VkSampler smp = sampler_for(c.samplers[i], t && t->info.levels > 1);
        images[i].sampler = smp ? smp : dummy_sampler_;
        images[i].imageView = t ? t->sampled : VK_NULL_HANDLE;
        images[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    pfn_push_set_(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, kMaxStages, writes);
}

void VulkanRenderer::apply_viewport_scissor(const DrawCall& c, const Viewport& vp, uint32_t tw, uint32_t th) {
    VkCommandBuffer cb = slots_[slot_].cb;
    VkViewport v{};
    v.x = static_cast<float>(vp.x);
    v.y = static_cast<float>(vp.y);
    v.width = static_cast<float>(std::max<uint32_t>(vp.width, 1));
    v.height = static_cast<float>(std::max<uint32_t>(vp.height, 1));
    v.minDepth = vp.min_z;
    v.maxDepth = vp.max_z;
    vkCmdSetViewport(cb, 0, 1, &v);
    int32_t l = 0;
    int32_t t = 0;
    int32_t r = static_cast<int32_t>(tw);
    int32_t b = static_cast<int32_t>(th);
    if (c.scissor_enable) {
        l = std::clamp(c.scissor.left, 0, static_cast<int32_t>(tw));
        t = std::clamp(c.scissor.top, 0, static_cast<int32_t>(th));
        r = std::clamp(c.scissor.right, l, static_cast<int32_t>(tw));
        b = std::clamp(c.scissor.bottom, t, static_cast<int32_t>(th));
    }
    VkRect2D sc{};
    sc.offset = {l, t};
    sc.extent = {static_cast<uint32_t>(std::max(r - l, 0)), static_cast<uint32_t>(std::max(b - t, 0))};
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdSetDepthBias(cb, c.depth_bias, 0.0f, c.slope_bias);
    vkCmdSetBlendConstants(cb, c.blend_color);
    uint32_t ref = c.stencil_ref & 0xff;
    vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, ref);
    vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, c.depth_stencil.read_mask);
    vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, c.depth_stencil.write_mask);
    if (has_eds1_) {
        pfn_set_cull_(cb, static_cast<VkCullModeFlags>(vk::cull_mode(c.cull)));
        pfn_set_front_face_(cb, VK_FRONT_FACE_CLOCKWISE);  // y-down framebuffer, see draw_pipeline
        pfn_set_topology_(cb, static_cast<VkPrimitiveTopology>(vk::primitive_topology(c.primitive)));
        DepthStencilDesc d = pass_depth_ ? c.depth_stencil : DepthStencilDesc{};
        pfn_set_depth_test_(cb, d.depth_test ? VK_TRUE : VK_FALSE);
        pfn_set_depth_write_(cb, d.depth_write ? VK_TRUE : VK_FALSE);
        pfn_set_depth_compare_(cb, static_cast<VkCompareOp>(vk::compare_op(d.depth_func)));
        pfn_set_stencil_test_(cb, d.stencil ? VK_TRUE : VK_FALSE);
        auto set_op = [&](VkStencilFaceFlags flag, const StencilFace& f) {
            pfn_set_stencil_op_(cb, flag, static_cast<VkStencilOp>(vk::stencil_op(f.fail)),
                              static_cast<VkStencilOp>(vk::stencil_op(f.pass)),
                              static_cast<VkStencilOp>(vk::stencil_op(f.depth_fail)),
                              static_cast<VkCompareOp>(vk::compare_op(f.func)));
        };
        set_op(VK_STENCIL_FACE_FRONT_BIT, d.front);
        set_op(VK_STENCIL_FACE_BACK_BIT, d.back);
    }
}

// ------------------------------------------------------- passes ---

void VulkanRenderer::end_pass() {
    if (!pass_open_) {
        return;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    if (pass_dynamic_) {
        pfn_end_rendering_(cb);
        // Dynamic rendering has no implicit finalLayout transition (unlike
        // VkRenderPass): barrier the attachments to the read-only layouts
        // explicitly, or tracking diverges from the actual layout (and tile
        // GPUs keep reading stale attachment memory).
        if (VulkanTexture* t = as_texture(pass_color_.texture); t && t->image) {
            transition(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        if (VulkanTexture* dt = as_texture(pass_depth_); dt && dt->image) {
            transition(cb, dt, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                       VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
        }
    } else {
        vkCmdEndRenderPass(cb);
        // Attachments land in the read-only layouts the render pass declares.
        if (VulkanTexture* t = as_texture(pass_color_.texture); t && t->image) {
            t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        if (VulkanTexture* dt = as_texture(pass_depth_); dt && dt->image) {
            dt->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        }
    }
    pass_open_ = false;
}

bool VulkanRenderer::ensure_pass(VkAttachmentLoadOp color_load, VkAttachmentLoadOp depth_load,
                                 const VkClearColorValue* clear_color,
                                 const VkClearDepthStencilValue* clear_depth) {
    VulkanTexture* ct = as_texture(color_.texture);
    VulkanTexture* dt = as_texture(depth_);
    if (!ct && !dt) {
        return false;
    }
    if (pass_open_ && pass_color_.texture == color_.texture && pass_color_.face == color_.face &&
        pass_color_.level == color_.level && pass_depth_ == depth_) {
        return true;
    }
    end_pass();
    if (!ensure_frame()) {
        return false;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    VkFormat color_fmt = VK_FORMAT_UNDEFINED;
    VkFormat depth_fmt = VK_FORMAT_UNDEFINED;
    VkImageView color_view = VK_NULL_HANDLE;
    VkImageView depth_view = VK_NULL_HANDLE;
    uint32_t w = 1;
    uint32_t h = 1;
    if (ct) {
        color_fmt = storage_format(ct->info);
        color_view = rt_view(ct, color_.face, color_.level);
        if (color_view == VK_NULL_HANDLE) {
            return false;
        }
        w = level_dim(ct->info.width, color_.level);
        h = level_dim(ct->info.height, color_.level);
    } else if (dt) {
        w = dt->info.width;
        h = dt->info.height;
    }
    if (dt) {
        depth_fmt = static_cast<VkFormat>(vk::depth_format(d32_supported_));
        depth_view = dt->depth_view;
        if (depth_view == VK_NULL_HANDLE) {
            return false;
        }
    }
    pass_w_ = std::max<uint32_t>(w, 1);
    pass_h_ = std::max<uint32_t>(h, 1);
    // Canonical attachment layouts first (render passes declare fixed
    // initial/final layouts, so the key stays small).
    if (ct) {
        transition(cb, ct, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    if (dt) {
        transition(cb, dt, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    }
    VkClearValue clears[2]{};
    if (clear_color) {
        clears[0].color = *clear_color;
    }
    if (clear_depth) {
        clears[1].depthStencil = *clear_depth;
    }
    if (has_dynamic_) {
        VkRenderingAttachmentInfoKHR color_att{};
        color_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
        color_att.imageView = color_view;
        color_att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_att.loadOp = ct ? color_load : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.clearValue = clears[0];
        VkRenderingAttachmentInfoKHR depth_att{};
        depth_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
        depth_att.imageView = depth_view;
        depth_att.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_att.loadOp = dt ? depth_load : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.clearValue = clears[1];
        VkRenderingInfoKHR ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
        ri.renderArea = {{0, 0}, {pass_w_, pass_h_}};
        ri.layerCount = 1;
        ri.colorAttachmentCount = ct ? 1 : 0;
        ri.pColorAttachments = ct ? &color_att : nullptr;
        ri.pDepthAttachment = dt ? &depth_att : nullptr;
        ri.pStencilAttachment = dt ? &depth_att : nullptr;
        pfn_begin_rendering_(cb, &ri);
        pass_dynamic_ = true;
    } else {
        uint64_t key = static_cast<uint64_t>(color_fmt) | (static_cast<uint64_t>(depth_fmt) << 32) |
                       (color_load == VK_ATTACHMENT_LOAD_OP_CLEAR ? 1ull << 62 : 0) |
                       (depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR ? 1ull << 63 : 0);
        VkRenderPass rp = VK_NULL_HANDLE;
        if (auto it = render_passes_.find(key); it != render_passes_.end()) {
            rp = it->second;
        } else {
            VkAttachmentDescription descs[2]{};
            VkAttachmentReference color_ref{};
            VkAttachmentReference depth_ref{};
            uint32_t n = 0;
            if (ct) {
                descs[n].format = color_fmt;
                descs[n].samples = VK_SAMPLE_COUNT_1_BIT;
                descs[n].loadOp = color_load;
                descs[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                descs[n].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                descs[n].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                color_ref.attachment = n++;
                color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            if (dt) {
                descs[n].format = depth_fmt;
                descs[n].samples = VK_SAMPLE_COUNT_1_BIT;
                descs[n].loadOp = depth_load;
                descs[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                // The game clears Z|STENCIL every frame and the two-pass z-fail
                // stencil volumes need a zeroed stencil. Without this, the
                // zero-initialised stencilLoadOp=LOAD keeps stale stencil on the
                // legacy render-pass path (Adreno 619) while depth is cleared
                // -> patchy/flickering shadows at FX Medium+.
                descs[n].stencilLoadOp = depth_load;
                descs[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
                descs[n].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                descs[n].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
                depth_ref.attachment = n++;
                depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            }
            VkSubpassDescription sub{};
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount = ct ? 1 : 0;
            sub.pColorAttachments = ct ? &color_ref : nullptr;
            sub.pDepthStencilAttachment = dt ? &depth_ref : nullptr;
            VkRenderPassCreateInfo rpi{};
            rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpi.attachmentCount = n;
            rpi.pAttachments = descs;
            rpi.subpassCount = 1;
            rpi.pSubpasses = &sub;
            if (vkCreateRenderPass(device_, &rpi, nullptr, &rp) != VK_SUCCESS) {
                return false;
            }
            render_passes_[key] = rp;
        }
        FramebufferKey fbk{color_view, depth_view, rp};
        VkFramebuffer fb = VK_NULL_HANDLE;
        if (auto it = framebuffers_.find(fbk); it != framebuffers_.end()) {
            fb = it->second;
        } else {
            uint32_t nv = (ct ? 1 : 0) + (dt ? 1 : 0);
            // Depth-only pass: the single view is index 0.
            VkImageView ordered[2]{};
            uint32_t oi = 0;
            if (ct) {
                ordered[oi++] = color_view;
            }
            if (dt) {
                ordered[oi++] = depth_view;
            }
            VkFramebufferCreateInfo fbi{};
            fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbi.renderPass = rp;
            fbi.attachmentCount = nv;
            fbi.pAttachments = ordered;
            fbi.width = pass_w_;
            fbi.height = pass_h_;
            fbi.layers = 1;
            if (vkCreateFramebuffer(device_, &fbi, nullptr, &fb) != VK_SUCCESS) {
                return false;
            }
            framebuffers_[fbk] = fb;
        }
        VkRenderPassBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        bi.renderPass = rp;
        bi.framebuffer = fb;
        bi.renderArea = {{0, 0}, {pass_w_, pass_h_}};
        VkClearValue ordered_clears[2]{};
        uint32_t nc = 0;
        if (ct) {
            ordered_clears[nc++] = clears[0];
        }
        if (dt) {
            ordered_clears[nc++] = clears[1];
        }
        bi.clearValueCount = nc;
        bi.pClearValues = ordered_clears;
        vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
        pass_dynamic_ = false;
        pass_render_pass_ = rp;
        pass_framebuffer_ = fb;
    }
    pass_open_ = true;
    pass_color_ = color_;
    pass_depth_ = depth_;
    frame_has_work_ = true;
    return true;
}

// ------------------------------------------------------- draws ---

void VulkanRenderer::set_targets(RenderTarget color, GpuTexture* depth) {
    color_ = color;
    depth_ = depth;
}

void VulkanRenderer::clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color,
                           float z, uint32_t stencil) {
    bool want_color = (flags & d3d::clear::target) && color_.texture;
    bool want_depth = (flags & d3d::clear::zbuffer) && depth_;
    bool want_stencil = (flags & d3d::clear::stencil) && depth_;
    // Same diagnostics as GLES (:988-993): these caught real stencil bugs.
    if ((flags & d3d::clear::stencil) && !(flags & d3d::clear::zbuffer)) {
        std::fprintf(stderr, "[vulkan] f%llu stencil-clear without depth (dropped stencil)\n",
                     static_cast<unsigned long long>(frame_ + 1));
        want_stencil = false;
    }
    if (want_depth && z == 0.0f) {
        std::fprintf(stderr, "[vulkan] f%llu depth clear to z=0\n", static_cast<unsigned long long>(frame_ + 1));
    }
    VulkanTexture* ct = as_texture(color_.texture);
    VulkanTexture* dt = as_texture(depth_);
    if ((!want_color && !want_depth && !want_stencil) || (!ct && !dt) || !ok_) {
        return;
    }
    VulkanTexture* t = ct ? ct : dt;
    uint32_t level = ct ? color_.level : 0;
    uint32_t tw = level_dim(t->info.width, level);
    uint32_t th = level_dim(t->info.height, level);
    float rgba[4];
    color_to_float4(color, rgba);
    Rect area{static_cast<int32_t>(viewport.x), static_cast<int32_t>(viewport.y),
              static_cast<int32_t>(viewport.x + viewport.width),
              static_cast<int32_t>(viewport.y + viewport.height)};
    auto clamp_rect = [&](Rect r) {
        r.left = std::max({r.left, area.left, 0});
        r.top = std::max({r.top, area.top, 0});
        r.right = std::min({r.right, area.right, static_cast<int32_t>(tw)});
        r.bottom = std::min({r.bottom, area.bottom, static_cast<int32_t>(th)});
        return r;
    };
    VkClearColorValue clear_color{};
    std::memcpy(clear_color.float32, rgba, sizeof rgba);
    VkClearDepthStencilValue clear_ds{z, stencil & 0xff};
    VkAttachmentLoadOp color_load =
        want_color ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentLoadOp depth_load =
        (want_depth || want_stencil) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    // Full-target clear with no pass open yet: begin the pass cleared
    // (tile-friendly; the common frame-start case).
    if (rects.empty() && !pass_open_) {
        if (!ensure_pass(color_load, depth_load, want_color ? &clear_color : nullptr,
                         (want_depth || want_stencil) ? &clear_ds : nullptr)) {
            return;
        }
        return;
    }
    if (!ensure_pass()) {
        return;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    VkClearAttachment attachments[2]{};
    uint32_t na = 0;
    if (want_color) {
        attachments[na].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        attachments[na].colorAttachment = 0;
        attachments[na].clearValue.color = clear_color;
        ++na;
    }
    if (want_depth || want_stencil) {
        attachments[na].aspectMask = 0;
        if (want_depth) {
            attachments[na].aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        if (want_stencil) {
            attachments[na].aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        attachments[na].colorAttachment = 0;
        attachments[na].clearValue.depthStencil = clear_ds;
        ++na;
    }
    auto emit = [&](Rect r) {
        r = clamp_rect(r);
        if (r.right <= r.left || r.bottom <= r.top) {
            return;
        }
        VkClearRect rect{};
        rect.rect.offset = {r.left, r.top};
        rect.rect.extent = {static_cast<uint32_t>(r.right - r.left), static_cast<uint32_t>(r.bottom - r.top)};
        rect.baseArrayLayer = 0;
        rect.layerCount = 1;
        vkCmdClearAttachments(cb, na, attachments, 1, &rect);
    };
    if (rects.empty()) {
        emit(area);
    } else {
        for (const auto& r : rects) {
            emit(r);
        }
    }
    frame_has_work_ = true;
}

void VulkanRenderer::draw(const DrawCall& c) {
    if (!ok_) {
        return;
    }
    ++draws_;
    VulkanTexture* ct = as_texture(color_.texture);
    VulkanTexture* dt = as_texture(depth_);
    if (c.depth_stencil.stencil) {  // TEMP stencil-shadow probe
        if (sdbg_mode_ == 3 && c.depth_stencil.front.func == 4) return;
        if (sdbg_mode_ == 5 && c.depth_stencil.front.depth_fail >= 7) return;
        ++sdbg_[4];
        sdbg_[0] += c.depth_stencil.front.depth_fail == 7;
        sdbg_[1] += c.depth_stencil.front.depth_fail == 8;
        sdbg_[2] += c.depth_stencil.front.func == 4;
        sdbg_[3] += !dt;
        if (c.depth_stencil.front.depth_fail == 7) sdbg_cull_[0] = c.cull;
        if (c.depth_stencil.front.depth_fail == 8) sdbg_cull_[1] = c.cull;
        if (c.depth_stencil.front.func == 4) {
            sdbg_q_[0] = c.stencil_ref; sdbg_q_[1] = c.depth_stencil.depth_test; sdbg_q_[2] = c.key.blend_enable;
            sdbg_q_[3] = c.depth_stencil.read_mask;
        }
    }
    if ((!ct && !dt) || !ensure_pass()) {
        return;
    }
    VkFormat color_fmt = ct ? storage_format(ct->info) : VK_FORMAT_UNDEFINED;
    VkFormat depth_fmt = dt ? static_cast<VkFormat>(vk::depth_format(d32_supported_)) : VK_FORMAT_UNDEFINED;
    VkPipeline pipeline = draw_pipeline(c, color_fmt, depth_fmt);
    if (pipeline == VK_NULL_HANDLE) {
        return;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    if (pipeline != last_pipeline_) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        last_pipeline_ = pipeline;
    }
    // Vertex streams (UP data goes through the rings) + strides baked.
    // Bound at their stream index (the pipeline's binding numbers); gaps
    // stay null, which is legal for bindings the pipeline never reads.
    VkDeviceSize vb_offsets[kMaxStreams]{};
    VkBuffer vb_buffers[kMaxStreams]{};
    uint32_t first_binding = ~0u;
    uint32_t binding_count = 0;
    for (unsigned s = 0; s < kMaxStreams; ++s) {
        bool used = false;
        for (unsigned i = 0; i < c.key.shader.element_count; ++i) {
            if (c.key.shader.elements[i].stream == s) {
                used = true;
                break;
            }
        }
        if (!used) {
            continue;
        }
        const StreamData& sd = c.streams[s];
        if (sd.buffer) {
            VulkanBuffer* b = as_buffer(sd.buffer);
            if (!b || !b->buffer) {
                return;
            }
            vb_buffers[s] = b->buffer;
            vb_offsets[s] = sd.offset;
        } else {
            if (!sd.data || sd.size == 0) {
                return;
            }
            VkDeviceSize at = ring_write(vertex_ring_, sd.data, sd.size, 16);
            if (at == ~0ull) {
                return;
            }
            vb_buffers[s] = vertex_ring_.buffer;
            vb_offsets[s] = at;
        }
        first_binding = std::min(first_binding, s);
        binding_count = std::max(binding_count, s + 1);
    }
    if (binding_count > 0) {
        // Unused streams inside the range bind the ring (never fetched: no
        // attribute references them), so no null handle is ever passed.
        for (uint32_t s = first_binding; s < binding_count; ++s) {
            if (vb_buffers[s] == VK_NULL_HANDLE) {
                vb_buffers[s] = vertex_ring_.buffer;
                vb_offsets[s] = 0;
            }
        }
    }
    if (binding_count > 0) {
        vkCmdBindVertexBuffers(cb, first_binding, binding_count - first_binding, &vb_buffers[first_binding],
                               &vb_offsets[first_binding]);
    }
    // Uniforms: always all four blocks (shaders use a subset).
    VkDeviceSize offsets[4]{};
    if (write_uniforms(c, offsets) == ~0ull) {
        return;
    }
    VkDescriptorSet set0 = frame_set0_[slot_];
    // Set 0 was written in ensure_frame (bindings never change); per-draw
    // dynamic offsets select the four blocks written by write_uniforms.
    uint32_t dyn_offsets[4] = {static_cast<uint32_t>(offsets[0]), static_cast<uint32_t>(offsets[1]),
                               static_cast<uint32_t>(offsets[2]), static_cast<uint32_t>(offsets[3])};
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, game_layout_, 0, 1, &set0, 4, dyn_offsets);
    bind_textures(c, cb, game_layout_, has_push_);
    // Viewport/scissor/bias (clamped to the target, like GLES :1118-1132).
    VulkanTexture* t = ct ? ct : dt;
    uint32_t level = ct ? color_.level : 0;
    uint32_t tw = std::max<uint32_t>(level_dim(t->info.width, level), 1);
    uint32_t th = std::max<uint32_t>(level_dim(t->info.height, level), 1);
    apply_viewport_scissor(c, c.viewport, tw, th);
    if (c.scissor_enable) {
        int32_t l = std::clamp(c.scissor.left, 0, static_cast<int32_t>(tw));
        int32_t tt = std::clamp(c.scissor.top, 0, static_cast<int32_t>(th));
        int32_t r = std::clamp(c.scissor.right, l, static_cast<int32_t>(tw));
        int32_t b = std::clamp(c.scissor.bottom, tt, static_cast<int32_t>(th));
        if (r == l || b == tt) {
            return;
        }
    }
    // Index source: game buffer, client pointer, or non-indexed. Triangle
    // fans are expanded to indexed triangles (vk_translate, like Metal).
    bool is_fan = c.primitive == d3d::prim::trianglefan;
    if (is_fan) {
        uint32_t n = c.index_buffer || c.indices ? c.index_count : c.vertex_count;
        uint32_t tris = vk::fan_triangle_count(n);
        if (tris == 0) {
            return;
        }
        std::vector<uint32_t> expanded(static_cast<size_t>(tris) * 3);
        const uint8_t* src = nullptr;
        if (c.indices) {
            src = c.indices;
        } else if (c.index_buffer) {
            // Indexed fans from buffers are vanishingly rare; map the range.
            VulkanBuffer* ib = as_buffer(c.index_buffer);
            if (!ib || !ib->ptr) {
                return;
            }
            src = static_cast<const uint8_t*>(ib->ptr) + c.index_offset;
        }
        vk::expand_triangle_fan(src, c.index32, n, expanded.data());
        VkDeviceSize at = ring_write(index_ring_, expanded.data(), expanded.size() * 4, 4);
        if (at == ~0ull) {
            return;
        }
        vkCmdBindIndexBuffer(cb, index_ring_.buffer, at, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, tris * 3, 1, 0, static_cast<int32_t>(c.base_vertex), 0);
    } else if (c.index_buffer) {
        VulkanBuffer* ib = as_buffer(c.index_buffer);
        if (!ib || !ib->buffer) {
            return;
        }
        vkCmdBindIndexBuffer(cb, ib->buffer, c.index_offset, c.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(cb, c.index_count, 1, 0, c.base_vertex, 0);
    } else if (c.indices) {
        size_t bytes = static_cast<size_t>(c.index_count) * (c.index32 ? 4 : 2);
        VkDeviceSize at = ring_write(index_ring_, c.indices, bytes, 4);
        if (at == ~0ull) {
            return;
        }
        vkCmdBindIndexBuffer(cb, index_ring_.buffer, at, c.index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(cb, c.index_count, 1, 0, c.base_vertex, 0);
    } else {
        vkCmdDraw(cb, c.vertex_count, 1, c.first_vertex, 0);
    }
    frame_has_work_ = true;
}

// Quad/pool helper pipelines (fullscreen blit + light pools). Same set
// layouts as game pipelines plus a 128-byte push-constant range (pool needs
// 80; SGSR2 convert needs 116: quad LAST, so a single range covers all).
VkPipeline VulkanRenderer::aux_pipeline(Aux kind, VkFormat color_fmt, VkFormat depth_fmt) {
    const uint32_t bit = 1u << static_cast<uint32_t>(kind);
    if (aux_failed_ & bit) {
        return VK_NULL_HANDLE;
    }
    VkPipeline p = aux_pipeline_build(kind, color_fmt, depth_fmt);
    if (p == VK_NULL_HANDLE) {
        aux_failed_ |= bit;
        std::fprintf(stderr, "[vulkan] aux pipeline %u unavailable (see shader log above)\n",
                     static_cast<unsigned>(kind));
    }
    return p;
}

VkPipeline VulkanRenderer::aux_pipeline_build(Aux kind, VkFormat color_fmt, VkFormat depth_fmt) {
    const bool pool = kind == Aux::Pool;
    const bool upscaler = kind >= Aux::Easu;
    PipeKey key{};
    key.color_format = static_cast<uint32_t>(color_fmt) | (static_cast<uint32_t>(kind) << 24);
    key.depth_format = static_cast<uint32_t>(depth_fmt);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) {
        return it->second;
    }
    auto compile = [&](bool vertex, const std::string& src) -> VkShaderModule {
        std::string log;
        std::string code = src;
        // Native sources: no epilogue to strip, only sampler set fixup.
        if (vertex) {
            size_t at = code.find("2.0 * o.pos.z - o.pos.w");
            if (at != std::string::npos) {
                code.replace(at, 23, "o.pos.z");
            }
        }
        std::vector<uint32_t> spv;
        uint64_t h = vk::spirv_key(driver_, vertex, code);
        if (!vk::load_spirv(shader_cache_, h, spv)) {
            std::string compile_log;
            if (!vk::compile_stage(vertex, code, vertex ? "quad_vs" : "quad_fs", spv, compile_log)) {
                std::fprintf(stderr, "[vulkan] aux shader failed: %s\n%s\n", compile_log.c_str(), src.c_str());
                return VK_NULL_HANDLE;
            }
            vk::store_spirv(shader_cache_, h, spv);
        }
        VkShaderModuleCreateInfo mi{};
        mi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        mi.codeSize = spv.size() * 4;
        mi.pCode = spv.data();
        VkShaderModule m = VK_NULL_HANDLE;
        vkCreateShaderModule(device_, &mi, nullptr, &m);
        return m;
    };
    std::string fs_src;
    switch (kind) {
    case Aux::Quad: fs_src = vk::kVkQuadFs; break;
    case Aux::Pool: fs_src = vk::kVkPoolFs; break;
    case Aux::Easu: fs_src = upscale_glsl::fragment(upscale_glsl::Kernel::Easu, true); break;
    case Aux::Rcas: fs_src = upscale_glsl::fragment(upscale_glsl::Kernel::Rcas, true); break;
    case Aux::Sgsr1: fs_src = upscale_glsl::fragment(upscale_glsl::Kernel::Sgsr1, true); break;
    case Aux::Bicubic: fs_src = upscale_glsl::fragment(upscale_glsl::Kernel::Bicubic, true); break;
    case Aux::Fxaa: fs_src = upscale_glsl::fragment(upscale_glsl::Kernel::Fxaa, true); break;
    case Aux::Sgsr2Convert:
        fs_src = upscale_glsl::sgsr2_fragment(upscale_glsl::Sgsr2Pass::Convert, true);
        break;
    case Aux::Sgsr2Upscale:
        fs_src = upscale_glsl::sgsr2_fragment(upscale_glsl::Sgsr2Pass::Upscale, true);
        break;
    case Aux::AsrDepth: fs_src = kAsrDepthFs; break;
    }
    VkShaderModule vs = compile(true, pool ? vk::kVkPoolVs : vk::kVkQuadVs);
    VkShaderModule fs = compile(false, fs_src);
    if (!vs || !fs) {
        if (vs) {
            vkDestroyShaderModule(device_, vs, nullptr);
        }
        if (fs) {
            vkDestroyShaderModule(device_, fs, nullptr);
        }
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = pool ? sizeof(LightPoolVertex) : 0;
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription attrs[4]{};
    uint32_t na = 0;
    if (pool) {
        for (uint32_t i = 0; i < 4; ++i) {
            attrs[i].location = i;
            attrs[i].binding = 0;
            attrs[i].format = VK_FORMAT_R32G32B32A32_SFLOAT;
            attrs[i].offset = i * 16;
        }
        na = 4;
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = pool ? 1 : 0;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = na;
    vi.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = pool ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkViewport vp_full{0, 0, 8192, 8192, 0, 1};
    VkRect2D sc_full{{0, 0}, {8192, 8192}};
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1;
    vps.pViewports = &vp_full;
    vps.scissorCount = 1;
    vps.pScissors = &sc_full;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    VkPipelineColorBlendAttachmentState ba{};
    ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    if (upscaler) {
        ba.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;  // shaders write alpha 1
    }
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    if (pool) {
        // GLES: ONE,ONE blend with alpha mask off (:1194-1204).
        ba.blendEnable = VK_TRUE;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.colorBlendOp = VK_BLEND_OP_ADD;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyns{};
    dyns.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyns.dynamicStateCount = 2;
    dyns.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfoKHR rendering{};
    VkGraphicsPipelineCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pi.stageCount = 2;
    pi.pStages = stages;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vps;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &dyns;
    pi.layout = aux_layout_;
    if (has_dynamic_) {
        rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &color_fmt;
        rendering.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
        rendering.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;
        pi.pNext = &rendering;
    } else {
        VkAttachmentDescription desc{};
        desc.format = color_fmt;
        desc.samples = VK_SAMPLE_COUNT_1_BIT;
        desc.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        desc.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        desc.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{};
        ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        VkRenderPassCreateInfo rpi{};
        rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpi.attachmentCount = 1;
        rpi.pAttachments = &desc;
        rpi.subpassCount = 1;
        rpi.pSubpasses = &sub;
        uint64_t h = static_cast<uint64_t>(color_fmt) | (1ull << 60);
        VkRenderPass rp = VK_NULL_HANDLE;
        if (auto it = render_passes_.find(h); it != render_passes_.end()) {
            rp = it->second;
        } else {
            if (vkCreateRenderPass(device_, &rpi, nullptr, &rp) != VK_SUCCESS) {
                vkDestroyShaderModule(device_, vs, nullptr);
                vkDestroyShaderModule(device_, fs, nullptr);
                return VK_NULL_HANDLE;
            }
            render_passes_[h] = rp;
        }
        pi.renderPass = rp;
    }
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &pi, nullptr, &pipeline) != VK_SUCCESS) {
        vkDestroyShaderModule(device_, vs, nullptr);
        vkDestroyShaderModule(device_, fs, nullptr);
        return VK_NULL_HANDLE;
    }
    vkDestroyShaderModule(device_, vs, nullptr);
    vkDestroyShaderModule(device_, fs, nullptr);
    pipe_cache_dirty_ = true;
    pipelines_[key] = pipeline;
    return pipeline;
}

bool VulkanRenderer::draw_light_pools(const LightPoolPass& pass) {
    if (!ok_ || pass.vertices.empty() || !color_.texture || !depth_) {
        return false;
    }
    VulkanTexture* ct = as_texture(color_.texture);
    VulkanTexture* dt = as_texture(depth_);
    if (!ct || !dt || !ensure_pass()) {
        return false;
    }
    VkFormat color_fmt = storage_format(ct->info);
    VkPipeline pipeline = aux_pipeline(Aux::Pool, color_fmt, VK_FORMAT_UNDEFINED);
    if (pipeline == VK_NULL_HANDLE) {
        return false;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    size_t bytes = pass.vertices.size() * sizeof(LightPoolVertex);
    VkDeviceSize at = ring_write(vertex_ring_, pass.vertices.data(), bytes, 16);
    if (at == ~0ull) {
        return false;
    }
    vkCmdBindVertexBuffers(cb, 0, 1, &vertex_ring_.buffer, &at);
    // Push the inverse matrix + fog (80-byte push range).
    struct Pc {
        float inverse[16];
        float fog[4];
    } pc{};
    std::memcpy(pc.inverse, pass.inverse_view_projection, sizeof pc.inverse);
    std::memcpy(pc.fog, pass.fog, sizeof pc.fog);
    vkCmdPushConstants(cb, aux_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc,
                       &pc);
    // Depth as the only texture (binding 0, set 1).
    VkSampler smp = nearest_sampler();
    VkDescriptorImageInfo image{};
    image.sampler = smp;
    image.imageView = dt->sampled;
    image.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    // The pool pass reads depth while it is the pass's depth attachment:
    // end the pass, sample in a color-only pass, like GLES rebinding targets
    // (:1179 bind_targets(color, nullptr)).
    RenderTarget saved_color = color_;
    GpuTexture* saved_depth = depth_;
    end_pass();
    color_ = saved_color;
    depth_ = nullptr;
    if (!ensure_pass()) {
        color_ = saved_color;
        depth_ = saved_depth;
        return false;
    }
    cb = slots_[slot_].cb;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindVertexBuffers(cb, 0, 1, &vertex_ring_.buffer, &at);
    vkCmdPushConstants(cb, aux_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc,
                       &pc);
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    if (has_push_) {
        pfn_push_set_(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, aux_layout_, 1, 1, &write);
    } else {
        VkDescriptorSet set = alloc_set1();
        if (set == VK_NULL_HANDLE) {
            color_ = saved_color;
            depth_ = saved_depth;
            return false;
        }
        write.dstSet = set;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, aux_layout_, 1, 1, &set, 0, nullptr);
    }
    uint32_t tw = level_dim(ct->info.width, color_.level);
    uint32_t th = level_dim(ct->info.height, color_.level);
    VkViewport v{0, 0, static_cast<float>(tw), static_cast<float>(th), 0, 1};
    VkRect2D sc{{0, 0}, {tw, th}};
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdDraw(cb, static_cast<uint32_t>(pass.vertices.size()), 1, 0, 0);
    last_pipeline_ = VK_NULL_HANDLE;  // the pool pipeline is bound now: draw() must rebind its own
    frame_has_work_ = true;
    color_ = saved_color;
    depth_ = saved_depth;
    return true;
}

// ------------------------------------------------------- blits ---

void VulkanRenderer::blit_image(VkCommandBuffer cb, VulkanTexture* src, VulkanTexture* dst, const Rect& sr,
                                const Rect& dr, bool linear, uint32_t src_level, uint32_t dst_level,
                                uint32_t src_face, uint32_t dst_face) {
    VkImageBlit blit{};
    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.mipLevel = src_level;
    blit.srcSubresource.baseArrayLayer = src->info.cube ? src_face : 0;
    blit.srcSubresource.layerCount = 1;
    blit.srcOffsets[0] = {sr.left, sr.top, 0};
    blit.srcOffsets[1] = {sr.right, sr.bottom, 1};
    blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.dstSubresource.mipLevel = dst_level;
    blit.dstSubresource.baseArrayLayer = dst->info.cube ? dst_face : 0;
    blit.dstSubresource.layerCount = 1;
    blit.dstOffsets[0] = {dr.left, dr.top, 0};
    blit.dstOffsets[1] = {dr.right, dr.bottom, 1};
    vkCmdBlitImage(cb, src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
}

void VulkanRenderer::stretch(RenderTarget src, const Rect& sr, RenderTarget dst, const Rect& dr, bool linear) {
    VulkanTexture* s = as_texture(src.texture);
    VulkanTexture* d = as_texture(dst.texture);
    if (!ok_ || !s || !d || s->info.format != GpuFormat::bgra8 || d->info.format != GpuFormat::bgra8) {
        return;  // same format gate as GLES (:1214-1216)
    }
    // Blits need SRC on the source storage and DST on the target storage.
    bool src_native = !s->info.render_target;
    bool dst_native = !d->info.render_target;
    if ((src_native ? !blit_bgra_ : !blit_rgba_) || (dst_native ? !blit_bgra_ : !blit_rgba_)) {
        return;
    }
    end_pass();
    if (!ensure_frame()) {
        return;
    }
    Rect full_s{0, 0, static_cast<int32_t>(level_dim(s->info.width, src.level)),
                static_cast<int32_t>(level_dim(s->info.height, src.level))};
    Rect full_d{0, 0, static_cast<int32_t>(level_dim(d->info.width, dst.level)),
                static_cast<int32_t>(level_dim(d->info.height, dst.level))};
    // D3D blit semantics: empty rect = full level. GLES callers always pass
    // explicit rects; accept both (sr/dr with right<=left mean full).
    Rect srect = (sr.right <= sr.left || sr.bottom <= sr.top) ? full_s : sr;
    Rect drect = (dr.right <= dr.left || dr.bottom <= dr.top) ? full_d : dr;
    if (s == d && src.level == dst.level && src.face == dst.face && srect.left == drect.left &&
        srect.top == drect.top && srect.right == drect.right && srect.bottom == drect.bottom) {
        return;  // same-subresource blit is a no-op (and self-overlapping
                 // blits are UB without GENERAL layout); e.g. upscale(x, x).
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    transition(cb, s, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, d, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    blit_image(cb, s, d, srect, drect, linear, src.level, dst.level, src.face, dst.face);
    transition(cb, s, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, d, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    frame_has_work_ = true;
}

void VulkanRenderer::generate_mipmaps(GpuTexture* texture) {
    VulkanTexture* t = as_texture(texture);
    if (!ok_ || !t || t->image == VK_NULL_HANDLE || t->info.levels < 2 || t->info.format != GpuFormat::bgra8) {
        return;  // same gate as GLES (:1234)
    }
    if (t->info.render_target ? !blit_rgba_ : !blit_bgra_) {
        return;
    }
    uint32_t levels = std::min<uint32_t>(t->info.levels, full_mips(t->info.width, t->info.height));
    if (levels < 2) {
        return;
    }
    end_pass();
    if (!ensure_frame()) {
        return;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    for (uint32_t l = 1; l < levels; ++l) {
        uint32_t pw = level_dim(t->info.width, l - 1);
        uint32_t ph = level_dim(t->info.height, l - 1);
        uint32_t w = std::max<uint32_t>(level_dim(t->info.width, l), 1);
        uint32_t h = std::max<uint32_t>(level_dim(t->info.height, l), 1);
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = t->image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
        // Previous level (and base on the first step) -> TRANSFER_SRC.
        barrier.subresourceRange.baseMipLevel = l - 1;
        barrier.subresourceRange.levelCount = 1;
        barrier.oldLayout = l == 1 ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        VkImageBlit blit{};
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel = l - 1;
        blit.srcSubresource.layerCount = 1;
        blit.srcOffsets[1] = {static_cast<int32_t>(pw), static_cast<int32_t>(ph), 1};
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.mipLevel = l;
        blit.dstSubresource.layerCount = 1;
        blit.dstOffsets[1] = {static_cast<int32_t>(w), static_cast<int32_t>(h), 1};
        vkCmdBlitImage(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        // Consumed level -> TRANSFER_SRC for the next step (last one settled
        // below); keep the barrier loop simple and uniform.
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.subresourceRange.baseMipLevel = l;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
    }
    // Every level is TRANSFER_SRC now (the raw barriers above do not go
    // through transition(), so fix up tracking before the final barrier).
    t->layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    transition(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    frame_has_work_ = true;
}

bool VulkanRenderer::read_back(RenderTarget src, void* out, uint32_t pitch) {
    VulkanTexture* t = as_texture(src.texture);
    // Depth has no CPU-readable path (GLES never reads it back either); every
    // color storage (native BGRA or CPU-decoded/RGBA8) reads back. The bgra
    // flag below undoes only the render-target RGBA storage.
    if (!ok_ || !t || t->image == VK_NULL_HANDLE || t->info.format == GpuFormat::depth || !out) {
        return false;
    }
    uint32_t w = level_dim(t->info.width, src.level);
    uint32_t h = level_dim(t->info.height, src.level);
    size_t size = static_cast<size_t>(w) * h * 4;
    // Host-visible staging buffer for this copy.
    flush_for_transfer();
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = std::max<size_t>(size, 4);
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device_, &bi, nullptr, &buf) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, buf, &req);
    uint32_t type = memory_type(physical_, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    bool mapped_ok = false;
    void* ptr = nullptr;
    if (type != ~0u) {
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        if (vkAllocateMemory(device_, &ai, nullptr, &mem) == VK_SUCCESS &&
            vkBindBufferMemory(device_, buf, mem, 0) == VK_SUCCESS &&
            vkMapMemory(device_, mem, 0, req.size, 0, &ptr) == VK_SUCCESS) {
            mapped_ok = true;
        }
    }
    bool result = false;
    if (mapped_ok) {
        VkCommandBuffer cb = immediate_begin();
        if (cb) {
            // end_pass already done by flush_for_transfer.
            VkImageLayout was = t->layout;
            transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            VkBufferImageCopy copy{};
            copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.mipLevel = src.level;
            copy.imageSubresource.baseArrayLayer = t->info.cube ? src.face : 0;
            copy.imageSubresource.layerCount = 1;
            copy.imageExtent = {w, h, 1};
            vkCmdCopyImageToBuffer(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &copy);
            immediate_end(cb, true);
            const uint8_t* s = static_cast<const uint8_t*>(ptr);
            // D3D (BGRA) byte order like GLES read_back: plain textures store
            // it natively (or decoded, for BC), render targets store RGBA8.
            bool swap_rb = t->info.render_target;
            size_t src_pitch = static_cast<size_t>(w) * 4;  // copy is tightly packed
            for (uint32_t y = 0; y < h; ++y) {
                auto* d = static_cast<uint8_t*>(out) + static_cast<size_t>(y) * pitch;
                const uint8_t* row = s + static_cast<size_t>(y) * src_pitch;
                for (uint32_t x = 0; x < w; ++x) {
                    d[4 * x] = row[4 * x + (swap_rb ? 2 : 0)];
                    d[4 * x + 1] = row[4 * x + 1];
                    d[4 * x + 2] = row[4 * x + (swap_rb ? 0 : 2)];
                    d[4 * x + 3] = row[4 * x + 3];
                }
            }
            result = true;
            if (was != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
                // Restore a sampled layout for later draws (recorded into
                // the next frame; tracked state follows).
                if (ensure_frame()) {
                    transition(slots_[slot_].cb, t, was, VK_IMAGE_ASPECT_COLOR_BIT);
                    frame_has_work_ = true;
                }
            }
        }
        vkUnmapMemory(device_, mem);
    }
    vkDestroyBuffer(device_, buf, nullptr);
    if (mem) {
        vkFreeMemory(device_, mem, nullptr);
    }
    return result;
}

GpuTexture* VulkanRenderer::upscale_scratch(uint32_t w, uint32_t h) {
    if (upscale_temp_) {
        const VulkanTexture* t = as_texture(upscale_temp_);
        if (t->info.width == w && t->info.height == h) {
            return upscale_temp_;
        }
        destroy_texture(upscale_temp_);
        upscale_temp_ = nullptr;
    }
    TextureInfo info;
    info.width = w;
    info.height = h;
    info.format = GpuFormat::bgra8;
    info.render_target = true;
    upscale_temp_ = create_texture(info);
    return upscale_temp_;
}

// One fullscreen quad: dst <- kernel(src). Same no-mirror convention as the
// GLES upscale_quad: both targets store D3D rows top-first, and Vulkan NDC
// (-1,-1) is the top-left, so (-1,-1)-(1,1) with UV (0,0)-(1,1) is a 1:1 map.
bool VulkanRenderer::upscale_pass(Aux kind, GpuTexture* src, GpuTexture* dst, const upscale::Vec4f& a,
                                  const upscale::Vec4f& b) {
    VulkanTexture* s = as_texture(src);
    VulkanTexture* d = as_texture(dst);
    if (!ok_ || !s || !d || s->image == VK_NULL_HANDLE || d->image == VK_NULL_HANDLE || !s->sampled) {
        return false;
    }
    VkPipeline pipeline = aux_pipeline(kind, storage_format(d->info), VK_FORMAT_UNDEFINED);
    if (pipeline == VK_NULL_HANDLE) {
        return false;
    }
    const RenderTarget saved_color = color_;
    GpuTexture* const saved_depth = depth_;
    end_pass();
    if (!ensure_frame()) {
        return false;
    }
    // Sample layout first: barriers are illegal inside the render pass below.
    transition(slots_[slot_].cb, s, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    color_ = RenderTarget{dst, 0, 0};
    depth_ = nullptr;
    const bool pass_ok = ensure_pass();
    VkCommandBuffer cb = slots_[slot_].cb;
    bool ok = pass_ok;
    if (ok) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        struct Pc {
            float dst[4];
            float src[4];
            float a[4];
            float b[4];
        } pc{{-1, -1, 1, 1}, {0, 0, 1, 1}, {a.x, a.y, a.z, a.w}, {b.x, b.y, b.z, b.w}};
        vkCmdPushConstants(cb, aux_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc,
                           &pc);
        SamplerDesc sd{};
        sd.address_u = sd.address_v = sd.address_w = 3;  // clamp: EASU/RCAS/FXAA taps leave the image
        sd.mag = sd.min = 2;                             // linear
        VkDescriptorImageInfo image{};
        image.sampler = sampler_for(sd, false);
        image.imageView = s->sampled;
        image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        if (has_push_) {
            pfn_push_set_(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, aux_layout_, 1, 1, &write);
        } else if (VkDescriptorSet set = alloc_set1(); set != VK_NULL_HANDLE) {
            write.dstSet = set;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, aux_layout_, 1, 1, &set, 0, nullptr);
        } else {
            ok = false;
        }
        if (ok) {
            const uint32_t w = std::max<uint32_t>(d->info.width, 1);
            const uint32_t h = std::max<uint32_t>(d->info.height, 1);
            VkViewport v{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
            VkRect2D sc{{0, 0}, {w, h}};
            vkCmdSetViewport(cb, 0, 1, &v);
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 4, 1, 0, 0);
            last_pipeline_ = VK_NULL_HANDLE;  // draw() must rebind its own pipeline
            frame_has_work_ = true;
        }
    }
    color_ = saved_color;
    depth_ = saved_depth;
    return ok;
}

bool VulkanRenderer::upscale(GpuTexture* src, GpuTexture* dst, UpscaleFilter filter, float sharpness, bool fxaa) {
    if (!ok_ || !src || !dst) {
        return false;
    }
    VulkanTexture* s = as_texture(src);
    VulkanTexture* d = as_texture(dst);
    if (s->info.format != GpuFormat::bgra8 || d->info.format != GpuFormat::bgra8) {
        return false;
    }
    const uint32_t sw = std::max<uint32_t>(s->info.width, 1);
    const uint32_t sh = std::max<uint32_t>(s->info.height, 1);
    const uint32_t dw = std::max<uint32_t>(d->info.width, 1);
    const uint32_t dh = std::max<uint32_t>(d->info.height, 1);
    const upscale::Vec4f none{};
    bool ok = false;
    switch (filter) {
    case UpscaleFilter::Bilinear: {
        Rect sr{0, 0, static_cast<int32_t>(sw), static_cast<int32_t>(sh)};
        Rect dr{0, 0, static_cast<int32_t>(dw), static_cast<int32_t>(dh)};
        stretch(RenderTarget{src, 0, 0}, sr, RenderTarget{dst, 0, 0}, dr, true);
        ok = true;
        break;
    }
    case UpscaleFilter::Bicubic: ok = upscale_pass(Aux::Bicubic, src, dst, upscale::easu_params(sw, sh), none); break;
    case UpscaleFilter::Sgsr1:
        ok = upscale_pass(Aux::Sgsr1, src, dst, upscale::sgsr1_viewport(sw, sh),
                          {upscale::kSgsr1EdgeThreshold, upscale::kSgsr1EdgeSharpness, 0, 0});
        break;
    case UpscaleFilter::Sgsr2:
        // Temporal only (upscale_temporal carries depth + history): the
        // spatial entry cannot run it. The d3d9 hook never passes it here.
        ok = false;
        break;
    case UpscaleFilter::Fsr1: {
        // `sharpness` is the RCAS coefficient 2^-stops (renderer.hpp).
        GpuTexture* tmp = upscale_scratch(dw, dh);
        ok = tmp && upscale_pass(Aux::Easu, src, tmp, upscale::easu_params(sw, sh), none) &&
             upscale_pass(Aux::Rcas, tmp, dst, upscale::rcas_params(dw, dh, std::clamp(sharpness, 0.25f, 1.0f)), none);
        break;
    }
    }
    if (!ok) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            std::fprintf(stderr, "[vulkan] upscale filter %d unavailable, caller falls back to a linear blit\n",
                         static_cast<int>(filter));
        }
        return false;
    }
    if (fxaa) {
        GpuTexture* tmp = upscale_scratch(dw, dh);
        if (tmp && upscale_pass(Aux::Fxaa, dst, tmp, upscale::Vec4f{1.0f / dw, 1.0f / dh, 0, 0}, none)) {
            Rect full{0, 0, static_cast<int32_t>(dw), static_cast<int32_t>(dh)};
            stretch(RenderTarget{tmp, 0, 0}, full, RenderTarget{dst, 0, 0}, full, true);
        }
    }
    return true;
}

// -------------------------------------------------- temporal ---

// Size-keyed persistent target (motion / zero velocity / history).
// Recreated on size/format change, which also drops stale history.
bool VulkanRenderer::temporal_target(GpuTexture*& t, uint32_t w, uint32_t h, GpuFormat fmt) {
    if (t) {
        if (const VulkanTexture* vt = as_texture(t);
            vt->info.width == w && vt->info.height == h && vt->info.format == fmt) {
            return true;
        }
        destroy_texture(t);
        t = nullptr;
    }
    TextureInfo info;
    info.width = w;
    info.height = h;
    info.format = fmt;
    info.render_target = true;
    t = create_texture(info);
    return t != nullptr;
}

// One SGSR2 fullscreen pass: dst <- kernel(inputs). Mirrors upscale_pass
// (same quad VS, same no-mirror convention) but binds up to 3 samplers and a
// wider push block (kind selects the SGSR2 FS). Depth inputs transition with
// the depth aspect; ensure_pass() moves them back to attachment use later.
bool VulkanRenderer::sgsr2_pass(Aux kind, GpuTexture* dst, const Sgsr2Input* inputs, uint32_t count,
                                const Sgsr2Push& push, uint32_t push_bytes) {
    VulkanTexture* d = as_texture(dst);
    if (!ok_ || !d || d->image == VK_NULL_HANDLE || !d->sampled || count == 0 || count > 3) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        VulkanTexture* t = as_texture(inputs[i].tex);
        if (!t || t->image == VK_NULL_HANDLE || !t->sampled) {
            return false;
        }
    }
    VkPipeline pipeline = aux_pipeline(kind, storage_format(d->info), VK_FORMAT_UNDEFINED);
    if (pipeline == VK_NULL_HANDLE) {
        return false;
    }
    const RenderTarget saved_color = color_;
    GpuTexture* const saved_depth = depth_;
    end_pass();
    if (!ensure_frame()) {
        color_ = saved_color;
        depth_ = saved_depth;
        return false;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    for (uint32_t i = 0; i < count; ++i) {
        VulkanTexture* t = as_texture(inputs[i].tex);
        transition(cb, t,
                   inputs[i].depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                   : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   inputs[i].depth ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
                                   : VK_IMAGE_ASPECT_COLOR_BIT);
    }
    color_ = RenderTarget{dst, 0, 0};
    depth_ = nullptr;
    const bool pass_ok = ensure_pass();
    bool ok = pass_ok;
    if (ok) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdPushConstants(cb, aux_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_bytes,
                           &push);
        VkDescriptorImageInfo images[3]{};
        VkWriteDescriptorSet writes[3]{};
        for (uint32_t i = 0; i < count; ++i) {
            VulkanTexture* t = as_texture(inputs[i].tex);
            images[i].sampler = inputs[i].linear ? linear_sampler() : nearest_sampler();
            images[i].imageView = t->sampled;
            images[i].imageLayout = inputs[i].depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                    : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &images[i];
        }
        if (has_push_) {
            for (uint32_t i = 0; i < count; ++i) {
                pfn_push_set_(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, aux_layout_, 1, 1, &writes[i]);
            }
        } else if (VkDescriptorSet set = alloc_set1(); set != VK_NULL_HANDLE) {
            for (uint32_t i = 0; i < count; ++i) {
                writes[i].dstSet = set;
            }
            vkUpdateDescriptorSets(device_, count, writes, 0, nullptr);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, aux_layout_, 1, 1, &set, 0, nullptr);
        } else {
            ok = false;
        }
        if (ok) {
            const uint32_t w = std::max<uint32_t>(d->info.width, 1);
            const uint32_t h = std::max<uint32_t>(d->info.height, 1);
            VkViewport v{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
            VkRect2D sc{{0, 0}, {w, h}};
            vkCmdSetViewport(cb, 0, 1, &v);
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 4, 1, 0, 0);
            last_pipeline_ = VK_NULL_HANDLE;  // draw() must rebind its own pipeline
            frame_has_work_ = true;
        }
    }
    color_ = saved_color;
    depth_ = saved_depth;
    return ok;
}

bool VulkanRenderer::upscale_temporal(const TemporalFrame& f) {
    if (!ok_ || !f.color || !f.depth || !f.dst) {
        return false;
    }
    VulkanTexture* c = as_texture(f.color);
    VulkanTexture* dp = as_texture(f.depth);
    VulkanTexture* dst = as_texture(f.dst);
    if (!c || !dp || !dst || c->image == VK_NULL_HANDLE || dp->image == VK_NULL_HANDLE ||
        dst->image == VK_NULL_HANDLE || c->info.format != GpuFormat::bgra8 || dst->info.format != GpuFormat::bgra8 ||
        dp->info.format != GpuFormat::depth || f.render_w == 0 || f.render_h == 0 || f.display_w == 0 ||
        f.display_h == 0) {
        return false;
    }
    // Created zeroed (create_texture clears): history starts empty (= reset)
    // and the zero velocity texture selects the depth-reprojection path.
    if (!temporal_target(temporal_motion_, f.render_w, f.render_h, GpuFormat::rgba16f) ||
        !temporal_target(temporal_vel_, f.render_w, f.render_h, GpuFormat::bgra8)) {
        return false;
    }
    const float rw = static_cast<float>(f.render_w);
    const float rh = static_cast<float>(f.render_h);
    const float dw = static_cast<float>(f.display_w);
    const float dh = static_cast<float>(f.display_h);
    // 1. convert @render: motion/depth-clip <- depth + velocity.
    Sgsr2Push pc{};
    pc.dst[0] = -1;
    pc.dst[1] = -1;
    pc.dst[2] = 1;
    pc.dst[3] = 1;
    pc.src[2] = 1;
    pc.src[3] = 1;
    std::memcpy(&pc.p[0], f.clip_to_prev, sizeof(float) * 16);
    pc.p[16] = rw;
    pc.p[17] = rh;
    pc.p[18] = 1.0f / rw;
    pc.p[19] = 1.0f / rh;
    pc.p[20] = f.fov_h_tan;
    const Sgsr2Input conv_in[2] = {{f.depth, true, false}, {temporal_vel_, false, false}};
    if (!sgsr2_pass(Aux::Sgsr2Convert, temporal_motion_, conv_in, 2, pc, 116)) {
        return false;
    }
    // Arm ASR consumes the same camera motion; on failure SGSR2 finishes the
    // frame (the SGSR2 history restarts: drop it, ASR keeps its own).
    if (f.algo == TemporalAlgo::ArmAsr) {
        const char* why = "not built (MA_ENABLE_ARM_ASR=OFF)";
        if (upscale_asr(f, why)) {
            last_temporal_algo_ = TemporalAlgo::ArmAsr;
            return true;
        }
        static bool logged = false;
        if (!logged) {
            logged = true;
            std::fprintf(stderr, "[UPSCALE] armasr unavailable (%s), using sgsr2\n", why);
        }
    }
    last_temporal_algo_ = TemporalAlgo::Sgsr2;
    if (asr_ && f.algo != TemporalAlgo::ArmAsr) {
        destroy_asr();  // mode left armasr: free its display-res history
    }
    const bool fresh_hist = temporal_hist_ == nullptr;
    if (!temporal_target(temporal_hist_, f.display_w, f.display_h, GpuFormat::bgra8)) {
        return false;
    }
    // 2. upscale @display: dst <- color + motion + history.
    Sgsr2Push pu{};
    pu.dst[0] = -1;
    pu.dst[1] = -1;
    pu.dst[2] = 1;
    pu.dst[3] = 1;
    pu.src[2] = 1;
    pu.src[3] = 1;
    pu.p[0] = rw;
    pu.p[1] = rh;
    pu.p[2] = 1.0f / rw;
    pu.p[3] = 1.0f / rh;
    pu.p[4] = dw;
    pu.p[5] = dh;
    pu.p[6] = f.jitter_x;
    pu.p[7] = f.jitter_y;
    pu.p[8] = dw / rw;
    pu.p[9] = dh / rh;
    pu.p[10] = f.min_lerp;
    pu.p[11] = (f.reset != 0 || fresh_hist) ? 1.0f : 0.0f;
    const Sgsr2Input ups_in[3] = {{temporal_hist_, false, true}, {temporal_motion_, false, false}, {f.color, false, false}};
    if (!sgsr2_pass(Aux::Sgsr2Upscale, f.dst, ups_in, 3, pu, 80)) {
        return false;
    }
    // 3. preserve the pre-HUD result as next frame's history (exact blit).
    const int32_t w = static_cast<int32_t>(f.display_w);
    const int32_t h = static_cast<int32_t>(f.display_h);
    Rect full{0, 0, w, h};
    stretch(RenderTarget{f.dst, 0, 0}, full, RenderTarget{temporal_hist_, 0, 0}, full, false);
    return true;
}

#ifdef MA_ARM_ASR
using namespace arm;  // Arm ASR's public API lives in namespace arm

struct VulkanRenderer::AsrState {
    FfxmFsr2Context ctx{};
    std::vector<uint8_t> scratch;
    uint32_t rw = 0, rh = 0, dw = 0, dh = 0;
};

void VulkanRenderer::destroy_asr() {
    if (!asr_) {
        return;
    }
    if (device_) {
        vkDeviceWaitIdle(device_);  // ASR owns in-flight descriptors/images
    }
    ffxmFsr2ContextDestroy(&asr_->ctx);
    delete asr_;
    asr_ = nullptr;
}

namespace {
FfxmResource asr_resource(VkImage image, FfxmSurfaceFormat format, uint32_t w, uint32_t h, FfxmResourceUsage usage,
                          FfxmResourceStates state, const wchar_t* name) {
    FfxmResourceDescription d{};
    d.type = FFXM_RESOURCE_TYPE_TEXTURE2D;
    d.format = format;
    d.width = w;
    d.height = h;
    d.depth = 1;
    d.mipCount = 1;
    d.flags = FFXM_RESOURCE_FLAGS_NONE;
    d.usage = usage;
    return ffxmGetResourceVK(reinterpret_cast<void*>(image), d, const_cast<wchar_t*>(name), state);
}
}  // namespace

bool VulkanRenderer::upscale_asr(const TemporalFrame& f, const char*& why) {
    if (!asr_capable_) {
        why = "device lacks shaderFloat16/subgroupExtendedTypes/fragmentStoresAndAtomics/quad subgroups";
        return false;
    }
    // 1. depth -> r32f (texel exact) so ASR can sample it as a colour input.
    if (!temporal_target(asr_depth_, f.render_w, f.render_h, GpuFormat::r32f)) {
        why = "r32f depth target";
        return false;
    }
    Sgsr2Push pd{};
    pd.dst[0] = -1;
    pd.dst[1] = -1;
    pd.dst[2] = 1;
    pd.dst[3] = 1;
    pd.src[2] = 1;
    pd.src[3] = 1;
    const Sgsr2Input din[1] = {{f.depth, true, false}};
    if (!sgsr2_pass(Aux::AsrDepth, asr_depth_, din, 1, pd, 32)) {
        why = "depth copy pass";
        return false;
    }
    // 2. context per (render, display) size; recreation drops its history.
    bool reset = f.reset != 0;
    if (!asr_ || asr_->rw != f.render_w || asr_->rh != f.render_h || asr_->dw != f.display_w ||
        asr_->dh != f.display_h) {
        destroy_asr();
        auto* s = new AsrState{};
        s->scratch.resize(ffxmGetScratchMemorySizeVK(physical_, FFXM_FSR2_CONTEXT_COUNT));
        VkDeviceContext vdc{device_, physical_, vkGetDeviceProcAddr};
        FfxmFsr2ContextDescription cd{};
        cd.qualityMode = FFXM_FSR2_SHADER_QUALITY_MODE_BALANCED;
        cd.flags = 0;  // LDR, D3D depth [0,1] (not inverted, finite far)
        cd.maxRenderSize = {f.render_w, f.render_h};
        cd.displaySize = {f.display_w, f.display_h};
        FfxmErrorCode rc = ffxmGetInterfaceVK(&cd.backendInterface, ffxmGetDeviceVK(&vdc), s->scratch.data(),
                                              s->scratch.size(), FFXM_FSR2_CONTEXT_COUNT);
        if (rc == FFXM_OK) {
            rc = ffxmFsr2ContextCreate(&s->ctx, &cd);
        }
        if (rc != FFXM_OK) {
            delete s;
            asr_capable_ = false;  // never retry per frame
            static char msg[64];
            std::snprintf(msg, sizeof msg, "context creation failed, ffxm error 0x%x", static_cast<unsigned>(rc));
            why = msg;
            return false;
        }
        s->rw = f.render_w;
        s->rh = f.render_h;
        s->dw = f.display_w;
        s->dh = f.display_h;
        asr_ = s;
        reset = true;
        std::fprintf(stderr, "[UPSCALE] armasr context %ux%u -> %ux%u (balanced)\n", f.render_w, f.render_h,
                     f.display_w, f.display_h);
    }
    VulkanTexture* c = as_texture(f.color);
    if (storage_format(c->info) != VK_FORMAT_R8G8B8A8_UNORM || storage_format(as_texture(f.dst)->info) != VK_FORMAT_R8G8B8A8_UNORM) {
        why = "colour input/output not RGBA8 render targets";  // ASR has no BGRA surface format
        return false;
    }
    VulkanTexture* dz = as_texture(asr_depth_);
    VulkanTexture* mv = as_texture(temporal_motion_);
    VulkanTexture* out = as_texture(f.dst);
    // 3. record into the frame CB outside any render pass. Inputs sit in
    // SHADER_READ_ONLY, the output in COLOR_ATTACHMENT; ASR restores those
    // registered states when the dispatch ends, so our layout tracking holds.
    end_pass();
    if (!ensure_frame()) {
        why = "no frame";
        return false;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    transition(cb, c, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, dz, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, mv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, out, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    // ASR reads colour from compute too; our transitions target fragment
    // stages, so close every hazard once per frame.
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
    const float rw = static_cast<float>(f.render_w);
    const float rh = static_cast<float>(f.render_h);
    FfxmFsr2DispatchDescription dd{};
    dd.commandList = ffxmGetCommandListVK(cb);
    dd.color = asr_resource(c->image, FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM, f.render_w, f.render_h,
                            FFXM_RESOURCE_USAGE_READ_ONLY, FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ, L"ma_color");
    dd.depth = asr_resource(dz->image, FFXM_SURFACE_FORMAT_R32_FLOAT, f.render_w, f.render_h,
                            FFXM_RESOURCE_USAGE_READ_ONLY, FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ, L"ma_depth");
    dd.motionVectors = asr_resource(mv->image, FFXM_SURFACE_FORMAT_R16G16B16A16_FLOAT, f.render_w, f.render_h,
                                    FFXM_RESOURCE_USAGE_READ_ONLY, FFXM_RESOURCE_STATE_PIXEL_COMPUTE_READ, L"ma_mv");
    dd.output = asr_resource(out->image, FFXM_SURFACE_FORMAT_R8G8B8A8_UNORM, f.display_w, f.display_h,
                             FFXM_RESOURCE_USAGE_RENDERTARGET, FFXM_RESOURCE_STATE_PIXEL_WRITE, L"ma_output");
    // Same convention as FSR2: pixel jitter added to the projection with y
    // negated in NDC (temporal::jitter_ndc).
    dd.jitterOffset = {f.jitter_x, f.jitter_y};
    // SGSR2 motion is the NDC delta curr - prev; ASR wants prevUV - currUV
    // in render pixels before its own 1/renderSize scale.
    dd.motionVectorScale = {-0.5f * rw, 0.5f * rh};
    dd.renderSize = {f.render_w, f.render_h};
    dd.enableSharpening = f.sharpness > 0.0f;
    dd.sharpness = f.sharpness;
    dd.frameTimeDelta = f.frame_ms;
    dd.preExposure = 1.0f;
    dd.reset = reset;
    dd.cameraNear = f.near_z;
    dd.cameraFar = f.far_z;
    dd.cameraFovAngleVertical = 2.0f * std::atan(f.fov_h_tan * rh / rw);
    dd.viewSpaceToMetersFactor = 1.0f;  // SA world units are metres
    const FfxmErrorCode rc = ffxmFsr2ContextDispatch(&asr_->ctx, &dd);
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
    last_pipeline_ = VK_NULL_HANDLE;  // ASR bound its own pipelines/sets
    frame_has_work_ = true;
    if (rc != FFXM_OK) {
        asr_capable_ = false;
        why = "dispatch failed";
        return false;
    }
    return true;
}
#else
void VulkanRenderer::destroy_asr() {}
bool VulkanRenderer::upscale_asr(const TemporalFrame&, const char*&) { return false; }
#endif

// -------------------------------------------------- present ---

bool VulkanRenderer::init_offscreen(uint32_t w, uint32_t h) {
    if (!blit_rgba_) {
        std::fprintf(stderr, "[vulkan] offscreen needs RGBA blit support\n");
        return false;
    }
    offscreen_w_ = std::max<uint32_t>(w, 1);
    offscreen_h_ = std::max<uint32_t>(h, 1);
    TextureInfo info;
    info.width = offscreen_w_;
    info.height = offscreen_h_;
    info.format = GpuFormat::bgra8;
    info.render_target = true;
    offscreen_image_ = as_texture(create_texture(info));
    if (!offscreen_image_) {
        return false;
    }
    size_t size = static_cast<size_t>(offscreen_w_) * offscreen_h_ * 4;
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device_, &bi, nullptr, &snapshot_buffer_) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, snapshot_buffer_, &req);
    uint32_t type = memory_type(physical_, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type == ~0u) {
        return false;
    }
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (vkAllocateMemory(device_, &ai, nullptr, &snapshot_mem_) != VK_SUCCESS) {
        return false;
    }
    vkBindBufferMemory(device_, snapshot_buffer_, snapshot_mem_, 0);
    if (vkMapMemory(device_, snapshot_mem_, 0, req.size, 0, &snapshot_ptr_) != VK_SUCCESS) {
        return false;
    }
    std::fprintf(stderr, "[vulkan] offscreen present target %ux%u\n", offscreen_w_, offscreen_h_);
    return true;
}

void VulkanRenderer::destroy_swapchain() {
    for (auto& si : swap_images_) {
        if (si.view) {
            vkDestroyImageView(device_, si.view, nullptr);
        }
    }
    swap_images_.clear();
    if (swapchain_) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

#ifdef __ANDROID__
bool VulkanRenderer::acquire_window() {
    uint64_t generation = 0;
    ANativeWindow* window = ma_host_android_acquire_surface(&generation);
    if (generation != surface_generation_ || (window && !window_)) {
        destroy_swapchain();
        surface_generation_ = generation;
        if (window_) {
            ANativeWindow_release(window_);
            window_ = nullptr;
        }
        if (surface_) {
            vkDestroySurfaceKHR(instance_, surface_, nullptr);
            surface_ = VK_NULL_HANDLE;
        }
        if (window) {
            window_ = window;
            window = nullptr;  // keep our reference while presenting
            VkAndroidSurfaceCreateInfoKHR sci{};
            sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            sci.window = window_;
            if (!pfn_create_android_surface_ ||
                pfn_create_android_surface_(instance_, &sci, nullptr, &surface_) != VK_SUCCESS) {
                std::fprintf(stderr, "[vulkan] vkCreateAndroidSurfaceKHR failed\n");
                ANativeWindow_release(window_);
                window_ = nullptr;
                if (window) {
                    ANativeWindow_release(window);
                }
                return false;
            }
        }
    }
    if (window) {
        ANativeWindow_release(window);
    }
    return window_ != nullptr;
}
#endif

#ifdef __ANDROID__
// Swapchain shape for a window of w x h. The present pass is a plain
// vkCmdBlitImage, which cannot rotate, so the swapchain uses IDENTITY and
// the compositor applies the panel rotation (pre-rotating into a portrait
// image drew the landscape frame sideways in a narrow strip on the V2244).
// The extent follows the window orientation: Android may report
// currentExtent in the panel's native (portrait) orientation.
static void choose_swapchain_shape(const VkSurfaceCapabilitiesKHR& caps, uint32_t w, uint32_t h, VkExtent2D& extent,
                            VkSurfaceTransformFlagBitsKHR& pre) {
    pre = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                                                             : caps.currentTransform;
    extent = caps.currentExtent;
    if (extent.width == 0xffffffffu) {
        extent.width = w;
        extent.height = h;
    }
    const bool rotated = (pre & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR |
                                 VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR |
                                 VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR)) != 0;
    const bool window_landscape = w > h;
    const bool extent_landscape = extent.width > extent.height;
    if (!rotated && w > 0 && h > 0 && window_landscape != extent_landscape) {
        std::swap(extent.width, extent.height);
    }
    if (rotated && window_landscape == extent_landscape) {
        std::swap(extent.width, extent.height);
    }
    extent.width = std::clamp(extent.width, caps.minImageExtent.width, std::max(caps.minImageExtent.width, caps.maxImageExtent.width));
    extent.height = std::clamp(extent.height, caps.minImageExtent.height, std::max(caps.minImageExtent.height, caps.maxImageExtent.height));
}
#endif

bool VulkanRenderer::recreate_swapchain(uint32_t w, uint32_t h) {
#ifdef __ANDROID__
    if (offscreen_ || !window_ || !surface_) {
        return false;
    }
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps) != VK_SUCCESS) {
        return false;
    }
    VkExtent2D extent{};
    VkSurfaceTransformFlagBitsKHR pre = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    choose_swapchain_shape(caps, w, h, extent, pre);
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    if (!swapchain_transform_logged_ || caps.currentTransform != swapchain_surface_transform_) {
        std::fprintf(stderr, "[vulkan] surface transform current=%u supported=%u using=%u extent=%ux%u window=%ux%u\n",
                     static_cast<unsigned>(caps.currentTransform), static_cast<unsigned>(caps.supportedTransforms),
                     static_cast<unsigned>(pre), extent.width, extent.height, w, h);
        swapchain_transform_logged_ = true;
    }
    uint32_t nfmt = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &nfmt, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(nfmt);
    if (nfmt) {
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &nfmt, fmts.data());
    }
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorspace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    for (auto& f : fmts) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            format = f.format;
            break;
        }
    }
    if (format == VK_FORMAT_UNDEFINED && !fmts.empty()) {
        format = fmts[0].format;
        colorspace = fmts[0].colorSpace;
    }
    if (format == VK_FORMAT_UNDEFINED) {
        return false;
    }
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(physical_, queue_family_, surface_, &supported);
    if (!supported) {
        return false;
    }
    uint32_t image_count = 3;
    image_count = std::max(image_count, caps.minImageCount);
    if (caps.maxImageCount) {
        image_count = std::min(image_count, caps.maxImageCount);
    }
    VkSwapchainKHR old = swapchain_;
    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = surface_;
    sci.minImageCount = image_count;
    sci.imageFormat = format;
    sci.imageColorSpace = colorspace;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = pre;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;  // vsync parity with GLES
    sci.clipped = VK_TRUE;
    sci.oldSwapchain = old;
    if (vkCreateSwapchainKHR(device_, &sci, nullptr, &swapchain_) != VK_SUCCESS) {
        swapchain_ = old;
        return false;
    }
    if (old) {
        vkDestroySwapchainKHR(device_, old, nullptr);
    }
    for (auto& si : swap_images_) {
        if (si.view) {
            vkDestroyImageView(device_, si.view, nullptr);
        }
    }
    swap_images_.clear();
    uint32_t ni = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &ni, nullptr);
    std::vector<VkImage> images(ni);
    if (ni) {
        vkGetSwapchainImagesKHR(device_, swapchain_, &ni, images.data());
    }
    for (VkImage img : images) {
        SwapImage si{};
        si.image = img;
        si.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vi.subresourceRange.levelCount = 1;
        vi.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device_, &vi, nullptr, &si.view) != VK_SUCCESS) {
            return false;
        }
        swap_images_.push_back(si);
    }
    swapchain_format_ = format;
    swapchain_w_ = extent.width;
    swapchain_h_ = extent.height;
    swapchain_transform_ = pre;
    swapchain_surface_transform_ = caps.currentTransform;
    {
        VkFormatProperties p{};
        vkGetPhysicalDeviceFormatProperties(physical_, format, &p);
        blit_swap_ = (p.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0;
    }
    ma_host_android_surface_in_use(surface_generation_);
    std::fprintf(stderr, "[vulkan] swapchain %ux%u format=%d images=%u (generation %llu)\n", extent.width,
                 extent.height, static_cast<int>(format), ni, static_cast<unsigned long long>(surface_generation_));
    return true;
#else
    (void)w;
    (void)h;
    return false;
#endif
}

bool VulkanRenderer::present_to_swapchain(VulkanTexture* bb) {
#ifdef __ANDROID__
    if (offscreen_ || !ok_) {
        return false;
    }
    if (!acquire_window()) {
        ++hidden_frames_;
        return false;  // detached surface: skip the frame, keep rendering
    }
    int32_t ww = ANativeWindow_getWidth(window_);
    int32_t hh = ANativeWindow_getHeight(window_);
    if (ww <= 0 || hh <= 0) {
        ++hidden_frames_;
        return false;
    }
    // swapchain_w_/h_ are the pre-transform (possibly swapped) extents; the
    // window size is unswapped, so compare transposed when rotated.
    bool stored_rotated =
        (swapchain_transform_ &
         (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR |
          VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR |
          VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR)) != 0;
    bool size_mismatch = false;
    if (!swapchain_) {
        size_mismatch = true;
    } else if (stored_rotated) {
        size_mismatch =
            static_cast<uint32_t>(ww) != swapchain_h_ || static_cast<uint32_t>(hh) != swapchain_w_;
    } else {
        size_mismatch =
            static_cast<uint32_t>(ww) != swapchain_w_ || static_cast<uint32_t>(hh) != swapchain_h_;
    }
    if (size_mismatch) {
        end_pass();
        submit_frame(false);
        if (!recreate_swapchain(static_cast<uint32_t>(ww), static_cast<uint32_t>(hh))) {
            ++hidden_frames_;
            return false;
        }
        // Rotation/resize drops in-flight slot state; start clean.
        vkQueueWaitIdle(queue_);
    }
    Slot& slot = slots_[slot_];
    if (!ensure_frame()) {
        return false;
    }
    uint32_t index = 0;
    VkResult acq = vkAcquireNextImageKHR(device_, swapchain_, 1'000'000'000ull, slot.acquire, VK_NULL_HANDLE, &index);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR || acq == VK_ERROR_SURFACE_LOST_KHR) {
        vkResetFences(device_, 1, &slot.fence);
        slot.recording = false;
        last_pipeline_ = VK_NULL_HANDLE;
        vkResetCommandPool(device_, slot.pool, 0);
        destroy_swapchain();
        return false;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
        return false;
    }
    VkCommandBuffer cb = slot.cb;
    end_pass();
    SwapImage& si = swap_images_[index];
    // Swap image layout tracking (UNDEFINED first use needs no barrier).
    VkImageMemoryBarrier pre[1]{};
    pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].image = si.image;
    pre[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    pre[0].subresourceRange.levelCount = 1;
    pre[0].subresourceRange.layerCount = 1;
    pre[0].oldLayout = si.layout;
    pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    pre[0].srcAccessMask = si.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT;
    pre[0].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, pre);
    si.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (bb && bb->image) {
        bool src_native = !bb->info.render_target;
        bool can_blit = !(src_native ? !blit_bgra_ : !blit_rgba_) && blit_swap_;
        if (!can_blit) {
            VkClearColorValue black{};
            VkImageSubresourceRange range{};
            range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            range.levelCount = 1;
            range.layerCount = 1;
            vkCmdClearColorImage(cb, si.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        } else {
            uint32_t bw = std::max<uint32_t>(bb->info.width, 1);
            uint32_t bh = std::max<uint32_t>(bb->info.height, 1);
            double scale = std::min(static_cast<double>(swapchain_w_) / bw, static_cast<double>(swapchain_h_) / bh);
            uint32_t vw = static_cast<uint32_t>(bw * scale);
            uint32_t vh = static_cast<uint32_t>(bh * scale);
            uint32_t vx = (swapchain_w_ - vw) / 2;
            uint32_t vy = (swapchain_h_ - vh) / 2;
            // Letterbox like GLES show(), into the pre-transform (possibly
            // swapped) swap image; the presentation engine applies
            // swapchain_transform_ on present.
            VkClearColorValue black{};
            VkImageSubresourceRange range{};
            range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            range.levelCount = 1;
            range.layerCount = 1;
            vkCmdClearColorImage(cb, si.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
            transition(cb, bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            VkImageBlit blit{};
            blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.srcSubresource.layerCount = 1;
            blit.srcOffsets[1] = {static_cast<int32_t>(bw), static_cast<int32_t>(bh), 1};
            blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.dstSubresource.layerCount = 1;
            // FX-MIRROR: U/V flip by swapping dst x/y (menus stay readable: the
            // native layer clears the flags while CMenuManager::m_bMenuActive is set).
            const ScreenFlipRect flip_rect = screen_flip_dst_rect(
                screen_flip_mirror(), screen_flip_upside_down(), static_cast<int32_t>(vx), static_cast<int32_t>(vy),
                vw, vh);
            blit.dstOffsets[0] = {flip_rect.x0, flip_rect.y0, 0};
            blit.dstOffsets[1] = {flip_rect.x1, flip_rect.y1, 1};
            vkCmdBlitImage(cb, bb->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, si.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            transition(cb, bb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    } else {
        VkClearColorValue black{};
        VkImageSubresourceRange range{};
        range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = 1;
        range.layerCount = 1;
        vkCmdClearColorImage(cb, si.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    }
    VkImageMemoryBarrier post{};
    post.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    post.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post.image = si.image;
    post.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    post.subresourceRange.levelCount = 1;
    post.subresourceRange.layerCount = 1;
    post.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    post.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &post);
    si.layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkEndCommandBuffer(cb);
    slot.recording = false;
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si_info{};
    si_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si_info.waitSemaphoreCount = 1;
    si_info.pWaitSemaphores = &slot.acquire;
    si_info.pWaitDstStageMask = &wait_stage;
    si_info.commandBufferCount = 1;
    si_info.pCommandBuffers = &cb;
    si_info.signalSemaphoreCount = 1;
    si_info.pSignalSemaphores = &slot.release;
    vkResetFences(device_, 1, &slot.fence);
    frame_has_work_ = false;
    last_pipeline_ = VK_NULL_HANDLE;
    // As in submit_frame: a failed submit never signals; close with a null
    // fence so later writes do not stall on it forever.
    VkFence submitted = VK_NULL_HANDLE;
    if (vkQueueSubmit(queue_, 1, &si_info, slot.fence) != VK_SUCCESS) {
        std::fprintf(stderr, "[vulkan] present submit failed, dropping frame\n");
        // Never leave a begun-but-unsubmitted command buffer behind: reset
        // the slot so the next frame records cleanly (device is likely lost;
        // the caller falls back to GLES/ANGLE and recreates us).
        vkResetCommandPool(device_, slot.pool, 0);
        slot.recording = false;
    } else {
        submitted = slot.fence;
        slot.fence_live = true;
    }
    ring_close(vertex_ring_, submitted, submit_id_);
    ring_close(index_ring_, submitted, submit_id_);
    ring_close(uniform_ring_, submitted, submit_id_);
    ring_close(staging_ring_, submitted, submit_id_);
    if (submitted == VK_NULL_HANDLE) {
        slot_ = (slot_ + 1) % kMaxFlight;
        return false;
    }
    ++submit_id_;
    VkPresentInfoKHR pi{};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &slot.release;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &index;
    VkResult pres = vkQueuePresentKHR(queue_, &pi);
    slot_ = (slot_ + 1) % kMaxFlight;
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_ERROR_SURFACE_LOST_KHR) {
        destroy_swapchain();
    } else if (pres == VK_SUBOPTIMAL_KHR) {
        // SUBOPTIMAL is benign (e.g., first present after create): only drop
        // the swapchain when the surface size/transform actually changed, or
        // we recreate every frame (vivo V2244: 2249 recreations in one run).
        bool changed = true;
        VkSurfaceCapabilitiesKHR caps{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps) == VK_SUCCESS) {
            // With an IDENTITY swapchain on a rotated panel every present is
            // SUBOPTIMAL by design (the compositor rotates): only a size or
            // surface-transform change since creation needs a new swapchain.
            VkExtent2D ext{};
            VkSurfaceTransformFlagBitsKHR pre_now = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            choose_swapchain_shape(caps, static_cast<uint32_t>(ww), static_cast<uint32_t>(hh), ext, pre_now);
            changed = ext.width != swapchain_w_ || ext.height != swapchain_h_ ||
                      caps.currentTransform != swapchain_surface_transform_;
        }
        if (changed) {
            destroy_swapchain();
        }
    }
    if (pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR) {
        note_present_frame();
        return true;
    }
    return false;
#else
    (void)bb;
    ++hidden_frames_;
    return false;
#endif
}

bool VulkanRenderer::present_to_offscreen(VulkanTexture* bb) {
    if (!ok_ || !offscreen_image_) {
        return false;
    }
    end_pass();
    if (!ensure_frame()) {
        return false;
    }
    VkCommandBuffer cb = slots_[slot_].cb;
    if (bb && bb->image) {
        transition(cb, bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        transition(cb, offscreen_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        Rect sr{0, 0, static_cast<int32_t>(bb->info.width), static_cast<int32_t>(bb->info.height)};
        Rect dr{0, 0, static_cast<int32_t>(offscreen_w_), static_cast<int32_t>(offscreen_h_)};
        blit_image(cb, bb, offscreen_image_, sr, dr, true, 0, 0, 0, 0);
        transition(cb, bb, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        transition(cb, offscreen_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    // Copy the present image to the host snapshot (deterministic test path).
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {offscreen_w_, offscreen_h_, 1};
    vkCmdCopyImageToBuffer(cb, offscreen_image_->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, snapshot_buffer_, 1,
                           &copy);
    frame_has_work_ = true;
    submit_frame(true);  // deterministic: pixels valid on return
    const uint8_t* src = static_cast<const uint8_t*>(snapshot_ptr_);
    snapshot_.assign(src, src + static_cast<size_t>(offscreen_w_) * offscreen_h_ * 4);
    snapshot_w_ = offscreen_w_;
    snapshot_h_ = offscreen_h_;
    return true;
}

void VulkanRenderer::present(GpuTexture* backbuffer) {
    if (!ok_) {
        return;
    }
    ++frame_;
    update_fps_counter();
    VulkanTexture* bb = as_texture(backbuffer);
    // Capture runs on the backbuffer texture (PPM next to the GLES PNGs).
    if (bb && bb->image != VK_NULL_HANDLE) {
        if (should_capture(frame_)) {
            capture(reinterpret_cast<GpuTexture*>(bb), options_.capture_dir / std::format("frame_{:05}.ppm", frame_));
        }
    }
    if (offscreen_) {
        present_to_offscreen(bb);
    } else {
        present_to_swapchain(bb);
    }
    if (pipe_cache_dirty_ && frame_ % 60 == 0) {
        pipe_cache_dirty_ = false;
        // Best-effort persist; failure just delays to shutdown.
        size_t size = 0;
        if (vkGetPipelineCacheData(device_, pipeline_cache_, &size, nullptr) == VK_SUCCESS && size > 0 &&
            !shader_cache_.empty()) {
            std::vector<uint8_t> data(size);
            if (vkGetPipelineCacheData(device_, pipeline_cache_, &size, data.data()) == VK_SUCCESS) {
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(physical_, &props);
                char name[64];
                uint64_t uuid_lo = 0;
                std::memcpy(&uuid_lo, props.pipelineCacheUUID, sizeof uuid_lo);
                std::snprintf(name, sizeof name, "vk_pcache_%016llx_%u.bin",
                              static_cast<unsigned long long>(uuid_lo), vk::kVkPipelineCacheVersion);
                std::string tmp =
                    (std::filesystem::path(shader_cache_) / (std::string(name) + ".tmp")).string();
                if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
                    bool ok = std::fwrite(data.data(), 1, size, f) == size;
                    ok = std::fclose(f) == 0 && ok;
                    std::error_code ec;
                    if (ok) {
                        std::filesystem::rename(tmp, std::filesystem::path(shader_cache_) / name, ec);
                    }
                }
            }
        }
    }
    last_pipeline_ = VK_NULL_HANDLE;
    report_progress();
}

void VulkanRenderer::present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) {
    if (!ok_ || !bgra || width == 0 || height == 0) {
        return;
    }
    if (!image_ || as_texture(image_)->info.width != width || as_texture(image_)->info.height != height) {
        destroy_texture(image_);
        TextureInfo info;
        info.width = width;
        info.height = height;
        info.opaque = true;
        image_ = create_texture(info);
    }
    upload(image_, 0, 0, bgra, pitch);
    ++image_frame_;
    VulkanTexture* img = as_texture(image_);
    if (offscreen_) {
        present_to_offscreen(img);
    } else {
        present_to_swapchain(img);
    }
    if (should_capture(image_frame_)) {
        capture(reinterpret_cast<GpuTexture*>(img), options_.capture_dir / std::format("movie_{:05}.ppm", image_frame_));
    }
}

bool VulkanRenderer::should_capture(uint64_t n) const {
    return !options_.capture_dir.empty() &&
           (options_.capture_all ||
            std::find(options_.capture_frames.begin(), options_.capture_frames.end(), n) !=
                options_.capture_frames.end());
}

// PPM writer (no AndroidBitmap on Linux; trivially viewable, same trigger
// points as the GLES PNG captures).
void VulkanRenderer::capture(GpuTexture* t, const std::filesystem::path& path) {
    VulkanTexture* tex = as_texture(t);
    if (!tex || tex->image == VK_NULL_HANDLE) {
        return;
    }
    uint32_t w = std::max<uint32_t>(tex->info.width, 1);
    uint32_t h = std::max<uint32_t>(tex->info.height, 1);
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4);
    uint32_t pitch = w * 4;
    RenderTarget src{t, 0, 0};
    // read_back handles depth... no: only bgra8; capture of a depth target
    // is meaningless, skip like GLES read_rgba FBO path would.
    uint32_t level_w = level_dim(tex->info.width, 0);
    uint32_t level_h = level_dim(tex->info.height, 0);
    (void)level_w;
    (void)level_h;
    if (!read_back(src, rgba.data(), pitch)) {
        return;
    }
    // read_back returns D3D (BGRA) order for bgra8 textures (plain or
    // target) and decode order (RGBA) for BC; PPM wants RGB either way.
    bool d3d_order = tex->info.format == GpuFormat::bgra8;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    FILE* f = std::fopen(path.string().c_str(), "wb");
    if (!f) {
        return;
    }
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = rgba.data() + static_cast<size_t>(y) * pitch;
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t px[3] = {row[4 * x + (d3d_order ? 2 : 0)], row[4 * x + 1], row[4 * x + (d3d_order ? 0 : 2)]};
            std::fwrite(px, 1, 3, f);
        }
    }
    std::fclose(f);
    std::fprintf(stderr, "[CAPTURE] %s\n", path.string().c_str());
}

void VulkanRenderer::update_fps_counter() {
    const auto now = std::chrono::steady_clock::now();
    if (fps_frames_ == 0) {
        fps_since_ = now;
    }
    ++fps_frames_;
    const double secs = std::chrono::duration<double>(now - fps_since_).count();
    if (secs >= 0.5) {
        fps_ = static_cast<float>((fps_frames_ - 1) / secs);
        fps_frames_ = 1;
        fps_since_ = now;
    }
}

void VulkanRenderer::report_progress() {
    if ((frame_ % 10) == 0) {  // TEMP stencil probe: fast mode switch
        int m = sdbg_prop("debug.ma.sdbg");
        if (m != sdbg_mode_) {
            sdbg_mode_ = m;
            pipelines_.clear();  // TEMP: leak old pipelines so mode 4 rebakes
            std::fprintf(stderr, "[vulkan] SDBG switch mode=%d frame=%llu\n", m, (unsigned long long)frame_);
        }
    }
    auto now = std::chrono::steady_clock::now();
    if (last_report_.time_since_epoch().count() == 0) {
        last_report_ = now;
        return;
    }
    if (now - last_report_ >= std::chrono::seconds(10)) {
        double secs = std::chrono::duration<double>(now - last_report_).count();
        std::fprintf(stderr, "[vulkan] %.1f fps, %llu frames, %llu movie frames, %llu draws, %llu pipelines, "
                             "%llu hidden, errors=%d shader_failed=%d\n",
                     static_cast<double>(frame_ + image_frame_ - reported_frames_) / secs,
                     static_cast<unsigned long long>(frame_), static_cast<unsigned long long>(image_frame_),
                     static_cast<unsigned long long>(draws_), static_cast<unsigned long long>(pipelines_.size()),
                     static_cast<unsigned long long>(hidden_frames_), validation_errors_.load(),
                     g_vk_shader_failed);
        std::fprintf(stderr, "[vulkan] SDBG mode=%d clampok=%d ", sdbg_mode_, (int)sdbg_clamp_ok_);
        std::fprintf(stderr, "[vulkan] SDBG stencil draws=%llu incr=%llu decr=%llu quad=%llu nodepth=%llu cull=%d/%d quad ref=%d zt=%d blend=%d rmask=%d fmt=%d\n",
                     (unsigned long long)sdbg_[4], (unsigned long long)sdbg_[0], (unsigned long long)sdbg_[1],
                     (unsigned long long)sdbg_[2], (unsigned long long)sdbg_[3], sdbg_cull_[0], sdbg_cull_[1], sdbg_q_[0],
                     sdbg_q_[1], sdbg_q_[2], sdbg_q_[3], (int)vk::depth_format(d32_supported_));
        reported_frames_ = frame_ + image_frame_;
        last_report_ = now;
    }
}

std::unique_ptr<Renderer> create_vulkan(const PresentOptions& options) {
    auto r = VulkanRenderer::create(options);
    if (!r) {
        std::fprintf(stderr, "[vulkan] unavailable, caller falls back to GLES\n");
        return nullptr;
    }
    return r;
}

// Test hooks (tests/gfx/vk_backend_test.cpp).
bool vk_test_snapshot(const Renderer* r, std::vector<uint8_t>& out, uint32_t& w, uint32_t& h) {
    if (const auto* v = dynamic_cast<const VulkanRenderer*>(r)) {
        return v->snapshot(out, w, h);
    }
    return false;
}

int vk_test_validation_errors(const Renderer* r) {
    if (const auto* v = dynamic_cast<const VulkanRenderer*>(r)) {
        return v->validation_errors();
    }
    return -1;
}

Renderer::TemporalAlgo vk_test_last_temporal_algo(const Renderer* r) {
    if (const auto* v = dynamic_cast<const VulkanRenderer*>(r)) {
        return v->last_temporal_algo();
    }
    return Renderer::TemporalAlgo::Sgsr2;
}

bool vk_test_asr_features(const Renderer* r) {
    const auto* v = dynamic_cast<const VulkanRenderer*>(r);
    return v && v->asr_features();
}

}  // namespace ma::gfx
