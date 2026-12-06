// Stage 0 test: D3D9 -> Vulkan state tables vs the GLES backend's mappings.
//
// Each expectation mirrors renderer_gles.cpp:190-245 (blend/compare/stencil/
// primitive/vertex-format tables), GlesRenderer::sampler() at :1618-1659, and
// apply_blend/apply_depth_stencil/apply_raster at :1683-1766. A table edit on
// either side must update this file; the test fails otherwise.
#include "check.hpp"

#include "gfx/vk/vk_translate.hpp"

#include <cstdint>
#include <cstdio>

using namespace ma::gfx;
using namespace ma::gfx::vk;
namespace D = ma::gfx::d3d;

namespace {

void test_blend_factor() {
    // renderer_gles.cpp:190-208; unknown (0, 12, 13, 16+) falls back to ONE.
    CHECK(blend_factor(0) == BlendFactor::one);
    CHECK(blend_factor(D::blend::zero) == BlendFactor::zero);
    CHECK(blend_factor(D::blend::one) == BlendFactor::one);
    CHECK(blend_factor(D::blend::srccolor) == BlendFactor::src_color);
    CHECK(blend_factor(D::blend::invsrccolor) == BlendFactor::one_minus_src_color);
    CHECK(blend_factor(D::blend::srcalpha) == BlendFactor::src_alpha);
    CHECK(blend_factor(D::blend::invsrcalpha) == BlendFactor::one_minus_src_alpha);
    CHECK(blend_factor(D::blend::destalpha) == BlendFactor::dst_alpha);
    CHECK(blend_factor(D::blend::invdestalpha) == BlendFactor::one_minus_dst_alpha);
    CHECK(blend_factor(D::blend::destcolor) == BlendFactor::dst_color);
    CHECK(blend_factor(D::blend::invdestcolor) == BlendFactor::one_minus_dst_color);
    CHECK(blend_factor(D::blend::srcalphasat) == BlendFactor::src_alpha_saturate);
    CHECK(blend_factor(D::blend::bothsrcalpha) == BlendFactor::one);
    CHECK(blend_factor(D::blend::bothinvsrcalpha) == BlendFactor::one);
    CHECK(blend_factor(D::blend::blendfactor) == BlendFactor::constant_color);
    CHECK(blend_factor(D::blend::invblendfactor) == BlendFactor::one_minus_constant_color);
    CHECK(blend_factor(16) == BlendFactor::one);
    CHECK(blend_factor(255) == BlendFactor::one);
}

void test_blend_op() {
    // renderer_gles.cpp:210-218; D3DBLENDOP add=1..max=5, default ADD.
    CHECK(blend_op(0) == BlendOp::add);
    CHECK(blend_op(1) == BlendOp::add);
    CHECK(blend_op(2) == BlendOp::subtract);
    CHECK(blend_op(3) == BlendOp::reverse_subtract);
    CHECK(blend_op(4) == BlendOp::min);
    CHECK(blend_op(5) == BlendOp::max);
    CHECK(blend_op(6) == BlendOp::add);
    CHECK(blend_op(255) == BlendOp::add);
}

void test_compare() {
    // renderer_gles.cpp:221; D3DCMPFUNC 1..8 == NEVER..ALWAYS in order.
    CHECK(compare_op(0) == CompareOp::always);
    for (uint8_t f = D::cmp::never; f <= D::cmp::always; ++f) {
        CHECK(compare_op(f) == static_cast<CompareOp>(f - 1));
    }
    CHECK(compare_op(9) == CompareOp::always);
    CHECK(compare_op(255) == CompareOp::always);
    CHECK(compare_op(D::cmp::less) == CompareOp::less);
    CHECK(compare_op(D::cmp::lessequal) == CompareOp::less_or_equal);
    CHECK(compare_op(D::cmp::greaterequal) == CompareOp::greater_or_equal);
}

void test_stencil_op() {
    // renderer_gles.cpp:223-234; D3DSTENCILOP keep=1..decr=8.
    CHECK(stencil_op(0) == StencilOp::keep);
    CHECK(stencil_op(1) == StencilOp::keep);
    CHECK(stencil_op(2) == StencilOp::zero);
    CHECK(stencil_op(3) == StencilOp::replace);
    CHECK(stencil_op(4) == StencilOp::increment_and_clamp);
    CHECK(stencil_op(5) == StencilOp::decrement_and_clamp);
    CHECK(stencil_op(6) == StencilOp::invert);
    CHECK(stencil_op(7) == StencilOp::increment_and_wrap);
    CHECK(stencil_op(8) == StencilOp::decrement_and_wrap);
    CHECK(stencil_op(9) == StencilOp::keep);
    CHECK(stencil_op(255) == StencilOp::keep);
}

void test_cull_topology_wireframe() {
    // renderer_gles.cpp:1742-1766; D3D cull none=1 cw=2 ccw=3.
    CHECK(cull_mode(0) == CullMode::none);
    CHECK(cull_mode(D::cull::none) == CullMode::none);
    CHECK(cull_mode(D::cull::cw) == CullMode::front);
    CHECK(cull_mode(D::cull::ccw) == CullMode::back);
    CHECK(cull_mode(4) == CullMode::none);
    CHECK(kFrontFaceCounterClockwise == 0);  // explicit; GLES uses the GL default
    CHECK(polygon_mode(false) == PolygonMode::fill);
    CHECK(polygon_mode(true) == PolygonMode::line);

    // renderer_gles.cpp:236-245; unknown primitives draw as triangles.
    CHECK(primitive_topology(0) == PrimitiveTopology::triangle_list);
    CHECK(primitive_topology(D::prim::pointlist) == PrimitiveTopology::point_list);
    CHECK(primitive_topology(D::prim::linelist) == PrimitiveTopology::line_list);
    CHECK(primitive_topology(D::prim::linestrip) == PrimitiveTopology::line_strip);
    CHECK(primitive_topology(D::prim::trianglelist) == PrimitiveTopology::triangle_list);
    CHECK(primitive_topology(D::prim::trianglestrip) == PrimitiveTopology::triangle_strip);
    CHECK(primitive_topology(D::prim::trianglefan) == PrimitiveTopology::triangle_fan);
    CHECK(primitive_topology(7) == PrimitiveTopology::triangle_list);
}

void test_sampler() {
    // GlesRenderer::sampler(), renderer_gles.cpp:1627-1656.
    CHECK(address_mode(0) == AddressMode::repeat);
    CHECK(address_mode(1) == AddressMode::repeat);
    CHECK(address_mode(2) == AddressMode::mirrored_repeat);
    CHECK(address_mode(3) == AddressMode::clamp_to_edge);
    CHECK(address_mode(4) == AddressMode::clamp_to_border);
    CHECK(address_mode(5) == AddressMode::mirror_clamp_to_edge);
    CHECK(address_mode(6) == AddressMode::repeat);

    CHECK(mag_filter(0) == Filter::nearest);
    CHECK(mag_filter(1) == Filter::nearest);
    CHECK(mag_filter(2) == Filter::linear);
    CHECK(mag_filter(3) == Filter::linear);
    CHECK(min_filter(1) == Filter::nearest);
    CHECK(min_filter(2) == Filter::linear);
    CHECK(mipmap_mode(0) == MipmapMode::nearest);
    CHECK(mipmap_mode(1) == MipmapMode::nearest);
    CHECK(mipmap_mode(2) == MipmapMode::linear);
    CHECK(mipmap_mode(3) == MipmapMode::linear);

    CHECK(!anisotropy_enabled(1, 1));
    CHECK(!anisotropy_enabled(2, 2));
    CHECK(anisotropy_enabled(3, 1));
    CHECK(anisotropy_enabled(1, 3));
    CHECK(anisotropy_enabled(3, 3));

    CHECK(border_color(false) == BorderColor::float_opaque_black);
    CHECK(border_color(true) == BorderColor::float_opaque_white);
}

void test_vertex_format() {
    // renderer_gles.cpp:167-188; only D3DCOLOR differs (native BGRA, no swizzle).
    struct Expect {
        uint8_t d3d;
        uint32_t vk;
        bool integer;
    };
    const Expect cases[] = {
        {0, 100, false},   // float1 -> R32_SFLOAT
        {1, 103, false},   // float2 -> R32G32_SFLOAT
        {2, 106, false},   // float3 -> R32G32B32_SFLOAT
        {3, 109, false},   // float4 -> R32G32B32A32_SFLOAT
        {4, 44, false},    // d3dcolor -> B8G8R8A8_UNORM
        {5, 41, true},     // ubyte4 -> R8G8B8A8_UINT
        {6, 82, true},     // short2 -> R16G16_SINT
        {7, 96, true},     // short4 -> R16G16B16A16_SINT
        {8, 37, false},    // ubyte4n -> R8G8B8A8_UNORM
        {9, 78, false},    // short2n -> R16G16_SNORM
        {10, 92, false},   // short4n -> R16G16B16A16_SNORM
        {11, 77, false},   // ushort2n -> R16G16_UNORM
        {12, 91, false},   // ushort4n -> R16G16B16A16_UNORM
        {13, 64, false},   // udec3 -> A2B10G10R10_UNORM_PACK32
        {14, 65, false},   // dec3n -> A2B10G10R10_SNORM_PACK32
        {15, 83, false},   // float16_2 -> R16G16_SFLOAT
        {16, 97, false},   // float16_4 -> R16G16B16A16_SFLOAT
        {17, 109, false},  // unused -> float4 default
    };
    for (const auto& c : cases) {
        VertexFormat v = vertex_format(c.d3d);
        CHECK(v.vk_format == c.vk);
        CHECK(v.integer == c.integer);
    }
    CHECK(vertex_format(99).vk_format == 109);
    CHECK(!vertex_format(99).integer);
    CHECK(vertex_format(D::decltype_::d3dcolor).vk_format == kFormatBgra8Unorm);
}

void test_write_mask() {
    // renderer_gles.cpp:1705-1708; D3D bits match VkColorComponentFlagBits.
    CHECK(color_write_mask(0) == 0u);
    CHECK(color_write_mask(0xf) == 0xfu);
    CHECK(color_write_mask(0x1f) == 0xfu);
    CHECK(color_write_mask(0xa) == 0xau);
}

void test_texture_formats() {
    // renderer_gles.cpp:483-524; Vulkan diverges only in that BGRA needs no
    // R/B swizzle (native format) and opaque only forces A=ONE.
    CHECK(!needs_cpu_decode(GpuFormat::bgra8));
    CHECK(!needs_cpu_decode(GpuFormat::depth));
    CHECK(needs_cpu_decode(GpuFormat::bc1));
    CHECK(needs_cpu_decode(GpuFormat::bc2));
    CHECK(needs_cpu_decode(GpuFormat::bc3));
    CHECK(sampled_format(GpuFormat::bgra8) == kFormatBgra8Unorm);
    CHECK(sampled_format(GpuFormat::bc1) == kFormatRgba8Unorm);
    CHECK(sampled_format(GpuFormat::bc2) == kFormatRgba8Unorm);
    CHECK(sampled_format(GpuFormat::bc3) == kFormatRgba8Unorm);
    CHECK(depth_format(true) == kFormatD32SfloatS8Uint);
    CHECK(depth_format(false) == kFormatD24UnormS8Uint);
    ComponentMapping plain = texture_swizzle(false);
    CHECK(plain.r == ComponentSwizzle::identity && plain.g == ComponentSwizzle::identity &&
          plain.b == ComponentSwizzle::identity && plain.a == ComponentSwizzle::identity);
    ComponentMapping opaque = texture_swizzle(true);
    CHECK(opaque.r == ComponentSwizzle::identity && opaque.b == ComponentSwizzle::identity &&
          opaque.a == ComponentSwizzle::one);
}

void test_pipeline_cache_key() {
    CHECK(kVkPipelineCacheVersion == 1);
    PipelineKey a{};
    a.blend_enable = 1;
    a.src_blend = D::blend::srcalpha;
    PipelineKey b = a;
    CHECK(pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD32SfloatS8Uint) ==
          pipeline_cache_key(b, kFormatBgra8Unorm, kFormatD32SfloatS8Uint));
    b.src_blend = D::blend::one;  // baked blend state changes the pipeline
    CHECK(pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD32SfloatS8Uint) !=
          pipeline_cache_key(b, kFormatBgra8Unorm, kFormatD32SfloatS8Uint));
    b = a;
    b.strides[0] = 32;  // vertex stride is baked into the input state
    CHECK(pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD32SfloatS8Uint) !=
          pipeline_cache_key(b, kFormatBgra8Unorm, kFormatD32SfloatS8Uint));
    // Target formats are part of the key (Vulkan pipelines are per format).
    CHECK(pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD32SfloatS8Uint) !=
          pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD24UnormS8Uint));
    CHECK(pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD32SfloatS8Uint) !=
          pipeline_cache_key(a, kFormatRgba8Unorm, kFormatD32SfloatS8Uint));
    // State that lives in uniform blocks rather than the key (e.g. the
    // texture factor) cannot change the cache key by construction.
    PipelineKey c = a;
    c.shader.light_types[0] = 3;
    CHECK(pipeline_cache_key(a, kFormatBgra8Unorm, kFormatD32SfloatS8Uint) !=
          pipeline_cache_key(c, kFormatBgra8Unorm, kFormatD32SfloatS8Uint));
}

