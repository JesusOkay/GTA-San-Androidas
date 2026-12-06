// GLSL ES -> SPIR-V implementation. See vk_shader.hpp for the why.
#include "gfx/vk/vk_shader.hpp"

#include <shaderc/shaderc.hpp>

#include <cstdio>
#include <cstring>
#include <filesystem>

namespace ma::gfx::vk {

namespace {

// The exact vertex-epilogue line emitted by ff.cpp generate_glsl
// (:1126-1133): y-mirror (kept) + GL z-remap (must go for Vulkan).
constexpr const char* kGlDepthRemap = "2.0 * o.pos.z - o.pos.w";
constexpr const char* kVkDepthDirect = "o.pos.z";

// One fnv1a-64 over bytes (local: hash_bytes in ff.hpp needs ff.cpp).
uint64_t fnv(const void* data, size_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

// Move every `layout(binding = N) uniform ... sampler...` declaration line to
// descriptor set 1. UBO lines (VSUB/VSCB/FSUB/PSCB) contain no "sampler", so
// they stay in set 0; every generated sampler declaration is exactly one
// such line (ff.cpp:863-865, sm_msl.cpp:118-119).
bool move_samplers_to_set1(std::string& src, std::string& log) {
    size_t pos = 0;
    bool any = false;
    while (pos < src.size()) {
        size_t end = src.find('\n', pos);
        if (end == std::string::npos) {
            end = src.size();
        }
        std::string_view line(src.data() + pos, end - pos);
        if (line.find("layout(binding = ") != std::string_view::npos &&
            (line.find("sampler") != std::string_view::npos)) {
            size_t at = pos + line.find("layout(binding = ");
            src.replace(at, std::strlen("layout(binding = "), "layout(set = 1, binding = ");
            end += 9;  // same line grew by strlen("set = 1, ")
            any = true;
        }
        pos = end + 1;
    }
    if (!any) {
        log += "no sampler declarations found; ";
    }
    return true;
}

}  // namespace

const char* kVkQuadVs = R"(#version 320 es
layout(push_constant) uniform Pc { vec4 u_dst; vec4 u_src; } pc;
layout(location = 0) out vec2 v_uv;
void main() {
  vec2 c = vec2((gl_VertexIndex & 1) != 0 ? 1.0 : 0.0, (gl_VertexIndex & 2) != 0 ? 1.0 : 0.0);
  gl_Position = vec4(mix(pc.u_dst.xy, pc.u_dst.zw, c), 0.0, 1.0);
  v_uv = mix(pc.u_src.xy, pc.u_src.zw, c);
}
)";

const char* kVkQuadFs = R"(#version 320 es
precision highp float;
layout(set = 1, binding = 0) uniform highp sampler2D t;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o;
void main() { o = texture(t, v_uv); }
)";

// Port of kPoolVs/kPoolFs (renderer_gles.cpp:420-482): positions arrive in
// D3D clip space. Same y-mirror reasoning as the game shaders; the FragCoord
// math ports unchanged (Vulkan FragCoord and texelFetch share the top-left
// origin, exactly like the GL bottom-left pair they replace).
const char* kVkPoolVs = R"(#version 320 es
layout(location = 0) in vec4 pos_uv;
layout(location = 1) in vec4 colour;
layout(location = 2) in vec4 light;
layout(location = 3) in vec4 vertical;
layout(location = 0) out vec4 v_colour;
layout(location = 1) out vec4 v_light;
layout(location = 2) out vec4 v_vertical;
void main() {
  gl_Position = vec4(pos_uv.x, -pos_uv.y, 0.0, 1.0);
  v_colour = colour;
  v_light = light;
  v_vertical = vertical;
}
)";

const char* kVkPoolFs = R"(#version 320 es
precision highp float;
layout(set = 1, binding = 0) uniform highp sampler2D d;
layout(push_constant) uniform Pc { mat4 u_inverse; vec4 u_fog; } pc;
layout(location = 0) in vec4 v_colour;
layout(location = 1) in vec4 v_light;
layout(location = 2) in vec4 v_vertical;
layout(location = 0) out vec4 o;
vec3 pool_world(vec2 pixel, float depth, vec2 size) {
  vec2 uv = pixel / size;
  vec4 w = pc.u_inverse * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
  return w.xyz / w.w;
}
vec3 pool_neighbour(ivec2 p, vec2 size) {
  ivec2 c = clamp(p, ivec2(0), ivec2(size) - 1);
  return pool_world(vec2(c) + 0.5, texelFetch(d, c, 0).r, size);
}
void main() {
  vec2 size = vec2(textureSize(d, 0));
  ivec2 p = ivec2(gl_FragCoord.xy);
  float depth = texelFetch(d, p, 0).r;
  if (depth >= 0.9999999) discard;
  vec3 world = pool_world(vec2(p) + 0.5, depth, size);
  vec3 right = pool_neighbour(p + ivec2(2, 0), size) - world;
  vec3 left = world - pool_neighbour(p - ivec2(2, 0), size);
  vec3 down = pool_neighbour(p + ivec2(0, 1), size) - world;
  vec3 up = world - pool_neighbour(p - ivec2(0, 1), size);
  vec3 dx = dot(right, right) < dot(left, left) ? right : left;
  vec3 dy = dot(down, down) < dot(up, up) ? down : up;
  vec3 normal = normalize(cross(dy, dx));
  vec3 delta = world - v_light.xyz;
  float aligned = dot(v_vertical.zw, v_vertical.zw);
  vec2 axis = aligned > 0.5 ? v_vertical.zw : vec2(1.0, 0.0);
  vec2 horizontal = vec2(dot(delta.xy, axis), dot(delta.xy, vec2(-axis.y, axis.x)));
  horizontal.y /= 1.0 - 0.4 * v_vertical.y * aligned;
  vec3 scaled = vec3(horizontal * v_light.w, delta.z * v_vertical.x);
  float falloff = clamp(1.0 - dot(scaled, scaled), 0.0, 1.0);
  falloff *= falloff;
  float ground = smoothstep(0.2, 0.75, normal.z);
  float wall = 0.12 * (1.0 - abs(normal.z)) * clamp(1.0 - length(delta.xy) / 3.0, 0.0, 1.0);
  float surface = max(ground, wall);
  float view_depth = pc.u_fog.w / (depth - pc.u_fog.z);
  float fog = clamp((pc.u_fog.y - view_depth) * pc.u_fog.x, 0.0, 1.0);
  o = vec4(v_colour.rgb * falloff * fog * surface, 0.0);
}
)";

