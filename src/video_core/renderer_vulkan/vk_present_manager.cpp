// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/settings.h"
#include "common/thread.h"
#include "common/frontend/emu_window.h"
#ifdef HAS_LSFG
#include "video_core/renderer_vulkan/present/lsfg_common.h"
#endif
#include "video_core/renderer_vulkan/vk_android_fence.h"
#include "video_core/renderer_vulkan/vk_present_manager.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/present/present_shared.h"
#include "video_core/renderer_vulkan/present/util.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#if defined(__ANDROID__)
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <algorithm>
#include <cstdlib>
#define SPLIT_LOG(...) __android_log_print(ANDROID_LOG_INFO, "EdenSplit", __VA_ARGS__)
#define SPLIT_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "EdenSplit", __VA_ARGS__)
#else
#define SPLIT_LOG(...)
#define SPLIT_ERROR(...)
#endif
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_surface.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {


namespace {

constexpr size_t MAX_FRAMES_IN_FLIGHT = 7;
constexpr u32 MAX_PRESENT_ATTEMPTS = 3;
#ifdef HAS_LSFG
static_assert(MAX_FRAMES_IN_FLIGHT <= LSFG_MAX_TARGETS);
#endif

#if !defined(__ANDROID__)
bool CanStoreToFrame(const vk::PhysicalDevice& physical_device, VkFormat format) {
#ifdef HAS_LSFG
    const VkFormatProperties props{physical_device.GetFormatProperties(format)};
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
#else
    return false;
#endif
}

bool CanBlitToSwapchain(const vk::PhysicalDevice& physical_device, VkFormat format) {
    const VkFormatProperties props{physical_device.GetFormatProperties(format)};
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT);
}

[[nodiscard]] VkImageSubresourceLayers MakeImageSubresourceLayers() {
    return VkImageSubresourceLayers{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
}

[[nodiscard]] VkImageBlit MakeImageBlit(s32 frame_width, s32 frame_height, s32 swapchain_width,
                                        s32 swapchain_height) {
    return VkImageBlit{
        .srcSubresource = MakeImageSubresourceLayers(),
        .srcOffsets =
            {
                {
                    .x = 0,
                    .y = 0,
                    .z = 0,
                },
                {
                    .x = frame_width,
                    .y = frame_height,
                    .z = 1,
                },
            },
        .dstSubresource = MakeImageSubresourceLayers(),
        .dstOffsets =
            {
                {
                    .x = 0,
                    .y = 0,
                    .z = 0,
                },
                {
                    .x = swapchain_width,
                    .y = swapchain_height,
                    .z = 1,
                },
            },
    };
}

[[nodiscard]] VkImageCopy MakeImageCopy(u32 frame_width, u32 frame_height, u32 swapchain_width,
                                        u32 swapchain_height) {
    return VkImageCopy{
        .srcSubresource = MakeImageSubresourceLayers(),
        .srcOffset =
            {
                .x = 0,
                .y = 0,
                .z = 0,
            },
        .dstSubresource = MakeImageSubresourceLayers(),
        .dstOffset =
            {
                .x = 0,
                .y = 0,
                .z = 0,
            },
        .extent =
            {
                .width = (std::min)(frame_width, swapchain_width),
                .height = (std::min)(frame_height, swapchain_height),
                .depth = 1,
            },
    };
}

#endif // !__ANDROID__

} // Anonymous namespace

#if !defined(__ANDROID__)
PresentManager::PresentManager(const vk::Instance& instance_,
                               Core::Frontend::EmuWindow& render_window_,
                               const Device& device_,
                               MemoryAllocator& memory_allocator_,
                               Scheduler& scheduler_,
                               Swapchain& swapchain_,
                               vk::SurfaceKHR& surface_)
    : instance{instance_}
    , render_window{render_window_}
    , device{device_}
    , memory_allocator{memory_allocator_}
    , scheduler{scheduler_}
    , swapchain{swapchain_}
    , surface{surface_}
    , blit_supported{CanBlitToSwapchain(device.GetPhysical(), swapchain.GetImageViewFormat())}
    , storage_supported{CanStoreToFrame(device.GetPhysical(), swapchain.GetImageFormat())}
    , use_present_thread{Settings::values.async_presentation.GetValue()}
{
    SetImageCount();

    auto& dld = device.GetLogical();
    cmdpool = dld.CreateCommandPool({
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags =
            VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = device.GetGraphicsFamily(),
    });
    auto cmdbuffers = cmdpool.Allocate(image_count);

    frames.resize(image_count);
    for (u32 i = 0; i < frames.size(); i++) {
        Frame& frame = frames[i];
        frame.index = i;
        frame.cmdbuf = vk::CommandBuffer{cmdbuffers[i], device.GetDispatchLoader()};
        frame.render_ready = dld.CreateSemaphore({
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
        });
        frame.present_done = dld.CreateFence({
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .pNext = nullptr,
            .flags = VK_FENCE_CREATE_SIGNALED_BIT,
        });
        frame.storage_capable = storage_supported;
        free_queue.push_back(&frame);
    }

    if (use_present_thread) {
        present_thread = std::jthread([this](std::stop_token token) { PresentThread(token); });
    }
}
#else
PresentManager::PresentManager(const vk::Instance& instance_,
                               const Device& device_,
                               MemoryAllocator& memory_allocator_,
                               Scheduler& scheduler_,
                               const FrontPresentHooks& hooks_)
    : instance{instance_}
    , device{device_}
    , memory_allocator{memory_allocator_}
    , scheduler{scheduler_}
    , hooks{hooks_}
    , virtual_swapchain{hooks}
{
    image_count = std::min<size_t>(virtual_swapchain.GetImageCount(), MAX_FRAMES_IN_FLIGHT);
    swapchain_image_count = virtual_swapchain.GetImageCount();
    swapchain_image_format = virtual_swapchain.GetImageFormat();
    blit_supported = false;
    storage_supported = false;
    use_present_thread = false;

    PresentHooks().on_frame_returned = [this](u32 frame_id) { OnFrameReturned(frame_id); };

    // Device creation already rejects a device without an exportable SYNC_FD fence; this check is
    // only a last-resort guard. The split present path carries the completion fence to the frontend,
    // never a semaphore fd.
    if (!device.HasFenceSyncFd()) {
        SPLIT_ERROR("fatal: device has no exportable SYNC_FD completion fence");
        std::abort();
    }

    VkExportFenceCreateInfo fence_export_info{
        .sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,
        .pNext = nullptr,
        .handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkFenceCreateInfo fence_ci{
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = &fence_export_info,
        .flags = 0,
    };
    frames.resize(image_count);
    inflight_ids.resize(image_count);
    for (u32 i = 0; i < frames.size(); i++) {
        Frame& frame = frames[i];
        frame.index = i;
        frame.render_ready = device.GetLogical().CreateSemaphore();
        frame.present_done = device.GetLogical().CreateFence(fence_ci);
        frame.storage_capable = false;
        free_queue.push_back(&frame);
    }
}
#endif

PresentManager::~PresentManager() = default;

Frame* PresentManager::GetRenderFrame() {

    // Wait for free presentation frames
    std::unique_lock lock{free_mutex};
    free_cv.wait(lock, [this] { return !free_queue.empty(); });

    // Take the frame from the queue
    Frame* frame = free_queue.front();
    free_queue.pop_front();

#if defined(__ANDROID__)
    // This slot's previous frame has been returned, so reset the pool fence before the upcoming
    // submit. Only reset when it still reports signaled; exporting the SYNC_FD consumes the signal
    // payload, in which case the fence is already back to unsignaled and a reset would be a no-op.
    if (frame->present_done) {
        VkFence slot_fence = *frame->present_done;
        const vk::DeviceDispatch& reset_dld = device.GetDispatchLoader();
        if (reset_dld.vkGetFenceStatus(*device.GetLogical(), slot_fence) == VK_SUCCESS) {
            reset_dld.vkResetFences(*device.GetLogical(), 1, &slot_fence);
        }
    }

    // The frame is only handed out again after the frontend returned it, so refresh the render
    // semaphore for the upcoming scheduler flush.
    frame->render_ready = device.GetLogical().CreateSemaphore();
    if (frame->needs_acquire) {
        // Take the shared buffer back from the foreign queue family: the
        // frontend released it there after presenting.
        scheduler.Record([this, frame](vk::CommandBuffer cmdbuf) {
            const std::array acquire{
                VkImageMemoryBarrier{
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .pNext = nullptr,
                    .srcAccessMask = 0,
                    .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                    .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
                    .dstQueueFamilyIndex = device.GetGraphicsFamily(),
                    .image = frame->ahb_image,
                    .subresourceRange{
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .baseMipLevel = 0,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = VK_REMAINING_ARRAY_LAYERS,
                    },
                },
            };
            cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, {}, {}, {},
                                   acquire);
        });
        frame->needs_acquire = false;
    }
#else
    // Wait for the presentation to be finished so all frame resources are free
    frame->present_done.Wait();
    frame->present_done.Reset();
#endif

    return frame;
}

void PresentManager::Present(Frame* frame) {
#if defined(__ANDROID__)
    PublishFrame(frame);
#else
    if (use_present_thread) {
        scheduler.Record([this, frame](vk::CommandBuffer) {
            std::unique_lock lock{queue_mutex};
            present_queue.push_back(frame);
            frame_cv.notify_one();
        });
    } else {
        scheduler.WaitWorker();
        CopyToSwapchain(frame);
        free_queue.push_back(frame);
    }
#endif
}

size_t PresentManager::MaxExtraFrames() const {
    return image_count - 1;
}

bool PresentManager::NeedsStorage(const Frame* frame, bool required) const {
    return required && frame->storage_capable && !frame->storage_view;
}

void PresentManager::RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                                   VkRenderPass rd, bool storage) {
#if defined(__ANDROID__)
    RecreateFrameAhb(frame, width, height, image_view_format, rd);
#else
    auto& dld = device.GetLogical();

    frame->width = width;
    frame->height = height;

    const bool with_storage = storage && frame->storage_capable;
    VkImageUsageFlags storage_usage = 0;
    if (with_storage) {
        storage_usage = VK_IMAGE_USAGE_STORAGE_BIT;
    }

    frame->image = memory_allocator.CreateImage({
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = swapchain.GetImageFormat(),
        .extent =
            {
                .width = width,
                .height = height,
                .depth = 1,
            },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | storage_usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    });

    frame->image_view = dld.CreateImageView({
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .image = *frame->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = image_view_format,
        .components =
            {
                .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                .a = VK_COMPONENT_SWIZZLE_IDENTITY,
            },
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
    });

    frame->storage_view = vk::ImageView{};
    if (with_storage) {
        frame->storage_view = dld.CreateImageView({
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .image = *frame->image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = swapchain.GetImageFormat(),
            .components =
                {
                    .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                    .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                    .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                    .a = VK_COMPONENT_SWIZZLE_IDENTITY,
                },
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
        });
    }

    const VkImageView image_view{*frame->image_view};
    frame->framebuffer = dld.CreateFramebuffer({
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .renderPass = rd,
        .attachmentCount = 1,
        .pAttachments = &image_view,
        .width = width,
        .height = height,
        .layers = 1,
    });
#endif
}

