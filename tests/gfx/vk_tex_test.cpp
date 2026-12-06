// VK-TEX regression test: texture -> draw association.
//
// Symptoms on device (vivo V2244): world/HUD draws sample the WRONG texture
// (foliage cards opaque, HUD sprites show other images, radar black) on the
// legacy tier (Qualcomm driver, push descriptors), while Turnip (modern tier:
// dynamic rendering + EDS1 + push) renders the world with NO textures.
// Loading screens (present_image, no game shaders) are correct on both.
//
// Covers the suspects differently from vk_backend/vk_menu/vk_ring (which only
// ever sample ONE texture per frame):
//   1. two consecutive fullscreen draws with DIFFERENT textures, same
//      pipeline (stale/off-by-one descriptor would show the first texture
//      after the second draw);
//   2. side-by-side draws with scissor in one frame (per-draw binding);
//   3. LockRect-style full re-upload of a texture between frames;
//   4. BC1 upload + sampling (CPU-decode path) and bgra8 + alpha-test discard
//      (foliage-like cutout; a missing discard paints opaque cards);
//   5. strict fullscreen triangle-fan draw (fans expand to indexed triangles;
//      the pipeline must use LIST topology for them).
// Runs on the default tier (modern on capable Linux GPUs) and forced legacy,
// like vk_ring_test.cpp. Skips (77) without a Vulkan device.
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

// XYZRHW + diffuse + tex1, stride 28 (game 2D vertex, vk_menu_test).
struct V2d {
    float x, y, z, w;
    uint32_t color;
    float u, v;
};

V2d V(float x, float y, float u, float v) { return {x, y, 0.5f, 1, 0xFFFFFFFFu, u, v}; }

struct Ctx {
    Renderer* r = nullptr;
    PipelineKey key{};       // textured, no alpha test
    PipelineKey alpha_key{};  // textured + alpha discard (greater, ref 128)
    VertexUniforms vs{};
    FragmentUniforms fs{};
    FragmentUniforms alpha_fs{};
    GpuTexture* tex_a = nullptr;
    GpuTexture* tex_b = nullptr;
    GpuTexture* color = nullptr;
    std::vector<uint8_t> pat_a;  // 64x64 D3D-order pattern
    std::vector<uint8_t> pat_b;
};

constexpr uint32_t kW = 128;
constexpr uint32_t kH = 128;

void make_patterns(Ctx& cx) {
    cx.pat_a.resize(64 * 64 * 4);
    cx.pat_b.resize(64 * 64 * 4);
    for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
            cx.pat_a[(y * 64 + x) * 4 + 0] = 0;
            cx.pat_a[(y * 64 + x) * 4 + 1] = 0;
            cx.pat_a[(y * 64 + x) * 4 + 2] = static_cast<uint8_t>((x + y) & 0xff);  // R ramp
            cx.pat_a[(y * 64 + x) * 4 + 3] = 255;
            cx.pat_b[(y * 64 + x) * 4 + 0] = 0;
            cx.pat_b[(y * 64 + x) * 4 + 1] = static_cast<uint8_t>((x * 3 + y) & 0xff);  // G ramp
            cx.pat_b[(y * 64 + x) * 4 + 2] = 0;
            cx.pat_b[(y * 64 + x) * 4 + 3] = 255;
        }
    }
}

// Nearest-doubled reference: 64x64 pattern scaled 2x into 128x128.
std::vector<uint8_t> doubled(const std::vector<uint8_t>& p) {
    std::vector<uint8_t> out(kW * kH * 4);
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            for (int k = 0; k < 4; ++k) {
                out[(y * kW + x) * 4 + k] = p[((y / 2) * 64 + (x / 2)) * 4 + k];
            }
        }
    }
    return out;
}

