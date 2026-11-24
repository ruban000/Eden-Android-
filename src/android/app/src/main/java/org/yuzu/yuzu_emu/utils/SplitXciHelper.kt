// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.net.Uri
import android.provider.DocumentsContract
import androidx.core.net.toUri
import java.io.File
import org.yuzu.yuzu_emu.YuzuApplication

object SplitXciHelper {
    private fun filenameForPath(path: String): String {
        return if (DocumentsTree.isNativePath(path)) {
            YuzuApplication.documentsTree!!.getFilename(path)
        } else {
            FileUtil.getFilename(path.toUri())
        }
    }
    private val splitPartPattern = Regex("""^xc(\d+)$""", RegexOption.IGNORE_CASE)

    data class PartInfo(val partIndex: Int, val digitWidth: Int)

    fun parsePartInfo(extension: String): PartInfo? {
        val match = splitPartPattern.find(extension.lowercase()) ?: return null
        val digits = match.groupValues[1]
        return PartInfo(
            partIndex = digits.toIntOrNull() ?: return null,
            digitWidth = digits.length
        )
    }

    fun isSplitXciExtension(extension: String): Boolean {
        return parsePartInfo(extension) != null
    }

    fun isSplitXciFirstPart(extension: String): Boolean {
        return parsePartInfo(extension)?.partIndex == 0
    }

    fun splitXciBaseName(filename: String): String? {
        val dot = filename.lastIndexOf('.')
        if (dot <= 0) {
            return null
        }
        val extension = filename.substring(dot + 1)
        if (!isSplitXciExtension(extension)) {
            return null
        }
        return filename.substring(0, dot)
    }

    fun formatPartFilename(baseName: String, partIndex: Int, digitWidth: Int): String {
        val width = maxOf(digitWidth, partIndex.toString().length)
        return if (width <= 1) {
            "$baseName.xc$partIndex"
        } else {
            "$baseName.xc${partIndex.toString().padStart(width, '0')}"
        }
    }

    fun resolveSplitXciPart(anyPartPath: String, partIndex: Int): String {
        val part0Path = part0Path(anyPartPath) ?: return ""
        val part0Name = filenameForPath(part0Path)
        val baseName = splitXciBaseName(part0Name) ?: return ""
        val part0Extension = part0Name.substring(part0Name.lastIndexOf('.') + 1)
        val digitWidth = parsePartInfo(part0Extension)?.digitWidth ?: 1

        if (partIndex == 0) {
            return part0Path
        }

        val parentUri = parentUriForSiblingLookup(part0Path.toUri()) ?: return ""
        val targetName = formatPartFilename(baseName, partIndex, digitWidth)

        for (file in FileUtil.listFiles(parentUri)) {
            if (!file.isDirectory && file.filename.equals(targetName, ignoreCase = true)) {
                return file.uri.toString()
            }
        }
        return ""
    }

    private fun part0Path(anyPartPath: String): String? {
        val filename = filenameForPath(anyPartPath)
        val baseName = splitXciBaseName(filename) ?: return anyPartPath
        val extension = filename.substring(filename.lastIndexOf('.') + 1)
        val partInfo = parsePartInfo(extension) ?: return anyPartPath
        if (partInfo.partIndex == 0) {
            return anyPartPath
        }

        val parentUri = parentUriForSiblingLookup(anyPartPath.toUri()) ?: return null
        val targetName = formatPartFilename(baseName, 0, partInfo.digitWidth)

        for (file in FileUtil.listFiles(parentUri)) {
            if (!file.isDirectory && file.filename.equals(targetName, ignoreCase = true)) {
                return file.uri.toString()
            }
        }
        return null
    }

    private fun parentUriForSiblingLookup(uri: Uri): Uri? {
        return when {
            DocumentsTree.isNativePath(uri.toString()) -> {
                YuzuApplication.documentsTree?.getParentDirectory(uri.toString())?.toUri()
            }
            uri.scheme == "content" -> {
                getParentDocumentUri(uri)
            }
            uri.scheme == "file" -> {
                val parent = File(uri.path ?: return null).parentFile ?: return null
                Uri.fromFile(parent)
            }
            else -> null
        }
    }

    private fun getParentDocumentUri(uri: Uri): Uri? {
        return try {
            val documentId = DocumentsContract.getDocumentId(uri)
            val separatorIndex = documentId.lastIndexOf('/')
            if (separatorIndex == -1) {
                null
            } else {
                val parentDocumentId = documentId.substring(0, separatorIndex)
                DocumentsContract.buildDocumentUriUsingTree(uri, parentDocumentId)
            }
        } catch (_: Exception) {
            null
        }
    }
}