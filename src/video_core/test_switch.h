// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstdlib>
#include <string_view>

#include "common/logging.h"
#include "common/settings.h"

namespace VideoCommon {

// Diagnostic switches for a tester (Eden-Experimental only, not for upstream). A switch is on when
// its environment variable is set to anything OR its bit is set in the per-game Debug Knobs setting
// (debug_knobs, works on Android too: add the bit values). One of #4787's parts is also on with
// EDEN_TEST_NO_4787 (knob bit 5).
//   bit 0 =    1 LAZY_READBACK        bit 4 =   16 NO_VARYINGS     bit  8 =  256 NO_POINTER_WINDOWS
//   bit 1 =    2 PRESENT_DISPATCH     bit 5 =   32 NO_4787         bit  9 =  512 GC_AGE50
//   bit 2 =    4 NO_GPU_INDIRECT      bit 6 =   64 MASTER_GC       bit 10 = 1024 GC_FULL_SWEEP
//   bit 3 =    8 NO_LARGE_SSBO        bit 7 =  128 NO_BIG_STAGING
//   bit 11 = 2048 GPU-side readback diff (MiO; vk_buffer_cache.h DIFF_KNOB_BIT, not a test switch)
//   bit 12 = 4096 MASK_WRITES (MiO: compute shaders flag the 256-byte chunks they write)
inline int TestKnobBit(std::string_view name) {
    static constexpr std::array<std::string_view, 13> bits{
        "EDEN_TEST_LAZY_READBACK", "EDEN_TEST_PRESENT_DISPATCH", "EDEN_TEST_NO_GPU_INDIRECT",
        "EDEN_TEST_NO_LARGE_SSBO", "EDEN_TEST_NO_VARYINGS",      "EDEN_TEST_NO_4787",
        "EDEN_TEST_MASTER_GC",     "EDEN_TEST_NO_BIG_STAGING",   "EDEN_TEST_NO_POINTER_WINDOWS",
        "EDEN_TEST_GC_AGE50",      "EDEN_TEST_GC_FULL_SWEEP",    "" /* bit 11: diff knob */,
        "EDEN_TEST_MASK_WRITES"};
    for (size_t i = 0; i < bits.size(); ++i) {
        if (bits[i] == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// On by environment variable or Debug Knobs bit; no log line.
inline bool TestEnabled(const char* name) {
    if (std::getenv(name) != nullptr) {
        return true;
    }
    const int bit = TestKnobBit(name);
    return bit >= 0 && Settings::GetDebugKnobAt(static_cast<u8>(bit));
}

inline bool TestSwitch(const char* name, bool part_of_4787 = true) {
    const bool on = TestEnabled(name) || (part_of_4787 && TestEnabled("EDEN_TEST_NO_4787"));
    LOG_WARNING(Render, "Test switch {}: {}", name, on ? "ON" : "off");
    return on;
}

} // namespace VideoCommon
