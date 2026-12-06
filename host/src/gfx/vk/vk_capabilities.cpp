// Stage 0 capability probe implementation. Links the system Vulkan loader on
// Linux and the NDK `vulkan` stub on Android; needs no surface, so the same
// binary path runs under lavapipe/X11 on Linux and headless on the device.
//
// Also pins every vk_translate.hpp constant against the real Vulkan headers
// (the translate header itself stays SDK-free for the unit test).
#include "gfx/vk/vk_capabilities.hpp"

#include "gfx/vk/vk_translate.hpp"

#ifdef __ANDROID__
#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR 1
#endif
#endif
#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <vector>

// Every value in vk_translate.hpp must be the Vulkan enum value it claims.
static_assert(static_cast<uint32_t>(ma::gfx::vk::BlendFactor::src_alpha_saturate) ==
              VK_BLEND_FACTOR_SRC_ALPHA_SATURATE);
static_assert(static_cast<uint32_t>(ma::gfx::vk::BlendOp::max) == VK_BLEND_OP_MAX);
static_assert(static_cast<uint32_t>(ma::gfx::vk::CompareOp::always) == VK_COMPARE_OP_ALWAYS);
static_assert(static_cast<uint32_t>(ma::gfx::vk::StencilOp::increment_and_wrap) ==
              VK_STENCIL_OP_INCREMENT_AND_WRAP);
static_assert(static_cast<uint32_t>(ma::gfx::vk::CullMode::back) == VK_CULL_MODE_BACK_BIT);
static_assert(ma::gfx::vk::kFrontFaceCounterClockwise == VK_FRONT_FACE_COUNTER_CLOCKWISE);
static_assert(static_cast<uint32_t>(ma::gfx::vk::PolygonMode::line) == VK_POLYGON_MODE_LINE);
static_assert(static_cast<uint32_t>(ma::gfx::vk::PrimitiveTopology::triangle_fan) ==
              VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN);
static_assert(static_cast<uint32_t>(ma::gfx::vk::Filter::linear) == VK_FILTER_LINEAR);
static_assert(static_cast<uint32_t>(ma::gfx::vk::MipmapMode::linear) == VK_SAMPLER_MIPMAP_MODE_LINEAR);
static_assert(static_cast<uint32_t>(ma::gfx::vk::AddressMode::mirror_clamp_to_edge) ==
              VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE);
static_assert(static_cast<uint32_t>(ma::gfx::vk::BorderColor::float_opaque_white) ==
              VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE);
static_assert(ma::gfx::vk::kFormatRgba8Unorm == VK_FORMAT_R8G8B8A8_UNORM);
static_assert(ma::gfx::vk::kFormatBgra8Unorm == VK_FORMAT_B8G8R8A8_UNORM);
static_assert(ma::gfx::vk::kFormatD24UnormS8Uint == VK_FORMAT_D24_UNORM_S8_UINT);
static_assert(ma::gfx::vk::kFormatD32SfloatS8Uint == VK_FORMAT_D32_SFLOAT_S8_UINT);
static_assert(ma::gfx::vk::kFormatBc1RgbaUnorm == VK_FORMAT_BC1_RGBA_UNORM_BLOCK);
static_assert(ma::gfx::vk::kFormatBc2Unorm == VK_FORMAT_BC2_UNORM_BLOCK);
static_assert(ma::gfx::vk::kFormatBc3Unorm == VK_FORMAT_BC3_UNORM_BLOCK);
static_assert(ma::gfx::vk::kFormatEtc2R8g8b8Unorm == VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK);
static_assert(ma::gfx::vk::kFormatAstc4x4Unorm == VK_FORMAT_ASTC_4x4_UNORM_BLOCK);

