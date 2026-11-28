// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <vector>

#include "common/frontend/framebuffer_layout.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;
class Scheduler;

/// Post-processes the layer texture into a full-window background image (safe for present).
class ImmersivePostPass {
public:
    ImmersivePostPass(const Device& device, MemoryAllocator& memory_allocator, size_t image_count);
    ~ImmersivePostPass();

    VkImageView Draw(const Device& device, Scheduler& scheduler, size_t image_index, VkImage source_image,
                     VkImageView source_image_view, const Layout::FramebufferLayout& layout);

    [[nodiscard]] VkImageView GetOutputView(size_t image_index) const;

private:
    void EnsureResources(const Device& device, VkExtent2D extent);

    MemoryAllocator& memory_allocator;
    const size_t image_count;

    VkExtent2D extent{};
    bool resources_ready = false;

    vk::Sampler sampler;
    vk::ShaderModule vertex_shader;
    vk::ShaderModule fragment_shader;
    vk::RenderPass render_pass;
    vk::DescriptorSetLayout descriptor_set_layout;
    vk::DescriptorPool descriptor_pool;
    vk::PipelineLayout pipeline_layout;
    vk::Pipeline pipeline;

    struct PerImage {
        vk::Image image;
        vk::ImageView view;
        vk::Framebuffer framebuffer;
        vk::DescriptorSets descriptor_sets;
    };
    std::vector<PerImage> per_image;
    std::vector<VkImageView> output_views;
};

} // namespace Vulkan