void test_triangle_fan() {
    // renderer_metal.mm:652-687; n<3 draws nothing.
    CHECK(fan_triangle_count(0) == 0);
    CHECK(fan_triangle_count(2) == 0);
    CHECK(fan_triangle_count(3) == 1);
    CHECK(fan_triangle_count(5) == 3);
    const uint16_t idx16[] = {10, 20, 30, 40};
    uint32_t out[9] = {};
    expand_triangle_fan(reinterpret_cast<const uint8_t*>(idx16), false, 4, out);
    const uint32_t want16[] = {10, 20, 30, 10, 30, 40};
    for (unsigned i = 0; i < 6; ++i) {
        CHECK(out[i] == want16[i]);
    }
    const uint32_t idx32[] = {7, 8, 9};
    expand_triangle_fan(reinterpret_cast<const uint8_t*>(idx32), true, 3, out);
    CHECK(out[0] == 7 && out[1] == 8 && out[2] == 9);
    expand_triangle_fan(nullptr, false, 4, out);  // non-indexed: vertex i
    const uint32_t want_ni[] = {0, 1, 2, 0, 2, 3};
    for (unsigned i = 0; i < 6; ++i) {
        CHECK(out[i] == want_ni[i]);
    }
}

}  // namespace

int main() {
    test_blend_factor();
    test_blend_op();
    test_compare();
    test_stencil_op();
    test_cull_topology_wireframe();
    test_sampler();
    test_vertex_format();
    test_write_mask();
    test_texture_formats();
    test_pipeline_cache_key();
    test_triangle_fan();
    return ma::test::finish("vk_translate_test");
}
