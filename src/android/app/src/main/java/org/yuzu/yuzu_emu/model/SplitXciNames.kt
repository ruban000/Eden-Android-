// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.model

/** Naming helpers for FAT32 split gamecard dumps (`Title.xc0`, `Title.xc1`, …). */
object SplitXciNames {
    private val splitPartPattern = Regex("""^xc(\d+)$""", RegexOption.IGNORE_CASE)

    fun isSplitXciExtension(extension: String): Boolean {
        return splitPartPattern.matches(extension.lowercase())
    }

    fun isSplitXciFirstPart(extension: String): Boolean {
        val digits = splitPartPattern.find(extension.lowercase())?.groupValues?.get(1) ?: return false
        return digits.toIntOrNull() == 0
    }
}