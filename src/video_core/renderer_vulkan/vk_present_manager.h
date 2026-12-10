// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <vector>
#include <boost/container/deque.hpp>

#include "common/common_types.h"
#include "common/polyfill_thread.h"
#include "video_core/renderer_vulkan/present/present_shared.h"
#if defined(__ANDROID__)
#include "video_core/renderer_vulkan/present/android_swapchain.h"
#endif
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Core::Frontend {
class EmuWindow;
} // namespace Core::Frontend

namespace Vulkan {

class Device;
class Scheduler;
class Swapchain;

struct Frame {
    u32 width;
    u32 height;
    u32 index;
    vk::Image image;
    vk::ImageView image_view;
    vk::ImageView storage_view;
    vk::Framebuffer framebuffer;
    vk::CommandBuffer cmdbuf;
    vk::Semaphore render_ready;
    vk::Fence present_done;
    bool storage_capable{};
#if defined(__ANDROID__)
    void* ahb{};                 ///< AHardwareBuffer*, owned by this frame
    VkImage ahb_image{};         ///< Image created over ahb, destroyed manually
    VkDeviceMemory ahb_memory{}; ///< Memory imported for ahb, freed with the image
    bool needs_acquire{};        ///< The frontend released this buffer back once
#endif
};

class PresentManager {
public:
    PresentManager(const vk::Instance& instance,
                   Core::Frontend::EmuWindow& render_window,
                   const Device& device,
                   MemoryAllocator& memory_allocator,
                   Scheduler& scheduler,
                   Swapchain& swapchain,
                   vk::SurfaceKHR& surface);
#if defined(__ANDROID__)
    PresentManager(const vk::Instance& instance,
                   const Device& device,
                   MemoryAllocator& memory_allocator,
                   Scheduler& scheduler,
                   const FrontPresentHooks& hooks);
#endif
    ~PresentManager();

    /// Returns the last used presentation frame
    Frame* GetRenderFrame();

    /// Pushes a frame for presentation
    void Present(Frame* frame);

    /// Recreates the present frame to match the provided parameters
    void RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                       VkRenderPass rd, bool storage);

    [[nodiscard]] bool NeedsStorage(const Frame* frame, bool required) const;

    /// Waits for the present thread to finish presenting all queued frames.
    void WaitPresent();

    /// How many additional frames can be queued without stalling the render thread
    [[nodiscard]] size_t MaxExtraFrames() const;

    [[nodiscard]] std::size_t SwapchainImageCount() const { return swapchain_image_count; }
    [[nodiscard]] VkFormat SwapchainImageFormat() const { return swapchain_image_format; }

#if defined(__ANDROID__)
    /// Format the Frame images are created with; the window adapt pass must use
    /// the same format, so it never differs from the shared AHB format.
    [[nodiscard]] VkFormat FrameViewFormat() const;

    /// Called from the present socket thread when the frontend finished with a frame.
    void OnFrameReturned(u32 frame_id);

    /// Blocks until every published frame has been returned by the frontend.
    void WaitAllFrames();
#endif

private:
#if !defined(__ANDROID__)
    void PresentThread(std::stop_token token);

    void CopyToSwapchain(Frame* frame);

    void CopyToSwapchainImpl(Frame* frame);

    void RecreateSwapchain(Frame* frame);
#endif

#if defined(__ANDROID__)
    struct PendingPresent {
        u32 frame_id;
        u32 frame_index;
        VkFence fence{VK_NULL_HANDLE}; ///< Non-owning: owned by the parent Frame
    };

    void RecreateFrameAhb(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                          VkRenderPass rd);
    void DestroyFrameAhb(Frame* frame);
    void PublishFrame(Frame* frame);

    /// Exports the release fence of finished frames and hands them to the frontend.
    void DrainPendingPresents(bool force);
#endif

    void DiscardFrame(Frame* frame);

    void SetImageCount();

private:
    const vk::Instance& instance;
#if !defined(__ANDROID__)
    Core::Frontend::EmuWindow& render_window;
#endif
    const Device& device;
    MemoryAllocator& memory_allocator;
    Scheduler& scheduler;
#if !defined(__ANDROID__)
    Swapchain& swapchain;
    vk::SurfaceKHR& surface;
#endif
    vk::CommandPool cmdpool;
    std::vector<Frame> frames;
    boost::container::deque<Frame*> present_queue;
    boost::container::deque<Frame*> free_queue;
    std::condition_variable_any frame_cv;
    std::condition_variable free_cv;
    std::mutex swapchain_mutex;
    std::mutex queue_mutex;
    std::mutex free_mutex;
    std::jthread present_thread;
    bool blit_supported;
    bool storage_supported;
    bool use_present_thread;
    std::atomic<std::size_t> image_count{};
    std::atomic<std::size_t> swapchain_image_count{};
    std::atomic<VkFormat> swapchain_image_format{};
#if defined(__ANDROID__)
    // The fence can only be exported once the driver has signaled it, so publishing is deferred
    // until the frame is complete; PRESENT_DEFERRED_FRAMES keeps that window short.
    static constexpr std::size_t PRESENT_DEFERRED_FRAMES = 3;

    FrontPresentHooks hooks;
    AndroidSwapchain virtual_swapchain;
    std::vector<u32> inflight_ids;
    std::vector<PendingPresent> pending_presents;
    u32 next_frame_id{1};
#endif
};

} // namespace Vulkan
