#pragma once

#include "ff.hpp"
#include "formats.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace ma::gfx {

struct GpuTexture;
struct GpuBuffer;

struct TextureInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t levels = 1;
    GpuFormat format = GpuFormat::bgra8;
    bool cube = false;
    bool render_target = false;
    bool opaque = false;
};

struct SamplerDesc {
    uint8_t address_u = 1;
    uint8_t address_v = 1;
    uint8_t address_w = 1;
    uint8_t mag = 1;
    uint8_t min = 1;
    uint8_t mip = 0;
    uint8_t max_anisotropy = 1;
    uint8_t border_white = 0;
    uint8_t max_mip_level = 0;
    uint8_t pad[3] = {};
};

struct StencilFace {
    uint8_t fail = 1;
    uint8_t depth_fail = 1;
    uint8_t pass = 1;
    uint8_t func = 8;
};

struct DepthStencilDesc {
    uint8_t depth_test = 0;
    uint8_t depth_write = 0;
    uint8_t depth_func = 4;
    uint8_t stencil = 0;
    StencilFace front{};
    StencilFace back{};
    uint8_t read_mask = 0xff;
    uint8_t write_mask = 0xff;
    uint8_t pad[2] = {};
};

struct StreamData {
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    GpuBuffer* buffer = nullptr;
    uint32_t offset = 0;
};

struct VertexConstants {
    int32_t i[16][4] = {};
    uint32_t b[16] = {};
    float c[256][4] = {};
};

struct PixelConstants {
    int32_t i[16][4] = {};
    uint32_t b[16] = {};
    float c[224][4] = {};
};

struct DrawCall {
    PipelineKey key{};
    VertexUniforms vs{};
    FragmentUniforms fs{};
    std::array<StreamData, kMaxStreams> streams{};
    const uint8_t* indices = nullptr;
    GpuBuffer* index_buffer = nullptr;
    uint32_t index_offset = 0;
    uint32_t index_count = 0;
    bool index32 = false;
    int32_t base_vertex = 0;
    uint32_t first_vertex = 0;
    uint32_t vertex_count = 0;
    uint8_t primitive = 0;
    std::array<GpuTexture*, kMaxStages> textures{};
    std::array<SamplerDesc, kMaxStages> samplers{};
    Viewport viewport{};
    bool scissor_enable = false;
    Rect scissor{};
    DepthStencilDesc depth_stencil{};
    uint8_t cull = 1;
    bool wireframe = false;
    float depth_bias = 0;
    float slope_bias = 0;
    uint32_t stencil_ref = 0;
    float blend_color[4] = {};
    const VertexConstants* vs_consts = nullptr;
    uint32_t vs_const_bytes = 0;
    const PixelConstants* ps_consts = nullptr;
    uint32_t ps_const_bytes = 0;
};

enum class BufferWrite : uint8_t { no_overwrite = 0, discard = 1, keep = 2 };

// Spatial-upscaling filter for Renderer::upscale (host/src/gfx/post.* owns
// the mode/scale/sharpness policy; backends only execute the blit).
// Bilinear needs no shader (GPU blit); the rest use the quad path.
// Sgsr2 is temporal (Renderer::upscale_temporal); it shares the enum so the
// d3d9 hook maps upscale.mode without a second switch.
enum class UpscaleFilter : uint8_t { Bilinear, Bicubic, Fsr1, Sgsr1, Sgsr2 };

struct BufferStats {
    uint64_t buffers = 0;
    uint64_t bytes = 0;
    uint64_t updates = 0;
    uint64_t updated_bytes = 0;
    uint64_t renames = 0;
    uint64_t renamed_bytes = 0;
};

struct RenderTarget {
    GpuTexture* texture = nullptr;
    uint32_t face = 0;
    uint32_t level = 0;
};

struct LightPoolVertex {
    float position[2];
    float uv[2];
    float colour[4];
    float light[4];
    float vertical[4];
};

struct LightPoolPass {
    std::span<const LightPoolVertex> vertices;
    float inverse_view_projection[16] = {};
    float fog[4] = {};
};

