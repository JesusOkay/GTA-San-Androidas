// Pure thermal feedback controller, see energy_policy.hpp.
#include "energy_policy.hpp"

#include <cmath>

namespace ma::host::energy {

const ProfileParams& profile_for(Profile p) {
    // Concrete parameter sets (design 13-thermal-energy §3.4). fps_cap is 30
    // everywhere except Maximum Performance: higher rates keep the V1-V12/P1-P7
    // simulation bugs from docs/modern/10-fps-pacing.md, so 60 stays gated.
    static constexpr ProfileParams kBattery{"battery-saver", 30, 33333333, 1, 30, 0.66f};
    static constexpr ProfileParams kBalanced{"balanced", 60, 16666666, 1, 60, 1.0f};
    static constexpr ProfileParams kPerformance{"performance", 60, 16666666, 2, 60, 1.0f};
    static constexpr ProfileParams kMaximum{"maximum-performance", 60, 16666666, 2, 120, 1.0f};
    static constexpr ProfileParams kCustom{"custom", 30, 33333333, 1, 60, 1.0f};
    switch (p) {
    case Profile::BatterySaver: return kBattery;
    case Profile::Performance: return kPerformance;
    case Profile::MaximumPerformance: return kMaximum;
    case Profile::Custom: return kCustom;
    case Profile::Balanced:
    default: return kBalanced;
    }
}

Profile profile_from_game_mode(int mode) {
    switch (mode) {
    case 3: return Profile::BatterySaver;
    case 2: return Profile::Performance;
    case 4: return Profile::Custom;
    case 0: // GAME_MODE_UNSUPPORTED
    case 1: // GAME_MODE_STANDARD
    default: return Profile::Balanced;
    }
}

Controller::Controller(Profile ceiling, std::uint64_t recover_dwell_ms, std::uint64_t down_step_ms)
    : ceiling_(ceiling), recover_dwell_ms_(recover_dwell_ms), down_step_ms_(down_step_ms) {}

void Controller::set_ceiling(Profile p) {
    ceiling_ = p; // Derate state is kept: heat does not vanish on a mode switch.
}

void Controller::set_custom(ProfileParams p) {
    // Only the pacing verdicts {30, 60} are representable; anything else is a bug, clamp to 30.
    p.fps_cap = (p.fps_cap == 60) ? 60 : 30;
    p.target_work_ns = 1000000000 / p.fps_cap;
    if (p.worker_budget < 1) {
        p.worker_budget = 1;
    }
    if (p.worker_budget > 4) {
        p.worker_budget = 4;
    }
    if (p.display_fps <= 0) {
        p.display_fps = 60;
    }
    if (!(p.render_scale >= 0.25f && p.render_scale <= 1.0f)) {
        p.render_scale = 1.0f;
    }
    p.name = "custom";
    custom_ = p;
}

void Controller::on_sample(float headroom, int status, std::uint64_t now_ms) {
    const bool has_headroom = !std::isnan(headroom);
    const bool hot = status >= kThermalSevere || (has_headroom && headroom >= kDownHeadroom);
    if (hot) {
        cool_since_ms_ = 0;
        // shortcut: a derated controller cannot step down further (floor is the 30 fps sim rate).
        if (!derated_ && (!has_step_ || status >= kThermalSevere || now_ms - last_step_ms_ >= down_step_ms_)) {
            derated_ = true;
            has_step_ = true;
            last_step_ms_ = now_ms;
        }
        return;
    }
    // Unknown input while derated holds the derate: without sensor data there
    // is no evidence of cooling, so recovering would undo protection blindly.
    if (status == kThermalError && !has_headroom) {
        cool_since_ms_ = 0;
        return;
    }
    const bool cool = status <= kThermalLight && (!has_headroom || headroom < kRecoverHeadroom);
    if (!cool || !derated_) {
        // Hysteresis band (or already at ceiling): hold, and restart the dwell timer.
        cool_since_ms_ = 0;
        return;
    }
    if (cool_since_ms_ == 0) {
        cool_since_ms_ = now_ms;
        return;
    }
    if (now_ms - cool_since_ms_ >= recover_dwell_ms_) {
        derated_ = false;
        last_step_ms_ = now_ms;
        cool_since_ms_ = 0;
    }
}

int Controller::effective_fps_cap() const {
    const ProfileParams& base = (ceiling_ == Profile::Custom) ? custom_ : profile_for(ceiling_);
    return derated_ ? 30 : base.fps_cap; // 30 <= every ceiling cap: can only step down.
}

int Controller::effective_display_fps() const {
    const ProfileParams& base = (ceiling_ == Profile::Custom) ? custom_ : profile_for(ceiling_);
    return derated_ ? 30 : base.display_fps;
}

bool Controller::derated() const { return derated_; }

Profile Controller::ceiling() const { return ceiling_; }

} // namespace ma::host::energy
