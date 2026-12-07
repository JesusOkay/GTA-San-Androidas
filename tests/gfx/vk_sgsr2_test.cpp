// Native Vulkan SGSR2 temporal test (offscreen): a procedural pattern at
// render resolution is shifted per frame to simulate a panning camera over a
// fronto-parallel plane at constant depth (translation-only view, so the
// depth-reprojected motion is exact). Each frame feeds jitter (the real
// Halton sequence), clipToPrevClip, FOV/near and reset through
// Renderer::upscale_temporal(). Checks, on the default and legacy tiers:
//   - temporal programs link and the passes run (no SKIP on capable GPUs),
//   - every frame is finite and not black (no NaN divergence),
//   - the pan converges: PSNR vs the shifted native stays above threshold,
//   - history is actually used (frame 1 and frame 5 differ),
//   - a camera cut with reset=1 stays sane and re-converges afterwards,
//   - zero validation errors on the legacy tier.
// Skips 77 when there is no Vulkan device or the float motion target is
// unsupported (capability, not a code failure).
// With --armasr (gfx.vk_armasr, MA_ARM_ASR build) the same sequence runs
// through Arm ASR and every frame must come from ASR itself, not the SGSR2
// fallback; skips 77 when the device lacks ASR's 16-bit shader features.
#include "check.hpp"

#include "gfx/post.hpp"
#include "gfx/temporal.hpp"
#include "gfx/vk/renderer_vulkan.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace ma::gfx;

namespace {

constexpr uint32_t kW = 192;  // output / "display" size
constexpr uint32_t kH = 108;
constexpr uint32_t kLw = kW / 2;  // render scale 0.5
constexpr uint32_t kLh = kH / 2;

using Img = std::vector<uint8_t>;  // BGRA, D3D order

Renderer::TemporalAlgo g_algo = Renderer::TemporalAlgo::Sgsr2;
const char* g_name = "vk_sgsr2";
bool g_asr_missing = false;  // device lacks ASR features: skip, not fail

// Continuous procedural pattern (sub-pixel shifts are exact): horizontal
// R ramp + vertical G ramp + a disc and a diagonal edge (sharpness), SGSR2
// detects edges on green too so the edges show there as well. Wrap-around in
// both axes so any shift stays in range.
void pattern_px(float x, float y, uint8_t out[4]) {
    const float fx = x - std::floor(x / static_cast<float>(kLw)) * static_cast<float>(kLw);
    const float fy = y - std::floor(y / static_cast<float>(kLh)) * static_cast<float>(kLh);
    const float dx = fx - 65.0f;
    const float dy = fy - 27.0f;
    const bool disc = dx * dx + dy * dy < 12.0f * 12.0f;
    const bool diag = fx * 0.5f + fy > 35.0f;
    const int edge = disc ? 40 : (diag ? -30 : 0);
    out[2] = static_cast<uint8_t>(std::clamp(60.0f + fx * 150.0f / static_cast<float>(kLw - 1) + edge, 0.0f, 255.0f));
    out[1] = static_cast<uint8_t>(std::clamp(60.0f + fy * 150.0f / static_cast<float>(kLh - 1) + edge, 0.0f, 255.0f));
    out[0] = static_cast<uint8_t>(disc ? 230 : (diag ? 60 : 200));
    out[3] = 255;
}

Img render_image(uint32_t w, uint32_t h, float ox, float oy) {
    Img img(static_cast<size_t>(w) * h * 4);
    const float sx = static_cast<float>(w) / static_cast<float>(kLw);
    const float sy = static_cast<float>(h) / static_cast<float>(kLh);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            pattern_px((static_cast<float>(x) - ox * sx) / sx, (static_cast<float>(y) - oy * sy) / sy,
                       &img[(static_cast<size_t>(y) * w + x) * 4]);
        }
    }
    return img;
}

