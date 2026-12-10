// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/vulkan_core.h"

namespace Vulkan {

#if defined(__ANDROID__)

namespace detail {

inline VkFence& AndroidPresentFenceSlot() noexcept {
    thread_local VkFence fence = VK_NULL_HANDLE;
    return fence;
}

} // namespace detail

/// The split present path submits one Android-only fence with a scheduler flush. Keep it in a
/// scoped wrapper instead of widening Scheduler::Flush or MasterSemaphore::SubmitQueue, so the
/// shared submission API stays exactly as it is upstream.
class ScopedAndroidPresentFence {
public:
    explicit ScopedAndroidPresentFence(VkFence fence) noexcept
        : previous{detail::AndroidPresentFenceSlot()} {
        detail::AndroidPresentFenceSlot() = fence;
    }

    ~ScopedAndroidPresentFence() {
        detail::AndroidPresentFenceSlot() = previous;
    }

    ScopedAndroidPresentFence(const ScopedAndroidPresentFence&) = delete;
    ScopedAndroidPresentFence& operator=(const ScopedAndroidPresentFence&) = delete;

private:
    VkFence previous;
};

[[nodiscard]] inline VkFence GetAndroidPresentFence() noexcept {
    return detail::AndroidPresentFenceSlot();
}

#else

/// Desktop submissions never carry an Android present fence. Keep the scope available so shared
/// code can use it unconditionally.
class ScopedAndroidPresentFence {
public:
    explicit ScopedAndroidPresentFence(VkFence) noexcept {}
};

[[nodiscard]] inline VkFence GetAndroidPresentFence() noexcept {
    return VK_NULL_HANDLE;
}

#endif

} // namespace Vulkan
