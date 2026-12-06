// Energy profiles + thermal feedback controller (platform-independent).
//
// Pure C++23, no Android/NDK dependency: unit-testable on Linux. The native
// glue (host/src/platform/energy_android.cpp) owns one Controller and feeds it
// thermal samples; the game loop only reads effective_fps_cap().
//
// Safety invariant (enforced by construction, not policy): the controller can
// only ever LOWER the fps cap relative to the active profile ceiling. There is
// no API to raise clocks, mask a thermal status, or skip frame pacing.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ma::host::energy {

// Mirrors AThermalStatus (android/thermal.h) without needing the NDK header.
constexpr int kThermalError = -1;
constexpr int kThermalNone = 0;
constexpr int kThermalLight = 1;
constexpr int kThermalModerate = 2;
constexpr int kThermalSevere = 3;
constexpr int kThermalCritical = 4;
constexpr int kThermalEmergency = 5;
constexpr int kThermalShutdown = 6;

enum class Profile : std::uint8_t {
    BatterySaver,     // GAME_MODE_BATTERY (3)
    Balanced,         // STANDARD / UNSUPPORTED (0/1), the shipped default: 60 cap (user decision 2026-12-06), 30 under thermal derate
    Performance,      // GAME_MODE_PERFORMANCE (2)
    MaximumPerformance, // Experimental opt-in only, gate with a settings flag
    Custom,           // GAME_MODE_CUSTOM (4), power-user/testing
};

struct ProfileParams {
    const char* name = "balanced";
    int fps_cap = 30;                       // Always 30 or 60 (docs/modern/10-fps-pacing.md verdicts)
    std::int64_t target_work_ns = 33333333; // 1e9 / fps_cap, APerformanceHint target
    int worker_budget = 1;                  // Hint-session threads: game tid, +streaming tid when 2
    int display_fps = 60;                   // ANativeWindow_setFrameRate hint
    float render_scale = 1.0f;
};

const ProfileParams& profile_for(Profile p);

// GameManager game-mode id -> ceiling profile. Unknown modes fall back to Balanced.
Profile profile_from_game_mode(int mode);

class Controller {
  public:
    // recover_dwell_ms: cool condition must hold this long before stepping back up.
    // down_step_ms: minimum interval between non-severe step-downs (severe bypasses it).
    explicit Controller(Profile ceiling = Profile::Balanced, std::uint64_t recover_dwell_ms = 60000,
                        std::uint64_t down_step_ms = 10000);

    void set_ceiling(Profile p);
    void set_custom(ProfileParams p); // fps_cap sanitized to {30, 60}; keeps derate state
    void on_sample(float headroom, int status, std::uint64_t now_ms);

    int effective_fps_cap() const;     // Never exceeds the ceiling cap (thermal protection).
    int effective_display_fps() const; // Never exceeds the ceiling display rate.
    bool derated() const;
    Profile ceiling() const;

  private:
    static constexpr float kDownHeadroom = 0.85f;
    static constexpr float kRecoverHeadroom = 0.5f;

    Profile ceiling_ = Profile::Balanced;
    ProfileParams custom_{"custom", 30, 33333333, 1, 60, 1.0f};
    bool derated_ = false;
    bool has_step_ = false;
    std::uint64_t last_step_ms_ = 0;
    std::uint64_t cool_since_ms_ = 0;
    std::uint64_t recover_dwell_ms_ = 60000;
    std::uint64_t down_step_ms_ = 10000;
};

} // namespace ma::host::energy
