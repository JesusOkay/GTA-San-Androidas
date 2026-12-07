// Stage 0 translation tables: D3D9 state -> Vulkan enum values.
// Each function mirrors the GLES backend's mapping for the same input so a
// wrong entry shows up as a GLES/Vulkan behavioral diff, not a crash.
#include "gfx/vk/vk_translate.hpp"

#include <cstring>

namespace ma::gfx::vk {

BlendFactor blend_factor(uint8_t f) {
    using namespace d3d::blend;
    switch (f) {
    case zero: return BlendFactor::zero;
    case one: return BlendFactor::one;
    case srccolor: return BlendFactor::src_color;
    case invsrccolor: return BlendFactor::one_minus_src_color;
    case srcalpha: return BlendFactor::src_alpha;
    case invsrcalpha: return BlendFactor::one_minus_src_alpha;
    case destalpha: return BlendFactor::dst_alpha;
    case invdestalpha: return BlendFactor::one_minus_dst_alpha;
    case destcolor: return BlendFactor::dst_color;
    case invdestcolor: return BlendFactor::one_minus_dst_color;
    case srcalphasat: return BlendFactor::src_alpha_saturate;
    case blendfactor: return BlendFactor::constant_color;
    case invblendfactor: return BlendFactor::one_minus_constant_color;
    default: return BlendFactor::one;  // bothsrcalpha/bothinvsrcalpha have no Vk equivalent
    }
}

BlendOp blend_op(uint8_t op) {
    // D3DBLENDOP add=1 subtract=2 revsubtract=3 min=4 max=5.
    switch (op) {
    case 2: return BlendOp::subtract;
    case 3: return BlendOp::reverse_subtract;
    case 4: return BlendOp::min;
    case 5: return BlendOp::max;
    default: return BlendOp::add;
    }
}

CompareOp compare_op(uint8_t f) {
    // D3DCMPFUNC 1..8 maps onto NEVER..ALWAYS in order (same as GLES).
    return f >= 1 && f <= 8 ? static_cast<CompareOp>(f - 1) : CompareOp::always;
}

StencilOp stencil_op(uint8_t op) {
    // D3DSTENCILOP keep=1 zero=2 replace=3 incrsat=4 decrsat=5 invert=6 incr=7 decr=8.
    switch (op) {
    case 2: return StencilOp::zero;
    case 3: return StencilOp::replace;
    case 4: return StencilOp::increment_and_clamp;
    case 5: return StencilOp::decrement_and_clamp;
    case 6: return StencilOp::invert;
    case 7: return StencilOp::increment_and_wrap;
    case 8: return StencilOp::decrement_and_wrap;
    default: return StencilOp::keep;
    }
}

CullMode cull_mode(uint8_t c) {
    // Same facing convention as GLES apply_raster(): the shader y-mirror
    // flips winding, so D3D CW front faces are culled as GL/Vk FRONT.
    using namespace d3d::cull;
    if (c == cw) {
        return CullMode::front;
    }
    if (c == ccw) {
        return CullMode::back;
    }
    return CullMode::none;
}

PolygonMode polygon_mode(bool wireframe) { return wireframe ? PolygonMode::line : PolygonMode::fill; }

PrimitiveTopology primitive_topology(uint8_t p) {
    using namespace d3d::prim;
    switch (p) {
    case pointlist: return PrimitiveTopology::point_list;
    case linelist: return PrimitiveTopology::line_list;
    case linestrip: return PrimitiveTopology::line_strip;
    case trianglestrip: return PrimitiveTopology::triangle_strip;
    case trianglefan: return PrimitiveTopology::triangle_fan;  // pipelines never use this; fans expand first
    default: return PrimitiveTopology::triangle_list;
    }
}

AddressMode address_mode(uint8_t a) {
    // D3DTADDRESS wrap=1 (default) mirror=2 clamp=3 border=4 mirror-once=5.
    switch (a) {
    case 2: return AddressMode::mirrored_repeat;
    case 3: return AddressMode::clamp_to_edge;
    case 4: return AddressMode::clamp_to_border;
    case 5: return AddressMode::mirror_clamp_to_edge;
    default: return AddressMode::repeat;
    }
}

Filter mag_filter(uint8_t mag) { return mag >= 2 ? Filter::linear : Filter::nearest; }

Filter min_filter(uint8_t min) { return min >= 2 ? Filter::linear : Filter::nearest; }

MipmapMode mipmap_mode(uint8_t mip) {
    // D3DTEXF point=1 none=0 -> nearest; linear=2+ -> linear (GLES only
    // appends the _MIPMAP_* suffix when mip filtering is not NONE).
    return mip >= 2 ? MipmapMode::linear : MipmapMode::nearest;
}

bool anisotropy_enabled(uint8_t min, uint8_t mag) {
    // Same condition as GLES (D3DTEXF_ANISOTROPIC=3 on either axis); the
    // device's samplerAnisotropy feature gates it at init, and max is
    // clamped to [1,16] by d3d9.cpp sampler_desc().
    return min == 3 || mag == 3;
}

BorderColor border_color(bool border_white) {
    return border_white ? BorderColor::float_opaque_white : BorderColor::float_opaque_black;
}

VertexFormat vertex_format(uint8_t type) {
    using namespace d3d::decltype_;
    switch (type) {
    case float1: return {100, false};   // R32_SFLOAT
    case float2: return {103, false};   // R32G32_SFLOAT
    case float3: return {106, false};   // R32G32B32_SFLOAT
    case d3dcolor: return {44, false};  // B8G8R8A8_UNORM (native; GLES swizzles .zyxw)
    case ubyte4: return {41, true};     // R8G8B8A8_UINT
    case short2: return {82, true};     // R16G16_SINT
    case short4: return {96, true};     // R16G16B16A16_SINT
    case ubyte4n: return {37, false};   // R8G8B8A8_UNORM
    case short2n: return {78, false};   // R16G16_SNORM
    case short4n: return {92, false};   // R16G16B16A16_SNORM
    case ushort2n: return {77, false};  // R16G16_UNORM
    case ushort4n: return {91, false};  // R16G16B16A16_UNORM
    case udec3: return {64, false};     // A2B10G10R10_UNORM_PACK32
    case dec3n: return {65, false};     // A2B10G10R10_SNORM_PACK32
    case float16_2: return {83, false};  // R16G16_SFLOAT
    case float16_4: return {97, false};  // R16G16B16A16_SFLOAT
    default: return {109, false};       // R32G32B32A32_SFLOAT
    }
}

bool needs_cpu_decode(GpuFormat gpu) {
    return gpu == GpuFormat::bc1 || gpu == GpuFormat::bc2 || gpu == GpuFormat::bc3;
}

uint32_t sampled_format(GpuFormat gpu) {
    // BCn images hold CPU-decoded RGBA8 (decode_bc, as in GLES upload).
    if (gpu == GpuFormat::depth) {
        return kFormatD32SfloatS8Uint;
    }
    if (gpu == GpuFormat::rgba16f) {
        return kFormatRgba16Sfloat;
    }
    if (gpu == GpuFormat::r32f) {
        return kFormatR32Sfloat;  // Arm ASR linear copy of the D32S8 depth
    }
    return gpu == GpuFormat::bgra8 ? kFormatBgra8Unorm : kFormatRgba8Unorm;
}

uint32_t depth_format(bool d32_supported) {
    return d32_supported ? kFormatD32SfloatS8Uint : kFormatD24UnormS8Uint;
}

ComponentMapping texture_swizzle(bool opaque) {
    ComponentMapping m;
    if (opaque) {
        m.a = ComponentSwizzle::one;
    }
    return m;
}

uint64_t pipeline_cache_key(const PipelineKey& key, uint32_t color_format, uint32_t depth_format) {
    uint64_t h = hash_key(key);
    h ^= static_cast<uint64_t>(color_format) * 0xff51afd7ed558ccdull + 0x9e3779b97f4a7c15ull;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= static_cast<uint64_t>(depth_format) * 0x94d049bb133111ebull + 0x9e3779b97f4a7c15ull;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= h >> 33;
    return h;
}

uint32_t fan_triangle_count(uint32_t n) { return n < 3 ? 0 : n - 2; }

void expand_triangle_fan(const uint8_t* indices, bool index32, uint32_t n, uint32_t* out) {
    uint32_t tris = fan_triangle_count(n);
    auto index_at = [&](uint32_t i) -> uint32_t {
        if (!indices) {
            return i;
        }
        if (index32) {
            uint32_t v;
            std::memcpy(&v, indices + 4 * i, 4);
            return v;
        }
        uint16_t v;
        std::memcpy(&v, indices + 2 * i, 2);
        return v;
    };
    uint32_t v0 = n == 0 ? 0 : index_at(0);
    for (uint32_t t = 0; t < tris; ++t) {
        out[3 * t] = v0;
        out[3 * t + 1] = index_at(t + 1);
        out[3 * t + 2] = index_at(t + 2);
    }
}

}  // namespace ma::gfx::vk