double psnr(const Img& a, const Img& b) {
    double se = 0;
    size_t n = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
        for (int c = 0; c < 3; ++c) {
            const double d = static_cast<double>(a[i + c]) - static_cast<double>(b[i + c]);
            se += d * d;
            ++n;
        }
    }
    const double mse = se / static_cast<double>(n);
    return mse <= 1e-9 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

double mean_luma(const Img& a) {
    double s = 0;
    size_t n = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
        s += (static_cast<double>(a[i]) + a[i + 1] + a[i + 2]) / 3.0;
        ++n;
    }
    return s / static_cast<double>(n);
}

size_t differing(const Img& a, const Img& b) {
    size_t n = 0;
    for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
    return n;
}

// Manual row-vector projection (independent of temporal.hpp): clip = v * M.
void project_point(const float v[4], const Matrix& m, float out[4]) {
    for (int j = 0; j < 4; ++j) {
        out[j] = v[0] * m.m[j] + v[1] * m.m[4 + j] + v[2] * m.m[8 + j] + v[3] * m.m[12 + j];
    }
}

struct Rig {
    std::unique_ptr<Renderer> r;
    GpuTexture* low = nullptr;
    GpuTexture* depth = nullptr;
    GpuTexture* dst = nullptr;

    bool make() {
        PresentOptions options;
        r = create_vulkan(options);
        if (!r) {
            return false;
        }
        TextureInfo ti;
        ti.width = kLw;
        ti.height = kLh;
        ti.render_target = true;  // like the hook's low-res world target (RGBA8 storage)
        low = r->create_texture(ti);
        TextureInfo di;
        di.width = kLw;
        di.height = kLh;
        di.format = GpuFormat::depth;
        di.render_target = true;
        depth = r->create_texture(di);
        TextureInfo hi;
        hi.width = kW;
        hi.height = kH;
        hi.render_target = true;
        dst = r->create_texture(hi);
        CHECK(low && depth && dst);
        return low && depth && dst;
    }

    // Constant fronto-parallel plane at view distance `dist` (D3D LH).
    void clear_depth(float dist, float m10, float m14) {
        const float z = m10 + m14 / dist;
        r->set_targets(RenderTarget{}, depth);
        Viewport vp{0, 0, kLw, kLh, 0, 1};
        r->clear(d3d::clear::zbuffer, {}, vp, 0, z, 0);
    }

    void upload_low(const Img& px) {
        r->upload(low, 0, 0, px.data(), kLw * 4);
    }

    ~Rig() {
        if (r) {
            if (low) r->destroy_texture(low);
            if (depth) r->destroy_texture(depth);
            if (dst) r->destroy_texture(dst);
        }
    }
};

// D3D perspective (fov 60, near 0.1, far 100, row-vector, camera looks +z).
Matrix test_proj(float aspect) {
    const float t = std::tan(60.0f * 3.14159265f / 360.0f);
    Matrix proj{};
    for (int i = 0; i < 16; ++i) proj.m[i] = 0.0f;
    proj.m[0] = 1.0f / (aspect * t);
    proj.m[5] = 1.0f / t;
    proj.m[10] = 100.0f / 99.9f;
    proj.m[11] = 1.0f;
    proj.m[14] = -0.1f * 100.0f / 99.9f;
    return proj;
}

// Render-px position of the plane centre (0,0,kDist) under `view`.
void plane_pos(const Matrix& view, const Matrix& proj, float& sx, float& sy) {
    Matrix vp = multiply(view, proj);
    float w[4] = {0.0f, 0.0f, 10.0f, 1.0f};
    float c[4] = {};
    project_point(w, vp, c);
    sx = (c[0] / c[3]) * 0.5f * static_cast<float>(kLw);
    sy = -(c[1] / c[3]) * 0.5f * static_cast<float>(kLh);
}

