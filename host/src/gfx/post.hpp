#pragma once

// Spatial-upscaling host logic (render-scale + HUD split).
// Pure C++23, no GL/EGL/D3D9 dependency: unit-testable on Linux.
// GL dispatch lives in renderer_gles.cpp; D3D9 stream hooks in d3d9.cpp.

#include <cstdint>
#include <string>

namespace ma::gfx::upscale {

enum class Mode : uint8_t { Native, Bilinear, Bicubic, Fsr1, Sgsr1, Sgsr2, ArmAsr };

// Modes that run the temporal path (jitter, camera MVs, history).
inline constexpr bool temporal_mode(Mode m) { return m == Mode::Sgsr2 || m == Mode::ArmAsr; }
enum class Aa : uint8_t { Off, Fxaa };

struct Config {
    Mode mode = Mode::Native;
    float scale = 1.0f;      // world linear scale, (0.25, 1.0]; 1.0 == native
    float sharpness = 1.0f;  // 0.0 (sharpest) .. 2.0 (softest); FSR convention
    Aa aa = Aa::Off;

    bool active() const { return mode != Mode::Native && scale < 1.0f && scale >= 0.25f; }
    float sharp_coeff() const;  // 2^-sharpness
};

// Akionka preset scales (docs/modern/04 §2a): UltraQuality 0.77 / Quality 0.67
// / Balanced 0.59 / Performance 0.50. Returns -1 for unknown names.
float scale_for_preset(const std::string& name);

// Parse helpers (env + settings overlay done by the caller). Never throw.
Mode parse_mode(const std::string& s);
Aa parse_aa(const std::string& s);
float clamp_scale(float s);
float clamp_sharpness(float s);

// Config from MA_UPSCALE_* / MA_AA_MODE env only (mod_settings overlay applied
// by d3d9.cpp, which must tolerate the keys not existing in the schema yet).
// shortcut: env-only here so Linux ctest needs no host settings runtime;
// upgrade: move the mod_settings overlay here once the schema has the keys.
Config config_from_env();

// Viewport/scissor scaling: D3D rows map 1:1 onto GL FBO rows, so every
// coordinate scales linearly. Rounded to the nearest pixel; widths/heights
// clamp to >= 1, origins clamp to >= 0.
struct ViewportU32 {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t w = 1;
    uint32_t h = 1;
};
struct RectI32 {
    int32_t l = 0;
    int32_t t = 0;
    int32_t r = 1;
    int32_t b = 1;
};

ViewportU32 scale_viewport(ViewportU32 v, float s);
RectI32 scale_rect(RectI32 r, float s);
void low_res_size(uint32_t native_w, uint32_t native_h, float s, uint32_t& out_w, uint32_t& out_h);

// Upscaler shader constants: single definition shared by the GLES and Vulkan
// passes (host/src/gfx/upscale_shaders.hpp documents the shader side).
struct Vec4f {
    float x = 0, y = 0, z = 0, w = 0;
    bool operator==(const Vec4f&) const = default;
};
// EASU and bicubic: (inW, inH, 1/inW, 1/inH) of the LOW-res source. The
// shader derives its source position as uv * in - 0.5, which equals AMD's
// con0/con1 setup (in/out ratio and 0.5*in/out - 0.5) for a full-target quad.
inline Vec4f easu_params(uint32_t in_w, uint32_t in_h) {
    const float w = static_cast<float>(in_w ? in_w : 1);
    const float h = static_cast<float>(in_h ? in_h : 1);
    return {w, h, 1.0f / w, 1.0f / h};
}
// RCAS runs on the OUTPUT-sized EASU result: (1/outW, 1/outH, 2^-sharpness, 0).
// `coeff` is Config::sharp_coeff() (already 2^-stops), never the raw stops.
inline Vec4f rcas_params(uint32_t out_w, uint32_t out_h, float coeff) {
    return {1.0f / static_cast<float>(out_w ? out_w : 1), 1.0f / static_cast<float>(out_h ? out_h : 1), coeff, 0.0f};
}
// SGSR1 ViewportInfo = (1/inW, 1/inH, inW, inH) of the low-res source.
inline Vec4f sgsr1_viewport(uint32_t in_w, uint32_t in_h) {
    const float w = static_cast<float>(in_w ? in_w : 1);
    const float h = static_cast<float>(in_h ? in_h : 1);
    return {1.0f / w, 1.0f / h, w, h};
}
inline constexpr float kSgsr1EdgeThreshold = 8.0f / 255.0f;  // Qualcomm default
inline constexpr float kSgsr1EdgeSharpness = 2.0f;           // Qualcomm default

// Frame-phase detector: world starts at a frame-start backbuffer Clear,
// HUD starts at the first pretransformed depth-off draw after the post-effect
// copy quads (two prim=4 n=6 pre=1 tex0=2048x1024 blend 5/2 quads, three in
// city scenes). Pure logic: the caller feeds D3D9-stream observables.
class SplitDetector {
  public:
    void reset_frame() {
        world_ = false;
        copy_quads_ = 0;
        hud_ = false;
    }
    void note_clear(bool target_is_backbuffer, bool full_frame_clear);
    void note_set_target(bool target_is_backbuffer, bool target_is_lowres);
    // Returns true on the draw that starts the HUD (caller runs the upscale).
    bool note_draw(bool pretransformed, bool depth_test, bool is_copy_quad);
    bool world() const { return world_; }
    bool hud() const { return hud_; }
    int copy_quads() const { return copy_quads_; }

