// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/loader/split_xci.h"

#include <algorithm>
#include <format>
#include <vector>

#include "common/fs/fs.h"
#include "common/logging.h"
#include "common/string_util.h"
#include "core/file_sys/vfs/vfs.h"
#include "core/file_sys/vfs/vfs_concat.h"

#ifdef __ANDROID__
#include "common/fs/fs_android.h"
#endif

namespace Loader {
namespace {

struct SplitPartName {
    std::string base_name;
    u32 part_index;
    std::size_t digit_width;
};

[[nodiscard]] std::string_view StripLeadingDot(std::string_view ext) {
    if (!ext.empty() && ext.front() == '.') {
        ext.remove_prefix(1);
    }
    return ext;
}

[[nodiscard]] std::optional<u32> ParseXcPartDigits(std::string_view digits) {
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
    return part;
}

[[nodiscard]] std::optional<SplitPartName> ParseSplitFilename(std::string_view filename) {
    const std::string lower = Common::ToLower(std::string(filename));

    const auto dotted = lower.rfind(".xc.");
    if (dotted != std::string::npos) {
        const auto digits = std::string_view(lower).substr(dotted + 4);
        if (const auto part = ParseXcPartDigits(digits)) {
            return SplitPartName{
                .base_name = std::string(filename.substr(0, dotted)),
                .part_index = *part,
                .digit_width = digits.size(),
            };
        }
    }

    const auto dot = lower.rfind('.');
    if (dot == std::string::npos || dot + 1 >= lower.size()) {
        return std::nullopt;
    }

    const auto ext = std::string_view(lower).substr(dot + 1);
    if (ext.size() < 3 || ext.rfind("xc", 0) != 0) {
        return std::nullopt;
    }

    const auto digits = ext.substr(2);
    if (const auto part = ParseXcPartDigits(digits)) {
        return SplitPartName{
            .base_name = std::string(filename.substr(0, dot)),
            .part_index = *part,
            .digit_width = digits.size(),
        };
    }

    return std::nullopt;
}

[[nodiscard]] bool SplitBaseNamesEqual(std::string_view left, std::string_view right) {
    return Common::ToLower(std::string(left)) == Common::ToLower(std::string(right));
}

[[nodiscard]] std::vector<std::string> CollectPartsInDirectory(FileSys::VfsFilesystem& vfs,
                                                               const std::string& dir_name,
                                                               std::string_view base_name) {
    const auto dir = vfs.OpenDirectory(dir_name, FileSys::OpenMode::Read);
    if (!dir) {
        return {};
    }

    std::vector<std::pair<u32, std::string>> found;
    for (const auto& child : dir->GetFiles()) {
        if (const auto parsed = ParseSplitFilename(child->GetName())) {
            if (SplitBaseNamesEqual(parsed->base_name, base_name)) {
                found.emplace_back(parsed->part_index,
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

[[nodiscard]] FileSys::VirtualFile OpenFromPartPaths(std::string_view base_name,
                                                     std::vector<std::string> part_paths,
                                                     FileSys::VfsFilesystem& vfs,
                                                     bool require_multiple) {
    if (part_paths.empty()) {
        return nullptr;
    }

    std::vector<FileSys::VirtualFile> parts;
    parts.reserve(part_paths.size());
    for (const auto& part_path : part_paths) {
        auto file = vfs.OpenFile(part_path, FileSys::OpenMode::Read);
        if (!file) {
            LOG_ERROR(Loader, "Failed to open split XCI part: {}", part_path);
            return nullptr;
        }
        parts.push_back(std::move(file));
    }

    if (parts.size() < 2) {
        return require_multiple ? nullptr : parts.front();
    }

    LOG_INFO(Loader, "Opened split XCI '{}' from {} part(s)", base_name, parts.size());
    return FileSys::ConcatenatedVfsFile::MakeConcatenatedFile(std::format("{}.xci", base_name),
                                                              std::move(parts));
}

[[nodiscard]] FileSys::VirtualFile OpenSplitXciOnFilesystem(FileSys::VfsFilesystem& vfs,
                                                            const std::string& path) {
    std::string dir_name;
    std::string filename;
    std::string extension;
    Common::SplitPath(path, &dir_name, &filename, &extension);

    const auto parsed = ParseSplitFilename(filename);
    if (!parsed.has_value() && !IsSplitXciExtension(StripLeadingDot(extension))) {
        return nullptr;
    }

    const std::string base_name = parsed ? parsed->base_name : filename;

    std::vector<std::string> part_paths;
#ifdef __ANDROID__
    if (Common::FS::Android::IsContentUri(path)) {
        part_paths = Common::FS::Android::ListSplitXciPartPaths(path);
        if (part_paths.empty()) {
            for (u32 part = 0; part < 64; ++part) {
                const auto resolved =
                    Common::FS::Android::ResolveSplitXciPart(path, part);
                if (resolved.empty()) {
                    if (!part_paths.empty()) {
                        break;
                    }
                    continue;
                }
                part_paths.push_back(resolved);
            }
        }
    }
#endif
    if (part_paths.empty() && !dir_name.empty()) {
        part_paths = CollectPartsInDirectory(vfs, dir_name, base_name);
    }
    if (part_paths.empty()) {
        part_paths.push_back(path);
    }

    return OpenFromPartPaths(base_name, std::move(part_paths), vfs, parsed.has_value());
}

} // Anonymous namespace

bool IsSplitXciExtension(std::string_view extension) {
    extension = StripLeadingDot(extension);
    const auto lower = Common::ToLower(std::string(extension));
    if (lower.size() < 3 || lower.rfind("xc", 0) != 0) {
        return false;
    }
    return ParseXcPartDigits(std::string_view(lower).substr(2)).has_value();
}

bool IsSplitXciFirstPartExtension(std::string_view extension) {
    extension = StripLeadingDot(extension);
    const auto lower = Common::ToLower(std::string(extension));
    if (lower.size() < 3 || lower.rfind("xc", 0) != 0) {
        return false;
    }
    const auto digits = std::string_view(lower).substr(2);
    const auto part = ParseXcPartDigits(digits);
    return part.has_value() && *part == 0;
}

FileSys::VirtualFile OpenSplitXciGameFile(const FileSys::VirtualFilesystem& vfs,
                                          const std::string& path) {
    if (!vfs) {
        return nullptr;
    }
    return OpenSplitXciOnFilesystem(*vfs, path);
}

FileSys::VirtualFile OpenSplitXciFromFirstPart(const FileSys::VirtualFile& part_file) {
    if (!part_file) {
        return nullptr;
    }

    const auto parsed = ParseSplitFilename(part_file->GetName());
    if (!parsed) {
        return nullptr;
    }

#ifdef __ANDROID__
    const auto backing = part_file->GetBackingFilePath();
    if (!backing.empty() && Common::FS::Android::IsContentUri(std::string(backing))) {
        if (auto* host_fs = part_file->GetHostFilesystem()) {
            return OpenSplitXciOnFilesystem(*host_fs, std::string(backing));
        }
    }
#endif

    const auto parent = part_file->GetContainingDirectory();
    if (!parent) {
        return nullptr;
    }

    const auto& base_name = parsed->base_name;
    std::vector<std::pair<u32, FileSys::VirtualFile>> found;
    for (const auto& child : parent->GetFiles()) {
        if (const auto child_parsed = ParseSplitFilename(child->GetName())) {
            if (SplitBaseNamesEqual(child_parsed->base_name, base_name)) {
                found.emplace_back(child_parsed->part_index, child);
            }
        }
    }

    std::sort(found.begin(), found.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });

    std::vector<FileSys::VirtualFile> parts;
    parts.reserve(found.size());
    for (auto& entry : found) {
        parts.push_back(std::move(entry.second));
    }

    if (parts.size() < 2) {
        return nullptr;
    }

    return FileSys::ConcatenatedVfsFile::MakeConcatenatedFile(std::format("{}.xci", base_name),
                                                              std::move(parts));
}

} // namespace Loader