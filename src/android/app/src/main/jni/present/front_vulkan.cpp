// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#define VK_USE_PLATFORM_ANDROID_KHR

#include "jni/present/front_vulkan.h"

#include <android/log.h>
#include <android/native_window.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>

#define FLOG(...) __android_log_print(ANDROID_LOG_INFO, "EdenFront", __VA_ARGS__)
#define FLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "EdenFront", __VA_ARGS__)

namespace Vulkan::FrontVulkan {

namespace {

constexpr uint64_t CopyFenceTimeoutNs = 1'000'000'000; // 1000 ms
constexpr uint64_t AcquireTimeoutNs = 1'000'000'000;

const char* ResultName(VkResult result) {
    switch (result) {
    case VK_SUCCESS:
        return "VK_SUCCESS";
    case VK_NOT_READY:
        return "VK_NOT_READY";
    case VK_TIMEOUT:
        return "VK_TIMEOUT";
    case VK_EVENT_SET:
        return "VK_EVENT_SET";
    case VK_EVENT_RESET:
        return "VK_EVENT_RESET";
    case VK_INCOMPLETE:
        return "VK_INCOMPLETE";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:
        return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:
        return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_OUT_OF_DATE_KHR:
        return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_SURFACE_LOST_KHR:
        return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR:
        return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_SUBOPTIMAL_KHR:
        return "VK_SUBOPTIMAL_KHR";
    default:
        return "VK_ERROR_<unknown>";
    }
}

bool HasExtension(const std::vector<VkExtensionProperties>& available, const char* name) {
    return std::any_of(available.begin(), available.end(), [name](const auto& prop) {
        return std::strcmp(prop.extensionName, name) == 0;
    });
}

} // namespace

Context::~Context() {
    Shutdown();
}

bool Context::Init(ANativeWindow* window, uint32_t width, uint32_t height, uint32_t vsync_mode,
                   std::string& fail_reason) {
    if (!CreateInstance(fail_reason)) {
        return false;
    }
    if (!CreateSurface(window, fail_reason)) {
        Shutdown();
        return false;
    }
    if (!SelectPhysicalDevice(fail_reason)) {
        Shutdown();
        return false;
    }
    if (!CreateDevice(fail_reason)) {
        Shutdown();
        return false;
    }
    if (!CreateSwapchain(width, height, vsync_mode, VK_NULL_HANDLE, fail_reason)) {
        Shutdown();
        return false;
    }
    if (!AllocatePerImageResources(fail_reason)) {
        Shutdown();
        return false;
    }
    FLOG("frontend Vulkan ready: device=%p family=%u swapchain %ux%u format=%d images=%u",
         static_cast<void*>(physical), queue_family, swapchain_extent.width,
         swapchain_extent.height, static_cast<int>(swapchain_format), image_count);
    return true;
}

void Context::Shutdown() {
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);
    }
    for (auto& slot : slots) {
        ReleaseAhbInternal(slot);
    }
    FreePerImageResources();
    DestroySwapchain();
    if (cmd_pool != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device, cmd_pool, nullptr);
        cmd_pool = VK_NULL_HANDLE;
    }
    if (device != VK_NULL_HANDLE) {
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }
    if (surface != VK_NULL_HANDLE && instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }
    if (instance != VK_NULL_HANDLE) {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }
    physical = VK_NULL_HANDLE;
    queue = VK_NULL_HANDLE;
    queue_family = 0;
    get_ahb_props = nullptr;
}

bool Context::CreateInstance(std::string& fail_reason) {
    uint32_t ext_count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> ext_props(ext_count);
    vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, ext_props.data());

    const char* required_instance_exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };
    for (const char* ext : required_instance_exts) {
        if (!HasExtension(ext_props, ext)) {
            fail_reason = std::string("missing instance extension ") + ext;
            FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
            return false;
        }
    }

    const VkApplicationInfo app_info{
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pNext = nullptr,
        .pApplicationName = "eden-frontend",
        .applicationVersion = 1,
        .pEngineName = "eden",
        .engineVersion = 1,
        .apiVersion = VK_API_VERSION_1_1,
    };
    const VkInstanceCreateInfo instance_ci{
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .pApplicationInfo = &app_info,
        .enabledLayerCount = 0,
        .ppEnabledLayerNames = nullptr,
        .enabledExtensionCount = static_cast<uint32_t>(std::size(required_instance_exts)),
        .ppEnabledExtensionNames = required_instance_exts,
    };
    const VkResult result = vkCreateInstance(&instance_ci, nullptr, &instance);
    if (result != VK_SUCCESS) {
        fail_reason = std::string("vkCreateInstance failed: ") + ResultName(result);
        FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
        return false;
    }
    return true;
}

