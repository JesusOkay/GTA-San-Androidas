// Vulkan loader shim (task DRV, docs/modern/11-vulkan-drivers.md).
//
// Defines every Vulkan entry point host/src/gfx/vk/* calls (hidden
// visibility) and forwards to pointers resolved at startup from the
// system libvulkan.so or a custom driver via libadrenotools. Generated
// against the NDK Vulkan headers; signatures must match vulkan_core.h
// + vulkan_android.h. Re-implemented for MacAndreas (XHYN-IV's
// driver_proxy.cpp is GPLv3 and was read for reference only).
#include "gfx/vk/vk_loader.hpp"

#include "gfx/vk/driver_manager.hpp"

#ifdef __ANDROID__
#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR 1
#endif
#endif
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace ma::gfx::vkloader {

namespace detail {

static PFN_vkAcquireNextImageKHR f_vkAcquireNextImageKHR = nullptr;
static PFN_vkAllocateCommandBuffers f_vkAllocateCommandBuffers = nullptr;
static PFN_vkAllocateDescriptorSets f_vkAllocateDescriptorSets = nullptr;
static PFN_vkAllocateMemory f_vkAllocateMemory = nullptr;
static PFN_vkBeginCommandBuffer f_vkBeginCommandBuffer = nullptr;
static PFN_vkBindBufferMemory f_vkBindBufferMemory = nullptr;
static PFN_vkBindImageMemory f_vkBindImageMemory = nullptr;
static PFN_vkCmdBeginRenderPass f_vkCmdBeginRenderPass = nullptr;
static PFN_vkCmdBeginRendering f_vkCmdBeginRendering = nullptr;
static PFN_vkCmdBeginRenderingKHR f_vkCmdBeginRenderingKHR = nullptr;
static PFN_vkCmdBindDescriptorSets f_vkCmdBindDescriptorSets = nullptr;
static PFN_vkCmdBindIndexBuffer f_vkCmdBindIndexBuffer = nullptr;
static PFN_vkCmdBindPipeline f_vkCmdBindPipeline = nullptr;
static PFN_vkCmdBindVertexBuffers f_vkCmdBindVertexBuffers = nullptr;
static PFN_vkCmdBlitImage f_vkCmdBlitImage = nullptr;
static PFN_vkCmdClearAttachments f_vkCmdClearAttachments = nullptr;
static PFN_vkCmdClearColorImage f_vkCmdClearColorImage = nullptr;
static PFN_vkCmdClearDepthStencilImage f_vkCmdClearDepthStencilImage = nullptr;
static PFN_vkCmdCopyBufferToImage f_vkCmdCopyBufferToImage = nullptr;
static PFN_vkCmdCopyImageToBuffer f_vkCmdCopyImageToBuffer = nullptr;
static PFN_vkCmdDraw f_vkCmdDraw = nullptr;
static PFN_vkCmdDrawIndexed f_vkCmdDrawIndexed = nullptr;
static PFN_vkCmdEndRenderPass f_vkCmdEndRenderPass = nullptr;
static PFN_vkCmdEndRendering f_vkCmdEndRendering = nullptr;
static PFN_vkCmdEndRenderingKHR f_vkCmdEndRenderingKHR = nullptr;
static PFN_vkCmdPipelineBarrier f_vkCmdPipelineBarrier = nullptr;
static PFN_vkCmdPushConstants f_vkCmdPushConstants = nullptr;
static PFN_vkCmdPushDescriptorSetKHR f_vkCmdPushDescriptorSetKHR = nullptr;
static PFN_vkCmdSetBlendConstants f_vkCmdSetBlendConstants = nullptr;
static PFN_vkCmdSetCullMode f_vkCmdSetCullMode = nullptr;
static PFN_vkCmdSetCullModeEXT f_vkCmdSetCullModeEXT = nullptr;
static PFN_vkCmdSetDepthBias f_vkCmdSetDepthBias = nullptr;
static PFN_vkCmdSetDepthCompareOp f_vkCmdSetDepthCompareOp = nullptr;
static PFN_vkCmdSetDepthCompareOpEXT f_vkCmdSetDepthCompareOpEXT = nullptr;
static PFN_vkCmdSetDepthTestEnable f_vkCmdSetDepthTestEnable = nullptr;
static PFN_vkCmdSetDepthTestEnableEXT f_vkCmdSetDepthTestEnableEXT = nullptr;
static PFN_vkCmdSetDepthWriteEnable f_vkCmdSetDepthWriteEnable = nullptr;
static PFN_vkCmdSetDepthWriteEnableEXT f_vkCmdSetDepthWriteEnableEXT = nullptr;
static PFN_vkCmdSetFrontFace f_vkCmdSetFrontFace = nullptr;
static PFN_vkCmdSetFrontFaceEXT f_vkCmdSetFrontFaceEXT = nullptr;
static PFN_vkCmdSetPrimitiveTopology f_vkCmdSetPrimitiveTopology = nullptr;
static PFN_vkCmdSetPrimitiveTopologyEXT f_vkCmdSetPrimitiveTopologyEXT = nullptr;
static PFN_vkCmdSetScissor f_vkCmdSetScissor = nullptr;
static PFN_vkCmdSetStencilCompareMask f_vkCmdSetStencilCompareMask = nullptr;
static PFN_vkCmdSetStencilOp f_vkCmdSetStencilOp = nullptr;
static PFN_vkCmdSetStencilOpEXT f_vkCmdSetStencilOpEXT = nullptr;
static PFN_vkCmdSetStencilReference f_vkCmdSetStencilReference = nullptr;
static PFN_vkCmdSetStencilTestEnable f_vkCmdSetStencilTestEnable = nullptr;
static PFN_vkCmdSetStencilTestEnableEXT f_vkCmdSetStencilTestEnableEXT = nullptr;
static PFN_vkCmdSetStencilWriteMask f_vkCmdSetStencilWriteMask = nullptr;
static PFN_vkCmdSetViewport f_vkCmdSetViewport = nullptr;
#ifdef VK_USE_PLATFORM_ANDROID_KHR
static PFN_vkCreateAndroidSurfaceKHR f_vkCreateAndroidSurfaceKHR = nullptr;
#endif
static PFN_vkCreateBuffer f_vkCreateBuffer = nullptr;
static PFN_vkCreateCommandPool f_vkCreateCommandPool = nullptr;
static PFN_vkCreateDebugUtilsMessengerEXT f_vkCreateDebugUtilsMessengerEXT = nullptr;
static PFN_vkCreateDescriptorPool f_vkCreateDescriptorPool = nullptr;
static PFN_vkCreateDescriptorSetLayout f_vkCreateDescriptorSetLayout = nullptr;
static PFN_vkCreateDevice f_vkCreateDevice = nullptr;
static PFN_vkCreateFence f_vkCreateFence = nullptr;
static PFN_vkCreateFramebuffer f_vkCreateFramebuffer = nullptr;
static PFN_vkCreateGraphicsPipelines f_vkCreateGraphicsPipelines = nullptr;
static PFN_vkCreateImage f_vkCreateImage = nullptr;
static PFN_vkCreateImageView f_vkCreateImageView = nullptr;
static PFN_vkCreateInstance f_vkCreateInstance = nullptr;
static PFN_vkCreatePipelineCache f_vkCreatePipelineCache = nullptr;
static PFN_vkCreatePipelineLayout f_vkCreatePipelineLayout = nullptr;
static PFN_vkCreateRenderPass f_vkCreateRenderPass = nullptr;
static PFN_vkCreateSampler f_vkCreateSampler = nullptr;
static PFN_vkCreateSemaphore f_vkCreateSemaphore = nullptr;
static PFN_vkCreateShaderModule f_vkCreateShaderModule = nullptr;
static PFN_vkCreateSwapchainKHR f_vkCreateSwapchainKHR = nullptr;
static PFN_vkDestroyBuffer f_vkDestroyBuffer = nullptr;
static PFN_vkDestroyCommandPool f_vkDestroyCommandPool = nullptr;
static PFN_vkDestroyDebugUtilsMessengerEXT f_vkDestroyDebugUtilsMessengerEXT = nullptr;
static PFN_vkDestroyDescriptorPool f_vkDestroyDescriptorPool = nullptr;
static PFN_vkDestroyDescriptorSetLayout f_vkDestroyDescriptorSetLayout = nullptr;
static PFN_vkDestroyDevice f_vkDestroyDevice = nullptr;
static PFN_vkDestroyFence f_vkDestroyFence = nullptr;
static PFN_vkDestroyFramebuffer f_vkDestroyFramebuffer = nullptr;
static PFN_vkDestroyImage f_vkDestroyImage = nullptr;
static PFN_vkDestroyImageView f_vkDestroyImageView = nullptr;
static PFN_vkDestroyInstance f_vkDestroyInstance = nullptr;
static PFN_vkDestroyPipeline f_vkDestroyPipeline = nullptr;
static PFN_vkDestroyPipelineCache f_vkDestroyPipelineCache = nullptr;
static PFN_vkDestroyPipelineLayout f_vkDestroyPipelineLayout = nullptr;
static PFN_vkDestroyRenderPass f_vkDestroyRenderPass = nullptr;
static PFN_vkDestroySampler f_vkDestroySampler = nullptr;
static PFN_vkDestroySemaphore f_vkDestroySemaphore = nullptr;
static PFN_vkDestroyShaderModule f_vkDestroyShaderModule = nullptr;
static PFN_vkDestroySurfaceKHR f_vkDestroySurfaceKHR = nullptr;
static PFN_vkDestroySwapchainKHR f_vkDestroySwapchainKHR = nullptr;
static PFN_vkDeviceWaitIdle f_vkDeviceWaitIdle = nullptr;
static PFN_vkEndCommandBuffer f_vkEndCommandBuffer = nullptr;
static PFN_vkEnumerateDeviceExtensionProperties f_vkEnumerateDeviceExtensionProperties = nullptr;
static PFN_vkEnumerateInstanceExtensionProperties f_vkEnumerateInstanceExtensionProperties = nullptr;
static PFN_vkEnumerateInstanceLayerProperties f_vkEnumerateInstanceLayerProperties = nullptr;
static PFN_vkEnumerateInstanceVersion f_vkEnumerateInstanceVersion = nullptr;
static PFN_vkEnumeratePhysicalDevices f_vkEnumeratePhysicalDevices = nullptr;
static PFN_vkFreeCommandBuffers f_vkFreeCommandBuffers = nullptr;
static PFN_vkFreeMemory f_vkFreeMemory = nullptr;
static PFN_vkGetBufferMemoryRequirements f_vkGetBufferMemoryRequirements = nullptr;
static PFN_vkGetDeviceProcAddr f_vkGetDeviceProcAddr = nullptr;
static PFN_vkGetDeviceQueue f_vkGetDeviceQueue = nullptr;
static PFN_vkGetImageMemoryRequirements f_vkGetImageMemoryRequirements = nullptr;
static PFN_vkGetInstanceProcAddr f_vkGetInstanceProcAddr = nullptr;
static PFN_vkGetPhysicalDeviceFeatures f_vkGetPhysicalDeviceFeatures = nullptr;
static PFN_vkGetPhysicalDeviceFormatProperties f_vkGetPhysicalDeviceFormatProperties = nullptr;
static PFN_vkGetPhysicalDeviceMemoryProperties f_vkGetPhysicalDeviceMemoryProperties = nullptr;
static PFN_vkGetPhysicalDeviceProperties f_vkGetPhysicalDeviceProperties = nullptr;
static PFN_vkGetPhysicalDeviceProperties2 f_vkGetPhysicalDeviceProperties2 = nullptr;
static PFN_vkGetPhysicalDeviceFeatures2 f_vkGetPhysicalDeviceFeatures2 = nullptr;
static PFN_vkGetPhysicalDeviceQueueFamilyProperties f_vkGetPhysicalDeviceQueueFamilyProperties = nullptr;
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
static PFN_vkGetPhysicalDeviceSurfaceFormatsKHR f_vkGetPhysicalDeviceSurfaceFormatsKHR = nullptr;
static PFN_vkGetPhysicalDeviceSurfaceSupportKHR f_vkGetPhysicalDeviceSurfaceSupportKHR = nullptr;
static PFN_vkGetPipelineCacheData f_vkGetPipelineCacheData = nullptr;
static PFN_vkGetSwapchainImagesKHR f_vkGetSwapchainImagesKHR = nullptr;
static PFN_vkMapMemory f_vkMapMemory = nullptr;
static PFN_vkQueuePresentKHR f_vkQueuePresentKHR = nullptr;
static PFN_vkQueueSubmit f_vkQueueSubmit = nullptr;
static PFN_vkQueueWaitIdle f_vkQueueWaitIdle = nullptr;
static PFN_vkResetCommandPool f_vkResetCommandPool = nullptr;
static PFN_vkResetDescriptorPool f_vkResetDescriptorPool = nullptr;
static PFN_vkResetFences f_vkResetFences = nullptr;
static PFN_vkUnmapMemory f_vkUnmapMemory = nullptr;
static PFN_vkUpdateDescriptorSets f_vkUpdateDescriptorSets = nullptr;
static PFN_vkWaitForFences f_vkWaitForFences = nullptr;

static void* g_handle = nullptr;
static std::string g_status = "uninitialized";
static std::string g_source = "uninitialized";
static bool g_inited = false;
static std::mutex g_mu;

}  // namespace detail

const char* status_text() { return detail::g_status.c_str(); }
const char* active_source() { return detail::g_source.c_str(); }
bool initialized() { return detail::g_inited; }

void shutdown_for_test() {
    std::lock_guard<std::mutex> l(detail::g_mu);
    if (detail::g_handle) dlclose(detail::g_handle);
    detail::g_handle = nullptr;
    detail::f_vkAcquireNextImageKHR = nullptr;
    detail::f_vkAllocateCommandBuffers = nullptr;
    detail::f_vkAllocateDescriptorSets = nullptr;
    detail::f_vkAllocateMemory = nullptr;
    detail::f_vkBeginCommandBuffer = nullptr;
    detail::f_vkBindBufferMemory = nullptr;
    detail::f_vkBindImageMemory = nullptr;
    detail::f_vkCmdBeginRenderPass = nullptr;
    detail::f_vkCmdBeginRendering = nullptr;
    detail::f_vkCmdBeginRenderingKHR = nullptr;
    detail::f_vkCmdBindDescriptorSets = nullptr;
    detail::f_vkCmdBindIndexBuffer = nullptr;
    detail::f_vkCmdBindPipeline = nullptr;
    detail::f_vkCmdBindVertexBuffers = nullptr;
    detail::f_vkCmdBlitImage = nullptr;
    detail::f_vkCmdClearAttachments = nullptr;
    detail::f_vkCmdClearColorImage = nullptr;
    detail::f_vkCmdClearDepthStencilImage = nullptr;
    detail::f_vkCmdCopyBufferToImage = nullptr;
    detail::f_vkCmdCopyImageToBuffer = nullptr;
    detail::f_vkCmdDraw = nullptr;
    detail::f_vkCmdDrawIndexed = nullptr;
    detail::f_vkCmdEndRenderPass = nullptr;
    detail::f_vkCmdEndRendering = nullptr;
    detail::f_vkCmdEndRenderingKHR = nullptr;
    detail::f_vkCmdPipelineBarrier = nullptr;
    detail::f_vkCmdPushConstants = nullptr;
    detail::f_vkCmdPushDescriptorSetKHR = nullptr;
    detail::f_vkCmdSetBlendConstants = nullptr;
    detail::f_vkCmdSetCullMode = nullptr;
    detail::f_vkCmdSetCullModeEXT = nullptr;
    detail::f_vkCmdSetDepthBias = nullptr;
    detail::f_vkCmdSetDepthCompareOp = nullptr;
    detail::f_vkCmdSetDepthCompareOpEXT = nullptr;
    detail::f_vkCmdSetDepthTestEnable = nullptr;
    detail::f_vkCmdSetDepthTestEnableEXT = nullptr;
    detail::f_vkCmdSetDepthWriteEnable = nullptr;
    detail::f_vkCmdSetDepthWriteEnableEXT = nullptr;
    detail::f_vkCmdSetFrontFace = nullptr;
    detail::f_vkCmdSetFrontFaceEXT = nullptr;
    detail::f_vkCmdSetPrimitiveTopology = nullptr;
    detail::f_vkCmdSetPrimitiveTopologyEXT = nullptr;
    detail::f_vkCmdSetScissor = nullptr;
    detail::f_vkCmdSetStencilCompareMask = nullptr;
    detail::f_vkCmdSetStencilOp = nullptr;
    detail::f_vkCmdSetStencilOpEXT = nullptr;
    detail::f_vkCmdSetStencilReference = nullptr;
    detail::f_vkCmdSetStencilTestEnable = nullptr;
    detail::f_vkCmdSetStencilTestEnableEXT = nullptr;
    detail::f_vkCmdSetStencilWriteMask = nullptr;
    detail::f_vkCmdSetViewport = nullptr;
#ifdef VK_USE_PLATFORM_ANDROID_KHR
    detail::f_vkCreateAndroidSurfaceKHR = nullptr;
#endif
    detail::f_vkCreateBuffer = nullptr;
    detail::f_vkCreateCommandPool = nullptr;
    detail::f_vkCreateDebugUtilsMessengerEXT = nullptr;
    detail::f_vkCreateDescriptorPool = nullptr;
    detail::f_vkCreateDescriptorSetLayout = nullptr;
    detail::f_vkCreateDevice = nullptr;
    detail::f_vkCreateFence = nullptr;
    detail::f_vkCreateFramebuffer = nullptr;
    detail::f_vkCreateGraphicsPipelines = nullptr;
    detail::f_vkCreateImage = nullptr;
    detail::f_vkCreateImageView = nullptr;
    detail::f_vkCreateInstance = nullptr;
    detail::f_vkCreatePipelineCache = nullptr;
    detail::f_vkCreatePipelineLayout = nullptr;
    detail::f_vkCreateRenderPass = nullptr;
    detail::f_vkCreateSampler = nullptr;
    detail::f_vkCreateSemaphore = nullptr;
    detail::f_vkCreateShaderModule = nullptr;
    detail::f_vkCreateSwapchainKHR = nullptr;
    detail::f_vkDestroyBuffer = nullptr;
    detail::f_vkDestroyCommandPool = nullptr;
    detail::f_vkDestroyDebugUtilsMessengerEXT = nullptr;
    detail::f_vkDestroyDescriptorPool = nullptr;
    detail::f_vkDestroyDescriptorSetLayout = nullptr;
    detail::f_vkDestroyDevice = nullptr;
    detail::f_vkDestroyFence = nullptr;
    detail::f_vkDestroyFramebuffer = nullptr;
    detail::f_vkDestroyImage = nullptr;
    detail::f_vkDestroyImageView = nullptr;
    detail::f_vkDestroyInstance = nullptr;
    detail::f_vkDestroyPipeline = nullptr;
    detail::f_vkDestroyPipelineCache = nullptr;
    detail::f_vkDestroyPipelineLayout = nullptr;
    detail::f_vkDestroyRenderPass = nullptr;
    detail::f_vkDestroySampler = nullptr;
    detail::f_vkDestroySemaphore = nullptr;
    detail::f_vkDestroyShaderModule = nullptr;
    detail::f_vkDestroySurfaceKHR = nullptr;
    detail::f_vkDestroySwapchainKHR = nullptr;
    detail::f_vkDeviceWaitIdle = nullptr;
    detail::f_vkEndCommandBuffer = nullptr;
    detail::f_vkEnumerateDeviceExtensionProperties = nullptr;
    detail::f_vkEnumerateInstanceExtensionProperties = nullptr;
    detail::f_vkEnumerateInstanceLayerProperties = nullptr;
    detail::f_vkEnumerateInstanceVersion = nullptr;
    detail::f_vkEnumeratePhysicalDevices = nullptr;
    detail::f_vkFreeCommandBuffers = nullptr;
    detail::f_vkFreeMemory = nullptr;
    detail::f_vkGetBufferMemoryRequirements = nullptr;
    detail::f_vkGetDeviceProcAddr = nullptr;
    detail::f_vkGetDeviceQueue = nullptr;
    detail::f_vkGetImageMemoryRequirements = nullptr;
    detail::f_vkGetInstanceProcAddr = nullptr;
    detail::f_vkGetPhysicalDeviceFeatures = nullptr;
    detail::f_vkGetPhysicalDeviceFormatProperties = nullptr;
    detail::f_vkGetPhysicalDeviceMemoryProperties = nullptr;
    detail::f_vkGetPhysicalDeviceProperties = nullptr;
    detail::f_vkGetPhysicalDeviceProperties2 = nullptr;
    detail::f_vkGetPhysicalDeviceFeatures2 = nullptr;
    detail::f_vkGetPhysicalDeviceQueueFamilyProperties = nullptr;
    detail::f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
    detail::f_vkGetPhysicalDeviceSurfaceFormatsKHR = nullptr;
    detail::f_vkGetPhysicalDeviceSurfaceSupportKHR = nullptr;
    detail::f_vkGetPipelineCacheData = nullptr;
    detail::f_vkGetSwapchainImagesKHR = nullptr;
    detail::f_vkMapMemory = nullptr;
    detail::f_vkQueuePresentKHR = nullptr;
    detail::f_vkQueueSubmit = nullptr;
    detail::f_vkQueueWaitIdle = nullptr;
    detail::f_vkResetCommandPool = nullptr;
    detail::f_vkResetDescriptorPool = nullptr;
    detail::f_vkResetFences = nullptr;
    detail::f_vkUnmapMemory = nullptr;
    detail::f_vkUpdateDescriptorSets = nullptr;
    detail::f_vkWaitForFences = nullptr;
    detail::g_inited = false;
    detail::g_status = "uninitialized";
    detail::g_source = "uninitialized";
}
void reset_for_test();

// Lazy first-use init from MA_VK_* env (set by DriverManager.earlyInit before
// the game thread starts). This keeps renderer_vulkan.cpp untouched (VKFIX
// owns it): the backend's first vk call (vkEnumerateInstanceVersion /
// vkCreateInstance) triggers the resolve, which still precedes ANY Vulkan
// load in the process when MA_RENDERER=vulkan (create_vulkan runs before any
// ANGLE/EGL init on that path). Applies to custom drivers only at next start.
static std::atomic<bool> g_env_init{false};
static std::atomic<int> g_frame_count{0};

void ensure_env_init() {
    if (g_env_init.load(std::memory_order_acquire)) {
        return;
    }
    static std::mutex env_mu;
    std::lock_guard<std::mutex> l(env_mu);
    if (g_env_init.load(std::memory_order_relaxed)) {
        return;
    }
    Config cfg;
    if (const char* syslib = std::getenv("MA_VK_SYSTEM_LIB"); syslib && *syslib) {
        cfg.system_lib = syslib;
    }
    const char* drv = std::getenv("MA_VK_DRIVER");
    const char* root = std::getenv("MA_VK_DRIVER_ROOT");
    const char* hook = std::getenv("MA_VK_HOOK_DIR");
    const char* tmp = std::getenv("MA_VK_TMP_DIR");
    const std::string sel = drv ? drv : "system";
    if (!sel.empty() && sel != "system" && root && *root && hook && *hook) {
        ma::gfx::vkdriver::CrashCheck cc = ma::gfx::vkdriver::check_crash_loop(root);
        if (cc.fallback) {
            std::fprintf(stderr, "%s\n", cc.reason.c_str());
        } else {
            ma::gfx::vkdriver::ValidateResult v =
                ma::gfx::vkdriver::validate_package_dir(std::string(root) + "/" + sel);
            if (v.ok) {
                // Crash-loop marker BEFORE adrenotools_open_libvulkan; cleared
                // after kGoodFramesToClear good frames (note_frame() or the
                // Java DriverManager.noteGoodFrames poll, same file).
                ma::gfx::vkdriver::mark_attempt(root, sel);
                cfg.use_custom = true;
                // libadrenotools concatenates dir + name with no separator
                // (stat(customDriverDir + customDriverName)), so both
                // directories must end with '/'; without it the open
                // silently returned null on the device.
                cfg.driver_dir = std::string(root) + "/" + sel + "/";
                cfg.driver_name = v.meta.libraryName;
                cfg.hook_dir = hook;
                if (!cfg.hook_dir.empty() && cfg.hook_dir.back() != '/') {
                    cfg.hook_dir += '/';
                }
                if (tmp && *tmp) {
                    cfg.tmp_dir = tmp;
                }
            } else {
                std::fprintf(stderr, "[VKDRIVER] selected '%s' invalid (%s); system driver\n",
                             sel.c_str(), v.error.c_str());
            }
        }
    }
    const bool ok = init(cfg);
    // One line per process: which Vulkan driver actually loaded and why.
    std::fprintf(stderr, "[VKDRIVER] selected=%s custom=%d loaded=%d source=%s status=%s\n", sel.c_str(),
                 cfg.use_custom ? 1 : 0, ok ? 1 : 0, active_source(), status_text());
    g_env_init.store(true, std::memory_order_release);
}

// Called per present once VKFIX wires it (or Java noteGoodFrames polls the
// same marker file). Clears the crash marker after enough good frames.
void note_frame() {
    const int n = g_frame_count.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == ma::gfx::vkdriver::kGoodFramesToClear) {
        if (const char* root = std::getenv("MA_VK_DRIVER_ROOT"); root && *root) {
            ma::gfx::vkdriver::clear_attempt(root);
        }
    }
}

