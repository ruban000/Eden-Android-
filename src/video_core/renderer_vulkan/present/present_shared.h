// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>

#include "common/common_types.h"

namespace Vulkan {

#if defined(__ANDROID__)

/// Number of frames the backend keeps in flight. It is fixed and shared with
/// the frontend so no negotiation is needed: the frontend imports one
/// AHardwareBuffer per frame index.
constexpr u32 FRONT_PRESENT_FRAME_COUNT = 6;

/// Format of every shared AHardwareBuffer. Android only supports this one.
constexpr u32 FRONT_PRESENT_IMAGE_FORMAT = 37; // VK_FORMAT_R8G8B8A8_UNORM

/// Bridges owned by the JNI layer (it owns the present socket) and consumed by
/// PresentManager when it publishes a frame to the frontend. Every frame is completed by a single
/// fence exported as a SYNC_FD; the frontend polls()+close()s that sync_file.
struct FrontPresentHooks {
    u32 image_format{FRONT_PRESENT_IMAGE_FORMAT};
    /// Number of AHB frames kept in flight. This is the backend frame-pool size,
    /// not the frontend VkSwapchainKHR image count.
    u32 swapchain_image_count{FRONT_PRESENT_FRAME_COUNT};
    std::function<void(u32 frame_index, u32 width, u32 height, u32 format, void* ahb)>
        on_frame_created;
    std::function<void(u32 frame_id, u32 frame_index, s32 fence_fd)> on_frame_ready;
    std::function<void(u32 frame_id)> on_frame_returned;
};

inline FrontPresentHooks g_front_present_hooks{};

inline FrontPresentHooks& PresentHooks() {
    return g_front_present_hooks;
}

/// Messages on the dedicated present socket. A create or frame message is
/// always followed by exactly one transferred object on the same socket: an
/// AHardwareBuffer handle for PresentMessageCreate, a sync_file fence fd for
/// PresentMessageFrame.
enum PresentMessage : s32 {
    PresentMessageCreate = 0x50,
    PresentMessageFrame = 0x51,
    PresentMessageReturn = 0x52,
};

struct PresentCreatePayload {
    u32 frame_index;
    u32 width;
    u32 height;
    u32 format;
};

struct PresentFramePayload {
    u32 frame_id;
    u32 frame_index;
    u32 width;
    u32 height;
    u32 vsync_mode;
};

struct PresentReturnPayload {
    u32 frame_id;
};

#endif

} // namespace Vulkan
