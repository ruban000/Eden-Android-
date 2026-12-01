// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sleep_inhibitor.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <IOKit/pwr_mgt/IOPMLib.h>
#else
#include <SDL3/SDL.h>
#endif

namespace FrontendCommon {

void SetSleepInhibited(bool inhibit) {
#if defined(_WIN32)
    if (inhibit) {
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    } else {
        SetThreadExecutionState(ES_CONTINUOUS);
    }
#elif defined(__APPLE__)
    // SDL's video subsystem is not initialized on macOS, so use IOKit directly.
    static IOPMAssertionID assertion_id = kIOPMNullAssertionID;
    if (inhibit && assertion_id == kIOPMNullAssertionID) {
        IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleDisplaySleep,
                                    kIOPMAssertionLevelOn, CFSTR("Running a game"),
                                    &assertion_id);
    } else if (!inhibit && assertion_id != kIOPMNullAssertionID) {
        IOPMAssertionRelease(assertion_id);
        assertion_id = kIOPMNullAssertionID;
    }
#else
    if (inhibit) {
        SDL_DisableScreenSaver();
    } else {
        SDL_EnableScreenSaver();
    }
#endif
}

}
