#pragma once

// Runtime self-diagnostic for the Android GLES backend.
//
// The old instrumentation logged a "[GLITCH]" line for EVERY frame and was
// removed because it cost too much and cried wolf. This one compares a tiny
// downsampled copy of the backbuffer (64x36 RGBA = 9216 bytes) against the
// previous sample, keeps a rolling baseline, and only reports an anomaly.
//
// The single physical rule, calibrated against real captures AND a real 90 s
// session (docs/selfdiag.md):
//
//   A glitch is a LARGE frame-to-frame change that DISAPPEARS on the next
//   sample (A-B-A return). A cut, a level load, a logo fade or a camera turn
//   is also large but PERSISTS (it never returns to the previous image).
//
// Magnitude alone cannot separate them: a fast camera turn reaches mean 30
// (glitch: 39), and a loading screen reaches mean 93. Colour alone is fragile:
// turns measure |bias| 9-15.5, fades 30-33, the real cyan/black glitch -45.9.
// The A-B-A return is what actually discriminates, so ALL anomalies are
// confirmed one sample later and reported with the frame that glitched.
//
// Calibration data (real PNGs, docs/selfdiag.md):
//   clean consecutive gameplay frames : mean 0.10-0.60, >32 = 0%
//   scene cut / global brightness     : mean ~9-15,     >32 9-13%, >64 = 0%
//   fast camera turn (legitimate)     : mean 17-30,     >32 17-40%, neutral
//   real cyan/black glitch            : mean 39-58,     >32 56-58%, red -45.9
//   90 s session false positives      : mean 81-93, ret 23-27 (persistent)
//
// Pure C++ (no GL/EGL) so the classifier is unit-testable on Linux:
// tests/gfx/test_glitch_probe.cpp.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace ma::gfx {

class GlitchProbe {
public:
    static constexpr int kW = 64;
    static constexpr int kH = 36;
    static constexpr std::size_t kBytes = static_cast<std::size_t>(kW) * kH * 4;
    static constexpr int kHistory = 16;

    enum class Kind { Warmup, Stable, Motion, Cut, Flicker, Corruption };

    static const char* name(Kind k) {
        switch (k) {
        case Kind::Warmup: return "WARMUP";
        case Kind::Stable: return "STABLE";
        case Kind::Motion: return "MOTION";
        case Kind::Cut: return "CUT";
        case Kind::Flicker: return "FLICKER";
        case Kind::Corruption: return "CORRUPTION";
        }
        return "?";
    }

    struct Result {
        Kind kind = Kind::Warmup;
        float mean = 0.0f;      // |cur - prev| mean over masked cells
        float p32 = 0.0f;       // fraction with max-channel diff > 32
        float p64 = 0.0f;
        float p150 = 0.0f;
        float bbox = 0.0f;      // area fraction of bounding box of >64 cells
        float channel_bias = 0.0f;  // mean(dR - (dG+dB)/2) over changed cells
        float baseline = 0.0f;
        float return_ratio = 0.0f;  // AC / AB; ~0 for a one-frame glitch
        uint64_t frame = 0;     // frame the finding refers to (the glitch frame)
        bool anomaly = false;
    };

    // HUD/minimap/money/clock/mission-text cells change legitimately.
    // Calibrated mask (docs/selfdiag/agent-temporal.md §1.1): keeps 91% of cells.
    static bool hud(int x, int y) {
        return (y < 7 && x < 8) ||          // top-left: mission text
               (y < 4 && x >= 52) ||       // top-right: money / clock / wanted
               (y >= 30 && x >= 54) ||     // bottom-right: weapon / ammo
               (y >= 32 && x < 9);         // bottom-left: zone name
    }

    Result sample(const uint8_t* rgba, uint64_t frame = 0) {
        Result r;
        r.frame = frame;
        if (!has_prev_) {
            std::copy_n(rgba, kBytes, prev_.begin());
            has_prev_ = true;
            return r;
        }

        const Metrics bc = measure(rgba, prev_.data());
        fill(r, bc);
        r.baseline = median();
        const float mad = std::max(0.5f, median_absolute_deviation(r.baseline));
        const bool warm = hist_n_ < 4;
        const float spike = std::max(kFloorMean, r.baseline + kMadScale * mad + 1.0f);
        const bool outlier = !warm && bc.mean > spike;

        if (has_prev2_) {
            r.return_ratio = measure(rgba, prev2_.data()).mean / std::max(kFloorMean, last_ab_.mean);
        }

        // Confirm the PREVIOUS pair now that we have the third sample.
        if (last_ab_.outlier) {
            if (r.return_ratio < kReturnThreshold) {
                // A-B-A: the previous sample was a transient glitch. Report it
                // with its own metrics and its own frame number.
                fill(r, last_ab_);
                r.return_ratio = 0.0f;
                r.frame = last_ab_.frame;
                r.kind = std::fabs(last_ab_.channel_bias) > kChannelBias ? Kind::Corruption : Kind::Flicker;
                r.anomaly = true;
                persistent_ = 0;
                emit(r, bc, rgba, frame, outlier);
                return r;
            }
            // It did NOT return: a cut/turn/load. Only a SUSTAINED, clearly
            // chromatic outlier is worth reporting (a corrupted feed, not a
            // new scene); a neutral one is always legitimate motion.
            if (outlier && std::fabs(bc.channel_bias) > kChannelBias &&
                std::fabs(last_ab_.channel_bias) > kChannelBias) {
                if (++persistent_ >= kPersistentFrames) {
                    r.kind = Kind::Corruption;
                    r.anomaly = true;
                    persistent_ = 0;
                    emit(r, bc, rgba, frame, outlier);
                    return r;
                }
            } else {
                persistent_ = 0;
            }
        }

        // Current pair: classify, but never report yet (wait for confirmation).
        if (bc.mean < kFloorMean && bc.p32 < 0.01f) {
            r.kind = Kind::Stable;
        } else if (bc.p64 < 0.01f && bc.p32 > 0.05f) {
            r.kind = Kind::Cut;  // uniform brightness / scene change
        } else {
            r.kind = Kind::Motion;
        }
        emit(r, bc, rgba, frame, outlier);
        return r;
    }

