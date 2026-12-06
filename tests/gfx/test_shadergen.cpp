// Platform-independent checks of the D3D9 shader generators (ff.cpp,
// sm.cpp, sm_msl.cpp) on Linux, where no Metal compiler exists.
//
//   --dump-msl DIR   write the MSL of every corpus key to DIR/NNN.metal
//                    (used to prove the macOS output is byte-identical
//                    across generator refactors: dump before and after, diff)
//   --check-glsl     generate the GLSL ES 3.20 pair of every corpus key and
//                    validate each stage with glslangValidator (exit 77 when
//                    the validator is not installed)
//
// The corpus covers fixed-function keys (texture-stage ops, fog modes, alpha
// tests, lights, texgen, pretransformed and declaration layouts) and the
// vs_2_x / ps_1_x / ps_2_0 programs from tests/gfx/test_gfx.cpp.
#include "gfx/d3d9_defs.hpp"
#include "gfx/ff.hpp"
#include "gfx/sm.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace ma::gfx;
namespace D = ma::gfx::d3d;
namespace fs = std::filesystem;

std::array<uint16_t, kMaxStreams> stride0(uint16_t s) {
    std::array<uint16_t, kMaxStreams> a{};
    a[0] = s;
    return a;
}

std::array<TextureKind, kMaxStages> textures(std::initializer_list<TextureKind> kinds) {
    std::array<TextureKind, kMaxStages> a{};
    unsigned i = 0;
    for (auto k : kinds) {
        a[i++] = k;
    }
    return a;
}

namespace tok {
using ma::gfx::sm::Reg;
uint32_t ins(uint16_t opcode, uint32_t len, uint32_t control = 0) { return opcode | (control << 16) | (len << 24); }
uint32_t reg_bits(Reg r) {
    uint32_t t = static_cast<uint32_t>(r);
    return ((t & 7) << 28) | ((t & 0x18) << 8);
}
uint32_t dst(Reg r, uint32_t num, uint32_t mask = 0xf, uint32_t mods = 0) {
    return 0x80000000u | reg_bits(r) | (mask << 16) | (mods << 20) | num;
}
uint32_t src(Reg r, uint32_t num, uint32_t swizzle = 0xe4, uint32_t mod = 0, bool rel = false) {
    return 0x80000000u | reg_bits(r) | (swizzle << 16) | (mod << 24) | (rel ? 1u << 13 : 0) | num;
}
uint32_t usage(uint32_t u, uint32_t index = 0) { return 0x80000000u | u | (index << 16); }
constexpr uint32_t kXXXX = 0x00;
constexpr uint32_t kYYYY = 0x55;
constexpr uint32_t kWWWW = 0xff;
}

std::shared_ptr<const sm::Program> register_tokens(std::vector<uint32_t> t) {
    uint64_t h = hash_bytes(t.data(), t.size() * 4);
    auto p = std::make_shared<sm::Program>(sm::parse(t, h));
    sm::register_program(p);
    return p;
}

