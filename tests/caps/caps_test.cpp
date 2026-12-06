// Task CAPS: capability fixtures + feature-gate assertions.
//
// Fixture 1 (V2244): Vulkan facts parsed from docs/modern/vkprobe-v2244.txt
// (MEASURED on-device); CPU/RAM/panel/API from docs/modern/BRIEF.md §10-11.
// Fixture 2 (Fold5 / Adreno 740): every value UNVERIFIED public-data based:
// Vulkan 1.3 native driver (sbcwiki Adreno page: a7xx_gen2 "Native Vulkan 1.3";
// dynamic rendering + extended-dynamic-state-1/2 are 1.3 core per the Vulkan
// spec), 12 GB RAM + 120 Hz panel (Samsung Galaxy Z Fold5 specs), SD 8 Gen 2
// 8-core CPU (Qualcomm product brief), API 34 assumed. Queue counts, driver
// version and subgroup size are guesses chosen to exercise the high tier; the
// real Fold5 vkprobe replaces them. Nothing here claims Fold5 validation.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "caps/caps.hpp"
#include "caps/features.hpp"
#include "check.hpp"

namespace {

using ma::host::caps::DeviceCaps;
using ma::host::caps::FeatureGate;
using ma::host::caps::Status;
using ma::host::caps::Tier;

std::string read_file(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        return "";
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// --- Fixture 1: vivo V2244 (Adreno 619), MEASURED values ---

DeviceCaps v2244_caps() {
#ifndef MACANDREAS_VKPROBE_TXT
#error "MACANDREAS_VKPROBE_TXT must point at docs/modern/vkprobe-v2244.txt"
#endif
    const std::string report = read_file(MACANDREAS_VKPROBE_TXT);
    DeviceCaps c;
    c.vk = ma::host::caps::parse_vk_probe_report(report);  // empty file -> present=false, caught below
    c.gles.renderer = "ANGLE (Qualcomm, Adreno (TM) 619, OpenGL ES 3.2)";  // INFERRED glue format
    c.gles.is_angle = true;
    c.cpu.total_cores = 8;  // BRIEF: 8-core big.LITTLE (MEASURED); split INFERRED typical 2+6
    c.cpu.big_cores = 2;
    c.cpu.max_khz = 0;  // unknown from BRIEF; 0 = unknown
    c.cpu.from_fallback = false;
    c.total_ram_bytes = 7600000000ULL;  // BRIEF: ~7.6 GB (MEASURED, approx)
    c.avail_ram_bytes = 3000000000ULL;  // INFERRED placeholder (varies at runtime)
    c.android_api = 35;                 // BRIEF: Android 15 (MEASURED)
    c.has_performance_hint = true;      // API 35 >= 33
    c.has_thermal_api = true;           // API 35 >= 29
    c.refresh_rates_hz = {60, 90, 120};  // BRIEF (MEASURED panel modes)
    c.has_custom_driver_pkg = false;
    return c;
}

// --- Fixture 2: Galaxy Z Fold5 (Snapdragon 8 Gen 2 / Adreno 740), UNVERIFIED ---

DeviceCaps fold5_caps() {
    DeviceCaps c;
    c.vk.present = true;
    c.vk.device_name = "Adreno (TM) 740";  // UNVERIFIED (assumed vkprobe device name)
    c.vk.api_major = 1;                    // UNVERIFIED: Vulkan 1.3 native driver (sbcwiki a7xx_gen2)
    c.vk.api_minor = 3;
    c.vk.api_patch = 0;                        // UNVERIFIED placeholder
    c.vk.driver = "UNVERIFIED";                 // real Fold5 vkprobe replaces this
    c.vk.queue_families = 1;                   // UNVERIFIED assumption (Adreno exposes one family)
    c.vk.total_queues = 4;                     // UNVERIFIED assumption: exercises the >=4-queues gates
    c.vk.swapchain = true;                     // INFERRED: Android needs it
    c.vk.dynamic_rendering = true;             // INFERRED: core in Vulkan 1.3
    c.vk.extended_dynamic_state = true;        // INFERRED: core in Vulkan 1.3
    c.vk.extended_dynamic_state2 = true;       // INFERRED: core in Vulkan 1.3
    c.vk.extended_dynamic_state3 = false;      // INFERRED: still an extension, assumed absent
    c.vk.push_descriptor = true;               // UNVERIFIED assumption
    c.vk.descriptor_buffer = false;            // UNVERIFIED assumption
    c.vk.bc_sampled = false;                   // INFERRED: no BC sampling on tile GPUs (audit 09)
    c.vk.etc2 = true;                          // UNVERIFIED assumption (standard on Adreno)
    c.vk.astc = true;                          // UNVERIFIED assumption (standard on Adreno)
    c.vk.sampler_anisotropy = true;            // UNVERIFIED assumption
    c.vk.depth_d24s8 = true;                   // UNVERIFIED assumption
    c.vk.depth_d32s8 = true;                   // UNVERIFIED assumption
    c.vk.subgroup_size = 64;                   // UNVERIFIED placeholder (gates nothing)
    c.vk.max_push_descriptors = 32;            // UNVERIFIED placeholder (gates nothing)
    c.gles.renderer = "ANGLE (Qualcomm, Adreno (TM) 740, OpenGL ES 3.2)";  // UNVERIFIED glue format
    c.gles.is_angle = true;
    c.cpu.total_cores = 8;  // UNVERIFIED: SD 8 Gen 2 is 8-core (Qualcomm brief)
    c.cpu.big_cores = 4;    // UNVERIFIED: 1 prime + 4 big + 3 little, fastest cluster approx
    c.cpu.max_khz = 3200000;  // UNVERIFIED: prime core 3.2 GHz (Qualcomm brief)
    c.cpu.from_fallback = false;
    c.total_ram_bytes = 12000000000ULL;  // UNVERIFIED: Fold5 ships 12 GB (Samsung specs)
    c.avail_ram_bytes = 6000000000ULL;   // UNVERIFIED placeholder
    c.android_api = 34;                  // UNVERIFIED assumption (Fold5 on Android 14)
    c.has_performance_hint = true;       // API 34 >= 33
    c.has_thermal_api = true;            // API 34 >= 29
    c.refresh_rates_hz = {60, 120};      // UNVERIFIED: 120 Hz-class panel (Samsung specs)
    c.has_custom_driver_pkg = true;  // hypothetical: exercises the pkg-present path (no real pkg exists)
    return c;
}

const FeatureGate& req(const char* id) {
    const FeatureGate* f = ma::host::caps::find_feature(id);
    CHECK(f != nullptr);
    static const FeatureGate kMissing = {nullptr, nullptr, Status::NotImplemented, nullptr, nullptr, nullptr,
                                         nullptr, nullptr};
    return f != nullptr ? *f : kMissing;
}

bool avail(const char* id, const DeviceCaps& c) { return ma::host::caps::feature_available(req(id), c); }
const char* dflt(const char* id, Tier t, const DeviceCaps& c) {
    return ma::host::caps::default_for(req(id), t, c);
}
std::string why(const char* id, const DeviceCaps& c) {
    return ma::host::caps::unavailable_reason(req(id), c);
}

void check_parse_v2244_probe() {
    const std::string report = read_file(MACANDREAS_VKPROBE_TXT);
    CHECK(!report.empty());
    const auto vk = ma::host::caps::parse_vk_probe_report(report);
    CHECK(vk.present);
    CHECK(vk.device_name.compare(0, 16, "Adreno (TM) 619") == 0);  // probe pads deviceName with NULs
    CHECK(vk.api_major == 1 && vk.api_minor == 1 && vk.api_patch == 128);
    CHECK(vk.queue_families == 1);
    CHECK(vk.total_queues == 3);
    CHECK(vk.swapchain);
    CHECK(!vk.dynamic_rendering);
    CHECK(!vk.extended_dynamic_state);
    CHECK(!vk.extended_dynamic_state2);
    CHECK(!vk.extended_dynamic_state3);
    CHECK(vk.push_descriptor);
    CHECK(!vk.descriptor_buffer);
    CHECK(!vk.bc_sampled);
    CHECK(vk.etc2);
    CHECK(vk.astc);
    CHECK(vk.sampler_anisotropy);
    CHECK(vk.depth_d24s8);
    CHECK(vk.depth_d32s8);
    CHECK(vk.subgroup_size == 64);
    CHECK(vk.max_push_descriptors == 32);

    // Embedded-NUL trimming: the raw deviceName is a 256-char array.
    std::string padded = "device[0].name: Test GPU";
    padded.push_back('\0');
    padded += "PADPADPAD\ndevice[0].api: 1.3.0\nok: true\n";
    const auto trimmed = ma::host::caps::parse_vk_probe_report(padded);
    CHECK(trimmed.present);
    CHECK(trimmed.device_name == "Test GPU");
    CHECK(trimmed.api_major == 1 && trimmed.api_minor == 3 && trimmed.api_patch == 0);

    // Queue counts sum across families; unknown keys are ignored, never throw.
    const auto multi = ma::host::caps::parse_vk_probe_report(
        "device[0].name: Q\ndevice[0].queue_families: 2\ndevice[0].queue[0]: flags=0x7 count=2\n"
        "device[0].queue[1]: flags=0x6 count=2\ndevice[1].queue[0]: flags=0x7 count=9\nok: true\n");
    CHECK(multi.present);
    CHECK(multi.queue_families == 2);
    CHECK(multi.total_queues == 4);
    CHECK(ma::host::caps::parse_vk_probe_report("ok: false\n").present == false);
    CHECK(ma::host::caps::parse_vk_probe_report("").present == false);
}

void check_tiers(const DeviceCaps& v2244, const DeviceCaps& fold5) {
    CHECK(ma::host::caps::tier_for(v2244) == Tier::Base);
    CHECK(ma::host::caps::tier_for(fold5) == Tier::High);
}

void check_v2244_gates(const DeviceCaps& c) {
    CHECK(avail("renderer_vulkan", c));  // 1.1 + swapchain: a basic backend could run (default still off)
    CHECK(std::string(dflt("renderer_vulkan", Tier::Base, c)) == "off");
    CHECK(avail("upscale_native", c) && avail("upscale_bilinear", c) && avail("upscale_bicubic", c));
    CHECK(avail("upscale_fsr1", c) && avail("upscale_sgsr1", c));
    CHECK(std::string(dflt("upscale_native", Tier::Base, c)) == "on");
    CHECK(!avail("upscale_sgsr2", c) && !avail("upscale_arm_asr", c) && !avail("upscale_fsr3", c));
    CHECK(why("upscale_sgsr2", c).find("1.3") != std::string::npos);
    CHECK(!avail("framegen_fsr3", c));
    CHECK(why("framegen_fsr3", c).find("4 queues") != std::string::npos);
    CHECK(why("framegen_fsr3", c).find("Adreno (TM) 619") != std::string::npos);
    CHECK(avail("render_thread", c) && avail("job_workers", c) && avail("async_textures", c));
    CHECK(ma::host::caps::suggested_workers(c) == 2);
    CHECK(avail("aniso_4", c) && avail("aniso_16", c));
    CHECK(std::string(dflt("aniso_4", Tier::Base, c)) == "on");
    CHECK(std::string(dflt("aniso_8", Tier::Base, c)) == "off");
    CHECK(avail("fxaa", c));
    CHECK(!avail("msaa", c) && !why("msaa", c).empty());
    CHECK(!avail("bc_passthrough", c));  // no BC sampling, no S3TC ext: CPU decode stays
    CHECK(std::string(dflt("fps_limit_30", Tier::Base, c)) == "on");
    CHECK(avail("fps_limit_60", c) && std::string(dflt("fps_limit_60", Tier::Base, c)) == "off");
    CHECK(avail("fps_limit_90", c) && avail("fps_limit_120", c));  // 60/90/120 Hz panel
    CHECK(avail("adpf_hint", c) && avail("thermal_feedback", c) && avail("game_mode", c));
    CHECK(avail("set_framerate", c));
    CHECK(std::string(dflt("adpf_hint", Tier::Base, c)) == "on");
    CHECK(!avail("custom_driver_turnip", c));  // no package installed
    CHECK(avail("streaming_budget", c));       // RAM known; code NotImplemented so default off
    CHECK(std::string(dflt("streaming_budget", Tier::Base, c)) == "off");
}

void check_fold5_gates(const DeviceCaps& c) {
    CHECK(ma::host::caps::tier_for(c) == Tier::High);
    CHECK(avail("renderer_vulkan", c));
    CHECK(std::string(dflt("renderer_vulkan", Tier::High, c)) == "off");  // experimental until benchmarked
    CHECK(avail("upscale_sgsr2", c) && avail("upscale_arm_asr", c) && avail("upscale_fsr3", c));
    CHECK(std::string(dflt("upscale_sgsr2", Tier::High, c)) == "off");  // experimental default
    CHECK(avail("framegen_fsr3", c));  // UNVERIFIED 4 queues assumed; code still experimental
    CHECK(std::string(dflt("framegen_fsr3", Tier::High, c)) == "off");
    CHECK(why("framegen_fsr3", c).find("motion vectors") != std::string::npos);  // experimental caveat
    CHECK(ma::host::caps::suggested_workers(c) == 4);
    CHECK(std::string(dflt("aniso_8", Tier::High, c)) == "on");
    CHECK(std::string(dflt("aniso_4", Tier::High, c)) == "off");
    CHECK(avail("fps_limit_90", c) && avail("fps_limit_120", c));  // UNVERIFIED {60,120} panel
    CHECK(avail("custom_driver_turnip", c));  // hypothetical pkg present...
    CHECK(req("custom_driver_turnip").status == Status::NotImplemented);  // ...but no code yet
    CHECK(std::string(dflt("custom_driver_turnip", Tier::High, c)) == "off");
    CHECK(avail("adpf_hint", c) && avail("set_framerate", c));
}

void check_table_invariants(const DeviceCaps& v2244, const DeviceCaps& fold5) {
    CHECK(ma::host::caps::feature_count() > 0);
    CHECK(ma::host::caps::find_feature("no_such_feature") == nullptr);
    CHECK(ma::host::caps::find_feature(nullptr) == nullptr);
    for (std::size_t i = 0; i < ma::host::caps::feature_count(); ++i) {
        const FeatureGate& f = ma::host::caps::feature_at(i);
        CHECK(f.id != nullptr && f.title != nullptr && f.validated_on != nullptr);
        CHECK(f.reason_for != nullptr && f.default_base != nullptr && f.default_high != nullptr);
        for (const DeviceCaps* c : {&v2244, &fold5}) {
            for (Tier t : {Tier::Base, Tier::High}) {
                const std::string d = ma::host::caps::default_for(f, t, *c);
                CHECK(d == "on" || d == "off");
                const bool a = ma::host::caps::feature_available(f, *c);
                if (!a || f.status == Status::NotImplemented) {
                    CHECK(d == "off");  // blocked or unbuilt features never default on
                }
                if (!a) {
                    CHECK(!ma::host::caps::unavailable_reason(f, *c).empty());
                }
            }
        }
    }
    const std::string base_log = ma::host::caps::caps_log(v2244) + ma::host::caps::features_log(v2244);
    const std::string high_log = ma::host::caps::caps_log(fold5) + ma::host::caps::features_log(fold5);
    CHECK(base_log.find("[CAPS] tier: base") != std::string::npos);
    CHECK(high_log.find("[CAPS] tier: high") != std::string::npos);
    CHECK(base_log.find("[CAPS] feature id=framegen_fsr3") != std::string::npos);
    CHECK(base_log.find("Adreno (TM) 619") != std::string::npos);
}

}  // namespace

int main() {
    check_parse_v2244_probe();
    const DeviceCaps v2244 = v2244_caps();
    CHECK(v2244.vk.present);  // fixture file must parse; fails loudly if the probe text moves
    const DeviceCaps fold5 = fold5_caps();
    check_tiers(v2244, fold5);
    check_v2244_gates(v2244);
    check_fold5_gates(fold5);
    check_table_invariants(v2244, fold5);
    std::puts(ma::host::caps::caps_log(fold5).c_str());  // eyeball the [CAPS] dump with --verbose
    return ma::test::finish("caps");
}
