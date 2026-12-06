#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ma::host::bench {

// Guest address table (PC 1.0 US). Verified in out/android-game/exe/gta_sa.exe
// with llvm-objdump; see bench/scenes/README.md for citations.
namespace addr {
inline constexpr uint32_t kSaveHelper = 0x00c17034;
inline constexpr uint32_t kSaveSlotFn = 0x00619060;      // thiscall (helper, slot)
inline constexpr uint32_t kSaveNameFn = 0x006190a0;      // stdcall (slot, buf)
inline constexpr uint32_t kSlotCheckFn = 0x006190d0;     // slot -> bool
inline constexpr uint32_t kForceWeather = 0x0072a4e0;    // cdecl (u16)
inline constexpr uint32_t kForceWeatherNow = 0x0072a4f0; // cdecl (u16)
inline constexpr uint32_t kSetGameClock = 0x0052d150;    // cdecl (h, m, day)
inline constexpr uint32_t kTheCamera = 0x00b6f028;
inline constexpr uint32_t kSetCamFixed = 0x0050bec0;   // thiscall (cam, pos, up)
inline constexpr uint32_t kTakeControl = 0x0050c8b0;   // thiscall (cam, target, jumptcut, control)
inline constexpr uint32_t kRestoreCam = 0x0050b930;    // thiscall (cam)
inline constexpr uint32_t kMenuManager = 0x00ba6748;
inline constexpr uint32_t kMenuActiveOff = 0x5c; // u8 FrontEndMenuManager+0x5c
inline constexpr uint32_t kMenuActiveFlat = 0x00ba67a4; // u8 (trainer predicate)
inline constexpr uint32_t kMenuPageOff = 0x15d;         // u8 current page (INFERRED, plugin-sdk)
inline constexpr uint32_t kMenuSlotOff = 0x15f;         // u8 selected save (INFERRED)
inline constexpr uint32_t kPlayerPed = 0x00b7cd98;      // u32 ped ptr
inline constexpr uint32_t kUserPause = 0x00b7cb49;       // u8
inline constexpr uint32_t kWanted = 0x00baa420;         // u32
inline constexpr uint32_t kPedDensity = 0x008d2530;     // float
inline constexpr uint32_t kVehicleDensity = 0x008a5b20; // float
inline constexpr uint32_t kForcedWeather = 0x00c81318;  // u16
inline constexpr uint32_t kNewWeather = 0x00c8131c;
inline constexpr uint32_t kCurWeather = 0x00c81320;
inline constexpr uint32_t kClockMinutes = 0x00b70152; // u8
inline constexpr uint32_t kClockHours = 0x00b70153;    // u8
inline constexpr uint32_t kClockMsPerMin = 0x00b7015c; // u32
inline constexpr uint32_t kOnMissionFlag = 0x00a476ac; // u32
} // namespace addr

struct Scene {
    std::string_view name;
    int slot = 1;
    int weather = 1;
    int hour = 12;
    int minute = 0;
    float teleport[3] = {0, 0, 0};
    bool has_teleport = false;
    float cam_pos[3] = {0, 0, 0};
    float cam_target[3] = {0, 0, 0};
    bool pin_camera = false;
    float ped_density = 1.0f;
    float vehicle_density = 1.0f;
    int wanted = 0;
    const char* description = "";
};

// S1..S6 frozen-scene intents (save slots are fixtures created on device;
// this table documents the intended slot/weather/time for each program).
inline constexpr Scene kScenes[] = {
    {"S1", 1, 1, 12, 0, {0, 0, 0}, false, {0, 0, 0}, {0, 0, 0}, false, 1.0f, 1.0f, 0,
     "Grove Street idle, noon, sunny LA"},
    {"S2", 2, 1, 17, 0, {0, 0, 0}, false, {0, 0, 0}, {0, 0, 0}, true, 1.0f, 1.0f, 0,
     "Downtown traffic, 17:00, pinned high view"},
    {"S3", 3, 14, 10, 0, {0, 0, 0}, false, {0, 0, 0}, {0, 0, 0}, false, 1.0f, 1.0f, 0,
     "Vegetation, 10:00, sunny countryside"},
    {"S4", 4, 8, 22, 0, {0, 0, 0}, false, {0, 0, 0}, {0, 0, 0}, false, 1.0f, 1.0f, 0,
     "Night rain SF downtown, 22:00"},
    {"S5", 5, 1, 12, 0, {0, 0, 0}, false, {0, 0, 0}, {0, 0, 0}, false, 1.0f, 1.0f, 4,
     "High-speed chase, wanted>=4, chase cam"},
    {"S6", 6, 19, 15, 0, {0, 0, 0}, false, {0, 0, 0}, {0, 0, 0}, false, 1.0f, 1.0f, 0,
     "Sandstorm desert, 15:00"},
};

} // namespace ma::host::bench
