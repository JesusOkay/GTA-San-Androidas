// GFXMEM graphics/memory options: live overrides read by the D3D9 layer and
// the Project2DFX / SilentPatch hooks (implementation: graphics.cpp).
#pragma once

#include <cstdint>

#include "gfx/renderer.hpp"

namespace ma::host::native::graphics {

void graphics_tick();

// Touch overlay state published by the Android UI thread (overlay shown and
// its surface size); the radar hook moves the radar clear of the controls.
struct TouchLayout {
    bool active = false;
    int width = 0;
    int height = 0;
};
TouchLayout touch_layout();
// Touch context bits published by graphics_tick (same value the Java overlay
// polls: bits 0-1 foot/vehicle/cutscene, 3 armed in vehicle, 4 radio, 5 armed
// on foot); lets the HUD hooks use the vehicle obstacle set (L2/R2 drawn)
// only when L2/R2 are actually drawn.
int touch_context();
ma::gfx::SamplerDesc graphics_override_sampler(ma::gfx::SamplerDesc d);
float graphics_vegetation_scale();
uint32_t graphics_mirror_width(int fx_quality);
}  // namespace ma::host::native::graphics