bool Context::CreateSurface(ANativeWindow* window, std::string& fail_reason) {
    const VkAndroidSurfaceCreateInfoKHR surface_ci{
        .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
        .pNext = nullptr,
        .flags = 0,
        .window = window,
    };
    const VkResult result = vkCreateAndroidSurfaceKHR(instance, &surface_ci, nullptr, &surface);
    if (result != VK_SUCCESS) {
        fail_reason = std::string("vkCreateAndroidSurfaceKHR failed: ") + ResultName(result);
        FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
        return false;
    }
    return true;
}

bool Context::SelectPhysicalDevice(std::string& fail_reason) {
    uint32_t device_count = 0;
    vkEnumeratePhysicalDevices(instance, &device_count, nullptr);
    if (device_count == 0) {
        fail_reason = "no Vulkan physical device found";
        return false;
    }
    std::vector<VkPhysicalDevice> devices(device_count);
    vkEnumeratePhysicalDevices(instance, &device_count, devices.data());

    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);

        uint32_t family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());

        for (uint32_t i = 0; i < family_count; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
                continue;
            }
            VkBool32 present_support = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present_support);
            if (present_support == VK_FALSE) {
                continue;
            }
            physical = candidate;
            queue_family = i;
            FLOG("frontend Vulkan physical device: %s vendor=0x%x device=0x%x family=%u",
                 props.deviceName, props.vendorID, props.deviceID, i);
            return true;
        }
    }
    fail_reason = "no physical device with a graphics+present queue";
    return false;
}

bool Context::CreateDevice(std::string& fail_reason) {
    uint32_t ext_count = 0;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> ext_props(ext_count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &ext_count, ext_props.data());

    const char* required_device_exts[] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
        VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
    };
    std::string missing;
    for (const char* ext : required_device_exts) {
        if (!HasExtension(ext_props, ext)) {
            missing += std::string(missing.empty() ? "" : ", ") + ext;
        }
    }
    if (!missing.empty()) {
        fail_reason = "missing device extension(s): " + missing;
        FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
        return false;
    }

    const float queue_priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_ci{
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queueFamilyIndex = queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_priority,
    };

    const VkDeviceCreateInfo device_ci{
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_ci,
        .enabledLayerCount = 0,
        .ppEnabledLayerNames = nullptr,
        .enabledExtensionCount = static_cast<uint32_t>(std::size(required_device_exts)),
        .ppEnabledExtensionNames = required_device_exts,
        .pEnabledFeatures = nullptr,
    };
    const VkResult result = vkCreateDevice(physical, &device_ci, nullptr, &device);
    if (result != VK_SUCCESS) {
        fail_reason = std::string("vkCreateDevice failed: ") + ResultName(result);
        FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
        return false;
    }
    vkGetDeviceQueue(device, queue_family, 0, &queue);

    get_ahb_props = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        vkGetDeviceProcAddr(device, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (get_ahb_props == nullptr) {
        fail_reason = "vkGetAndroidHardwareBufferPropertiesANDROID is not available";
        FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
        return false;
    }

    const VkCommandPoolCreateInfo pool_ci{
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = queue_family,
    };
    if (vkCreateCommandPool(device, &pool_ci, nullptr, &cmd_pool) != VK_SUCCESS) {
        fail_reason = "vkCreateCommandPool failed";
        return false;
    }
    return true;
}

