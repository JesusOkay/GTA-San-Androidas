// UPSCALE (render-scale + HUD split) unit tests: phase detector driven by
// recorded [DRAW]-like sequences (f1921 tail from glitch-hunt.log), viewport/
// scissor scaling math, preset tables, and glslangValidator on every shader.
#include "check.hpp"

#include "gfx/post.hpp"
#include "gfx/upscale_shaders.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ma::gfx::upscale;
namespace fs = std::filesystem;

namespace {

// Trace-draw fields the d3d9 hook uses (subset of the [DRAW] line).
// NOTE: "depth=N" in the trace means a depth surface is bound, NOT the depth
// test; the test flag is parsed from "z=T/W/F" (depth_test/depth_write/func).
struct TraceDraw {
    bool pre = false;
    bool depth_test = false;
    uint32_t tex_w = 0;
    uint32_t tex_h = 0;
    unsigned src_blend = 0;
    unsigned dst_blend = 0;
};

// Minimal parse of the recorded format: "... z=T/W/F ... tex0=WxH ...
// blend=E S/D ... pre=P ...".
bool parse_trace(const std::string& line, TraceDraw& out) {
    auto num = [&](const char* key, unsigned& v) -> bool {
        const char* p = std::strstr(line.c_str(), key);
        if (!p) return false;
        return std::sscanf(p + std::strlen(key), "%u", &v) == 1;
    };
    unsigned pre = 0;
    if (!num("pre=", pre)) return false;
    out.pre = pre != 0;
    const char* z = std::strstr(line.c_str(), " z=");
    unsigned zt = 0;
    if (!z || std::sscanf(z + 3, "%u", &zt) != 1) return false;
    out.depth_test = zt != 0;
    const char* t = std::strstr(line.c_str(), "tex0=");
    if (!t) return false;
    if (std::sscanf(t + 5, "%ux%u", &out.tex_w, &out.tex_h) != 2) return false;
    const char* b = std::strstr(line.c_str(), "blend=");
    if (!b) return false;
    unsigned en = 0;
    if (std::sscanf(b + 6, "%u %u/%u", &en, &out.src_blend, &out.dst_blend) != 3) return false;
    (void)en;
    return true;
}

// Recorded f1921 tail (docs/audit3/01-rtt-copy.md §1): last world draw, two
// fullscreen additive copy quads, then HUD. Verbatim from glitch-hunt.log.
const char* kF1921Tail[] = {
    "[DRAW] f1921 #468946 prim=5 n=97 idx=1 rt=1280x720 depth=1 vs=0 ps=0 stages=1 tex0=32x32 blend=1 5/6 op1 a:5/6 op1 "
    "mask=f z=1/0/f4 st=0 ref=1 rm=ff wm=ff F(1,1,1,f8) B(1,1,1,f8) cull=2 bias=0/0 pre=0 light=1 fog=0/0 at=7",
    "[DRAW] f1921 #468947 prim=4 n=6 idx=1 rt=1280x720 depth=1 vs=0 ps=0 stages=1 tex0=2048x1024 blend=1 5/2 op1 a:5/2 "
    "op1 mask=f z=0/0/f8 st=0 ref=1 rm=ff wm=ff F(1,1,1,f8) B(1,1,1,f8) cull=2 bias=0/0 pre=1 light=0 fog=0/0 at=7",
    "[DRAW] f1921 #468948 prim=4 n=6 idx=1 rt=1280x720 depth=1 vs=0 ps=0 stages=1 tex0=2048x1024 blend=1 5/2 op1 a:5/2 "
    "op1 mask=f z=0/0/f8 st=0 ref=1 rm=ff wm=ff F(1,1,1,f8) B(1,1,1,f8) cull=2 bias=0/0 pre=1 light=0 fog=0/0 at=7",
    "[DRAW] f1921 #468949 prim=6 n=4 idx=0 rt=1280x720 depth=1 vs=0 ps=0 stages=1 tex0=0x0 blend=0 0/0 op0 a:0/0 op0 "
    "mask=f z=0/0/f8 st=0 ref=1 rm=ff wm=ff F(1,1,1,f8) B(1,1,1,f8) cull=1 bias=0/0 pre=1 light=0 fog=0/0 at=0",
    "[DRAW] f1921 #468950 prim=4 n=36 idx=1 rt=1280x720 depth=1 vs=0 ps=0 stages=1 tex0=128x128 blend=1 5/6 op1 a:5/6 "
    "op1 mask=f z=0/0/f8 st=0 ref=1 rm=ff wm=ff F(1,1,1,f8) B(1,1,1,f8) cull=1 bias=0/0 pre=1 light=0 fog=0/0 at=7",
};

// Same predicate the d3d9 note_draw hook uses for the copy-quad signature:
// pretransformed depth-off draw sampling the 2048x1024 post-effect texture.
// Blend is deliberately NOT part of it: city scenes emit a third copy quad
// with different blending (audit3 §1) that must still count, not trigger.
bool is_copy_quad(const TraceDraw& t) {
    return t.pre && !t.depth_test && t.tex_w == 2048 && t.tex_h == 1024;
}

void test_split_on_recorded_tail() {
    std::vector<TraceDraw> draws;
    for (const char* line : kF1921Tail) {
        TraceDraw t;
        CHECK(parse_trace(line, t));
        draws.push_back(t);
    }
    CHECK(draws.size() == 5);
    // Sanity on the parse: world draw pre=0 with depth test on, quads match.
    CHECK(!draws[0].pre && draws[0].depth_test);
    CHECK(!draws[1].depth_test && !draws[2].depth_test && !draws[3].depth_test);
    CHECK(is_copy_quad(draws[1]) && is_copy_quad(draws[2]));
    CHECK(!is_copy_quad(draws[3]) && !is_copy_quad(draws[4]));

    SplitDetector det;
    det.note_clear(true, true);  // frame-start backbuffer Clear
    CHECK(det.world());
    // World draw: no HUD.
    CHECK(!det.note_draw(draws[0].pre, draws[0].depth_test, is_copy_quad(draws[0])));
    CHECK(det.world());
    // Copy quads: counted, never trigger.
    CHECK(!det.note_draw(draws[1].pre, draws[1].depth_test, true));
    CHECK(det.copy_quads() == 1 && det.world());
    CHECK(!det.note_draw(draws[2].pre, draws[2].depth_test, true));
    CHECK(det.copy_quads() == 2 && det.world());
    // First HUD draw after the quads: the split.
    CHECK(det.note_draw(draws[3].pre, draws[3].depth_test, false));
    CHECK(det.hud() && !det.world());
    // Later HUD draws: no second trigger.
    CHECK(!det.note_draw(draws[4].pre, draws[4].depth_test, false));
}

void test_split_radar_mask_depth_on() {
    // Device regression (radar map vanished with upscaling on): the radar's
    // circular mask is a pretransformed draw WITH depth test/writes drawn
    // before the tiles. It must start the HUD, or it lands in the low-res
    // world target and the map tiles fail the depth test on the backbuffer.
    SplitDetector det;
    det.note_clear(true, true);
    CHECK(!det.note_draw(false, true, false));  // 3D world draw
    CHECK(!det.note_draw(true, false, true));   // copy quad 1
    CHECK(!det.note_draw(true, false, true));   // copy quad 2
    CHECK(det.note_draw(true, true, false));    // radar mask (depth on) -> split
    CHECK(det.hud() && !det.world());
    // Before the copy quads, depth-on 2D (e.g. world-phase sprites) never splits.
    SplitDetector early;
    early.note_clear(true, true);
    CHECK(!early.note_draw(true, true, false));
    CHECK(early.world());
}

void test_split_finish_condition() {
    // Regression lock for the HUD-split path: after the split fires, world()
    // is already false, so the d3d9 finish guard must accept hud() — checking
    // world() alone skips the upscale AND the present fallback. should_finish
    // is the exact predicate the hook uses.
    CHECK(!should_finish(false, false));
    CHECK(should_finish(true, false));   // present fallback: world open, no HUD
    CHECK(should_finish(false, true));   // HUD split just fired
    SplitDetector det;
    det.note_clear(true, true);
    CHECK(should_finish(det.world(), det.hud()));
    CHECK(!det.note_draw(true, false, true));
    CHECK(!det.note_draw(true, false, true));
    CHECK(det.note_draw(true, false, false));  // split fires here
    CHECK(det.hud() && !det.world());
    CHECK(should_finish(det.world(), det.hud()));  // must still finish
}

void test_split_city_third_quad_and_fallback() {    // City scenes emit a third copy quad with different blending (audit3 §1):
    // same 2048x1024 texture, so it must count, not trigger the split.
    // A pre/depth-off draw with any other texture before 2 quads must not
    // trigger either.
    SplitDetector det;
    det.note_clear(true, true);
    CHECK(!det.note_draw(true, false, false));  // HUD-like, 0 quads: no split
    CHECK(det.world() && !det.hud());
    CHECK(!det.note_draw(true, false, true));  // copy 1
    CHECK(!det.note_draw(true, false, true));  // copy 2
    CHECK(!det.note_draw(true, false, true));  // city 3rd quad: counted
    CHECK(det.copy_quads() == 3 && det.world() && !det.hud());
    CHECK(det.note_draw(true, false, false));  // HUD: split
    CHECK(det.hud());
    // Fallback: HUD start never seen (no quads) -> no signal; the present
    // path upscales instead. Detector must stay in world.
    SplitDetector fb;
    fb.note_clear(true, true);
    CHECK(!fb.note_draw(false, true, false));
    CHECK(fb.world() && !fb.hud());
    fb.reset_frame();
    CHECK(!fb.world());
    // Non-backbuffer / non-full clears never open the world phase.
    SplitDetector aux;
    aux.note_clear(false, true);
    CHECK(!aux.world());
    aux.note_clear(true, false);
    CHECK(!aux.world());
}

void test_viewport_scissor_math() {
    ViewportU32 full{0, 0, 1280, 720};
    CHECK(scale_viewport(full, 0.5f).w == 640 && scale_viewport(full, 0.5f).h == 360);
    ViewportU32 odd{0, 0, 1281, 721};
    ViewportU32 o = scale_viewport(odd, 0.5f);
    CHECK(o.w == 640 || o.w == 641);  // lround, either side of .5 is fine
    CHECK(o.h == 360 || o.h == 361);
    ViewportU32 q = scale_viewport(full, 0.77f);
    CHECK(q.w == 986 && q.h == 554);  // 1280*.77=985.6, 720*.77=554.4
    RectI32 r{0, 0, 1280, 720};
    RectI32 s = scale_rect(r, 0.5f);
    CHECK(s.l == 0 && s.t == 0 && s.r == 640 && s.b == 360);
    RectI32 sub{100, 50, 1180, 670};
    RectI32 ss = scale_rect(sub, 0.5f);
    CHECK(ss.l == 50 && ss.t == 25 && ss.r == 590 && ss.b == 335);
    uint32_t w = 0;
    uint32_t h = 0;
    low_res_size(1280, 720, 0.5f, w, h);
    CHECK(w == 640 && h == 360);
    low_res_size(1280, 720, 1.0f, w, h);
    CHECK(w == 1280 && h == 720);
}

void test_presets_and_config() {
    CHECK(scale_for_preset("ultra_quality") == 0.77f);
    CHECK(scale_for_preset("quality") == 0.67f);
    CHECK(scale_for_preset("balanced") == 0.59f);
    CHECK(scale_for_preset("performance") == 0.50f);
    CHECK(scale_for_preset("nope") < 0.0f);
    Config c;
    CHECK(!c.active());  // native default: inactive
    c.mode = Mode::Fsr1;
    c.scale = 0.5f;
    CHECK(c.active());
    c.sharpness = 0.0f;
    CHECK(c.sharp_coeff() == 1.0f);
    c.sharpness = 1.0f;
    CHECK(c.sharp_coeff() > 0.499f && c.sharp_coeff() < 0.501f);
    c.sharpness = 2.0f;
    CHECK(c.sharp_coeff() > 0.249f && c.sharp_coeff() < 0.251f);
    CHECK(parse_mode("fsr1") == Mode::Fsr1 && parse_mode("bilinear") == Mode::Bilinear &&
          parse_mode("bicubic") == Mode::Bicubic && parse_mode("sgsr1") == Mode::Sgsr1 &&
          parse_mode("sgsr2") == Mode::Sgsr2 && parse_mode("armasr") == Mode::ArmAsr && parse_mode("native") == Mode::Native && parse_mode("") == Mode::Native);
    CHECK(parse_aa("fxaa") == Aa::Fxaa && parse_aa("off") == Aa::Off);
    CHECK(clamp_scale(0.1f) == 1.0f && clamp_scale(0.5f) == 0.5f && clamp_scale(2.0f) == 1.0f);
    CHECK(clamp_sharpness(9.0f) == 1.0f && clamp_sharpness(1.5f) == 1.5f);
}

int run_validator(const fs::path& file, const char* stage, bool vulkan = false) {
    pid_t pid = fork();
    if (pid == 0) {
        if (vulkan) {
            // Vulkan rules + SPIR-V output (discarded): the backend compiles with shaderc the same way.
            execlp("glslangValidator", "glslangValidator", "-V", "-o", "/dev/null", "-S", stage, file.c_str(),
                   nullptr);
        } else {
            execlp("glslangValidator", "glslangValidator", "-S", stage, file.c_str(), nullptr);
        }
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

void test_shaders_validate() {
    // Validator missing (minimal CI): skip, mirroring test_shadergen.
    if (run_validator(fs::path("/dev/null"), "frag") == 127) {
        std::printf("test_upscale: glslangValidator not installed, shader validation skipped\n");
        return;
    }
    fs::path dir = fs::path(__FILE__).parent_path() / "../../host/src/gfx";
    // upscale_{easu,rcas,sgsr1,bicubic,fxaa}.glsl are obsolete reference copies:
    // the single source of truth is upscale_shaders.hpp (validated below).
    const std::pair<const char*, const char*> files[] = {{"upscale_vs.glsl", "vert"}};
    for (const auto& [f, stage] : files) {
        int rc = run_validator(dir / f, stage);
        CHECK(rc == 0);
    }
}

// R6: the runtime links the EMBEDDED k* strings in renderer_gles.cpp, not the
// .glsl reference files above. Extract each embedded R"(...)" block and run
// it through the same validator so a drift that compiles in the file but
// breaks at runtime (or vice versa) fails here.
std::string extract_embedded(const std::string& src, const std::string& name) {
    std::string key = "const char* " + name + " = R\"(";
    size_t begin = src.find(key);
    if (begin == std::string::npos) return {};
    begin += key.size();
    size_t end = src.find(")\";", begin);
    if (end == std::string::npos) return {};
    return src.substr(begin, end - begin);
}

void test_embedded_shaders_validate() {
    if (run_validator(fs::path("/dev/null"), "frag") == 127) {
        std::printf("test_upscale: glslangValidator not installed, embedded shader validation skipped\n");
        return;
    }
    fs::path renderer = fs::path(__FILE__).parent_path() / "../../host/src/gfx/renderer_gles.cpp";
    std::ifstream in(renderer);
    CHECK(in.good());
    std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(!src.empty());
    const std::pair<const char*, const char*> shaders[] = {
        {"kQuadVs", "vert"}, {"kQuadFs", "frag"}, {"kPoolVs", "vert"}, {"kPoolFs", "frag"},
    };
    for (const auto& [name, stage] : shaders) {
        std::string body = extract_embedded(src, name);
        CHECK(!body.empty());
        fs::path tmp = fs::temp_directory_path() / ("upscale_embedded_" + std::string(name) + ".glsl");
        FILE* out = std::fopen(tmp.c_str(), "wb");
        CHECK(out != nullptr);
        CHECK(std::fwrite(body.data(), 1, body.size(), out) == body.size());
        std::fclose(out);
        int rc = run_validator(tmp, stage);
        std::error_code ec;
        fs::remove(tmp, ec);
        CHECK(rc == 0);
    }
}

// The shared upscaler kernels, assembled exactly as the GLES (uniform block)
// and Vulkan (push-constant block, set 1) backends link them.
void test_upscale_kernels_validate() {
    if (run_validator(fs::path("/dev/null"), "frag") == 127) {
        std::printf("test_upscale: glslangValidator not installed, kernel validation skipped\n");
        return;
    }
    using ma::gfx::upscale_glsl::Kernel;
    const std::pair<const char*, Kernel> kernels[] = {{"easu", Kernel::Easu},       {"rcas", Kernel::Rcas},
                                                      {"sgsr1", Kernel::Sgsr1},     {"bicubic", Kernel::Bicubic},
                                                      {"fxaa", Kernel::Fxaa}};
    for (bool vulkan : {false, true}) {
        for (const auto& [name, k] : kernels) {
            std::string body = ma::gfx::upscale_glsl::fragment(k, vulkan);
            fs::path tmp = fs::temp_directory_path() / (std::string("upscale_kernel_") + name + (vulkan ? "_vk" : "_gl") + ".frag");
            FILE* out = std::fopen(tmp.c_str(), "wb");
            CHECK(out != nullptr);
            CHECK(std::fwrite(body.data(), 1, body.size(), out) == body.size());
            std::fclose(out);
            CHECK(run_validator(tmp, "frag", vulkan) == 0);
            std::error_code ec;
            fs::remove(tmp, ec);
        }
    }
    // Vulkan vertex stage the kernels pair with (u_dst/u_src at push offset 0).
    CHECK(ma::gfx::upscale_glsl::fragment(Kernel::Rcas, true).find("offset = 32") != std::string::npos);
}

// Constant setup (shared by the GLES uniforms and the Vulkan push constants).
void test_shader_constants() {
    // 0.5 scale at the V2244 panel: 1200x540 -> 2400x1080.
    Vec4f e = easu_params(1200, 540);
    CHECK(e.x == 1200.0f && e.y == 540.0f);
    CHECK(std::fabs(e.z - 1.0f / 1200.0f) < 1e-9f && std::fabs(e.w - 1.0f / 540.0f) < 1e-9f);
    // EASU's source position for output pixel centre x is (x+0.5)*in/out-0.5 == uv*in-0.5.
    const float out_w = 2400.0f;
    for (float x : {0.0f, 1.0f, 1199.0f, 2399.0f}) {
        const float uv = (x + 0.5f) / out_w;
        const float amd = (x + 0.5f) * (e.x / out_w) - 0.5f;  // AMD con0.x*ip + con1.x
        CHECK(std::fabs(uv * e.x - 0.5f - amd) < 1e-3f);
    }
    // RCAS is sized by the OUTPUT and carries the coefficient, not the stops.
    Config c;
    c.sharpness = 1.0f;
    Vec4f r = rcas_params(2400, 1080, c.sharp_coeff());
    CHECK(std::fabs(r.x - 1.0f / 2400.0f) < 1e-9f && std::fabs(r.y - 1.0f / 1080.0f) < 1e-9f);
    CHECK(std::fabs(r.z - 0.5f) < 1e-6f && r.w == 0.0f);
    c.sharpness = 0.0f;
    CHECK(rcas_params(1, 1, c.sharp_coeff()).z == 1.0f);
    // SGSR1 ViewportInfo = (1/inW, 1/inH, inW, inH); Qualcomm defaults.
    Vec4f v = sgsr1_viewport(1200, 540);
    CHECK(std::fabs(v.x - 1.0f / 1200.0f) < 1e-9f && std::fabs(v.y - 1.0f / 540.0f) < 1e-9f);
    CHECK(v.z == 1200.0f && v.w == 540.0f);
    CHECK(kSgsr1EdgeThreshold == 8.0f / 255.0f && kSgsr1EdgeSharpness == 2.0f);
    // Zero sizes never divide by zero.
    CHECK(std::isfinite(easu_params(0, 0).z) && std::isfinite(rcas_params(0, 0, 0.5f).x));
}

// World target and viewport/scissor mapping for every preset on the real
// panels: the full-target viewport/scissor must be exactly the low-res
// target (nothing cropped, nothing left over) and map back to native within
// one low-res pixel (no zoom/offset).
void test_preset_mapping_all_panels() {
    const float scales[] = {1.0f, 0.77f, 0.67f, 0.59f, 0.50f};
    const uint32_t panels[][2] = {{2400, 1080}, {1280, 720}, {1920, 1080}, {2340, 1080}};
    for (const auto& p : panels) {
        for (float s : scales) {
            uint32_t lw = 0;
            uint32_t lh = 0;
            low_res_size(p[0], p[1], s, lw, lh);
            ViewportU32 v = scale_viewport(ViewportU32{0, 0, p[0], p[1]}, s);
            RectI32 r = scale_rect(RectI32{0, 0, static_cast<int32_t>(p[0]), static_cast<int32_t>(p[1])}, s);
            CHECK(v.x == 0 && v.y == 0 && v.w == lw && v.h == lh);
            CHECK(r.l == 0 && r.t == 0 && r.r == static_cast<int32_t>(lw) && r.b == static_cast<int32_t>(lh));
            // Pretransformed 2D uses 1/scale (d3d9 prepare_draw): the far edge maps to native within 1 low px.
            CHECK(std::fabs(static_cast<float>(lw) / s - static_cast<float>(p[0])) <= 1.0f / s);
            CHECK(std::fabs(static_cast<float>(lh) / s - static_cast<float>(p[1])) <= 1.0f / s);
            CHECK(lw >= 1 && lh >= 1 && lw <= p[0] && lh <= p[1]);
        }
    }
    // A HUD-sized sub-viewport keeps its place: (100,50)-(1180,670) at 0.5.
    ViewportU32 sub = scale_viewport(ViewportU32{100, 50, 1080, 620}, 0.5f);
    CHECK(sub.x == 50 && sub.y == 25 && sub.w == 540 && sub.h == 310);
}

void test_read_coalescer_skips_redundant_refresh() {
    // PERF-LOWRES: dev_get_render_target_data called upscale_now() on EVERY
    // backbuffer read during the world phase. Each refresh is a fullscreen
    // blit/shader plus, inside read_back, one or two full CPU-GPU syncs
    // (Vulkan flush_for_transfer + immediate submit+wait). The cost is
    // resolution-independent, so it survives any scale reduction. Coalesce:
    // refresh once after new world draws, skip back-to-back reads.
    ReadCoalescer c;
    c.on_world_open();
    CHECK(c.need_refresh());            // fresh world phase: first read refreshes
    CHECK(!c.need_refresh());           // consecutive read: identical pixels, skip
    CHECK(!c.need_refresh());
    c.on_world_draw();                  // new world draws dirty the low target
    c.on_world_draw();
    CHECK(c.need_refresh());            // exactly one refresh
    CHECK(!c.need_refresh());
    c.on_world_draw();
    c.on_world_closed();                // HUD split / present fallback
    CHECK(!c.need_refresh());           // pending dirt dropped
    c.on_world_open();
    CHECK(c.need_refresh());            // next world phase re-arms
}

}  // namespace

int main() {
    test_split_on_recorded_tail();
    test_split_radar_mask_depth_on();
    test_split_finish_condition();
    test_split_city_third_quad_and_fallback();
    test_viewport_scissor_math();
    test_presets_and_config();
    test_shaders_validate();
    test_embedded_shaders_validate();
    test_upscale_kernels_validate();
    test_shader_constants();
    test_preset_mapping_all_panels();
    test_read_coalescer_skips_redundant_refresh();
    return ma::test::finish("test_upscale");
}
