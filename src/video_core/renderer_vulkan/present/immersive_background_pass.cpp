// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_core/renderer_vulkan/present/immersive_background_pass.h"

#include "video_core/host_shaders/vulkan_fidelityfx_fsr_vert_spv.h"
#include "video_core/host_shaders/vulkan_immersive_blend_frag_spv.h"
#include "video_core/host_shaders/vulkan_immersive_blur_frag_spv.h"
#include "video_core/host_shaders/vulkan_immersive_display_frag_spv.h"
#include "video_core/renderer_vulkan/present/util.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {
namespace {

struct BlendPushConstants {
    f32 blend_factor;
};

struct BlurPushConstants {
    f32 direction[2];
};

struct DisplayPushConstants {
    f32 foreground_bounds[4];
};

std::array<f32, 4> ComputeForegroundBounds(const Layout::FramebufferLayout& layout) {
    const f32 inv_w = 1.0f / static_cast<f32>(layout.width);
    const f32 inv_h = 1.0f / static_cast<f32>(layout.height);
    return {
        static_cast<f32>(layout.screen.left) * inv_w,
        static_cast<f32>(layout.screen.top) * inv_h,
        static_cast<f32>(layout.screen.right) * inv_w,
        static_cast<f32>(layout.screen.bottom) * inv_h,
    };
}

vk::PipelineLayout CreatePipelineLayoutWithPush(const Device& device, vk::DescriptorSetLayout& layout,
                                                u32 push_size) {
    const VkPushConstantRange range{
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = push_size,
    };
    return device.GetLogical().CreatePipelineLayout(VkPipelineLayoutCreateInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    });
}

vk::Sampler CreateMirroredLinearSampler(const Device& device) {
    return device.GetLogical().CreateSampler(VkSamplerCreateInfo{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
    });
}

} // namespace

ImmersiveBackgroundPass::ImmersiveBackgroundPass(const Device& device, MemoryAllocator& memory_allocator_)
    : memory_allocator(memory_allocator_) {
    CreateStaticResources(device);
    CreatePipelines(device);
}

ImmersiveBackgroundPass::~ImmersiveBackgroundPass() = default;

void ImmersiveBackgroundPass::CreateStaticResources(const Device& device) {
    linear_sampler = CreateBilinearSampler(device);
    mirrored_sampler = CreateMirroredLinearSampler(device);

    fullscreen_vert = BuildShader(device, VULKAN_FIDELITYFX_FSR_VERT_SPV);
    blend_frag = BuildShader(device, VULKAN_IMMERSIVE_BLEND_FRAG_SPV);
    blur_frag = BuildShader(device, VULKAN_IMMERSIVE_BLUR_FRAG_SPV);
    display_frag = BuildShader(device, VULKAN_IMMERSIVE_DISPLAY_FRAG_SPV);

    offscreen_render_pass = CreateWrappedRenderPass(device, kFormat);

    single_texture_layout =
        CreateWrappedDescriptorSetLayout(device, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER});
    dual_texture_layout = CreateWrappedDescriptorSetLayout(
        device, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER});

    blend_pipeline_layout =
        CreatePipelineLayoutWithPush(device, dual_texture_layout, sizeof(BlendPushConstants));
    blur_pipeline_layout =
        CreatePipelineLayoutWithPush(device, single_texture_layout, sizeof(BlurPushConstants));
    display_pipeline_layout =
        CreatePipelineLayoutWithPush(device, single_texture_layout, sizeof(DisplayPushConstants));
}

void ImmersiveBackgroundPass::CreatePipelines(const Device& device) {
    blend_pipeline = CreateWrappedPipeline(device, offscreen_render_pass, blend_pipeline_layout,
                                           std::tie(fullscreen_vert, blend_frag));
    blur_pipeline = CreateWrappedPipeline(device, offscreen_render_pass, blur_pipeline_layout,
                                          std::tie(fullscreen_vert, blur_frag));
}

void ImmersiveBackgroundPass::EnsureSwapchainDisplayPipeline(const Device& device,
                                                             VkRenderPass swapchain_pass) {
    if (swapchain_pipelines_ready && cached_swapchain_pass == swapchain_pass) {
        return;
    }
    cached_swapchain_pass = swapchain_pass;
    display_pipeline =
        CreateWrappedPipeline(device, cached_swapchain_pass, display_pipeline_layout,
                              std::tie(fullscreen_vert, display_frag));
    swapchain_pipelines_ready = true;
}

