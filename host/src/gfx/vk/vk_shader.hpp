// GLSL ES -> SPIR-V for the native Vulkan backend.
//
// The fixed-function (ff.cpp generate_glsl) and shader-model (sm_msl.cpp,
// Lang::glsl) generators already emit Vulkan-style resource bindings
// (VSUB/VSCB/FSUB/PSCB at bindings 0-3, samplers at binding N), so only a
// small post-pass ("vulkanize") is needed before compiling with shaderc:
//
// - Vertex epilogue (ff.cpp:1126-1134): generated shaders mirror y (kept:
//   D3D row 0 is the top row, same in Vulkan) and remap z from D3D [0,1] to
//   GL [-1,1] via "2.0 * o.pos.z - o.pos.w". Vulkan NDC z is [0,1] like D3D,
//   so the remap MUST go or depth is doubled. The pass fails loudly when the
//   pattern is absent (a generator change must update this file, not render
//   wrong depth silently).
// - d3dcolor vertex inputs: GLES swizzles ".zyxw" in-shader (ff.cpp:1122)
//   because GL has no BGRA vertex format. Vulkan uses
//   VK_FORMAT_B8G8R8A8_UNORM natively (like Metal), so the swizzle is
//   stripped; the rewrite only touches the exact "ma_aN.zyxw" tokens the
//   generator emits.
// - Samplers declare `layout(binding = N)` in set 0, colliding with the UBO
//   blocks (bindings 0-3). Every generated sampler declaration is a single
//   line containing "layout(binding = " and "sampler"; those lines move to
//   set 1, matching the pipeline layout in renderer_vulkan.cpp.
//
// This header owns no Vulkan and no game headers: the compile path links
// shaderc (system on Linux, NDK third_party/shaderc on Android via
// host/src/gfx/vk/shaderc.cmake), the cache path is plain file IO.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ma::gfx::vk {

// Bump when generate_glsl, the UBO layouts or the rewrite rules below change.
// The SPIR-V disk cache (MA_SHADER_CACHE dir, like the GLES program cache at
// renderer_gles.cpp:1970) keys entries by driver + this version + source.
inline constexpr uint32_t kVkSpirvCacheVersion = 1;

// Vulkan-native shaders owned by the backend (fullscreen blit for present,
// depth-decoding light pools). Push-constant block "Pc" carries the uniforms
// (no default-uniform-block in Vulkan); samplers live in set 1, like the
// rewritten game shaders.
extern const char* kVkQuadVs;
extern const char* kVkQuadFs;
extern const char* kVkPoolVs;
extern const char* kVkPoolFs;

// Rewrite one generated stage in place. False + log when an expected pattern
// is missing (never silently produces a wrong shader).
bool vulkanize_vertex(std::string& src, std::string& log);
bool vulkanize_fragment(std::string& src, std::string& log);

// Compile one vulkanized stage to SPIR-V (Vulkan 1.1 target, so the Adreno
// 619 driver accepts the modules). False + log on error.
bool compile_stage(bool vertex, const std::string& source, const char* name, std::vector<uint32_t>& spv,
                   std::string& log);

// Persistent per-stage cache under the MA_SHADER_CACHE dir (GLES keys its
// program binaries by driver + GLSL source; same scheme here, per stage).
uint64_t spirv_key(const std::string& driver, bool vertex, const std::string& vulkanized);
bool load_spirv(const std::string& dir, uint64_t key, std::vector<uint32_t>& spv);
bool store_spirv(const std::string& dir, uint64_t key, const std::vector<uint32_t>& spv);

// Program-level key for log lines (driver + version + both sources).
uint64_t program_hash(const std::string& driver, const std::string& vs, const std::string& fs);

}  // namespace ma::gfx::vk
