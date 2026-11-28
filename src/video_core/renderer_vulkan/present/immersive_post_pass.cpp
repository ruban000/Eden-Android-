// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_core/renderer_vulkan/present/immersive_post_pass.h"

#include "video_core/host_shaders/vulkan_present_frag_spv.h"
#include "video_core/host_shaders/vulkan_present_vert_spv.h"
#include "video_core/renderer_vulkan/present/present_push_constants.h"
#include "video_core/renderer_vulkan/present/util.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {

namespace {
constexpr VkFormat kFormat = VK_FORMAT_A8B8G8R8_UNORM_PACK32;
} // namespace

ImmersivePostPass::ImmersivePostPass(const Device& device, MemoryAllocator& memory_allocator,
                                       size_t image_count_)
    : memory_allocator(memory_allocator)
    , image_count(image_count_) {
    sampler = CreateBilinearSampler(device);
    vertex_shader = BuildShader(device, VULKAN_PRESENT_VERT_SPV);
    fragment_shader = BuildShader(device, VULKAN_PRESENT_FRAG_SPV);
    render_pass = CreateWrappedRenderPass(device, kFormat);
    descriptor_set_layout =
        CreateWrappedDescriptorSetLayout(device, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER});
    const VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(PresentPushConstants),
    };
    pipeline_layout = device.GetLogical().CreatePipelineLayout(VkPipelineLayoutCreateInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = descriptor_set_layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    });
    pipeline = CreateWrappedPipeline(device, render_pass, pipeline_layout,
                                     std::tie(vertex_shader, fragment_shader));
    per_image.resize(image_count);
    output_views.resize(image_count, VK_NULL_HANDLE);
}

ImmersivePostPass::~ImmersivePostPass() = default;

void ImmersivePostPass::EnsureResources(const Device& device, VkExtent2D new_extent) {
    if (resources_ready && extent.width == new_extent.width && extent.height == new_extent.height) {
        return;
    }
    extent = new_extent;
    resources_ready = true;

    descriptor_pool =
        CreateWrappedDescriptorPool(device, image_count, image_count,
                                    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER});
    const std::vector layouts(1, *descriptor_set_layout);

    for (auto& entry : per_image) {
        entry.image = CreateWrappedImage(memory_allocator, extent, kFormat);
        entry.view = CreateWrappedImageView(device, entry.image, kFormat);
        entry.framebuffer = CreateWrappedFramebuffer(device, render_pass, entry.view, extent);
        entry.descriptor_sets = CreateWrappedDescriptorSets(descriptor_pool, layouts);
    }
}

VkImageView ImmersivePostPass::Draw(const Device& device, Scheduler& scheduler, size_t image_index,
                                    VkImage source_image, VkImageView source_image_view,
                                    const Layout::FramebufferLayout& layout) {
    if (image_index >= per_image.size() || source_image_view == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    const VkExtent2D post_extent{
        .width = layout.width,
        .height = layout.height,
    };
    EnsureResources(device, post_extent);

    PerImage& entry = per_image[image_index];

    std::vector<VkDescriptorImageInfo> image_infos;
    image_infos.reserve(1);
    VkWriteDescriptorSet write =
        CreateWriteDescriptorSet(image_infos, *sampler, source_image_view, entry.descriptor_sets[0], 0);
    device.GetLogical().UpdateDescriptorSets({write}, {});

    PresentPushConstants push{};
    push.modelview_matrix =
        MakeOrthographicMatrix(static_cast<f32>(layout.width), static_cast<f32>(layout.height));
    const f32 w = static_cast<f32>(layout.width);
    const f32 h = static_cast<f32>(layout.height);
    push.vertices[0] = ScreenRectVertex(0.f, 0.f, 0.f, 0.f);
    push.vertices[1] = ScreenRectVertex(w, 0.f, 1.f, 0.f);
    push.vertices[2] = ScreenRectVertex(0.f, h, 0.f, 1.f);
    push.vertices[3] = ScreenRectVertex(w, h, 1.f, 1.f);

    const VkImage output_image = *entry.image;
    const VkFramebuffer framebuffer = *entry.framebuffer;
    const VkRenderPass renderpass = *render_pass;
    const VkPipeline pipe = *pipeline;
    const VkPipelineLayout pipe_layout = *pipeline_layout;
    const VkDescriptorSet set = entry.descriptor_sets[0];

    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([=](vk::CommandBuffer cmdbuf) {
        TransitionImageLayout(cmdbuf, source_image, VK_IMAGE_LAYOUT_GENERAL);
        TransitionImageLayout(cmdbuf, output_image, VK_IMAGE_LAYOUT_GENERAL);
        BeginRenderPass(cmdbuf, renderpass, framebuffer, post_extent);
        cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout, 0, set, {});
        cmdbuf.PushConstants(pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, push);
        cmdbuf.Draw(4, 1, 0, 0);
        cmdbuf.EndRenderPass();
        TransitionImageLayout(cmdbuf, output_image, VK_IMAGE_LAYOUT_GENERAL);
    });

    output_views[image_index] = *entry.view;
    return output_views[image_index];
}

VkImageView ImmersivePostPass::GetOutputView(size_t image_index) const {
    return image_index < output_views.size() ? output_views[image_index] : VK_NULL_HANDLE;
}

} // namespace Vulkan