// Same programs as tests/gfx/test_gfx.cpp (skin_vs, combine_ps).
std::shared_ptr<const sm::Program> skin_vs() {
    using namespace tok;
    namespace o = ma::gfx::sm::op;
    return register_tokens({
        0xfffe0201,
        ins(o::dcl, 2), usage(D::declusage::position), dst(Reg::input, 0),
        ins(o::dcl, 2), usage(D::declusage::blendweight), dst(Reg::input, 1),
        ins(o::dcl, 2), usage(D::declusage::blendindices), dst(Reg::input, 2),
        ins(o::dcl, 2), usage(D::declusage::normal), dst(Reg::input, 3),
        ins(o::dcl, 2), usage(D::declusage::texcoord), dst(Reg::input, 5),
        ins(o::def, 5), dst(Reg::constant, 30), std::bit_cast<uint32_t>(0.5f), 0, 0, std::bit_cast<uint32_t>(1.0f),
        ins(o::mova, 2), dst(Reg::addr, 0, 0x3), src(Reg::input, 2),
        ins(o::mul, 4), dst(Reg::temp, 8), src(Reg::input, 1, kXXXX), src(Reg::constant, 8, 0xe4, 0, true), 0x80000000u | (3u << 28) | (0u << 16),
        ins(o::mul, 4), dst(Reg::temp, 9), src(Reg::input, 1, kXXXX), src(Reg::constant, 9, 0xe4, 0, true), 0x80000000u | (3u << 28) | (0u << 16),
        ins(o::mul, 4), dst(Reg::temp, 10), src(Reg::input, 1, kXXXX), src(Reg::constant, 10, 0xe4, 0, true), 0x80000000u | (3u << 28) | (1u << 16),
        ins(o::m4x3, 3), dst(Reg::temp, 3, 0x7), src(Reg::input, 0), src(Reg::temp, 8),
        ins(o::m3x3, 4), dst(Reg::temp, 5, 0x7), src(Reg::input, 3), src(Reg::constant, 8, 0xe4, 0, true), 0x80000000u | (3u << 28),
        ins(o::mov, 2), dst(Reg::temp, 3, 0x8), src(Reg::input, 0),
        ins(o::m4x4, 3), dst(Reg::rastout, 0), src(Reg::temp, 3), src(Reg::constant, 0),
        ins(o::dp4, 3), dst(Reg::temp, 0, 0x8), src(Reg::temp, 3), src(Reg::constant, 3),
        ins(o::mad, 4), dst(Reg::rastout, 1), src(Reg::temp, 0, kWWWW), src(Reg::constant, 7, kXXXX), src(Reg::constant, 7, kYYYY),
        ins(o::rsq, 2), dst(Reg::temp, 5, 0x8), src(Reg::temp, 5, kWWWW),
        ins(o::max, 3), dst(Reg::temp, 6, 0x1), src(Reg::constant, 30, kWWWW), src(Reg::temp, 5, kXXXX, ma::gfx::sm::srcmod::neg),
        ins(o::mad, 4), dst(Reg::attrout, 0), src(Reg::constant, 6), src(Reg::temp, 6, kXXXX), src(Reg::constant, 4),
        ins(o::mov, 2), dst(Reg::output, 0, 0x3), src(Reg::input, 5),
        0x0000ffff,
    });
}

std::shared_ptr<const sm::Program> combine_ps() {
    using namespace tok;
    namespace o = ma::gfx::sm::op;
    return register_tokens({
        0xffff0101,
        ins(o::tex, 0), dst(Reg::addr, 0),
        ins(o::tex, 0), dst(Reg::addr, 1),
        ins(o::mul, 0), dst(Reg::temp, 0, 0x7), src(Reg::addr, 0), src(Reg::addr, 0, kWWWW, ma::gfx::sm::srcmod::comp),
        ins(o::mov, 0) | (1u << 30), dst(Reg::temp, 0, 0x8), src(Reg::addr, 0, kWWWW),
        ins(o::mul, 0), dst(Reg::temp, 0), src(Reg::temp, 0), src(Reg::input, 0),
        ins(o::mul, 0), dst(Reg::temp, 1), src(Reg::addr, 1), src(Reg::addr, 1, kWWWW),
        ins(o::mad, 0), dst(Reg::temp, 0, 0x7), src(Reg::temp, 1), src(Reg::constant, 0), src(Reg::temp, 0),
        // ps_1_x pow: exercises the GLSL-only pow(0,0) NaN guard.
        ins(o::pow, 0), dst(Reg::temp, 2), src(Reg::temp, 0), src(Reg::temp, 1),
        ins(o::mov, 0), dst(Reg::colorout, 0), src(Reg::temp, 2),
        0x0000ffff,
    });
}

