// Energy policy unit tests (Linux): profile tables, hysteresis stability on a
// noisy headroom trace, monotonic step-down on rising temperature, and
// recovery only after the dwell time. No device, no NDK.
#include "check.hpp"

#include "platform/energy.hpp"
#include "platform/energy_policy.hpp"

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

using namespace ma::host::energy;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

void profile_tables() {
    // fps_cap is always one of the pacing verdicts {30, 60}; target matches.
    for (Profile p : {Profile::BatterySaver, Profile::Balanced, Profile::Performance,
                      Profile::MaximumPerformance, Profile::Custom}) {
        const ProfileParams& q = profile_for(p);
        CHECK(q.fps_cap == 30 || q.fps_cap == 60);
        CHECK(q.target_work_ns == 1000000000 / q.fps_cap);
        CHECK(q.worker_budget >= 1);
        CHECK(q.display_fps > 0);
    }
    CHECK(profile_for(Profile::BatterySaver).fps_cap == 30);
    CHECK(profile_for(Profile::Balanced).fps_cap == 60);
    CHECK(profile_for(Profile::Performance).fps_cap == 60);
    CHECK(profile_for(Profile::MaximumPerformance).fps_cap == 60);
    CHECK(profile_for(Profile::MaximumPerformance).target_work_ns == 16666666);
    CHECK(profile_for(Profile::BatterySaver).worker_budget == 1);
    CHECK(profile_for(Profile::Performance).worker_budget == 2);
    CHECK(profile_for(Profile::BatterySaver).display_fps == 30);

    CHECK(profile_from_game_mode(0) == Profile::Balanced);
    CHECK(profile_from_game_mode(1) == Profile::Balanced);
    CHECK(profile_from_game_mode(2) == Profile::Performance);
    CHECK(profile_from_game_mode(3) == Profile::BatterySaver);
    CHECK(profile_from_game_mode(4) == Profile::Custom);
    CHECK(profile_from_game_mode(99) == Profile::Balanced);

    Controller custom(Profile::Custom);
    ProfileParams bad{"x", 144, 1, 0, -5, 9.0f};
    custom.set_custom(bad); // Invalid values are sanitized, never passed through.
    CHECK(custom.effective_fps_cap() == 30);
}

void hysteresis_holds_on_noisy_trace() {
    // Headroom bouncing inside the (0.5, 0.85) hysteresis band must not oscillate the cap.
    Controller hot(Profile::MaximumPerformance, /*dwell*/ 60000, /*step*/ 10000);
    std::uint64_t t = 0;
    for (int i = 0; i < 20; ++i) {
        t += 10000;
        hot.on_sample(i % 2 == 0 ? 0.6f : 0.4f, kThermalNone, t);
        CHECK(hot.effective_fps_cap() == 60);
    }
    // Same band, but starting derated: cool blips must not recover before the dwell.
    Controller cold(Profile::MaximumPerformance, 60000, 10000);
    cold.on_sample(0.9f, kThermalNone, 0);
    CHECK(cold.derated());
    t = 0;
    for (int i = 0; i < 11; ++i) {
        t += 10000;
        cold.on_sample(i % 2 == 0 ? 0.4f : 0.6f, kThermalNone, t);
        CHECK(cold.effective_fps_cap() == 30);
    }
}

void monotonic_step_down_on_rising_temperature() {
    Controller c(Profile::MaximumPerformance, 60000, 10000);
    int prev = c.effective_fps_cap();
    CHECK(prev == 60);
    for (int i = 0; i <= 12; ++i) {
        c.on_sample(0.1f * i, kThermalNone, static_cast<std::uint64_t>(i) * 11000);
        const int cap = c.effective_fps_cap();
        CHECK(cap <= prev); // Never steps back up while heating.
        prev = cap;
    }
    CHECK(prev == 30);
    // Thermal protection: worst-case input never exceeds the ceiling.
    for (Profile p : {Profile::BatterySaver, Profile::Balanced, Profile::Performance,
                      Profile::MaximumPerformance}) {
        Controller d(p, 60000, 10000);
        d.on_sample(2.0f, kThermalShutdown, 0);
        CHECK(d.effective_fps_cap() <= profile_for(p).fps_cap);
    }
}

void recovery_only_after_dwell() {
    constexpr std::uint64_t kDwell = 60000;
    Controller c(Profile::MaximumPerformance, kDwell, 10000);
    c.on_sample(kNaN, kThermalSevere, 0); // Status-only derate (headroom unsupported on API 30).
    CHECK(c.derated());
    // Cool but short of the dwell: no recovery.
    for (std::uint64_t t = 10000; t < kDwell; t += 10000) {
        c.on_sample(0.2f, kThermalLight, t);
        CHECK(c.effective_fps_cap() == 30);
    }
    // One warm blip restarts the dwell timer.
    c.on_sample(0.6f, kThermalModerate, kDwell);
    for (std::uint64_t t = kDwell + 10000; t < 2 * kDwell; t += 10000) {
        c.on_sample(0.2f, kThermalLight, t);
        CHECK(c.effective_fps_cap() == 30);
    }
    // Sustained cool for the full dwell recovers exactly once.
    std::uint64_t t = 2 * kDwell;
    c.on_sample(0.2f, kThermalLight, t); // Restarts the timer after the blip.
    for (int i = 1; i <= 6; ++i) {
        c.on_sample(0.2f, kThermalLight, t + static_cast<std::uint64_t>(i) * 10000);
    }
    CHECK(c.effective_fps_cap() == 60);
    CHECK(!c.derated());
}

void sensor_loss_while_derated_holds() {
    // E4: losing all sensor data while derated must hold the derate, not
    // recover to the ceiling with zero evidence of cooling. Pre-fix the
    // (NaN, kThermalError) sample counts as cool and the cap recovers.
    Controller c(Profile::MaximumPerformance, 60000, 10000);
    c.on_sample(0.9f, kThermalNone, 0);
    CHECK(c.derated());
    for (std::uint64_t t = 10000; t <= 120000; t += 10000) {
        c.on_sample(kNaN, kThermalError, t);
        CHECK(c.derated());
        CHECK(c.effective_fps_cap() == 30);
    }
    // Unknown input while never derated stays at the ceiling either way
    // (no protection to hold): the correct no-sensor posture.
    Controller fresh(Profile::MaximumPerformance, 60000, 10000);
    for (std::uint64_t t = 10000; t <= 120000; t += 10000) {
        fresh.on_sample(kNaN, kThermalError, t);
        CHECK(!fresh.derated());
        CHECK(fresh.effective_fps_cap() == 60);
    }
}

void fail_safe_default_before_init() {
    // E1: effective_fps_cap() before init() must be the shipped classic cap
    // (30), never 0 (a min(setting, cap) clamp shapes 0 = limiter off).
    // No init() call happens in this binary, so this reads the default.
    CHECK(ma::host::energy::effective_fps_cap() == 30);
}

} // namespace

int main() {
    fail_safe_default_before_init();
    profile_tables();
    hysteresis_holds_on_noisy_trace();
    monotonic_step_down_on_rising_temperature();
    recovery_only_after_dwell();
    sensor_loss_while_derated_holds();
    return ma::test::finish("energy_policy");
}