// Returns false when the temporal path is unsupported (capability: float
// motion target or depth sampling); true when the frame ran (checks inside).
bool run_frame(Rig& rig, const Matrix& proj, float aspect, const Matrix& view, const Matrix& prev_vp, bool reset,
               uint64_t seq, const char* tier, std::vector<Img>& outs) {
    float ax = 0.0f;
    float ay = 0.0f;
    float bx = 0.0f;
    float by = 0.0f;
    Matrix ident{};
    plane_pos(ident, proj, ax, ay);
    plane_pos(view, proj, bx, by);
    const float sx = bx - ax;  // render-px camera shift vs the static view
    const float sy = by - ay;
    temporal::Jitter j = reset ? temporal::Jitter{} : temporal::frame_jitter(seq);
    rig.upload_low(render_image(kLw, kLh, sx + j.x, sy + j.y));  // the "jittered render"
    Matrix curr_vp = multiply(view, proj);
    Renderer::TemporalFrame f{};
    f.algo = g_algo;
    f.far_z = temporal::camera_far(proj);
    f.color = rig.low;
    f.depth = rig.depth;
    f.dst = rig.dst;
    f.render_w = kLw;
    f.render_h = kLh;
    f.display_w = kW;
    f.display_h = kH;
    f.jitter_x = j.x;
    f.jitter_y = j.y;
    bool ok = false;
    Matrix c2p = temporal::clip_to_prev(prev_vp, curr_vp, ok);
    if (!ok) {
        for (int i = 0; i < 16; ++i) c2p.m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    }
    std::copy_n(c2p.m, 16, f.clip_to_prev);
    f.fov_h_tan = temporal::fov_h_tan(proj, aspect);
    f.near_z = temporal::camera_near(proj);
    f.min_lerp = temporal::kMinLerpContribution;
    f.same_camera = 0;
    f.reset = reset ? 1u : 0u;
    if (!rig.r->upscale_temporal(f)) {
        return false;
    }
    if (g_algo == Renderer::TemporalAlgo::ArmAsr && vk_test_last_temporal_algo(rig.r.get()) != g_algo) {
        g_asr_missing = !vk_test_asr_features(rig.r.get());
        CHECK(g_asr_missing);  // a capable device must never fall back
        return false;
    }
    Img out(static_cast<size_t>(kW) * kH * 4, 0);
    CHECK(rig.r->read_back(RenderTarget{rig.dst, 0, 0}, out.data(), kW * 4));
    std::printf("%s[%s] seq=%llu reset=%d psnr_vs_native=%.2f mean=%.1f\n", g_name, tier ? tier : "default",
                static_cast<unsigned long long>(seq), reset ? 1 : 0,
                psnr(out, render_image(kW, kH, sx, sy)), mean_luma(out));
    if (const char* dir = std::getenv("MA_VK_TEMPORAL_DUMP")) {  // debug: out + reference as PPM
        auto dump = [&](const Img& img, const char* tag) {
            const std::string path = std::string(dir) + "/" + g_name + "_" + std::to_string(seq) + "_" + tag + ".ppm";
            if (FILE* fp = std::fopen(path.c_str(), "wb")) {
                std::fprintf(fp, "P6 %u %u 255\n", kW, kH);
                for (size_t i = 0; i < img.size(); i += 4) {
                    const uint8_t rgb[3] = {img[i + 2], img[i + 1], img[i]};
                    std::fwrite(rgb, 1, 3, fp);
                }
                std::fclose(fp);
            }
        };
        dump(out, "out");
        dump(render_image(kW, kH, sx, sy), "ref");
    }
    outs.push_back(out);
    return true;
}

