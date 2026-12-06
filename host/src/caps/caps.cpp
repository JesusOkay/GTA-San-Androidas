// Runtime device capability model: collection + probe-text parsing + log dump.
// Vulkan facts come from ma::gfx::vk::probe_report() (never re-probed here);
// CPU facts reuse ma::host::jobs::read_topology(). No GL context needed.
#include "caps/caps.hpp"

#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>

#ifdef __ANDROID__
#include <android/api-level.h>
#endif

namespace ma::host::caps {

namespace {

constexpr const char* kDevicePrefix = "device[0].";

std::string trim_tail(std::string s) {
    if (const auto nul = s.find('\0'); nul != std::string::npos) {
        s.erase(nul);  // deviceName is a 256-char array; the probe prints the padding
    }
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    return s;
}

bool is_yes(const std::string& v) { return v.size() >= 3 && v[0] == 'Y' && v[1] == 'E' && v[2] == 'S'; }

int to_int(const std::string& v) {
    if (v.empty()) {
        return 0;
    }
    char* end = nullptr;
    const long n = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || n < 0 || n > 0x7fffffffL) {
        return 0;
    }
    return static_cast<int>(n);
}

// "123 kB" (meminfo style) or plain counts; negatives and garbage yield 0.
std::uint64_t to_u64(const std::string& v) {
    if (v.empty() || v[0] == '-') {
        return 0;
    }
    char* end = nullptr;
    const unsigned long long n = std::strtoull(v.c_str(), &end, 10);
    if (end == v.c_str()) {
        return 0;
    }
    return static_cast<std::uint64_t>(n);
}

std::uint64_t meminfo_kb(const char* key) {
    std::ifstream f("/proc/meminfo");
    if (!f.is_open()) {
        return 0;
    }
    std::string line;
    while (std::getline(f, line)) {
        const std::string want = std::string(key) + ":";
        if (line.compare(0, want.size(), want) != 0) {
            continue;
        }
        std::string rest = line.substr(want.size());
        const auto num_start = rest.find_first_of("0123456789");
        if (num_start == std::string::npos) {
            return 0;
        }
        return to_u64(rest.substr(num_start));
    }
    return 0;
}

}  // namespace

std::string display_gpu(const DeviceCaps& caps) {
    if (!caps.vk.device_name.empty()) {
        return caps.vk.device_name;
    }
    if (!caps.gles.renderer.empty()) {
        return caps.gles.renderer;
    }
    return "unknown GPU";
}

int max_refresh_hz(const DeviceCaps& caps) {
    int best = 0;
    for (int hz : caps.refresh_rates_hz) {
        if (hz > best) {
            best = hz;
        }
    }
    return best;
}

VkInfo parse_vk_probe_report(const std::string& report) {
    VkInfo vk;
    bool bc1 = false, bc2 = false, bc3 = false;
    std::size_t pos = 0;
    while (pos <= report.size()) {
        auto nl = report.find('\n', pos);
        const std::size_t len = (nl == std::string::npos) ? report.size() - pos : nl - pos;
        std::string line = trim_tail(report.substr(pos, len));
        pos = (nl == std::string::npos) ? report.size() + 1 : nl + 1;

        constexpr std::size_t kPrefixLen = 10;  // strlen("device[0].")
        if (line.compare(0, kPrefixLen, kDevicePrefix) != 0) {
            continue;
        }
        const std::string kv = line.substr(kPrefixLen);
        const auto colon = kv.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const std::string key = kv.substr(0, colon);
        std::string value = kv.substr(colon + 1);
        if (const auto first = value.find_first_not_of(" \t"); first != std::string::npos) {
            value.erase(0, first);
        } else {
            value.clear();
        }

        if (key == "name") {
            vk.device_name = value;
        } else if (key == "api") {
            int major = 0, minor = 0, patch = 0;
            if (std::sscanf(value.c_str(), "%d.%d.%d", &major, &minor, &patch) == 3 && major >= 0 &&
                minor >= 0 && patch >= 0) {
                vk.api_major = major;
                vk.api_minor = minor;
                vk.api_patch = patch;
            }
        } else if (key == "driver") {
            vk.driver = value;
        } else if (key == "queue_families") {
            vk.queue_families = to_int(value);
        } else if (key.compare(0, 6, "queue[") == 0) {
            if (const auto at = value.find("count="); at != std::string::npos) {
                vk.total_queues += to_int(value.substr(at + 6));
            }
        } else if (key == "has_KHR_swapchain") {
            vk.swapchain = is_yes(value);
        } else if (key == "has_KHR_dynamic_rendering") {
            vk.dynamic_rendering = is_yes(value);
        } else if (key == "has_EXT_extended_dynamic_state") {
            vk.extended_dynamic_state = is_yes(value);
        } else if (key == "has_EXT_extended_dynamic_state2") {
            vk.extended_dynamic_state2 = is_yes(value);
        } else if (key == "has_EXT_extended_dynamic_state3") {
            vk.extended_dynamic_state3 = is_yes(value);
        } else if (key == "has_KHR_push_descriptor") {
            vk.push_descriptor = is_yes(value);
        } else if (key == "has_EXT_descriptor_buffer") {
            vk.descriptor_buffer = is_yes(value);
        } else if (key == "fmt_BC1_RGBA") {
            bc1 = is_yes(value);
        } else if (key == "fmt_BC2") {
            bc2 = is_yes(value);
        } else if (key == "fmt_BC3") {
            bc3 = is_yes(value);
        } else if (key == "fmt_ETC2_RGB8") {
            vk.etc2 = is_yes(value);
        } else if (key == "fmt_ASTC_4x4") {
            vk.astc = is_yes(value);
        } else if (key == "fmt_D24_UNORM_S8") {
            vk.depth_d24s8 = is_yes(value);
        } else if (key == "fmt_D32_SFLOAT_S8") {
            vk.depth_d32s8 = is_yes(value);
        } else if (key == "samplerAnisotropy") {
            vk.sampler_anisotropy = is_yes(value);
        } else if (key == "subgroupSize") {
            vk.subgroup_size = static_cast<std::uint32_t>(to_int(value));
        } else if (key == "maxPushDescriptors") {
            vk.max_push_descriptors = static_cast<std::uint32_t>(to_int(value));
        }
    }
    vk.bc_sampled = bc1 && bc2 && bc3;
    vk.present = !vk.device_name.empty();
    return vk;
}

