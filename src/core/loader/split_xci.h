// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "common/common_types.h"
#include "core/file_sys/vfs/vfs_types.h"

namespace Loader {

struct SplitXciPartInfo {
    u32 part_index;
    /// Digit count in the extension after "xc" (e.g. xc00 -> 2, xc0 -> 1).
    std::size_t digit_width;
    /// True for `Title.xc.0` style; false for `Title.xc0` style.
    bool dotted_separator = false;
};

/// Returns true when @p extension is a split gamecard part such as xc0, xc01, XC2, ...
[[nodiscard]] bool IsSplitXciExtension(std::string_view extension);

/// Parses a split gamecard extension into its part index and digit width.
[[nodiscard]] std::optional<SplitXciPartInfo> ParseSplitXciExtension(std::string_view extension);

/// Parses a split gamecard extension into its part index (e.g. xc3 -> 3).
[[nodiscard]] std::optional<u32> GetSplitXciPartIndex(std::string_view extension);

/// True when @p extension is a split part whose index is zero (library entry point).
[[nodiscard]] bool IsSplitXciFirstPartExtension(std::string_view extension);

/// Strips a trailing .xc# suffix from a file name and returns the base name (per-game title).
[[nodiscard]] std::string GetSplitXciBaseName(std::string_view filename);

/** Builds a sibling part file name, preserving zero-padding from @p digit_width. */
[[nodiscard]] std::string FormatSplitXciPartFilename(std::string_view base_name, u32 part,
                                                     std::size_t digit_width);

/** Builds a sibling part file name using naming style from @p reference_part. */
[[nodiscard]] std::string FormatSplitXciPartFilename(std::string_view base_name, u32 part,
                                                     const SplitXciPartInfo& reference_part);

/**
 * Opens a split .xc# gamecard dump as a single concatenated virtual file, or nullptr when @p path
 * does not refer to a split XCI part. Parts are matched by file name only (e.g. Game A.xc0 with
 * Game A.xc1; Game B.xc0 is a separate dump).
 */
[[nodiscard]] FileSys::VirtualFile OpenSplitXciGameFile(const FileSys::VirtualFilesystem& vfs,
                                                        const std::string& path);

/** Concatenates split .xc# siblings that share the same base name in one directory. */
[[nodiscard]] FileSys::VirtualFile OpenSplitXciFromFirstPart(const FileSys::VirtualFile& part_file);

} // namespace Loader