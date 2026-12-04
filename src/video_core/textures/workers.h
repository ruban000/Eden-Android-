// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

import common.thread;

namespace Tegra::Texture {

Common::ThreadWorker& GetThreadWorkers();

}
