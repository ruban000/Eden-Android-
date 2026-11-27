// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/frontend/framebuffer_layout.h"

namespace VideoCore::ImmersiveMode {

bool IsEnabled();

inline bool HasLetterboxing(const Layout::FramebufferLayout& layout) {
    if (layout.width == 0 || layout.height == 0) {
        return false;
    }
    return layout.screen.left > 0 || layout.screen.top > 0 ||
           layout.screen.GetWidth() < layout.width || layout.screen.GetHeight() < layout.height;
}

inline bool ShouldDrawImmersiveBackground(const Layout::FramebufferLayout& layout) {
    return IsEnabled() && HasLetterboxing(layout);
}

} // namespace VideoCore::ImmersiveMode