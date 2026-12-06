// Native energy layer: ADPF (APerformanceHint) + AThermal + setFrameRate glue.
//
// Platform split: the header-inline queries below (effective_fps_cap,
// effective_display_fps, on_game_mode) are portable, so the silentpatch clamp
// call site links on macOS too. Everything else is implemented in
// energy_android.cpp and is a no-op below its API level or when init failed.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

#include "energy_policy.hpp"

struct ANativeWindow;

namespace ma::host::energy {

namespace detail {
inline Controller& controller() {
    static Controller c;
    return c;
}
inline std::mutex& controller_mutex() {
    static std::mutex m;
    return m;
}
inline std::atomic<bool>& active_flag() {
    static std::atomic<bool> v{false};
    return v;
}
inline std::atomic<int>& cached_fps() {
    static std::atomic<int> v{30}; // fail-safe default: the shipped classic cap, valid before init()
    return v;
}
inline std::atomic<int>& cached_display_fps() {
    static std::atomic<int> v{60};
    return v;
}
// Hint target updates must run on the game thread (sessions are not thread
// safe); other threads park the value here and the frame loop applies it.
inline std::atomic<std::int64_t>& pending_target_ns() {
    static std::atomic<std::int64_t> v{-1};
    return v;
}
} // namespace detail

// ceiling comes from GameManager.getGameMode() via JNI (UI thread-safe). 0 = inactive: no override.
inline void on_game_mode(int mode) {
    std::lock_guard lock(detail::controller_mutex());
    detail::controller().set_ceiling(profile_from_game_mode(mode));
    if (detail::active_flag().load(std::memory_order_relaxed)) {
        const int cap = detail::controller().effective_fps_cap();
        detail::cached_fps().store(cap, std::memory_order_relaxed);
        detail::cached_display_fps().store(detail::controller().effective_display_fps(),
                                           std::memory_order_relaxed);
        detail::pending_target_ns().store(1000000000 / cap, std::memory_order_relaxed);
    }
}

// Never bypasses thermal protection: the controller only steps below the ceiling.
inline int effective_fps_cap() { return detail::cached_fps().load(std::memory_order_relaxed); }
inline int effective_display_fps() { return detail::cached_display_fps().load(std::memory_order_relaxed); }

// --- Android implementation (energy_android.cpp); declared for the call sites. ---

// Starts the hint session for game_tid and the thermal listener. Idempotent.
void init(unsigned game_tid);
// Idempotent. Call only after the frame loop has stopped (no concurrent
// end_frame): closing the hint session while a frame reports into it is a
// use-after-close even though the handle itself is atomic.
void shutdown();
void begin_frame();
void end_frame(); // Reports the frame span; runs the bounded-rate thermal poll.
void set_window(ANativeWindow* window); // Remembered for display-rate re-apply; nullptr on detach.
void set_display_framerate(ANativeWindow* window, int fps); // COMPATIBILITY_DEFAULT, ONLY_IF_SEAMLESS.
float thermal_headroom(); // NaN when unknown/unsupported.
int thermal_status();     // kThermalNone..kThermalShutdown, kThermalError when unknown.

} // namespace ma::host::energy
