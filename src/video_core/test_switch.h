// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>

#include "common/logging.h"

namespace VideoCommon {

// Diagnostic switches for a tester (Eden-Experimental only, not for upstream): a switch is on
// when its environment variable is set to anything; one of #4787's parts also when
// EDEN_TEST_NO_4787 is set.
inline bool TestSwitch(const char* name, bool part_of_4787 = true) {
    const bool on = std::getenv(name) != nullptr ||
                    (part_of_4787 && std::getenv("EDEN_TEST_NO_4787") != nullptr);
    LOG_WARNING(Render, "Test switch {}: {}", name, on ? "ON" : "off");
    return on;
}

} // namespace VideoCommon
