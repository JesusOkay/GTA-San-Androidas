// Menu-like Vulkan regression test: pretransformed textured quad into a
// 20:9 render target (vivo V2244 aspect), D3D -0.5 pixel-center positions,
// nearest filtering. Asserts byte-exact read_back (D3D order) and snapshot
// (raw RGBA8 storage, R/B swapped) plus zero validation errors on the legacy
// tier (phone path, pool descriptors). Modern tier checks pixels only.
//
// Env (set by tests/gfx/vk_menu.cmake): MA_VK_OFFSCREEN=480x216,
// MA_VK_VALIDATION=1, MA_SHADER_CACHE=<tmp>.
#include "check.hpp"

#include "gfx/ff.hpp"
#include "gfx/vk/renderer_vulkan.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace ma::gfx;

namespace {

constexpr uint32_t kW = 480;  // 20:9, vivo V2244 aspect (2400x1080 scaled)
constexpr uint32_t kH = 216;

void fill_pattern(std::vector<uint8_t>& px) {
    px.resize(static_cast<size_t>(kW) * kH * 4);
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            uint8_t* p = px.data() + (static_cast<size_t>(y) * kW + x) * 4;
            p[0] = static_cast<uint8_t>(x * 255 / (kW - 1));             // B = x ramp
            p[1] = static_cast<uint8_t>(y * 255 / (kH - 1));             // G = y ramp
            p[2] = static_cast<uint8_t>((x + y) * 255 / (kW + kH - 2));  // R = diag
            p[3] = 255;
        }
    }
}

// XYZRHW + diffuse + tex1, stride 28 (game 2D vertex).
struct V2d {
    float x, y, z, w;
    uint32_t color;
    float u, v;
};

std::vector<V2d> fullscreen_quad() {
    float W = static_cast<float>(kW), H = static_cast<float>(kH);
    // D3D9 pixel centers: integer positions hit texel edges (fp knife-edge
    // noise); the game biases 2D quads by -0.5, so the test does the same.
    float x0 = -0.5f, y0 = -0.5f, x1 = W - 0.5f, y1 = H - 0.5f;
    return {
        {x0, y0, 0.5f, 1, 0xFFFFFFFFu, 0, 0},
        {x1, y0, 0.5f, 1, 0xFFFFFFFFu, 1, 0},
        {x1, y1, 0.5f, 1, 0xFFFFFFFFu, 1, 1},
        {x0, y0, 0.5f, 1, 0xFFFFFFFFu, 0, 0},
        {x1, y1, 0.5f, 1, 0xFFFFFFFFu, 1, 1},
        {x0, y1, 0.5f, 1, 0xFFFFFFFFu, 0, 1},
    };
}