void PresentManager::WaitPresent() {
#if defined(__ANDROID__)
    WaitAllFrames();
    return;
#endif
    if (!use_present_thread) {
        return;
    }

    // Wait for the present queue to be empty
    {
        std::unique_lock queue_lock{queue_mutex};
        frame_cv.wait(queue_lock, [this] { return present_queue.empty(); });
    }

    // The above condition will be satisfied when the last frame is taken from the queue.
    // To ensure that frame has been presented as well take hold of the swapchain
    // mutex.
    std::scoped_lock swapchain_lock{swapchain_mutex};
}

#if !defined(__ANDROID__)
void PresentManager::PresentThread(std::stop_token token) {
    Common::SetCurrentThreadName("VulkanPresent");
    Common::SetCurrentThreadPriority(Common::ThreadPriority::High);
    Common::SetCurrentThreadToPerformanceCores();
    while (!token.stop_requested()) {
        std::unique_lock lock{queue_mutex};
        // Wait for presentation frames
        frame_cv.wait(lock, token, [this] { return !present_queue.empty(); });
        if (!token.stop_requested()) {
            // Take the frame and notify anyone waiting
            Frame* frame = present_queue.front();
            present_queue.pop_front();
            frame_cv.notify_one();

            // By exchanging the lock ownership we take the swapchain lock
            // before the queue lock goes out of scope. This way the swapchain
            // lock in WaitPresent is guaranteed to occur after here.
            void(std::exchange(lock, std::unique_lock{swapchain_mutex}));
            CopyToSwapchain(frame);

            // Free the frame for reuse
            std::scoped_lock fl{free_mutex};
            free_queue.push_back(frame);
            free_cv.notify_one();
        }
    }
}