bool Context::CreateSwapchain(uint32_t width, uint32_t height, uint32_t vsync_mode,
                              VkSwapchainKHR old_swapchain, std::string& fail_reason) {
    VkSurfaceCapabilitiesKHR capabilities{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities);

    uint32_t format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &format_count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &format_count, formats.data());

    VkSurfaceFormatKHR chosen_format = formats.front();
    for (const auto& format : formats) {
        if (format.format == VK_FORMAT_R8G8B8A8_UNORM &&
            format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen_format = format;
            break;
        }
    }
    if (chosen_format.format != VK_FORMAT_R8G8B8A8_UNORM) {
        for (const auto& format : formats) {
            if (format.format == VK_FORMAT_B8G8R8A8_UNORM) {
                chosen_format = format;
                break;
            }
        }
    }

    uint32_t mode_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mode_count, nullptr);
    std::vector<VkPresentModeKHR> modes(mode_count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mode_count, modes.data());

    // vsync_mode 0 is Immediate; every other mode paces at FIFO.
    VkPresentModeKHR chosen_mode = VK_PRESENT_MODE_FIFO_KHR;
    if (vsync_mode == 0) {
        if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end()) {
            chosen_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }

    VkExtent2D chosen_extent{};
    if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
        chosen_extent = capabilities.currentExtent;
    } else {
        chosen_extent.width = std::clamp(width, capabilities.minImageExtent.width,
                                         capabilities.maxImageExtent.width);
        chosen_extent.height = std::clamp(height, capabilities.minImageExtent.height,
                                            capabilities.maxImageExtent.height);
    }

    uint32_t desired_images = std::min(MaxSlots, capabilities.maxImageCount == 0
                                                     ? MaxSlots
                                                     : capabilities.maxImageCount);
    desired_images = std::max(desired_images, capabilities.minImageCount);

    VkCompositeAlphaFlagBitsKHR chosen_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    if (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
        chosen_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    }

    const VkSwapchainCreateInfoKHR swapchain_ci{
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .pNext = nullptr,
        .flags = 0,
        .surface = surface,
        .minImageCount = desired_images,
        .imageFormat = chosen_format.format,
        .imageColorSpace = chosen_format.colorSpace,
        .imageExtent = chosen_extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .preTransform = capabilities.currentTransform,
        .compositeAlpha = chosen_alpha,
        .presentMode = chosen_mode,
        .clipped = VK_TRUE,
        .oldSwapchain = old_swapchain,
    };

    const VkResult result = vkCreateSwapchainKHR(device, &swapchain_ci, nullptr, &swapchain);
    if (result != VK_SUCCESS) {
        fail_reason = std::string("vkCreateSwapchainKHR failed: ") + ResultName(result);
        FLOGE("frontend Vulkan init: %s", fail_reason.c_str());
        return false;
    }

    uint32_t acquired = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &acquired, nullptr);
    swap_images.resize(acquired);
    vkGetSwapchainImagesKHR(device, swapchain, &acquired, swap_images.data());
    image_count = acquired;
    swapchain_format = chosen_format.format;
    swapchain_extent = chosen_extent;
    FLOG("frontend swapchain: %ux%u format=%d mode=%d images=%u", chosen_extent.width,
         chosen_extent.height, static_cast<int>(chosen_format.format),
         static_cast<int>(chosen_mode), acquired);
    return true;
}

bool Context::AllocatePerImageResources(std::string& fail_reason) {
    acquire_sems.resize(image_count);
    render_sems.resize(image_count);
    copy_fences.resize(image_count);
    for (uint32_t i = 0; i < image_count; ++i) {
        const VkSemaphoreCreateInfo sem_ci{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
        };
        if (vkCreateSemaphore(device, &sem_ci, nullptr, &acquire_sems[i]) != VK_SUCCESS ||
            vkCreateSemaphore(device, &sem_ci, nullptr, &render_sems[i]) != VK_SUCCESS) {
            fail_reason = "failed to create present semaphore";
            return false;
        }
        const VkFenceCreateInfo fence_ci{
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
        };
        if (vkCreateFence(device, &fence_ci, nullptr, &copy_fences[i]) != VK_SUCCESS) {
            fail_reason = "failed to create copy fence";
            return false;
        }
    }
    return true;
}

void Context::FreePerImageResources() {
    if (device == VK_NULL_HANDLE) {
        return;
    }
    for (VkSemaphore sem : acquire_sems) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, sem, nullptr);
        }
    }
    for (VkSemaphore sem : render_sems) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, sem, nullptr);
        }
    }
    for (VkFence fence : copy_fences) {
        if (fence != VK_NULL_HANDLE) {
            vkDestroyFence(device, fence, nullptr);
        }
    }
    acquire_sems.clear();
    render_sems.clear();
    copy_fences.clear();
}

void Context::DestroySwapchain() {
    if (swapchain != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }
    swap_images.clear();
    image_count = 0;
}

bool Context::RecreateSwapchain(uint32_t width, uint32_t height, uint32_t vsync_mode,
                                 std::string& fail_reason) {
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    vkDeviceWaitIdle(device);
    FreePerImageResources();
    const VkSwapchainKHR old_swapchain = swapchain;
    if (!CreateSwapchain(width, height, vsync_mode, old_swapchain, fail_reason)) {
        return false;
    }
    if (old_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, old_swapchain, nullptr);
    }
    return AllocatePerImageResources(fail_reason);
}

