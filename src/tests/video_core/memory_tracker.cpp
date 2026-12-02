// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <memory>
#include <stdexcept>
#include "common/container/unordered_map.h"
#include <tuple>
#include <vector>
#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "common/common_types.h"
#include "video_core/buffer_cache/memory_tracker_base.h"
#include "core/device_memory.h"
#include "core/memory.h"
#include "video_core/host1x/gpu_device_memory_manager.h"

namespace {
using Range = std::pair<u64, u64>;

constexpr u64 Page = 4096;
constexpr u64 Word = 4096 * 64;
constexpr u64 HighPageBits = 22;
constexpr u64 HighPageSize = 1ULL << HighPageBits;

constexpr DAddr c = 16 * HighPageSize;

class RasterizerInterface {
public:
    void UpdatePagesCachedCount(DAddr addr, size_t size, s32 delta) {
        ++update_calls;
        calls.emplace_back(addr, size, delta);
        const u64 page_start{addr >> Core::DEVICE_PAGEBITS};
        const u64 page_end{(addr + size + Core::DEVICE_PAGESIZE - 1) >> Core::DEVICE_PAGEBITS};
        for (u64 page = page_start; page < page_end; ++page) {
            int& value = page_table[page];
            value += delta;
            if (value == 0) {
                page_table.erase(page);
            } else if (value < 0) {
                throw std::logic_error{"negative page"};
            }
        }
    }

    void UpdatePagesCachedBatch(std::span<const std::pair<DAddr, size_t>> ranges, s32 delta) {
        // A batch counts as a single call no matter how many ranges it carries
        const size_t calls_before = update_calls;
        for (const auto& [addr, size] : ranges) {
            UpdatePagesCachedCount(addr, size, delta);
        }
        update_calls = calls_before + 1;
    }

    [[nodiscard]] size_t UpdateCalls() const noexcept { return update_calls; }
    [[nodiscard]] const std::vector<std::tuple<DAddr, u64, int>>& UpdateCallsList() const noexcept { return calls; }

    [[nodiscard]] int Count(DAddr addr) const noexcept {
        const auto it = page_table.find(addr >> Core::DEVICE_PAGEBITS);
        return it == page_table.end() ? 0 : it->second;
    }

    [[nodiscard]] unsigned Count() const noexcept {
        unsigned count = 0;
        for (const auto& [index, value] : page_table) {
            count += value;
        }
        return count;
    }

private:
    ::Common::unordered_map<u64, int> page_table;
    std::vector<std::tuple<DAddr, u64, int>> calls;
    size_t update_calls = 0;
};

} // Anonymous namespace

using MemoryTracker = VideoCommon::MemoryTrackerBase<RasterizerInterface>;

TEST_CASE("MemoryTracker: Small region", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    REQUIRE(rasterizer.Count() == 0);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == Word / Page);
    REQUIRE(memory_track->ModifiedCpuRegion(c, Word) == Range{0, 0});

    memory_track->MarkRegionAsCpuModified(c + Page, 1);
    REQUIRE(memory_track->ModifiedCpuRegion(c, Word) == Range{c + Page * 1, c + Page * 2});
}

