// Runtime device capability model (task CAPS): ONE APK enables features on a
// Snapdragon 8 Gen 2 / Adreno 740 and disables them (with a reason) on the
// Adreno 619. Gates live in features.hpp; this header only gathers facts.
// Never branch on device names: every gate reads these probed values.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gfx/vk/vk_capabilities.hpp"  // probe_report() declaration; includes no Vulkan headers
#include "jobs/topology.hpp"

namespace ma::host::caps {

// GL ES (in practice ANGLE-on-Vulkan) renderer facts. Filled by the renderer
// once a context exists; collect_caps() leaves them empty ("unknown").
struct GlesInfo {
    std::string renderer;  // e.g. "ANGLE (Qualcomm, Adreno (TM) 619, OpenGL ES 3.2)"
    bool is_angle = false;
    std::vector<std::string> extensions;
    bool has_extension(const std::string& name) const {
        for (const auto& e : extensions) {
            if (e == name) {
                return true;
            }
        }
        return false;
    }
};

// Parsed subset of ma::gfx::vk::probe_report() text (first device only); the
// probe itself is never duplicated here. See parse_vk_probe_report().
struct VkInfo {
    bool present = false;
    std::string device_name;  // NUL-trimmed, e.g. "Adreno (TM) 619"
    int api_major = 0;
    int api_minor = 0;
    int api_patch = 0;
    std::string driver;  // e.g. "512.530.0"
    int queue_families = 0;
    int total_queues = 0;
    bool swapchain = false;
    bool dynamic_rendering = false;
    bool extended_dynamic_state = false;   // VK_EXT_extended_dynamic_state (v1)
    bool extended_dynamic_state2 = false;  // v2
    bool extended_dynamic_state3 = false;  // v3
    bool push_descriptor = false;
    bool descriptor_buffer = false;
    bool bc_sampled = false;  // BC1+BC2+BC3 filterable-sampled (false on all Adreno)
    bool etc2 = false;
    bool astc = false;
    bool sampler_anisotropy = false;
    bool depth_d24s8 = false;
    bool depth_d32s8 = false;
    std::uint32_t subgroup_size = 0;
    std::uint32_t max_push_descriptors = 0;
    std::string raw_report;  // verbatim probe text (empty in hand-built fixtures)
};

struct DeviceCaps {
    GlesInfo gles;
    VkInfo vk;
    ma::host::jobs::CpuTopology cpu;
    std::uint64_t total_ram_bytes = 0;  // /proc/meminfo MemTotal; 0 = unknown
    std::uint64_t avail_ram_bytes = 0;  // /proc/meminfo MemAvailable; 0 = unknown
    int android_api = 0;                // 0 = not Android
    bool has_performance_hint = false;  // ADPF hint sessions (API 33+, audit 13 F1)
    bool has_thermal_api = false;       // AThermal (API 29+; thresholds need 35, audit 13 F2)
    std::vector<int> refresh_rates_hz;  // e.g. {60, 90, 120} on the V2244 panel; empty = unknown
    bool has_custom_driver_pkg = false;  // Turnip/adrenotools package in files/vkdrivers/<pkg>
};

// Short GPU label for user-facing reasons: Vulkan name, else GL renderer, else fallback.
std::string display_gpu(const DeviceCaps& caps);

// Highest panel rate seen, 0 when refresh_rates_hz is empty (unknown).
int max_refresh_hz(const DeviceCaps& caps);

// Pure parser over probe_report() text (first device only); never throws.
// Unknown/missing keys stay at defaults; present=false when no device parsed.
VkInfo parse_vk_probe_report(const std::string& report);

// Full collection: probe_report() + topology + /proc/meminfo + API-level guards.
// gles and refresh_rates_hz stay empty: the caller fills them once a GL
// context / ANativeWindow exists (see the call-site note in the CAPS report).
DeviceCaps collect_caps();

// Grep- and logcat-friendly dump; every line starts with "[CAPS]".
std::string caps_log(const DeviceCaps& caps);

}  // namespace ma::host::caps
