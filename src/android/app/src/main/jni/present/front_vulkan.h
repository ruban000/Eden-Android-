// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR
#endif

#include <android/hardware_buffer.h>

#include <array>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

struct ANativeWindow;

namespace Vulkan::FrontVulkan {

constexpr uint32_t MaxSlots = 6;

/// One AHardwareBuffer imported into a frontend-local VkImage. The buffer
/// itself stays owned by the backend; the frontend only wraps the same physical
/// memory and never copies pixels into a second allocation.
struct SlotImage {
    AHardwareBuffer* ahb = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
};

enum class PresentOutcome {
    Success,
    AcquireFailed,
    SubmitFailed,
    PresentFailed,
    CopyFenceTimeout,
    OutOfDate,
};

/// Frontend-side Vulkan context. All methods are called from the present pump
/// thread only; the context is not thread-safe.
class Context {
public:
    Context() = default;
    ~Context();

    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    /// Creates instance, physical device, logical device, queue, surface and
    /// swapchain for the given window. On failure fills fail_reason and leaves
    /// the context uninitialized (the caller falls back to the legacy
    /// SurfaceControl path).
    bool Init(ANativeWindow* window, uint32_t width, uint32_t height, uint32_t vsync_mode,
              std::string& fail_reason);

    /// Tears down every Vulkan object. Safe to call on an uninitialized context.
    void Shutdown();

    /// Recreates surface + swapchain after the surface changed. Passing a null
    /// window tears the surface and swapchain down while keeping the device.
    bool ResetWindow(ANativeWindow* window, uint32_t width, uint32_t height,
                     std::string& fail_reason);

    /// (Re)imports the AHB backing the given slot. Any previous image for the
    /// slot is destroyed first; the device is idled so no in-flight copy
    /// references it.
    bool RegisterAhb(uint32_t slot, AHardwareBuffer* ahb, uint32_t width, uint32_t height,
                     std::string& fail_reason);

    /// Drops the imported image and releases the AHB reference for the slot.
    void ReleaseAhb(uint32_t slot);

    /// Blits the slot image into the swapchain and presents. Waits for the copy
    /// fence (1000 ms) so the AHB slot can be returned to the backend only
    /// after the GPU has finished reading it.
    PresentOutcome Present(uint32_t slot, uint32_t vsync_mode);

    bool IsReady() const { return device != VK_NULL_HANDLE; }

private:
    bool CreateInstance(std::string& fail_reason);
    bool SelectPhysicalDevice(std::string& fail_reason);
    bool CreateDevice(std::string& fail_reason);
    bool CreateSurface(ANativeWindow* window, std::string& fail_reason);
    bool CreateSwapchain(uint32_t width, uint32_t height, uint32_t vsync_mode,
                         VkSwapchainKHR old_swapchain, std::string& fail_reason);
    bool AllocatePerImageResources(std::string& fail_reason);
    void FreePerImageResources();
    void DestroySwapchain();
    bool RecreateSwapchain(uint32_t width, uint32_t height, uint32_t vsync_mode,
                           std::string& fail_reason);
    void ReleaseAhbInternal(SlotImage& slot);

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
    VkExtent2D swapchain_extent{};
    uint32_t image_count = 0;

    std::vector<VkImage> swap_images;
    std::vector<VkSemaphore> acquire_sems;
    std::vector<VkSemaphore> render_sems;
    std::vector<VkFence> copy_fences;

    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    std::array<SlotImage, MaxSlots> slots{};

    /// vkGetAndroidHardwareBufferPropertiesANDROID is not exported by the NDK
    /// libvulkan.so stub, so it is resolved once through vkGetDeviceProcAddr
    /// (the standard Vulkan extension dispatch) and cached here. Every other
    /// vk* entry point is called through the statically linked stub symbol.
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID get_ahb_props = nullptr;
};

} // namespace Vulkan::FrontVulkan
