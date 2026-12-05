// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <random>

#include "common/random.h"

namespace Common::Random {
namespace {

/// Gathers seed material, falling back to clock and address entropy when
/// std::random_device turns out not to be random at all.
///
/// std::random_device is explicitly permitted to be deterministic, and on x86
/// libstdc++ serves it from RDRAND/RDSEED whenever CPUID advertises them. AMD
/// Zen 2 parts running firmware older than AGESA 1.0.0.3ABBA set the RDRAND
/// carry flag to report success while returning all-ones, and the kernel's own
/// mitigation (clearing the feature bit in /proc/cpuinfo) does not stop
/// userspace CPUID from continuing to advertise it. The device then yields a
/// constant, entropy() still cheerfully reports 32, and every consumer silently
/// becomes deterministic.
///
/// That is not only a randomness-quality problem. KMemoryLayout's ASLR search
/// retries until GenerateRandomRange hands back a usable candidate, so a
/// constant source makes it spin forever and the emulator hangs during kernel
/// initialisation, before the renderer is ever created.
std::array<std::uint32_t, 8> CollectEntropy() {
    std::array<std::uint32_t, 8> entropy{};
    bool usable = false;

    try {
        std::random_device device{};
        const std::uint32_t probe = device();
        for (auto& word : entropy) {
            word = device();
        }
        // A working source essentially never returns one value nine times running.
        usable = std::any_of(entropy.begin(), entropy.end(),
                             [probe](std::uint32_t word) { return word != probe; });
    } catch (...) {
        usable = false;
    }

    if (!usable) {
        const auto steady = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const auto wall = static_cast<std::uint64_t>(
            std::chrono::system_clock::now().time_since_epoch().count());
        const auto address =
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&entropy));

        entropy = {
            static_cast<std::uint32_t>(steady),
            static_cast<std::uint32_t>(steady >> 32),
            static_cast<std::uint32_t>(wall),
            static_cast<std::uint32_t>(wall >> 32),
            static_cast<std::uint32_t>(address),
            static_cast<std::uint32_t>(address >> 32),
            0x9E3779B9U,
            0x85EBCA6BU,
        };
    }

    return entropy;
}

std::mt19937_64 MakeEngine() noexcept {
    try {
        const auto entropy = CollectEntropy();
        std::seed_seq seed(entropy.begin(), entropy.end());
        return std::mt19937_64{seed};
    } catch (...) {
        // Only reachable if seeding itself fails to allocate; still better than
        // terminating, and still not a fixed constant.
        const auto steady = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        return std::mt19937_64{steady};
    }
}

/// One engine per thread, seeded exactly once.
///
/// std::random_device::operator() carries no thread-safety guarantee, so the
/// previous shared instance was a latent data race. Re-seeding a fresh engine on
/// every call also wasted a 624-word initialisation per draw and propagated any
/// weakness in the underlying source straight into every value handed out.
[[nodiscard]] std::mt19937_64& Engine() noexcept {
    static thread_local std::mt19937_64 engine{MakeEngine()};
    return engine;
}

} // Anonymous namespace

// NOTE: the seed parameters are vestigial - every call site passes a literal 0.
// They are kept here so this change stays confined to one file; removing them
// touches seven callers and is better done separately.

u32 Random32(u32) noexcept {
    return static_cast<u32>(Engine()());
}

u64 Random64(u64) noexcept {
    return Engine()();
}

std::mt19937 GetMT19937() noexcept {
    return std::mt19937{static_cast<std::mt19937::result_type>(Engine()())};
}

} // namespace Common::Random
