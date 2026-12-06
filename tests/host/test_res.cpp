// RES: resolution ladder, mode list rebuild, and present-fit math.
// Pure logic only (settings.cpp + present_fit.cpp), builds on Linux
// without sa-host-core; platform::display_pixels is stubbed.
#include "check.hpp"

#include "platform/present_fit.hpp"
#include "settings.hpp"

#include <algorithm>
#include <vector>

using namespace ma::host;
using namespace ma::host::platform;

namespace ma::host::platform {
// Test stub: the live surface size. window_android.cpp is not compiled in.
static DisplayMode g_test_display{1280, 720};
DisplayMode display_pixels(uint32_t) { return g_test_display; }
}  // namespace ma::host::platform

namespace {

bool has(const std::vector<DisplayMode>& l, DisplayMode m) { return std::ranges::find(l, m) != l.end(); }

// Properties every generated list must have, whatever the panel.
void check_list_valid(const std::vector<DisplayMode>& l, DisplayMode native) {
    CHECK(has(l, native));
    for (size_t i = 0; i < l.size(); ++i) {
        CHECK(l[i].width >= 640 && l[i].height >= 360);
        CHECK(static_cast<uint64_t>(l[i].width) * l[i].height <= 4800ull * 2700);
        CHECK(l[i].width % 2 == 0 && l[i].height % 2 == 0);
        for (size_t j = 0; j < i; ++j) {
            CHECK(!(l[i] == l[j]));
            CHECK(static_cast<uint64_t>(l[j].width) * l[j].height <= static_cast<uint64_t>(l[i].width) * l[i].height);
        }
    }
}

void test_ladder_v2244() {
    // vivo V2244 panel: 2400x1080 (20:9).
    DisplayMode native{2400, 1080};
    auto l = resolution_ladder(native);
    check_list_valid(l, native);
    CHECK(l.size() == 23);
    // Standard heights at the panel aspect: 360p, 480p, 540p, 720p, 900p, 1080p, 1440p.
    for (DisplayMode m : {DisplayMode{800, 360}, {1066, 480}, {1200, 540}, {1600, 720}, {2000, 900}, {2400, 1080},
                          {3200, 1440}}) {
        CHECK(has(l, m));
    }
    // Fractions that survive the merge (67 % ~ 720p, 33 % ~ 360p, 80 % ~ 900p yield to the standard height).
    for (DisplayMode m : {DisplayMode{960, 432}, {1440, 648}, {1800, 810}, {2160, 972}}) {
        CHECK(has(l, m));
    }
    CHECK(!has(l, DisplayMode{1608, 722}) && !has(l, DisplayMode{792, 356}));
    // Super-sampling: 125 / 150 / 200 %.
    for (DisplayMode m : {DisplayMode{3000, 1350}, {3600, 1620}, {4800, 2160}}) {
        CHECK(has(l, m));
    }
    // Other aspects, below the panel only.
    for (DisplayMode m : {DisplayMode{640, 480}, {960, 720}, {1280, 720}, {1920, 1080}, {1152, 720}}) {
        CHECK(has(l, m));
    }
    CHECK(!has(l, DisplayMode{2560, 1440}));
}

void test_ladder_fold5() {
    // Galaxy Z Fold5 cover: 2316x904 (~23.1:9), inner: 2176x1812 (~6:5).
    DisplayMode cover{2316, 904};
    auto c = resolution_ladder(cover);
    check_list_valid(c, cover);
    CHECK(has(c, DisplayMode{1158, 452}) && has(c, DisplayMode{2084, 812}) && has(c, DisplayMode{4632, 1808}));
    DisplayMode inner{2176, 1812};
    auto i = resolution_ladder(inner);
    check_list_valid(i, inner);
    CHECK(has(i, DisplayMode{640, 480}) && i.size() > 8);
    // 200 % of the inner panel is 4352x3624 = 15.8 M pixels: over the budget, so not offered.
    CHECK(!has(i, DisplayMode{4352, 3624}));
}

void test_ladder_hd_and_portrait() {
    DisplayMode hd{1280, 720};
    auto l = resolution_ladder(hd);
    check_list_valid(l, hd);
    CHECK(has(l, DisplayMode{640, 360}) && has(l, DisplayMode{960, 540}) && has(l, DisplayMode{2560, 1440}));
    // 16:9 panel: 4:3 and 16:10 below it are extras; 16:9 is the ladder itself (852x480 = 480p).
    CHECK(has(l, DisplayMode{960, 720}) && has(l, DisplayMode{1152, 720}) && has(l, DisplayMode{852, 480}));
    // Portrait input (rotated cover): same modes, rotated.
    DisplayMode portrait{720, 1280};
    auto p = resolution_ladder(portrait);
    CHECK(p.size() == l.size());
    for (DisplayMode m : l) {
        CHECK(has(p, DisplayMode{m.height, m.width}));
    }
}

void test_ladder_degenerate() {
    CHECK(resolution_ladder({0, 0}).empty());
    CHECK(resolution_ladder({0, 1080}).empty());
    // Tiny native: native stays (the game started in it), nothing below 640x360 is invented.
    auto tiny = resolution_ladder({320, 240});
    CHECK(has(tiny, DisplayMode{320, 240}));
    for (DisplayMode m : tiny) {
        CHECK((m == DisplayMode{320, 240}) || (m.width >= 640 && m.height >= 360));
    }
    // Huge native: dropped when over the pixel budget except native itself.
    auto uhd = resolution_ladder({3840, 2160});
    CHECK(has(uhd, DisplayMode{3840, 2160}) && !has(uhd, DisplayMode{7680, 4320}));
}

void test_mode_list_native_first() {
    // Configured == native (what GameActivity passes): native first (RW mode 1, the first-run default),
    // the ladder deduplicated and ascending after it.
    auto list = build_mode_list({2400, 1080}, {}, {2400, 1080});
    CHECK(list.size() == 23);
    CHECK(!list.empty() && list.front() == (DisplayMode{2400, 1080}));
    CHECK(std::ranges::count(list, DisplayMode{2400, 1080}) == 1);
    CHECK(has(list, DisplayMode{1200, 540}) && has(list, DisplayMode{4800, 2160}) && has(list, DisplayMode{800, 360}));
    for (size_t i = 2; i < list.size(); ++i) {
        CHECK(static_cast<uint64_t>(list[i - 1].width) * list[i - 1].height <=
              static_cast<uint64_t>(list[i].width) * list[i].height);
    }
    // The saved gta_sa.set index must mean the same mode on every launch: the list does not depend on the
    // mode the game happens to be in, only on the first entry (the configured/native mode).
    CHECK(build_mode_list({2400, 1080}, {}, {2400, 1080}) == list);
    // --resolution 1280x720 on that panel: it leads, native is still offered.
    auto test = build_mode_list({1280, 720}, {}, {2400, 1080});
    CHECK(test.front() == (DisplayMode{1280, 720}) && has(test, DisplayMode{2400, 1080}) && test.size() == 23);
}

void test_mode_list_explicit_untouched() {
    // An explicit --modes list bypasses the ladder, as before.
    auto chosen = build_mode_list({1280, 720}, {{1920, 1080}, {1280, 720}, {1024, 768}}, {1920, 1200});
    CHECK((chosen == std::vector<DisplayMode>{{1280, 720}, {1024, 768}, {1920, 1080}}));
    // --resolution/--modes accept the same floor the ladder (and the game menu) offers.
    DisplayMode m{};
    CHECK(parse_mode("800x360", m) && m == (DisplayMode{800, 360}));
    CHECK(parse_mode("640x360", m) && m == (DisplayMode{640, 360}));
    CHECK(!parse_mode("639x360", m) && !parse_mode("800x359", m) && !parse_mode("800x360x", m));
    // Headless (unknown display): every standard mode, no ladder.
    auto headless = build_mode_list({1280, 720}, {}, {});
    CHECK(headless.front() == (DisplayMode{1280, 720}) && headless.size() > 5);
    CHECK(std::ranges::find(headless, DisplayMode{3840, 2160}) != headless.end());
}

void test_display_modes_rebuild() {
    settings().width = 1280;
    settings().height = 720;
    settings().modes.clear();
    g_test_display = {1280, 720};
    CHECK(display_modes().front() == (DisplayMode{1280, 720}));
    size_t before = display_modes().size();
    // Fold/unfold (or first surface attach): the list rebuilds once and the
    // configured mode stays first until the user picks the new native.
    g_test_display = {2400, 1080};
    const auto& rebuilt = display_modes();
    CHECK(rebuilt.front() == (DisplayMode{1280, 720}));
    CHECK(rebuilt.size() > before);
    CHECK(has(rebuilt, DisplayMode{2400, 1080}));
    // Reset follows the menu choice by updating the current mode: the list (and so every saved index)
    // must not move.
    std::vector<DisplayMode> snapshot = rebuilt;
    settings().width = 1200;
    settings().height = 540;
    CHECK(display_modes() == snapshot);
    settings().width = 1280;
    settings().height = 720;
}

void test_present_fit() {
    // V2244 running the 1280x720 default: pillarbox.
    PresentRect pillar = present_fit(2400, 1080, 1280, 720);
    CHECK(pillar.x == 240 && pillar.y == 0 && pillar.width == 1920 && pillar.height == 1080);
    // Exact 2x ladder mode: full surface, no bars.
    PresentRect exact = present_fit(2400, 1080, 1200, 540);
    CHECK(exact.x == 0 && exact.y == 0 && exact.width == 2400 && exact.height == 1080);
    // Narrow backbuffer on a wide surface: letterbox.
    PresentRect letter = present_fit(2400, 1080, 640, 480);
    CHECK(letter.x == 480 && letter.width == 1440 && letter.height == 1080);
    // Portrait surface: pillarbox with truncation matching show().
    PresentRect port = present_fit(1080, 2400, 1280, 720);
    CHECK(port.x == 0 && port.width == 1080 && port.height == 607 && port.y == 896);
    CHECK(present_fit(0, 1080, 1280, 720).width == 0);
    CHECK(present_fit(2400, 1080, 0, 720).width == 0);
}

void test_present_fit_matches_show() {
    // The helper must compute exactly what renderer_gles.cpp show() does
    // today (same truncation), so swapping the call in is byte-identical.
    for (uint32_t sw : {1080u, 1812u, 2176u, 2316u, 2400u}) {
        for (uint32_t sh : {904u, 1080u, 1812u, 2400u}) {
            for (uint32_t bw : {640u, 1158u, 1200u, 1280u, 2176u}) {
                for (uint32_t bh : {360u, 452u, 540u, 720u, 1812u}) {
                    double scale = std::min(static_cast<double>(sw) / bw, static_cast<double>(sh) / bh);
                    int32_t vw = static_cast<int32_t>(bw * scale);
                    int32_t vh = static_cast<int32_t>(bh * scale);
                    int32_t vx = (static_cast<int32_t>(sw) - vw) / 2;
                    int32_t vy = (static_cast<int32_t>(sh) - vh) / 2;
                    PresentRect r = present_fit(sw, sh, bw, bh);
                    CHECK(r.x == vx && r.y == vy && r.width == vw && r.height == vh);
                }
            }
        }
    }
}

void test_present_nearest() {
    CHECK(present_nearest(2400, 1080, 1200, 540));   // exact 2x ladder mode
    CHECK(present_nearest(3840, 2160, 1280, 720));   // exact 3x
    CHECK(present_nearest(1280, 720, 1280, 720));    // 1:1 needs no scaling
    CHECK(!present_nearest(2400, 1080, 1280, 720));  // 1.5x non-integer
    CHECK(!present_nearest(1920, 1080, 1280, 720));
    CHECK(!present_nearest(1200, 540, 2400, 1080));  // downscale: stay linear
    CHECK(!present_nearest(2400, 1080, 1200, 541));  // aspect mismatch
    CHECK(!present_nearest(0, 1080, 1280, 720));
    CHECK(!present_nearest(2400, 1080, 0, 720));
}

}  // namespace

int main() {
    test_ladder_v2244();
    test_ladder_fold5();
    test_ladder_hd_and_portrait();
    test_ladder_degenerate();
    test_mode_list_native_first();
    test_mode_list_explicit_untouched();
    test_display_modes_rebuild();
    test_present_fit();
    test_present_fit_matches_show();
    test_present_nearest();
    return ma::test::finish("res");
}
