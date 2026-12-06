// Native energy layer (Android): APerformanceHint session + AThermal polling +
// ANativeWindow_setFrameRate helper.
//
// Rules: every API-level-dependent call (hint >= 33, headroom >= 31,
// setFrameRateWithChangeStrategy >= 31) is resolved at runtime with dlsym from
// libandroid.so, so the library still loads and runs on API 30 devices. Every
// failure degrades to a no-op with ONE log line. The thermal status listener
// only stores an atomic and never acts inline (it runs on a binder thread).
#include "energy.hpp"

#include <android/api-level.h>
#include <android/native_window.h>

#include <dlfcn.h>
#include <time.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <mutex>

struct APerformanceHintManager;
struct APerformanceHintSession;
struct AThermalManager;

namespace ma::host::energy {
namespace {

using HintManager = APerformanceHintManager;
using HintSession = APerformanceHintSession;
using ThermalManager = AThermalManager;
using StatusCb = void (*)(void*, int);

struct Fns {
    HintManager* (*getHintManager)() = nullptr;
    HintSession* (*createSession)(HintManager*, const int32_t*, std::size_t, std::int64_t) = nullptr;
    int (*updateTarget)(HintSession*, std::int64_t) = nullptr;
    int (*reportActual)(HintSession*, std::int64_t) = nullptr;
    void (*closeSession)(HintSession*) = nullptr;
    ThermalManager* (*thermalAcquire)() = nullptr;
    void (*thermalRelease)(ThermalManager*) = nullptr;
    int (*thermalStatus)(ThermalManager*) = nullptr;
    int (*thermalRegister)(ThermalManager*, StatusCb, void*) = nullptr;
    int (*thermalUnregister)(ThermalManager*, StatusCb, void*) = nullptr;
    float (*thermalHeadroom)(ThermalManager*, int) = nullptr;
    int32_t (*setFrameRate)(ANativeWindow*, float, int8_t) = nullptr;
    int32_t (*setFrameRateStrategy)(ANativeWindow*, float, int8_t, int8_t) = nullptr;
};

std::mutex g_lock;
void* g_handle = nullptr;
Fns g_fns;
std::atomic<ThermalManager*> g_thermal{nullptr}; // atomic: read lock-free on the game thread
std::atomic<HintSession*> g_session{nullptr};   // atomic: read lock-free on the game thread
ANativeWindow* g_window = nullptr; // Owned reference, under g_lock.
bool g_hint_on = false;
bool g_thermal_on = false;
std::uint64_t g_frame_start_ns = 0;  // Game thread only.
std::uint64_t g_last_poll_ns = 0;    // Game thread only.
std::int64_t g_applied_target_ns = -1; // Game thread only.
std::atomic<int> g_status{kThermalError};
std::atomic<float> g_headroom{std::numeric_limits<float>::quiet_NaN()};

void log_once(std::atomic<bool>& flag, const char* line) {
    bool expected = false;
    if (flag.compare_exchange_strong(expected, true, std::memory_order_relaxed)) {
        std::fprintf(stderr, "%s\n", line);
    }
}

std::uint64_t now_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000u + static_cast<std::uint64_t>(ts.tv_nsec);
}

// Binder thread: store only, never act inline.
extern "C" void ma_energy_thermal_cb(void* /*data*/, int status) {
    g_status.store(status, std::memory_order_relaxed);
}

void resolve() {
    g_handle = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_handle) {
        return;
    }
    // shortcut: missing symbols stay null; each subsystem checks what it needs.
    g_fns.getHintManager = reinterpret_cast<decltype(g_fns.getHintManager)>(dlsym(g_handle, "APerformanceHint_getManager"));
    g_fns.createSession =
        reinterpret_cast<decltype(g_fns.createSession)>(dlsym(g_handle, "APerformanceHint_createSession"));
    g_fns.updateTarget =
        reinterpret_cast<decltype(g_fns.updateTarget)>(dlsym(g_handle, "APerformanceHint_updateTargetWorkDuration"));
    g_fns.reportActual =
        reinterpret_cast<decltype(g_fns.reportActual)>(dlsym(g_handle, "APerformanceHint_reportActualWorkDuration"));
    g_fns.closeSession =
        reinterpret_cast<decltype(g_fns.closeSession)>(dlsym(g_handle, "APerformanceHint_closeSession"));
    g_fns.thermalAcquire =
        reinterpret_cast<decltype(g_fns.thermalAcquire)>(dlsym(g_handle, "AThermal_acquireManager"));
    g_fns.thermalRelease =
        reinterpret_cast<decltype(g_fns.thermalRelease)>(dlsym(g_handle, "AThermal_releaseManager"));
    g_fns.thermalStatus =
        reinterpret_cast<decltype(g_fns.thermalStatus)>(dlsym(g_handle, "AThermal_getCurrentThermalStatus"));
    g_fns.thermalRegister =
        reinterpret_cast<decltype(g_fns.thermalRegister)>(dlsym(g_handle, "AThermal_registerThermalStatusListener"));
    g_fns.thermalUnregister = reinterpret_cast<decltype(g_fns.thermalUnregister)>(
        dlsym(g_handle, "AThermal_unregisterThermalStatusListener"));
    g_fns.thermalHeadroom =
        reinterpret_cast<decltype(g_fns.thermalHeadroom)>(dlsym(g_handle, "AThermal_getThermalHeadroom"));
    g_fns.setFrameRate =
        reinterpret_cast<decltype(g_fns.setFrameRate)>(dlsym(g_handle, "ANativeWindow_setFrameRate"));
    g_fns.setFrameRateStrategy = reinterpret_cast<decltype(g_fns.setFrameRateStrategy)>(
        dlsym(g_handle, "ANativeWindow_setFrameRateWithChangeStrategy"));
}