struct PresentOptions {
    std::filesystem::path capture_dir;
    std::vector<uint32_t> capture_frames;
    bool capture_all = false;
};

// FX-MIRROR: full-screen flip applied in the host present step (after the
// HUD): U reversed = mirrored left-right, V reversed = upside down, both =
// 180-degree rotation. The native layer publishes the effective flags once
// per frame from the cached effects.* settings gated by
// CMenuManager::m_bMenuActive (menus stay readable); backends only read here.
inline std::atomic<bool>& screen_flip_mirror_cell() {
    static std::atomic<bool> cell{false};
    return cell;
}

inline std::atomic<bool>& screen_flip_upside_down_cell() {
    static std::atomic<bool> cell{false};
    return cell;
}

inline void set_screen_flip(bool mirror, bool upside_down) {
    screen_flip_mirror_cell().store(mirror, std::memory_order_relaxed);
    screen_flip_upside_down_cell().store(upside_down, std::memory_order_relaxed);
}

inline bool screen_flip_mirror() { return screen_flip_mirror_cell().load(std::memory_order_relaxed); }

inline bool screen_flip_upside_down() { return screen_flip_upside_down_cell().load(std::memory_order_relaxed); }

// Present-quad UVs for the 4 flip combinations (GLES/Metal show()): normal is
// (0,0)-(1,1); mirror swaps U, upside-down swaps V. Pure logic, unit-tested.
struct ScreenFlipUv {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 1.0f;
    float v1 = 1.0f;
};

inline ScreenFlipUv screen_flip_uv(bool mirror, bool upside_down) {
    return {mirror ? 1.0f : 0.0f, upside_down ? 1.0f : 0.0f, mirror ? 0.0f : 1.0f,
            upside_down ? 0.0f : 1.0f};
}

// Present-blit destination rect for the 4 flip combinations (Vulkan
// present_to_swapchain): vkCmdBlitImage flips by swapping dst x/y. Pure
// logic, unit-tested.
struct ScreenFlipRect {
    int32_t x0 = 0;
    int32_t y0 = 0;
    int32_t x1 = 0;
    int32_t y1 = 0;
};

inline ScreenFlipRect screen_flip_dst_rect(bool mirror, bool upside_down, int32_t vx, int32_t vy, uint32_t vw,
                                           uint32_t vh) {
    ScreenFlipRect r{vx, vy, static_cast<int32_t>(vx + vw), static_cast<int32_t>(vy + vh)};
    if (mirror) {
        std::swap(r.x0, r.x1);
    }
    if (upside_down) {
        std::swap(r.y0, r.y1);
    }
    return r;
}

// Android overlay (GameActivity polls through android_jni.cpp): presented
// frames per second and the active backend's label. Every backend calls
// note_present_frame() once per presented frame from its presenting thread.
inline std::atomic<float>& present_fps_cell() {
    static std::atomic<float> v{0.0f};
    return v;
}

inline std::atomic<const char*>& renderer_label_cell() {
    static std::atomic<const char*> v{""};
    return v;
}

inline void set_renderer_label(const char* label) { renderer_label_cell().store(label, std::memory_order_relaxed); }

inline void note_present_frame() {
    static std::chrono::steady_clock::time_point since{};
    static int frames = 0;
    const auto now = std::chrono::steady_clock::now();
    if (frames == 0) {
        since = now;
    }
    ++frames;
    const double secs = std::chrono::duration<double>(now - since).count();
    if (secs >= 0.5) {
        present_fps_cell().store(static_cast<float>((frames - 1) / secs), std::memory_order_relaxed);
        frames = 1;
        since = now;
    }
}

std::string compile_msl(const std::string& source);

class Renderer {
public:
    virtual ~Renderer() = default;

    static std::unique_ptr<Renderer> create_metal(const PresentOptions& options);
    // The platform's renderer: Metal on macOS (renderer_metal.mm); on Android
    // the Vulkan backend chosen in docs/android-renderer.md (renderer_android.cpp).
    static std::unique_ptr<Renderer> create_platform(const PresentOptions& options);