TEST_CASE("MemoryTracker: Large region", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 32);
    memory_track->MarkRegionAsCpuModified(c + 4096, Word * 4);
    REQUIRE(memory_track->ModifiedCpuRegion(c, Word + Page * 2) == Range{c + Page, c + Word + Page * 2});
    REQUIRE(memory_track->ModifiedCpuRegion(c + Page * 2, Page * 6) == Range{c + Page * 2, c + Page * 8});
    REQUIRE(memory_track->ModifiedCpuRegion(c, Word * 32) == Range{c + Page, c + Word * 4 + Page});
    REQUIRE(memory_track->ModifiedCpuRegion(c + Word * 4, Page) == Range{c + Word * 4, c + Word * 4 + Page});
    REQUIRE(memory_track->ModifiedCpuRegion(c + Word * 3 + Page * 63, Page) == Range{c + Word * 3 + Page * 63, c + Word * 4});

    memory_track->MarkRegionAsCpuModified(c + Word * 5 + Page * 6, Page);
    memory_track->MarkRegionAsCpuModified(c + Word * 5 + Page * 8, Page);
    REQUIRE(memory_track->ModifiedCpuRegion(c + Word * 5, Word) == Range{c + Word * 5 + Page * 6, c + Word * 5 + Page * 9});

    memory_track->UnmarkRegionAsCpuModified(c + Word * 5 + Page * 8, Page);
    REQUIRE(memory_track->ModifiedCpuRegion(c + Word * 5, Word) == Range{c + Word * 5 + Page * 6, c + Word * 5 + Page * 7});

    memory_track->MarkRegionAsCpuModified(c + Page, Word * 31 + Page * 63);
    REQUIRE(memory_track->ModifiedCpuRegion(c, Word * 32) == Range{c + Page, c + Word * 32});

    memory_track->UnmarkRegionAsCpuModified(c + Page * 4, Page);
    memory_track->UnmarkRegionAsCpuModified(c + Page * 6, Page);

    memory_track->UnmarkRegionAsCpuModified(c, Word * 32);
    REQUIRE(memory_track->ModifiedCpuRegion(c, Word * 32) == Range{0, 0});
}

TEST_CASE("MemoryTracker: Rasterizer counting", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    REQUIRE(rasterizer.Count() == 0);
    memory_track->UnmarkRegionAsCpuModified(c, Page);
    REQUIRE(rasterizer.Count() == 1);
    memory_track->MarkRegionAsCpuModified(c, Page * 2);
    REQUIRE(rasterizer.Count() == 0);
    memory_track->UnmarkRegionAsCpuModified(c, Page);
    memory_track->UnmarkRegionAsCpuModified(c + Page, Page);
    REQUIRE(rasterizer.Count() == 2);
    memory_track->MarkRegionAsCpuModified(c, Page * 2);
    REQUIRE(rasterizer.Count() == 0);
}

TEST_CASE("MemoryTracker: Basic range", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->MarkRegionAsCpuModified(c, Page);
    int num = 0;
    memory_track->ForEachUploadRange(c, Word, [&](u64 offset, u64 size) {
        REQUIRE(offset == c);
        REQUIRE(size == Page);
        ++num;
    });
    REQUIRE(num == 1U);
}

TEST_CASE("MemoryTracker: Border upload", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 2);
    memory_track->MarkRegionAsCpuModified(c + Word - Page, Page * 2);
    memory_track->ForEachUploadRange(c, Word * 2, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word - Page);
        REQUIRE(size == Page * 2);
    });
}

TEST_CASE("MemoryTracker: Border upload range", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 2);
    memory_track->MarkRegionAsCpuModified(c + Word - Page, Page * 2);
    memory_track->ForEachUploadRange(c + Word - Page, Page * 2, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word - Page);
        REQUIRE(size == Page * 2);
    });
    memory_track->MarkRegionAsCpuModified(c + Word - Page, Page * 2);
    memory_track->ForEachUploadRange(c + Word - Page, Page, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word - Page);
        REQUIRE(size == Page);
    });
    memory_track->ForEachUploadRange(c + Word, Page, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word);
        REQUIRE(size == Page);
    });
}

TEST_CASE("MemoryTracker: Border upload partial range", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 2);
    memory_track->MarkRegionAsCpuModified(c + Word - Page, Page * 2);
    memory_track->ForEachUploadRange(c + Word - 1, 2, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word - Page);
        REQUIRE(size == Page * 2);
    });
    memory_track->MarkRegionAsCpuModified(c + Word - Page, Page * 2);
    memory_track->ForEachUploadRange(c + Word - 1, 1, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word - Page);
        REQUIRE(size == Page);
    });
    memory_track->ForEachUploadRange(c + Word + 50, 1, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word);
        REQUIRE(size == Page);
    });
}

