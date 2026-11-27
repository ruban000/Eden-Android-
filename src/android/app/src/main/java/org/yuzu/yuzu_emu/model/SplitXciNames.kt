// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.model

/** FAT32 split gamecard dumps (`Title.xc0`, `Title.xc1`, `Title.xc.0`, …). */
object SplitXciNames {
    private val splitPartExt = Regex("""^xc(\d+)$""", RegexOption.IGNORE_CASE)
    private val splitDotted = Regex("""\.xc\.(\d+)$""", RegexOption.IGNORE_CASE)

    data class FileInfo(
        val baseName: String,
        val partIndex: Int,
        val digitWidth: Int,
        val dottedSeparator: Boolean,
    )

    fun parseFilename(filename: String): FileInfo? {
        splitDotted.find(filename)?.let { match ->
            val digits = match.groupValues[1]
            val part = digits.toIntOrNull() ?: return null
            return FileInfo(filename.substring(0, match.range.first), part, digits.length, true)
        }

        val dot = filename.lastIndexOf('.')
        if (dot <= 0) {
            return null
        }
        val match = splitPartExt.find(filename.substring(dot + 1)) ?: return null
        val digits = match.groupValues[1]
        val part = digits.toIntOrNull() ?: return null
        return FileInfo(filename.substring(0, dot), part, digits.length, false)
    }

    fun extensionFromFilename(filename: String): String {
        parseFilename(filename)?.let { info ->
            val width = maxOf(info.digitWidth, info.partIndex.toString().length)
            return if (width <= 1) {
                "xc${info.partIndex}"
            } else {
                "xc${info.partIndex.toString().padStart(width, '0')}"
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

    fun isSplitXciExtension(extension: String): Boolean =
        splitPartExt.matches(extension.lowercase())

    fun isLowestPartAmongSiblings(info: FileInfo, siblingFilenames: Collection<String>): Boolean {
        var minPart = info.partIndex
        for (name in siblingFilenames) {
            val other = parseFilename(name) ?: continue
            if (other.baseName.equals(info.baseName, ignoreCase = true)) {
                minPart = minOf(minPart, other.partIndex)
            }
        }
        return info.partIndex == minPart
    }
}