void PresentManager::RecreateSwapchain(Frame* frame) {
    swapchain.Create(*surface, frame->width, frame->height); // Pass raw pointer
    SetImageCount();
}
#endif

void PresentManager::SetImageCount() {
#if defined(__ANDROID__)
    image_count = std::min<size_t>(virtual_swapchain.GetImageCount(), MAX_FRAMES_IN_FLIGHT);
    swapchain_image_count = virtual_swapchain.GetImageCount();
    swapchain_image_format = virtual_swapchain.GetImageFormat();
    return;
#else
    // We cannot have more than 7 images in flight at any given time.
    // FRAMES_IN_FLIGHT is 8, and the cache TICKS_TO_DESTROY is 8.
    // Mali drivers will give us 6.
#ifdef HAS_LSFG
    const size_t generations = Settings::FrameGenMaxGenerations();
    const size_t queued_composites = Settings::values.frame_gen_queue_target.GetValue() + 1;
    image_count =
        std::clamp<size_t>((generations + 1) * queued_composites, swapchain.GetImageCount(),
                           MAX_FRAMES_IN_FLIGHT);
#else
    image_count = std::min<size_t>(swapchain.GetImageCount(), MAX_FRAMES_IN_FLIGHT);
#endif
    swapchain_image_count = swapchain.GetImageCount();
    swapchain_image_format = swapchain.GetImageFormat();
#endif
}

