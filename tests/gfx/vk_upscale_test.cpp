// Native Vulkan upscaler test (offscreen): a full-resolution procedural image
// F (the "native" render) is box-downsampled 2x (render scale 0.5) and
// upscaled back with every filter through Renderer::upscale(). Checks, on the
// legacy (phone) and the default tier:
//   - no flip / mirror / zoom / offset (PSNR vs F beats PSNR vs flipped F),
//   - a constant image stays constant (all kernels' weights sum to 1),
//   - FSR1 is at least as close to native as bilinear and sharper on an edge,
//   - the RCAS coefficient works (1.0 sharper than 0.25),
//   - zero validation errors on the legacy tier.
#include "check.hpp"

#include "gfx/post.hpp"
#include "gfx/vk/renderer_vulkan.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace ma::gfx;

namespace {

constexpr uint32_t kW = 192;  // output / "native" size
constexpr uint32_t kH = 108;
constexpr uint32_t kLw = kW / 2;  // render scale 0.5
constexpr uint32_t kLh = kH / 2;

using Img = std::vector<uint8_t>;  // BGRA, D3D order

Img native_image() {
    Img f(static_cast<size_t>(kW) * kH * 4);
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            uint8_t* p = &f[(static_cast<size_t>(y) * kW + x) * 4];
            // R: horizontal ramp, G: vertical ramp (orientation), B: a hard
            // diagonal edge plus a disc (sharpness).
            const float dx = static_cast<float>(x) - 130.0f;
            const float dy = static_cast<float>(y) - 54.0f;
            const bool disc = dx * dx + dy * dy < 24.0f * 24.0f;
            const bool diag = static_cast<float>(x) * 0.5f + static_cast<float>(y) > 70.0f;
            // SGSR1 detects edges on green only: the edges must show there too.
            const int edge = disc ? 40 : (diag ? -30 : 0);
            p[2] = static_cast<uint8_t>(60 + x * 150 / (kW - 1) + edge);
            p[1] = static_cast<uint8_t>(60 + y * 150 / (kH - 1) + edge);
            p[0] = static_cast<uint8_t>(disc ? 230 : (diag ? 60 : 200));
            p[3] = 255;
        }
    }
    return f;
}

Img box_down(const Img& f) {
    Img l(static_cast<size_t>(kLw) * kLh * 4);
    for (uint32_t y = 0; y < kLh; ++y) {
        for (uint32_t x = 0; x < kLw; ++x) {
            for (int c = 0; c < 4; ++c) {
                unsigned s = 0;
                for (uint32_t j = 0; j < 2; ++j) {
                    for (uint32_t i = 0; i < 2; ++i) {
                        s += f[(static_cast<size_t>(2 * y + j) * kW + 2 * x + i) * 4 + c];
                    }
                }
                l[(static_cast<size_t>(y) * kLw + x) * 4 + c] = static_cast<uint8_t>((s + 2) / 4);
            }
        }
    }
    return l;
}

Img constant_image(uint32_t w, uint32_t h) {
    Img c(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < c.size(); i += 4) {
        c[i] = 200;
        c[i + 1] = 100;
        c[i + 2] = 50;
        c[i + 3] = 255;
    }
    return c;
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

Img flipped(const Img& f, bool vertical) {
    Img o(f.size());
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            const uint32_t sx = vertical ? x : kW - 1 - x;
            const uint32_t sy = vertical ? kH - 1 - y : y;
            std::copy_n(&f[(static_cast<size_t>(sy) * kW + sx) * 4], 4, &o[(static_cast<size_t>(y) * kW + x) * 4]);
        }
    }
    return o;
}

// Steepest horizontal step of the B channel across the diagonal edge/disc
// rows: larger = sharper edge. (Total variation would not do: it is the same
// for every monotone transition, whatever the filter.)
double edge_energy(const Img& img) {
    int steepest = 0;
    for (uint32_t y = 40; y < 68; ++y) {
        for (uint32_t x = 1; x < kW; ++x) {
            steepest = std::max(steepest, std::abs(static_cast<int>(img[(static_cast<size_t>(y) * kW + x) * 4]) -
                                                   static_cast<int>(img[(static_cast<size_t>(y) * kW + x - 1) * 4])));
        }
    }
    return steepest;
}

size_t differing(const Img& a, const Img& b) {
    size_t n = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        n += a[i] != b[i];
    }
    return n;
}

struct Rig {
    std::unique_ptr<Renderer> r;
    GpuTexture* low = nullptr;
    GpuTexture* dst = nullptr;