// ps_2_0 exercising the instructions whose MSL needs vector comparisons,
// texkill, projected sampling and bias (cmp, cnd-free 2.0 forms, slt/sge
// live in the vertex path below).
std::shared_ptr<const sm::Program> compare_ps20() {
    using namespace tok;
    namespace o = ma::gfx::sm::op;
    return register_tokens({
        0xffff0200,
        ins(o::dcl, 2), 0x80000000u, dst(Reg::addr, 0),
        ins(o::dcl, 2), 0x90000000u, dst(Reg::sampler, 0),
        ins(o::def, 5), dst(Reg::constant, 5), std::bit_cast<uint32_t>(0.5f), std::bit_cast<uint32_t>(-1.0f),
        std::bit_cast<uint32_t>(2.0f), 0x7f800000u,
        ins(o::tex, 3, 1), dst(Reg::temp, 0), src(Reg::addr, 0), src(Reg::sampler, 0),
        ins(o::tex, 3, 2), dst(Reg::temp, 1), src(Reg::addr, 0), src(Reg::sampler, 0),
        ins(o::cmp, 4), dst(Reg::temp, 2), src(Reg::temp, 0), src(Reg::temp, 1), src(Reg::constant, 5),
        ins(o::texkill, 1), dst(Reg::temp, 2),
        ins(o::dp2add, 4), dst(Reg::temp, 3, 0x1), src(Reg::temp, 0), src(Reg::temp, 1), src(Reg::constant, 5),
        ins(o::mov, 2), dst(Reg::colorout, 0), src(Reg::temp, 2),
        0x0000ffff,
    });
}

// vs_1_1 with slt/sge/expp/logp/lit/frc and a loop over an integer constant.
std::shared_ptr<const sm::Program> math_vs() {
    using namespace tok;
    namespace o = ma::gfx::sm::op;
    return register_tokens({
        0xfffe0101,
        ins(o::dcl, 2), usage(D::declusage::position), dst(Reg::input, 0),
        ins(o::dcl, 2), usage(D::declusage::color), dst(Reg::input, 1),
        ins(o::m4x4, 3), dst(Reg::rastout, 0), src(Reg::input, 0), src(Reg::constant, 0),
        ins(o::slt, 3), dst(Reg::temp, 0), src(Reg::input, 1), src(Reg::constant, 4),
        ins(o::sge, 3), dst(Reg::temp, 1), src(Reg::input, 1), src(Reg::constant, 4),
        ins(o::expp, 2), dst(Reg::temp, 2), src(Reg::temp, 0, kWWWW),
        ins(o::logp, 2), dst(Reg::temp, 3), src(Reg::temp, 1, kWWWW),
        ins(o::lit, 2), dst(Reg::temp, 4), src(Reg::temp, 2),
        ins(o::frc, 2), dst(Reg::temp, 5), src(Reg::temp, 3),
        ins(o::add, 3), dst(Reg::attrout, 0), src(Reg::temp, 4), src(Reg::temp, 5),
        ins(o::mov, 2), dst(Reg::attrout, 1), src(Reg::temp, 0, kYYYY),
        0x0000ffff,
    });
}

