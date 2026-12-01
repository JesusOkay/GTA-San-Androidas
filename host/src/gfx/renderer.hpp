#pragma once

#include "ff.hpp"
#include "formats.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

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

std::string compile_msl(const std::string& source);

class Renderer {
public:
    virtual ~Renderer() = default;

    static std::unique_ptr<Renderer> create_metal(const PresentOptions& options);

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
    virtual void present(GpuTexture* backbuffer) = 0;
    virtual void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) = 0;
    virtual uint64_t frame() const = 0;
    virtual uint64_t image_frame() const = 0;
};

}