TEST_CASE("MemoryTracker: Partial Word uploads", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    int num = 0;
    memory_track->ForEachUploadRange(c, Word, [&](u64 offset, u64 size) {
        REQUIRE(offset == c);
        REQUIRE(size == Word);
        ++num;
    });
    REQUIRE(num == 1);
    memory_track->ForEachUploadRange(c + Word, Word, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Word);
        REQUIRE(size == Word);
        ++num;
    });
    REQUIRE(num == 2);
    memory_track->ForEachUploadRange(c + 0x79000, 0x24000, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Word * 2);
        REQUIRE(size == Page * 0x1d);
        ++num;
    });
    REQUIRE(num == 3);
}

TEST_CASE("MemoryTracker: Partial page upload", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    int num = 0;
    memory_track->MarkRegionAsCpuModified(c + Page * 2, Page);
    memory_track->MarkRegionAsCpuModified(c + Page * 9, Page);
    memory_track->ForEachUploadRange(c, Page * 3, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 2);
        REQUIRE(size == Page);
        ++num;
    });
    REQUIRE(num == 1);
    memory_track->ForEachUploadRange(c + Page * 7, Page * 3, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 9);
        REQUIRE(size == Page);
        ++num;
    });
    REQUIRE(num == 2);
}

TEST_CASE("MemoryTracker: Partial page upload with multiple Words on the right") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 9);
    memory_track->MarkRegionAsCpuModified(c + Page * 13, Word * 7);
    int num = 0;
    memory_track->ForEachUploadRange(c + Page * 10, Word * 7, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 13);
        REQUIRE(size == Word * 7 - Page * 3);
        ++num;
    });
    REQUIRE(num == 1);
    memory_track->ForEachUploadRange(c + Page, Word * 8, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Word * 7 + Page * 10);
        REQUIRE(size == Page * 3);
        ++num;
    });
    REQUIRE(num == 2);
}

TEST_CASE("MemoryTracker: Partial page upload with multiple Words on the left", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 8);
    memory_track->MarkRegionAsCpuModified(c + Page * 13, Word * 7);
    int num = 0;
    memory_track->ForEachUploadRange(c + Page * 16, Word * 7, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 16);
        REQUIRE(size == Word * 7 - Page * 3);
        ++num;
    });
    REQUIRE(num == 1);
    memory_track->ForEachUploadRange(c + Page, Word, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 13);
        REQUIRE(size == Page * 3);
        ++num;
    });
    REQUIRE(num == 2);
}

TEST_CASE("MemoryTracker: Partial page upload with multiple Words in the middle", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 8);
    memory_track->MarkRegionAsCpuModified(c + Page * 13, Page * 140);
    int num = 0;
    memory_track->ForEachUploadRange(c + Page * 16, Word, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 16);
        REQUIRE(size == Word);
        ++num;
    });
    REQUIRE(num == 1);
    memory_track->ForEachUploadRange(c, Word, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Page * 13);
        REQUIRE(size == Page * 3);
        ++num;
    });
    REQUIRE(num == 2);
    memory_track->ForEachUploadRange(c, Word * 8, [&](u64 offset, u64 size) {
        REQUIRE(offset == c + Word + Page * 16);
        REQUIRE(size == Page * 73);
        ++num;
    });
    REQUIRE(num == 3);
}

TEST_CASE("MemoryTracker: Empty right bits", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 2048);
    memory_track->MarkRegionAsCpuModified(c + Word - Page, Page * 2);
    memory_track->ForEachUploadRange(c, Word * 2048, [](u64 offset, u64 size) {
        REQUIRE(offset == c + Word - Page);
        REQUIRE(size == Page * 2);
    });
}

