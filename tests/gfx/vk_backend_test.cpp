// Offscreen Vulkan backend test: deterministic DrawCall sequence on the real
// device (RADV on Linux), pixel-exact checks for transfers/clears/blits and
// determinism + cross-tier identity for draws. Validation layers on, zero
// errors asserted. Skips (77) when no Vulkan device exists.
//
// Env (set by tests/gfx/vk_backend.cmake): MA_VK_OFFSCREEN=320x180,
// MA_SHADER_CACHE=<tmp>, MA_VK_VALIDATION=1.
#include "check.hpp"

#include "gfx/bc_decode.hpp"
#include "gfx/ff.hpp"
#include "gfx/vk/renderer_vulkan.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace ma::gfx;

namespace {

uint64_t fnv(const void* data, size_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

struct Fixture {
    FixedFunctionState state{};
    VertexUniforms vs{};
    FragmentUniforms fs{};
    Fixture() {
        reset_state(state);
        build_uniforms(state, vs, fs);
    }
    PipelineKey key(VertexLayout layout, std::array<uint16_t, kMaxStreams> strides,
                    std::array<TextureKind, kMaxStages> textures) {
        return build_pipeline_key(state, layout, strides, textures, true, true);
    }
};

VertexLayout pos_color_layout() {
    VertexLayout l{};
    l.elements[0] = {0, d3d::decltype_::float3, d3d::declusage::position, 0, 0, 0};
    l.elements[1] = {0, d3d::decltype_::d3dcolor, d3d::declusage::color, 0, 12, 0};
    l.count = 2;
    return l;
}

DrawCall fullscreen_draw(const PipelineKey& key, const VertexUniforms& vs, const FragmentUniforms& fs,
                         const void* verts, size_t vert_bytes, uint32_t count) {
    DrawCall c{};
    c.key = key;
    c.vs = vs;
    c.fs = fs;
    c.streams[0] = {static_cast<const uint8_t*>(verts), static_cast<uint32_t>(vert_bytes), nullptr, 0};
    c.primitive = d3d::prim::trianglelist;
    c.vertex_count = count;
    c.viewport = {0, 0, 128, 128, 0, 1};
    return c;
}

struct PCVertex {
    float x, y, z;
    uint32_t color;  // D3DCOLOR: 4 bytes, exercises the native BGRA vertex format
};

// Full sequence on one renderer; returns the presented snapshot hash.
uint64_t run_sequence(Renderer* r, bool& saw_draw_pixels) {
    // --- textures: BGRA roundtrip (byte-exact) ---
    TextureInfo ti;
    ti.width = ti.height = 64;
    GpuTexture* tex = r->create_texture(ti);
    CHECK(tex);
    std::vector<uint8_t> pattern(64 * 64 * 4);
    for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
            pattern[(y * 64 + x) * 4 + 0] = static_cast<uint8_t>(x * 4);
            pattern[(y * 64 + x) * 4 + 1] = static_cast<uint8_t>(y * 4);
            pattern[(y * 64 + x) * 4 + 2] = static_cast<uint8_t>((x + y) * 2);
            pattern[(y * 64 + x) * 4 + 3] = 0xAB;
        }
    }
    r->upload(tex, 0, 0, pattern.data(), 64 * 4);
    std::vector<uint8_t> back(64 * 64 * 4, 0);
    RenderTarget rt{tex, 0, 0};
    CHECK(r->read_back(rt, back.data(), 64 * 4));
    CHECK(back == pattern);

    // --- BC1 CPU-decode path matches decode_bc ---
    TextureInfo bci;
    bci.width = bci.height = 8;
    bci.format = GpuFormat::bc1;
    GpuTexture* bct = r->create_texture(bci);
    CHECK(bct);
    std::vector<uint8_t> blocks(2 * 2 * 8, 0x11);  // 2x2 blocks of DXT1
    r->upload(bct, 0, 0, blocks.data(), 16);
    std::vector<uint8_t> bcback(8 * 8 * 4, 0);
    CHECK(r->read_back(RenderTarget{bct, 0, 0}, bcback.data(), 8 * 4));
    std::vector<uint8_t> bcref(8 * 8 * 4, 0);
    decode_bc(GpuFormat::bc1, blocks.data(), 16, 8, 8, bcref.data());
    CHECK(bcback == bcref);
    r->destroy_texture(bct);

    // --- render target + depth, full clear (tile-friendly CLEAR path) ---
    TextureInfo rti;
    rti.width = rti.height = 128;
    rti.render_target = true;
    GpuTexture* color = r->create_texture(rti);
    TextureInfo dti;
    dti.width = dti.height = 128;
    dti.format = GpuFormat::depth;
    GpuTexture* depth = r->create_texture(dti);
    CHECK(color && depth);
    r->set_targets(RenderTarget{color, 0, 0}, depth);
    Viewport vp{0, 0, 128, 128, 0, 1};
    r->clear(d3d::clear::target | d3d::clear::zbuffer | d3d::clear::stencil, {}, vp, 0xFFFF0000u, 1.0f, 0);
    std::vector<uint8_t> cleared(128 * 128 * 4, 0);
    CHECK(r->read_back(RenderTarget{color, 0, 0}, cleared.data(), 128 * 4));
    for (size_t i = 0; i < cleared.size(); i += 4) {
        if (!(cleared[i] == 0 && cleared[i + 1] == 0 && cleared[i + 2] == 255 && cleared[i + 3] == 255)) {
            CHECK(false);
            break;
        }
    }