void PresentManager::DiscardFrame(Frame* frame) {
    static constexpr VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    const VkSemaphore render_ready = *frame->render_ready;
    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 1U,
        .pWaitSemaphores = &render_ready,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 0U,
        .pCommandBuffers = nullptr,
        .signalSemaphoreCount = 0U,
        .pSignalSemaphores = nullptr,
    };

    std::scoped_lock submit_lock{scheduler.submit_mutex};
    void(device.GetGraphicsQueue().Submit(submit_info, *frame->present_done));
}

#if !defined(__ANDROID__)
void PresentManager::CopyToSwapchain(Frame* frame) {
    bool requires_recreation = false;

    for (u32 attempt = 0; attempt < MAX_PRESENT_ATTEMPTS; ++attempt) {
        try {
            // Recreate surface and swapchain if needed.
            if (requires_recreation) {
#ifdef __ANDROID__
                surface = CreateSurface(instance, render_window.GetWindowInfo());
#endif
                RecreateSwapchain(frame);
            }

            // Draw to swapchain.
            return CopyToSwapchainImpl(frame);
        } catch (const vk::Exception& except) {
            if (except.GetResult() != VK_ERROR_SURFACE_LOST_KHR) {
                throw;
            }

            requires_recreation = true;
        }
    }

    DiscardFrame(frame);
}

