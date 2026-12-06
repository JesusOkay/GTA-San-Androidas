// Linux-headless regression test for the runtime glitch classifier
// (host/src/gfx/glitch_probe.hpp). No GL, no EGL, no device: pure C++ over
// 64x36 RGBA snapshots.
//
// The single rule under test: a glitch is a LARGE frame-to-frame change that
// DISAPPEARS on the next sample (A-B-A return). Cuts, loads, logo fades and
// camera turns are also large but persist, so they must stay quiet.
//
// Calibration from real captures and a real 90 s session (docs/selfdiag.md):
//   clean consecutive gameplay frames : mean 0.10-0.60, >32 = 0%
//   scene cut / global brightness     : mean ~9-15,     >32 9-13%, >64 = 0%
//   fast camera turn (LEGITIMATE)     : mean 17-30,     >32 17-40%, neutral
//   loading / hard cut (LEGITIMATE)   : mean 81-93,     ret 23-27 (persistent)
//   real cyan/black glitch            : mean 39-58,     >32 56-58%, red -45.9

#include "gfx/glitch_probe.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace {

using ma::gfx::GlitchProbe;
using Kind = GlitchProbe::Kind;

int failures = 0;

#define CHECK(cond)                                                                     \
    do {                                                                             \
        if (!(cond)) {                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            ++failures;                                                             \
        }                                                                            \
    } while (0)

using Grid = std::array<uint8_t, GlitchProbe::kBytes>;

Grid make(uint8_t base, uint8_t delta = 0, bool (*pick)(int, int) = nullptr) {
    Grid g{};
    for (int y = 0; y < GlitchProbe::kH; ++y) {
        for (int x = 0; x < GlitchProbe::kW; ++x) {
            const int i = (y * GlitchProbe::kW + x) * 4;
            const uint8_t v = (!pick || pick(x, y)) ? static_cast<uint8_t>(base + delta) : base;
            g[i] = g[i + 1] = g[i + 2] = v;
            g[i + 3] = 255;
        }
    }
    return g;
}

bool all(int, int) { return true; }
bool hud_only(int x, int y) { return GlitchProbe::hud(x, y); }

// A cian/black-style corruption: red collapses, cyan rises, most of the frame.
Grid cyan_corruption() {
    Grid g = make(40);
    for (int y = 0; y < GlitchProbe::kH; ++y) {
        for (int x = 0; x < GlitchProbe::kW; ++x) {
            if (GlitchProbe::hud(x, y) || ((x + y) % 3 == 0)) continue;
            const int i = (y * GlitchProbe::kW + x) * 4;
            g[i] = 0;
            g[i + 1] = 255;
            g[i + 2] = 255;
        }
    }
    return g;
}

void settle(GlitchProbe& p, const Grid& g, int n = 6) {
    for (int i = 0; i < n; ++i) p.sample(g.data(), static_cast<uint64_t>(i + 1));
}

void test_warmup_and_stable() {
    GlitchProbe p;
    Grid g = make(40);
    CHECK(p.sample(g.data(), 1).kind == Kind::Warmup);
    auto r = p.sample(g.data(), 2);
    CHECK(r.kind == Kind::Stable);
    CHECK(!r.anomaly);
    CHECK(r.mean == 0.0f);
}

void test_hud_is_ignored() {
    GlitchProbe p;
    settle(p, make(40));
    auto r = p.sample(make(40, 200, hud_only).data(), 7);
    CHECK(r.kind == Kind::Stable);
    CHECK(!r.anomaly);
}

void test_motion_is_not_a_glitch() {
    GlitchProbe p;
    settle(p, make(40));
    auto r = p.sample(make(50).data(), 7);
    CHECK(r.kind == Kind::Motion);
    CHECK(!r.anomaly);
    for (int i = 0; i < 12; ++i) {
        CHECK(!p.sample(make(static_cast<uint8_t>(50 + i)).data(), 8 + i).anomaly);
    }
}

void test_cut_is_not_a_glitch() {
    GlitchProbe p;
    settle(p, make(40));
    // >32 everywhere but >64 nowhere, like the real 2086->2087 cut.
    auto r = p.sample(make(40, 40, all).data(), 7);
    CHECK(r.kind == Kind::Cut);
    CHECK(!r.anomaly);
}

void test_fast_neutral_turn_is_not_a_glitch() {
    // Fast camera turn: mean can reach 30, overlapping a glitch in magnitude.
    GlitchProbe p;
    settle(p, make(40));
    auto b = p.sample(make(140).data(), 7);
    CHECK(!b.anomaly);
    CHECK(b.channel_bias == 0.0f);
    auto c = p.sample(make(180).data(), 8);  // keeps drifting, never returns
    CHECK(!c.anomaly);
    CHECK(c.return_ratio > 0.40f);
}

void test_hard_cut_is_not_a_glitch() {
    // The two FALSE POSITIVES from the real 90 s session: mean ~90, chromatic
    // bias ~31, but ret ~23-27 (persistent). It must stay quiet.
    GlitchProbe p;
    Grid a = make(40);
    settle(p, a);
    Grid b = make(40);
    for (int y = 0; y < GlitchProbe::kH; ++y) {
        for (int x = 0; x < GlitchProbe::kW; ++x) {
            if (GlitchProbe::hud(x, y)) continue;
            const int i = (y * GlitchProbe::kW + x) * 4;
            b[i] = 150; b[i + 1] = 120; b[i + 2] = 120;  // big, chromatic
        }
    }
    auto rb = p.sample(b.data(), 7);
    CHECK(!rb.anomaly);              // never reported immediately
    CHECK(!p.sample(b.data(), 8).anomaly);   // it persists -> a new scene
    CHECK(!p.sample(b.data(), 9).anomaly);
}