    void reset() {
        has_prev_ = has_prev2_ = false;
        hist_n_ = hist_at_ = 0;
        persistent_ = 0;
        last_ab_ = {};
        prev_.fill(0);
        prev2_.fill(0);
    }

    // After an A-B-A anomaly is confirmed, emit() has moved the glitch frame
    // (B) into prev2_ and the clean return frame (C) into prev_. This gives
    // the renderer the EXACT offending thumbnail, not the following frame, so
    // it can save one tiny PNG / compute metrics of the real glitch.
    const std::array<uint8_t, kBytes>& anomaly_thumb() const { return prev2_; }

private:
    struct Metrics {
        float mean = 0.0f, p32 = 0.0f, p64 = 0.0f, p150 = 0.0f, bbox = 0.0f;
        float channel_bias = 0.0f;
    };

    struct Pair : Metrics {
        bool outlier = false;
        uint64_t frame = 0;
    };

    static constexpr float kFloorMean = 2.0f;
    static constexpr float kMadScale = 3.0f;
    // Only decides CORRUPTION vs FLICKER once the A-B-A return is confirmed,
    // so it is an indicator, not a hard detection threshold.
    static constexpr float kChannelBias = 20.0f;
    static constexpr float kReturnThreshold = 0.40f;
    static constexpr int kPersistentFrames = 3;

    static void fill(Result& r, const Metrics& m) {
        r.mean = m.mean;
        r.p32 = m.p32;
        r.p64 = m.p64;
        r.p150 = m.p150;
        r.bbox = m.bbox;
        r.channel_bias = m.channel_bias;
    }

    static Metrics measure(const uint8_t* a, const uint8_t* b) {
        Metrics m;
        int cells = 0, changed = 0;
        double sum = 0.0, bias = 0.0;
        int n32 = 0, n64 = 0, n150 = 0;
        int minx = kW, miny = kH, maxx = -1, maxy = -1;
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                if (hud(x, y)) {
                    continue;
                }
                const int i = (y * kW + x) * 4;
                int d = 0;
                for (int c = 0; c < 3; ++c) {
                    const int va = a[i + c], vb = b[i + c];
                    d = std::max(d, va > vb ? va - vb : vb - va);
                }
                ++cells;
                sum += d;
                if (d > 32) {
                    ++n32;
                    ++changed;
                    const double dr = static_cast<int>(a[i]) - static_cast<int>(b[i]);
                    const double dg = static_cast<int>(a[i + 1]) - static_cast<int>(b[i + 1]);
                    const double db = static_cast<int>(a[i + 2]) - static_cast<int>(b[i + 2]);
                    bias += dr - (dg + db) * 0.5;
                }
                if (d > 64) {
                    ++n64;
                    minx = std::min(minx, x);
                    maxx = std::max(maxx, x);
                    miny = std::min(miny, y);
                    maxy = std::max(maxy, y);
                }
                if (d > 150) ++n150;
            }
        }
        const float inv = 1.0f / static_cast<float>(cells);
        m.mean = static_cast<float>(sum * inv);
        m.p32 = n32 * inv;
        m.p64 = n64 * inv;
        m.p150 = n150 * inv;
        m.bbox = maxx < 0 ? 0.0f
                          : static_cast<float>((maxx - minx + 1) * (maxy - miny + 1)) / (kW * kH);
        m.channel_bias = changed ? static_cast<float>(bias / changed) : 0.0f;
        return m;
    }

    void emit(const Result&, const Metrics& bc, const uint8_t* rgba, uint64_t frame, bool outlier) {
        // The pair just measured becomes "AB" for the next sample.
        static_cast<Metrics&>(last_ab_) = bc;
        last_ab_.outlier = outlier;
        last_ab_.frame = frame;

        std::copy_n(prev_.begin(), kBytes, prev2_.begin());
        std::copy_n(rgba, kBytes, prev_.begin());
        has_prev2_ = true;
        hist_[hist_at_] = bc.mean;
        hist_at_ = (hist_at_ + 1) % kHistory;
        hist_n_ = std::min(hist_n_ + 1, kHistory);
    }

    float median() const {
        if (hist_n_ == 0) return 0.0f;
        std::array<float, kHistory> v{};
        for (int i = 0; i < hist_n_; ++i) v[i] = hist_[i];
        std::sort(v.begin(), v.begin() + hist_n_);
        const int m = hist_n_ / 2;
        return hist_n_ % 2 ? v[m] : (v[m - 1] + v[m]) * 0.5f;
    }

    float median_absolute_deviation(float center) const {
        if (hist_n_ == 0) return 0.0f;
        std::array<float, kHistory> v{};
        for (int i = 0; i < hist_n_; ++i) v[i] = std::fabs(hist_[i] - center);
        std::sort(v.begin(), v.begin() + hist_n_);
        const int m = hist_n_ / 2;
        return hist_n_ % 2 ? v[m] : (v[m - 1] + v[m]) * 0.5f;
    }

    std::array<uint8_t, kBytes> prev_{};
    std::array<uint8_t, kBytes> prev2_{};
    bool has_prev_ = false;
    bool has_prev2_ = false;
    std::array<float, kHistory> hist_{};
    int hist_n_ = 0;
    int hist_at_ = 0;
    int persistent_ = 0;
    Pair last_ab_{};
};

}  // namespace ma::gfx
