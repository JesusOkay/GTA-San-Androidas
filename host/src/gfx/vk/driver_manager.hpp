// Custom Vulkan driver package manager (task DRV, docs/modern/11-vulkan-drivers.md).
//
// Packages live under an app-private root (Android: files/vkdrivers/<pkg>/)
// with an ADPKG-style meta.json (K11MCH1/Winlator convention, re-implemented
// here — not copied from XHYN-IV, which is GPLv3):
//   { name, description, author, packageVersion, vendor, driverVersion,
//     minApi, libraryName } (+ optional schemaVersion).
//
// Custom drivers apply ONLY to the native Vulkan backend
// (host/src/gfx/vk/*, MA_RENDERER=vulkan); ANGLE (the default GLES path)
// cannot use them (audit 11 V2). Selection (vulkan.driver = system | <pkg>)
// applies at next start; a crash-loop marker forces a one-time fallback to
// the system driver.
//
// Pure C++17/23, no Vulkan/JNI: testable on Linux (tests/gfx/vk_driver_*).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ma::gfx::vkdriver {

// Limits (zip-slip/size validation). Rejects otherwise with a reason.
inline constexpr uint64_t kMaxMetaJsonBytes = 64u << 10;
inline constexpr uint64_t kMaxDriverSoBytes = 120u << 20;
inline constexpr uint64_t kMaxPackageBytes = 300u << 20;
inline constexpr int kMinSupportedApi = 21;
inline constexpr int kGoodFramesToClear = 300;

struct DriverMeta {
    std::string id;  // directory name under the root (<pkg>)
    std::string name;
    std::string description;
    std::string author;
    std::string packageVersion;
    std::string vendor;  // "Qualcomm" | "Mesa"
    std::string driverVersion;  // e.g. "26.3.0"
    std::string libraryName;    // e.g. "libvulkan_freedreno.so"
    int minApi = 0;
    int schemaVersion = 1;
};

struct ParseResult {
    bool ok = false;
    DriverMeta meta;
    std::string error;
};

// Parses meta.json text. id_hint becomes meta.id (directory name).
ParseResult parse_meta_json(const std::string& text, const std::string& id_hint);

struct ValidateResult {
    bool ok = false;
    std::string error;
    DriverMeta meta;
};

// Validates an extracted package dir (<root>/<pkg>/): meta.json schema,
// minApi <= device_api, library file exists, aarch64 ELF, size limits.
ValidateResult validate_package_dir(const std::string& dir, int device_api = 35);

// True when a zip entry name is safe to extract (no absolute path, no "..",
// no drive letter, no backslash, non-empty, bounded length).
bool zip_entry_safe(const std::string& name);

// Valid package id (directory name): 1..64 chars of [a-z0-9_-.]. Empty when bad.
std::string sanitize_package_id(const std::string& raw);

// Lists valid packages under root (skips invalid dirs silently).
std::vector<DriverMeta> list_packages(const std::string& root, int device_api = 35);

// Selection persistence: <root>/selected contains "system" or a package id.
// Missing/unreadable file means "system".
std::string selected_driver(const std::string& root);
bool set_selected_driver(const std::string& root, const std::string& id);
bool remove_package(const std::string& root, const std::string& id);

// Human-readable one-liner for menus/logs.
std::string info_string(const DriverMeta& m);

// True for 64-bit ARM shared objects; fills soname_out with DT_SONAME when
// present (empty otherwise). reason explains a rejection.
bool is_aarch64_elf(const std::string& path, std::string& reason, std::string* soname_out = nullptr,
                    uint64_t max_bytes = kMaxDriverSoBytes);

// Crash-loop guard: marker <root>/attempt.json {pkgId} written BEFORE
// adrenotools_open_libvulkan, cleared after kGoodFramesToClear good frames.
bool mark_attempt(const std::string& root, const std::string& pkg);
bool clear_attempt(const std::string& root);
bool has_attempt(const std::string& root, std::string* pkg_out = nullptr);

struct CrashCheck {
    bool fallback = false;  // true: ignore the saved selection, use system
    std::string pkg;        // quarantined package ("" when none)
    std::string reason;     // log line when fallback
};

// Called at startup before any Vulkan load: when a marker from a previous run
// exists, quarantines that package (<pkg> -> <pkg>.bad[-N]), clears the
// marker, and asks the caller to fall back to the system driver.
CrashCheck check_crash_loop(const std::string& root);

// Frame-count helper: true once enough good presents happened to clear.
inline bool should_clear_after_frames(int frames_since_load) {
    return frames_since_load >= kGoodFramesToClear;
}

}  // namespace ma::gfx::vkdriver
