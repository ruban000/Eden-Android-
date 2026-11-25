// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_core/present/immersive_mode.h"

#ifdef __ANDROID__
#include "../../android/app/src/main/jni/android_settings.h"
#endif

namespace VideoCore::ImmersiveMode {

bool IsEnabled() {
#ifdef __ANDROID__
    return AndroidSettings::values.enable_immersive_mode.GetValue();
#else
    return false;
#endif
}

} // namespace VideoCore::ImmersiveMode