void reset_for_test() {
    shutdown_for_test();
    g_env_init.store(false, std::memory_order_release);
    g_frame_count.store(0, std::memory_order_release);
}

#ifdef __ANDROID__
// Linked from third_party/adrenotools (vk_backend.cmake). A strong reference:
// a weak one never pulls driver.o out of the static archive, which left the
// symbol null on device and silently forced the system driver.
#include <adrenotools/driver.h>
#else
// Linux/tests: no adrenotools.
extern "C" __attribute__((weak)) void* adrenotools_open_libvulkan(
    int dlopenMode, int featureFlags, const char* tmpLibDir, const char* hookLibDir,
    const char* customDriverDir, const char* customDriverName, const char* fileRedirectDir,
    void** userMappingHandle);
#endif
#ifdef __ANDROID__
static constexpr int kAdrenotoolsCustom = 1 << 0;
#endif

static void* try_dlopen(const char* name) {
    void* h = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    return h;
}

bool init(const Config& cfg) {
    std::lock_guard<std::mutex> l(detail::g_mu);
    if (detail::g_inited) return detail::f_vkGetInstanceProcAddr != nullptr;
    void* handle = nullptr;
    std::string why;
    bool custom_ok = false;
    if (cfg.use_custom && !cfg.driver_dir.empty() && !cfg.driver_name.empty()) {
#ifdef __ANDROID__
        if (adrenotools_open_libvulkan && !cfg.hook_dir.empty()) {
            const char* tmp = cfg.tmp_dir.empty() ? nullptr : cfg.tmp_dir.c_str();
            handle = adrenotools_open_libvulkan(RTLD_NOW, kAdrenotoolsCustom, tmp,
                                              cfg.hook_dir.c_str(), cfg.driver_dir.c_str(),
                                              cfg.driver_name.c_str(), nullptr, nullptr);
            if (handle) {
                auto g = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle, "vkGetInstanceProcAddr"));
                if (g) custom_ok = true; else { why = "custom handle lacks vkGetInstanceProcAddr"; dlclose(handle); handle = nullptr; }
            } else { why = "adrenotools_open_libvulkan returned null"; }
        } else { why = "adrenotools unavailable (weak symbol null or empty hook_dir)"; }