void PresentManager::CopyToSwapchainImpl(Frame* frame) {

    // If the size of the incoming frames has changed, recreate the swapchain
    // to account for that.
    const bool is_suboptimal = swapchain.NeedsRecreation();
    const bool size_changed =
        swapchain.GetWidth() != frame->width || swapchain.GetHeight() != frame->height;
    if (is_suboptimal || size_changed) {
        RecreateSwapchain(frame);
    }

    while (swapchain.AcquireNextImage()) {
        RecreateSwapchain(frame);
    }

    const vk::CommandBuffer cmdbuf{frame->cmdbuf};
    cmdbuf.Begin({
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    });

    const VkImage image{swapchain.CurrentImage()};
    const VkExtent2D extent = swapchain.GetExtent();
    const std::array pre_barriers{
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = *frame->image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
    };
    const std::array post_barriers{
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = *frame->image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
    };

    cmdbuf.PipelineBarrier(vk::PIPELINE_STAGE_GRAPHICS_COMPUTE_TRANSFER, VK_PIPELINE_STAGE_TRANSFER_BIT, {},
                           {}, {}, pre_barriers);

    if (blit_supported) {
        cmdbuf.BlitImage(*frame->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         MakeImageBlit(frame->width, frame->height, extent.width, extent.height),
                         VK_FILTER_LINEAR);
    } else {
        cmdbuf.CopyImage(*frame->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         MakeImageCopy(frame->width, frame->height, extent.width, extent.height));
    }

    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, {},
                           {}, {}, post_barriers);

    cmdbuf.End();

    const VkSemaphore present_semaphore = swapchain.CurrentPresentSemaphore();
    const VkSemaphore render_semaphore = swapchain.CurrentRenderSemaphore();
    const std::array wait_semaphores = {present_semaphore, *frame->render_ready};

    static constexpr std::array<VkPipelineStageFlags, 2> wait_stage_masks{
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
    };

    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 2U,
        .pWaitSemaphores = wait_semaphores.data(),
        .pWaitDstStageMask = wait_stage_masks.data(),
        .commandBufferCount = 1,
        .pCommandBuffers = cmdbuf.address(),
        .signalSemaphoreCount = 1U,
        .pSignalSemaphores = &render_semaphore,
    };

    // Submit the image copy/blit to the swapchain
    {
        std::scoped_lock submit_lock{scheduler.submit_mutex};
        switch (const VkResult result =
                    device.GetGraphicsQueue().Submit(submit_info, *frame->present_done)) {
        case VK_SUCCESS:
            break;
        case VK_ERROR_DEVICE_LOST:
            device.ReportLoss();
            [[fallthrough]];
        default:
            vk::Check(result);
            break;
        }
    }

    // Present
    swapchain.Present(render_semaphore);
}
#endif

#if defined(__ANDROID__)
VkFormat PresentManager::FrameViewFormat() const {
    return virtual_swapchain.GetImageViewFormat();
}

void PresentManager::OnFrameReturned(u32 frame_id) {
    std::scoped_lock lock{free_mutex};
    for (u32 i = 0; i < inflight_ids.size(); ++i) {
        if (inflight_ids[i] != frame_id) {
            continue;
        }
        inflight_ids[i] = 0;
        Frame* frame = &frames[i];
        free_queue.push_back(frame);
        free_cv.notify_one();
        return;
    }
    LOG_WARNING(Render_Vulkan, "Returned unknown present frame id {}", frame_id);
}

void PresentManager::WaitAllFrames() {
    DrainPendingPresents(true);
    std::unique_lock lock{free_mutex};
    free_cv.wait(lock, [this] {
        return std::all_of(inflight_ids.begin(), inflight_ids.end(),
                           [](u32 id) { return id == 0; });
    });
}