    virtual void set_layer(void* metal_layer) = 0;
    virtual GpuTexture* create_texture(const TextureInfo& info) = 0;
    virtual void destroy_texture(GpuTexture* texture) = 0;
    virtual const TextureInfo& texture_info(const GpuTexture* texture) const = 0;
    virtual void upload(GpuTexture* texture, uint32_t face, uint32_t level, const void* data, uint32_t pitch) = 0;
    virtual GpuBuffer* create_buffer(uint32_t size) = 0;
    virtual void destroy_buffer(GpuBuffer* buffer) = 0;
    virtual void update_buffer(GpuBuffer* buffer, const uint8_t* contents, uint32_t begin, uint32_t end,
                               BufferWrite write) = 0;
    virtual BufferStats buffer_stats() const = 0;
    virtual void set_targets(RenderTarget color, GpuTexture* depth) = 0;
    virtual void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color, float z,
                       uint32_t stencil) = 0;
    virtual void draw(const DrawCall& call) = 0;
    virtual bool draw_light_pools(const LightPoolPass& pass) = 0;
    virtual void stretch(RenderTarget src, const Rect& src_rect, RenderTarget dst, const Rect& dst_rect, bool linear) = 0;
    virtual void generate_mipmaps(GpuTexture* texture) = 0;
    virtual bool read_back(RenderTarget src, void* out, uint32_t pitch) = 0;
    // World -> backbuffer upscale at a HUD split (d3d9.cpp). Default no-op so
    // backends without the pass (Metal) stay untouched. Returns false when the
    // filter is unavailable (caller keeps the un-upscaled target). `sharpness`
    // is the FSR1 RCAS coefficient 2^-stops (Config::sharp_coeff()), not stops.
    virtual bool upscale(GpuTexture* src, GpuTexture* dst, UpscaleFilter filter, float sharpness, bool fxaa) {
        (void)src;
        (void)dst;
        (void)filter;
        (void)sharpness;
        (void)fxaa;
        return false;
    }
    // Snapdragon GSR 2 temporal upscale (2-pass fragment variant): convert at
    // render resolution (depth + zero velocity -> camera motion + depth clip)
    // then upscale into `dst` (display resolution) with history. All pointers
    // stay valid for the call only; plain data so both backends share it.
    // Default no-op: the d3d9 hook falls back to spatial SGSR1 with a log line.
    // Temporal upscaler the frame asks for. ArmAsr is Vulkan-only; a backend
    // that cannot run it upscales with Sgsr2 instead (logged once).
    enum class TemporalAlgo : uint8_t { Sgsr2, ArmAsr };
    struct TemporalFrame {
        TemporalAlgo algo = TemporalAlgo::Sgsr2;
        GpuTexture* color = nullptr;  // render-res world color (bgra8 RT)
        GpuTexture* depth = nullptr;  // render-res world depth
        GpuTexture* dst = nullptr;    // display-res backbuffer (upscaled output)
        uint32_t render_w = 0;
        uint32_t render_h = 0;
        uint32_t display_w = 0;
        uint32_t display_h = 0;
        float jitter_x = 0.0f;  // render pixels, [-0.5, 0.5] (SGSR2 jitterOffset)
        float jitter_y = 0.0f;
        float clip_to_prev[16] = {};  // inv(currVP) * prevVP, un-jittered (row-map; see temporal.hpp)
        float fov_h_tan = 1.0f;        // tan(horizontal FOV / 2)
        float near_z = 0.1f;
        float far_z = 1000.0f;     // Arm ASR depth linearisation
        float frame_ms = 16.7f;    // Arm ASR lock/exposure decay
        float sharpness = 0.0f;    // Arm ASR RCAS, 0 = off
        float min_lerp = 0.1f;
        uint32_t same_camera = 0;
        uint32_t reset = 1;  // drop history (mode/size/cut/menu/device change)
    };
    virtual bool upscale_temporal(const TemporalFrame& f) {
        (void)f;
        return false;
    }
    virtual void present(GpuTexture* backbuffer) = 0;
    virtual void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) = 0;
    virtual uint64_t frame() const = 0;
    virtual uint64_t image_frame() const = 0;
};

}