void ensure_resolved() {
    static std::once_flag once;
    std::call_once(once, resolve);
}

void apply_pending_target() { // Game thread only; keeps all session calls on one thread.
    const std::int64_t target = detail::pending_target_ns().exchange(-1, std::memory_order_relaxed);
    HintSession* const session = g_session.load(std::memory_order_acquire);
    if (target < 0 || !session || !g_fns.updateTarget || target == g_applied_target_ns) {
        return;
    }
    if (g_fns.updateTarget(session, target) == 0) {
        g_applied_target_ns = target;
        std::fprintf(stderr, "[ENERGY] hint target %lldns\n", static_cast<long long>(target));
    } else {
        static std::atomic<bool> logged{false};
        log_once(logged, "[ENERGY] hint updateTarget failed, continuing without hints");
    }
}

void poll_thermal(std::uint64_t now) { // Game thread only, at most once per 10 s.
    constexpr std::uint64_t kPollNs = 10000000000u; // Faster headroom polling returns NaN.
    if (g_last_poll_ns != 0 && now - g_last_poll_ns < kPollNs) {
        return;
    }
    g_last_poll_ns = now;
    if (ThermalManager* const thermal = g_thermal.load(std::memory_order_acquire)) {
        if (g_fns.thermalStatus) {
            const int s = g_fns.thermalStatus(thermal);
            if (s != kThermalError) {
                g_status.store(s, std::memory_order_relaxed);
            }
        }
        if (g_fns.thermalHeadroom) {
            g_headroom.store(g_fns.thermalHeadroom(thermal, 0), std::memory_order_relaxed);
        }
    }
    const int prev_cap = detail::cached_fps().load(std::memory_order_relaxed);
    {
        std::lock_guard lock(g_lock);
        detail::controller().on_sample(g_headroom.load(std::memory_order_relaxed),
                                       g_status.load(std::memory_order_relaxed), now / 1000000u);
        detail::cached_fps().store(detail::controller().effective_fps_cap(), std::memory_order_relaxed);
        detail::cached_display_fps().store(detail::controller().effective_display_fps(),
                                            std::memory_order_relaxed);
    }
    const int cap = detail::cached_fps().load(std::memory_order_relaxed);
    const int display = detail::cached_display_fps().load(std::memory_order_relaxed);
    if (cap != prev_cap) {
        detail::pending_target_ns().store(1000000000 / cap, std::memory_order_relaxed);
        std::fprintf(stderr, "[ENERGY] thermal step cap=%d display=%d status=%d\n", cap, display,
                     g_status.load(std::memory_order_relaxed));
        ANativeWindow* window = nullptr;
        {
            std::lock_guard lock(g_lock);
            window = g_window;
            if (window) {
                ANativeWindow_acquire(window); // hold a reference across the unlocked use below
            }
        }
        if (window) {
            set_display_framerate(window, display);
            ANativeWindow_release(window);
        }
    }
    apply_pending_target();
}

} // namespace

