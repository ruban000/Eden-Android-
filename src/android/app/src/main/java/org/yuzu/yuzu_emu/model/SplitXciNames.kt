// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.model

/** Naming helpers for FAT32 split gamecard dumps (`Title.xc0`, `Title.xc1`, `Title.xc.0`, …). */
object SplitXciNames {
    private val splitPartPattern = Regex("""^xc(\d+)$""", RegexOption.IGNORE_CASE)
    private val splitDottedSuffix = Regex("""\.xc\.(\d+)$""", RegexOption.IGNORE_CASE)
    /** e.g. `Title.0.xc` / `Title.01.xc` (FAT32-style numeric segment before `.xc`). */
    private val splitNumericBeforeXc = Regex("""\.(\d+)\.xc$""", RegexOption.IGNORE_CASE)

    data class FileInfo(
        val baseName: String,
        val partIndex: Int,
        val digitWidth: Int,
        val dottedSeparator: Boolean,
    )

    fun parseFilename(filename: String): FileInfo? {
        splitNumericBeforeXc.find(filename)?.let { match ->
            val digits = match.groupValues[1]
            val part = digits.toIntOrNull() ?: return null
            val base = filename.substring(0, match.range.first)
            if (base.isEmpty()) {
                return null
            }
            return FileInfo(base, part, digits.length, false)
        }

        splitDottedSuffix.find(filename)?.let { match ->
            val digits = match.groupValues[1]
            val part = digits.toIntOrNull() ?: return null
            val base = filename.substring(0, match.range.first)
            if (base.isEmpty()) {
                return null
            }
            return FileInfo(base, part, digits.length, true)
        }

        val dot = filename.lastIndexOf('.')
        if (dot <= 0) {
            return null
        }
        val extension = filename.substring(dot + 1)
        val partMatch = splitPartPattern.find(extension.lowercase()) ?: return null
        val digits = partMatch.groupValues[1]
        val part = digits.toIntOrNull() ?: return null
        return FileInfo(filename.substring(0, dot), part, digits.length, false)
    }

    /** Normalized split extension (`xc0`, `xc00`, …) for format lists; falls back to last segment. */
    fun extensionFromFilename(filename: String): String {
        parseFilename(filename)?.let { info ->
            return if (info.digitWidth <= 1) {
                "xc${info.partIndex}"
            } else {
                "xc${info.partIndex.toString().padStart(info.digitWidth, '0')}"
            }
        }
        return filename.substringAfterLast('.', "").lowercase()
    }

    fun formatPartFilename(info: FileInfo, part: Int): String {
        val width = maxOf(info.digitWidth, part.toString().length)
        return if (info.dottedSeparator) {
            if (width <= 1) {
                "${info.baseName}.xc.$part"
            } else {
                "${info.baseName}.xc.${part.toString().padStart(width, '0')}"
            }
        } else if (width <= 1) {
            "${info.baseName}.xc$part"
        } else {
            "${info.baseName}.xc${part.toString().padStart(width, '0')}"
        }
    }

    fun isSplitXciExtension(extension: String): Boolean {
        return splitPartPattern.matches(extension.lowercase())
    }

    fun isSplitXciFirstPart(extension: String): Boolean {
        val digits = splitPartPattern.find(extension.lowercase())?.groupValues?.get(1) ?: return false
        return digits.toIntOrNull() == 0
    }

    fun isSplitXciFirstPartFilename(filename: String): Boolean {
        return parseFilename(filename)?.partIndex == 0
    }

    /** Library list entry: lowest-numbered part for this basename in the same folder (supports 1-based xc01… sets). */
    fun isLowestPartAmongSiblings(info: FileInfo, siblingFilenames: Collection<String>): Boolean {
        var minPart = info.partIndex
        siblingFilenames.forEach { name ->
            val other = parseFilename(name) ?: return@forEach
            if (other.baseName.equals(info.baseName, ignoreCase = true)) {
                minPart = minOf(minPart, other.partIndex)
            }
        }
        return info.partIndex == minPart
    }
}