// Runs the menu sequence on a fresh renderer; returns false when no device.
// On success checks pixels and (when strict) zero validation errors.
bool run_tier(const char* tier, bool strict) {
    if (tier) {
        setenv("MA_VK_FORCE_TIER", tier, 1);
    } else {
        unsetenv("MA_VK_FORCE_TIER");
    }
    PresentOptions options;
    auto r = create_vulkan(options);
    if (!r) {
        return false;
    }

    std::vector<uint8_t> pattern;
    fill_pattern(pattern);

    TextureInfo ti;
    ti.width = kW;
    ti.height = kH;
    TextureInfo rti = ti;
    rti.render_target = true;

    GpuTexture* tex = r->create_texture(ti);
    CHECK(tex);
    if (!tex) {
        return true;
    }
    r->upload(tex, 0, 0, pattern.data(), kW * 4);
    GpuTexture* color = r->create_texture(rti);
    CHECK(color);
    if (!color) {
        r->destroy_texture(tex);
        return true;
    }

    FixedFunctionState st{};
    reset_state(st);
    st.viewport = {0, 0, kW, kH, 0.0f, 1.0f};
    VertexUniforms vs{};
    FragmentUniforms fs{};
    build_uniforms(st, vs, fs);
    uint32_t fvf = d3d::fvf::xyzrhw | d3d::fvf::diffuse | (1u << d3d::fvf::texcount_shift);
    VertexLayout layout = layout_from_fvf(fvf);
    std::array<uint16_t, kMaxStreams> strides{};
    strides[0] = 28;
    std::array<TextureKind, kMaxStages> kinds{};
    kinds[0] = TextureKind::tex2d;
    PipelineKey key = build_pipeline_key(st, layout, strides, kinds, true, true);
    CHECK(key.shader.pretransformed == 1);

    r->set_targets(RenderTarget{color, 0, 0}, nullptr);
    Viewport vp{0, 0, kW, kH, 0, 1};
    r->clear(d3d::clear::target, {}, vp, 0xFF000000u, 1.0f, 0);

    std::vector<V2d> verts = fullscreen_quad();
    DrawCall c{};
    c.key = key;
    c.vs = vs;
    c.fs = fs;
    c.streams[0] = {reinterpret_cast<const uint8_t*>(verts.data()),
                    static_cast<uint32_t>(verts.size() * sizeof(V2d)), nullptr, 0};
    c.primitive = d3d::prim::trianglelist;
    c.vertex_count = static_cast<uint32_t>(verts.size());
    c.textures[0] = tex;
    SamplerDesc sm{};
    sm.address_u = sm.address_v = sm.address_w = 1;
    sm.mag = sm.min = 1;  // nearest
    sm.mip = 0;
    c.samplers[0] = sm;
    c.viewport = vp;
    c.depth_stencil.depth_test = 0;
    c.depth_stencil.depth_write = 0;
    c.cull = 3;  // D3D CCW default: keeps CW front faces (frontFace=CW)
    r->draw(c);

    // read_back unwraps the RT RGBA8 storage to D3D BGRA order: exact.
    std::vector<uint8_t> rb(static_cast<size_t>(kW) * kH * 4, 0xAB);
    CHECK(r->read_back(RenderTarget{color, 0, 0}, rb.data(), kW * 4));
    CHECK(rb == pattern);

    r->present(color);
    std::vector<uint8_t> snap;
    uint32_t sw = 0, sh = 0;
    CHECK(vk_test_snapshot(r.get(), snap, sw, sh));
    CHECK(sw == kW && sh == kH && snap.size() == pattern.size());
    if (snap.size() == pattern.size()) {
        // Snapshot copies raw RT storage (RGBA8, no unwrap): R/B swapped.
        size_t swapped_diffs = 0;
        for (size_t i = 0; i < snap.size(); i += 4) {
            if (snap[i] != pattern[i + 2] || snap[i + 1] != pattern[i + 1] || snap[i + 2] != pattern[i]) {
                ++swapped_diffs;
            }
        }
        CHECK(swapped_diffs == 0);
        size_t nonzero = 0;
        for (size_t i = 0; i < snap.size(); i += 4) {
            if (snap[i] != 0 || snap[i + 1] != 0 || snap[i + 2] != 0) {
                ++nonzero;
            }
        }
        CHECK(nonzero > snap.size() / 4 / 2);
    }

    int errors = vk_test_validation_errors(r.get());
    if (strict) {
        if (errors != 0) {
            std::fprintf(stderr, "vk_menu tier %s: %d validation errors\n", tier ? tier : "default", errors);
        }
        CHECK(errors == 0);
    } else if (errors != 0) {
        std::fprintf(stderr, "vk_menu tier %s: %d validation errors (pixels-only)\n", tier ? tier : "default",
                     errors);
    }

    r->destroy_texture(tex);
    r->destroy_texture(color);
    return true;
}

}  // namespace

int main() {
    std::string cache = (std::filesystem::temp_directory_path() / "vk_menu_test_cache").string();
    setenv("MA_SHADER_CACHE", cache.c_str(), 1);
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);

    if (!run_tier(nullptr, false)) {
        std::printf("vk_menu_test: SKIP (no Vulkan device)\n");
        return ma::test::kSkip;
    }
    CHECK(run_tier("legacy", true));
    return ma::test::finish("vk_menu_test");
}
