// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <unistd.h>
#include <atomic>
#include <cstring>
#include <string>
#include <thread>

#include "android_protocol.h"
#include "common/settings.h"
#include "video_core/renderer_vulkan/present/present_shared.h"
#include "jni/present/present_backend.h"

#define SPLIT_LOG(...) __android_log_print(ANDROID_LOG_INFO, "EdenSplit", __VA_ARGS__)

namespace Vulkan::PresentBackend {

namespace {
std::atomic<int> present_fd{-1};
std::atomic<bool> running{false};

void OnFrameCreated(u32 frame_index, u32 width, u32 height, u32 format, void* ahb) {
    if (present_fd.load() < 0) {
        return;
    }
    const PresentCreatePayload payload{
        .frame_index = frame_index,
        .width = width,
        .height = height,
        .format = format,
    };
    std::string data(sizeof(payload), '\0');
    std::memcpy(data.data(), &payload, sizeof(payload));
    SendMessage(present_fd.load(), PresentMessageCreate, data);
    AHardwareBuffer_sendHandleToUnixSocket(static_cast<AHardwareBuffer*>(ahb), present_fd.load());
}

void OnFrameReady(u32 frame_id, u32 frame_index, s32 fence_fd) {
    if (present_fd.load() < 0) {
        close(fence_fd);
        return;
    }
    const PresentFramePayload payload{
        .frame_id = frame_id,
        .frame_index = frame_index,
        .width = 0,
        .height = 0,
        .vsync_mode = static_cast<u32>(Settings::values.vsync_mode.GetValue()),
    };
    std::string data(sizeof(payload), '\0');
    std::memcpy(data.data(), &payload, sizeof(payload));
    SendMessage(present_fd.load(), PresentMessageFrame, data);
    sendFileDescriptor(present_fd.load(), fence_fd);
    close(fence_fd);
}

void ReturnLoop() {
    const int fd = present_fd.load();
    while (running.load()) {
        std::string payload;
        const s32 code = RecvMessage(fd, &payload);
        if (code == 0) {
            SPLIT_LOG("backend: the frontend closed the present socket");
            break;
        }
        if (code != PresentMessageReturn || payload.size() < sizeof(PresentReturnPayload)) {
            continue;
        }
        PresentReturnPayload returned{};
        std::memcpy(&returned, payload.data(), sizeof(returned));
        if (PresentHooks().on_frame_returned) {
            PresentHooks().on_frame_returned(returned.frame_id);
        }
    }
}
} // namespace

void Start(int fd) {
    if (running.load()) {
        return;
    }
    present_fd.store(fd);
    running.store(true);
    PresentHooks().image_format = FRONT_PRESENT_IMAGE_FORMAT;
    PresentHooks().swapchain_image_count = FRONT_PRESENT_FRAME_COUNT;
    PresentHooks().on_frame_created = OnFrameCreated;
    PresentHooks().on_frame_ready = OnFrameReady;
    std::thread(ReturnLoop).detach();
}

} // namespace Vulkan::PresentBackend
