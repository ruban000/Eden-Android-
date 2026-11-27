// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/loader/split_xci.h"

#include <algorithm>
#include <format>
#include <vector>

#include "common/fs/fs.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "common/string_util.h"
#include "core/file_sys/vfs/vfs.h"
#include "core/file_sys/vfs/vfs_concat.h"

#ifdef __ANDROID__
#include "common/fs/fs_android.h"
#endif

namespace Loader {

namespace {

[[nodiscard]] std::string_view NormalizeSplitPartExtension(std::string_view extension) {
    if (!extension.empty() && extension.front() == '.') {
        extension.remove_prefix(1);
    }
    return extension;
}

[[nodiscard]] std::optional<SplitXciPartInfo> ParseExtensionAsSplitXci(std::string_view extension) {
    extension = NormalizeSplitPartExtension(extension);
    const auto lower = Common::ToLower(std::string(extension));
    if (lower.size() < 3 || lower.rfind("xc", 0) != 0) {
        return std::nullopt;
    }

    const auto digits = std::string_view(lower).substr(2);
    if (digits.empty()) {
        return std::nullopt;
    }

    u32 part = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        part = part * 10 + static_cast<u32>(c - '0');
    }

    return SplitXciPartInfo{
        .part_index = part,
        .digit_width = digits.size(),
    };
}

[[nodiscard]] std::size_t DigitWidthForPart(std::size_t reference_width, u32 part) {
    const auto min_width = std::to_string(part).size();
    return std::max(reference_width, min_width);
}

[[nodiscard]] bool SplitBaseNamesEqual(std::string_view left, std::string_view right) {
    return Common::ToLower(std::string(left)) == Common::ToLower(std::string(right));
}

} // Anonymous namespace

#ifdef __ANDROID__
namespace {

[[nodiscard]] std::vector<std::string> CollectSplitPartPathsByResolve(std::string_view anchor_path) {
    std::vector<std::string> paths;
    constexpr u32 kMaxSplitParts = 256;
    bool found_any = false;
    for (u32 part = 0; part < kMaxSplitParts; ++part) {
        const auto part_path =
            Common::FS::Android::ResolveSplitXciPart(std::string(anchor_path), part);
        if (part_path.empty()) {
            if (found_any) {
                break;
            }
            continue;
        }
        found_any = true;
        paths.push_back(part_path);
    }
    return paths;
}

} // Anonymous namespace

#endif

bool IsSplitXciExtension(std::string_view extension) {
    return ParseExtensionAsSplitXci(extension).has_value();
}

std::optional<SplitXciPartInfo> ParseSplitXciExtension(std::string_view extension) {
    return ParseExtensionAsSplitXci(extension);
}

std::optional<u32> GetSplitXciPartIndex(std::string_view extension) {
    if (const auto info = ParseExtensionAsSplitXci(extension)) {
        return info->part_index;
    }
    return std::nullopt;
}

bool IsSplitXciFirstPartExtension(std::string_view extension) {
    const auto info = ParseExtensionAsSplitXci(extension);
    return info.has_value() && info->part_index == 0;
}

[[nodiscard]] std::optional<std::pair<std::string, SplitXciPartInfo>>
ParseSplitXciFilename(std::string_view filename) {
    const std::string lower = Common::ToLower(std::string(filename));

    if (lower.size() >= 4 && lower.ends_with(".xc")) {
        const auto xc_pos = lower.rfind(".xc");
        const auto num_start = lower.rfind('.', xc_pos == 0 ? 0 : xc_pos - 1);
        if (num_start != std::string_view::npos && num_start + 1 < xc_pos) {
            const auto digits = std::string_view(lower).substr(num_start + 1, xc_pos - num_start - 1);
            if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string_view::npos) {
                u32 part = 0;
                for (const char c : digits) {
                    part = part * 10 + static_cast<u32>(c - '0');
                }
                return std::make_pair(std::string(filename.substr(0, num_start)),
                                      SplitXciPartInfo{
                                          .part_index = part,
                                          .digit_width = digits.size(),
                                          .dotted_separator = false,
                                      });
            }
        }
    }

    const auto dotted = lower.rfind(".xc.");
    if (dotted != std::string::npos) {
        const auto digits = std::string_view(lower).substr(dotted + 4);
        if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string_view::npos) {
            u32 part = 0;
            for (const char c : digits) {
                part = part * 10 + static_cast<u32>(c - '0');
            }
            return std::make_pair(std::string(filename.substr(0, dotted)),
                                  SplitXciPartInfo{
                                      .part_index = part,
                                      .digit_width = digits.size(),
                                      .dotted_separator = true,
                                  });
        }
    }

    const auto dot = lower.rfind('.');
    if (dot == std::string::npos) {
        return std::nullopt;
    }

    if (const auto part_info = ParseExtensionAsSplitXci(std::string_view(lower).substr(dot + 1))) {
        return std::make_pair(std::string(filename.substr(0, dot)), *part_info);
    }

    return std::nullopt;
}

