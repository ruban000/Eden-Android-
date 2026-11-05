// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <mutex>

#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif


namespace Common {

/// Recursive mutex that keeps trying to take the lock for a few microseconds before blocking.
/// For locks that threads running in parallel hold for short periods, where going to sleep and
/// being woken up again costs more than waiting for the lock.
class AdaptiveRecursiveMutex {
public:
    void lock() {
        if (mutex.try_lock()) {
            return;
        }
        const auto deadline = std::chrono::steady_clock::now() + SPIN_TIME;
        do {
            for (int i = 0; i < 16; ++i) {
                Pause();
            }
            if (mutex.try_lock()) {
                return;
            }
        } while (std::chrono::steady_clock::now() < deadline);
        mutex.lock();
    }

    bool try_lock() {
        return mutex.try_lock();
    }

    void unlock() {
        mutex.unlock();
    }

private:
    static void Pause() {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
        _mm_pause();
#elif defined(__aarch64__) || defined(__arm__)
        // GCC and Clang, Clang on Windows ARM64 included (it defines _M_ARM64 too, but has no
        // __yield without <arm_acle.h>)
        __asm__ __volatile__("yield");
#elif defined(_M_ARM64)
        __yield();
#endif
    }

    /// Long enough to cover a short critical section of another thread, short enough to not
    /// waste much time when the holder keeps the lock for longer
    static constexpr std::chrono::microseconds SPIN_TIME{20};

    std::recursive_mutex mutex;
};

} // namespace Common