bool setup(Ctx& cx, Renderer* r) {
    cx.r = r;
    make_patterns(cx);
    TextureInfo ti;
    ti.width = ti.height = 64;
    cx.tex_a = r->create_texture(ti);
    cx.tex_b = r->create_texture(ti);
    if (!cx.tex_a || !cx.tex_b) {
        return false;
    }
    r->upload(cx.tex_a, 0, 0, cx.pat_a.data(), 64 * 4);
    r->upload(cx.tex_b, 0, 0, cx.pat_b.data(), 64 * 4);
    TextureInfo rti;
    rti.width = kW;
    rti.height = kH;
    rti.render_target = true;
    cx.color = r->create_texture(rti);
    if (!cx.color) {
        return false;
    }
    FixedFunctionState st{};
    reset_state(st);
    st.viewport = {0, 0, kW, kH, 0.0f, 1.0f};
    build_uniforms(st, cx.vs, cx.fs);
    uint32_t fvf = d3d::fvf::xyzrhw | d3d::fvf::diffuse | (1u << d3d::fvf::texcount_shift);
    VertexLayout layout = layout_from_fvf(fvf);
    std::array<uint16_t, kMaxStreams> strides{};
    strides[0] = 28;
    std::array<TextureKind, kMaxStages> kinds{};
    kinds[0] = TextureKind::tex2d;
    cx.key = build_pipeline_key(st, layout, strides, kinds, true, true);
    // Alpha-test variant: discard texels with alpha <= 128 (foliage cutout).
    FixedFunctionState ast = st;
    ast.rs[d3d::rs::alphatestenable] = 1;
    ast.rs[d3d::rs::alphafunc] = d3d::cmp::greater;
    ast.rs[d3d::rs::alpharef] = 128;
    cx.alpha_key = build_pipeline_key(ast, layout, strides, kinds, true, true);
    build_uniforms(ast, cx.vs, cx.alpha_fs);
    return cx.key.shader.pretransformed == 1 && cx.alpha_key.shader.alpha_func == d3d::cmp::greater;
}

DrawCall base_call(Ctx& cx, const PipelineKey& key, const FragmentUniforms& fs, GpuTexture* tex) {
    DrawCall c{};
    c.key = key;
    c.vs = cx.vs;
    c.fs = fs;
    c.textures[0] = tex;
    SamplerDesc sm{};
    sm.address_u = sm.address_v = sm.address_w = 1;
    sm.mag = sm.min = 1;  // nearest, like vk_menu_test
    c.samplers[0] = sm;
    c.primitive = d3d::prim::trianglelist;
    c.viewport = {0, 0, kW, kH, 0, 1};
    c.cull = 3;
    return c;
}

std::vector<V2d> fullscreen_quad() {
    const float x0 = -0.5f, y0 = -0.5f, x1 = 127.5f, y1 = 127.5f;
    return {V(x0, y0, 0, 0), V(x1, y0, 1, 0), V(x1, y1, 1, 1),
            V(x0, y0, 0, 0), V(x1, y1, 1, 1), V(x0, y1, 0, 1)};
}

void draw_full(Ctx& cx, const PipelineKey& key, const FragmentUniforms& fs, GpuTexture* tex) {
    std::vector<V2d> q = fullscreen_quad();
    DrawCall c = base_call(cx, key, fs, tex);
    c.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()), static_cast<uint32_t>(q.size() * sizeof(V2d)),
                    nullptr, 0};
    c.vertex_count = static_cast<uint32_t>(q.size());
    // Keep the quad alive until draw() consumed it (draw is synchronous into
    // the current command buffer; UP data is copied to the ring in draw()).
    cx.r->draw(c);
}

std::vector<uint8_t> read_rt(Ctx& cx) {
    std::vector<uint8_t> out(kW * kH * 4, 0xAB);
    if (!cx.r->read_back(RenderTarget{cx.color, 0, 0}, out.data(), kW * 4)) {
        out.clear();
    }
    return out;
}

void clear_rt(Ctx& cx, uint32_t color = 0xFF000000u) {
    Viewport vp{0, 0, kW, kH, 0, 1};
    cx.r->set_targets(RenderTarget{cx.color, 0, 0}, nullptr);
    cx.r->clear(d3d::clear::target, {}, vp, color, 1.0f, 0);
}