bool vulkanize_vertex(std::string& src, std::string& log) {
    size_t at = src.find(kGlDepthRemap);
    if (at == std::string::npos) {
        log += "vertex epilogue lacks the GL z-remap (generator changed?); ";
        return false;
    }
    src.replace(at, std::string(kGlDepthRemap).size(), kVkDepthDirect);
    // Native BGRA vertex format: strip the GLES ".zyxw" fixup (ff.cpp:1122).
    // Only the generator emits "ma_aN.zyxw" tokens.
    for (size_t p = 0; (p = src.find(".zyxw", p)) != std::string::npos;) {
        size_t start = p;
        while (start > 0 && (std::isalnum(static_cast<unsigned char>(src[start - 1])) || src[start - 1] == '_' ||
                             src[start - 1] == '.')) {
            --start;
        }
        std::string_view token(src.data() + start, p - start);
        // Expect "ma_a<N>"; anything else is a generator change: bail.
        if (token.size() < 5 || token.substr(0, 4) != "ma_a") {
            log += "unexpected .zyxw use outside a vertex input; ";
            return false;
        }
        src.erase(p, 5);
    }
    return move_samplers_to_set1(src, log);
}

bool vulkanize_fragment(std::string& src, std::string& log) { return move_samplers_to_set1(src, log); }

bool compile_stage(bool vertex, const std::string& source, const char* name, std::vector<uint32_t>& spv,
                   std::string& log) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
    options.SetSourceLanguage(shaderc_source_language_glsl);
    options.SetOptimizationLevel(shaderc_optimization_level_performance);
    shaderc_shader_kind kind = vertex ? shaderc_vertex_shader : shaderc_fragment_shader;
    shaderc::SpvCompilationResult result = compiler.CompileGlslToSpv(source, kind, name, options);
    if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
        log += result.GetErrorMessage();
        return false;
    }
    spv.assign(result.cbegin(), result.cend());
    return true;
}

uint64_t spirv_key(const std::string& driver, bool vertex, const std::string& vulkanized) {
    uint64_t h = fnv(driver.data(), driver.size());
    auto mix = [&](uint64_t w) {
        h ^= w + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    mix(kVkSpirvCacheVersion * 0x9e3779b97f4a7c15ull + (vertex ? 1 : 2));
    mix(fnv(vulkanized.data(), vulkanized.size()));
    return h;
}

namespace {

std::string spirv_path(const std::string& dir, uint64_t key) {
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.spv", static_cast<unsigned long long>(key));
    return (std::filesystem::path(dir) / name).string();
}

}  // namespace

bool load_spirv(const std::string& dir, uint64_t key, std::vector<uint32_t>& spv) {
    if (dir.empty()) {
        return false;
    }
    FILE* f = std::fopen(spirv_path(dir, key).c_str(), "rb");
    if (!f) {
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0 || size % 4 != 0 || size > 8 * 1024 * 1024) {
        std::fclose(f);
        return false;
    }
    spv.resize(static_cast<size_t>(size) / 4);
    bool ok = std::fread(spv.data(), 1, static_cast<size_t>(size), f) == static_cast<size_t>(size);
    std::fclose(f);
    // SPIR-V magic, and the target version is a multiple of a word.
    if (!ok || spv.empty() || spv[0] != 0x07230203u) {
        spv.clear();
        return false;
    }
    return true;
}

bool store_spirv(const std::string& dir, uint64_t key, const std::vector<uint32_t>& spv) {
    if (dir.empty() || spv.empty()) {
        return false;
    }
    std::string tmp = spirv_path(dir, key) + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        return false;
    }
    bool ok = std::fwrite(spv.data(), 4, spv.size(), f) == spv.size();
    ok = std::fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) {
        std::filesystem::rename(tmp, spirv_path(dir, key), ec);
    }
    return ok && !ec;
}

uint64_t program_hash(const std::string& driver, const std::string& vs, const std::string& fs) {
    uint64_t h = fnv(driver.data(), driver.size());
    auto mix = [&](const std::string& s) {
        h ^= fnv(s.data(), s.size()) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    mix(std::to_string(kVkSpirvCacheVersion));
    mix(vs);
    mix(fs);
    return h;
}

}  // namespace ma::gfx::vk