TEST_CASE("MemoryTracker: Out of bound ranges 1", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c - Word, 3 * Word);
    memory_track->MarkRegionAsCpuModified(c, Page);
    REQUIRE(rasterizer.Count() == (3 * Word - Page) / Page);
    int num = 0;
    memory_track->ForEachUploadRange(c - Word, Word, [&](u64 offset, u64 size) { ++num; });
    memory_track->ForEachUploadRange(c + Word, Word, [&](u64 offset, u64 size) { ++num; });
    memory_track->ForEachUploadRange(c - Page, Page, [&](u64 offset, u64 size) { ++num; });
    REQUIRE(num == 0);
    memory_track->ForEachUploadRange(c - Page, Page * 2, [&](u64 offset, u64 size) { ++num; });
    REQUIRE(num == 1);
    memory_track->MarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 2 * Word / Page);
}

TEST_CASE("MemoryTracker: Out of bound ranges 2", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    REQUIRE_NOTHROW(memory_track->UnmarkRegionAsCpuModified(c + 0x22000, Page));
    REQUIRE_NOTHROW(memory_track->UnmarkRegionAsCpuModified(c + 0x28000, Page));
    REQUIRE(rasterizer.Count() == 2);
    REQUIRE_NOTHROW(memory_track->UnmarkRegionAsCpuModified(c + 0x21100, Page - 0x100));
    REQUIRE(rasterizer.Count() == 3);
    REQUIRE_NOTHROW(memory_track->UnmarkRegionAsCpuModified(c - Page, Page * 2));
    memory_track->UnmarkRegionAsCpuModified(c - Page * 3, Page * 2);
    memory_track->UnmarkRegionAsCpuModified(c - Page * 2, Page * 2);
    REQUIRE(rasterizer.Count() == 7);
}

TEST_CASE("MemoryTracker: Out of bound ranges 3", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, 0x310720);
    REQUIRE(rasterizer.Count(c) == 1);
    REQUIRE(rasterizer.Count(c + Page) == 1);
    REQUIRE(rasterizer.Count(c + Word) == 1);
    REQUIRE(rasterizer.Count(c + Word + Page) == 1);
}

TEST_CASE("MemoryTracker: Sparse regions 1", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->MarkRegionAsCpuModified(c + Page * 1, Page);
    memory_track->MarkRegionAsCpuModified(c + Page * 3, Page * 4);
    memory_track->ForEachUploadRange(c, Word, [i = 0](u64 offset, u64 size) mutable {
        static constexpr std::array<u64, 2> offsets{c + Page, c + Page * 3};
        static constexpr std::array<u64, 2> sizes{Page, Page * 4};
        REQUIRE(offset == offsets.at(i));
        REQUIRE(size == sizes.at(i));
        ++i;
    });
}

TEST_CASE("MemoryTracker: Sparse regions 2", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Page * 0x23);
    REQUIRE(rasterizer.Count() == 0x23);
    memory_track->MarkRegionAsCpuModified(c + Page * 0x1B, Page);
    memory_track->MarkRegionAsCpuModified(c + Page * 0x21, Page);
    memory_track->ForEachUploadRange(c, Page * 0x23, [i = 0](u64 offset, u64 size) mutable {
        static constexpr std::array<u64, 3> offsets{c + Page * 0x1B, c + Page * 0x21};
        static constexpr std::array<u64, 3> sizes{Page, Page};
        REQUIRE(offset == offsets.at(i));
        REQUIRE(size == sizes.at(i));
        ++i;
    });
}

TEST_CASE("MemoryTracker: Single page modified range", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    REQUIRE(memory_track->IsRegionCpuModified(c, Page));
    memory_track->UnmarkRegionAsCpuModified(c, Page);
    REQUIRE(!memory_track->IsRegionCpuModified(c, Page));
}

TEST_CASE("MemoryTracker: Two page modified range", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    REQUIRE(memory_track->IsRegionCpuModified(c, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c, Page * 2));
    memory_track->UnmarkRegionAsCpuModified(c, Page);
    REQUIRE(!memory_track->IsRegionCpuModified(c, Page));
}