void run_scenarios(Ctx& cx, const char* tier) {
    const std::vector<uint8_t> ref_a = doubled(cx.pat_a);
    const std::vector<uint8_t> ref_b = doubled(cx.pat_b);

    // 1. Consecutive draws, same pipeline, different textures: the second
    // draw must sample its own texture (stale descriptor => first pattern).
    {
        clear_rt(cx);
        draw_full(cx, cx.key, cx.fs, cx.tex_a);
        draw_full(cx, cx.key, cx.fs, cx.tex_b);
        CHECK(read_rt(cx) == ref_b);
        clear_rt(cx);
        draw_full(cx, cx.key, cx.fs, cx.tex_b);
        draw_full(cx, cx.key, cx.fs, cx.tex_a);
        CHECK(read_rt(cx) == ref_a);
    }
    // 1b. Same across a submit boundary (game frames present between draws).
    {
        clear_rt(cx);
        draw_full(cx, cx.key, cx.fs, cx.tex_a);
        cx.r->present(cx.color);
        draw_full(cx, cx.key, cx.fs, cx.tex_b);
        CHECK(read_rt(cx) == ref_b);
    }
    // 2. Side-by-side in one frame via scissor: left=A, right=B.
    {
        clear_rt(cx);
        std::vector<V2d> q = fullscreen_quad();
        DrawCall l = base_call(cx, cx.key, cx.fs, cx.tex_a);
        l.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()),
                        static_cast<uint32_t>(q.size() * sizeof(V2d)), nullptr, 0};
        l.vertex_count = static_cast<uint32_t>(q.size());
        l.scissor_enable = true;
        l.scissor = {0, 0, 64, 128};
        cx.r->draw(l);
        DrawCall rr = base_call(cx, cx.key, cx.fs, cx.tex_b);
        rr.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()),
                         static_cast<uint32_t>(q.size() * sizeof(V2d)), nullptr, 0};
        rr.vertex_count = static_cast<uint32_t>(q.size());
        rr.scissor_enable = true;
        rr.scissor = {64, 0, 128, 128};
        cx.r->draw(rr);
        std::vector<uint8_t> px = read_rt(cx);
        bool ok = px.size() == ref_a.size();
        for (uint32_t y = 0; ok && y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                const uint8_t* want = (x < 64 ? ref_a : ref_b).data() + (y * kW + x) * 4;
                const uint8_t* got = px.data() + (y * kW + x) * 4;
                for (int k = 0; k < 4; ++k) {
                    if (got[k] != want[k]) {
                        ok = false;
                        break;
                    }
                }
            }
        }
        if (!ok) {
            std::fprintf(stderr, "vk_tex tier %s: scissor halves mismatch\n", tier ? tier : "default");
        }
        CHECK(ok);
    }
    // 3. LockRect-style full re-upload between frames (same texture object).
    {
        std::vector<uint8_t> alt(64 * 64 * 4);
        for (uint32_t y = 0; y < 64; ++y) {
            for (uint32_t x = 0; x < 64; ++x) {
                alt[(y * 64 + x) * 4 + 0] = static_cast<uint8_t>(255 - x * 4);
                alt[(y * 64 + x) * 4 + 1] = static_cast<uint8_t>(y * 2);
                alt[(y * 64 + x) * 4 + 2] = 17;
                alt[(y * 64 + x) * 4 + 3] = 255;
            }
        }
        clear_rt(cx);
        draw_full(cx, cx.key, cx.fs, cx.tex_a);
        CHECK(read_rt(cx) == ref_a);
        cx.r->upload(cx.tex_a, 0, 0, alt.data(), 64 * 4);
        clear_rt(cx);
        draw_full(cx, cx.key, cx.fs, cx.tex_a);
        CHECK(read_rt(cx) == doubled(alt));
        // Restore for later scenarios.
        cx.r->upload(cx.tex_a, 0, 0, cx.pat_a.data(), 64 * 4);
    }
    // 4a. BC1 upload + sampling: all-white-opaque blocks must draw white
    // (black => zeroed/unsampled, red => draw skipped).
    {
        TextureInfo bci;
        bci.width = bci.height = 8;
        bci.format = GpuFormat::bc1;
        GpuTexture* bct = cx.r->create_texture(bci);
        CHECK(bct);
        if (bct) {
            std::vector<uint8_t> blocks(8 * 8, 0);  // 2x2 blocks, 8 bytes each
            for (int b = 0; b < 4; ++b) {
                blocks[b * 8 + 0] = 0xFF;  // c0 = white (RGB565)
                blocks[b * 8 + 1] = 0xFF;
                blocks[b * 8 + 2] = 0xFF;  // c1 = white
                blocks[b * 8 + 3] = 0xFF;
                // indices stay 0 => opaque white
            }
            cx.r->upload(bct, 0, 0, blocks.data(), 16);
            clear_rt(cx, 0xFFFF0000u);
            draw_full(cx, cx.key, cx.fs, bct);
            std::vector<uint8_t> px = read_rt(cx);
            bool white = !px.empty();
            for (size_t i = 0; white && i < px.size(); i += 4) {
                // D3D order: B,G,R,A; render-target storage is RGBA8 but the
                // game samples decoded RGBA white either way.
                white = px[i] == 255 && px[i + 1] == 255 && px[i + 2] == 255 && px[i + 3] == 255;
            }
            if (!white) {
                std::fprintf(stderr, "vk_tex tier %s: BC1 draw not white\n", tier ? tier : "default");
            }
            CHECK(white);
            cx.r->destroy_texture(bct);
        }
    }
    // 4b. Alpha-test discard (foliage-like): left half alpha 0 must keep the
    // red clear, right half opaque white must paint. Opaque green on the left
    // means the discard is missing (opaque cards); anything else is a wrong
    // texture/sample.
    {
        TextureInfo ti;
        ti.width = ti.height = 64;
        GpuTexture* cut = cx.r->create_texture(ti);
        CHECK(cut);
        if (cut) {
            std::vector<uint8_t> px(64 * 64 * 4);
            for (uint32_t y = 0; y < 64; ++y) {
                for (uint32_t x = 0; x < 64; ++x) {
                    uint8_t* p = px.data() + (y * 64 + x) * 4;
                    if (x < 32) {
                        p[0] = 0;
                        p[1] = 255;
                        p[2] = 0;  // green, alpha 0 (must discard)
                        p[3] = 0;
                    } else {
                        p[0] = p[1] = p[2] = 255;  // white opaque
                        p[3] = 255;
                    }
                }
            }
            cx.r->upload(cut, 0, 0, px.data(), 64 * 4);
            clear_rt(cx, 0xFFFF0000u);  // red
            draw_full(cx, cx.alpha_key, cx.alpha_fs, cut);
            std::vector<uint8_t> got = read_rt(cx);
            bool ok = got.size() == kW * kH * 4;
            for (uint32_t y = 0; ok && y < kH; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const uint8_t* p = got.data() + (y * kW + x) * 4;
                    if (x < 64) {  // D3D-order red: B=0 G=0 R=255
                        ok = p[0] == 0 && p[1] == 0 && p[2] == 255 && p[3] == 255;
                    } else {
                        ok = p[0] == 255 && p[1] == 255 && p[2] == 255 && p[3] == 255;
                    }
                }
            }
            if (!ok) {
                std::fprintf(stderr, "vk_tex tier %s: alpha-cutout mismatch\n", tier ? tier : "default");
            }
            CHECK(ok);
            cx.r->destroy_texture(cut);
        }
    }
    // 5. Strict triangle-fan draw: expanded to indexed triangles, must cover
    // the fullscreen quad exactly (FAN topology over list indices corrupts).
    {
        clear_rt(cx);
        const float x0 = -0.5f, y0 = -0.5f, x1 = 127.5f, y1 = 127.5f;
        V2d fan[4] = {V(x0, y0, 0, 0), V(x1, y0, 1, 0), V(x1, y1, 1, 1), V(x0, y1, 0, 1)};
        DrawCall c = base_call(cx, cx.key, cx.fs, cx.tex_a);
        c.streams[0] = {reinterpret_cast<const uint8_t*>(fan), sizeof fan, nullptr, 0};
        c.primitive = d3d::prim::trianglefan;
        c.vertex_count = 4;
        cx.r->draw(c);
        if (read_rt(cx) != ref_a) {
            std::fprintf(stderr, "vk_tex tier %s: fan draw mismatch\n", tier ? tier : "default");
        }
        CHECK(read_rt(cx) == ref_a);
    }
    // 6. D3DTEXF_NONE (mipfilter off) pins the base level (Metal
    // NotMipmapped, GLES non-mipmap MIN_FILTER): a minified draw of a
    // multilevel texture with only level 0 uploaded must show level 0, not
    // the zeroed lower mips (black radar / dark distance class).
    {
        TextureInfo ti;
        ti.width = ti.height = 64;
        ti.levels = 4;
        GpuTexture* lod = cx.r->create_texture(ti);
        CHECK(lod);
        if (lod) {
            // Solid mid color: any filtering of level 0 reproduces it;
            // sampling a zeroed mip gives black.
            std::vector<uint8_t> solid(64 * 64 * 4);
            for (size_t i = 0; i < solid.size(); i += 4) {
                solid[i] = 16;
                solid[i + 1] = 32;
                solid[i + 2] = 48;
                solid[i + 3] = 255;
            }
            cx.r->upload(lod, 0, 0, solid.data(), 64 * 4);
            clear_rt(cx);
            // Full 0..1 UV range squeezed into an 8x8 corner quad: LOD ~ 3.
            std::vector<V2d> q = {V(-0.5f, -0.5f, 0, 0), V(7.5f, -0.5f, 1, 0), V(7.5f, 7.5f, 1, 1),
                                  V(-0.5f, -0.5f, 0, 0), V(7.5f, 7.5f, 1, 1), V(-0.5f, 7.5f, 0, 1)};
            DrawCall c = base_call(cx, cx.key, cx.fs, lod);
            c.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()),
                            static_cast<uint32_t>(q.size() * sizeof(V2d)), nullptr, 0};
            c.vertex_count = static_cast<uint32_t>(q.size());
            c.samplers[0].mag = 2;  // linear min/mag, mipfilter stays NONE(0)
            c.samplers[0].min = 2;
            cx.r->draw(c);
            std::vector<uint8_t> px = read_rt(cx);
            bool ok = px.size() == kW * kH * 4;
            for (uint32_t y = 0; ok && y < 8; ++y) {
                for (uint32_t x = 0; x < 8; ++x) {
                    const uint8_t* p = px.data() + (y * kW + x) * 4;
                    ok = p[0] == 16 && p[1] == 32 && p[2] == 48 && p[3] == 255;
                }
            }
            if (!ok) {
                std::fprintf(stderr, "vk_tex tier %s: mipfilter-NONE minified draw not level 0\n",
                             tier ? tier : "default");
            }
            CHECK(ok);
            cx.r->destroy_texture(lod);
        }
    }
    // 7. Guard: trilinear (mipfilter on) with all levels uploaded keeps
    // mipmapping (the scenario-6 clamp must only apply to mipfilter NONE).
    {
        TextureInfo ti;
        ti.width = ti.height = 64;
        ti.levels = 4;
        GpuTexture* mm = cx.r->create_texture(ti);
        CHECK(mm);
        if (mm) {
            for (uint32_t l = 0; l < 4; ++l) {
                uint32_t w = std::max<uint32_t>(64u >> l, 1u);
                uint32_t h = std::max<uint32_t>(64u >> l, 1u);
                std::vector<uint8_t> solid(static_cast<size_t>(w) * h * 4);
                for (size_t i = 0; i < solid.size(); i += 4) {
                    solid[i] = 200;
                    solid[i + 1] = 100;
                    solid[i + 2] = 50;
                    solid[i + 3] = 255;
                }
                cx.r->upload(mm, 0, l, solid.data(), w * 4);
            }
            clear_rt(cx);
            std::vector<V2d> q = {V(-0.5f, -0.5f, 0, 0), V(7.5f, -0.5f, 1, 0), V(7.5f, 7.5f, 1, 1),
                                  V(-0.5f, -0.5f, 0, 0), V(7.5f, 7.5f, 1, 1), V(-0.5f, 7.5f, 0, 1)};
            DrawCall c = base_call(cx, cx.key, cx.fs, mm);
            c.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()),
                            static_cast<uint32_t>(q.size() * sizeof(V2d)), nullptr, 0};
            c.vertex_count = static_cast<uint32_t>(q.size());
            c.samplers[0].mag = 2;
            c.samplers[0].min = 2;
            c.samplers[0].mip = 2;  // D3DTEXF_LINEAR: mipmaps on
            cx.r->draw(c);
            std::vector<uint8_t> px = read_rt(cx);
            bool ok = px.size() == kW * kH * 4;
            for (uint32_t y = 0; ok && y < 8; ++y) {
                for (uint32_t x = 0; x < 8; ++x) {
                    const uint8_t* p = px.data() + (y * kW + x) * 4;
                    ok = p[0] == 200 && p[1] == 100 && p[2] == 50 && p[3] == 255;
                }
            }
            if (!ok) {
                std::fprintf(stderr, "vk_tex tier %s: trilinear guard mismatch\n", tier ? tier : "default");
            }
            CHECK(ok);
            cx.r->destroy_texture(mm);
        }
    }
    // 8. Frame churn: many frames of alternating side-by-side draws with a
    // present + readback per frame. The ~10 KB uniform blocks per draw wrap
    // the 8 MB uniform ring after ~800 draws, exercising ring-span/fence
    // retirement across submits; any stale span/descriptor shows as a wrong
    // half (game-like HUD churn).
    // 8. Frame churn: many draws per frame over many frames with a present +
    // readback per frame. 20 frames x 50 draws x ~10 KB uniform blocks wrap
    // the 8 MB uniform ring mid-run, exercising ring-span/fence retirement
    // across submits; any stale span/descriptor shows as a wrong half
    // (game-like HUD churn).
    {
        const std::vector<uint8_t> ref_a = doubled(cx.pat_a);
        const std::vector<uint8_t> ref_b = doubled(cx.pat_b);
        std::vector<V2d> q = fullscreen_quad();
        bool ok = true;
        for (int f = 0; f < 20 && ok; ++f) {
            clear_rt(cx);
            for (int i = 0; i < 25 && ok; ++i) {
                DrawCall l = base_call(cx, cx.key, cx.fs, cx.tex_a);
                l.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()),
                                static_cast<uint32_t>(q.size() * sizeof(V2d)), nullptr, 0};
                l.vertex_count = static_cast<uint32_t>(q.size());
                l.scissor_enable = true;
                l.scissor = {0, 0, 64, 128};
                cx.r->draw(l);
                DrawCall rr = base_call(cx, cx.key, cx.fs, cx.tex_b);
                rr.streams[0] = {reinterpret_cast<const uint8_t*>(q.data()),
                                 static_cast<uint32_t>(q.size() * sizeof(V2d)), nullptr, 0};
                rr.vertex_count = static_cast<uint32_t>(q.size());
                rr.scissor_enable = true;
                rr.scissor = {64, 0, 128, 128};
                cx.r->draw(rr);
            }
            std::vector<uint8_t> px = read_rt(cx);
            ok = px.size() == ref_a.size();
            for (uint32_t y = 0; ok && y < kH; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const uint8_t* want = (x < 64 ? ref_a : ref_b).data() + (y * kW + x) * 4;
                    const uint8_t* got = px.data() + (y * kW + x) * 4;
                    for (int k = 0; k < 4; ++k) {
                        if (got[k] != want[k]) {
                            ok = false;
                            break;
                        }
                    }
                }
            }
            cx.r->present(cx.color);
        }
        if (!ok) {
            std::fprintf(stderr, "vk_tex tier %s: frame-churn halves mismatch\n", tier ? tier : "default");
        }
        CHECK(ok);
    }
}

bool run_tier(const char* tier) {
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
    Ctx cx{};
    if (!setup(cx, r.get())) {
        CHECK(false);
        return true;
    }
    run_scenarios(cx, tier);
    int errors = vk_test_validation_errors(r.get());
    if (errors != 0) {
        std::fprintf(stderr, "vk_tex tier %s: %d validation errors\n", tier ? tier : "default", errors);
    }
    CHECK(errors == 0);
    r->destroy_texture(cx.tex_a);
    r->destroy_texture(cx.tex_b);
    r->destroy_texture(cx.color);
    return true;
}

}  // namespace

int main() {
    std::string cache = (std::filesystem::temp_directory_path() / "vk_tex_test_cache").string();
    setenv("MA_SHADER_CACHE", cache.c_str(), 1);
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);

    if (!run_tier(nullptr)) {
        std::printf("vk_tex_test: SKIP (no Vulkan device)\n");
        return ma::test::kSkip;
    }
    run_tier("legacy");
    return ma::test::finish("vk_tex_test");
}