void PresentManager::PublishFrame(Frame* frame) {
    const u32 frame_id = next_frame_id++;
    {
        std::scoped_lock lock{free_mutex};
        inflight_ids[frame->index] = frame_id;
    }

    // Hand the buffer to the foreign queue family so the frontend can acquire
    // it, then flush that chunk with the completion fence handed to the frontend.
    scheduler.Record([this, frame](vk::CommandBuffer cmdbuf) {
        const std::array release{
            VkImageMemoryBarrier{
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask =
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = 0,
                .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = device.GetGraphicsFamily(),
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
                .image = frame->ahb_image,
                .subresourceRange{
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = VK_REMAINING_ARRAY_LAYERS,
                },
            },
        };
        cmdbuf.PipelineBarrier(
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, {}, {}, {}, release);
    });

    VkFence fence = *frame->present_done;
    // The pool fence was reset when this slot was handed back out in GetRenderFrame.
    frame->needs_acquire = true;

    // Wait on the render-completion semaphore the renderer flushed the frame with, so the release
    // barrier is ordered after the rendering even though it lands in this second submission.
    {
        ScopedAndroidPresentFence fence_scope{fence};
        scheduler.Flush({}, *frame->render_ready);
    }
    pending_presents.push_back(PendingPresent{
        .frame_id = frame_id,
        .frame_index = frame->index,
        .fence = fence,
    });
    DrainPendingPresents(false);
}