  private:
    bool world_ = false;
    int copy_quads_ = 0;
    bool hud_ = false;
};

// PERF-LOWRES: a backbuffer read during the world phase must observe
// native-sized pixels, so d3d9.cpp refreshes the native backbuffer via
// upscale_now() first. That refresh is a fullscreen blit (or shader pass)
// plus full CPU-GPU syncs inside read_back - a fixed cost that survives any
// render-scale reduction. Consecutive reads with no world draws between them
// observe identical pixels, so only the first one refreshes. Pure logic.
class ReadCoalescer {
  public:
    void on_world_open() { dirty_ = true; }
    void on_world_draw() { dirty_ = true; }
    void on_world_closed() { dirty_ = false; }
    // True when the caller must refresh before reading; consumes the flag.
    bool need_refresh() {
        if (!dirty_) return false;
        dirty_ = false;
        return true;
    }

  private:
    bool dirty_ = false;
};

// Finish condition for the d3d9 hook (regression lock for the HUD-split
// path): run the upscale when the split just fired (hud; note hud implies
// !world after the transition) or at present when the world never closed
// (world). Checking world() alone skips the main path.
inline bool should_finish(bool world, bool hud) { return world || hud; }

// Frame-open predicate for the dev_clear hook (regression lock for the menu
// gate, docs/audit4/21): redirect to the low-res target only when the config
// is active, the clear targets the whole backbuffer, and the frontend menu
// is closed (contract mods/settings.yaml: HUD, text, radar and menus stay at
// full resolution). Menu/loading frames never open the world phase, so the
// present fallback has nothing to upscale there either.
inline bool should_open_world(const Config& cfg, bool target_is_backbuffer, bool full_frame_clear,
                              bool menu_active) {
    return cfg.active() && target_is_backbuffer && full_frame_clear && !menu_active;
}

// Short mode name for the [UPSCALE]/diag log lines (single definition so the
// hook and the diagnostics cannot disagree).
inline const char* mode_name(Mode m) {
    switch (m) {
    case Mode::Bilinear: return "bilinear";
    case Mode::Bicubic: return "bicubic";
    case Mode::Fsr1: return "fsr1";
    case Mode::Sgsr1: return "sgsr1";
    case Mode::Sgsr2: return "sgsr2";
    case Mode::ArmAsr: return "armasr";
    case Mode::Native: return "native";
    }
    return "native";
}

}  // namespace ma::gfx::upscale
