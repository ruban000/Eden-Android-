// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/loader/split_xci.h"

#include <algorithm>
#include <format>
#include <vector>

#include "common/fs/fs.h"
#include "common/fs/path_util.h"
#include "common/string_util.h"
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

[[nodiscard]] std::string BuildSplitXciPartPath(const std::string& dir_name,
                                                std::string_view base_name, u32 part,
                                                std::size_t digit_width) {
    return std::format("{}/{}", dir_name, FormatSplitXciPartFilename(base_name, part, digit_width));
}

[[nodiscard]] std::size_t DigitWidthForPart(std::size_t reference_width, u32 part) {
    const auto min_width = std::to_string(part).size();
    return std::max(reference_width, min_width);
}

} // Anonymous namespace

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

std::string GetSplitXciBaseName(std::string_view filename) {
    const auto dot = filename.find_last_of('.');
    if (dot == std::string_view::npos) {
        return std::string(filename);
    }

    const auto extension = filename.substr(dot + 1);
    if (!IsSplitXciExtension(extension)) {
        return std::string(filename);
    }

    return std::string(filename.substr(0, dot));
}

std::string FormatSplitXciPartFilename(std::string_view base_name, u32 part,
                                       std::size_t digit_width) {
    const auto width = DigitWidthForPart(digit_width, part);
    if (width <= 1) {
        return std::format("{}.xc{}", base_name, part);
    }
    return std::format("{}.xc{:0{}d}", base_name, part, width);
}

FileSys::VirtualFile OpenSplitXciGameFile(const FileSys::VirtualFilesystem& vfs,
                                          const std::string& path) {
    std::string dir_name;
    std::string filename;
    std::string extension;
    Common::SplitPath(path, &dir_name, &filename, &extension);
    if (extension.empty() && !filename.empty()) {
        extension = std::string(Common::FS::GetExtensionFromFilename(filename));
    }

    const auto part_info = ParseSplitXciExtension(extension);
    if (!part_info) {
        return nullptr;
    }

    const auto base_name = GetSplitXciBaseName(filename);
    std::size_t digit_width = part_info->digit_width;
    std::string part0_path = path;

#ifdef __ANDROID__
    if (Common::FS::Android::IsContentUri(path)) {
        part0_path = Common::FS::Android::ResolveSplitXciPart(path, 0);
        if (part0_path.empty()) {
            return nullptr;
        }
        const auto part0_name = Common::FS::Android::GetFilename(part0_path);
        const auto dot = part0_name.find_last_of('.');
        if (dot != std::string::npos) {
            if (const auto part0_ext = ParseSplitXciExtension(part0_name.substr(dot + 1))) {
                digit_width = part0_ext->digit_width;
            }
        }
    } else
#endif
    {
        if (part_info->part_index != 0) {
            part0_path = BuildSplitXciPartPath(dir_name, base_name, 0, digit_width);
        }
    }

    std::vector<FileSys::VirtualFile> concat;
    constexpr u32 kMaxSplitParts = 256;
    for (u32 part = 0; part < kMaxSplitParts; ++part) {
        std::string part_path;
#ifdef __ANDROID__
        if (Common::FS::Android::IsContentUri(part0_path)) {
            part_path = Common::FS::Android::ResolveSplitXciPart(part0_path, part);
            if (part_path.empty()) {
                break;
            }
        } else
#endif
        {
            part_path = BuildSplitXciPartPath(dir_name, base_name, part, digit_width);
            if (!Common::FS::Exists(part_path)) {
                break;
            }
        }

        auto part_file = vfs->OpenFile(part_path, FileSys::OpenMode::Read);
        if (!part_file) {
            break;
        }

        concat.push_back(std::move(part_file));
    }

    if (concat.empty()) {
        return nullptr;
    }

    if (concat.size() == 1) {
        return concat.front();
    }

    return FileSys::ConcatenatedVfsFile::MakeConcatenatedFile(
        std::format("{}.xci", base_name), std::move(concat));
}

FileSys::VirtualFile OpenSplitXciFromFirstPart(const FileSys::VirtualFile& part_file) {
    if (!part_file) {
        return nullptr;
    }

    const auto filename = part_file->GetName();
    const auto extension =
        Common::ToLower(std::string(Common::FS::GetExtensionFromFilename(filename)));
    const auto part_info = ParseSplitXciExtension(extension);
    if (!part_info || part_info->part_index != 0) {
        return nullptr;
    }

    const auto base_name = GetSplitXciBaseName(filename);
    const auto parent = part_file->GetContainingDirectory();
    if (!parent) {
        return nullptr;
    }

    std::vector<FileSys::VirtualFile> concat;
    constexpr u32 kMaxSplitParts = 256;
    for (u32 part = 0; part < kMaxSplitParts; ++part) {
        auto next = parent->GetFile(FormatSplitXciPartFilename(base_name, part, part_info->digit_width));
        if (!next) {
            break;
        }
        concat.push_back(std::move(next));
    }

    if (concat.size() <= 1) {
        return nullptr;
    }

    return FileSys::ConcatenatedVfsFile::MakeConcatenatedFile(
        std::format("{}.xci", base_name), std::move(concat));
}

} // namespace Loader