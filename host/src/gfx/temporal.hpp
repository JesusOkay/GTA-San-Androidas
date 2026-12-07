#pragma once

// Temporal-upscaling host logic: sub-pixel jitter, camera motion vectors and
// history-reset policy. Backend-neutral pure C++23 (no GL/VK/D3D9 dependency),
// unit-testable on Linux. GPU dispatch lives in renderer_gles.cpp /
// renderer_vulkan.cpp; the D3D9 stream hooks live in d3d9.cpp.
//
// Conventions (locked by tests/gfx/test_temporal.cpp):
// - Matrices are row-major, row-vector (ma::gfx::Matrix): clip = v * M.
// - NDC is D3D-style: x right, y UP, depth [0,1] (non-reversed). The UV space
//   of every upscale target has (0,0) at the TOP-LEFT (D3D row order), so a
//   screen shift of (+jx, +jy) pixels (right/down) is NDC (+2jx/w, -2jy/h).
//   This matches SGSR2's REQUEST_NDC_Y_UP branch (see THIRD_PARTY_SGSR2.md).
// - Jitter is in RENDER-resolution pixels, range [-0.5, 0.5] (SGSR2 spec).

#include "ff.hpp"

#include <cmath>
#include <cstdint>

namespace ma::gfx::temporal {

// Halton radical inverse (bases 2 and 3, the sequence every vendor's TAA and
// SGSR2 document). Index is 1-based: halton_index(0) is the first frame.
inline float halton(uint32_t index, uint32_t base) {
    float f = 1.0f;
    float r = 0.0f;
    uint32_t i = index + 1;
    while (i != 0) {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(i % base);
        i /= base;
    }
    return r;
}

struct Jitter {
    float x = 0.0f;  // render pixels, [-0.5, 0.5]
    float y = 0.0f;
};

// Jitter for a 0-based temporal frame. Cutscenes/menus pass zero instead.
inline Jitter frame_jitter(uint64_t frame) {
    const uint32_t i = static_cast<uint32_t>(frame & 0xffffffffu);
    return {halton(i, 2) - 0.5f, halton(i, 3) - 0.5f};
}

// NDC offset of a pixel shift (render-target size). y negated: screen pixels
// run down, NDC y runs up.
inline void jitter_ndc(float jx_px, float jy_px, float w, float h, float& dx, float& dy) {
    dx = (w > 0.0f) ? 2.0f * jx_px / w : 0.0f;
    dy = (h > 0.0f) ? -2.0f * jy_px / h : 0.0f;
}

// Jittered projection: clip.xy += d * clip.w. In column terms col0 += dx*col3,
// col1 += dy*col3, which for D3D perspective (col3 = (0,0,1,0)) is m[8] += dx,
// m[9] += dy. The stored matrix is never mutated: the hook jitters a copy for
// build_uniforms only, so GetTransform and the MV path stay un-jittered.
// shortcut: general column form (also correct for ortho); upgrade: nothing,
// this is the complete form.
inline Matrix jittered_projection(const Matrix& p, float jx_px, float jy_px, float w, float h) {
    float dx = 0.0f;
    float dy = 0.0f;
    jitter_ndc(jx_px, jy_px, w, h, dx, dy);
    Matrix o = p;
    o.m[0] += dx * p.m[3];
    o.m[4] += dx * p.m[7];
    o.m[8] += dx * p.m[11];
    o.m[12] += dx * p.m[15];
    o.m[1] += dy * p.m[3];
    o.m[5] += dy * p.m[7];
    o.m[9] += dy * p.m[11];
    o.m[13] += dy * p.m[15];
    return o;
}

// 4x4 inverse (Gauss-Jordan with partial pivot). ok=false on singular input;
// the caller must reset history then (never feed garbage to the upscaler).
inline Matrix invert4(const Matrix& m, bool& ok) {
    float a[4][8];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) a[r][c] = m.m[r * 4 + c];
        for (int c = 0; c < 4; ++c) a[r][4 + c] = (r == c) ? 1.0f : 0.0f;
    }
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r) {
            if (std::fabs(a[r][c]) > std::fabs(a[piv][c])) piv = r;
        }
        if (std::fabs(a[piv][c]) < 1e-12f) {
            ok = false;
            return Matrix{};
        }
        if (piv != c) {
            for (int k = 0; k < 8; ++k) {
                float t = a[c][k];
                a[c][k] = a[piv][k];
                a[piv][k] = t;
            }
        }
        float d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            float f = a[r][c];
            for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    Matrix o;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) o.m[r * 4 + c] = a[r][4 + c];
    }
    ok = true;
    return o;
}

inline Matrix view_proj(const Matrix& view, const Matrix& proj) { return multiply(view, proj); }

