#include "present_fit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ma::host::platform {

PresentRect present_fit(uint32_t surface_w, uint32_t surface_h, uint32_t buffer_w, uint32_t buffer_h) {
    if (surface_w == 0 || surface_h == 0 || buffer_w == 0 || buffer_h == 0) {
        return {};
    }
    // Same order of operations as renderer_gles.cpp show().
    double scale = std::min(static_cast<double>(surface_w) / buffer_w, static_cast<double>(surface_h) / buffer_h);
    int32_t w = static_cast<int32_t>(buffer_w * scale);
    int32_t h = static_cast<int32_t>(buffer_h * scale);
    return {(static_cast<int32_t>(surface_w) - w) / 2, (static_cast<int32_t>(surface_h) - h) / 2, w, h};
}

bool present_nearest(uint32_t surface_w, uint32_t surface_h, uint32_t buffer_w, uint32_t buffer_h) {
    if (buffer_w == 0 || buffer_h == 0 || surface_w < buffer_w || surface_h < buffer_h) {
        return false;
    }
    if (surface_w % buffer_w != 0 || surface_h % buffer_h != 0) {
        return false;
    }
    return surface_w / buffer_w == surface_h / buffer_h;
}

namespace {

// RES limits. Below 640x360 the HUD/menu text is unreadable. The cap keeps the
// colour+depth targets (and the upscaler's) under ~100 MB: 4800x2700 is 200 % of a
// 2400x1350 panel, so a 2400x1080 panel still gets its 200 % mode.
constexpr uint32_t kMinW = 640;
constexpr uint32_t kMinH = 360;
constexpr uint32_t kMaxDim = 8192;
constexpr uint64_t kMaxPixels = 4800ull * 2700;
// Modes closer than this in height to a mode already kept are menu clutter.
constexpr uint32_t kMergePercent = 5;

constexpr uint32_t kPercents[] = {25, 33, 40, 50, 60, 67, 75, 80, 90, 125, 150, 200};
constexpr uint32_t kHeights[] = {360, 480, 540, 720, 900, 1080, 1440};
// Common aspects offered besides the panel's (pillar/letterboxed by the present).
constexpr uint32_t kAspects[][2] = {{4, 3}, {16, 10}, {16, 9}};
constexpr uint32_t kAspectHeights[] = {480, 720, 1080};

bool usable(uint64_t w, uint64_t h) {
    return w >= kMinW && h >= kMinH && w <= kMaxDim && h <= kMaxDim && w * h <= kMaxPixels;
}

}

std::vector<DisplayMode> resolution_ladder(DisplayMode native) {
    std::vector<DisplayMode> out;
    if (native.width == 0 || native.height == 0) {
        return out;
    }
    // Work in landscape; a portrait panel (rotated cover screen) swaps back at the end.
    const bool portrait = native.height > native.width;
    const uint32_t nw = portrait ? native.height : native.width;
    const uint32_t nh = portrait ? native.width : native.height;
    std::vector<DisplayMode> kept{{nw, nh}};  // native always stays, whatever the limits
    auto add = [&](uint64_t w, uint64_t h, bool merge) {
        w &= ~1ull;
        h &= ~1ull;
        if (!usable(w, h)) {
            return;
        }
        for (const DisplayMode& k : kept) {
            if (k.width == w && k.height == h) {
                return;
            }
            if (merge && std::abs(static_cast<int64_t>(k.height) - static_cast<int64_t>(h)) * 100 <=
                             static_cast<int64_t>(k.height) * kMergePercent) {
                return;
            }
        }
        kept.push_back({static_cast<uint32_t>(w), static_cast<uint32_t>(h)});
    };
    // Standard heights first so a fraction that lands next to one (67 % ~ 720p) yields to it.
    for (uint32_t h : kHeights) {
        add((static_cast<uint64_t>(h) * nw + nh / 2) / nh, h, true);
    }
    for (uint32_t pct : kPercents) {
        add(static_cast<uint64_t>(nw) * pct / 100, static_cast<uint64_t>(nh) * pct / 100, true);
    }
    for (const auto& a : kAspects) {
        for (uint32_t h : kAspectHeights) {
            uint64_t w = (static_cast<uint64_t>(h) * a[0] + a[1] / 2) / a[1];
            // Other aspects only below the panel: no point supersampling them.
            if (w <= nw && h <= nh && std::abs(static_cast<double>(w) / h - static_cast<double>(nw) / nh) > 0.02) {
                add(w, h, false);
            }
        }
    }
    std::ranges::sort(kept, [](const DisplayMode& a, const DisplayMode& b) {
        uint64_t aa = static_cast<uint64_t>(a.width) * a.height;
        uint64_t ba = static_cast<uint64_t>(b.width) * b.height;
        return aa != ba ? aa < ba : a.width < b.width;
    });
    for (DisplayMode m : kept) {
        out.push_back(portrait ? DisplayMode{m.height, m.width} : m);
    }
    return out;
}

}
