// Stage 0 of the native Vulkan backend (docs/modern/02-vulkan-backend.md, tasks 0-1).
//
// Pure D3D9 -> Vulkan state translation tables. Deliberately includes NO
// Vulkan headers so the Linux unit test (tests/gfx/vk_translate_test.cpp)
// builds anywhere: every value below is a Vulkan enum value copied from
// vulkan_core.h, pinned by static_asserts in vk_capabilities.cpp (which does
// include the real headers, on Linux and Android).
//
// Conventions (mirror renderer_gles.cpp:1-20, which documents the D3D9
// differences; Metal is the macOS source of truth in renderer_metal.mm):
// - Y-flip: images are stored top row first, as D3D locks and reads them.
//   Generated vertex shaders mirror y (ff.cpp:1124-1133), so viewports,
//   scissors and blits keep D3D rows. The GLES backend relies on the default
//   GL front face (CCW); Vulkan sets it explicitly, see front_face().
//   Because the mirror lives in the shader, NO negative-height viewport
//   (VK_KHR_maintenance1) is needed.
// - Depth range: D3D depth is [0,1], which is also Vulkan NDC z. The GL
//   epilogue's `2*z-w` remap (ff.cpp:1133, GL NDC is [-1,1]) MUST be dropped
//   for SPIR-V at stage 2 (a Lang::vulkan codegen path or a post-pass that
//   strips the remap); compiling the GLSL verbatim would double-remap depth.
//   The y-mirror line itself ports unchanged.
// - BGRA: D3D textures are BGRA. GLES keeps CPU-filled bytes and swaps R/B
//   with GL_TEXTURE_SWIZZLE (renderer_gles.cpp:518-521); Vulkan uses
//   VK_FORMAT_B8G8R8A8_UNORM natively, like Metal (renderer_metal.mm:137),
//   so there is no swizzle for the color channels. `opaque` textures (alpha
//   forced to 1, renderer_gles.cpp:522-524) map to a view with A=ONE.
// - BC1/2/3: Adreno has no BC sampling (same reason GLES CPU-decodes via
//   bc_decode.cpp, renderer_gles.cpp:570-575): keep the CPU decode path and
//   upload RGBA8. The probe (vk_capabilities.cpp) verifies format support.
// - Triangle fans: Vulkan has no fan primitive, same as Metal, so the CPU
//   fan->triangle expansion (renderer_metal.mm:652-687) is mandatory; see
//   expand_triangle_fan(). The topology table still maps fan->FAN for
//   completeness (parity with the GLES table at renderer_gles.cpp:236-245).
#pragma once

#include "gfx/d3d9_defs.hpp"
#include "gfx/ff.hpp"
#include "gfx/formats.hpp"

#include <cstddef>
#include <cstdint>

