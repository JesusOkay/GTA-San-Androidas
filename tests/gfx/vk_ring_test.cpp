// VK-MESH regression test: ring-buffer reuse across in-flight submits.
//
// Bug: ring_close recorded only (end, lap) per submit. When a frame's uploads
// wrapped the ring, the pre-wrap high region stayed live on the GPU while
// `end` already pointed low again, so the next frame's overlap check missed it
// and overwrote in-flight vertex/index/uniform/staging data. On the vivo V2244
// (system Qualcomm driver, all-UP draw stream, multi-MB frames) that showed as
// stretched/exploded triangles and a black radar; on Turnip the corrupted
// stream wedged the queue (~1 frame per 30 s of fence-timeout trickle).
//
// Part 1 (no device): the overlap predicate on the exact wrap scenario.
// Part 2 (device, skipped without one): pixel-exact indexed draws with
// start_index / base_vertex (16/32-bit), the paths the report suspected.
#include "check.hpp"

#include "gfx/ff.hpp"
#include "gfx/vk/renderer_vulkan.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace ma::gfx;

namespace {

constexpr size_t kRing = 8u << 20;
constexpr size_t kMB = 1u << 20;

// Part 1: predicate unit tests -------------------------------------------
void test_predicate() {
    // Wrapped submit: wrote [6M,8M) on lap 0, then [0,2M) on lap 1.
    RingSpan wrapped{6 * kMB, 2 * kMB, 0, 1};
    // A 6 MB write at lap 1 offset 2M reaches [2M,8M): the pre-wrap [6M,8M)
    // region is still live on the GPU. The old (end,lap) check said "no
    // overlap" (end 2M <= at 2M, same lap) and overwrote it.
    CHECK(ring_span_overlaps(wrapped, 1, 2 * kMB, 6 * kMB, kRing));
    // Same write one lap later: lap-1 data was necessarily reused since.
    CHECK(!ring_span_overlaps(wrapped, 2, 2 * kMB, 6 * kMB, kRing));
    // Same-lap overlap / adjacency.
    RingSpan same{0, 4 * kMB, 1, 1};
    CHECK(ring_span_overlaps(same, 1, 3 * kMB, kMB, kRing));
    CHECK(!ring_span_overlaps(same, 1, 4 * kMB, kMB, kRing));
    CHECK(ring_span_overlaps(same, 1, 0, 4 * kMB - 1, kRing));  // contained
    // Empty span (submit wrote nothing): never overlaps.
    RingSpan empty{2 * kMB, 2 * kMB, 1, 1};
    CHECK(!ring_span_overlaps(empty, 1, 2 * kMB, kMB, kRing));
    CHECK(!ring_span_overlaps(empty, 1, 0, kRing, kRing));
    // Span crossing a whole lap: middle laps are fully live, and the previous
    // generation's slice counts until it is reused (reuse at a lap only
    // covers [0, at), so [2M,3M) of lap 1 is still live at lap 2 offset 2M).
    RingSpan wide{kMB, kMB, 0, 2};
    CHECK(ring_span_overlaps(wide, 1, 5 * kMB, kMB, kRing));
    CHECK(ring_span_overlaps(wide, 2, 2 * kMB, kMB, kRing));
    CHECK(ring_span_overlaps(wide, 0, 2 * kMB, kMB, kRing));
    // Zero bytes: never overlaps.
    CHECK(!ring_span_overlaps(same, 1, 0, 0, kRing));
}

// Part 2: pixel-exact indexed draws ---------------------------------------
// XYZRHW + diffuse + tex1, stride 28 (proven byte-exact in vk_menu_test).
struct V2d {
    float x, y, z, w;
    uint32_t color;
    float u, v;
};

V2d V(float x, float y, float u, float v) { return {x, y, 0.5f, 1, 0xFFFFFFFFu, u, v}; }

struct Ctx {
    Renderer* r = nullptr;
    PipelineKey key{};
    VertexUniforms vs{};
    FragmentUniforms fs{};
    GpuTexture* tex = nullptr;
    GpuTexture* color = nullptr;
    std::vector<uint8_t> dbl;  // 128x128 expected pattern (nearest double)
};

void make_pattern(std::vector<uint8_t>& p) {
    p.resize(64 * 64 * 4);
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) {
            p[(y * 64 + x) * 4 + 0] = static_cast<uint8_t>(x * 4);
            p[(y * 64 + x) * 4 + 1] = static_cast<uint8_t>(y * 4);
            p[(y * 64 + x) * 4 + 2] = static_cast<uint8_t>((x + y) * 2);
            p[(y * 64 + x) * 4 + 3] = 255;
        }
}

