// Temporal-upscaling host logic tests: Halton jitter, projection-offset
// math, camera motion-vector reprojection, history-reset policy, SGSR2 mode
// wiring, and glslangValidator on the vendored SGSR2 shaders (both passes,
// both APIs, assembled exactly as the backends link them).
#include "check.hpp"

#include "gfx/post.hpp"
#include "gfx/sgsr2_shaders.hpp"
#include "gfx/temporal.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ma::gfx;
using namespace ma::gfx::upscale;
using namespace ma::gfx::temporal;
namespace fs = std::filesystem;

namespace {

Matrix d3d_perspective(float fov_y_rad, float aspect, float zn, float zf) {
    Matrix p{};
    for (int i = 0; i < 16; ++i) p.m[i] = 0.0f;
    const float t = std::tan(fov_y_rad * 0.5f);
    p.m[0] = 1.0f / (aspect * t);
    p.m[5] = 1.0f / t;
    p.m[10] = zf / (zf - zn);
    p.m[11] = 1.0f;
    p.m[14] = -zn * zf / (zf - zn);
    return p;
}

Matrix translate(float x, float y, float z) {
    Matrix v{};  // identity, row-vector translation in m[12..14]
    v.m[12] = x;
    v.m[13] = y;
    v.m[14] = z;
    return v;
}

void test_halton() {
    CHECK(halton(0, 2) == 0.5f);
    CHECK(std::fabs(halton(0, 3) - 1.0f / 3.0f) < 1e-7f);
    CHECK(std::fabs(halton(1, 2) - 0.25f) < 1e-7f);
    CHECK(std::fabs(halton(1, 3) - 2.0f / 3.0f) < 1e-7f);
    Jitter j0 = frame_jitter(0);
    CHECK(j0.x == 0.0f && std::fabs(j0.y + 1.0f / 6.0f) < 1e-6f);
    Jitter j1 = frame_jitter(1);
    CHECK(std::fabs(j1.x + 0.25f) < 1e-6f && std::fabs(j1.y - 1.0f / 6.0f) < 1e-6f);
    // SGSR2 range [-0.5, 0.5] over many frames, no repeats of the first pair.
    for (uint64_t i = 0; i < 64; ++i) {
        Jitter j = frame_jitter(i);
        CHECK(j.x >= -0.5f && j.x <= 0.5f && j.y >= -0.5f && j.y <= 0.5f);
    }
    CHECK(frame_jitter(0).x != frame_jitter(1).x || frame_jitter(0).y != frame_jitter(1).y);
}

void test_jitter_ndc_and_projection() {
    // Pixel-exact sub-pixel offsets for the render resolution.
    float dx = 0.0f;
    float dy = 0.0f;
    jitter_ndc(0.5f, 0.5f, 1280.0f, 720.0f, dx, dy);
    CHECK(std::fabs(dx - 1.0f / 1280.0f) < 1e-9f);
    CHECK(std::fabs(dy + 1.0f / 720.0f) < 1e-9f);  // screen down, NDC up
    jitter_ndc(-0.5f, 0.25f, 640.0f, 360.0f, dx, dy);
    CHECK(std::fabs(dx + 1.0f / 640.0f) < 1e-9f);
    CHECK(std::fabs(dy + 0.5f / 360.0f) < 1e-9f);
    // Projection bias: only m[8]/m[9] move for a perspective matrix, by the
    // exact NDC offset (the engine's own half-texel FF offset equals a
    // (0.5, 0.5) jitter: +1/w in x, -1/h in y).
    Matrix p = d3d_perspective(60.0f * 3.14159265f / 180.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    Matrix q = jittered_projection(p, 0.5f, 0.5f, 1280.0f, 720.0f);
    CHECK(std::fabs((q.m[8] - p.m[8]) - 1.0f / 1280.0f) < 1e-9f);
    CHECK(std::fabs((q.m[9] - p.m[9]) + 1.0f / 720.0f) < 1e-9f);
    for (int i = 0; i < 16; ++i) {
        if (i == 8 || i == 9) continue;
        CHECK(q.m[i] == p.m[i]);
    }
    // The stored matrix is never mutated by the hook path: jitter applies to
    // a copy (GetTransform and the MV path stay un-jittered).
    Matrix r = jittered_projection(p, 0.0f, 0.0f, 1280.0f, 720.0f);
    for (int i = 0; i < 16; ++i) CHECK(r.m[i] == p.m[i]);
}

void test_inverse() {
    bool ok = false;
    Matrix inv = invert4(Matrix{}, ok);
    CHECK(ok);
    for (int i = 0; i < 16; ++i) CHECK(std::fabs(inv.m[i] - Matrix{}.m[i]) < 1e-6f);
    Matrix t = translate(3.0f, -2.0f, 7.0f);
    Matrix ti = invert4(t, ok);
    CHECK(ok);
    Matrix back = multiply(t, ti);
    for (int i = 0; i < 16; ++i) CHECK(std::fabs(back.m[i] - Matrix{}.m[i]) < 1e-5f);
    Matrix zero{};
    for (int i = 0; i < 16; ++i) zero.m[i] = 0.0f;
    (void)invert4(zero, ok);
    CHECK(!ok);  // singular: the hook must reset, never feed garbage
}

void test_reproject_translation() {
    // Pixel-exact: previous VP translated +tx in clip x, current identity.
    // A static point's previous clip is (x+tx): motion is exactly -tx.
    const float tx = 0.125f;
    Matrix curr_vp{};  // identity
    Matrix prev_vp = translate(tx, 0.0f, 0.0f);
    bool ok = false;
    Matrix c2p = clip_to_prev(prev_vp, curr_vp, ok);
    CHECK(ok);
    for (int i = 0; i < 16; ++i) CHECK(std::fabs(c2p.m[i] - prev_vp.m[i]) < 1e-6f);
    float mx = 0.0f;
    float my = 0.0f;
    reproject(0.25f, 0.75f, 0.5f, c2p, mx, my);
    CHECK(std::fabs(mx + tx) < 1e-6f && std::fabs(my) < 1e-6f);
    // Identity clip: zero motion everywhere (static camera).
    Matrix id = clip_to_prev(curr_vp, curr_vp, ok);
    CHECK(ok);
    reproject(0.1f, 0.9f, 0.2f, id, mx, my);
    CHECK(std::fabs(mx) < 1e-6f && std::fabs(my) < 1e-6f);
}

void test_reproject_perspective_roundtrip() {
    // A world point seen through a translating perspective camera:
    // depth-reprojection must recover the direct previous clip (1e-4).
    Matrix proj = d3d_perspective(60.0f * 3.14159265f / 180.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    Matrix view = translate(1.5f, -0.5f, 0.0f);
    Matrix prev_view = translate(1.0f, -0.25f, 0.0f);
    Matrix curr_vp = view_proj(view, proj);
    Matrix prev_vp = view_proj(prev_view, proj);
    bool ok = false;
    Matrix c2p = clip_to_prev(prev_vp, curr_vp, ok);
    CHECK(ok);
    const float w[4] = {4.0f, -1.0f, 30.0f, 1.0f};
    float cur[4] = {};
    float prv[4] = {};
    for (int j = 0; j < 4; ++j) {
        for (int k = 0; k < 4; ++k) {
            cur[j] += w[k] * curr_vp.m[k * 4 + j];
            prv[j] += w[k] * prev_vp.m[k * 4 + j];
        }
    }
    const float u = (cur[0] / cur[3] + 1.0f) * 0.5f;
    const float v = (1.0f - cur[1] / cur[3]) * 0.5f;
    const float z = cur[2] / cur[3];
    float mx = 0.0f;
    float my = 0.0f;
    reproject(u, v, z, c2p, mx, my);
    const float ex = cur[0] / cur[3] - prv[0] / prv[3];
    const float ey = cur[1] / cur[3] - prv[1] / prv[3];
    CHECK(std::fabs(mx - ex) < 1e-4f && std::fabs(my - ey) < 1e-4f);
}

void test_cut_and_same_camera() {
    Matrix a{};
    Matrix b{};
    CHECK(same_camera(a, b));
    CHECK(!is_cut(a, b));
    Matrix tiny = translate(1e-7f, 0.0f, 0.0f);
    CHECK(same_camera(a, tiny) && !is_cut(a, tiny));
    Matrix drift = translate(0.01f, 0.0f, 0.0f);
    CHECK(!same_camera(a, drift) && !is_cut(a, drift));  // motion, not a cut
    Matrix cut = translate(100.0f, 0.0f, 0.0f);
    CHECK(!same_camera(a, cut) && is_cut(a, cut));  // teleport: reset
}

void test_camera_params() {
    Matrix p = d3d_perspective(90.0f * 3.14159265f / 2.0f / 90.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    CHECK(std::fabs(fov_h_tan(p, 16.0f / 9.0f) - (16.0f / 9.0f) / p.m[5]) < 1e-6f);
    CHECK(std::fabs(camera_near(p) - 0.1f) < 1e-4f);
    Matrix deg{};  // degenerate (all zero): neutral fallbacks, no crash
    for (int i = 0; i < 16; ++i) deg.m[i] = 0.0f;
    CHECK(fov_h_tan(deg, 16.0f / 9.0f) == 1.0f && camera_near(deg) == 0.1f);
    float sx = 0.0f;
    float sy = 0.0f;
    scale_ratio(1200.0f, 540.0f, 2400.0f, 1080.0f, sx, sy);
    CHECK(sx == 2.0f && sy == 2.0f);
    CHECK(kPreExposure == 1.0f && kMinLerpContribution == 0.1f);
}

void test_reset_policy() {
    ResetCause none{};
    CHECK(!needs_reset(none));
    for (int bit = 0; bit < 6; ++bit) {
        ResetCause c{};
        if (bit == 0) c.mode_changed = true;
        if (bit == 1) c.menu_open = true;
        if (bit == 2) c.cutscene_edge = true;
        if (bit == 3) c.camera_cut = true;
        if (bit == 4) c.device_reset = true;
        if (bit == 5) c.no_history = true;
        CHECK(needs_reset(c));
    }
}

void test_sgsr2_mode() {
    CHECK(parse_mode("sgsr2") == Mode::Sgsr2);
    CHECK(std::string(mode_name(Mode::Sgsr2)) == "sgsr2");
    Config c;
    c.mode = Mode::Sgsr2;
    c.scale = 0.5f;
    CHECK(c.active());  // same scale presets as the spatial modes
}

int run_validator(const fs::path& file, bool vulkan) {
    pid_t pid = fork();
    if (pid == 0) {
        if (vulkan) {
            execlp("glslangValidator", "glslangValidator", "-V", "-o", "/dev/null", "-S", "frag", file.c_str(),
                   nullptr);
        } else {
            execlp("glslangValidator", "glslangValidator", "-S", "frag", file.c_str(), nullptr);
        }
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

void test_sgsr2_shaders_validate() {
    // The exact strings the backends link (GLES uniforms / Vulkan push
    // constants + set-1 samplers), not a parallel copy.
    if (run_validator(fs::path("/dev/null"), false) == 127) {
        std::printf("test_temporal: glslangValidator not installed, shader validation skipped\n");
        return;
    }
    using upscale_glsl::Sgsr2Pass;
    const std::pair<const char*, Sgsr2Pass> passes[] = {{"convert", Sgsr2Pass::Convert},
                                                        {"upscale", Sgsr2Pass::Upscale}};
    for (bool vulkan : {false, true}) {
        for (const auto& [name, pass] : passes) {
            std::string body = upscale_glsl::sgsr2_fragment(pass, vulkan);
            fs::path tmp = fs::temp_directory_path() /
                           ("sgsr2_" + std::string(name) + (vulkan ? "_vk" : "_gl") + ".frag");
            FILE* out = std::fopen(tmp.c_str(), "wb");
            CHECK(out != nullptr);
            CHECK(std::fwrite(body.data(), 1, body.size(), out) == body.size());
            std::fclose(out);
            CHECK(run_validator(tmp, vulkan) == 0);
            std::error_code ec;
            fs::remove(tmp, ec);
        }
    }
    // Vulkan push budget the renderer relies on (aux layout range is 128 B):
    // convert 32 (quad) + 64 (clip) + 8 + 8 + 4 = 116; upscale 80.
    CHECK(upscale_glsl::sgsr2_fragment(Sgsr2Pass::Convert, true).find("offset = 112") != std::string::npos);
    CHECK(upscale_glsl::sgsr2_fragment(Sgsr2Pass::Upscale, true).find("offset = 76") != std::string::npos);
}

}  // namespace

int main() {
    test_halton();
    test_jitter_ndc_and_projection();
    test_inverse();
    test_reproject_translation();
    test_reproject_perspective_roundtrip();
    test_cut_and_same_camera();
    test_camera_params();
    test_reset_policy();
    test_sgsr2_mode();
    test_sgsr2_shaders_validate();
    return ma::test::finish("test_temporal");
}