TEST_CASE("MemoryTracker: Multi Word modified ranges", "[video_core]") {
    for (int offset = 0; offset < 4; ++offset) {
        const DAddr address = c + Word * offset;
        RasterizerInterface rasterizer;
        std::optional<MemoryTracker> memory_track(rasterizer);
        REQUIRE(memory_track->IsRegionCpuModified(address, Page));
        REQUIRE(memory_track->IsRegionCpuModified(address + Page * 48, Page));
        REQUIRE(memory_track->IsRegionCpuModified(address + Page * 56, Page));

        memory_track->UnmarkRegionAsCpuModified(address + Page * 32, Page);
        REQUIRE(memory_track->IsRegionCpuModified(address + Page, Word));
        REQUIRE(memory_track->IsRegionCpuModified(address + Page * 31, Page));
        REQUIRE(!memory_track->IsRegionCpuModified(address + Page * 32, Page));
        REQUIRE(memory_track->IsRegionCpuModified(address + Page * 33, Page));
        REQUIRE(memory_track->IsRegionCpuModified(address + Page * 31, Page * 2));
        REQUIRE(memory_track->IsRegionCpuModified(address + Page * 32, Page * 2));

        memory_track->UnmarkRegionAsCpuModified(address + Page * 33, Page);
        REQUIRE(!memory_track->IsRegionCpuModified(address + Page * 32, Page * 2));
    }
}

TEST_CASE("MemoryTracker: Single page in large region", "[video_core]") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 16);
    REQUIRE(!memory_track->IsRegionCpuModified(c, Word * 16));

    memory_track->MarkRegionAsCpuModified(c + Word * 12 + Page * 8, Page);
    REQUIRE(memory_track->IsRegionCpuModified(c, Word * 16));
    REQUIRE(!memory_track->IsRegionCpuModified(c + Word * 10, Word * 2));
    REQUIRE(memory_track->IsRegionCpuModified(c + Word * 11, Word * 2));
    REQUIRE(memory_track->IsRegionCpuModified(c + Word * 12, Word * 2));
    REQUIRE(memory_track->IsRegionCpuModified(c + Word * 12 + Page * 4, Page * 8));
    REQUIRE(memory_track->IsRegionCpuModified(c + Word * 12 + Page * 6, Page * 8));
    REQUIRE(!memory_track->IsRegionCpuModified(c + Word * 12 + Page * 6, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Word * 12 + Page * 7, Page * 2));
    REQUIRE(memory_track->IsRegionCpuModified(c + Word * 12 + Page * 8, Page * 2));
}

TEST_CASE("MemoryTracker: Wrap Word regions") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word * 32);
    memory_track->MarkRegionAsCpuModified(c + Page * 63, Page * 2);
    REQUIRE(memory_track->IsRegionCpuModified(c, Word * 2));
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page * 62, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 63, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 64, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 63, Page * 2));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 63, Page * 8));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 60, Page * 8));

    REQUIRE(!memory_track->IsRegionCpuModified(c + Page * 127, Word * 16));
    memory_track->MarkRegionAsCpuModified(c + Page * 127, Page);
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 127, Word * 16));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 127, Page));
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page * 126, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 126, Page * 2));
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page * 128, Word * 16));
}

TEST_CASE("MemoryTracker: Unaligned page region query") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->MarkRegionAsCpuModified(c + 4000, 1000);
    REQUIRE(memory_track->IsRegionCpuModified(c, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + 4000, 1000));
    REQUIRE(memory_track->IsRegionCpuModified(c + 4000, 1));
}

TEST_CASE("MemoryTracker: Cached write") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->CachedCpuWrite(c + Page, c + Page);
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page, Page));
    memory_track->FlushCachedWrites();
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    memory_track->MarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 0);
}

TEST_CASE("MemoryTracker: Multiple cached write") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->CachedCpuWrite(c + Page, Page);
    memory_track->CachedCpuWrite(c + Page * 3, Page);
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page, Page));
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page * 3, Page));
    memory_track->FlushCachedWrites();
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 3, Page));
    memory_track->MarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 0);
}