namespace ma::gfx::vk {

// Bump when generate_glsl, build_uniforms, the UBO layouts or these tables
// change, mirroring kGlesProgramCacheVersion (renderer_gles.cpp:286). Disk
// VkPipelineCache blobs are keyed by driver UUID + this version at runtime;
// pipeline_cache_key() covers the content part.
inline constexpr uint32_t kVkPipelineCacheVersion = 1;

// Vulkan enum values (vulkan_core.h). Types are local so tests build without
// the SDK; vk_capabilities.cpp static_asserts every one of them.
enum class BlendFactor : uint32_t {
    zero = 0,
    one = 1,
    src_color = 2,
    one_minus_src_color = 3,
    dst_color = 4,
    one_minus_dst_color = 5,
    src_alpha = 6,
    one_minus_src_alpha = 7,
    dst_alpha = 8,
    one_minus_dst_alpha = 9,
    constant_color = 10,
    one_minus_constant_color = 11,
    src_alpha_saturate = 14,
};

enum class BlendOp : uint32_t { add = 0, subtract = 1, reverse_subtract = 2, min = 3, max = 4 };

// D3DCMPFUNC 1..8 and VkCompareOp NEVER..ALWAYS share their order.
enum class CompareOp : uint32_t {
    never = 0,
    less = 1,
    equal = 2,
    less_or_equal = 3,
    greater = 4,
    not_equal = 5,
    greater_or_equal = 6,
    always = 7,
};

enum class StencilOp : uint32_t {
    keep = 0,
    zero = 1,
    replace = 2,
    increment_and_clamp = 3,
    decrement_and_clamp = 4,
    invert = 5,
    increment_and_wrap = 6,
    decrement_and_wrap = 7,
};

enum class CullMode : uint32_t { none = 0, front = 1, back = 2 };

// Set explicitly (GLES relies on the GL default, which is the same value).
inline constexpr uint32_t kFrontFaceCounterClockwise = 0;
// Vulkan framebuffer space is y-down, so the shader-side y-mirror flips
// winding a second time: D3D front faces are CLOCKWISE here, the opposite of
// the GLES backend's CCW (renderer_gles.cpp sets GL_CCW once at :753).
inline constexpr uint32_t kFrontFaceClockwise = 1;

enum class PolygonMode : uint32_t { fill = 0, line = 1 };

enum class PrimitiveTopology : uint32_t {
    point_list = 0,
    line_list = 1,
    line_strip = 2,
    triangle_list = 3,
    triangle_strip = 4,
    triangle_fan = 5,
};

enum class Filter : uint32_t { nearest = 0, linear = 1 };
enum class MipmapMode : uint32_t { nearest = 0, linear = 1 };

enum class AddressMode : uint32_t {
    repeat = 0,
    mirrored_repeat = 1,
    clamp_to_edge = 2,
    clamp_to_border = 3,
    mirror_clamp_to_edge = 4,
};

// VkBorderColor for the two border colors the GLES backend uses
// (renderer_gles.cpp:1653-1655); float variants, matching RGBA8 sampling.
enum class BorderColor : uint32_t { float_transparent_black = 0, float_opaque_black = 2, float_opaque_white = 4 };

// VkFormat values used by the backend.
inline constexpr uint32_t kFormatRgba8Unorm = 37;
inline constexpr uint32_t kFormatBgra8Unorm = 44;
inline constexpr uint32_t kFormatD24UnormS8Uint = 129;
inline constexpr uint32_t kFormatD32SfloatS8Uint = 130;
inline constexpr uint32_t kFormatBc1RgbaUnorm = 133;
inline constexpr uint32_t kFormatBc2Unorm = 135;
inline constexpr uint32_t kFormatBc3Unorm = 137;
inline constexpr uint32_t kFormatRgba16Sfloat = 97;
inline constexpr uint32_t kFormatR32Sfloat = 100;
inline constexpr uint32_t kFormatEtc2R8g8b8Unorm = 147;
inline constexpr uint32_t kFormatAstc4x4Unorm = 157;

// VkComponentSwizzle for image-view mappings.
enum class ComponentSwizzle : uint32_t { identity = 0, zero = 1, one = 2 };

// Blend/state translation. Every default matches the GLES backend's default
// for the same unknown input (renderer_gles.cpp:190-245).
BlendFactor blend_factor(uint8_t d3d_blend);
BlendOp blend_op(uint8_t d3d_blend_op);
CompareOp compare_op(uint8_t d3d_cmp);
StencilOp stencil_op(uint8_t d3d_stencil_op);
CullMode cull_mode(uint8_t d3d_cull);
PolygonMode polygon_mode(bool wireframe);
PrimitiveTopology primitive_topology(uint8_t d3d_prim);

// D3D color-write mask bits are R=1 G=2 B=4 A=8, identical to
// VkColorComponentFlagBits; masked to the low 4 bits.
inline constexpr uint32_t color_write_mask(uint8_t d3d_mask) { return static_cast<uint32_t>(d3d_mask & 0xf); }

// Sampler translation, mirroring GlesRenderer::sampler()
// (renderer_gles.cpp:1618-1659): D3DTADDRESS wrap=1 (default) -> repeat,
// mirror=2, clamp=3, border=4, mirror-once=5 (core in Vulkan, unlike the GLES
// EXT check); D3DTEXF none=0/point=1/linear=2/anisotropic=3.
AddressMode address_mode(uint8_t d3d_address);
Filter mag_filter(uint8_t d3d_mag);
Filter min_filter(uint8_t d3d_min);
MipmapMode mipmap_mode(uint8_t d3d_mip);
bool anisotropy_enabled(uint8_t d3d_min, uint8_t d3d_mag);
BorderColor border_color(bool border_white);

struct VertexFormat {
    uint32_t vk_format = 109;  // VK_FORMAT_R32G32B32A32_SFLOAT, the GLES default branch
    bool integer = false;      // sampled as ivec/uvec (glVertexAttribIFormat in GLES)
};

// Mirrors GLES vertex_format() (renderer_gles.cpp:167-188), except D3DCOLOR,
// which is VK_FORMAT_B8G8R8A8_UNORM natively instead of the GLES .zyxw swizzle
// (ff.cpp:1122). Packed 10-bit types keep component order (X=R in low bits).
VertexFormat vertex_format(uint8_t d3d_decltype);

// Texture formats. BGRA is native (no swizzle); BCn uploads stay CPU-decoded
// RGBA8 (see needs_cpu_decode); depth prefers D32_SFLOAT_S8_UINT like Metal
// (renderer_metal.mm:136), falling back to D24 (the GLES choice,
// renderer_gles.cpp:495) when the probe reports D32 unsupported.
bool needs_cpu_decode(GpuFormat gpu);
uint32_t sampled_format(GpuFormat gpu);  // what the VkImage is created with
uint32_t depth_format(bool d32_supported);

struct ComponentMapping {
    ComponentSwizzle r = ComponentSwizzle::identity;
    ComponentSwizzle g = ComponentSwizzle::identity;
    ComponentSwizzle b = ComponentSwizzle::identity;
    ComponentSwizzle a = ComponentSwizzle::identity;
};

// View swizzle for a TextureInfo: never swaps R/B (native BGRA); forces
// alpha to 1 for `opaque` textures (renderer_gles.cpp:522-524).
ComponentMapping texture_swizzle(bool opaque);

// VkPipelineCache content key: memcmp-hash of the baked PipelineKey plus the
// target formats (pipelines are per render-pass format in Vulkan). The disk
// blob is additionally namespaced by driver UUID + kVkPipelineCacheVersion.
uint64_t pipeline_cache_key(const PipelineKey& key, uint32_t color_format, uint32_t depth_format);

// Triangle-fan expansion (renderer_metal.mm:652-687): Vulkan has no fan.
// n<3 draws nothing. `indices` may be null (non-indexed: vertex i); otherwise
// 16- or 32-bit client indices. Writes (n-2)*3 uint32 indices.
uint32_t fan_triangle_count(uint32_t n);
void expand_triangle_fan(const uint8_t* indices, bool index32, uint32_t n, uint32_t* out);

}  // namespace ma::gfx::vk