bool setup(Ctx& cx, Renderer* r) {
    cx.r = r;
    std::vector<uint8_t> pattern;
    make_pattern(pattern);
    cx.dbl.resize(128 * 128 * 4);
    for (uint32_t y = 0; y < 128; ++y)
        for (uint32_t x = 0; x < 128; ++x)
            for (int k = 0; k < 4; ++k) cx.dbl[(y * 128 + x) * 4 + k] = pattern[((y / 2) * 64 + (x / 2)) * 4 + k];
    TextureInfo ti;
    ti.width = ti.height = 64;
    cx.tex = r->create_texture(ti);
    if (!cx.tex) return false;
    r->upload(cx.tex, 0, 0, pattern.data(), 64 * 4);
    TextureInfo rti;
    rti.width = rti.height = 128;
    rti.render_target = true;
    cx.color = r->create_texture(rti);
    if (!cx.color) return false;
    FixedFunctionState st{};
    reset_state(st);
    st.viewport = {0, 0, 128, 128, 0.0f, 1.0f};
    build_uniforms(st, cx.vs, cx.fs);
    uint32_t fvf = d3d::fvf::xyzrhw | d3d::fvf::diffuse | (1u << d3d::fvf::texcount_shift);
    VertexLayout layout = layout_from_fvf(fvf);
    std::array<uint16_t, kMaxStreams> strides{};
    strides[0] = 28;
    std::array<TextureKind, kMaxStages> kinds{};
    kinds[0] = TextureKind::tex2d;
    cx.key = build_pipeline_key(st, layout, strides, kinds, true, true);
    return true;
}

DrawCall base_call(Ctx& cx) {
    DrawCall c{};
    c.key = cx.key;
    c.vs = cx.vs;
    c.fs = cx.fs;
    c.textures[0] = cx.tex;
    SamplerDesc sm{};
    sm.address_u = sm.address_v = sm.address_w = 1;
    sm.mag = sm.min = 1;
    c.samplers[0] = sm;
    c.primitive = d3d::prim::trianglelist;
    c.viewport = {0, 0, 128, 128, 0, 1};
    c.cull = 3;
    return c;
}

std::vector<uint8_t> read_rt(Ctx& cx) {
    std::vector<uint8_t> out(128 * 128 * 4, 0);
    if (!cx.r->read_back(RenderTarget{cx.color, 0, 0}, out.data(), 128 * 4)) out.clear();
    return out;
}

void clear_rt(Ctx& cx) {
    Viewport vp{0, 0, 128, 128, 0, 1};
    cx.r->set_targets(RenderTarget{cx.color, 0, 0}, nullptr);
    cx.r->clear(d3d::clear::target, {}, vp, 0xFF000000u, 1.0f, 0);
}

