// Stage 0 capability probe (docs/modern/02-vulkan-backend.md, task 0/1 and §5).
//
// Collects instance/physical-device info (queue families, extensions, BC /
// ASTC / ETC2 / depth format support, limits) and renders it as grep-friendly
// `key: value` text. Used by tools/vkprobe (adb-pushable) and, at stage 3+,
// by renderer_vulkan init to pick the dynamic-state tier.
//
// This header includes no Vulkan and no game headers so the probe tool links
// only vk_capabilities.cpp + vk_translate.cpp. Never throws; every failure
// yields a report starting with `ok: false`.
#pragma once

#include <string>

namespace ma::gfx::vk {

// Full probe: creates a Vulkan instance, enumerates all physical devices,
// queries formats/limits/extensions, destroys the instance, and returns the
// text report. Safe to call with no Vulkan loader/driver present.
std::string probe_report();

}  // namespace ma::gfx::vk
