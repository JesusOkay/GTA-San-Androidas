// Linux ctest for the graphics options (GFXMEM task):
// pure scalar helpers in host/src/native/graphics.cpp, compiled here with
// GRAPHICS_LOGIC_ONLY so the test needs no guest memory, no remill headers
// and no host libraries (same pattern as HIGHFPS_LOGIC_ONLY).

#include "check.hpp"

#include "../../host/src/gfx/renderer.hpp"
#include "../../host/src/native/graphics.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace ma::host::native::graphics {

int clamp_aniso_choice(int v);
int effective_aniso(int requested, int caps_max);
uint8_t mip_for_trilinear(uint8_t game_mip, bool trilinear_on);
bool aniso_needs_upgrade(int effective);
uint8_t minmag_for_aniso(uint8_t game_val, int effective);
int lod_bias_for_quality(const char* quality);
uint8_t max_mip_for_bias(uint8_t game_level, int bias);
float clamp_vegetation(float v);
uint32_t mirror_width_for(int fx_quality, const char* setting);
int clamp_streaming_budget_mb(int mb);
uint32_t streaming_budget_bytes(int mb);
bool fx_mirror_effective(bool setting, bool menu_active);

struct GfxPreset {
    const char* name;
    int aniso;
    bool trilinear;
    const char* texture_quality;
    float vegetation;
    const char* reflections;
    int streaming_mb;
    const char* aa_mode;
    const char* frame_limit;
    double shadow_distance;
    double view_distance;
    double draw_distance;
    double detail_distance;
    bool distant_lights;
    bool distant_pools;
    bool searchlights;
    double distant_light_size;
    const char* distant_traffic;
    const char* upscale_mode;
    double upscale_scale;
    double upscale_sharpness;
    int visual_quality;
};

const GfxPreset* find_gfx_preset(const char* name);
bool gfx_preset_uses_table(const char* name);
}  // namespace ma::host::native::graphics