// Returns false without a device (caller skips); runs the draws otherwise.
bool run_device(const char* tier) {
    if (tier)
        setenv("MA_VK_FORCE_TIER", tier, 1);
    else
        unsetenv("MA_VK_FORCE_TIER");
    PresentOptions options;
    auto r = create_vulkan(options);
    if (!r) return false;
    Ctx cx{};
    if (!setup(cx, r.get())) return true;  // device exists; setup failure is a CHECK below
    CHECK(cx.tex && cx.color);

    const float x0 = -0.5f, y0 = -0.5f, x1 = 127.5f, y1 = 127.5f;
    // Quad A: uv-mapped (expects the doubled pattern). Quad B: const uv 0.5
    // (expects a solid mid-pattern texel everywhere).
    V2d A[6] = {V(x0, y0, 0, 0), V(x1, y0, 1, 0), V(x1, y1, 1, 1),
                V(x0, y0, 0, 0), V(x1, y1, 1, 1), V(x0, y1, 0, 1)};
    V2d B[6] = {V(x0, y0, 0.5f, 0.5f), V(x1, y0, 0.5f, 0.5f), V(x1, y1, 0.5f, 0.5f),
                V(x0, y0, 0.5f, 0.5f), V(x1, y1, 0.5f, 0.5f), V(x0, y1, 0.5f, 0.5f)};
    V2d vb[12];
    std::memcpy(vb, A, sizeof A);
    std::memcpy(vb + 6, B, sizeof B);
    std::vector<uint8_t> solid(128 * 128 * 4);
    {
        const uint8_t* t = cx.dbl.data() + (64 * 128 + 64) * 4;
        for (size_t i = 0; i < solid.size(); i += 4) {
            solid[i] = t[0];
            solid[i + 1] = t[1];
            solid[i + 2] = t[2];
            solid[i + 3] = 255;
        }
    }

    auto resident_draw = [&](bool idx32, uint32_t index_offset, int32_t base_vertex) {
        GpuBuffer* vbo = cx.r->create_buffer(sizeof vb);
        const size_t ibsize = idx32 ? 12 * 4 : 12 * 2;
        GpuBuffer* ibo = cx.r->create_buffer(static_cast<uint32_t>(ibsize));
        std::vector<uint8_t> vc(sizeof vb, 0), ic(ibsize, 0);
        std::memcpy(vc.data(), vb, sizeof vb);
        for (int i = 0; i < 12; ++i) {
            if (idx32)
                std::memcpy(ic.data() + 4 * i, &i, 4);
            else {
                uint16_t v = static_cast<uint16_t>(i);
                std::memcpy(ic.data() + 2 * i, &v, 2);
            }
        }
        cx.r->update_buffer(vbo, vc.data(), 0, sizeof vb, BufferWrite::discard);
        cx.r->update_buffer(ibo, ic.data(), 0, static_cast<uint32_t>(ibsize), BufferWrite::discard);
        clear_rt(cx);
        DrawCall c = base_call(cx);
        c.streams[0] = {nullptr, 0, vbo, 0};
        c.index_buffer = ibo;
        c.index_offset = index_offset;
        c.index_count = 6;
        c.index32 = idx32;
        c.base_vertex = base_vertex;
        cx.r->draw(c);
        auto px = read_rt(cx);
        cx.r->destroy_buffer(vbo);
        cx.r->destroy_buffer(ibo);
        return px;
    };

    // Quad B via start_index / base_vertex selects the constant-uv half.
    {
        clear_rt(cx);
        DrawCall c = base_call(cx);
        c.streams[0] = {reinterpret_cast<const uint8_t*>(A), sizeof A, nullptr, 0};
        c.vertex_count = 6;
        cx.r->draw(c);
        CHECK(read_rt(cx) == cx.dbl);
    }
    CHECK(resident_draw(false, 6 * 2, 0) == solid);   // 16-bit start_index
    CHECK(resident_draw(false, 0, 6) == solid);        // 16-bit base_vertex
    CHECK(resident_draw(true, 6 * 4, 0) == solid);     // 32-bit start_index
    CHECK(resident_draw(true, 0, 6) == solid);         // 32-bit base_vertex
    {
        // UP client indices over quad A.
        uint16_t ib[6] = {0, 1, 2, 3, 4, 5};
        clear_rt(cx);
        DrawCall c = base_call(cx);
        c.streams[0] = {reinterpret_cast<const uint8_t*>(A), sizeof A, nullptr, 0};
        c.indices = reinterpret_cast<const uint8_t*>(ib);
        c.index_count = 6;
        cx.r->draw(c);
        CHECK(read_rt(cx) == cx.dbl);
    }
    {
        // UP strip quad.
        V2d q[4] = {V(x0, y0, 0, 0), V(x1, y0, 1, 0), V(x0, y1, 0, 1), V(x1, y1, 1, 1)};
        clear_rt(cx);
        DrawCall c = base_call(cx);
        c.streams[0] = {reinterpret_cast<const uint8_t*>(q), sizeof q, nullptr, 0};
        c.primitive = d3d::prim::trianglestrip;
        c.vertex_count = 4;
        cx.r->draw(c);
        CHECK(read_rt(cx) == cx.dbl);
    }
    {
        // VK-DEV large-frame regression (vivo V2244 exploded geometry):
        // ~10 MB of uniforms in ONE frame (no present between draws) wraps
        // 8 MB rings mid-frame and overwrites draws of the same unsubmitted
        // command buffer. 32 MB rings (like GLES) hold a gameplay frame.
        // 1024 distinct 4x4 cells (32x32 grid, no overlap) via texture-factor
        // stages (output = per-draw FSUB uniforms, no textures): each cell
        // must show its own color; with 8 MB rings early cells sample later
        // factors (wrong colors / missing cells).
        FixedFunctionState ust{};
        reset_state(ust);
        ust.viewport = {0, 0, 128, 128, 0.0f, 1.0f};
        ust.tss[0][d3d::tss::colorop] = d3d::top::selectarg1;
        ust.tss[0][d3d::tss::colorarg1] = d3d::ta::tfactor;
        VertexUniforms uvs{};
        FragmentUniforms ufs{};
        build_uniforms(ust, uvs, ufs);
        uint32_t fvf = d3d::fvf::xyzrhw;
        VertexLayout ulayout = layout_from_fvf(fvf);
        std::array<uint16_t, kMaxStreams> ustrides{};
        ustrides[0] = 16;
        std::array<TextureKind, kMaxStages> ukinds{};
        PipelineKey ukey = build_pipeline_key(ust, ulayout, ustrides, ukinds, true, false);
        struct Vh {
            float x, y, z, w;
        };
        clear_rt(cx);
        for (int i = 0; i < 1024; ++i) {
            int cxell = i % 32;
            int cyell = i / 32;
            float x0c = static_cast<float>(cxell * 4) - 0.5f;
            float y0c = static_cast<float>(cyell * 4) - 0.5f;
            float x1c = x0c + 4.0f;
            float y1c = y0c + 4.0f;
            Vh q[6] = {{x0c, y0c, 0.5f, 1}, {x1c, y0c, 0.5f, 1}, {x1c, y1c, 0.5f, 1},
                       {x0c, y0c, 0.5f, 1}, {x1c, y1c, 0.5f, 1}, {x0c, y1c, 0.5f, 1}};
            DrawCall c{};
            c.key = ukey;
            c.vs = uvs;
            c.fs = ufs;
            c.fs.texture_factor[0] = static_cast<float>(i) / 1024.0f;
            c.fs.texture_factor[1] = static_cast<float>((i * 7) % 256) / 255.0f;
            c.fs.texture_factor[2] = static_cast<float>((i * 13) % 256) / 255.0f;
            c.fs.texture_factor[3] = 1.0f;
            c.streams[0] = {reinterpret_cast<const uint8_t*>(q), sizeof q, nullptr, 0};
            c.primitive = d3d::prim::trianglelist;
            c.vertex_count = 6;
            c.viewport = {0, 0, 128, 128, 0, 1};
            c.cull = 3;
            cx.r->draw(c);
        }
        std::vector<uint8_t> px = read_rt(cx);
        bool ok = px.size() == 128u * 128 * 4;
        for (int i = 0; ok && i < 1024; ++i) {
            int cxell = i % 32;
            int cyell = i / 32;
            uint8_t er = static_cast<uint8_t>(std::round(static_cast<float>(i) / 1024.0f * 255.0f));
            uint8_t eg = static_cast<uint8_t>((i * 7) % 256);
            uint8_t eb = static_cast<uint8_t>((i * 13) % 256);
            for (int py = 0; py < 4 && ok; ++py) {
                for (int pxc = 0; pxc < 4 && ok; ++pxc) {
                    int x = cxell * 4 + pxc;
                    int y = cyell * 4 + py;
                    const uint8_t* p = px.data() + (static_cast<size_t>(y) * 128 + x) * 4;
                    // D3D order B,G,R,A; read_back returns D3D order.
                    if (p[0] != eb || p[1] != eg || p[2] != er || p[3] != 255) {
                        std::fprintf(stderr, "vk_ring large-frame cell %d mismatch\n", i);
                        ok = false;
                    }
                }
            }
        }
        CHECK(ok);
    }

    r->destroy_texture(cx.tex);
    r->destroy_texture(cx.color);
    return true;
}

}  // namespace

int main() {
    test_predicate();

    std::string cache = (std::filesystem::temp_directory_path() / "vk_ring_test_cache").string();
    setenv("MA_SHADER_CACHE", cache.c_str(), 1);
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);

    bool device = run_device(nullptr);
    if (!device) {
        // Predicate checks still ran; device part skips like vk_backend_test.
        if (::ma::test::failures == 0) {
            std::printf("vk_ring_test: SKIP (no Vulkan device)\n");
            return ma::test::kSkip;
        }
        return ma::test::finish("vk_ring_test");
    }
    // Legacy tier (baked pipelines, pool descriptors): same pixels.
    run_device("legacy");
    return ma::test::finish("vk_ring_test");
}