namespace ma::gfx::vk {

namespace {

bool has_extension(const std::vector<VkExtensionProperties>& list, const char* name) {
    for (const auto& e : list) {
        if (std::strcmp(e.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

std::string api_string(uint32_t v) {
    return std::format("{}.{}.{}", VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v), VK_VERSION_PATCH(v));
}

// `sampled filterable render-target depth` flags for one VkFormat.
std::string format_flags(VkPhysicalDevice device, VkFormat format, bool need_filterable) {
    VkFormatProperties p{};
    vkGetPhysicalDeviceFormatProperties(device, format, &p);
    auto bits = p.optimalTilingFeatures;
    bool sampled = (bits & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    bool filterable = (bits & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    bool target = (bits & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
    bool depth = (bits & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
    bool ok = sampled && (!need_filterable || filterable);
    return std::format("{} sampled={} filterable={} color_target={} depth_target={}", ok ? "YES" : "NO",
                       sampled ? 1 : 0, filterable ? 1 : 0, target ? 1 : 0, depth ? 1 : 0);
}

void append_device(std::string& out, VkPhysicalDevice device, unsigned index) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(device, &props);
    std::format_to(std::back_inserter(out), "device[{}].name: {}\n", index, props.deviceName);
    std::format_to(std::back_inserter(out), "device[{}].api: {}\n", index, api_string(props.apiVersion));
    std::format_to(std::back_inserter(out), "device[{}].driver: {}\n", index, api_string(props.driverVersion));
    std::format_to(std::back_inserter(out), "device[{}].vendor: {:#x} device: {:#x} type: {}\n", index,
                   props.vendorID, props.deviceID, static_cast<unsigned>(props.deviceType));

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> q(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &nq, q.data());
    std::format_to(std::back_inserter(out), "device[{}].queue_families: {}\n", index, nq);
    for (uint32_t i = 0; i < nq; ++i) {
        std::format_to(std::back_inserter(out), "device[{}].queue[{}]: flags={:#x} count={}\n", index, i,
                       q[i].queueFlags, q[i].queueCount);
    }

    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &ne, nullptr);
    std::vector<VkExtensionProperties> ext(ne);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &ne, ext.data());
    std::format_to(std::back_inserter(out), "device[{}].extensions: {}\n", index, ne);
    for (const char* name : {"VK_KHR_swapchain",
#ifdef VK_USE_PLATFORM_ANDROID_KHR
                             "VK_KHR_android_surface",
#endif
                             "VK_KHR_dynamic_rendering", "VK_EXT_extended_dynamic_state",
                             "VK_EXT_extended_dynamic_state2", "VK_EXT_extended_dynamic_state3",
                             "VK_KHR_push_descriptor", "VK_EXT_descriptor_buffer",
                             "VK_EXT_vertex_input_dynamic_state"}) {
        std::format_to(std::back_inserter(out), "device[{}].has_{}: {}\n", index, name + 3,
                       has_extension(ext, name) ? "YES" : "NO");
    }

    // Formats the backend cares about (see sampled_format/depth_format).
    std::format_to(std::back_inserter(out), "device[{}].fmt_B8G8R8A8_UNORM: {}\n", index,
                   format_flags(device, VK_FORMAT_B8G8R8A8_UNORM, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_R8G8B8A8_UNORM: {}\n", index,
                   format_flags(device, VK_FORMAT_R8G8B8A8_UNORM, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_BC1_RGBA: {}\n", index,
                   format_flags(device, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_BC2: {}\n", index,
                   format_flags(device, VK_FORMAT_BC2_UNORM_BLOCK, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_BC3: {}\n", index,
                   format_flags(device, VK_FORMAT_BC3_UNORM_BLOCK, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_ETC2_RGB8: {}\n", index,
                   format_flags(device, VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_ASTC_4x4: {}\n", index,
                   format_flags(device, VK_FORMAT_ASTC_4x4_UNORM_BLOCK, true));
    std::format_to(std::back_inserter(out), "device[{}].fmt_D32_SFLOAT_S8: {}\n", index,
                   format_flags(device, VK_FORMAT_D32_SFLOAT_S8_UINT, false));
    std::format_to(std::back_inserter(out), "device[{}].fmt_D24_UNORM_S8: {}\n", index,
                   format_flags(device, VK_FORMAT_D24_UNORM_S8_UINT, false));

    const auto& l = props.limits;
    std::format_to(std::back_inserter(out), "device[{}].minUniformBufferOffsetAlignment: {}\n", index,
                   l.minUniformBufferOffsetAlignment);
    std::format_to(std::back_inserter(out), "device[{}].maxDescriptorSetSamplers: {}\n", index,
                   l.maxDescriptorSetSamplers);
    std::format_to(std::back_inserter(out), "device[{}].maxBoundDescriptorSets: {}\n", index,
                   l.maxBoundDescriptorSets);
    // Extension-gated properties via properties2; zero-initialized structs
    // stay 0 when the driver does not support the extension.
    VkPhysicalDeviceSubgroupProperties subgroup{};
    subgroup.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
    VkPhysicalDevicePushDescriptorPropertiesKHR push{};
    push.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR;
    push.pNext = &subgroup;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &push;
    vkGetPhysicalDeviceProperties2(device, &props2);
    std::format_to(std::back_inserter(out), "device[{}].maxPushDescriptors: {}\n", index,
                   push.maxPushDescriptors);
    std::format_to(std::back_inserter(out), "device[{}].subgroupSize: {} stages: {:#x}\n", index,
                   subgroup.subgroupSize, subgroup.supportedStages);
    VkPhysicalDeviceFeatures f{};
    vkGetPhysicalDeviceFeatures(device, &f);
    std::format_to(std::back_inserter(out), "device[{}].samplerAnisotropy: {}\n", index,
                   f.samplerAnisotropy ? "YES" : "NO");
}

}  // namespace

std::string probe_report() {
    std::string out;
    uint32_t loader = 0;
    if (vkEnumerateInstanceVersion(&loader) == VK_SUCCESS) {
        std::format_to(std::back_inserter(out), "loader.api: {}\n", api_string(loader));
    } else {
        out += "loader.api: 1.0 (vkEnumerateInstanceVersion missing)\n";
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "ma-vkprobe";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    if (VkResult r = vkCreateInstance(&ici, nullptr, &instance); r != VK_SUCCESS) {
        std::format_to(std::back_inserter(out), "ok: false\nerror: vkCreateInstance={}\n", static_cast<int>(r));
        return out;
    }

    uint32_t ni = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &ni, nullptr);
    std::vector<VkExtensionProperties> iext(ni);
    vkEnumerateInstanceExtensionProperties(nullptr, &ni, iext.data());
    std::format_to(std::back_inserter(out), "instance.extensions: {}\n", ni);
    for (const char* name : {"VK_KHR_surface",
#ifdef VK_USE_PLATFORM_ANDROID_KHR
                             "VK_KHR_android_surface",
#endif
                             "VK_EXT_debug_utils"}) {
        std::format_to(std::back_inserter(out), "instance.has_{}: {}\n", name + 3,
                       has_extension(iext, name) ? "YES" : "NO");
    }

    uint32_t nd = 0;
    vkEnumeratePhysicalDevices(instance, &nd, nullptr);
    std::vector<VkPhysicalDevice> dev(nd);
    if (nd) {
        vkEnumeratePhysicalDevices(instance, &nd, dev.data());
    }
    std::format_to(std::back_inserter(out), "devices: {}\n", nd);
    for (uint32_t i = 0; i < nd; ++i) {
        append_device(out, dev[i], i);
    }
    out += "ok: true\n";
    vkDestroyInstance(instance, nullptr);
    return out;
}

}  // namespace ma::gfx::vk
