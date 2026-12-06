// GFXMEM graphics/memory options: live overrides read by the D3D9 layer and
// the Project2DFX / SilentPatch hooks (implementation: graphics.cpp).
#pragma once

#include <cstdint>

#include "gfx/renderer.hpp"

namespace ma::host::native::graphics {

void graphics_tick();
ma::gfx::SamplerDesc graphics_override_sampler(ma::gfx::SamplerDesc d);
float graphics_vegetation_scale();
uint32_t graphics_mirror_width(int fx_quality);
}  // namespace ma::host::native::graphics
