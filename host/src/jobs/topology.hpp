#pragma once

#include <cstdint>
#include <string>

namespace ma::host::jobs {

// Big.LITTLE topology parsed from Linux sysfs. Pure data + one pure parser so
// it is unit-testable with fake trees (see tests/jobs/topology_test.cpp).
struct CpuTopology {
    uint32_t total_cores = 0;
    uint32_t big_cores = 0;  // cores in the fastest cluster; worker-count input
    uint32_t max_khz = 0;    // max cpuinfo_max_freq among fastest-cluster members, 0 if none expose it
    bool from_fallback = true;
};

// Reads root/cpu[N]/cpu_capacity, falling back to root/cpu[N]/cpufreq/
// cpuinfo_max_freq, and groups cores into clusters: a core joins the fastest
// cluster while its metric is within 10% of the fastest value. Cores without
// any metric (offline/unreadable) land in the slowest cluster, which shrinks
// big_cores and leaves max_khz at 0 when the fast cores expose no freq.
// Missing/unreadable root (or no cpu[N] entries, or no metric anywhere)
// yields a sane fallback: total = hardware_concurrency clamped to [1, 8],
// big = total, from_fallback.
CpuTopology read_topology(const std::string& sysfs_root = "/sys/devices/system/cpu");

}  // namespace ma::host::jobs
