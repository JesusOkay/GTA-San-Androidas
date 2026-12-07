#pragma once

#include "../thunks.hpp"

#include <span>

namespace ma::gfx {
class Renderer;
struct LightPoolPass;
}

namespace ma::host::d3d9 {

std::span<const ApiDef> apis();
gfx::Renderer* active_renderer();
void set_offset_2d_x(float x);
float offset_2d_x();
void set_offset_2d_y(float y);
float offset_2d_y();
void set_mask_widening(float inset, float canvas_width, float height);

struct SceneTransforms {
    float view[16];
    float projection[16];
    uint32_t viewport[4];
};

bool main_scene_transforms(SceneTransforms& out);
bool draw_light_pools(const gfx::LightPoolPass& pass);

}