    bool make(uint32_t lw, uint32_t lh, const Img& low_px) {
        PresentOptions options;
        r = create_vulkan(options);
        if (!r) {
            return false;
        }
        TextureInfo ti;
        ti.width = lw;
        ti.height = lh;
        low = r->create_texture(ti);
        TextureInfo di;
        di.width = kW;
        di.height = kH;
        di.render_target = true;
        dst = r->create_texture(di);
        CHECK(low && dst);
        r->upload(low, 0, 0, low_px.data(), lw * 4);
        return low && dst;
    }
    Img run(UpscaleFilter f, float coeff) {
        // Poison the target so an untouched pixel fails the comparison.
        Viewport vp{0, 0, kW, kH, 0, 1};
        r->set_targets(RenderTarget{dst, 0, 0}, nullptr);
        r->clear(d3d::clear::target, {}, vp, 0xFFFF00FFu, 1.0f, 0);
        CHECK(r->upscale(low, dst, f, coeff, false));
        Img out(static_cast<size_t>(kW) * kH * 4, 0);
        CHECK(r->read_back(RenderTarget{dst, 0, 0}, out.data(), kW * 4));
        return out;
    }
    ~Rig() {
        if (r) {
            if (low) r->destroy_texture(low);
            if (dst) r->destroy_texture(dst);
        }
    }
};

bool run_tier(const char* tier, bool strict) {
    if (tier) {
        setenv("MA_VK_FORCE_TIER", tier, 1);
    } else {
        unsetenv("MA_VK_FORCE_TIER");
    }
    const Img native = native_image();
    const Img low_px = box_down(native);
    Rig rig;
    if (!rig.make(kLw, kLh, low_px)) {
        return false;
    }
    const float coeff = 0.5f;  // default sharpness 1.0 stop = 2^-1
    const struct {
        const char* name;
        UpscaleFilter f;
    } filters[] = {{"bilinear", UpscaleFilter::Bilinear},
                   {"bicubic", UpscaleFilter::Bicubic},
                   {"sgsr1", UpscaleFilter::Sgsr1},
                   {"fsr1", UpscaleFilter::Fsr1}};
    const Img flip_v = flipped(native, true);
    const Img flip_h = flipped(native, false);
    double p_bilinear = 0;
    double p_fsr = 0;
    Img out_bilinear;
    Img out_fsr;
    for (const auto& f : filters) {
        Img out = rig.run(f.f, coeff);
        const double p = psnr(out, native);
        const double pv = psnr(out, flip_v);
        const double ph = psnr(out, flip_h);
        std::printf("vk_upscale[%s] %-8s psnr native=%.2f flipV=%.2f flipH=%.2f edge=%.0f\n", tier ? tier : "default",
                    f.name, p, pv, ph, edge_energy(out));
        CHECK(p > 24.0);       // recognisably the native image (no zoom/offset)
        CHECK(p > pv + 3.0);   // not upside down
        CHECK(p > ph + 3.0);   // not mirrored
        if (f.f == UpscaleFilter::Bilinear) {
            p_bilinear = p;
            out_bilinear = out;
        } else {
            // Every shader kernel really ran (not a silent bilinear fallback).
            CHECK(differing(out, out_bilinear) > 100);
        }
        if (f.f == UpscaleFilter::Fsr1) {
            p_fsr = p;
            out_fsr = out;
        }
    }
    // FSR1 (EASU+RCAS) must be at least as close to native as bilinear and
    // sharper across the edges.
    CHECK(p_fsr >= p_bilinear - 0.25);
    CHECK(edge_energy(out_fsr) > edge_energy(out_bilinear));
    // RCAS coefficient: 1.0 (sharpness 0) is sharper than 0.25 (sharpness 2).
    CHECK(edge_energy(rig.run(UpscaleFilter::Fsr1, 1.0f)) > edge_energy(rig.run(UpscaleFilter::Fsr1, 0.25f)));

    // Constant image: every kernel keeps it constant.
    rig.r->upload(rig.low, 0, 0, constant_image(kLw, kLh).data(), kLw * 4);
    for (const auto& f : filters) {
        Img out = rig.run(f.f, coeff);
        int worst = 0;
        for (size_t i = 0; i < out.size(); i += 4) {
            worst = std::max({worst, std::abs(out[i] - 200), std::abs(out[i + 1] - 100), std::abs(out[i + 2] - 50)});
        }
        std::printf("vk_upscale[%s] %-8s constant worst=%d\n", tier ? tier : "default", f.name, worst);
        CHECK(worst <= 2);
    }

    const int errors = vk_test_validation_errors(rig.r.get());
    if (errors != 0) {
        std::fprintf(stderr, "vk_upscale tier %s: %d validation errors%s\n", tier ? tier : "default", errors,
                     strict ? "" : " (pixels-only)");
    }
    if (strict) {
        CHECK(errors == 0);
    }
    return true;
}

}  // namespace

int main() {
    std::string cache = (std::filesystem::temp_directory_path() / "vk_upscale_test_cache").string();
    setenv("MA_SHADER_CACHE", cache.c_str(), 1);
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);
    if (!run_tier(nullptr, false)) {
        std::printf("vk_upscale_test: SKIP (no Vulkan device)\n");
        return ma::test::kSkip;
    }
    CHECK(run_tier("legacy", true));
    return ma::test::finish("vk_upscale_test");
}