void test_chromatic_corruption_is_reported_on_return() {
    // Real cyan/black glitch on a stable scene: detected one sample later,
    // with the frame number of the frame that actually glitched.
    GlitchProbe p;
    Grid a = make(40);
    settle(p, a);
    auto rb = p.sample(cyan_corruption().data(), 7);
    CHECK(!rb.anomaly);             // confirmation is pending
    auto rc = p.sample(a.data(), 8);  // back to A
    CHECK(rc.kind == Kind::Corruption);
    CHECK(rc.anomaly);
    CHECK(rc.frame == 7);
    CHECK(rc.channel_bias < -20.0f);
    CHECK(rc.p64 > 0.08f);
}

void test_anomaly_thumb_is_the_glitch_frame() {
    // The renderer saves one PNG of the offending frame. anomaly_thumb() must
    // return the glitch frame B, NOT the clean return frame C that triggers
    // the (one-sample-late) report.
    GlitchProbe p;
    Grid a = make(40);
    settle(p, a);
    Grid b = cyan_corruption();
    auto rb = p.sample(b.data(), 7);
    CHECK(!rb.anomaly);
    auto rc = p.sample(a.data(), 8);
    CHECK(rc.anomaly);
    CHECK(rc.frame == 7);
    CHECK(p.anomaly_thumb() == b);
    CHECK(p.anomaly_thumb() != a);
}

void test_one_frame_neutral_flicker_is_reported_by_return() {
    // A shadow blob darkening half the frame for one frame: neutral per
    // channel, so only the A-B-A return identifies it.
    GlitchProbe p;
    Grid a = make(80);
    settle(p, a);
    Grid b = make(80);
    for (int y = 0; y < GlitchProbe::kH; ++y) {
        for (int x = 0; x < GlitchProbe::kW / 2; ++x) {
            const int i = (y * GlitchProbe::kW + x) * 4;
            b[i] = b[i + 1] = b[i + 2] = 10;
        }
    }
    CHECK(!p.sample(b.data(), 7).anomaly);
    auto rc = p.sample(a.data(), 8);
    CHECK(rc.kind == Kind::Flicker);
    CHECK(rc.anomaly);
    CHECK(rc.frame == 7);
}

void test_sustained_chromatic_corruption_is_reported() {
    // A corrupted feed that never returns: still reported after 3 consecutive
    // chromatic outliers (a real scene would stabilise immediately).
    GlitchProbe p;
    settle(p, make(40));
    Grid c = cyan_corruption();
    CHECK(!p.sample(c.data(), 7).anomaly);
    Grid d = cyan_corruption();
    for (int y = 0; y < GlitchProbe::kH; ++y) {
        for (int x = 0; x < GlitchProbe::kW; ++x) {
            const int i = (y * GlitchProbe::kW + x) * 4;
            if (!GlitchProbe::hud(x, y)) d[i + 1] = static_cast<uint8_t>(255 - x);
        }
    }
    CHECK(!p.sample(d.data(), 8).anomaly);
    auto r = p.sample(c.data(), 9);
    CHECK(r.kind == Kind::Corruption);
    CHECK(r.anomaly);
}

void test_scene_change_is_not_reported() {
    GlitchProbe p;
    settle(p, make(40));
    auto first = p.sample(make(200).data(), 7);  // big neutral change
    CHECK(!first.anomaly);
    auto second = p.sample(cyan_corruption().data(), 8);  // big chromatic change, no return
    CHECK(!second.anomaly);
}

void test_moderate_channel_bias_is_not_a_glitch() {
    GlitchProbe p;
    settle(p, make(40));
    Grid b = make(140);
    for (int y = 0; y < GlitchProbe::kH; ++y) {
        for (int x = 0; x < GlitchProbe::kW; ++x) {
            b[(y * GlitchProbe::kW + x) * 4] = 152;  // bias ~ +12, not a collapse
        }
    }
    auto r = p.sample(b.data(), 7);
    CHECK(r.p64 > 0.5f);
    CHECK(std::fabs(r.channel_bias) < 20.0f);
    CHECK(!r.anomaly);
    CHECK(!p.sample(b.data(), 8).anomaly);
}

void test_reset() {
    GlitchProbe p;
    settle(p, make(40));
    p.reset();
    CHECK(p.sample(make(40).data(), 1).kind == Kind::Warmup);
}

}  // namespace

int main() {
    test_warmup_and_stable();
    test_hud_is_ignored();
    test_motion_is_not_a_glitch();
    test_cut_is_not_a_glitch();
    test_fast_neutral_turn_is_not_a_glitch();
    test_hard_cut_is_not_a_glitch();
    test_chromatic_corruption_is_reported_on_return();
    test_anomaly_thumb_is_the_glitch_frame();
    test_one_frame_neutral_flicker_is_reported_by_return();
    test_sustained_chromatic_corruption_is_reported();
    test_scene_change_is_not_reported();
    test_moderate_channel_bias_is_not_a_glitch();
    test_reset();
    if (failures) {
        std::printf("test_glitch_probe: %d checks failed\n", failures);
        return 1;
    }
    std::printf("test_glitch_probe: all checks passed (13 scenarios, A-B-A confirmation)\n");
    return 0;
}