std::vector<ShaderKey> corpus() {
    std::vector<ShaderKey> keys;
    FixedFunctionState s;
    reset_state(s);
    VertexLayout im2d = layout_from_fvf(D::fvf::xyzrhw | D::fvf::diffuse | (1u << D::fvf::texcount_shift));
    keys.push_back(build_pipeline_key(s, im2d, stride0(28), textures({TextureKind::tex2d}), true, true).shader);
    keys.push_back(build_pipeline_key(s, im2d, stride0(28), textures({}), true, false).shader);

    // Texture-stage operations, one per key, on a 2D layout.
    const uint8_t ops[] = {D::top::selectarg1, D::top::selectarg2, D::top::modulate, D::top::modulate2x,
                           D::top::modulate4x, D::top::add, D::top::addsigned, D::top::addsigned2x,
                           D::top::subtract, D::top::addsmooth, D::top::blenddiffusealpha,
                           D::top::blendtexturealpha, D::top::blendfactoralpha, D::top::blendtexturealphapm,
                           D::top::blendcurrentalpha, D::top::premodulate, D::top::modulatealpha_addcolor,
                           D::top::modulatecolor_addalpha, D::top::modulateinvalpha_addcolor,
                           D::top::modulateinvcolor_addalpha, D::top::dotproduct3, D::top::multiplyadd,
                           D::top::lerp};
    for (uint8_t op : ops) {
        FixedFunctionState t;
        reset_state(t);
        t.tss[0][D::tss::colorop] = op;
        t.tss[0][D::tss::alphaop] = op == D::top::dotproduct3 ? D::top::modulate : op;
        t.tss[0][D::tss::colorarg0] = D::ta::tfactor | D::ta::alphareplicate;
        t.tss[1][D::tss::colorop] = D::top::modulate;
        t.tss[1][D::tss::colorarg1] = D::ta::current | D::ta::complement;
        t.tss[1][D::tss::colorarg2] = D::ta::constant;
        keys.push_back(build_pipeline_key(t, im2d, stride0(28), textures({TextureKind::tex2d, TextureKind::tex2d}),
                                          true, true)
                           .shader);
    }

    // Fog modes x alpha functions on a lit, transformed layout.
    VertexLayout lit = layout_from_fvf(D::fvf::xyz | D::fvf::normal | D::fvf::diffuse | D::fvf::specular |
                                       (2u << D::fvf::texcount_shift));
    const uint32_t fogs[] = {D::fog::none, D::fog::exp, D::fog::exp2, D::fog::linear};
    for (uint32_t fog : fogs) {
        for (uint8_t func = D::cmp::never; func <= D::cmp::always; ++func) {
            FixedFunctionState t;
            reset_state(t);
            t.rs[D::rs::fogenable] = fog != D::fog::none;
            t.rs[D::rs::fogtablemode] = fog;
            t.rs[D::rs::rangefogenable] = func & 1;
            t.rs[D::rs::alphatestenable] = 1;
            t.rs[D::rs::alphafunc] = func;
            keys.push_back(build_pipeline_key(t, lit, stride0(48), textures({TextureKind::tex2d}), true, true).shader);
        }
    }

    // Lights, materials from vertex colors, specular, texgen and transforms.
    {
        FixedFunctionState t;
        reset_state(t);
        t.rs[D::rs::specularenable] = 1;
        t.rs[D::rs::localviewer] = 1;
        t.rs[D::rs::normalizenormals] = 1;
        t.rs[D::rs::colorvertex] = 1;
        t.rs[D::rs::diffusematerialsource] = 1;
        t.rs[D::rs::ambientmaterialsource] = 2;
        t.light_enabled[0] = t.light_enabled[1] = t.light_enabled[2] = 1;
        t.lights[0].type = D::light::directional;
        t.lights[1].type = D::light::point;
        t.lights[2].type = D::light::spot;
        t.tss[0][D::tss::texcoordindex] = D::tci::cameraspacereflectionvector;
        t.tss[0][D::tss::texturetransformflags] = 3 | D::ttff::projected;
        t.tss[1][D::tss::texcoordindex] = D::tci::cameraspaceposition | 1;
        t.tss[1][D::tss::texturetransformflags] = 2;
        t.tss[1][D::tss::colorop] = D::top::lerp;
        t.tss[1][D::tss::colorarg0] = D::ta::tfactor | D::ta::alphareplicate;
        t.tss[1][D::tss::resultarg] = D::ta::temp;
        t.tss[2][D::tss::colorop] = D::top::dotproduct3;
        t.tss[2][D::tss::colorarg1] = D::ta::temp;
        t.tss[2][D::tss::colorarg2] = D::ta::specular;
        keys.push_back(build_pipeline_key(t, lit, stride0(48), textures({TextureKind::cube, TextureKind::tex2d}), true,
                                          true)
                           .shader);
        t.tss[0][D::tss::texcoordindex] = D::tci::cameraspacenormal;
        keys.push_back(build_pipeline_key(t, lit, stride0(48), textures({TextureKind::tex2d, TextureKind::tex2d}),
                                          true, true)
                           .shader);
    }

    // Declaration with integer, half and packed inputs.
    const uint8_t decl[] = {
        0, 0, 0, 0,  D::decltype_::short4,  0, D::declusage::position, 0,
        0, 0, 8, 0,  D::decltype_::ubyte4,  0, D::declusage::texcoord, 0,
        0, 0, 12, 0, D::decltype_::short2,  0, D::declusage::texcoord, 1,
        0, 0, 16, 0, D::decltype_::float16_2, 0, D::declusage::normal, 0,
        0, 0, 20, 0, D::decltype_::udec3,   0, D::declusage::color,    0,
        0xff, 0, 0, 0, D::decltype_::unused, 0, 0,                     0,
    };
    {
        FixedFunctionState t;
        reset_state(t);
        t.rs[D::rs::lighting] = 0;
        t.tss[0][D::tss::texcoordindex] = 1;
        keys.push_back(build_pipeline_key(t, layout_from_declaration(decl), stride0(24), textures({TextureKind::tex2d}),
                                          true, false)
                           .shader);
    }

    // Programmable keys (same combinations as test_gfx.cpp test_shader_msl).
    auto vs = skin_vs();
    auto ps = combine_ps();
    auto ps20 = compare_ps20();
    auto mvs = math_vs();
    const uint8_t skin_decl[] = {
        0, 0, 0,  0, D::decltype_::float3, 0, D::declusage::position,     0,
        0, 0, 12, 0, D::decltype_::float3, 0, D::declusage::blendweight,  0,
        0, 0, 24, 0, D::decltype_::ubyte4, 0, D::declusage::blendindices, 0,
        0, 0, 28, 0, D::decltype_::float3, 0, D::declusage::normal,       0,
        0, 0, 40, 0, D::decltype_::float2, 0, D::declusage::texcoord,     0,
        0xff, 0, 0, 0, D::decltype_::unused, 0, 0,                        0,
    };
    VertexLayout skin = layout_from_declaration(skin_decl);
    FixedFunctionState p;
    reset_state(p);
    p.rs[D::rs::fogenable] = 1;
    p.rs[D::rs::alphatestenable] = 1;
    p.rs[D::rs::alphafunc] = D::cmp::greater;
    VertexLayout lit3 = layout_from_fvf(D::fvf::xyz | D::fvf::normal | D::fvf::diffuse | (2u << D::fvf::texcount_shift));
    auto two = textures({TextureKind::tex2d, TextureKind::cube});
    keys.push_back(build_pipeline_key(p, skin, stride0(48), textures({TextureKind::tex2d}), true, true, vs.get(), nullptr).shader);
    keys.push_back(build_pipeline_key(p, lit3, stride0(40), two, true, true, nullptr, ps.get()).shader);
    keys.push_back(build_pipeline_key(p, skin, stride0(48), two, true, true, vs.get(), ps.get()).shader);
    keys.push_back(build_pipeline_key(p, lit3, stride0(40), textures({}), true, false, nullptr, ps.get()).shader);
    keys.push_back(build_pipeline_key(p, lit3, stride0(40), textures({TextureKind::tex2d}), true, true, nullptr, ps20.get()).shader);
    VertexLayout colored = layout_from_fvf(D::fvf::xyz | D::fvf::diffuse);
    keys.push_back(build_pipeline_key(p, colored, stride0(16), textures({}), true, true, mvs.get(), nullptr).shader);
    return keys;
}

