// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "common/common_types.h"
#include "core/file_sys/vfs/vfs_types.h"

namespace Loader {

[[nodiscard]] bool IsSplitXciExtension(std::string_view extension);
[[nodiscard]] bool IsSplitXciFirstPartExtension(std::string_view extension);

[[nodiscard]] FileSys::VirtualFile OpenSplitXciGameFile(const FileSys::VirtualFilesystem& vfs,
                                                        const std::string& path);

[[nodiscard]] FileSys::VirtualFile OpenSplitXciFromFirstPart(const FileSys::VirtualFile& part_file);

} // namespace Loader