void init(unsigned game_tid) {
    static std::once_flag once;
    std::call_once(once, [game_tid] {
        ensure_resolved();
        const int api = android_get_device_api_level();
        if (!g_handle) {
            static std::atomic<bool> logged{false};
            log_once(logged, "[ENERGY] libandroid.so unavailable, energy layer disabled");
        }
        {
            std::lock_guard lock(g_lock);
            if (g_fns.thermalAcquire && g_fns.thermalStatus) {
                ThermalManager* const thermal = g_fns.thermalAcquire();
                g_thermal.store(thermal, std::memory_order_release);
                if (thermal) {
                    if (g_fns.thermalRegister) {
                        g_fns.thermalRegister(thermal, ma_energy_thermal_cb, nullptr);
                    }
                    g_thermal_on = true;
                } else {
                    static std::atomic<bool> logged{false};
                    log_once(logged, "[ENERGY] AThermal acquire failed, running without thermal input");
                }
            } else {
                static std::atomic<bool> logged{false};
                log_once(logged, "[ENERGY] AThermal symbols missing, running without thermal input");
            }
            if (api >= 33 && g_fns.getHintManager && g_fns.createSession) {
                HintManager* manager = g_fns.getHintManager();
                const std::int64_t target =
                    1000000000 / detail::controller().effective_fps_cap();
                if (manager) {
                    const int32_t tids[1] = {static_cast<int32_t>(game_tid)};
                    HintSession* const session = g_fns.createSession(manager, tids, 1, target);
                    g_session.store(session, std::memory_order_release);
                    if (session) {
                        g_hint_on = true;
                        g_applied_target_ns = target;
                    }
                }
                if (!g_session.load(std::memory_order_acquire)) {
                    static std::atomic<bool> logged{false};
                    log_once(logged, "[ENERGY] APerformanceHint session failed, running without hints");
                }
            } else if (api < 33) {
                std::fprintf(stderr, "[ENERGY] api %d < 33, running without performance hints\n", api);
            } else {
                static std::atomic<bool> logged{false};
                log_once(logged, "[ENERGY] APerformanceHint symbols missing, running without hints");
            }
            detail::cached_fps().store(detail::controller().effective_fps_cap(), std::memory_order_relaxed);
            detail::cached_display_fps().store(detail::controller().effective_display_fps(),
                                               std::memory_order_relaxed);
            detail::active_flag().store(true, std::memory_order_relaxed);
        }
        std::fprintf(stderr, "[ENERGY] init api=%d hint=%d thermal=%d tid=%u\n", api, g_hint_on ? 1 : 0,
                     g_thermal_on ? 1 : 0, game_tid);
    });
}

void shutdown() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::lock_guard lock(g_lock);
        if (HintSession* const session = g_session.exchange(nullptr, std::memory_order_acq_rel)) {
            if (g_fns.closeSession) {
                g_fns.closeSession(session);
            }
        }
        if (ThermalManager* const thermal = g_thermal.exchange(nullptr, std::memory_order_acq_rel)) {
            if (g_fns.thermalUnregister) {
                g_fns.thermalUnregister(thermal, ma_energy_thermal_cb, nullptr);
            }
            if (g_fns.thermalRelease) {
                g_fns.thermalRelease(thermal);
            }
        }
        if (g_window) {
            ANativeWindow_release(g_window);
            g_window = nullptr;
        }
        g_hint_on = false;
        g_thermal_on = false;
        std::fprintf(stderr, "[ENERGY] shutdown\n");
    });
}

void begin_frame() {
    if (!detail::active_flag().load(std::memory_order_relaxed)) {
        return;
    }
    g_frame_start_ns = now_ns();
}

void end_frame() {
    if (!detail::active_flag().load(std::memory_order_relaxed)) {
        return;
    }
    const std::uint64_t end = now_ns();
    HintSession* const session = g_session.load(std::memory_order_acquire);
    if (session && g_fns.reportActual && end > g_frame_start_ns) {
        const auto actual = static_cast<std::int64_t>(end - g_frame_start_ns);
        if (g_fns.reportActual(session, actual) != 0) {
            static std::atomic<bool> logged{false};
            log_once(logged, "[ENERGY] hint report failed, continuing without hints");
        }
    }
    poll_thermal(end);
}

void set_window(ANativeWindow* window) {
    ensure_resolved();
    std::lock_guard lock(g_lock);
    if (window) {
        ANativeWindow_acquire(window);
    }
    if (g_window) {
        ANativeWindow_release(g_window);
    }
    g_window = window;
}

void set_display_framerate(ANativeWindow* window, int fps) {
    if (!window) {
        return;
    }
    ensure_resolved();
    const float rate = fps > 0 ? static_cast<float>(fps) : 0.0f;
    int32_t rc = -1;
    // COMPATIBILITY_DEFAULT (0, game content) + ONLY_IF_SEAMLESS (0): never let
    // a display-mode change interrupt gameplay. Values are ABI-frozen in
    // native_window.h; literals keep this compiling at ANDROID_PLATFORM=30
    // (the strategy enum is API 31+). The NDK call itself never throttles.
    constexpr int8_t kCompatDefault = 0;
    constexpr int8_t kOnlyIfSeamless = 0;
    if (g_fns.setFrameRateStrategy) {
        rc = g_fns.setFrameRateStrategy(window, rate, kCompatDefault, kOnlyIfSeamless);
    } else if (g_fns.setFrameRate) {
        rc = g_fns.setFrameRate(window, rate, kCompatDefault);
    } else {
        static std::atomic<bool> logged{false};
        log_once(logged, "[ENERGY] setFrameRate symbols missing, display rate unchanged");
        return;
    }
    std::fprintf(stderr, "[ENERGY] display framerate %.0f rc=%d\n", static_cast<double>(rate),
                 static_cast<int>(rc));
}

float thermal_headroom() { return g_headroom.load(std::memory_order_relaxed); }

int thermal_status() { return g_status.load(std::memory_order_relaxed); }

} // namespace ma::host::energy
