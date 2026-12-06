#pragma once

#include <cstdint>

#if defined(__APPLE__)
#include <mach/mach_time.h>
#else
#include <time.h>
#endif

namespace ma::host::platform {

// Monotonic nanoseconds that do not advance while the device sleeps:
// mach_absolute_time on macOS, CLOCK_MONOTONIC on Linux/Android.
inline uint64_t monotonic_ns() {
#if defined(__APPLE__)
    static const mach_timebase_info_data_t tb = [] {
        mach_timebase_info_data_t t;
        mach_timebase_info(&t);
        return t;
    }();
    return static_cast<uint64_t>(static_cast<unsigned __int128>(mach_absolute_time()) * tb.numer / tb.denom);
#else
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
#endif
}

}
