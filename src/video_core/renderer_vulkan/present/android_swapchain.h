// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#if defined(__ANDROID__)

#include <cstddef>

#include "video_core/renderer_vulkan/present/present_shared.h"
#include "vulkan/vulkan_core.h"

namespace Vulkan {

/// Android has no VkSwapchainKHR: the frontend owns it. This facade exposes the
/// AHB frame pool's count and format through the same shape PresentManager uses
/// for the desktop swapchain, so the shared present code can keep its original
/// swapchain naming and structure.
class AndroidSwapchain {
public:
    explicit AndroidSwapchain(const FrontPresentHooks& hooks_) : hooks{hooks_} {}

    [[nodiscard]] std::size_t GetImageCount() const {
        return hooks.swapchain_image_count;
    }

    [[nodiscard]] VkFormat GetImageFormat() const {
        return static_cast<VkFormat>(hooks.image_format);
    }

    [[nodiscard]] VkFormat GetImageViewFormat() const {
        return GetImageFormat();
    }

private:
    const FrontPresentHooks& hooks;
};

} // namespace Vulkan

#endif // defined(__ANDROID__)