#else
        // Linux/tests: no adrenotools; a fake driver dir may hold a stand-in libvulkan.
        {
            const std::string p = cfg.driver_dir + "/" + cfg.driver_name;
            handle = try_dlopen(p.c_str());
            if (handle) {
                auto g = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle, "vkGetInstanceProcAddr"));
                if (g) custom_ok = true; else { why = "fake driver lacks vkGetInstanceProcAddr"; dlclose(handle); handle = nullptr; }
            } else {
                const char* err = dlerror();
                why = std::string("dlopen fake driver failed: ") + (err ? err : "?");
            }
        }
#endif
    }
    if (!custom_ok) {
        if (handle) { dlclose(handle); handle = nullptr; }
        handle = try_dlopen(cfg.system_lib.c_str());
#ifndef __ANDROID__
        if (!handle) handle = try_dlopen("libvulkan.so.1");
#endif
        if (!handle) {
            const char* err = dlerror();
            detail::g_status =
                std::string("uninitialized: ") + (why.empty() ? (err ? err : "no loader") : why);
            detail::g_source = "uninitialized";
            return false;
        }
    }
    // Resolve bootstrap first, then everything else (missing KHR aliases stay null -> caller falls back).
    detail::f_vkAcquireNextImageKHR = reinterpret_cast<PFN_vkAcquireNextImageKHR>(dlsym(handle, "vkAcquireNextImageKHR"));
    detail::f_vkAllocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(dlsym(handle, "vkAllocateCommandBuffers"));
    detail::f_vkAllocateDescriptorSets = reinterpret_cast<PFN_vkAllocateDescriptorSets>(dlsym(handle, "vkAllocateDescriptorSets"));
    detail::f_vkAllocateMemory = reinterpret_cast<PFN_vkAllocateMemory>(dlsym(handle, "vkAllocateMemory"));
    detail::f_vkBeginCommandBuffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(dlsym(handle, "vkBeginCommandBuffer"));
    detail::f_vkBindBufferMemory = reinterpret_cast<PFN_vkBindBufferMemory>(dlsym(handle, "vkBindBufferMemory"));
    detail::f_vkBindImageMemory = reinterpret_cast<PFN_vkBindImageMemory>(dlsym(handle, "vkBindImageMemory"));
    detail::f_vkCmdBeginRenderPass = reinterpret_cast<PFN_vkCmdBeginRenderPass>(dlsym(handle, "vkCmdBeginRenderPass"));
    detail::f_vkCmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRendering>(dlsym(handle, "vkCmdBeginRendering"));
    detail::f_vkCmdBeginRenderingKHR = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(dlsym(handle, "vkCmdBeginRenderingKHR"));
    detail::f_vkCmdBindDescriptorSets = reinterpret_cast<PFN_vkCmdBindDescriptorSets>(dlsym(handle, "vkCmdBindDescriptorSets"));
    detail::f_vkCmdBindIndexBuffer = reinterpret_cast<PFN_vkCmdBindIndexBuffer>(dlsym(handle, "vkCmdBindIndexBuffer"));
    detail::f_vkCmdBindPipeline = reinterpret_cast<PFN_vkCmdBindPipeline>(dlsym(handle, "vkCmdBindPipeline"));
    detail::f_vkCmdBindVertexBuffers = reinterpret_cast<PFN_vkCmdBindVertexBuffers>(dlsym(handle, "vkCmdBindVertexBuffers"));
    detail::f_vkCmdBlitImage = reinterpret_cast<PFN_vkCmdBlitImage>(dlsym(handle, "vkCmdBlitImage"));
    detail::f_vkCmdClearAttachments = reinterpret_cast<PFN_vkCmdClearAttachments>(dlsym(handle, "vkCmdClearAttachments"));
    detail::f_vkCmdClearColorImage = reinterpret_cast<PFN_vkCmdClearColorImage>(dlsym(handle, "vkCmdClearColorImage"));
    detail::f_vkCmdClearDepthStencilImage = reinterpret_cast<PFN_vkCmdClearDepthStencilImage>(dlsym(handle, "vkCmdClearDepthStencilImage"));
    detail::f_vkCmdCopyBufferToImage = reinterpret_cast<PFN_vkCmdCopyBufferToImage>(dlsym(handle, "vkCmdCopyBufferToImage"));
    detail::f_vkCmdCopyImageToBuffer = reinterpret_cast<PFN_vkCmdCopyImageToBuffer>(dlsym(handle, "vkCmdCopyImageToBuffer"));
    detail::f_vkCmdDraw = reinterpret_cast<PFN_vkCmdDraw>(dlsym(handle, "vkCmdDraw"));
    detail::f_vkCmdDrawIndexed = reinterpret_cast<PFN_vkCmdDrawIndexed>(dlsym(handle, "vkCmdDrawIndexed"));
    detail::f_vkCmdEndRenderPass = reinterpret_cast<PFN_vkCmdEndRenderPass>(dlsym(handle, "vkCmdEndRenderPass"));
    detail::f_vkCmdEndRendering = reinterpret_cast<PFN_vkCmdEndRendering>(dlsym(handle, "vkCmdEndRendering"));
    detail::f_vkCmdEndRenderingKHR = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(dlsym(handle, "vkCmdEndRenderingKHR"));
    detail::f_vkCmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(dlsym(handle, "vkCmdPipelineBarrier"));
    detail::f_vkCmdPushConstants = reinterpret_cast<PFN_vkCmdPushConstants>(dlsym(handle, "vkCmdPushConstants"));
    detail::f_vkCmdPushDescriptorSetKHR = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(dlsym(handle, "vkCmdPushDescriptorSetKHR"));
    detail::f_vkCmdSetBlendConstants = reinterpret_cast<PFN_vkCmdSetBlendConstants>(dlsym(handle, "vkCmdSetBlendConstants"));
    detail::f_vkCmdSetCullMode = reinterpret_cast<PFN_vkCmdSetCullMode>(dlsym(handle, "vkCmdSetCullMode"));
    detail::f_vkCmdSetCullModeEXT = reinterpret_cast<PFN_vkCmdSetCullModeEXT>(dlsym(handle, "vkCmdSetCullModeEXT"));
    detail::f_vkCmdSetDepthBias = reinterpret_cast<PFN_vkCmdSetDepthBias>(dlsym(handle, "vkCmdSetDepthBias"));
    detail::f_vkCmdSetDepthCompareOp = reinterpret_cast<PFN_vkCmdSetDepthCompareOp>(dlsym(handle, "vkCmdSetDepthCompareOp"));
    detail::f_vkCmdSetDepthCompareOpEXT = reinterpret_cast<PFN_vkCmdSetDepthCompareOpEXT>(dlsym(handle, "vkCmdSetDepthCompareOpEXT"));
    detail::f_vkCmdSetDepthTestEnable = reinterpret_cast<PFN_vkCmdSetDepthTestEnable>(dlsym(handle, "vkCmdSetDepthTestEnable"));
    detail::f_vkCmdSetDepthTestEnableEXT = reinterpret_cast<PFN_vkCmdSetDepthTestEnableEXT>(dlsym(handle, "vkCmdSetDepthTestEnableEXT"));
    detail::f_vkCmdSetDepthWriteEnable = reinterpret_cast<PFN_vkCmdSetDepthWriteEnable>(dlsym(handle, "vkCmdSetDepthWriteEnable"));
    detail::f_vkCmdSetDepthWriteEnableEXT = reinterpret_cast<PFN_vkCmdSetDepthWriteEnableEXT>(dlsym(handle, "vkCmdSetDepthWriteEnableEXT"));
    detail::f_vkCmdSetFrontFace = reinterpret_cast<PFN_vkCmdSetFrontFace>(dlsym(handle, "vkCmdSetFrontFace"));
    detail::f_vkCmdSetFrontFaceEXT = reinterpret_cast<PFN_vkCmdSetFrontFaceEXT>(dlsym(handle, "vkCmdSetFrontFaceEXT"));
    detail::f_vkCmdSetPrimitiveTopology = reinterpret_cast<PFN_vkCmdSetPrimitiveTopology>(dlsym(handle, "vkCmdSetPrimitiveTopology"));
    detail::f_vkCmdSetPrimitiveTopologyEXT = reinterpret_cast<PFN_vkCmdSetPrimitiveTopologyEXT>(dlsym(handle, "vkCmdSetPrimitiveTopologyEXT"));
    detail::f_vkCmdSetScissor = reinterpret_cast<PFN_vkCmdSetScissor>(dlsym(handle, "vkCmdSetScissor"));
    detail::f_vkCmdSetStencilCompareMask = reinterpret_cast<PFN_vkCmdSetStencilCompareMask>(dlsym(handle, "vkCmdSetStencilCompareMask"));
    detail::f_vkCmdSetStencilOp = reinterpret_cast<PFN_vkCmdSetStencilOp>(dlsym(handle, "vkCmdSetStencilOp"));
    detail::f_vkCmdSetStencilOpEXT = reinterpret_cast<PFN_vkCmdSetStencilOpEXT>(dlsym(handle, "vkCmdSetStencilOpEXT"));
    detail::f_vkCmdSetStencilReference = reinterpret_cast<PFN_vkCmdSetStencilReference>(dlsym(handle, "vkCmdSetStencilReference"));
    detail::f_vkCmdSetStencilTestEnable = reinterpret_cast<PFN_vkCmdSetStencilTestEnable>(dlsym(handle, "vkCmdSetStencilTestEnable"));
    detail::f_vkCmdSetStencilTestEnableEXT = reinterpret_cast<PFN_vkCmdSetStencilTestEnableEXT>(dlsym(handle, "vkCmdSetStencilTestEnableEXT"));
    detail::f_vkCmdSetStencilWriteMask = reinterpret_cast<PFN_vkCmdSetStencilWriteMask>(dlsym(handle, "vkCmdSetStencilWriteMask"));
    detail::f_vkCmdSetViewport = reinterpret_cast<PFN_vkCmdSetViewport>(dlsym(handle, "vkCmdSetViewport"));
