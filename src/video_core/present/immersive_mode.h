// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/frontend/framebuffer_layout.h"

#ifdef __ANDROID__
#include "../../android/app/src/main/jni/android_settings.h"
#endif

namespace VideoCore::ImmersiveMode {

inline bool IsEnabled() {
#ifdef __ANDROID__
    return AndroidSettings::values.enable_immersive_mode.GetValue();
#else
    return false;
#endif
}

inline bool HasLetterboxing(const Layout::FramebufferLayout& layout) {
    return layout.screen.left > 0 || layout.screen.top > 0 ||
           layout.screen.GetWidth() < layout.width || layout.screen.GetHeight() < layout.height;
}

inline bool ShouldDrawImmersiveBackground(const Layout::FramebufferLayout& layout) {
    return IsEnabled() && HasLetterboxing(layout);
}

} // namespace VideoCore::ImmersiveMode