// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.model

import java.io.File

// Handle the file, its ID, game title for displaying the name, and the date.
data class Screenshot(
    val file: File,
    val programIdHex: String,
    val gameTitle: String,
    val formattedDate: String
)