#ifdef VK_USE_PLATFORM_ANDROID_KHR
    detail::f_vkCreateAndroidSurfaceKHR = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(dlsym(handle, "vkCreateAndroidSurfaceKHR"));
#endif
    detail::f_vkCreateBuffer = reinterpret_cast<PFN_vkCreateBuffer>(dlsym(handle, "vkCreateBuffer"));
    detail::f_vkCreateCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(dlsym(handle, "vkCreateCommandPool"));
    detail::f_vkCreateDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(dlsym(handle, "vkCreateDebugUtilsMessengerEXT"));
    detail::f_vkCreateDescriptorPool = reinterpret_cast<PFN_vkCreateDescriptorPool>(dlsym(handle, "vkCreateDescriptorPool"));
    detail::f_vkCreateDescriptorSetLayout = reinterpret_cast<PFN_vkCreateDescriptorSetLayout>(dlsym(handle, "vkCreateDescriptorSetLayout"));
    detail::f_vkCreateDevice = reinterpret_cast<PFN_vkCreateDevice>(dlsym(handle, "vkCreateDevice"));
    detail::f_vkCreateFence = reinterpret_cast<PFN_vkCreateFence>(dlsym(handle, "vkCreateFence"));
    detail::f_vkCreateFramebuffer = reinterpret_cast<PFN_vkCreateFramebuffer>(dlsym(handle, "vkCreateFramebuffer"));
    detail::f_vkCreateGraphicsPipelines = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(dlsym(handle, "vkCreateGraphicsPipelines"));
    detail::f_vkCreateImage = reinterpret_cast<PFN_vkCreateImage>(dlsym(handle, "vkCreateImage"));
    detail::f_vkCreateImageView = reinterpret_cast<PFN_vkCreateImageView>(dlsym(handle, "vkCreateImageView"));
    detail::f_vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(dlsym(handle, "vkCreateInstance"));
    detail::f_vkCreatePipelineCache = reinterpret_cast<PFN_vkCreatePipelineCache>(dlsym(handle, "vkCreatePipelineCache"));
    detail::f_vkCreatePipelineLayout = reinterpret_cast<PFN_vkCreatePipelineLayout>(dlsym(handle, "vkCreatePipelineLayout"));
    detail::f_vkCreateRenderPass = reinterpret_cast<PFN_vkCreateRenderPass>(dlsym(handle, "vkCreateRenderPass"));
    detail::f_vkCreateSampler = reinterpret_cast<PFN_vkCreateSampler>(dlsym(handle, "vkCreateSampler"));
    detail::f_vkCreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(dlsym(handle, "vkCreateSemaphore"));
    detail::f_vkCreateShaderModule = reinterpret_cast<PFN_vkCreateShaderModule>(dlsym(handle, "vkCreateShaderModule"));
    detail::f_vkCreateSwapchainKHR = reinterpret_cast<PFN_vkCreateSwapchainKHR>(dlsym(handle, "vkCreateSwapchainKHR"));
    detail::f_vkDestroyBuffer = reinterpret_cast<PFN_vkDestroyBuffer>(dlsym(handle, "vkDestroyBuffer"));
    detail::f_vkDestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(dlsym(handle, "vkDestroyCommandPool"));
    detail::f_vkDestroyDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(dlsym(handle, "vkDestroyDebugUtilsMessengerEXT"));
    detail::f_vkDestroyDescriptorPool = reinterpret_cast<PFN_vkDestroyDescriptorPool>(dlsym(handle, "vkDestroyDescriptorPool"));
    detail::f_vkDestroyDescriptorSetLayout = reinterpret_cast<PFN_vkDestroyDescriptorSetLayout>(dlsym(handle, "vkDestroyDescriptorSetLayout"));
    detail::f_vkDestroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(dlsym(handle, "vkDestroyDevice"));
    detail::f_vkDestroyFence = reinterpret_cast<PFN_vkDestroyFence>(dlsym(handle, "vkDestroyFence"));
    detail::f_vkDestroyFramebuffer = reinterpret_cast<PFN_vkDestroyFramebuffer>(dlsym(handle, "vkDestroyFramebuffer"));
    detail::f_vkDestroyImage = reinterpret_cast<PFN_vkDestroyImage>(dlsym(handle, "vkDestroyImage"));
    detail::f_vkDestroyImageView = reinterpret_cast<PFN_vkDestroyImageView>(dlsym(handle, "vkDestroyImageView"));
    detail::f_vkDestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(dlsym(handle, "vkDestroyInstance"));
    detail::f_vkDestroyPipeline = reinterpret_cast<PFN_vkDestroyPipeline>(dlsym(handle, "vkDestroyPipeline"));
    detail::f_vkDestroyPipelineCache = reinterpret_cast<PFN_vkDestroyPipelineCache>(dlsym(handle, "vkDestroyPipelineCache"));
    detail::f_vkDestroyPipelineLayout = reinterpret_cast<PFN_vkDestroyPipelineLayout>(dlsym(handle, "vkDestroyPipelineLayout"));
    detail::f_vkDestroyRenderPass = reinterpret_cast<PFN_vkDestroyRenderPass>(dlsym(handle, "vkDestroyRenderPass"));
    detail::f_vkDestroySampler = reinterpret_cast<PFN_vkDestroySampler>(dlsym(handle, "vkDestroySampler"));
    detail::f_vkDestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(dlsym(handle, "vkDestroySemaphore"));
    detail::f_vkDestroyShaderModule = reinterpret_cast<PFN_vkDestroyShaderModule>(dlsym(handle, "vkDestroyShaderModule"));
    detail::f_vkDestroySurfaceKHR = reinterpret_cast<PFN_vkDestroySurfaceKHR>(dlsym(handle, "vkDestroySurfaceKHR"));
    detail::f_vkDestroySwapchainKHR = reinterpret_cast<PFN_vkDestroySwapchainKHR>(dlsym(handle, "vkDestroySwapchainKHR"));
    detail::f_vkDeviceWaitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(dlsym(handle, "vkDeviceWaitIdle"));
    detail::f_vkEndCommandBuffer = reinterpret_cast<PFN_vkEndCommandBuffer>(dlsym(handle, "vkEndCommandBuffer"));
    detail::f_vkEnumerateDeviceExtensionProperties = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(dlsym(handle, "vkEnumerateDeviceExtensionProperties"));
    detail::f_vkEnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(dlsym(handle, "vkEnumerateInstanceExtensionProperties"));
    detail::f_vkEnumerateInstanceLayerProperties = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(dlsym(handle, "vkEnumerateInstanceLayerProperties"));
    detail::f_vkEnumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(dlsym(handle, "vkEnumerateInstanceVersion"));
    detail::f_vkEnumeratePhysicalDevices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(dlsym(handle, "vkEnumeratePhysicalDevices"));
    detail::f_vkFreeCommandBuffers = reinterpret_cast<PFN_vkFreeCommandBuffers>(dlsym(handle, "vkFreeCommandBuffers"));
    detail::f_vkFreeMemory = reinterpret_cast<PFN_vkFreeMemory>(dlsym(handle, "vkFreeMemory"));
    detail::f_vkGetBufferMemoryRequirements = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(dlsym(handle, "vkGetBufferMemoryRequirements"));
    detail::f_vkGetDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(handle, "vkGetDeviceProcAddr"));
    detail::f_vkGetDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(dlsym(handle, "vkGetDeviceQueue"));
    detail::f_vkGetImageMemoryRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(dlsym(handle, "vkGetImageMemoryRequirements"));
    detail::f_vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle, "vkGetInstanceProcAddr"));
    detail::f_vkGetPhysicalDeviceFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(dlsym(handle, "vkGetPhysicalDeviceFeatures"));
    detail::f_vkGetPhysicalDeviceFormatProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(dlsym(handle, "vkGetPhysicalDeviceFormatProperties"));
    detail::f_vkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(dlsym(handle, "vkGetPhysicalDeviceMemoryProperties"));
    detail::f_vkGetPhysicalDeviceProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(dlsym(handle, "vkGetPhysicalDeviceProperties"));
    detail::f_vkGetPhysicalDeviceProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(dlsym(handle, "vkGetPhysicalDeviceProperties2"));
    detail::f_vkGetPhysicalDeviceFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(dlsym(handle, "vkGetPhysicalDeviceFeatures2"));
    detail::f_vkGetPhysicalDeviceQueueFamilyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(dlsym(handle, "vkGetPhysicalDeviceQueueFamilyProperties"));
    detail::f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(dlsym(handle, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
    detail::f_vkGetPhysicalDeviceSurfaceFormatsKHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(dlsym(handle, "vkGetPhysicalDeviceSurfaceFormatsKHR"));
    detail::f_vkGetPhysicalDeviceSurfaceSupportKHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(dlsym(handle, "vkGetPhysicalDeviceSurfaceSupportKHR"));
    detail::f_vkGetPipelineCacheData = reinterpret_cast<PFN_vkGetPipelineCacheData>(dlsym(handle, "vkGetPipelineCacheData"));
    detail::f_vkGetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(dlsym(handle, "vkGetSwapchainImagesKHR"));
    detail::f_vkMapMemory = reinterpret_cast<PFN_vkMapMemory>(dlsym(handle, "vkMapMemory"));
    detail::f_vkQueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(dlsym(handle, "vkQueuePresentKHR"));
    detail::f_vkQueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(dlsym(handle, "vkQueueSubmit"));
    detail::f_vkQueueWaitIdle = reinterpret_cast<PFN_vkQueueWaitIdle>(dlsym(handle, "vkQueueWaitIdle"));
    detail::f_vkResetCommandPool = reinterpret_cast<PFN_vkResetCommandPool>(dlsym(handle, "vkResetCommandPool"));
    detail::f_vkResetDescriptorPool = reinterpret_cast<PFN_vkResetDescriptorPool>(dlsym(handle, "vkResetDescriptorPool"));
    detail::f_vkResetFences = reinterpret_cast<PFN_vkResetFences>(dlsym(handle, "vkResetFences"));
    detail::f_vkUnmapMemory = reinterpret_cast<PFN_vkUnmapMemory>(dlsym(handle, "vkUnmapMemory"));
    detail::f_vkUpdateDescriptorSets = reinterpret_cast<PFN_vkUpdateDescriptorSets>(dlsym(handle, "vkUpdateDescriptorSets"));
    detail::f_vkWaitForFences = reinterpret_cast<PFN_vkWaitForFences>(dlsym(handle, "vkWaitForFences"));
    {
        auto g = detail::f_vkGetInstanceProcAddr;
        if (g) {
            if (!detail::f_vkAcquireNextImageKHR) detail::f_vkAcquireNextImageKHR = reinterpret_cast<PFN_vkAcquireNextImageKHR>(g(nullptr, "vkAcquireNextImageKHR"));
            if (!detail::f_vkAllocateCommandBuffers) detail::f_vkAllocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(g(nullptr, "vkAllocateCommandBuffers"));
            if (!detail::f_vkAllocateDescriptorSets) detail::f_vkAllocateDescriptorSets = reinterpret_cast<PFN_vkAllocateDescriptorSets>(g(nullptr, "vkAllocateDescriptorSets"));
            if (!detail::f_vkAllocateMemory) detail::f_vkAllocateMemory = reinterpret_cast<PFN_vkAllocateMemory>(g(nullptr, "vkAllocateMemory"));
            if (!detail::f_vkBeginCommandBuffer) detail::f_vkBeginCommandBuffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(g(nullptr, "vkBeginCommandBuffer"));
            if (!detail::f_vkBindBufferMemory) detail::f_vkBindBufferMemory = reinterpret_cast<PFN_vkBindBufferMemory>(g(nullptr, "vkBindBufferMemory"));
            if (!detail::f_vkBindImageMemory) detail::f_vkBindImageMemory = reinterpret_cast<PFN_vkBindImageMemory>(g(nullptr, "vkBindImageMemory"));
            if (!detail::f_vkCmdBeginRenderPass) detail::f_vkCmdBeginRenderPass = reinterpret_cast<PFN_vkCmdBeginRenderPass>(g(nullptr, "vkCmdBeginRenderPass"));
            if (!detail::f_vkCmdBeginRendering) detail::f_vkCmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRendering>(g(nullptr, "vkCmdBeginRendering"));
            if (!detail::f_vkCmdBeginRenderingKHR) detail::f_vkCmdBeginRenderingKHR = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(g(nullptr, "vkCmdBeginRenderingKHR"));
            if (!detail::f_vkCmdBindDescriptorSets) detail::f_vkCmdBindDescriptorSets = reinterpret_cast<PFN_vkCmdBindDescriptorSets>(g(nullptr, "vkCmdBindDescriptorSets"));
            if (!detail::f_vkCmdBindIndexBuffer) detail::f_vkCmdBindIndexBuffer = reinterpret_cast<PFN_vkCmdBindIndexBuffer>(g(nullptr, "vkCmdBindIndexBuffer"));
            if (!detail::f_vkCmdBindPipeline) detail::f_vkCmdBindPipeline = reinterpret_cast<PFN_vkCmdBindPipeline>(g(nullptr, "vkCmdBindPipeline"));
            if (!detail::f_vkCmdBindVertexBuffers) detail::f_vkCmdBindVertexBuffers = reinterpret_cast<PFN_vkCmdBindVertexBuffers>(g(nullptr, "vkCmdBindVertexBuffers"));
            if (!detail::f_vkCmdBlitImage) detail::f_vkCmdBlitImage = reinterpret_cast<PFN_vkCmdBlitImage>(g(nullptr, "vkCmdBlitImage"));
            if (!detail::f_vkCmdClearAttachments) detail::f_vkCmdClearAttachments = reinterpret_cast<PFN_vkCmdClearAttachments>(g(nullptr, "vkCmdClearAttachments"));
            if (!detail::f_vkCmdClearColorImage) detail::f_vkCmdClearColorImage = reinterpret_cast<PFN_vkCmdClearColorImage>(g(nullptr, "vkCmdClearColorImage"));
            if (!detail::f_vkCmdClearDepthStencilImage) detail::f_vkCmdClearDepthStencilImage = reinterpret_cast<PFN_vkCmdClearDepthStencilImage>(g(nullptr, "vkCmdClearDepthStencilImage"));
            if (!detail::f_vkCmdCopyBufferToImage) detail::f_vkCmdCopyBufferToImage = reinterpret_cast<PFN_vkCmdCopyBufferToImage>(g(nullptr, "vkCmdCopyBufferToImage"));
            if (!detail::f_vkCmdCopyImageToBuffer) detail::f_vkCmdCopyImageToBuffer = reinterpret_cast<PFN_vkCmdCopyImageToBuffer>(g(nullptr, "vkCmdCopyImageToBuffer"));
            if (!detail::f_vkCmdDraw) detail::f_vkCmdDraw = reinterpret_cast<PFN_vkCmdDraw>(g(nullptr, "vkCmdDraw"));
            if (!detail::f_vkCmdDrawIndexed) detail::f_vkCmdDrawIndexed = reinterpret_cast<PFN_vkCmdDrawIndexed>(g(nullptr, "vkCmdDrawIndexed"));
            if (!detail::f_vkCmdEndRenderPass) detail::f_vkCmdEndRenderPass = reinterpret_cast<PFN_vkCmdEndRenderPass>(g(nullptr, "vkCmdEndRenderPass"));
            if (!detail::f_vkCmdEndRendering) detail::f_vkCmdEndRendering = reinterpret_cast<PFN_vkCmdEndRendering>(g(nullptr, "vkCmdEndRendering"));
            if (!detail::f_vkCmdEndRenderingKHR) detail::f_vkCmdEndRenderingKHR = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(g(nullptr, "vkCmdEndRenderingKHR"));
            if (!detail::f_vkCmdPipelineBarrier) detail::f_vkCmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(g(nullptr, "vkCmdPipelineBarrier"));
            if (!detail::f_vkCmdPushConstants) detail::f_vkCmdPushConstants = reinterpret_cast<PFN_vkCmdPushConstants>(g(nullptr, "vkCmdPushConstants"));
            if (!detail::f_vkCmdPushDescriptorSetKHR) detail::f_vkCmdPushDescriptorSetKHR = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(g(nullptr, "vkCmdPushDescriptorSetKHR"));
            if (!detail::f_vkCmdSetBlendConstants) detail::f_vkCmdSetBlendConstants = reinterpret_cast<PFN_vkCmdSetBlendConstants>(g(nullptr, "vkCmdSetBlendConstants"));
            if (!detail::f_vkCmdSetCullMode) detail::f_vkCmdSetCullMode = reinterpret_cast<PFN_vkCmdSetCullMode>(g(nullptr, "vkCmdSetCullMode"));
            if (!detail::f_vkCmdSetCullModeEXT) detail::f_vkCmdSetCullModeEXT = reinterpret_cast<PFN_vkCmdSetCullModeEXT>(g(nullptr, "vkCmdSetCullModeEXT"));
            if (!detail::f_vkCmdSetDepthBias) detail::f_vkCmdSetDepthBias = reinterpret_cast<PFN_vkCmdSetDepthBias>(g(nullptr, "vkCmdSetDepthBias"));
            if (!detail::f_vkCmdSetDepthCompareOp) detail::f_vkCmdSetDepthCompareOp = reinterpret_cast<PFN_vkCmdSetDepthCompareOp>(g(nullptr, "vkCmdSetDepthCompareOp"));
            if (!detail::f_vkCmdSetDepthCompareOpEXT) detail::f_vkCmdSetDepthCompareOpEXT = reinterpret_cast<PFN_vkCmdSetDepthCompareOpEXT>(g(nullptr, "vkCmdSetDepthCompareOpEXT"));
            if (!detail::f_vkCmdSetDepthTestEnable) detail::f_vkCmdSetDepthTestEnable = reinterpret_cast<PFN_vkCmdSetDepthTestEnable>(g(nullptr, "vkCmdSetDepthTestEnable"));
            if (!detail::f_vkCmdSetDepthTestEnableEXT) detail::f_vkCmdSetDepthTestEnableEXT = reinterpret_cast<PFN_vkCmdSetDepthTestEnableEXT>(g(nullptr, "vkCmdSetDepthTestEnableEXT"));
            if (!detail::f_vkCmdSetDepthWriteEnable) detail::f_vkCmdSetDepthWriteEnable = reinterpret_cast<PFN_vkCmdSetDepthWriteEnable>(g(nullptr, "vkCmdSetDepthWriteEnable"));
            if (!detail::f_vkCmdSetDepthWriteEnableEXT) detail::f_vkCmdSetDepthWriteEnableEXT = reinterpret_cast<PFN_vkCmdSetDepthWriteEnableEXT>(g(nullptr, "vkCmdSetDepthWriteEnableEXT"));
            if (!detail::f_vkCmdSetFrontFace) detail::f_vkCmdSetFrontFace = reinterpret_cast<PFN_vkCmdSetFrontFace>(g(nullptr, "vkCmdSetFrontFace"));
            if (!detail::f_vkCmdSetFrontFaceEXT) detail::f_vkCmdSetFrontFaceEXT = reinterpret_cast<PFN_vkCmdSetFrontFaceEXT>(g(nullptr, "vkCmdSetFrontFaceEXT"));
            if (!detail::f_vkCmdSetPrimitiveTopology) detail::f_vkCmdSetPrimitiveTopology = reinterpret_cast<PFN_vkCmdSetPrimitiveTopology>(g(nullptr, "vkCmdSetPrimitiveTopology"));
            if (!detail::f_vkCmdSetPrimitiveTopologyEXT) detail::f_vkCmdSetPrimitiveTopologyEXT = reinterpret_cast<PFN_vkCmdSetPrimitiveTopologyEXT>(g(nullptr, "vkCmdSetPrimitiveTopologyEXT"));
            if (!detail::f_vkCmdSetScissor) detail::f_vkCmdSetScissor = reinterpret_cast<PFN_vkCmdSetScissor>(g(nullptr, "vkCmdSetScissor"));
            if (!detail::f_vkCmdSetStencilCompareMask) detail::f_vkCmdSetStencilCompareMask = reinterpret_cast<PFN_vkCmdSetStencilCompareMask>(g(nullptr, "vkCmdSetStencilCompareMask"));
            if (!detail::f_vkCmdSetStencilOp) detail::f_vkCmdSetStencilOp = reinterpret_cast<PFN_vkCmdSetStencilOp>(g(nullptr, "vkCmdSetStencilOp"));
            if (!detail::f_vkCmdSetStencilOpEXT) detail::f_vkCmdSetStencilOpEXT = reinterpret_cast<PFN_vkCmdSetStencilOpEXT>(g(nullptr, "vkCmdSetStencilOpEXT"));
            if (!detail::f_vkCmdSetStencilReference) detail::f_vkCmdSetStencilReference = reinterpret_cast<PFN_vkCmdSetStencilReference>(g(nullptr, "vkCmdSetStencilReference"));
            if (!detail::f_vkCmdSetStencilTestEnable) detail::f_vkCmdSetStencilTestEnable = reinterpret_cast<PFN_vkCmdSetStencilTestEnable>(g(nullptr, "vkCmdSetStencilTestEnable"));
            if (!detail::f_vkCmdSetStencilTestEnableEXT) detail::f_vkCmdSetStencilTestEnableEXT = reinterpret_cast<PFN_vkCmdSetStencilTestEnableEXT>(g(nullptr, "vkCmdSetStencilTestEnableEXT"));
            if (!detail::f_vkCmdSetStencilWriteMask) detail::f_vkCmdSetStencilWriteMask = reinterpret_cast<PFN_vkCmdSetStencilWriteMask>(g(nullptr, "vkCmdSetStencilWriteMask"));
            if (!detail::f_vkCmdSetViewport) detail::f_vkCmdSetViewport = reinterpret_cast<PFN_vkCmdSetViewport>(g(nullptr, "vkCmdSetViewport"));
#ifdef VK_USE_PLATFORM_ANDROID_KHR
            if (!detail::f_vkCreateAndroidSurfaceKHR) detail::f_vkCreateAndroidSurfaceKHR = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(g(nullptr, "vkCreateAndroidSurfaceKHR"));
#endif
            if (!detail::f_vkCreateBuffer) detail::f_vkCreateBuffer = reinterpret_cast<PFN_vkCreateBuffer>(g(nullptr, "vkCreateBuffer"));
            if (!detail::f_vkCreateCommandPool) detail::f_vkCreateCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(g(nullptr, "vkCreateCommandPool"));
            if (!detail::f_vkCreateDebugUtilsMessengerEXT) detail::f_vkCreateDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(g(nullptr, "vkCreateDebugUtilsMessengerEXT"));
            if (!detail::f_vkCreateDescriptorPool) detail::f_vkCreateDescriptorPool = reinterpret_cast<PFN_vkCreateDescriptorPool>(g(nullptr, "vkCreateDescriptorPool"));
            if (!detail::f_vkCreateDescriptorSetLayout) detail::f_vkCreateDescriptorSetLayout = reinterpret_cast<PFN_vkCreateDescriptorSetLayout>(g(nullptr, "vkCreateDescriptorSetLayout"));
            if (!detail::f_vkCreateDevice) detail::f_vkCreateDevice = reinterpret_cast<PFN_vkCreateDevice>(g(nullptr, "vkCreateDevice"));
            if (!detail::f_vkCreateFence) detail::f_vkCreateFence = reinterpret_cast<PFN_vkCreateFence>(g(nullptr, "vkCreateFence"));
            if (!detail::f_vkCreateFramebuffer) detail::f_vkCreateFramebuffer = reinterpret_cast<PFN_vkCreateFramebuffer>(g(nullptr, "vkCreateFramebuffer"));
            if (!detail::f_vkCreateGraphicsPipelines) detail::f_vkCreateGraphicsPipelines = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(g(nullptr, "vkCreateGraphicsPipelines"));
            if (!detail::f_vkCreateImage) detail::f_vkCreateImage = reinterpret_cast<PFN_vkCreateImage>(g(nullptr, "vkCreateImage"));
            if (!detail::f_vkCreateImageView) detail::f_vkCreateImageView = reinterpret_cast<PFN_vkCreateImageView>(g(nullptr, "vkCreateImageView"));
            if (!detail::f_vkCreateInstance) detail::f_vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(g(nullptr, "vkCreateInstance"));
            if (!detail::f_vkCreatePipelineCache) detail::f_vkCreatePipelineCache = reinterpret_cast<PFN_vkCreatePipelineCache>(g(nullptr, "vkCreatePipelineCache"));
            if (!detail::f_vkCreatePipelineLayout) detail::f_vkCreatePipelineLayout = reinterpret_cast<PFN_vkCreatePipelineLayout>(g(nullptr, "vkCreatePipelineLayout"));
            if (!detail::f_vkCreateRenderPass) detail::f_vkCreateRenderPass = reinterpret_cast<PFN_vkCreateRenderPass>(g(nullptr, "vkCreateRenderPass"));
            if (!detail::f_vkCreateSampler) detail::f_vkCreateSampler = reinterpret_cast<PFN_vkCreateSampler>(g(nullptr, "vkCreateSampler"));
            if (!detail::f_vkCreateSemaphore) detail::f_vkCreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(g(nullptr, "vkCreateSemaphore"));
            if (!detail::f_vkCreateShaderModule) detail::f_vkCreateShaderModule = reinterpret_cast<PFN_vkCreateShaderModule>(g(nullptr, "vkCreateShaderModule"));
            if (!detail::f_vkCreateSwapchainKHR) detail::f_vkCreateSwapchainKHR = reinterpret_cast<PFN_vkCreateSwapchainKHR>(g(nullptr, "vkCreateSwapchainKHR"));
            if (!detail::f_vkDestroyBuffer) detail::f_vkDestroyBuffer = reinterpret_cast<PFN_vkDestroyBuffer>(g(nullptr, "vkDestroyBuffer"));
            if (!detail::f_vkDestroyCommandPool) detail::f_vkDestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(g(nullptr, "vkDestroyCommandPool"));
            if (!detail::f_vkDestroyDebugUtilsMessengerEXT) detail::f_vkDestroyDebugUtilsMessengerEXT = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(g(nullptr, "vkDestroyDebugUtilsMessengerEXT"));
            if (!detail::f_vkDestroyDescriptorPool) detail::f_vkDestroyDescriptorPool = reinterpret_cast<PFN_vkDestroyDescriptorPool>(g(nullptr, "vkDestroyDescriptorPool"));
            if (!detail::f_vkDestroyDescriptorSetLayout) detail::f_vkDestroyDescriptorSetLayout = reinterpret_cast<PFN_vkDestroyDescriptorSetLayout>(g(nullptr, "vkDestroyDescriptorSetLayout"));
            if (!detail::f_vkDestroyDevice) detail::f_vkDestroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(g(nullptr, "vkDestroyDevice"));
            if (!detail::f_vkDestroyFence) detail::f_vkDestroyFence = reinterpret_cast<PFN_vkDestroyFence>(g(nullptr, "vkDestroyFence"));
            if (!detail::f_vkDestroyFramebuffer) detail::f_vkDestroyFramebuffer = reinterpret_cast<PFN_vkDestroyFramebuffer>(g(nullptr, "vkDestroyFramebuffer"));
            if (!detail::f_vkDestroyImage) detail::f_vkDestroyImage = reinterpret_cast<PFN_vkDestroyImage>(g(nullptr, "vkDestroyImage"));
            if (!detail::f_vkDestroyImageView) detail::f_vkDestroyImageView = reinterpret_cast<PFN_vkDestroyImageView>(g(nullptr, "vkDestroyImageView"));
            if (!detail::f_vkDestroyInstance) detail::f_vkDestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(g(nullptr, "vkDestroyInstance"));
            if (!detail::f_vkDestroyPipeline) detail::f_vkDestroyPipeline = reinterpret_cast<PFN_vkDestroyPipeline>(g(nullptr, "vkDestroyPipeline"));
            if (!detail::f_vkDestroyPipelineCache) detail::f_vkDestroyPipelineCache = reinterpret_cast<PFN_vkDestroyPipelineCache>(g(nullptr, "vkDestroyPipelineCache"));
            if (!detail::f_vkDestroyPipelineLayout) detail::f_vkDestroyPipelineLayout = reinterpret_cast<PFN_vkDestroyPipelineLayout>(g(nullptr, "vkDestroyPipelineLayout"));
            if (!detail::f_vkDestroyRenderPass) detail::f_vkDestroyRenderPass = reinterpret_cast<PFN_vkDestroyRenderPass>(g(nullptr, "vkDestroyRenderPass"));
            if (!detail::f_vkDestroySampler) detail::f_vkDestroySampler = reinterpret_cast<PFN_vkDestroySampler>(g(nullptr, "vkDestroySampler"));
            if (!detail::f_vkDestroySemaphore) detail::f_vkDestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(g(nullptr, "vkDestroySemaphore"));
            if (!detail::f_vkDestroyShaderModule) detail::f_vkDestroyShaderModule = reinterpret_cast<PFN_vkDestroyShaderModule>(g(nullptr, "vkDestroyShaderModule"));
            if (!detail::f_vkDestroySurfaceKHR) detail::f_vkDestroySurfaceKHR = reinterpret_cast<PFN_vkDestroySurfaceKHR>(g(nullptr, "vkDestroySurfaceKHR"));
            if (!detail::f_vkDestroySwapchainKHR) detail::f_vkDestroySwapchainKHR = reinterpret_cast<PFN_vkDestroySwapchainKHR>(g(nullptr, "vkDestroySwapchainKHR"));
            if (!detail::f_vkDeviceWaitIdle) detail::f_vkDeviceWaitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(g(nullptr, "vkDeviceWaitIdle"));
            if (!detail::f_vkEndCommandBuffer) detail::f_vkEndCommandBuffer = reinterpret_cast<PFN_vkEndCommandBuffer>(g(nullptr, "vkEndCommandBuffer"));
            if (!detail::f_vkEnumerateDeviceExtensionProperties) detail::f_vkEnumerateDeviceExtensionProperties = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(g(nullptr, "vkEnumerateDeviceExtensionProperties"));
            if (!detail::f_vkEnumerateInstanceExtensionProperties) detail::f_vkEnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(g(nullptr, "vkEnumerateInstanceExtensionProperties"));
            if (!detail::f_vkEnumerateInstanceLayerProperties) detail::f_vkEnumerateInstanceLayerProperties = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(g(nullptr, "vkEnumerateInstanceLayerProperties"));
            if (!detail::f_vkEnumerateInstanceVersion) detail::f_vkEnumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(g(nullptr, "vkEnumerateInstanceVersion"));
            if (!detail::f_vkEnumeratePhysicalDevices) detail::f_vkEnumeratePhysicalDevices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(g(nullptr, "vkEnumeratePhysicalDevices"));
            if (!detail::f_vkFreeCommandBuffers) detail::f_vkFreeCommandBuffers = reinterpret_cast<PFN_vkFreeCommandBuffers>(g(nullptr, "vkFreeCommandBuffers"));
            if (!detail::f_vkFreeMemory) detail::f_vkFreeMemory = reinterpret_cast<PFN_vkFreeMemory>(g(nullptr, "vkFreeMemory"));
            if (!detail::f_vkGetBufferMemoryRequirements) detail::f_vkGetBufferMemoryRequirements = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(g(nullptr, "vkGetBufferMemoryRequirements"));
            if (!detail::f_vkGetDeviceQueue) detail::f_vkGetDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(g(nullptr, "vkGetDeviceQueue"));
            if (!detail::f_vkGetImageMemoryRequirements) detail::f_vkGetImageMemoryRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(g(nullptr, "vkGetImageMemoryRequirements"));
            if (!detail::f_vkGetPhysicalDeviceFeatures) detail::f_vkGetPhysicalDeviceFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(g(nullptr, "vkGetPhysicalDeviceFeatures"));
            if (!detail::f_vkGetPhysicalDeviceFormatProperties) detail::f_vkGetPhysicalDeviceFormatProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(g(nullptr, "vkGetPhysicalDeviceFormatProperties"));
            if (!detail::f_vkGetPhysicalDeviceMemoryProperties) detail::f_vkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(g(nullptr, "vkGetPhysicalDeviceMemoryProperties"));
            if (!detail::f_vkGetPhysicalDeviceProperties) detail::f_vkGetPhysicalDeviceProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(g(nullptr, "vkGetPhysicalDeviceProperties"));
            if (!detail::f_vkGetPhysicalDeviceProperties2) detail::f_vkGetPhysicalDeviceProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(g(nullptr, "vkGetPhysicalDeviceProperties2"));
            if (!detail::f_vkGetPhysicalDeviceFeatures2) detail::f_vkGetPhysicalDeviceFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(g(nullptr, "vkGetPhysicalDeviceFeatures2"));
            if (!detail::f_vkGetPhysicalDeviceQueueFamilyProperties) detail::f_vkGetPhysicalDeviceQueueFamilyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(g(nullptr, "vkGetPhysicalDeviceQueueFamilyProperties"));
            if (!detail::f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR) detail::f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(g(nullptr, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
            if (!detail::f_vkGetPhysicalDeviceSurfaceFormatsKHR) detail::f_vkGetPhysicalDeviceSurfaceFormatsKHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(g(nullptr, "vkGetPhysicalDeviceSurfaceFormatsKHR"));
            if (!detail::f_vkGetPhysicalDeviceSurfaceSupportKHR) detail::f_vkGetPhysicalDeviceSurfaceSupportKHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(g(nullptr, "vkGetPhysicalDeviceSurfaceSupportKHR"));
            if (!detail::f_vkGetPipelineCacheData) detail::f_vkGetPipelineCacheData = reinterpret_cast<PFN_vkGetPipelineCacheData>(g(nullptr, "vkGetPipelineCacheData"));
            if (!detail::f_vkGetSwapchainImagesKHR) detail::f_vkGetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(g(nullptr, "vkGetSwapchainImagesKHR"));
            if (!detail::f_vkMapMemory) detail::f_vkMapMemory = reinterpret_cast<PFN_vkMapMemory>(g(nullptr, "vkMapMemory"));
            if (!detail::f_vkQueuePresentKHR) detail::f_vkQueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(g(nullptr, "vkQueuePresentKHR"));
            if (!detail::f_vkQueueSubmit) detail::f_vkQueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(g(nullptr, "vkQueueSubmit"));
            if (!detail::f_vkQueueWaitIdle) detail::f_vkQueueWaitIdle = reinterpret_cast<PFN_vkQueueWaitIdle>(g(nullptr, "vkQueueWaitIdle"));
            if (!detail::f_vkResetCommandPool) detail::f_vkResetCommandPool = reinterpret_cast<PFN_vkResetCommandPool>(g(nullptr, "vkResetCommandPool"));
            if (!detail::f_vkResetDescriptorPool) detail::f_vkResetDescriptorPool = reinterpret_cast<PFN_vkResetDescriptorPool>(g(nullptr, "vkResetDescriptorPool"));
            if (!detail::f_vkResetFences) detail::f_vkResetFences = reinterpret_cast<PFN_vkResetFences>(g(nullptr, "vkResetFences"));
            if (!detail::f_vkUnmapMemory) detail::f_vkUnmapMemory = reinterpret_cast<PFN_vkUnmapMemory>(g(nullptr, "vkUnmapMemory"));
            if (!detail::f_vkUpdateDescriptorSets) detail::f_vkUpdateDescriptorSets = reinterpret_cast<PFN_vkUpdateDescriptorSets>(g(nullptr, "vkUpdateDescriptorSets"));
            if (!detail::f_vkWaitForFences) detail::f_vkWaitForFences = reinterpret_cast<PFN_vkWaitForFences>(g(nullptr, "vkWaitForFences"));
        }
    }
    if (!detail::f_vkGetInstanceProcAddr) {
        dlclose(handle);
        detail::g_status = "uninitialized: loader lacks vkGetInstanceProcAddr";
        detail::g_source = "uninitialized";
        return false;
    }
    detail::g_handle = handle;
    detail::g_inited = true;
    if (custom_ok) {
        detail::g_source = "custom";
        detail::g_status = std::string("custom ") + cfg.driver_dir + "/" + cfg.driver_name;
    } else {
        detail::g_source = "system";
        detail::g_status = std::string("system ") + cfg.system_lib;
        if (!why.empty()) detail::g_status += std::string(" (") + why + ")";
    }
    return true;
}

}  // namespace ma::gfx::vkloader

// Hidden-visibility definitions shadowing the NDK stub (no -lvulkan link).
extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t* pImageIndex) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkAcquireNextImageKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkAcquireNextImageKHR(device, swapchain, timeout, semaphore, fence, pImageIndex);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* pAllocateInfo, VkCommandBuffer* pCommandBuffers) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkAllocateCommandBuffers) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkAllocateCommandBuffers(device, pAllocateInfo, pCommandBuffers);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo* pAllocateInfo, VkDescriptorSet* pDescriptorSets) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkAllocateDescriptorSets) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkAllocateDescriptorSets(device, pAllocateInfo, pDescriptorSets);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* pAllocateInfo, const VkAllocationCallbacks* pAllocator, VkDeviceMemory* pMemory) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkAllocateMemory) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkAllocateMemory(device, pAllocateInfo, pAllocator, pMemory);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo* pBeginInfo) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkBeginCommandBuffer) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkBeginCommandBuffer(commandBuffer, pBeginInfo);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize memoryOffset) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkBindBufferMemory) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkBindBufferMemory(device, buffer, memory, memoryOffset);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkBindImageMemory) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkBindImageMemory(device, image, memory, memoryOffset);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, VkSubpassContents contents) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBeginRenderPass) ma::gfx::vkloader::detail::f_vkCmdBeginRenderPass(commandBuffer, pRenderPassBegin, contents);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBeginRendering) ma::gfx::vkloader::detail::f_vkCmdBeginRendering(commandBuffer, pRenderingInfo);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBeginRenderingKHR) ma::gfx::vkloader::detail::f_vkCmdBeginRenderingKHR(commandBuffer, pRenderingInfo);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t firstSet, uint32_t descriptorSetCount, const VkDescriptorSet* pDescriptorSets, uint32_t dynamicOffsetCount, const uint32_t* pDynamicOffsets) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBindDescriptorSets) ma::gfx::vkloader::detail::f_vkCmdBindDescriptorSets(commandBuffer, pipelineBindPoint, layout, firstSet, descriptorSetCount, pDescriptorSets, dynamicOffsetCount, pDynamicOffsets);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(VkCommandBuffer commandBuffer, VkBuffer buffer, VkDeviceSize offset, VkIndexType indexType) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBindIndexBuffer) ma::gfx::vkloader::detail::f_vkCmdBindIndexBuffer(commandBuffer, buffer, offset, indexType);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBindPipeline) ma::gfx::vkloader::detail::f_vkCmdBindPipeline(commandBuffer, pipelineBindPoint, pipeline);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer commandBuffer, uint32_t firstBinding, uint32_t bindingCount, const VkBuffer* pBuffers, const VkDeviceSize* pOffsets) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBindVertexBuffers) ma::gfx::vkloader::detail::f_vkCmdBindVertexBuffers(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageBlit* pRegions, VkFilter filter) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdBlitImage) ma::gfx::vkloader::detail::f_vkCmdBlitImage(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout, regionCount, pRegions, filter);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdClearAttachments(VkCommandBuffer commandBuffer, uint32_t attachmentCount, const VkClearAttachment* pAttachments, uint32_t rectCount, const VkClearRect* pRects) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdClearAttachments) ma::gfx::vkloader::detail::f_vkCmdClearAttachments(commandBuffer, attachmentCount, pAttachments, rectCount, pRects);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdClearColorImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout, const VkClearColorValue* pColor, uint32_t rangeCount, const VkImageSubresourceRange* pRanges) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdClearColorImage) ma::gfx::vkloader::detail::f_vkCmdClearColorImage(commandBuffer, image, imageLayout, pColor, rangeCount, pRanges);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdClearDepthStencilImage(VkCommandBuffer commandBuffer, VkImage image, VkImageLayout imageLayout, const VkClearDepthStencilValue* pDepthStencil, uint32_t rangeCount, const VkImageSubresourceRange* pRanges) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdClearDepthStencilImage) ma::gfx::vkloader::detail::f_vkCmdClearDepthStencilImage(commandBuffer, image, imageLayout, pDepthStencil, rangeCount, pRanges);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkBufferImageCopy* pRegions) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdCopyBufferToImage) ma::gfx::vkloader::detail::f_vkCmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkBuffer dstBuffer, uint32_t regionCount, const VkBufferImageCopy* pRegions) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdCopyImageToBuffer) ma::gfx::vkloader::detail::f_vkCmdCopyImageToBuffer(commandBuffer, srcImage, srcImageLayout, dstBuffer, regionCount, pRegions);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdDraw) ma::gfx::vkloader::detail::f_vkCmdDraw(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexed(VkCommandBuffer commandBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdDrawIndexed) ma::gfx::vkloader::detail::f_vkCmdDrawIndexed(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdEndRenderPass(VkCommandBuffer commandBuffer) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdEndRenderPass) ma::gfx::vkloader::detail::f_vkCmdEndRenderPass(commandBuffer);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer commandBuffer) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdEndRendering) ma::gfx::vkloader::detail::f_vkCmdEndRendering(commandBuffer);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdEndRenderingKHR(VkCommandBuffer commandBuffer) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdEndRenderingKHR) ma::gfx::vkloader::detail::f_vkCmdEndRenderingKHR(commandBuffer);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer commandBuffer, VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask, VkDependencyFlags dependencyFlags, uint32_t memoryBarrierCount, const VkMemoryBarrier* pMemoryBarriers, uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrier* pBufferMemoryBarriers, uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrier* pImageMemoryBarriers) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdPipelineBarrier) ma::gfx::vkloader::detail::f_vkCmdPipelineBarrier(commandBuffer, srcStageMask, dstStageMask, dependencyFlags, memoryBarrierCount, pMemoryBarriers, bufferMemoryBarrierCount, pBufferMemoryBarriers, imageMemoryBarrierCount, pImageMemoryBarriers);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer commandBuffer, VkPipelineLayout layout, VkShaderStageFlags stageFlags, uint32_t offset, uint32_t size, const void* pValues) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdPushConstants) ma::gfx::vkloader::detail::f_vkCmdPushConstants(commandBuffer, layout, stageFlags, offset, size, pValues);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdPushDescriptorSetKHR(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t set, uint32_t descriptorWriteCount, const VkWriteDescriptorSet* pDescriptorWrites) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdPushDescriptorSetKHR) ma::gfx::vkloader::detail::f_vkCmdPushDescriptorSetKHR(commandBuffer, pipelineBindPoint, layout, set, descriptorWriteCount, pDescriptorWrites);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetBlendConstants(VkCommandBuffer commandBuffer, const float blendConstants[4]) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetBlendConstants) ma::gfx::vkloader::detail::f_vkCmdSetBlendConstants(commandBuffer, blendConstants);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetCullMode(VkCommandBuffer commandBuffer, VkCullModeFlags cullMode) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetCullMode) ma::gfx::vkloader::detail::f_vkCmdSetCullMode(commandBuffer, cullMode);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetCullModeEXT(VkCommandBuffer commandBuffer, VkCullModeFlags cullMode) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetCullModeEXT) ma::gfx::vkloader::detail::f_vkCmdSetCullModeEXT(commandBuffer, cullMode);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthBias(VkCommandBuffer commandBuffer, float depthBiasConstantFactor, float depthBiasClamp, float depthBiasSlopeFactor) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthBias) ma::gfx::vkloader::detail::f_vkCmdSetDepthBias(commandBuffer, depthBiasConstantFactor, depthBiasClamp, depthBiasSlopeFactor);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthCompareOp(VkCommandBuffer commandBuffer, VkCompareOp depthCompareOp) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthCompareOp) ma::gfx::vkloader::detail::f_vkCmdSetDepthCompareOp(commandBuffer, depthCompareOp);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthCompareOpEXT(VkCommandBuffer commandBuffer, VkCompareOp depthCompareOp) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthCompareOpEXT) ma::gfx::vkloader::detail::f_vkCmdSetDepthCompareOpEXT(commandBuffer, depthCompareOp);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthTestEnable(VkCommandBuffer commandBuffer, VkBool32 depthTestEnable) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthTestEnable) ma::gfx::vkloader::detail::f_vkCmdSetDepthTestEnable(commandBuffer, depthTestEnable);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthTestEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthTestEnable) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthTestEnableEXT) ma::gfx::vkloader::detail::f_vkCmdSetDepthTestEnableEXT(commandBuffer, depthTestEnable);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthWriteEnable(VkCommandBuffer commandBuffer, VkBool32 depthWriteEnable) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthWriteEnable) ma::gfx::vkloader::detail::f_vkCmdSetDepthWriteEnable(commandBuffer, depthWriteEnable);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetDepthWriteEnableEXT(VkCommandBuffer commandBuffer, VkBool32 depthWriteEnable) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetDepthWriteEnableEXT) ma::gfx::vkloader::detail::f_vkCmdSetDepthWriteEnableEXT(commandBuffer, depthWriteEnable);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetFrontFace(VkCommandBuffer commandBuffer, VkFrontFace frontFace) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetFrontFace) ma::gfx::vkloader::detail::f_vkCmdSetFrontFace(commandBuffer, frontFace);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetFrontFaceEXT(VkCommandBuffer commandBuffer, VkFrontFace frontFace) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetFrontFaceEXT) ma::gfx::vkloader::detail::f_vkCmdSetFrontFaceEXT(commandBuffer, frontFace);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetPrimitiveTopology(VkCommandBuffer commandBuffer, VkPrimitiveTopology primitiveTopology) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetPrimitiveTopology) ma::gfx::vkloader::detail::f_vkCmdSetPrimitiveTopology(commandBuffer, primitiveTopology);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetPrimitiveTopologyEXT(VkCommandBuffer commandBuffer, VkPrimitiveTopology primitiveTopology) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetPrimitiveTopologyEXT) ma::gfx::vkloader::detail::f_vkCmdSetPrimitiveTopologyEXT(commandBuffer, primitiveTopology);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor, uint32_t scissorCount, const VkRect2D* pScissors) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetScissor) ma::gfx::vkloader::detail::f_vkCmdSetScissor(commandBuffer, firstScissor, scissorCount, pScissors);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilCompareMask(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, uint32_t compareMask) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilCompareMask) ma::gfx::vkloader::detail::f_vkCmdSetStencilCompareMask(commandBuffer, faceMask, compareMask);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilOp(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilOp) ma::gfx::vkloader::detail::f_vkCmdSetStencilOp(commandBuffer, faceMask, failOp, passOp, depthFailOp, compareOp);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilOpEXT(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilOpEXT) ma::gfx::vkloader::detail::f_vkCmdSetStencilOpEXT(commandBuffer, faceMask, failOp, passOp, depthFailOp, compareOp);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilReference(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, uint32_t reference) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilReference) ma::gfx::vkloader::detail::f_vkCmdSetStencilReference(commandBuffer, faceMask, reference);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilTestEnable(VkCommandBuffer commandBuffer, VkBool32 stencilTestEnable) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilTestEnable) ma::gfx::vkloader::detail::f_vkCmdSetStencilTestEnable(commandBuffer, stencilTestEnable);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilTestEnableEXT(VkCommandBuffer commandBuffer, VkBool32 stencilTestEnable) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilTestEnableEXT) ma::gfx::vkloader::detail::f_vkCmdSetStencilTestEnableEXT(commandBuffer, stencilTestEnable);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetStencilWriteMask(VkCommandBuffer commandBuffer, VkStencilFaceFlags faceMask, uint32_t writeMask) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetStencilWriteMask) ma::gfx::vkloader::detail::f_vkCmdSetStencilWriteMask(commandBuffer, faceMask, writeMask);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount, const VkViewport* pViewports) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkCmdSetViewport) ma::gfx::vkloader::detail::f_vkCmdSetViewport(commandBuffer, firstViewport, viewportCount, pViewports);
}

