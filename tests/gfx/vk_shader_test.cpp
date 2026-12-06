// Vulkan shader-path test: epilogue rewrite, stage compile, disk cache.
//
// No Vulkan device needed: shaderc compiles GLSL ES to SPIR-V on the CPU,
// exactly like the runtime path in host/src/gfx/vk/vk_shader.cpp. Runs on
// Linux and (via the fragment) anywhere shaderc is available.
#include "check.hpp"

#include "gfx/ff.hpp"
#include "gfx/vk/vk_shader.hpp"

#include <filesystem>
#include <string>

using namespace ma::gfx;
using namespace ma::gfx::vk;

namespace {

void test_vertex_epilogue() {
    std::string vs = "void main() {\n  gl_Position = bad_pos ? float4(2.0, 2.0, 2.0, 1.0)\n"
                     "                       : float4(o.pos.x, -o.pos.y, 2.0 * o.pos.z - o.pos.w, o.pos.w);\n}\n"
                     "  vi.a0 = ma_a0.zyxw;\n"
                     "layout(binding = 2) uniform highp sampler2D tex2;\n";
    std::string log;
    CHECK(vulkanize_vertex(vs, log));
    CHECK(vs.find("2.0 * o.pos.z") == std::string::npos);  // GL z-remap gone
    CHECK(vs.find("o.pos.z, o.pos.w") != std::string::npos);  // direct D3D [0,1] z
    CHECK(vs.find("-o.pos.y") != std::string::npos);  // y-mirror kept
    CHECK(vs.find(".zyxw") == std::string::npos);  // native BGRA needs no swizzle
    CHECK(vs.find("ma_a0;") != std::string::npos);
    CHECK(vs.find("layout(set = 1, binding = 2) uniform highp sampler2D tex2;") != std::string::npos);
}

void test_vertex_epilogue_rejects_drift() {
    // A generator change that drops the epilogue must fail loudly, never
    // render wrong depth silently.
    std::string vs = "void main() { gl_Position = vec4(1.0); }\n";
    std::string log;
    CHECK(!vulkanize_vertex(vs, log));
    CHECK(!log.empty());
    // A .zyxw outside a vertex input is a generator change too.
    std::string vs2 = "float4(o.pos.x, -o.pos.y, 2.0 * o.pos.z - o.pos.w, o.pos.w)\nfoo.zyxw\n";
    CHECK(!vulkanize_vertex(vs2, log));
}

void test_fragment_sampler_set() {
    std::string fs = "layout(binding = 0) uniform highp sampler2D tex0;\n"
                     "layout(binding = 3) uniform highp samplerCube tex3;\n"
                     "layout(std140, binding = 2) uniform FSUB { vec4 x; } u;\n"
                     "void main() {}\n";
    std::string log;
    CHECK(vulkanize_fragment(fs, log));
    CHECK(fs.find("layout(set = 1, binding = 0) uniform highp sampler2D tex0;") != std::string::npos);
    CHECK(fs.find("layout(set = 1, binding = 3) uniform highp samplerCube tex3;") != std::string::npos);
    CHECK(fs.find("layout(std140, binding = 2) uniform FSUB") != std::string::npos);  // UBO stays set 0
}

PipelineKey test_key() {
    FixedFunctionState s{};
    reset_state(s);
    VertexLayout layout{};
    layout.elements[0] = {0, d3d::decltype_::float3, d3d::declusage::position, 0, 0, 0};
    layout.elements[1] = {0, d3d::decltype_::float2, d3d::declusage::texcoord, 0, 12, 0};
    layout.elements[2] = {0, d3d::decltype_::d3dcolor, d3d::declusage::color, 0, 20, 0};
    layout.count = 3;
    std::array<uint16_t, kMaxStreams> strides{};
    strides[0] = 24;
    std::array<TextureKind, kMaxStages> textures{};
    textures[0] = TextureKind::tex2d;
    PipelineKey key = build_pipeline_key(s, layout, strides, textures, true, true);
    key.shader.stages[0].texture = static_cast<uint8_t>(TextureKind::tex2d);
    key.shader.stage_count = 1;
    return key;
}

void test_real_shaders_compile() {
    PipelineKey key = test_key();
    GlslSources src = generate_glsl(key.shader);
    CHECK(!src.vertex.empty());
    CHECK(!src.fragment.empty());
    std::string log;
    std::string vs = src.vertex;
    std::string fs = src.fragment;
    CHECK(vulkanize_vertex(vs, log));
    CHECK(vulkanize_fragment(fs, log));
    std::vector<uint32_t> vspv;
    std::vector<uint32_t> fspv;
    CHECK(compile_stage(true, vs, "test_vs", vspv, log));
    CHECK(compile_stage(false, fs, "test_fs", fspv, log));
    if (!log.empty()) {
        std::fprintf(stderr, "shader log: %s\n", log.c_str());
    }
    CHECK(!vspv.empty() && vspv[0] == 0x07230203u);
    CHECK(!fspv.empty() && fspv[0] == 0x07230203u);
}

void test_native_aux_shaders_compile() {
    std::string log;
    std::vector<uint32_t> spv;
    CHECK(compile_stage(true, kVkQuadVs, "quad_vs", spv, log));
    CHECK(!spv.empty());
    spv.clear();
    CHECK(compile_stage(false, kVkQuadFs, "quad_fs", spv, log));
    CHECK(!spv.empty());
    spv.clear();
    CHECK(compile_stage(true, kVkPoolVs, "pool_vs", spv, log));
    CHECK(!spv.empty());
    spv.clear();
    CHECK(compile_stage(false, kVkPoolFs, "pool_fs", spv, log));
    CHECK(!spv.empty());
}

void test_spirv_cache_roundtrip() {
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "vk_shader_test_cache";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::string driver = "test-driver|1";
    uint64_t k = spirv_key(driver, true, "vulkanized-source");
    CHECK(k == spirv_key(driver, true, "vulkanized-source"));
    CHECK(k != spirv_key(driver, false, "vulkanized-source"));
    CHECK(k != spirv_key(driver, true, "other-source"));
    CHECK(k != spirv_key("other-driver", true, "vulkanized-source"));
    std::vector<uint32_t> spv;
    CHECK(!load_spirv(dir.string(), 0x1234, spv));  // miss
    std::vector<uint32_t> want = {0x07230203u, 0x00010000u, 0xdeadbeefu};
    CHECK(store_spirv(dir.string(), k, want));
    CHECK(load_spirv(dir.string(), k, spv));
    CHECK(spv == want);
    CHECK(program_hash(driver, "a", "b") == program_hash(driver, "a", "b"));
    CHECK(program_hash(driver, "a", "b") != program_hash(driver, "a", "c"));
    std::filesystem::remove_all(dir, ec);
}

}  // namespace

int main() {
    test_vertex_epilogue();
    test_vertex_epilogue_rejects_drift();
    test_fragment_sampler_set();
    test_real_shaders_compile();
    test_native_aux_shaders_compile();
    test_spirv_cache_roundtrip();
    return ma::test::finish("vk_shader_test");
}