void PresentManager::DrainPendingPresents(bool force) {
    const vk::DeviceDispatch& dld = device.GetDispatchLoader();
    const auto get_fd = reinterpret_cast<PFN_vkGetFenceFdKHR>(
        dld.vkGetDeviceProcAddr(*device.GetLogical(), "vkGetFenceFdKHR"));
    if (get_fd == nullptr) {
        SPLIT_ERROR("backend: vkGetFenceFdKHR is not available");
        return;
    }

    while (!pending_presents.empty()) {
        const PendingPresent& pending = pending_presents.front();

        // Readiness is judged from the external fence itself. The master semaphore tick does not
        // advance on non-timeline devices, so the drain must not rely on IsFree/Wait.
        VkResult fence_status = dld.vkGetFenceStatus(*device.GetLogical(), pending.fence);
        u32 fence_wait_spins = 0;
        if (fence_status != VK_SUCCESS) {
            // The deferred window keeps ahead of the GPU; hold the frame back until the queue is
            // full.
            if (!force && pending_presents.size() < PRESENT_DEFERRED_FRAMES) {
                break;
            }
            // Bounded wait: a handful of 1ms vkWaitForFences rounds; on timeout report the failure
            // and return the slot to the caller.
            while (fence_status != VK_SUCCESS && fence_wait_spins < 50) {
                fence_status = dld.vkWaitForFences(*device.GetLogical(), 1, &pending.fence,
                                                   VK_TRUE, 1'000'000);
                ++fence_wait_spins;
                if (fence_status == VK_TIMEOUT) {
                    fence_status = dld.vkGetFenceStatus(*device.GetLogical(), pending.fence);
                }
            }
        }
        if (fence_status != VK_SUCCESS) {
            SPLIT_ERROR("backend: fence not ready for frame %u status %d spins %u",
                        pending.frame_id, static_cast<int>(fence_status), fence_wait_spins);
            if (hooks.on_frame_returned) {
                hooks.on_frame_returned(pending.frame_id);
            }
            pending_presents.erase(pending_presents.begin());
            continue;
        }

        const VkFenceGetFdInfoKHR fd_info{
            .sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
            .pNext = nullptr,
            .fence = pending.fence,
            .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        int fence_fd = -1;
        const VkResult result = get_fd(*device.GetLogical(), &fd_info, &fence_fd);
        if (result != VK_SUCCESS) {
            LOG_CRITICAL(Render_Vulkan, "Failed to export the present fence ({})",
                         static_cast<int>(result));
            if (hooks.on_frame_returned) {
                hooks.on_frame_returned(pending.frame_id);
            }
        } else if (hooks.on_frame_ready) {
            hooks.on_frame_ready(pending.frame_id, pending.frame_index, fence_fd);
        }
        pending_presents.erase(pending_presents.begin());
    }
}

void PresentManager::DestroyFrameAhb(Frame* frame) {
    const vk::DeviceDispatch& dld = device.GetDispatchLoader();
    frame->framebuffer.reset();
    frame->image_view.reset();
    frame->storage_view.reset();
    if (frame->ahb_image != VkImage{}) {
        dld.vkDestroyImage(*device.GetLogical(), frame->ahb_image, nullptr);
        frame->ahb_image = VkImage{};
    }
    if (frame->ahb_memory != VkDeviceMemory{}) {
        device.GetDispatchLoader().vkFreeMemory(*device.GetLogical(), frame->ahb_memory, nullptr);
        frame->ahb_memory = VkDeviceMemory{};
    }
    if (frame->ahb != nullptr) {
        AHardwareBuffer_release(static_cast<AHardwareBuffer*>(frame->ahb));
        frame->ahb = nullptr;
    }
}

void PresentManager::RecreateFrameAhb(Frame* frame, u32 width, u32 height,
                                      VkFormat image_view_format, VkRenderPass rd) {
    DestroyFrameAhb(frame);

    frame->width = width;
    frame->height = height;

    AHardwareBuffer_Desc desc{};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    desc.stride = 0;

    AHardwareBuffer* ahb = nullptr;
    if (AHardwareBuffer_allocate(&desc, &ahb) != 0 || ahb == nullptr) {
        LOG_CRITICAL(Render_Vulkan, "Failed to allocate a {}x{} present AHardwareBuffer", width,
                     height);
        throw vk::Exception(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    }
    frame->ahb = ahb;

    const auto& logical = device.GetLogical();
    const vk::DeviceDispatch& dld = device.GetDispatchLoader();
    const VkDevice device_handle = *logical;

    const auto get_props = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        dld.vkGetDeviceProcAddr(device_handle, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (get_props == nullptr) {
        LOG_CRITICAL(Render_Vulkan, "vkGetAndroidHardwareBufferPropertiesANDROID is missing");
        throw vk::Exception(VK_ERROR_EXTENSION_NOT_PRESENT);
    }

    VkAndroidHardwareBufferFormatPropertiesANDROID format_props{
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
        .pNext = nullptr,
    };
    VkAndroidHardwareBufferPropertiesANDROID props{
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = &format_props,
    };
    vk::Check(get_props(device_handle, ahb, &props));
    if (format_props.format != VK_FORMAT_R8G8B8A8_UNORM) {
        LOG_CRITICAL(Render_Vulkan, "AHardwareBuffer format {} is not R8G8B8A8_UNORM",
                     static_cast<int>(format_props.format));
        throw vk::Exception(VK_ERROR_FORMAT_NOT_SUPPORTED);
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
        .extent =
            {
                .width = width,
                .height = height,
                .depth = 1,
            },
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
    VkImage image_handle{};
    vk::Check(dld.vkCreateImage(device_handle, &image_ci, nullptr, &image_handle));
    frame->ahb_image = image_handle;

    const VkImportAndroidHardwareBufferInfoANDROID import_info{
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .pNext = nullptr,
        .buffer = ahb,
    };
    u32 memory_type_index = 0;
    while (memory_type_index < 32 && (props.memoryTypeBits & (1U << memory_type_index)) == 0) {
        ++memory_type_index;
    }
    const VkMemoryAllocateInfo alloc_info{
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import_info,
        .allocationSize = props.allocationSize,
        .memoryTypeIndex = memory_type_index,
    };
    vk::Check(dld.vkAllocateMemory(device_handle, &alloc_info, nullptr, &frame->ahb_memory));
    vk::Check(dld.vkBindImageMemory(device_handle, image_handle, frame->ahb_memory, 0));

    frame->image_view = CreateWrappedImageView(device, image_handle, image_view_format);
    frame->storage_view = vk::ImageView{};
    frame->storage_capable = false;

    const VkImageView image_view{*frame->image_view};
    frame->framebuffer = logical.CreateFramebuffer(VkFramebufferCreateInfo{
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .renderPass = rd,
        .attachmentCount = 1,
        .pAttachments = &image_view,
        .width = width,
        .height = height,
        .layers = 1,
    });

    if (hooks.on_frame_created) {
        hooks.on_frame_created(frame->index, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                               static_cast<void*>(ahb));
    }
}
#endif

} // namespace Vulkan