namespace {

using namespace ma::host::native::graphics;

void test_aniso() {
    CHECK(clamp_aniso_choice(1) == 1);
    CHECK(clamp_aniso_choice(0) == 1);
    CHECK(clamp_aniso_choice(-4) == 1);
    CHECK(clamp_aniso_choice(2) == 2);
    CHECK(clamp_aniso_choice(3) == 4);
    CHECK(clamp_aniso_choice(4) == 4);
    CHECK(clamp_aniso_choice(5) == 8);
    CHECK(clamp_aniso_choice(8) == 8);
    CHECK(clamp_aniso_choice(9) == 16);
    CHECK(clamp_aniso_choice(16) == 16);
    CHECK(clamp_aniso_choice(64) == 16);
    // Caps clamp: unsupported hardware forces 1 (backend would ignore it).
    CHECK(effective_aniso(16, 1) == 1);
    CHECK(effective_aniso(16, 0) == 1);
    CHECK(effective_aniso(8, 4) == 4);
    CHECK(effective_aniso(2, 16) == 2);
    CHECK(effective_aniso(1, 16) == 1);
    CHECK(!aniso_needs_upgrade(1));
    CHECK(aniso_needs_upgrade(2));
    // Filter upgrade: backends only honour max_anisotropy for ANISOTROPIC(3).
    CHECK(minmag_for_aniso(2, 1) == 2);
    CHECK(minmag_for_aniso(2, 4) == 3);
    CHECK(minmag_for_aniso(1, 4) == 3);
    CHECK(minmag_for_aniso(0, 4) == 0);
}

void test_trilinear_and_lod() {
    // Trilinear off = passthrough (vanilla bilinear-mip behaviour).
    CHECK(mip_for_trilinear(1, false) == 1);
    CHECK(mip_for_trilinear(2, false) == 2);
    CHECK(mip_for_trilinear(0, true) == 0);  // never enables mipmapping itself
    CHECK(mip_for_trilinear(1, true) == 2);  // POINT -> LINEAR (trilinear)
    CHECK(mip_for_trilinear(2, true) == 2);
    CHECK(lod_bias_for_quality("full") == 0);
    CHECK(lod_bias_for_quality("high") == 0);
    CHECK(lod_bias_for_quality(nullptr) == 0);
    CHECK(lod_bias_for_quality("bogus") == 0);
    CHECK(lod_bias_for_quality("balanced") == 1);
    CHECK(lod_bias_for_quality("performance") == 2);
    CHECK(max_mip_for_bias(0, 0) == 0);
    CHECK(max_mip_for_bias(0, 1) == 1);
    CHECK(max_mip_for_bias(3, 1) == 4);
    CHECK(max_mip_for_bias(15, 2) == 15);  // clamps at the 4-bit field max
}

void test_vegetation() {
    CHECK(clamp_vegetation(1.0f) == 1.0f);  // default is bit-identical (x*1==x)
    CHECK(clamp_vegetation(0.0f) == 0.5f);
    CHECK(clamp_vegetation(2.0f) == 1.5f);
    CHECK(clamp_vegetation(0.75f) == 0.75f);
}

void test_mirrors() {
    // "game" (and unknown) keep vanilla FX-quality behaviour.
    CHECK(mirror_width_for(0, "game") == 512);
    CHECK(mirror_width_for(1, "game") == 1024);
    CHECK(mirror_width_for(2, "game") == 1024);
    CHECK(mirror_width_for(3, "game") == 2048);
    CHECK(mirror_width_for(9, "game") == 2048);
    CHECK(mirror_width_for(-1, "game") == 512);
    CHECK(mirror_width_for(0, nullptr) == 512);
    CHECK(mirror_width_for(3, "bogus") == 2048);
    // Forced sizes ignore quality.
    CHECK(mirror_width_for(0, "512") == 512);
    CHECK(mirror_width_for(3, "512") == 512);
    CHECK(mirror_width_for(0, "1024") == 1024);
    CHECK(mirror_width_for(0, "2048") == 2048);
}

void test_streaming_budget() {
    CHECK(clamp_streaming_budget_mb(512) == 512);  // default = today's poke
    CHECK(streaming_budget_bytes(512) == 0x20000000u);
    CHECK(clamp_streaming_budget_mb(0) == 64);
    CHECK(clamp_streaming_budget_mb(64) == 64);
    CHECK(clamp_streaming_budget_mb(768) == 768);
    CHECK(clamp_streaming_budget_mb(4096) == 768);
    CHECK(streaming_budget_bytes(64) == 64u * 1048576u);
}

void test_presets_match_design_tables() {
    // docs/modern/15-graphics-options.md section 6 (scoped to GFXMEM keys).
    const GfxPreset* classic = find_gfx_preset("classic");
    CHECK(classic != nullptr);
    CHECK(classic->aniso == 1 && !classic->trilinear);
    CHECK(std::strcmp(classic->texture_quality, "full") == 0);
    CHECK(classic->vegetation == 1.0f);
    CHECK(std::strcmp(classic->reflections, "game") == 0);
    CHECK(classic->streaming_mb == 512);
    CHECK(std::strcmp(classic->aa_mode, "off") == 0);
    CHECK(classic->frame_limit == nullptr);  // platform default untouched
    CHECK(classic->visual_quality == -1);    // game prefs as-shipped
    CHECK(classic->shadow_distance == 1.0 && classic->view_distance == 0.0);
    CHECK(classic->draw_distance == 1.0 && classic->detail_distance == 1.0);
    CHECK(!classic->distant_lights && !classic->distant_pools && !classic->searchlights);
    CHECK(std::strcmp(classic->distant_traffic, "off") == 0);

    const GfxPreset* ultra = find_gfx_preset("ultra");
    CHECK(ultra != nullptr);
    CHECK(ultra->aniso == 16 && ultra->trilinear);
    CHECK(ultra->vegetation == 1.5f);
    CHECK(std::strcmp(ultra->reflections, "2048") == 0);
    CHECK(ultra->shadow_distance == 4.0 && ultra->view_distance == 500.0);
    CHECK(ultra->visual_quality == 3);

    const GfxPreset* battery = find_gfx_preset("battery");
    CHECK(battery != nullptr && battery->aniso == 1 && !battery->trilinear);
    CHECK(battery->vegetation == 0.5f && battery->visual_quality == 0);

    const GfxPreset* medium = find_gfx_preset("medium");
    CHECK(medium != nullptr && medium->aniso == 4 && medium->trilinear);
    CHECK(std::strcmp(medium->reflections, "1024") == 0);
    CHECK(medium->distant_lights && !medium->distant_pools && medium->searchlights);
    CHECK(std::strcmp(medium->distant_traffic, "lights") == 0);

    const GfxPreset* perf = find_gfx_preset("performance");
    CHECK(perf != nullptr && perf->aniso == 2 && perf->vegetation == 0.5f);

    // classic/custom/unknown never write: classic restores schema defaults
    // through its row but only classic-table presets write at all.
    CHECK(!gfx_preset_uses_table("custom"));
    CHECK(!gfx_preset_uses_table("bogus"));
    CHECK(!gfx_preset_uses_table(nullptr));
    CHECK(gfx_preset_uses_table("classic"));
    CHECK(gfx_preset_uses_table("ultra"));
    CHECK(find_gfx_preset("bogus") == nullptr);
    CHECK(find_gfx_preset(nullptr) == nullptr);
}

void test_fx_mirror() {
    // Menu gate: settings flip gameplay only; an active frontend menu keeps
    // both axes off so menus stay readable.
    CHECK(!fx_mirror_effective(false, false));
    CHECK(fx_mirror_effective(true, false));
    CHECK(!fx_mirror_effective(true, true));
    CHECK(!fx_mirror_effective(false, true));
    // Present-quad UVs for the 4 flip combinations (GLES/Metal show()).
    const ma::gfx::ScreenFlipUv off = ma::gfx::screen_flip_uv(false, false);
    CHECK(off.u0 == 0.0f && off.v0 == 0.0f && off.u1 == 1.0f && off.v1 == 1.0f);
    const ma::gfx::ScreenFlipUv mir = ma::gfx::screen_flip_uv(true, false);
    CHECK(mir.u0 == 1.0f && mir.v0 == 0.0f && mir.u1 == 0.0f && mir.v1 == 1.0f);
    const ma::gfx::ScreenFlipUv ups = ma::gfx::screen_flip_uv(false, true);
    CHECK(ups.u0 == 0.0f && ups.v0 == 1.0f && ups.u1 == 1.0f && ups.v1 == 0.0f);
    const ma::gfx::ScreenFlipUv both = ma::gfx::screen_flip_uv(true, true);
    CHECK(both.u0 == 1.0f && both.v0 == 1.0f && both.u1 == 0.0f && both.v1 == 0.0f);
    // Present-blit dst rect for the 4 flip combinations (Vulkan blit swaps
    // dst x/y to flip).
    const ma::gfx::ScreenFlipRect roff = ma::gfx::screen_flip_dst_rect(false, false, 10, 20, 100, 50);
    CHECK(roff.x0 == 10 && roff.y0 == 20 && roff.x1 == 110 && roff.y1 == 70);
    const ma::gfx::ScreenFlipRect rmir = ma::gfx::screen_flip_dst_rect(true, false, 10, 20, 100, 50);
    CHECK(rmir.x0 == 110 && rmir.y0 == 20 && rmir.x1 == 10 && rmir.y1 == 70);
    const ma::gfx::ScreenFlipRect rups = ma::gfx::screen_flip_dst_rect(false, true, 10, 20, 100, 50);
    CHECK(rups.x0 == 10 && rups.y0 == 70 && rups.x1 == 110 && rups.y1 == 20);
    const ma::gfx::ScreenFlipRect rboth = ma::gfx::screen_flip_dst_rect(true, true, 10, 20, 100, 50);
    CHECK(rboth.x0 == 110 && rboth.y0 == 70 && rboth.x1 == 10 && rboth.y1 == 20);
    // Flip state API defaults to off (classic behaviour byte-identical).
    ma::gfx::set_screen_flip(false, false);
    CHECK(!ma::gfx::screen_flip_mirror() && !ma::gfx::screen_flip_upside_down());
    ma::gfx::set_screen_flip(true, true);
    CHECK(ma::gfx::screen_flip_mirror() && ma::gfx::screen_flip_upside_down());
    ma::gfx::set_screen_flip(false, false);
}

}  // namespace

int main() {
    test_aniso();
    test_trilinear_and_lod();
    test_vegetation();
    test_mirrors();
    test_streaming_budget();
    test_fx_mirror();
    test_presets_match_design_tables();
    return ma::test::finish("graphics_options");
}