std::string GetSplitXciBaseName(std::string_view filename) {
    if (const auto parsed = ParseSplitXciFilename(filename)) {
        return parsed->first;
    }
    return std::string(filename);
}

std::string FormatSplitXciPartFilename(std::string_view base_name, u32 part,
                                       std::size_t digit_width) {
    SplitXciPartInfo info{
        .part_index = part,
        .digit_width = digit_width,
        .dotted_separator = false,
    };
    return FormatSplitXciPartFilename(base_name, part, info);
}

std::string FormatSplitXciPartFilename(std::string_view base_name, u32 part,
                                       const SplitXciPartInfo& reference_part) {
    const auto width = DigitWidthForPart(reference_part.digit_width, part);
    if (reference_part.dotted_separator) {
        if (width <= 1) {
            return std::format("{}.xc.{}", base_name, part);
        }
        return std::format("{}.xc.{:0{}d}", base_name, part, width, width);
    }
    if (width <= 1) {
        return std::format("{}.xc{}", base_name, part);
    }
    return std::format("{}.xc{:0{}d}", base_name, part, width);
}

[[nodiscard]] std::vector<std::string> CollectSplitXciPartPathsInDirectory(
    FileSys::VfsFilesystem& vfs, const std::string& dir_name, std::string_view base_name) {
    const auto dir = vfs.OpenDirectory(dir_name, FileSys::OpenMode::Read);
    if (!dir) {
        return {};
    }

    std::vector<std::pair<u32, std::string>> found;
    for (const auto& child : dir->GetFiles()) {
        if (const auto parsed = ParseSplitXciFilename(child->GetName())) {
            if (SplitBaseNamesEqual(parsed->first, base_name)) {
                found.emplace_back(parsed->second.part_index,
                                   std::format("{}/{}", dir_name, child->GetName()));
            }
        }
    }

    std::sort(found.begin(), found.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    std::vector<std::string> paths;
    paths.reserve(found.size());
    for (auto& entry : found) {
        paths.push_back(std::move(entry.second));
    }
    return paths;
}

#ifdef __ANDROID__
[[nodiscard]] static void SortAndFilterAndroidPartPaths(std::vector<std::string>& part_paths,
                                                        std::string_view base_name) {
    std::vector<std::pair<u32, std::string>> indexed;
    indexed.reserve(part_paths.size());
    for (auto& part_path : part_paths) {
        const auto name = Common::FS::Android::GetFilename(part_path);
        const auto parsed = ParseSplitXciFilename(name);
        if (!parsed || !SplitBaseNamesEqual(parsed->first, base_name)) {
            continue;
        }
        indexed.emplace_back(parsed->second.part_index, std::move(part_path));
    }
    std::sort(indexed.begin(), indexed.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    part_paths.clear();
    part_paths.reserve(indexed.size());
    for (auto& entry : indexed) {
        part_paths.push_back(std::move(entry.second));
    }
}
#endif

[[nodiscard]] static FileSys::VirtualFile OpenSplitXciGameFileOnFilesystem(
    FileSys::VfsFilesystem& vfs, const std::string& path) {
    std::string dir_name;
    std::string filename;
    std::string extension;
    Common::SplitPath(path, &dir_name, &filename, &extension);
    if (extension.empty() && !filename.empty()) {
        extension = std::string(Common::FS::GetExtensionFromFilename(filename));
    }

    std::optional<SplitXciPartInfo> part_info = ParseSplitXciExtension(extension);
    std::string base_name;
    if (const auto parsed = ParseSplitXciFilename(filename)) {
        base_name = parsed->first;
        part_info = parsed->second;
    } else if (!part_info) {
        return nullptr;
    } else {
        base_name = GetSplitXciBaseName(filename);
    }

    std::vector<std::string> part_paths;
#ifdef __ANDROID__
    if (Common::FS::Android::IsContentUri(path)) {
        part_paths = Common::FS::Android::ListSplitXciPartPaths(path);
        // Only use per-index JNI resolve when listing found nothing (resolve is expensive).
        if (part_paths.empty()) {
            part_paths = CollectSplitPartPathsByResolve(path);
        }
        if (!part_paths.empty()) {
            SortAndFilterAndroidPartPaths(part_paths, base_name);
        }
    }
#endif
    if (part_paths.empty() && !dir_name.empty()) {
#ifdef __ANDROID__
        const bool content_backed = Common::FS::Android::IsContentUri(path) ||
                                    Common::FS::Android::IsContentUri(dir_name);
        if (!content_backed) {
            part_paths = CollectSplitXciPartPathsInDirectory(vfs, dir_name, base_name);
        }
#else
        part_paths = CollectSplitXciPartPathsInDirectory(vfs, dir_name, base_name);
#endif
    }
    const bool known_split = part_info.has_value() || ParseSplitXciFilename(filename).has_value();
    if (part_paths.empty()) {
        if (known_split) {
            return nullptr;
        }
        part_paths.push_back(path);
    }

    std::vector<FileSys::VirtualFile> concat;
    concat.reserve(part_paths.size());
    for (const auto& part_path : part_paths) {
        auto part_file = vfs.OpenFile(part_path, FileSys::OpenMode::Read);
        if (!part_file) {
            LOG_ERROR(Loader, "Failed to open split XCI part: {}", part_path);
            return nullptr;
        }
        concat.push_back(std::move(part_file));
    }

    if (concat.empty()) {
        return nullptr;
    }

    if (part_paths.size() == 1) {
        if (known_split) {
            return nullptr;
        }
        return concat.front();
    }

    if (concat.size() < 2) {
        return nullptr;
    }

    LOG_INFO(Loader, "Opened split XCI '{}' from {} SAF part(s)", base_name, concat.size());

    return FileSys::ConcatenatedVfsFile::MakeConcatenatedFile(
        std::format("{}.xci", base_name), std::move(concat));
}

FileSys::VirtualFile OpenSplitXciGameFile(const FileSys::VirtualFilesystem& vfs,
                                          const std::string& path) {
    if (!vfs) {
        return nullptr;
    }
    return OpenSplitXciGameFileOnFilesystem(*vfs, path);
}

FileSys::VirtualFile OpenSplitXciFromFirstPart(const FileSys::VirtualFile& part_file) {
    if (!part_file) {
        return nullptr;
    }

    const std::string& vfs_name = part_file->GetName();
    if (!ParseSplitXciFilename(vfs_name).has_value() && vfs_name.size() >= 4 &&
        vfs_name.compare(vfs_name.size() - 4, 4, ".xci") == 0) {
        return part_file;
    }

#ifdef __ANDROID__
    const auto backing = part_file->GetBackingFilePath();
    if (!backing.empty() && Common::FS::Android::IsContentUri(std::string(backing))) {
        if (auto* host_fs = part_file->GetHostFilesystem()) {
            return OpenSplitXciGameFileOnFilesystem(*host_fs, std::string(backing));
        }
    }
#endif

    const auto filename = part_file->GetName();
    const auto parsed = ParseSplitXciFilename(filename);
    if (!parsed) {
        return nullptr;
    }

    const auto& base_name = parsed->first;
    const auto parent = part_file->GetContainingDirectory();
    if (!parent) {
        return nullptr;
    }

    std::vector<std::pair<u32, FileSys::VirtualFile>> found;
    for (const auto& child : parent->GetFiles()) {
        if (const auto child_parsed = ParseSplitXciFilename(child->GetName())) {
            if (SplitBaseNamesEqual(child_parsed->first, base_name)) {
                found.emplace_back(child_parsed->second.part_index, child);
            }
        }
    }

    std::sort(found.begin(), found.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    std::vector<FileSys::VirtualFile> concat;
    concat.reserve(found.size());
    for (auto& entry : found) {
        concat.push_back(std::move(entry.second));
    }

    if (concat.size() < 2) {
        return nullptr;
    }

    return FileSys::ConcatenatedVfsFile::MakeConcatenatedFile(
        std::format("{}.xci", base_name), std::move(concat));
}

} // namespace Loader