    // --- draws: fullscreen triangle, untextured + textured + scissor ---
    Fixture fx;
    std::array<uint16_t, kMaxStreams> strides{};
    strides[0] = 16;
    std::array<TextureKind, kMaxStages> notex{};
    PipelineKey key = fx.key(pos_color_layout(), strides, notex);
    // pos(float3) + d3dcolor, exercises the native BGRA vertex format.
    const PCVertex tri[3] = {{-1, -1, 0.5f, 0xFFFFFFFFu}, {3, -1, 0.5f, 0xFFFFFFFFu}, {-1, 3, 0.5f, 0xFFFFFFFFu}};
    DrawCall c = fullscreen_draw(key, fx.vs, fx.fs, tri, sizeof tri, 3);
    r->draw(c);
    // Textured (sampler path), indexed UP data, partial clear on top.
    std::array<TextureKind, kMaxStages> texkind{};
    texkind[0] = TextureKind::tex2d;
    PipelineKey tkey = fx.key(pos_color_layout(), strides, texkind);
    tkey.shader.stages[0].texture = static_cast<uint8_t>(TextureKind::tex2d);
    tkey.shader.stage_count = 1;
    DrawCall tc = fullscreen_draw(tkey, fx.vs, fx.fs, tri, sizeof tri, 3);
    tc.textures[0] = tex;
    const uint16_t idx[3] = {0, 1, 2};
    tc.indices = reinterpret_cast<const uint8_t*>(idx);
    tc.index_count = 3;
    tc.index32 = false;
    tc.vertex_count = 0;
    r->draw(tc);
    // Scissored clear + fan draw.
    Rect sc{96, 96, 128, 128};
    std::array<Rect, 1> rects{sc};
    r->clear(d3d::clear::target, rects, vp, 0xFF00FF00u, 1.0f, 0);
    const PCVertex fan[4] = {{-1, -1, 0.5f, 0xFFFFFFFFu},
                             {1, -1, 0.5f, 0xFFFFFFFFu},
                             {1, 1, 0.5f, 0xFFFFFFFFu},
                             {-1, 1, 0.5f, 0xFFFFFFFFu}};
    DrawCall fc = fullscreen_draw(tkey, fx.vs, fx.fs, fan, sizeof fan, 4);
    fc.textures[0] = tex;
    fc.primitive = d3d::prim::trianglefan;
    fc.vertex_count = 4;
    fc.scissor_enable = true;
    fc.scissor = {0, 0, 64, 64};
    r->draw(fc);
    // Game-buffer vertex/index sources + base vertex.
    GpuBuffer* vb = r->create_buffer(1024);
    GpuBuffer* ib = r->create_buffer(64);
    CHECK(vb && ib);
    // Discard takes full-size contents (d3d9 passes shadow storage); the
    // dirty range selects what the draw reads.
    std::vector<uint8_t> vbc(1024, 0);
    std::memcpy(vbc.data(), tri, sizeof tri);
    r->update_buffer(vb, vbc.data(), 0, sizeof tri, BufferWrite::discard);
    const uint16_t idx2[3] = {1, 2, 3};
    std::vector<uint8_t> ibc(64, 0);
    std::memcpy(ibc.data(), idx2, sizeof idx2);
    r->update_buffer(ib, ibc.data(), 0, sizeof idx2, BufferWrite::discard);
    DrawCall bc = fullscreen_draw(tkey, fx.vs, fx.fs, tri, sizeof tri, 3);
    bc.streams[0] = {nullptr, 0, vb, 0};
    bc.textures[0] = tex;
    bc.index_buffer = ib;
    bc.index_offset = 0;
    bc.index_count = 3;
    bc.base_vertex = 0;
    r->draw(bc);
    BufferStats st = r->buffer_stats();
    CHECK(st.buffers == 2 && st.renames == 2);
    r->destroy_buffer(vb);
    r->destroy_buffer(ib);
    // Mipmaps of a uniform texture stay uniform.
    TextureInfo mti;
    mti.width = mti.height = 64;
    mti.levels = 4;
    GpuTexture* mip = r->create_texture(mti);
    std::vector<uint8_t> solid(64 * 64 * 4, 0x7F);
    r->upload(mip, 0, 0, solid.data(), 64 * 4);
    r->generate_mipmaps(mip);
    std::vector<uint8_t> l1(32 * 32 * 4, 0);
    CHECK(r->read_back(RenderTarget{mip, 0, 1}, l1.data(), 32 * 4));
    CHECK(l1 == std::vector<uint8_t>(32 * 32 * 4, 0x7F));
    // Stretch 2x nearest is pixel doubling. D3D StretchRect on one format is
    // a raw copy; here the blit converts BGRA->RGBA positionally (render
    // targets store RGBA8) and read_back swaps back to D3D order, so the
    // roundtrip is byte-identical to the raw pattern.
    GpuTexture* dst = r->create_texture(rti);
    Rect full{0, 0, 64, 64};
    Rect full2{0, 0, 128, 128};
    r->stretch(RenderTarget{tex, 0, 0}, full, RenderTarget{dst, 0, 0}, full2, false);
    std::vector<uint8_t> dbl(128 * 128 * 4, 0);
    CHECK(r->read_back(RenderTarget{dst, 0, 0}, dbl.data(), 128 * 4));
    bool dbl_ok = true;
    for (uint32_t y = 0; y < 128 && dbl_ok; ++y) {
        for (uint32_t x = 0; x < 128; ++x) {
            for (int k = 0; k < 4; ++k) {
                if (dbl[(y * 128 + x) * 4 + k] != pattern[((y / 2) * 64 + (x / 2)) * 4 + k]) {
                    dbl_ok = false;
                    break;
                }
            }
        }
    }
    CHECK(dbl_ok);
    r->destroy_texture(mip);
    r->destroy_texture(dst);
    // Light pools + upscale filter responses.
    LightPoolPass pool{};
    std::array<LightPoolVertex, 3> tri_pool{};
    for (auto& v : tri_pool) {
        v.position[0] = -1;
        v.position[1] = -1;
        v.light[3] = 1;
        v.vertical[0] = 1;
    }
    pool.vertices = tri_pool;
    pool.inverse_view_projection[0] = pool.inverse_view_projection[5] = pool.inverse_view_projection[10] =
        pool.inverse_view_projection[15] = 1;
    CHECK(r->draw_light_pools(pool));
    CHECK(r->upscale(color, color, UpscaleFilter::Bilinear, 0, false));
    CHECK(!r->upscale(color, color, UpscaleFilter::Fsr1, 0, false));
    // Present + snapshot.
    r->present(color);
    CHECK(r->frame() == 1);
    std::vector<uint8_t> snap;
    uint32_t w = 0;
    uint32_t h = 0;
    CHECK(vk_test_snapshot(r, snap, w, h));
    CHECK(w == 320 && h == 180 && snap.size() == 320u * 180 * 4);
    // The draws painted something other than the clear color over most of
    // the (scaled) target.
    size_t other = 0;
    for (size_t i = 0; i < snap.size(); i += 4) {
        if (!(snap[i] == 0 && snap[i + 1] == 0 && snap[i + 2] == 255)) {
            ++other;
        }
    }
    saw_draw_pixels = other > snap.size() / 4 / 2;
    CHECK(saw_draw_pixels);
    r->destroy_texture(tex);
    r->destroy_texture(color);
    r->destroy_texture(depth);
    return fnv(snap.data(), snap.size());
}

}  // namespace