bool Context::ResetWindow(ANativeWindow* window, uint32_t width, uint32_t height,
                         std::string& fail_reason) {
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    vkDeviceWaitIdle(device);
    FreePerImageResources();
    DestroySwapchain();

    if (surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }
    if (window == nullptr) {
        return true;
    }
    if (!CreateSurface(window, fail_reason)) {
        return false;
    }
    return RecreateSwapchain(width, height, 0, fail_reason);
}

bool Context::RegisterAhb(uint32_t slot, AHardwareBuffer* ahb, uint32_t width, uint32_t height,
                          std::string& fail_reason) {
    if (slot >= MaxSlots || device == VK_NULL_HANDLE) {
        return false;
    }
    vkDeviceWaitIdle(device);
    SlotImage& target = slots[slot];
    ReleaseAhbInternal(target);

    if (get_ahb_props == nullptr) {
        fail_reason = "AHB properties entry point missing";
        return false;
    }
    VkAndroidHardwareBufferFormatPropertiesANDROID format_props{
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
        .pNext = nullptr,
    };
    VkAndroidHardwareBufferPropertiesANDROID props{
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = &format_props,
    };
    const VkResult props_result = get_ahb_props(device, ahb, &props);
    if (props_result != VK_SUCCESS) {
        fail_reason = std::string("AHB properties query failed: ") + ResultName(props_result);
        return false;
    }

    const VkExternalMemoryImageCreateInfo external_info{
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    const VkImageCreateInfo image_ci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &external_info,
        .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent{.width = width, .height = height, .depth = 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(device, &image_ci, nullptr, &image) != VK_SUCCESS) {
        fail_reason = "vkCreateImage for shared AHB failed";
        return false;
    }

    uint32_t memory_type = 0;
    while (memory_type < 32 && (props.memoryTypeBits & (1U << memory_type)) == 0) {
        ++memory_type;
    }
    const VkImportAndroidHardwareBufferInfoANDROID import_info{
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .pNext = nullptr,
        .buffer = ahb,
    };
    const VkMemoryAllocateInfo alloc_info{
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import_info,
        .allocationSize = props.allocationSize,
        .memoryTypeIndex = memory_type,
    };
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vkAllocateMemory(device, &alloc_info, nullptr, &memory) != VK_SUCCESS) {
        vkDestroyImage(device, image, nullptr);
        fail_reason = "importing shared AHB memory failed";
        return false;
    }
    if (vkBindImageMemory(device, image, memory, 0) != VK_SUCCESS) {
        vkFreeMemory(device, memory, nullptr);
        vkDestroyImage(device, image, nullptr);
        fail_reason = "binding shared AHB memory failed";
        return false;
    }

    target.ahb = ahb;
    target.image = image;
    target.memory = memory;
    target.width = width;
    target.height = height;
    return true;
}

void Context::ReleaseAhb(uint32_t slot) {
    if (slot >= MaxSlots) {
        return;
    }
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);
    }
    ReleaseAhbInternal(slots[slot]);
}

void Context::ReleaseAhbInternal(SlotImage& slot) {
    if (slot.image != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
        vkDestroyImage(device, slot.image, nullptr);
    }
    if (slot.memory != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
        vkFreeMemory(device, slot.memory, nullptr);
    }
    if (slot.ahb != nullptr) {
        AHardwareBuffer_release(slot.ahb);
    }
    slot = {};
}

