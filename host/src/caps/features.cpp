// Feature-availability table: capability requirements per planned option.
// Requirement sources: audits 02 (Vulkan), 04/05 (upscalers), 07 (frame gen),
// 08 (threading), 09 (memory), 10 (fps), 11 (drivers), 13 (energy), 15 (gfx).
#include "caps/features.hpp"

#include <format>
#include <string_view>

namespace ma::host::caps {

namespace {

std::string api_string(const DeviceCaps& c) {
    if (!c.vk.present) {
        return "none";
    }
    return std::to_string(c.vk.api_major) + "." + std::to_string(c.vk.api_minor) + "." +
           std::to_string(c.vk.api_patch);
}

bool vk13(const DeviceCaps& c) {
    return c.vk.present && (c.vk.api_major > 1 || (c.vk.api_major == 1 && c.vk.api_minor >= 3));
}

std::string no_reason(const DeviceCaps&) { return ""; }

std::string need_vk11_swapchain(const DeviceCaps& c) {
    if (!c.vk.present) {
        return "No Vulkan driver found on this device: the native Vulkan renderer stays disabled";
    }
    if (c.vk.api_major < 1 || (c.vk.api_major == 1 && c.vk.api_minor < 1)) {
        return "Needs Vulkan 1.1 with swapchain support: not available on this GPU (" + display_gpu(c) +
               ", API " + api_string(c) + ")";
    }
    if (!c.vk.swapchain) {
        return "Needs Vulkan swapchain support: not available on this GPU (" + display_gpu(c) + ")";
    }
    return "";
}

// Temporal upscalers (SGSR2, Arm ASR, FSR 3.1): Vulkan 1.3 core dynamic
// rendering + extended dynamic state (audit 05; motion vectors come from 06).
std::string need_temporal(const DeviceCaps& c) {
    if (!vk13(c) || !c.vk.dynamic_rendering) {
        return "Needs Vulkan 1.3 with dynamic rendering: not available on this GPU (" + display_gpu(c) +
               ", API " + api_string(c) + ")";
    }
    if (!c.vk.extended_dynamic_state && !c.vk.extended_dynamic_state2 && !c.vk.extended_dynamic_state3) {
        return "Needs extended dynamic state: not available on this GPU (" + display_gpu(c) + ")";
    }
    return "";
}

// FSR3 frame generation needs 4 distinct queues as designed (BRIEF §11:
// V2244 has 1 family / 3 queues, so this fails there by design).
std::string need_framegen(const DeviceCaps& c) {
    if (vk13(c) && c.vk.dynamic_rendering && c.vk.total_queues >= 4) {
        return "";
    }
    return "Needs Vulkan 1.3 / 4 queues for frame generation: not available on this GPU (" + display_gpu(c) +
           ", API " + api_string(c) + ", " + std::to_string(c.vk.total_queues) + " queues)";
}

std::string need_aniso(const DeviceCaps& c) {
    if (c.vk.sampler_anisotropy || c.gles.has_extension("GL_EXT_texture_filter_anisotropic")) {
        return "";
    }
    return "Needs anisotropic filtering support: not available on this GPU (" + display_gpu(c) + ")";
}

std::string need_fps_limit(const DeviceCaps& c, int want_hz, const char* label) {
    if (c.refresh_rates_hz.empty()) {
        return std::string("Display refresh rates unknown: the ") + label + " limit stays disabled";
    }
    if (max_refresh_hz(c) >= want_hz) {
        return "";
    }
    return std::string("Needs a ") + label + " display mode: this panel reports max " +
           std::to_string(max_refresh_hz(c)) + " Hz";
}

std::string need_fps90(const DeviceCaps& c) { return need_fps_limit(c, 90, "90 fps"); }
std::string need_fps120(const DeviceCaps& c) { return need_fps_limit(c, 120, "120 fps"); }

std::string need_api_level(const DeviceCaps& c, int want, const char* what) {
    if (c.android_api >= want) {
        return "";
    }
    return std::string("Needs ") + what + ": this device reports API " + std::to_string(c.android_api);
}

std::string need_api33_hint(const DeviceCaps& c) {
    return need_api_level(c, 33, "the Android 13+ performance-hint API");
}
std::string need_api29_thermal(const DeviceCaps& c) { return need_api_level(c, 29, "the Android thermal API"); }
std::string need_api31_gamemode(const DeviceCaps& c) {
    return need_api_level(c, 31, "the Android 12+ game-mode API");
}

std::string need_framerate(const DeviceCaps& c) {
    if (c.android_api >= 30 && !c.refresh_rates_hz.empty()) {
        return "";
    }
    return "Needs the Android 11+ frame-rate API and known display modes: this device reports API " +
           std::to_string(c.android_api);
}

std::string need_turnip(const DeviceCaps& c) {
    if (const std::string blocked = need_vk11_swapchain(c); !blocked.empty()) {
        return blocked;  // custom drivers only make sense with the native Vulkan path (audit 11 V2/V3)
    }
    if (!c.has_custom_driver_pkg) {
        return "No custom Vulkan driver package installed (files/vkdrivers/<pkg>): stock driver in use";
    }
    return "";
}

std::string need_workers(const DeviceCaps& c) {
    if (c.cpu.big_cores >= 2) {
        return "";
    }
    return "Needs 2+ big CPU cores for worker threads: this device reports " +
           std::to_string(c.cpu.big_cores);
}

std::string need_render_thread(const DeviceCaps& c) {
    if (c.cpu.total_cores >= 4) {
        return "";
    }
    return "Needs 4+ CPU cores for a render thread: this device reports " +
           std::to_string(c.cpu.total_cores);
}

std::string need_ram_known(const DeviceCaps& c) {
    if (c.total_ram_bytes > 0) {
        return "";
    }
    return "RAM size unknown: streaming-budget control stays disabled";
}

std::string need_bc(const DeviceCaps& c) {
    if (c.vk.bc_sampled || c.gles.has_extension("GL_EXT_texture_compression_s3tc")) {
        return "";
    }
    return "Needs S3TC/BC texture sampling: not exposed on this GPU (" + display_gpu(c) +
           "); CPU decode stays (audit 09 M1)";
}

std::string need_msaa(const DeviceCaps&) {
    return "MSAA is not viable on tile-based mobile GPUs (audit 15); use FXAA instead";
}

// id, title, status, validated_on, reason, default_base, default_high, note.
const FeatureGate kFeatures[] = {
    {"renderer_vulkan", "Native Vulkan renderer", Status::Experimental, "linux-ctest", need_vk11_swapchain,
     "off", "off", "Diagnostic only until the ANGLE A/B (B0) shows >=10% overhead (audit 02)"},
    {"upscale_native", "No upscaling (native)", Status::Implemented, "V2244", no_reason, "on", "on", nullptr},
    {"upscale_bilinear", "Bilinear upscale", Status::Experimental, "audit-04-proto", no_reason, "off", "off",
     nullptr},
    {"upscale_bicubic", "Bicubic upscale", Status::Experimental, "audit-04-proto", no_reason, "off", "off",
     nullptr},
    {"upscale_fsr1", "FSR 1 (EASU+RCAS)", Status::Experimental, "audit-04-proto", no_reason, "off", "off",
     nullptr},
    {"upscale_sgsr1", "Snapdragon GSR 1", Status::Experimental, "audit-04-proto", no_reason, "off", "off",
     nullptr},
    {"upscale_sgsr1_edge", "SGSR 1 edge-direction variant", Status::NotImplemented, "none", no_reason, "off",
     "off", "Edge-direction variant not ported: small gain for extra ALU (audit 04)"},
    {"upscale_sgsr2", "SGSR 2 (temporal)", Status::Experimental, "none", need_temporal, "off", "off",
     "Also needs motion vectors + jitter (task 06); pending Fold5 validation"},
    {"upscale_arm_asr", "Arm ASR (temporal)", Status::Experimental, "none", need_temporal, "off", "off",
     "Backup path after SGSR2 (audit 05); pending Fold5 validation"},
    {"upscale_fsr3", "FSR 3.1 upscale (temporal)", Status::Experimental, "none", need_temporal, "off", "off",
     "Last resort after Arm ASR (audit 05); pending Fold5 validation"},
    {"framegen_fsr3", "FSR 3 frame generation", Status::Experimental, "none", need_framegen, "off", "off",
     "Also needs motion vectors, HUD split and base 60 fps (tasks 06/UPSCALE/HIGHFPS); default off (audit 07)"},
    {"render_thread", "Render thread", Status::Experimental, "none", need_render_thread, "off", "off",
     "Default off until the soak passes (audit 08 T5)"},
    {"job_workers", "Job-system workers", Status::Experimental, "linux-ctest", need_workers, "off", "off",
     "Count from suggested_workers(); default off until wired (T4a)"},
    {"async_textures", "Async texture decode/upload", Status::Experimental, "linux-ctest", need_workers, "off",
     "off", "Wires into the upload path after T1 (audit 08 T4)"},
    {"async_shaders", "Async shader compile + cache", Status::NotImplemented, "none", need_workers, "off", "off",
     "Async compile + cache (audit 08 T6); needs a render thread or shared-context worker"},
    {"aniso_2", "Anisotropy 2x", Status::Implemented, "V2244-probe", need_aniso, "off", "off", nullptr},
    {"aniso_4", "Anisotropy 4x", Status::Implemented, "V2244-probe", need_aniso, "on", "off", nullptr},
    {"aniso_8", "Anisotropy 8x", Status::Implemented, "V2244-probe", need_aniso, "off", "on", nullptr},
    {"aniso_16", "Anisotropy 16x", Status::Implemented, "V2244-probe", need_aniso, "off", "off", nullptr},
    {"fxaa", "FXAA", Status::Experimental, "none", no_reason, "off", "off",
     "Must run before the HUD composite (audit 04 split)"},
    {"smaa", "SMAA", Status::NotImplemented, "none", no_reason, "off", "off",
     "SMAA pass (audit 15 T2); after FXAA lands"},
    {"taa", "TAA", Status::NotImplemented, "none", no_reason, "off", "off",
     "Needs motion vectors + jitter (task 06); force trails off (audit 15 T7)"},
    {"msaa", "MSAA", Status::NotImplemented, "n/a", need_msaa, "off", "off", nullptr},
    {"fps_limit_30", "30 fps limit", Status::Implemented, "V2244", no_reason, "on", "on", nullptr},
    {"fps_limit_60", "60 fps limit (opt-in)", Status::Experimental, "none", no_reason, "off", "off",
     "Opt-in: high-fps defects catalogued in audit 10; auto-clamp on fault (HIGHFPS)"},
    {"fps_limit_90", "90 fps limit", Status::Experimental, "none", need_fps90, "off", "off",
     "Experimental: physics validated at 30/60 only (audit 10)"},
    {"fps_limit_120", "120 fps limit", Status::Experimental, "none", need_fps120, "off", "off",
     "Experimental: physics validated at 30/60 only (audit 10)"},
    {"custom_driver_turnip", "Custom Vulkan driver (Turnip)", Status::NotImplemented, "none", need_turnip, "off",
     "off", "Viable only with the native Vulkan backend (audit 11 V3); T0 spike pending"},
    {"adpf_hint", "ADPF performance-hint session", Status::Experimental, "linux-ctest", need_api33_hint, "on",
     "on", nullptr},
    {"thermal_feedback", "Thermal/headroom feedback", Status::Experimental, "linux-ctest", need_api29_thermal, "on",
     "on", nullptr},
    {"game_mode", "Game Mode integration", Status::Experimental, "none", need_api31_gamemode, "on", "on",
     "Declaring modes disables OEM interventions for those modes (audit 13 F3)"},
    {"set_framerate", "Adaptive refresh hint", Status::Experimental, "none", need_framerate, "on", "on", nullptr},
    {"streaming_budget", "Streaming memory budget", Status::NotImplemented, "none", need_ram_known, "off", "off",
     "Budget knob (default 512 MB) after arena-headroom measurement (audit 09 T1/T2)"},
    {"texture_quality_lod", "Texture quality (LOD clamp)", Status::NotImplemented, "none", no_reason, "off", "off",
     "LOD clamp at bind time, never reallocation (audit 09 V2)"},
    {"bc_passthrough", "BC passthrough (no CPU decode)", Status::NotImplemented, "none", need_bc, "off", "off",
     "Query S3TC on the ANGLE build first (audit 09 M1)"},
    {"bloom_grade", "Bloom + colour grade", Status::NotImplemented, "none", no_reason, "off", "off",
     "Thresholded bloom + subtle grade, Ultra preset only (audit 15 T5)"},
};

const char* status_name(Status s) {
    switch (s) {
        case Status::Implemented:
            return "implemented";
        case Status::Experimental:
            return "experimental";
        case Status::NotImplemented:
            return "not-implemented";
    }
    return "?";
}

}  // namespace

Tier tier_for(const DeviceCaps& caps) {
    const bool gpu_ok =
        vk13(caps) && caps.vk.dynamic_rendering && caps.vk.total_queues >= 4;  // Fold5-class Vulkan bar
    const bool sys_ok = caps.cpu.big_cores >= 4 && caps.total_ram_bytes >= 8000000000ULL;
    return (gpu_ok && sys_ok) ? Tier::High : Tier::Base;
}

bool feature_available(const FeatureGate& f, const DeviceCaps& caps) { return f.reason_for(caps).empty(); }

const char* default_for(const FeatureGate& f, Tier tier, const DeviceCaps& caps) {
    if (!feature_available(f, caps) || f.status == Status::NotImplemented) {
        return "off";
    }
    return tier == Tier::High ? f.default_high : f.default_base;
}

std::string unavailable_reason(const FeatureGate& f, const DeviceCaps& caps) {
    if (const std::string blocked = f.reason_for(caps); !blocked.empty()) {
        return blocked;
    }
    if (f.status == Status::NotImplemented) {
        return f.note != nullptr ? f.note : "Not implemented yet";
    }
    if (f.status == Status::Experimental && f.note != nullptr) {
        return f.note;
    }
    return "";
}

int suggested_workers(const DeviceCaps& caps) {
    if (caps.cpu.big_cores >= 4) {
        return 4;
    }
    if (caps.cpu.big_cores >= 2) {
        return 2;
    }
    return 1;
}

const FeatureGate* find_feature(const char* id) {
    if (id == nullptr) {
        return nullptr;
    }
    for (const FeatureGate& f : kFeatures) {
        if (std::string_view(f.id) == id) {
            return &f;
        }
    }
    return nullptr;
}

std::size_t feature_count() { return sizeof(kFeatures) / sizeof(kFeatures[0]); }

const FeatureGate& feature_at(std::size_t i) { return kFeatures[i]; }

std::string features_log(const DeviceCaps& caps) {
    const Tier tier = tier_for(caps);
    std::string out;
    std::format_to(std::back_inserter(out), "[CAPS] tier: {} (vk={} queues={} big={} ram_gb={})\n",
                   tier == Tier::High ? "high" : "base", api_string(caps), caps.vk.total_queues,
                   caps.cpu.big_cores, caps.total_ram_bytes / 1000000000ULL);
    for (const FeatureGate& f : kFeatures) {
        const bool avail = feature_available(f, caps);
        std::format_to(std::back_inserter(out), "[CAPS] feature id={} status={} validated={} available={} default={}",
                       f.id, status_name(f.status), f.validated_on, avail ? 1 : 0, default_for(f, tier, caps));
        if (const std::string why = unavailable_reason(f, caps); !why.empty()) {
            std::format_to(std::back_inserter(out), " reason=\"{}\"", why);
        }
        out += "\n";
    }
    return out;
}

}  // namespace ma::host::caps