void ImmersiveBackgroundPass::EnsureImageResources(const Device& device, size_t swapchain_image_count) {
    if (image_count == swapchain_image_count && !per_image.empty()) {
        return;
    }

    image_count = swapchain_image_count;
    per_image.clear();
    per_image.resize(image_count);

    descriptor_pool = CreateWrappedDescriptorPool(device, image_count, image_count,
                                                  {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER});

    const std::vector single_layouts(1, *single_texture_layout);

    for (auto& entry : per_image) {
        entry.display_descriptor_sets = CreateWrappedDescriptorSets(descriptor_pool, single_layouts);
        entry.blend_write_index = 0;
        entry.frame_counter = 0;
        entry.blurred_background_ready = false;
        entry.use_blurred_display = false;
    }
}

bool ImmersiveBackgroundPass::UsesBlurredBackground(size_t image_index) const {
    return image_index < per_image.size() && per_image[image_index].use_blurred_display;
}

void ImmersiveBackgroundPass::PrepareSwapchainBackground(const Device& device, size_t image_index,
                                                         VkImageView game_view,
                                                         VkSampler game_sampler) {
    if (per_image.empty() || image_index >= per_image.size() || game_view == VK_NULL_HANDLE) {
        return;
    }
    // Lemuroid-style safe path: edge-extend shader samples full-res game frame (not 8x8 blur).
    UpdateDirectDisplayDescriptor(device, image_index, game_view, game_sampler);
}

void ImmersiveBackgroundPass::UpdateDirectDisplayDescriptor(const Device& device, size_t image_index,
                                                            VkImageView game_view,
                                                            VkSampler game_sampler) {
    auto& entry = per_image[image_index];
    if (entry.display_descriptor_sets.size() == 0) {
        return;
    }
    std::vector<VkDescriptorImageInfo> image_infos;
    image_infos.reserve(1);
    VkWriteDescriptorSet write = CreateWriteDescriptorSet(image_infos, *mirrored_sampler, game_view,
                                                          entry.display_descriptor_sets[0], 0);
    device.GetLogical().UpdateDescriptorSets({write}, {});
}

void ImmersiveBackgroundPass::UpdateBlendDescriptors(const Device& device, size_t image_index,
                                                     VkImageView game_view, VkSampler game_sampler) {
    auto& entry = per_image[image_index];
    if (entry.blend_descriptor_sets.size() == 0) {
        return;
    }
    const u32 write_index = entry.blend_write_index;
    const u32 read_index = (write_index + 1) % 2;

    const Stage read_stage = read_index == 0 ? Stage::BlendA : Stage::BlendB;
    const bool first_temporal_frame = entry.frame_counter == 1;
    const VkImageView history_view =
        first_temporal_frame
            ? game_view
            : static_cast<VkImageView>(*entry.views[static_cast<size_t>(read_stage)]);

    std::vector<VkDescriptorImageInfo> image_infos;
    image_infos.reserve(2);
    std::array writes{
        CreateWriteDescriptorSet(image_infos, game_sampler, game_view,
                                 entry.blend_descriptor_sets[0], 0),
        CreateWriteDescriptorSet(image_infos, *linear_sampler, history_view,
                                 entry.blend_descriptor_sets[0], 1),
    };
    device.GetLogical().UpdateDescriptorSets(writes, {});
}

void ImmersiveBackgroundPass::UpdateBlurDescriptor(const Device& device, VkDescriptorSet set,
                                                   VkImageView view, VkSampler sampler) {
    if (set == VK_NULL_HANDLE) {
        return;
    }
    std::vector<VkDescriptorImageInfo> image_infos;
    image_infos.reserve(1);
    VkWriteDescriptorSet write = CreateWriteDescriptorSet(image_infos, sampler, view, set, 0);
    device.GetLogical().UpdateDescriptorSets({write}, {});
}

void ImmersiveBackgroundPass::UpdateDisplayDescriptor(const Device& device, size_t image_index) {
    auto& entry = per_image[image_index];
    if (entry.display_descriptor_sets.size() == 0) {
        return;
    }
    std::vector<VkDescriptorImageInfo> image_infos;
    image_infos.reserve(1);
    VkWriteDescriptorSet write = CreateWriteDescriptorSet(
        image_infos, *mirrored_sampler, *entry.views[static_cast<size_t>(Stage::BlurVertical)],
        entry.display_descriptor_sets[0], 0);
    device.GetLogical().UpdateDescriptorSets({write}, {});
}