int run(const std::vector<std::string>& argv) {
    std::vector<char*> raw;
    for (const auto& a : argv) {
        raw.push_back(const_cast<char*>(a.c_str()));
    }
    raw.push_back(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        execvp(raw[0], raw.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

bool validator_present() { return run({"sh", "-c", "command -v glslangValidator >/dev/null"}) == 0; }

}

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "";
    auto keys = corpus();
    if (mode == "--dump-msl" && argc > 2) {
        fs::path dir = argv[2];
        fs::create_directories(dir);
        unsigned empty = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            std::string src = generate_msl(keys[i]);
            empty += src.empty();
            std::ofstream(dir / std::format("{:03}.metal", i)) << src;
        }
        std::printf("test_shadergen: %zu MSL keys written to %s (%u empty)\n", keys.size(), dir.c_str(), empty);
        return empty == 0 ? 0 : 1;
    }
    if (mode == "--check-pow-guard") {
        // pow(0, 0) is undefined in GLSL ES (NaN on Adreno) but 1.0 in MSL.
        // Only the two fixed-function lighting expressions are rewritten;
        // MSL must stay byte-identical. The programmable-shader `lit` pow is
        // out of scope: its generated ternary already requires base > 0.0.
        const std::array<std::string, 2> exprs = {
            "pow(max(dot(N, H), 0.0), u.mat_power.x)",
            "pow(max((rho - L.p1.z) / max(L.p1.y - L.p1.z, 1e-6), 0.0), L.p0.y)"};
        unsigned checked = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            std::string msl = generate_msl(keys[i]);
            GlslSources g = generate_glsl(keys[i]);
            for (const std::string& expr : exprs) {
                if (msl.find(expr) == std::string::npos) {
                    continue;
                }
                ++checked;
                if (g.vertex.find("== 0.0 ? 1.0 : " + expr) == std::string::npos) {
                    std::printf("FAIL key %zu: GLSL missing pow(0,0) guard\n", i);
                    return 1;
                }
                if (msl.find("== 0.0 ? 1.0 : " + expr) != std::string::npos) {
                    std::printf("FAIL key %zu: MSL generator changed (macOS regression)\n", i);
                    return 1;
                }
            }
        }
        if (checked == 0) {
            std::printf("FAIL: corpus has no fixed-function pow() key to check\n");
            return 1;
        }
        // The programmable op::pow twin must be guarded in GLSL only too.
        unsigned programmable = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            std::string msl = generate_msl(keys[i]);
            if (msl.find("pow(abs(") == std::string::npos) {
                continue;
            }
            GlslSources g = generate_glsl(keys[i]);
            ++programmable;
            if (g.fragment.find("pow(max(abs(") == std::string::npos) {
                std::printf("FAIL key %zu: programmable pow(0,0) unguarded in GLSL\n", i);
                return 1;
            }
            if (msl.find("pow(max(abs(") != std::string::npos) {
                std::printf("FAIL key %zu: MSL changed (macOS regression)\n", i);
                return 1;
            }
        }
        if (programmable == 0) {
            std::printf("FAIL: corpus has no programmable pow() key to check\n");
            return 1;
        }
        std::printf("test_shadergen: pow(0,0) guard in %u FF + %u SM expressions; MSL unchanged\n", checked,
                    programmable);
        return 0;
    }
    if (mode == "--check-glsl") {
        if (!validator_present()) {
            std::printf("test_shadergen: glslangValidator not installed, GLSL validation skipped\n");
            return 77;
        }
        fs::path dir = fs::temp_directory_path() / std::format("ma_glsl_{}", getpid());
        fs::create_directories(dir);
        unsigned failures = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            GlslSources g = generate_glsl(keys[i]);
            if (g.vertex.empty() || g.fragment.empty()) {
                std::printf("FAIL key %zu: GLSL generation returned nothing\n", i);
                ++failures;
                continue;
            }
            // Every vertex shader must reject non-finite clip coordinates:
            // Adreno otherwise rasterises a corrupt UP vertex as a huge wedge.
            if (g.vertex.find("isnan(o.pos)") == std::string::npos) {
                std::printf("FAIL key %zu: vertex shader missing non-finite position guard\n", i);
                ++failures;
            }
            // glslang accepts `#define name() body`, the Adreno 6xx driver
            // does not (it expands it as an object-like macro): forbid it.
            for (const std::string* src : {&g.vertex, &g.fragment}) {
                if (src->find("() ") != std::string::npos && src->find("#define") != std::string::npos) {
                    for (size_t at = src->find("#define"); at != std::string::npos; at = src->find("#define", at + 1)) {
                        std::string line = src->substr(at, src->find('\n', at) - at);
                        auto name_end = line.find_first_of(" (", 8);
                        if (name_end != std::string::npos && line.compare(name_end, 2, "()") == 0) {
                            std::printf("FAIL key %zu: empty function-like macro: %s\n", i, line.c_str());
                            ++failures;
                        }
                    }
                }
            }
            fs::path v = dir / std::format("{:03}.vert", i);
            fs::path f = dir / std::format("{:03}.frag", i);
            std::ofstream(v) << g.vertex;
            std::ofstream(f) << g.fragment;
            for (const auto& file : {v, f}) {
                if (run({"glslangValidator", "-s", file.string()}) != 0) {
                    std::printf("FAIL key %zu: %s does not validate (rerun: glslangValidator %s)\n", i,
                                file.filename().c_str(), file.c_str());
                    ++failures;
                }
            }
        }
        if (failures == 0) {
            fs::remove_all(dir);
        }
        std::printf("test_shadergen: %zu keys, %u GLSL failures\n", keys.size(), failures);
        return failures == 0 ? 0 : 1;
    }
    std::fprintf(stderr, "usage: test_shadergen --dump-msl DIR | --check-glsl\n");
    return 64;
}
