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
                                                const SplitXciPartInfo& reference_part) {
    return std::format("{}/{}", dir_name,
                       FormatSplitXciPartFilename(base_name, part, reference_part));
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

[[nodiscard]] std::optional<std::pair<std::string, SplitXciPartInfo>>
ParseSplitXciFilename(std::string_view filename) {
    const std::string lower = Common::ToLower(std::string(filename));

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
        return std::format("{}.xc.{:0{}d}", base_name, part, width);
    }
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

    SplitXciPartInfo reference_part = *part_info;
    std::string part0_path = path;

#ifdef __ANDROID__
    if (Common::FS::Android::IsContentUri(path)) {
        part0_path = Common::FS::Android::ResolveSplitXciPart(path, 0);
        if (part0_path.empty()) {
            return nullptr;
        }
        const auto part0_name = Common::FS::Android::GetFilename(part0_path);
        if (const auto part0_parsed = ParseSplitXciFilename(part0_name)) {
            reference_part = part0_parsed->second;
            base_name = part0_parsed->first;
        }
    } else
#endif
    {
        if (reference_part.part_index != 0) {
            part0_path = BuildSplitXciPartPath(dir_name, base_name, 0, reference_part);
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
            part_path = BuildSplitXciPartPath(dir_name, base_name, part, reference_part);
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
    const auto parsed = ParseSplitXciFilename(filename);
    if (!parsed || parsed->second.part_index != 0) {
        return nullptr;
    }

    const auto& base_name = parsed->first;
    const auto& part_info = parsed->second;
    const auto parent = part_file->GetContainingDirectory();
    if (!parent) {
        return nullptr;
    }

    std::vector<FileSys::VirtualFile> concat;
    constexpr u32 kMaxSplitParts = 256;
    for (u32 part = 0; part < kMaxSplitParts; ++part) {
        auto next = parent->GetFile(FormatSplitXciPartFilename(base_name, part, part_info));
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