#include "topology.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace ma::host::jobs {

namespace {

// Strict ^cpu[0-9]+$ directory match (excludes stray files like "cpufreq").
bool is_cpu_dir(const std::filesystem::directory_entry& entry) {
    if (!entry.is_directory()) {
        return false;
    }
    const std::string name = entry.path().filename().string();
    if (name.size() < 4 || name.compare(0, 3, "cpu") != 0) {
        return false;
    }
    for (size_t i = 3; i < name.size(); ++i) {
        if (name[i] < '0' || name[i] > '9') {
            return false;
        }
    }
    return true;
}

// Defensive sysfs integer read: missing file, empty content, garbage and
// overflow all report false instead of throwing or clamping silently.
bool read_uint_file(const std::filesystem::path& path, uint32_t& out) {
    std::ifstream f(path);
    if (!f.is_open()) {
        return false;
    }
    std::string token;
    if (!(f >> token) || token.empty()) {
        return false;
    }
    char* end = nullptr;
    const unsigned long v = std::strtoul(token.c_str(), &end, 10);
    if (end == token.c_str() || *end != '\0' || v > 0xfffffffful) {
        return false;
    }
    out = static_cast<uint32_t>(v);
    return true;
}

}  // namespace

CpuTopology read_topology(const std::string& sysfs_root) {
    struct CoreInfo {
        uint32_t cap = 0;
        bool has_cap = false;
        uint32_t khz = 0;
        bool has_khz = false;
    };
    std::vector<CoreInfo> cores;
    std::error_code ec;
    std::filesystem::directory_iterator it(sysfs_root, ec);
    if (!ec) {
        for (const auto& entry : it) {
            if (!is_cpu_dir(entry)) {
                continue;
            }
            CoreInfo c;
            c.has_cap = read_uint_file(entry.path() / "cpu_capacity", c.cap);
            c.has_khz = read_uint_file(entry.path() / "cpufreq" / "cpuinfo_max_freq", c.khz);
            cores.push_back(c);
        }
    }

    CpuTopology t;
    if (cores.empty()) {
        const uint32_t hw = std::thread::hardware_concurrency();
        t.total_cores = std::clamp(hw, 1u, 8u);
        t.big_cores = t.total_cores;
        t.from_fallback = true;
        return t;
    }
    t.total_cores = static_cast<uint32_t>(cores.size());
    const bool use_cap = std::any_of(cores.begin(), cores.end(), [](const CoreInfo& c) { return c.has_cap; });
    const bool use_khz = std::any_of(cores.begin(), cores.end(), [](const CoreInfo& c) { return c.has_khz; });
    t.from_fallback = !(use_cap || use_khz);
    std::vector<uint32_t> metrics;
    metrics.reserve(cores.size());
    for (const auto& c : cores) {
        // Units must never mix: capacity (~1024) and kHz (~2e6) live on
        // different scales, so the whole device uses one metric source.
        metrics.push_back(use_cap ? (c.has_cap ? c.cap : 0) : (use_khz ? (c.has_khz ? c.khz : 0) : 1));
    }
    std::sort(metrics.begin(), metrics.end(), std::greater<uint32_t>());
    // Fastest cluster: leading run within 10% of the max (m*10 >= top*9).
    const uint32_t top = metrics.front();
    t.big_cores = static_cast<uint32_t>(
        std::count_if(metrics.begin(), metrics.end(), [top](uint32_t m) { return m * 10u >= top * 9u; }));
    // max_khz over the fastest cluster's members only: slower cores' freq
    // must not leak in when the fast cores expose none (offline/vendor-
    // omitted cpufreq), and 0 still means "unknown".
    for (const auto& c : cores) {
        const uint32_t m = use_cap ? (c.has_cap ? c.cap : 0) : (use_khz ? (c.has_khz ? c.khz : 0) : 1);
        if (c.has_khz && m * 10u >= top * 9u) {
            t.max_khz = std::max(t.max_khz, c.khz);
        }
    }
    return t;
}

}  // namespace ma::host::jobs
