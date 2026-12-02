// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// [test] CPU->GPU upload statistics (MiO redundant copies, Steamdeck-Experimental test build only).
// On with EDEN_TEST_UPLOAD_STATS set. Every few seconds the log gets one line per upload site: bytes copied,
// and how many of them were the same bytes as the last upload
//   host:  into the same host destination (same buffer and offset; same stage/binding for streamed uniforms),
//          with no GPU write to those pages since: these could be skipped;
//   guest: from the same guest address, into any destination (a new buffer included): NOT all skippable.
// Readbacks (rdb: GPU->CPU, written into guest memory): same_host = bytes already equal in guest memory.

#pragma once

#include <array>
#include <chrono>
#include <cstring>
#include <vector>
#include <cstdlib>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>

#include "common/cityhash.h"
#include "common/common_types.h"
#include "common/logging.h"

namespace VideoCommon::UploadStats {

enum Site : size_t { Buffer, Uniform, Texture, Readback, NumSites };

inline bool Enabled() {
    static const bool on = [] {
        const bool set = std::getenv("EDEN_TEST_UPLOAD_STATS") != nullptr;
        LOG_INFO(HW_GPU, "Test switch EDEN_TEST_UPLOAD_STATS: {}", set ? "ON" : "off");
        return set;
    }();
    return on;
}

struct Counts {
    u64 calls = 0, bytes = 0, same_host = 0, same_guest = 0;
};

class Stats {
public:
    static Stats& Get() {
        static Stats stats;
        return stats;
    }

    // One upload: host = the destination's identity (a buffer's address+size, or stage/binding),
    // offset = where in it, guest = the source address, data = the bytes. Split in 4 KiB guest pages.
    void Record(Site site, u64 host, u64 offset, u64 guest, std::span<const u8> data) {
        std::scoped_lock lock{mutex};
        Counts& c = window[site];
        ++c.calls;
        c.bytes += data.size();
        size_t done = 0;
        while (done < data.size()) {
            const u64 addr = guest + done;
            const size_t len = (std::min)(data.size() - done, static_cast<size_t>(PAGE - (addr & (PAGE - 1))));
            const u64 hash =
                Common::CityHash64(reinterpret_cast<const char*>(data.data() + done), len);
            const bool gpu_wrote = gpu_pages.erase(addr / PAGE) != 0;
            u64& host_slot = hosts[host][Key(offset + done, len)];
            if (host_slot == hash && !gpu_wrote) {
                c.same_host += len;
            }
            host_slot = hash;
            u64& guest_slot = guests[Key(addr, len) ^ (static_cast<u64>(site) << 62)];
            if (guest_slot == hash) {
                c.same_guest += len;
            }
            guest_slot = hash;
            done += len;
        }
        Report();
    }

    // A GPU->CPU readback: old = guest memory before, data = what is written over it.
    void RecordReadback(std::span<const u8> old, std::span<const u8> data) {
        std::scoped_lock lock{mutex};
        Counts& c = window[Readback];
        ++c.calls;
        c.bytes += data.size();
        for (size_t done = 0; done < data.size(); done += PAGE) {
            const size_t len = (std::min)(data.size() - done, static_cast<size_t>(PAGE));
            if (std::memcmp(old.data() + done, data.data() + done, len) == 0) {
                c.same_host += len;
            }
        }
        Report();
    }

    // A host buffer is gone: what was uploaded into it no longer counts.
    void DropHost(u64 host) {
        std::scoped_lock lock{mutex};
        hosts.erase(host);
    }

    // The GPU wrote these guest bytes: the next upload of them is not skippable.
    void GpuWrote(u64 guest, u64 size) {
        if (size == 0) {
            return;
        }
        std::scoped_lock lock{mutex};
        for (u64 page = guest / PAGE; page <= (guest + size - 1) / PAGE; ++page) {
            gpu_pages.insert(page);
        }
    }

    static u64 BufferKey(u64 cpu_addr, u64 size) {
        return cpu_addr ^ (size << 40) ^ (u64{1} << 63);
    }
    static u64 UniformKey(size_t stage, u32 binding, u64 guest, u32 size) {
        return guest ^ (u64{size} << 36) ^ (u64{stage} << 56) ^ (u64{binding} << 59);
    }

private:
    static constexpr u64 PAGE = 4096;

    static u64 Key(u64 a, u64 b) {
        return a ^ (b << 48) ^ (b >> 16);
    }

    void Report() {
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::seconds(5)) {
            return;
        }
        const double secs = std::chrono::duration<double>(now - last).count();
        last = now;
        static constexpr std::array names{"buf", "ubo", "tex", "rdb"};
        for (size_t i = 0; i < NumSites; ++i) {
            const Counts& c = window[i];
            total[i].calls += c.calls;
            total[i].bytes += c.bytes;
            total[i].same_host += c.same_host;
            total[i].same_guest += c.same_guest;
            const auto pct = [](u64 part, u64 all) { return all ? 100.0 * part / all : 0.0; };
            LOG_INFO(HW_GPU,
                     "UploadStats {}: {:.1f} MiB/s {:.0f} calls/s same_host {:.1f}% same_guest {:.1f}% | "
                     "total {:.0f} MiB same_host {:.1f}% same_guest {:.1f}%",
                     names[i], c.bytes / secs / 1048576.0, c.calls / secs, pct(c.same_host, c.bytes),
                     pct(c.same_guest, c.bytes), total[i].bytes / 1048576.0,
                     pct(total[i].same_host, total[i].bytes), pct(total[i].same_guest, total[i].bytes));
        }
        window = {};
    }

    std::mutex mutex;
    std::array<Counts, NumSites> window{}, total{};
    std::unordered_map<u64, std::unordered_map<u64, u64>> hosts;
    std::unordered_map<u64, u64> guests;
    std::unordered_set<u64> gpu_pages;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};

} // namespace VideoCommon::UploadStats
