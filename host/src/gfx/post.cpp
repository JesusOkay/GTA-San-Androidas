// Spatial-upscaling host logic: see post.hpp.
#include "post.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>

namespace ma::gfx::upscale {

float Config::sharp_coeff() const { return std::pow(2.0f, -std::clamp(sharpness, 0.0f, 2.0f)); }

float scale_for_preset(const std::string& name) {
    if (name == "ultra_quality" || name == "ultraquality") return 0.77f;
    if (name == "quality") return 0.67f;
    if (name == "balanced") return 0.59f;
    if (name == "performance") return 0.50f;
    return -1.0f;
}

Mode parse_mode(const std::string& s) {
    if (s == "bilinear") return Mode::Bilinear;
    if (s == "bicubic") return Mode::Bicubic;
    if (s == "fsr1" || s == "easu") return Mode::Fsr1;
    if (s == "sgsr1" || s == "sgsr") return Mode::Sgsr1;
    if (s == "sgsr2") return Mode::Sgsr2;
    if (s == "armasr") return Mode::ArmAsr;
    return Mode::Native;
}

Aa parse_aa(const std::string& s) {
    if (s == "fxaa") return Aa::Fxaa;
    return Aa::Off;
}

float clamp_scale(float s) {
    if (!(s >= 0.25f && s <= 1.0f)) return 1.0f;
    return s;
}

float clamp_sharpness(float s) {
    if (!(s >= 0.0f && s <= 2.0f)) return 1.0f;
    return s;
}

namespace {
float env_float(const char* name, float fallback) {
    if (const char* v = std::getenv(name); v && *v) {
        char* end = nullptr;
        float f = std::strtof(v, &end);
        if (end != v) return f;
    }
    return fallback;
}
std::string env_str(const char* name) {
    if (const char* v = std::getenv(name); v) return v;
    return {};
}
}  // namespace

Config config_from_env() {
    Config c;
    c.mode = parse_mode(env_str("MA_UPSCALE_MODE"));
    c.scale = clamp_scale(env_float("MA_UPSCALE_SCALE", 1.0f));
    c.sharpness = clamp_sharpness(env_float("MA_UPSCALE_SHARPNESS", 1.0f));
    c.aa = parse_aa(env_str("MA_AA_MODE"));
    // Named preset wins over a raw scale when the scale looks unset.
    if (std::string p = env_str("MA_UPSCALE_PRESET"); !p.empty()) {
        if (float s = scale_for_preset(p); s > 0) c.scale = s;
    }
    if (c.mode == Mode::Native) c.scale = 1.0f;
    return c;
}

ViewportU32 scale_viewport(ViewportU32 v, float s) {
    ViewportU32 o;
    o.x = static_cast<uint32_t>(std::lround(v.x * s));
    o.y = static_cast<uint32_t>(std::lround(v.y * s));
    o.w = static_cast<uint32_t>(std::max<int64_t>(1, std::lround(v.w * s)));
    o.h = static_cast<uint32_t>(std::max<int64_t>(1, std::lround(v.h * s)));
    return o;
}

RectI32 scale_rect(RectI32 r, float s) {
    RectI32 o;
    o.l = static_cast<int32_t>(std::lround(r.l * s));
    o.t = static_cast<int32_t>(std::lround(r.t * s));
    o.r = static_cast<int32_t>(std::max<int64_t>(o.l + 1, std::lround(r.r * s)));
    o.b = static_cast<int32_t>(std::max<int64_t>(o.t + 1, std::lround(r.b * s)));
    return o;
}

void low_res_size(uint32_t native_w, uint32_t native_h, float s, uint32_t& out_w, uint32_t& out_h) {
    out_w = static_cast<uint32_t>(std::max<int64_t>(1, std::lround(native_w * s)));
    out_h = static_cast<uint32_t>(std::max<int64_t>(1, std::lround(native_h * s)));
}

void SplitDetector::note_clear(bool target_is_backbuffer, bool full_frame_clear) {
    if (target_is_backbuffer && full_frame_clear) {
        world_ = true;
        copy_quads_ = 0;
        hud_ = false;
    }
}

void SplitDetector::note_set_target(bool target_is_backbuffer, bool target_is_lowres) {
    (void)target_is_backbuffer;
    (void)target_is_lowres;
    // Aux RTTs (S2) pass through unscaled by construction: the d3d9 hook only
    // scales viewports while the bound target is the low-res surface, so no
    // detector state is needed here.
}

bool SplitDetector::note_draw(bool pretransformed, bool depth_test, bool is_copy_quad) {
    if (!world_ || hud_) return false;
    if (is_copy_quad && pretransformed && !depth_test) {
        ++copy_quads_;
        return false;
    }
    // HUD start (S4): first pretransformed depth-off draw after the copy quads.
    // Needs >= 2 quads so the first copy quad itself never triggers. City
    // scenes emit a third quad with different blending; it also matches
    // is_copy_quad via its 2048x1024 texture and is skipped the same way.
    // Depth state does NOT matter here: the radar draws its circular mask as
    // a pretransformed quad WITH depth writes before the map tiles. Splitting
    // only on depth-off draws left that mask in the low-res world target, so
    // every map tile then failed the depth test on the native backbuffer and
    // the radar map vanished (only the blips showed). After the post-effect
    // copy quads nothing 3D is left: any pretransformed draw is HUD.
    (void)depth_test;
    if (pretransformed && copy_quads_ >= 2) {
        hud_ = true;
        world_ = false;
        return true;
    }
    return false;
}

}  // namespace ma::gfx::upscale