// SGSR2 clipToPrevClip for THIS engine (D3D row-major, row-vector:
// prevClip_row = currClip_row * C2P, so C2P = inv(currVP) * prevVP with the
// standard product). This is the transpose of the README's
// `previous_view_proj * inv_view_proj`, which is written for the GLM
// column-vector sample: the same shader source applies its Params block
// column-style to GLM column-major memory but row-style to D3D row-major
// memory (GLSL column i IS D3D row i), so the memory content must be the
// row-map here. A non-commuting scale/translate pair pins this down (see
// test_reproject_perspective_roundtrip); ok=false on singular input.
inline Matrix clip_to_prev(const Matrix& prev_vp, const Matrix& curr_vp, bool& ok) {
    Matrix inv = invert4(curr_vp, ok);
    if (!ok) return Matrix{};
    return multiply(inv, prev_vp);
}

// Sum of absolute element differences (the README bSameCamera snippet).
inline float vp_diff(const Matrix& a, const Matrix& b) {
    float d = 0.0f;
    for (int i = 0; i < 16; ++i) d += std::fabs(a.m[i] - b.m[i]);
    return d;
}

// Same-camera test, verbatim README threshold (informational: the 2-pass-FS
// shaders declare bSameCamera but do not branch on it; ArmASR will need it).
inline bool same_camera(const Matrix& curr_vp, const Matrix& prev_vp) { return vp_diff(curr_vp, prev_vp) < 1e-5f; }

// Camera cut (teleport): history is useless, reset. Normal per-frame motion
// changes VP elements by << 0.1; a map-wide teleport changes translation by
// hundreds. INFERRED threshold, validated by the offscreen cut test.
inline constexpr float kCutThreshold = 0.25f;
inline bool is_cut(const Matrix& curr_vp, const Matrix& prev_vp) {
    return vp_diff(curr_vp, prev_vp) > kCutThreshold;
}

// D3D perspective projection parameters for the SGSR2 UBO. Falls back to
// neutral values for non-perspective matrices (no reset: menus never open
// the world phase, so this only fires on exotic world cameras).
inline float fov_h_tan(const Matrix& proj, float aspect) {
    if (std::fabs(proj.m[5]) < 1e-6f) return 1.0f;
    return aspect / proj.m[5];
}
inline float camera_near(const Matrix& proj) {
    if (std::fabs(proj.m[10]) < 1e-6f) return 0.1f;
    return -proj.m[14] / proj.m[10];
}

// D3D LH perspective: m10 = f/(f-n), m14 = -n*f/(f-n) => f = m14 / (1 - m10).
inline float camera_far(const Matrix& proj) {
    const float d = 1.0f - proj.m[10];
    if (std::fabs(d) < 1e-6f) return 1000.0f;
    const float f = proj.m[14] / d;
    return f > camera_near(proj) ? f : 1000.0f;
}

// Camera-only motion vector (clip units) for a pixel: reproject depth
// through clipToPrevClip, exactly like sgsr2_convert.fs (Y_UP branch).
// Row-vector like the engine: prev = curr_row * C2P. screen = (2u-1, 1-2v)
// with (0,0) top-left; depth is D3D [0,1].
inline void reproject(float u, float v, float depth01, const Matrix& clip_to_prev, float& mx, float& my) {
    float px = 2.0f * u - 1.0f;
    float py = 1.0f - 2.0f * v;
    float cx = px * clip_to_prev.m[0] + py * clip_to_prev.m[4] + depth01 * clip_to_prev.m[8] + clip_to_prev.m[12];
    float cy = px * clip_to_prev.m[1] + py * clip_to_prev.m[5] + depth01 * clip_to_prev.m[9] + clip_to_prev.m[13];
    float cw = px * clip_to_prev.m[3] + py * clip_to_prev.m[7] + depth01 * clip_to_prev.m[11] + clip_to_prev.m[15];
    if (std::fabs(cw) < 1e-9f) {
        mx = my = 0.0f;
        return;
    }
    mx = px - cx / cw;
    my = py - cy / cw;
}

// SGSR2 UBO fill-ins with no engine source (documented INFERRED/tunable):
// no HDR/exposure in this pipeline (LDR backbuffer) -> preExposure 1.
inline constexpr float kPreExposure = 1.0f;
// History trust for static-but-unconverged pixels (FSR2-class value).
inline constexpr float kMinLerpContribution = 0.1f;
// Viewport scale per axis: display/render (box widening at high ratios).
inline void scale_ratio(float render_w, float render_h, float display_w, float display_h, float& sx, float& sy) {
    sx = (render_w > 0.0f) ? display_w / render_w : 1.0f;
    sy = (render_h > 0.0f) ? display_h / render_h : 1.0f;
}

// History-reset policy, one predicate so d3d9 and the tests agree.
struct ResetCause {
    bool mode_changed = false;    // upscale.mode/scale/size changed
    bool menu_open = false;       // frontend menu was open (no world rendered)
    bool cutscene_edge = false;   // cutscene flag 0->1
    bool camera_cut = false;      // is_cut() on the frame VP
    bool device_reset = false;    // dev_reset ran
    bool no_history = false;      // first temporal frame ever / textures (re)created
};
inline bool needs_reset(const ResetCause& c) {
    return c.mode_changed || c.menu_open || c.cutscene_edge || c.camera_cut || c.device_reset || c.no_history;
}

}  // namespace ma::gfx::temporal
