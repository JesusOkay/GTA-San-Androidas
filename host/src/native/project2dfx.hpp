#pragma once

#include "natives.hpp"

#include <cstdint>

namespace ma::host::native::p2 {

constexpr uint32_t kTheCamera = 0x00b6f028;
constexpr uint32_t kScene = 0x00c17038;
constexpr uint32_t kRsGlobalWidth = 0x00c17044;
constexpr uint32_t kRsGlobalHeight = 0x00c17048;
constexpr uint32_t kCurrArea = 0x00b72914;
constexpr uint32_t kCurrentFarClip = 0x00b7c4f0;
constexpr uint32_t kTimeStep = 0x00b7cb5c;
constexpr uint32_t kTimeInMillisecondsPauseMode = 0x00b7cb7c;
constexpr uint32_t kClockHours = 0x00b70153;
constexpr uint32_t kClockMinutes = 0x00b70152;
constexpr uint32_t kFoggyness = 0x00c81300;
constexpr uint32_t kRain = 0x00c81324;
constexpr uint32_t kCalcScreenCoors = 0x0070ce30;
constexpr uint32_t kRwIm3DTransform = 0x007ef450;
constexpr uint32_t kRwIm3DRenderIndexedPrimitive = 0x007ef550;
constexpr uint32_t kRwIm3DEnd = 0x007ef520;

enum class Traffic { off, lights, vehicles };

Traffic distant_traffic();
void register_corona(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a, float x, float y, float z, float size, float range);
void unregister_corona(uint32_t id);
void render_model_lamps(GuestState& s);
bool stop_for_cars(GuestState& s, unsigned group);
void render_state_set(GuestState& s, uint32_t state, uint32_t value);
uint32_t render_state_get(GuestState& s, uint32_t state);

void traffic_init();
void traffic_shutdown();
void traffic_update(GuestState& s);
void traffic_render(GuestState& s);

}