bool run_tier(const char* tier, bool strict, bool& temporal_ok) {
    temporal_ok = true;
    if (tier) {
        setenv("MA_VK_FORCE_TIER", tier, 1);
    } else {
        unsetenv("MA_VK_FORCE_TIER");
    }
    const float aspect = static_cast<float>(kLw) / static_cast<float>(kLh);
    const Matrix proj = test_proj(aspect);

    Rig rig;
    if (!rig.make()) {
        return false;
    }
    rig.clear_depth(10.0f, proj.m[10], proj.m[14]);

    std::vector<Img> outs;
    uint64_t seq = 0;
    Matrix prev_vp = multiply(Matrix{}, proj);  // static view
    auto step = [&](const Matrix& view, bool reset) {
        if (!run_frame(rig, proj, aspect, view, prev_vp, reset, seq++, tier, outs)) {
            temporal_ok = false;
            return false;
        }
        prev_vp = multiply(view, proj);
        return true;
    };

    Matrix stat{};  // static view (identity)
    Matrix cut = stat;
    cut.m[12] = 40.0f;  // teleport across the map
    cut.m[13] = -25.0f;
    // Two static frames (history builds), six panning, a cut, four static.
    if (!step(stat, true)) return true;
    if (!step(stat, false)) return true;
    for (int n = 1; n <= 6; ++n) {
        Matrix pan = stat;
        pan.m[12] = n * 0.5f;
        pan.m[13] = n * 0.3f;
        if (!step(pan, false)) return true;
    }
    if (outs.size() == 8) {
        CHECK(mean_luma(outs.back()) > 8.0);  // not black: no divergence
        Matrix pan6 = stat;  // measured shift, not view units
        pan6.m[12] = 6 * 0.5f;
        pan6.m[13] = 6 * 0.3f;
        float ax = 0.0f;
        float ay = 0.0f;
        float bx = 0.0f;
        float by = 0.0f;
        plane_pos(stat, proj, ax, ay);
        plane_pos(pan6, proj, bx, by);
        const double p = psnr(outs.back(), render_image(kW, kH, bx - ax, by - ay));
        CHECK(p > 22.0);  // converged pan stays close to the shifted native
        CHECK(differing(outs.front(), outs.back()) > 100);  // history is used, not bypassed
    }
    if (!step(cut, true)) return true;  // cut with reset=1
    if (outs.size() == 9) {
        CHECK(mean_luma(outs.back()) > 8.0);  // cut frame stays sane
    }
    for (int n = 0; n < 4; ++n) {
        if (!step(stat, false)) return true;  // huge motion, stale history: must not explode
    }
    if (outs.size() == 13) {
        CHECK(psnr(outs.back(), render_image(kW, kH, 0.0f, 0.0f)) > 22.0);  // re-converged
    }

    const int errors = vk_test_validation_errors(rig.r.get());
    if (errors != 0) {
        std::fprintf(stderr, "%s tier %s: %d validation errors%s\n", g_name, tier ? tier : "default", errors,
                     strict ? "" : " (pixels-only)");
    }
    if (strict) {
        CHECK(errors == 0);
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--armasr") {
        g_algo = Renderer::TemporalAlgo::ArmAsr;
        g_name = "vk_armasr";
    }
    std::string cache = (std::filesystem::temp_directory_path() / (std::string(g_name) + "_test_cache")).string();
    setenv("MA_SHADER_CACHE", cache.c_str(), 1);
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);
    bool temporal_ok = true;
    unsetenv("MA_VK_FORCE_TIER");
    if (!run_tier(nullptr, false, temporal_ok)) {
        std::printf("vk_sgsr2_test: SKIP (no Vulkan device)\n");
        return ma::test::kSkip;
    }
    if (!temporal_ok && g_asr_missing) {
        std::printf("%s_test: SKIP (device lacks Arm ASR 16-bit shader features)\n", g_name);
        return ma::test::kSkip;
    }
    if (!temporal_ok) {
        std::printf("%s_test: SKIP (temporal float path unsupported on this device)\n", g_name);
        return ma::test::kSkip;
    }
    CHECK(run_tier("legacy", true, temporal_ok));
    CHECK(temporal_ok);
    return ma::test::finish(g_algo == Renderer::TemporalAlgo::ArmAsr ? "vk_armasr_test" : "vk_sgsr2_test");
}