int main() {
    std::string cache = (std::filesystem::temp_directory_path() / "vk_backend_test_cache").string();
    setenv("MA_SHADER_CACHE", cache.c_str(), 1);
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);
    PresentOptions options;
    auto run = [&](const char* tier) -> uint64_t {
        if (tier) {
            setenv("MA_VK_FORCE_TIER", tier, 1);
        } else {
            unsetenv("MA_VK_FORCE_TIER");
        }
        auto r = create_vulkan(options);
        if (!r) {
            return 0;  // no device: caller skips
        }
        bool saw = false;
        uint64_t h = run_sequence(r.get(), saw);
        int errors = vk_test_validation_errors(r.get());
        if (errors != 0) {
            std::fprintf(stderr, "tier %s: %d validation errors\n", tier ? tier : "default", errors);
        }
        CHECK(errors == 0);
        CHECK(saw);
        return h;
    };
    uint64_t modern = run(nullptr);
    if (modern == 0) {
        std::printf("vk_backend_test: SKIP (no Vulkan device)\n");
        return ma::test::kSkip;
    }
    uint64_t legacy = run("legacy");
    CHECK(legacy != 0);
    if (modern != legacy) {
        std::fprintf(stderr, "tier mismatch: modern=%016llx legacy=%016llx\n",
                     static_cast<unsigned long long>(modern), static_cast<unsigned long long>(legacy));
    }
    CHECK(modern == legacy);  // same device, same shaders: identical pixels
    // Caches persisted under MA_SHADER_CACHE.
    bool spv_found = false;
    bool pcache_found = false;
    for (const auto& e : std::filesystem::directory_iterator(cache, ec)) {
        std::string p = e.path().string();
        if (p.size() > 4 && p.substr(p.size() - 4) == ".spv") {
            spv_found = true;
        }
        if (p.find("vk_pcache_") != std::string::npos) {
            pcache_found = true;
        }
    }
    CHECK(spv_found);
    CHECK(pcache_found);
    return ma::test::finish("vk_backend_test");
}
