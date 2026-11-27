// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <vector>

#include "common/frontend/framebuffer_layout.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;

/// LibretroDroid-style immersive background: temporal blend, separable blur, edge-extended fill.
class ImmersiveBackgroundPass {
public:
    static constexpr u32 DownscaleWidth = 8;
    static constexpr u32 DownscaleHeight = 8;
    /// Lemuroid uses 0.05 (smoother); higher value tracks game color faster in letterbox bars.
    static constexpr f32 BlendFactor = 0.20F;
    static constexpr u32 BlurSkipUpdate = 2;

    ImmersiveBackgroundPass(const Device& device, MemoryAllocator& memory_allocator);
    ~ImmersiveBackgroundPass();

    void EnsureImageResources(const Device& device, size_t swapchain_image_count);

    void EnsureSwapchainDisplayPipeline(const Device& device, VkRenderPass swapchain_pass);

    /// Temporal blend + separable blur. Call outside the swapchain render pass.
    void RecordOffscreenPasses(const Device& device, vk::CommandBuffer& cmdbuf, size_t image_index,
                               VkImageView game_view, VkSampler game_sampler);

    /// Updates display sampler binding (blurred chain or direct game texture). Call on CPU each frame.
    void PrepareSwapchainBackground(const Device& device, size_t image_index, VkImageView game_view,
                                    VkSampler game_sampler);

    /// Edge-extended fullscreen background inside an active swapchain render pass.
    void RecordSwapchainBackground(vk::CommandBuffer& cmdbuf, size_t image_index,
                                   const Layout::FramebufferLayout& layout);

    [[nodiscard]] bool UsesBlurredBackground(size_t image_index) const;

private:
    enum class Stage : size_t {
        BlendA = 0,
        BlendB,
        BlurHorizontal,
        BlurVertical,
        Count,
    };

    void CreateStaticResources(const Device& device);
    void CreatePipelines(const Device& device);

    void UpdateBlendDescriptors(const Device& device, size_t image_index, VkImageView game_view,
                                VkSampler game_sampler);
    void UpdateBlurDescriptor(const Device& device, VkDescriptorSet set, VkImageView view,
                              VkSampler sampler);
    void UpdateDisplayDescriptor(const Device& device, size_t image_index);
    void UpdateDirectDisplayDescriptor(const Device& device, size_t image_index, VkImageView game_view,
                                       VkSampler game_sampler);

    MemoryAllocator& memory_allocator;

    const VkExtent2D downscale_extent{DownscaleWidth, DownscaleHeight};
    static constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

    vk::Sampler linear_sampler;
    vk::Sampler mirrored_sampler;
    vk::ShaderModule fullscreen_vert;
    vk::ShaderModule blend_frag;
    vk::ShaderModule blur_frag;
    vk::ShaderModule display_frag;

    vk::RenderPass offscreen_render_pass;
    VkRenderPass cached_swapchain_pass = VK_NULL_HANDLE;
    bool swapchain_pipelines_ready = false;

    vk::DescriptorSetLayout single_texture_layout;
    vk::DescriptorSetLayout dual_texture_layout;
    vk::DescriptorPool descriptor_pool;

    vk::PipelineLayout blend_pipeline_layout;
    vk::PipelineLayout blur_pipeline_layout;
    vk::PipelineLayout display_pipeline_layout;

    vk::Pipeline blend_pipeline;
    vk::Pipeline blur_pipeline;
    vk::Pipeline display_pipeline;

    struct PerImage {
        std::array<vk::Image, static_cast<size_t>(Stage::Count)> images;
        std::array<vk::ImageView, static_cast<size_t>(Stage::Count)> views;
        std::array<vk::Framebuffer, static_cast<size_t>(Stage::Count)> framebuffers;
        vk::DescriptorSets blend_descriptor_sets;
        vk::DescriptorSets blur_h_descriptor_sets;
        vk::DescriptorSets blur_v_descriptor_sets;
        vk::DescriptorSets display_descriptor_sets;
        u32 blend_write_index = 0;
        u32 frame_counter = 0;
        bool blurred_background_ready = false;
        bool use_blurred_display = false;
    };

    std::vector<PerImage> per_image;
    size_t image_count = 0;
};

} // namespace Vulkan