#ifdef VK_USE_PLATFORM_ANDROID_KHR
extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateAndroidSurfaceKHR(VkInstance instance, const VkAndroidSurfaceCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSurfaceKHR* pSurface) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateAndroidSurfaceKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateAndroidSurfaceKHR(instance, pCreateInfo, pAllocator, pSurface);
}
#endif

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkBuffer* pBuffer) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateBuffer) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateBuffer(device, pCreateInfo, pAllocator, pBuffer);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkCommandPool* pCommandPool) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateCommandPool) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateCommandPool(device, pCreateInfo, pAllocator, pCommandPool);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateDebugUtilsMessengerEXT(VkInstance instance, const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDebugUtilsMessengerEXT* pMessenger) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateDebugUtilsMessengerEXT) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateDebugUtilsMessengerEXT(instance, pCreateInfo, pAllocator, pMessenger);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice device, const VkDescriptorPoolCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDescriptorPool* pDescriptorPool) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateDescriptorPool) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateDescriptorPool(device, pCreateInfo, pAllocator, pDescriptorPool);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDescriptorSetLayout* pSetLayout) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateDescriptorSetLayout) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateDescriptorSetLayout(device, pCreateInfo, pAllocator, pSetLayout);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDevice* pDevice) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateDevice) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateDevice(physicalDevice, pCreateInfo, pAllocator, pDevice);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice device, const VkFenceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkFence* pFence) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateFence) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateFence(device, pCreateInfo, pAllocator, pFence);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkFramebuffer* pFramebuffer) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateFramebuffer) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateFramebuffer(device, pCreateInfo, pAllocator, pFramebuffer);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount, const VkGraphicsPipelineCreateInfo* pCreateInfos, const VkAllocationCallbacks* pAllocator, VkPipeline* pPipelines) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateGraphicsPipelines) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateGraphicsPipelines(device, pipelineCache, createInfoCount, pCreateInfos, pAllocator, pPipelines);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice device, const VkImageCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkImage* pImage) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateImage) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateImage(device, pCreateInfo, pAllocator, pImage);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkImageView* pView) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateImageView) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateImageView(device, pCreateInfo, pAllocator, pView);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkInstance* pInstance) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateInstance) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateInstance(pCreateInfo, pAllocator, pInstance);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineCache(VkDevice device, const VkPipelineCacheCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkPipelineCache* pPipelineCache) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreatePipelineCache) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreatePipelineCache(device, pCreateInfo, pAllocator, pPipelineCache);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkPipelineLayout* pPipelineLayout) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreatePipelineLayout) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreatePipelineLayout(device, pCreateInfo, pAllocator, pPipelineLayout);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkRenderPass* pRenderPass) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateRenderPass) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateRenderPass(device, pCreateInfo, pAllocator, pRenderPass);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice device, const VkSamplerCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSampler* pSampler) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateSampler) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateSampler(device, pCreateInfo, pAllocator, pSampler);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSemaphore* pSemaphore) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateSemaphore) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateSemaphore(device, pCreateInfo, pAllocator, pSemaphore);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkShaderModule* pShaderModule) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateShaderModule) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateShaderModule(device, pCreateInfo, pAllocator, pShaderModule);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSwapchainKHR* pSwapchain) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkCreateSwapchainKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkCreateSwapchainKHR(device, pCreateInfo, pAllocator, pSwapchain);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyBuffer) ma::gfx::vkloader::detail::f_vkDestroyBuffer(device, buffer, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice device, VkCommandPool commandPool, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyCommandPool) ma::gfx::vkloader::detail::f_vkDestroyCommandPool(device, commandPool, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyDebugUtilsMessengerEXT(VkInstance instance, VkDebugUtilsMessengerEXT messenger, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyDebugUtilsMessengerEXT) ma::gfx::vkloader::detail::f_vkDestroyDebugUtilsMessengerEXT(instance, messenger, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyDescriptorPool) ma::gfx::vkloader::detail::f_vkDestroyDescriptorPool(device, descriptorPool, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout descriptorSetLayout, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyDescriptorSetLayout) ma::gfx::vkloader::detail::f_vkDestroyDescriptorSetLayout(device, descriptorSetLayout, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyDevice) ma::gfx::vkloader::detail::f_vkDestroyDevice(device, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice device, VkFence fence, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyFence) ma::gfx::vkloader::detail::f_vkDestroyFence(device, fence, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyFramebuffer) ma::gfx::vkloader::detail::f_vkDestroyFramebuffer(device, framebuffer, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyImage) ma::gfx::vkloader::detail::f_vkDestroyImage(device, image, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyImageView) ma::gfx::vkloader::detail::f_vkDestroyImageView(device, imageView, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyInstance) ma::gfx::vkloader::detail::f_vkDestroyInstance(instance, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyPipeline) ma::gfx::vkloader::detail::f_vkDestroyPipeline(device, pipeline, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineCache(VkDevice device, VkPipelineCache pipelineCache, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyPipelineCache) ma::gfx::vkloader::detail::f_vkDestroyPipelineCache(device, pipelineCache, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout pipelineLayout, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyPipelineLayout) ma::gfx::vkloader::detail::f_vkDestroyPipelineLayout(device, pipelineLayout, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyRenderPass(VkDevice device, VkRenderPass renderPass, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyRenderPass) ma::gfx::vkloader::detail::f_vkDestroyRenderPass(device, renderPass, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice device, VkSampler sampler, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroySampler) ma::gfx::vkloader::detail::f_vkDestroySampler(device, sampler, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroySemaphore) ma::gfx::vkloader::detail::f_vkDestroySemaphore(device, semaphore, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroyShaderModule(VkDevice device, VkShaderModule shaderModule, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroyShaderModule) ma::gfx::vkloader::detail::f_vkDestroyShaderModule(device, shaderModule, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroySurfaceKHR) ma::gfx::vkloader::detail::f_vkDestroySurfaceKHR(instance, surface, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkDestroySwapchainKHR) ma::gfx::vkloader::detail::f_vkDestroySwapchainKHR(device, swapchain, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice device) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkDeviceWaitIdle) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkDeviceWaitIdle(device);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer commandBuffer) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkEndCommandBuffer) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkEndCommandBuffer(commandBuffer);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice physicalDevice, const char* pLayerName, uint32_t* pPropertyCount, VkExtensionProperties* pProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkEnumerateDeviceExtensionProperties) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkEnumerateDeviceExtensionProperties(physicalDevice, pLayerName, pPropertyCount, pProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char* pLayerName, uint32_t* pPropertyCount, VkExtensionProperties* pProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkEnumerateInstanceExtensionProperties) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkEnumerateInstanceExtensionProperties(pLayerName, pPropertyCount, pProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t* pPropertyCount, VkLayerProperties* pProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkEnumerateInstanceLayerProperties) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkEnumerateInstanceLayerProperties(pPropertyCount, pProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t* pApiVersion) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkEnumerateInstanceVersion) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkEnumerateInstanceVersion(pApiVersion);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* pPhysicalDeviceCount, VkPhysicalDevice* pPhysicalDevices) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkEnumeratePhysicalDevices) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkEnumeratePhysicalDevices(instance, pPhysicalDeviceCount, pPhysicalDevices);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice device, VkCommandPool commandPool, uint32_t commandBufferCount, const VkCommandBuffer* pCommandBuffers) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkFreeCommandBuffers) ma::gfx::vkloader::detail::f_vkFreeCommandBuffers(device, commandPool, commandBufferCount, pCommandBuffers);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* pAllocator) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkFreeMemory) ma::gfx::vkloader::detail::f_vkFreeMemory(device, memory, pAllocator);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer, VkMemoryRequirements* pMemoryRequirements) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetBufferMemoryRequirements) ma::gfx::vkloader::detail::f_vkGetBufferMemoryRequirements(device, buffer, pMemoryRequirements);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* pName) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetDeviceProcAddr) return nullptr;
    return ma::gfx::vkloader::detail::f_vkGetDeviceProcAddr(device, pName);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue* pQueue) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetDeviceQueue) ma::gfx::vkloader::detail::f_vkGetDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice device, VkImage image, VkMemoryRequirements* pMemoryRequirements) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetImageMemoryRequirements) ma::gfx::vkloader::detail::f_vkGetImageMemoryRequirements(device, image, pMemoryRequirements);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* pName) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetInstanceProcAddr) return nullptr;
    return ma::gfx::vkloader::detail::f_vkGetInstanceProcAddr(instance, pName);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures* pFeatures) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceFeatures) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceFeatures(physicalDevice, pFeatures);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties* pFormatProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceFormatProperties) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceFormatProperties(physicalDevice, format, pFormatProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physicalDevice, VkPhysicalDeviceMemoryProperties* pMemoryProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceMemoryProperties) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceMemoryProperties(physicalDevice, pMemoryProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties* pProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceProperties) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceProperties(physicalDevice, pProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2* pProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceProperties2) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
}
extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2* pFeatures) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceFeatures2) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceFeatures2(physicalDevice, pFeatures);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physicalDevice, uint32_t* pQueueFamilyPropertyCount, VkQueueFamilyProperties* pQueueFamilyProperties) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceQueueFamilyProperties) ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, pQueueFamilyPropertyCount, pQueueFamilyProperties);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* pSurfaceCapabilities) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, pSurfaceCapabilities);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, uint32_t* pSurfaceFormatCount, VkSurfaceFormatKHR* pSurfaceFormats) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceSurfaceFormatsKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, pSurfaceFormatCount, pSurfaceFormats);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex, VkSurfaceKHR surface, VkBool32* pSupported) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceSurfaceSupportKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, queueFamilyIndex, surface, pSupported);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkGetPipelineCacheData(VkDevice device, VkPipelineCache pipelineCache, size_t* pDataSize, void* pData) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetPipelineCacheData) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkGetPipelineCacheData(device, pipelineCache, pDataSize, pData);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain, uint32_t* pSwapchainImageCount, VkImage* pSwapchainImages) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkGetSwapchainImagesKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkGetSwapchainImagesKHR(device, swapchain, pSwapchainImageCount, pSwapchainImages);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void** ppData) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkMapMemory) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkMapMemory(device, memory, offset, size, flags, ppData);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkQueuePresentKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkQueuePresentKHR(queue, pPresentInfo);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkQueueSubmit) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkQueueSubmit(queue, submitCount, pSubmits, fence);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue queue) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkQueueWaitIdle) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkQueueWaitIdle(queue);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(VkDevice device, VkCommandPool commandPool, VkCommandPoolResetFlags flags) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkResetCommandPool) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkResetCommandPool(device, commandPool, flags);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkResetDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool, VkDescriptorPoolResetFlags flags) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkResetDescriptorPool) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkResetDescriptorPool(device, descriptorPool, flags);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice device, uint32_t fenceCount, const VkFence* pFences) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkResetFences) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkResetFences(device, fenceCount, pFences);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice device, VkDeviceMemory memory) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkUnmapMemory) ma::gfx::vkloader::detail::f_vkUnmapMemory(device, memory);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice device, uint32_t descriptorWriteCount, const VkWriteDescriptorSet* pDescriptorWrites, uint32_t descriptorCopyCount, const VkCopyDescriptorSet* pDescriptorCopies) {
    ma::gfx::vkloader::ensure_env_init();
    if (ma::gfx::vkloader::detail::f_vkUpdateDescriptorSets) ma::gfx::vkloader::detail::f_vkUpdateDescriptorSets(device, descriptorWriteCount, pDescriptorWrites, descriptorCopyCount, pDescriptorCopies);
}

extern "C" __attribute__((visibility("hidden"))) VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice device, uint32_t fenceCount, const VkFence* pFences, VkBool32 waitAll, uint64_t timeout) {
    ma::gfx::vkloader::ensure_env_init();
    if (!ma::gfx::vkloader::detail::f_vkWaitForFences) return VK_ERROR_INITIALIZATION_FAILED;
    return ma::gfx::vkloader::detail::f_vkWaitForFences(device, fenceCount, pFences, waitAll, timeout);
}