DeviceCaps collect_caps() {
    DeviceCaps caps;
    std::string report;
    try {
        report = ma::gfx::vk::probe_report();
    } catch (...) {
        report.clear();  // probe promises not to throw; belt and braces for startup
    }
    caps.vk = parse_vk_probe_report(report);
    caps.vk.raw_report = std::move(report);
    caps.cpu = ma::host::jobs::read_topology();
    const std::uint64_t total_kb = meminfo_kb("MemTotal");
    const std::uint64_t avail_kb = meminfo_kb("MemAvailable");
    caps.total_ram_bytes = (total_kb > 0 && total_kb <= 0xffffffffULL) ? total_kb * 1024ULL : 0ULL;
    caps.avail_ram_bytes = (avail_kb > 0 && avail_kb <= 0xffffffffULL) ? avail_kb * 1024ULL : 0ULL;
#ifdef __ANDROID__
    caps.android_api = android_get_device_api_level();
#else
    caps.android_api = 0;
#endif
    caps.has_performance_hint = caps.android_api >= 33;  // audit 13 F1 guard
    caps.has_thermal_api = caps.android_api >= 29;       // AThermal ≤ API 31, thresholds need 35
    // NOTE: gles + refresh_rates_hz are filled by the caller (renderer/ANativeWindow own them).
    return caps;
}

std::string caps_log(const DeviceCaps& caps) {
    const VkInfo& vk = caps.vk;
    std::string out;
    const std::string gles = caps.gles.renderer.empty() ? "unknown" : caps.gles.renderer;
    std::format_to(std::back_inserter(out), "[CAPS] gpu: {} | gles: {} angle={} ext={} | vk: present={} api={}.{}.{}",
                   display_gpu(caps), gles, caps.gles.is_angle ? 1 : 0, caps.gles.extensions.size(),
                   vk.present ? 1 : 0, vk.api_major, vk.api_minor, vk.api_patch);
    std::format_to(std::back_inserter(out), " driver={} fam={} queues={} dyn={} eds={}/{}/{} push={} aniso={}",
                   vk.driver.empty() ? "?" : vk.driver, vk.queue_families, vk.total_queues,
                   vk.dynamic_rendering ? 1 : 0, vk.extended_dynamic_state ? 1 : 0,
                   vk.extended_dynamic_state2 ? 1 : 0, vk.extended_dynamic_state3 ? 1 : 0,
                   vk.push_descriptor ? 1 : 0, vk.sampler_anisotropy ? 1 : 0);
    std::format_to(std::back_inserter(out), " bc={} etc2={} astc={} d24={} d32={} sub={}\n",
                   vk.bc_sampled ? 1 : 0, vk.etc2 ? 1 : 0, vk.astc ? 1 : 0, vk.depth_d24s8 ? 1 : 0,
                   vk.depth_d32s8 ? 1 : 0, vk.subgroup_size);
    std::format_to(std::back_inserter(out), "[CAPS] cpu: total={} big={} maxkhz={} ram_total_mb={} ram_avail_mb={}",
                   caps.cpu.total_cores, caps.cpu.big_cores, caps.cpu.max_khz,
                   caps.total_ram_bytes / 1000000ULL, caps.avail_ram_bytes / 1000000ULL);
    std::format_to(std::back_inserter(out), " api={} hint={} thermal={}\n", caps.android_api,
                   caps.has_performance_hint ? 1 : 0, caps.has_thermal_api ? 1 : 0);
    std::format_to(std::back_inserter(out), "[CAPS] display: refresh_hz={{");
    for (std::size_t i = 0; i < caps.refresh_rates_hz.size(); ++i) {
        std::format_to(std::back_inserter(out), "{}{}", i ? "," : "", caps.refresh_rates_hz[i]);
    }
    std::format_to(std::back_inserter(out), "}} driver_pkg={}\n", caps.has_custom_driver_pkg ? 1 : 0);
    return out;
}

}  // namespace ma::host::caps
