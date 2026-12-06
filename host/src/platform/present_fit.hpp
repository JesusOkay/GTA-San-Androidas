#pragma once

// RES: aspect-preserving present math + resolution ladder, pure logic only
// (no EGL/ANativeWindow) so Linux unit tests can compile this file directly.
// The letterbox itself already lives in renderer_gles.cpp show(); this file
// exists so the rect/filter choice is testable, and so settings.cpp can
// share the ladder.

#include "../settings.hpp"

#include <cstdint>
#include <vector>

namespace ma::host::platform {

struct PresentRect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
};

// Aspect-preserving destination rect of a buffer_w x buffer_h backbuffer
// inside a surface_w x surface_h surface (letterbox/pillarbox, never
// stretch). Integer arithmetic mirrors renderer_gles.cpp show() exactly
// (truncate the scaled size, then center the drawn rect), so swapping the
// call in is byte-identical. NOTE: this intentionally differs from
// platform::fit_content, which centers the ideal rect and can land one
// pixel off once truncated.
PresentRect present_fit(uint32_t surface_w, uint32_t surface_h, uint32_t buffer_w, uint32_t buffer_h);

// True when the surface is an exact integer multiple of the backbuffer, in
// which case a nearest filter upscales sharply (otherwise linear). The
// default present path stays linear; this only reports eligibility.
bool present_nearest(uint32_t surface_w, uint32_t surface_h, uint32_t buffer_w, uint32_t buffer_h);

// The in-game RESOLUTION list for a panel of this size (native included),
// sorted by pixel count, de-duplicated, every entry >= 640x360 and within a
// 4800x2700 pixel budget: standard heights (360p..1440p) and fractions/
// multiples of native (25..200 %) at the panel aspect, plus a few 4:3, 16:10
// and 16:9 modes that fit inside the panel. Near-duplicate heights (within
// 5 %) are merged, preferring the standard height. Portrait input yields
// portrait modes. Empty when native is unknown.
std::vector<DisplayMode> resolution_ladder(DisplayMode native);

}