TEST_CASE("MemoryTracker: Cached write unmarked") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->CachedCpuWrite(c + Page, Page);
    memory_track->UnmarkRegionAsCpuModified(c + Page, Page);
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page, Page));
    memory_track->FlushCachedWrites();
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    memory_track->MarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 0);
}

TEST_CASE("MemoryTracker: Cached write iterated") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    memory_track->CachedCpuWrite(c + Page, Page);
    int num = 0;
    memory_track->ForEachUploadRange(c, Word, [&](u64 offset, u64 size) { ++num; });
    REQUIRE(num == 0);
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page, Page));
    memory_track->FlushCachedWrites();
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    memory_track->MarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 0);
}

TEST_CASE("MemoryTracker: Cached write downloads") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    memory_track->UnmarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 64);
    memory_track->CachedCpuWrite(c + Page, Page);
    REQUIRE(rasterizer.Count() == 63);
    memory_track->MarkRegionAsGpuModified(c + Page, Page);
    int num = 0;
    memory_track->ForEachDownloadRangeAndClear(c, Word, [&](u64 offset, u64 size) { ++num; });
    REQUIRE(num == 0);
    num = 0;
    memory_track->ForEachUploadRange(c, Word, [&](u64 offset, u64 size) { ++num; });
    REQUIRE(num == 0);
    REQUIRE(!memory_track->IsRegionCpuModified(c + Page, Page));
    REQUIRE(memory_track->IsRegionGpuModified(c + Page, Page));
    memory_track->FlushCachedWrites();
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page));
    REQUIRE(!memory_track->IsRegionGpuModified(c + Page, Page));
    memory_track->MarkRegionAsCpuModified(c, Word);
    REQUIRE(rasterizer.Count() == 0);
}

TEST_CASE("MemoryTracker: FlushCachedWrites batching") {
    RasterizerInterface rasterizer;
    std::optional<MemoryTracker> memory_track(rasterizer);
    // Both Words are contiguous, so they reach the tracker as one coalesced batch
    memory_track->UnmarkRegionAsCpuModified(c, Word * 2);
    REQUIRE(rasterizer.UpdateCalls() == 1);
    const auto& calls = rasterizer.UpdateCallsList();
    REQUIRE(calls.size() == 1);
    REQUIRE(std::get<0>(calls[0]) == c);
    REQUIRE(std::get<1>(calls[0]) == Word * 2);
    REQUIRE(std::get<2>(calls[0]) == 1);
    // Cached writes stop tracking their pages right away
    memory_track->CachedCpuWrite(c + Page, Page);
    memory_track->CachedCpuWrite(c + Page * 2, Page);
    memory_track->CachedCpuWrite(c + Page * 4, Page);
    REQUIRE(rasterizer.UpdateCalls() == 4);
    REQUIRE(rasterizer.Count() == Word * 2 / Page - 3);
    // so flushing them has nothing left to report
    memory_track->FlushCachedWrites();
    REQUIRE(rasterizer.UpdateCalls() == 4);
    REQUIRE(memory_track->IsRegionCpuModified(c + Page, Page * 2));
    REQUIRE(memory_track->IsRegionCpuModified(c + Page * 4, Page));
}

TEST_CASE("DeviceMemoryManager: UpdatePagesCachedBatch basic") {
    Core::DeviceMemory device_memory;
    Tegra::MaxwellDeviceMemoryManager manager(device_memory.buffer.BackingBasePointer());
    // empty should be a no-op
    std::vector<std::pair<DAddr, size_t>> empty;
    manager.UpdatePagesCachedBatch(empty, 1);

    // small ranges should be accepted and not crash
    std::vector<std::pair<DAddr, size_t>> ranges;
    ranges.emplace_back(0, Core::Memory::YUZU_PAGESIZE);
    ranges.emplace_back(Core::Memory::YUZU_PAGESIZE, Core::Memory::YUZU_PAGESIZE);
    manager.UpdatePagesCachedBatch(ranges, 1);
    SUCCEED("UpdatePagesCachedBatch executed without error");
}
