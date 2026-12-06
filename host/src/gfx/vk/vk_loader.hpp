// Vulkan loader shim (task DRV, docs/modern/11-vulkan-drivers.md).
//
// Today ma_vk_backend links libvulkan.so directly and calls vk* by name.
// This shim instead DEFINES every Vulkan entry point the backend uses (see
// vk_loader.cpp, generated against the NDK Vulkan headers) with hidden
// visibility and forwards to function pointers resolved at startup from:
//   - the system libvulkan.so (dlopen), the default; or
//   - a custom driver opened with libadrenotools (adrenotools_open_libvulkan
//     with the app's private driver dir, hook lib dir = nativeLibraryDir,
//     tmp dir = nullptr on API 29+ memfd path), when the driver manager
//     selection (vulkan.driver) names an installed package.
//
// Custom drivers apply ONLY to the native Vulkan backend
// (MA_RENDERER=vulkan); ANGLE (default GLES path) cannot use them.
//
// Never throws, never aborts: before init (or after a failed init) every
// VkResult-returning entry returns VK_ERROR_INITIALIZATION_FAILED, void
// entries are no-ops, and pointer queries return null.
#pragma once

#include <string>

namespace ma::gfx::vkloader {

struct Config {
    // System loader SONAMEs tried in order.
    std::string system_lib = "libvulkan.so";
    // Custom driver (adrenotools CUSTOM path). Empty driver_dir = system.
    std::string driver_dir;    // app-private files/vkdrivers/<pkg>/
    std::string driver_name;   // libraryName from meta.json
    std::string hook_dir;      // nativeLibraryDir (holds libhook_impl/main_hook)
    std::string tmp_dir;       // writable staging; "" = memfd path (API 29+)
    bool use_custom = false;
};

// Resolves all entry points. Safe to call once per process before the first
// vk* call (must precede ANY Vulkan load for the adrenotools hooks to apply).
// Returns true when at least vkGetInstanceProcAddr resolved.
bool init(const Config& cfg);

// State for logs/menus. Never null.
const char* status_text();    // "system libvulkan.so" | "custom <dir>/<so>" | "uninitialized: <why>"
const char* active_source();  // "system" | "custom" | "uninitialized"
bool initialized();

// Lazy first-use init from MA_VK_* env (called automatically by every shim
// entry point; also callable directly). Safe to call repeatedly.
void ensure_env_init();

// Per-present frame note for the crash-loop guard: clears the attempt marker
// after kGoodFramesToClear good frames. VKFIX/menu owner wires one call per
// present; DriverManager.noteGoodFrames clears the same file from Java.
void note_frame();

// Releases the handle (tests only; the app keeps it until process exit).
void shutdown_for_test();
void reset_for_test();

}  // namespace ma::gfx::vkloader