void ImmersiveBackgroundPass::RecordOffscreenPasses(const Device& device, vk::CommandBuffer& cmdbuf,
                                                    size_t image_index, VkImageView game_view,
                                                    VkSampler game_sampler) {
    if (per_image.empty() || image_index >= per_image.size() || game_view == VK_NULL_HANDLE) {
        return;
    }

    auto& entry = per_image[image_index];
    entry.frame_counter++;

    const bool update_blur =
        entry.frame_counter == 1 || (entry.frame_counter % BlurSkipUpdate) == 0;

    if (!update_blur) {
        return;
    }

    UpdateBlendDescriptors(device, image_index, game_view, game_sampler);

    const Stage write_stage = entry.blend_write_index == 0 ? Stage::BlendA : Stage::BlendB;
    const BlendPushConstants blend_pc{.blend_factor = BlendFactor};

    BeginRenderPass(cmdbuf, *offscreen_render_pass, *entry.framebuffers[static_cast<size_t>(write_stage)],
                    downscale_extent);
    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, *blend_pipeline);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *blend_pipeline_layout, 0,
                              entry.blend_descriptor_sets[0], {});
    cmdbuf.PushConstants(*blend_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, blend_pc);
    cmdbuf.Draw(3, 1, 0, 0);
    cmdbuf.EndRenderPass();

    UpdateBlurDescriptor(device, entry.blur_h_descriptor_sets[0], *entry.views[static_cast<size_t>(write_stage)],
                         *linear_sampler);

    const BlurPushConstants blur_h{
        .direction = {1.0f / static_cast<f32>(DownscaleWidth), 0.0f},
    };
    BeginRenderPass(cmdbuf, *offscreen_render_pass,
                    *entry.framebuffers[static_cast<size_t>(Stage::BlurHorizontal)], downscale_extent);
    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, *blur_pipeline);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *blur_pipeline_layout, 0,
                              entry.blur_h_descriptor_sets[0], {});
    cmdbuf.PushConstants(*blur_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, blur_h);
    cmdbuf.Draw(3, 1, 0, 0);
    cmdbuf.EndRenderPass();

    UpdateBlurDescriptor(device, entry.blur_v_descriptor_sets[0],
                         *entry.views[static_cast<size_t>(Stage::BlurHorizontal)], *linear_sampler);

    const BlurPushConstants blur_v{
        .direction = {0.0f, 1.0f / static_cast<f32>(DownscaleHeight)},
    };
    BeginRenderPass(cmdbuf, *offscreen_render_pass,
                    *entry.framebuffers[static_cast<size_t>(Stage::BlurVertical)], downscale_extent);
    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, *blur_pipeline);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *blur_pipeline_layout, 0,
                              entry.blur_v_descriptor_sets[0], {});
    cmdbuf.PushConstants(*blur_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, blur_v);
    cmdbuf.Draw(3, 1, 0, 0);
    cmdbuf.EndRenderPass();

    UpdateDisplayDescriptor(device, image_index);
    entry.blend_write_index = (entry.blend_write_index + 1) % 2;
    entry.blurred_background_ready = entry.display_descriptor_sets.size() > 0;
    entry.use_blurred_display = entry.blurred_background_ready;
}

void ImmersiveBackgroundPass::RecordSwapchainBackground(vk::CommandBuffer& cmdbuf, size_t image_index,
                                                        const Layout::FramebufferLayout& layout) {
    if (per_image.empty() || image_index >= per_image.size() ||
        !swapchain_pipelines_ready || !display_pipeline ||
        per_image[image_index].display_descriptor_sets.size() == 0) {
        return;
    }

    auto bounds = ComputeForegroundBounds(layout);
    const f32 min_extent = 1.0f / 65536.0f;
    if (std::abs(bounds[2] - bounds[0]) < min_extent) {
        bounds[2] = bounds[0] + min_extent;
    }
    if (std::abs(bounds[3] - bounds[1]) < min_extent) {
        bounds[3] = bounds[1] + min_extent;
    }
    const DisplayPushConstants display_pc{
        .foreground_bounds = {bounds[0], bounds[1], bounds[2], bounds[3]},
    };

    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, *display_pipeline);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, *display_pipeline_layout, 0,
                              per_image[image_index].display_descriptor_sets[0], {});
    cmdbuf.PushConstants(*display_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, display_pc);
    cmdbuf.Draw(3, 1, 0, 0);
}

} // namespace Vulkan