PresentOutcome Context::Present(uint32_t slot, uint32_t /*vsync_mode*/) {
    if (device == VK_NULL_HANDLE || swapchain == VK_NULL_HANDLE) {
        return PresentOutcome::AcquireFailed;
    }
    if (slot >= MaxSlots || slots[slot].image == VK_NULL_HANDLE) {
        return PresentOutcome::AcquireFailed;
    }
    SlotImage& source = slots[slot];

    static bool logged_source_size = false;
    if (!logged_source_size) {
        logged_source_size = true;
        FLOG("frontend present geometry: source=%ux%u swapchain=%ux%u", source.width,
             source.height, swapchain_extent.width, swapchain_extent.height);
    }

    uint32_t image_index = 0;
    VkResult acquire_result = vkAcquireNextImageKHR(device, swapchain, AcquireTimeoutNs,
                                                    acquire_sems[0], VK_NULL_HANDLE, &image_index);
    if (acquire_result == VK_ERROR_OUT_OF_DATE_KHR || acquire_result == VK_SUBOPTIMAL_KHR) {
        std::string reason;
        if (!RecreateSwapchain(swapchain_extent.width, swapchain_extent.height, 0, reason)) {
            return PresentOutcome::OutOfDate;
        }
        acquire_result = vkAcquireNextImageKHR(device, swapchain, AcquireTimeoutNs,
                                               acquire_sems[0], VK_NULL_HANDLE, &image_index);
    }
    if (acquire_result != VK_SUCCESS) {
        FLOGE("vkAcquireNextImageKHR failed: %s", ResultName(acquire_result));
        return PresentOutcome::AcquireFailed;
    }

    VkCommandBuffer cb = VK_NULL_HANDLE;
    const VkCommandBufferAllocateInfo cb_alloc{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .pNext = nullptr,
        .commandPool = cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (vkAllocateCommandBuffers(device, &cb_alloc, &cb) != VK_SUCCESS) {
        FLOGE("vkAllocateCommandBuffers failed");
        return PresentOutcome::SubmitFailed;
    }

    const VkCommandBufferBeginInfo begin_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    };
    vkBeginCommandBuffer(cb, &begin_info);

    const VkImageSubresourceRange color_range{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = VK_REMAINING_ARRAY_LAYERS,
    };

    // Acquire the shared image from the foreign queue family (the backend
    // released it to FOREIGN_EXT before handing the frame over).
    const VkImageMemoryBarrier acquire_source{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
        .dstQueueFamilyIndex = queue_family,
        .image = source.image,
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &acquire_source);

    // Bring the swapchain image to the transfer-destination layout.
    const VkImageMemoryBarrier prepare_dst{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swap_images[image_index],
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &prepare_dst);

    const VkImageBlit blit{
        .srcSubresource{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = 0,
                        .layerCount = 1},
        .srcOffsets{{0, 0, 0},
                    {static_cast<int32_t>(source.width), static_cast<int32_t>(source.height), 1}},
        .dstSubresource{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = 0,
                        .layerCount = 1},
        .dstOffsets{{0, 0, 0},
                    {static_cast<int32_t>(swapchain_extent.width),
                     static_cast<int32_t>(swapchain_extent.height), 1}},
    };
    vkCmdBlitImage(cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swap_images[image_index],
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

    // Move the swapchain image to the presentable layout.
    const VkImageMemoryBarrier present_dst{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = 0,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swap_images[image_index],
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &present_dst);

    // Release the shared image back to the foreign queue family so the backend
    // can re-acquire it once the slot is returned.
    const VkImageMemoryBarrier release_source{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask = 0,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = queue_family,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
        .image = source.image,
        .subresourceRange = color_range,
    };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &release_source);

    vkEndCommandBuffer(cb);

    // The acquire call above always waits on acquire_sems[0], so the submit
    // must wait on that same semaphore; render_sems[image_index] is the per-image
    // semaphore signaled for present.
    const VkSemaphore wait_sem = acquire_sems[0];
    const VkSemaphore signal_sem = render_sems[image_index];
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubmitInfo submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &wait_sem,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cb,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &signal_sem,
    };
    const VkResult submit_result = vkQueueSubmit(queue, 1, &submit, copy_fences[image_index]);
    if (submit_result != VK_SUCCESS) {
        FLOGE("vkQueueSubmit failed: %s", ResultName(submit_result));
        vkFreeCommandBuffers(device, cmd_pool, 1, &cb);
        return PresentOutcome::SubmitFailed;
    }

    const VkResult wait_result =
        vkWaitForFences(device, 1, &copy_fences[image_index], VK_TRUE, CopyFenceTimeoutNs);
    if (wait_result != VK_SUCCESS) {
        FLOGE("copy fence wait failed: %s", ResultName(wait_result));
    }
    vkResetFences(device, 1, &copy_fences[image_index]);
    vkFreeCommandBuffers(device, cmd_pool, 1, &cb);

    const VkPresentInfoKHR present{
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .pNext = nullptr,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &signal_sem,
        .swapchainCount = 1,
        .pSwapchains = &swapchain,
        .pImageIndices = &image_index,
        .pResults = nullptr,
    };
    const VkResult present_result = vkQueuePresentKHR(queue, &present);
    if (present_result == VK_ERROR_OUT_OF_DATE_KHR || present_result == VK_SUBOPTIMAL_KHR) {
        return PresentOutcome::OutOfDate;
    }
    if (present_result != VK_SUCCESS) {
        FLOGE("vkQueuePresentKHR failed: %s", ResultName(present_result));
        return PresentOutcome::PresentFailed;
    }
    return wait_result == VK_TIMEOUT ? PresentOutcome::CopyFenceTimeout : PresentOutcome::Success;
}

} // namespace Vulkan::FrontVulkan
