// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.net.Uri
import androidx.core.net.toUri
import java.io.File
import java.util.Collections
import org.yuzu.yuzu_emu.YuzuApplication
import org.yuzu.yuzu_emu.model.MinimalDocumentFile
import org.yuzu.yuzu_emu.model.SplitXciNames

/** Resolves split `.xc#` siblings for SAF `content://` paths used from native code. */
object SplitXciContentResolver {

    /** Cached ordered part URIs; keyed by any part path in the set. */
    private val partListCache =
        Collections.synchronizedMap(mutableMapOf<String, Array<String>>())

    fun clearPartListCache() {
        partListCache.clear()
    }

    fun listPartPaths(anchorPath: String): Array<String> {
        partListCache[anchorPath]?.let { return it }

        val anchorInfo = SplitXciNames.parseFilename(filenameForPath(anchorPath)) ?: return emptyArray()
        val paths = mutableListOf<Pair<Int, String>>()

        val parentUri = parentUriForSiblingLookup(anchorPath.toUri())
        if (parentUri != null) {
            collectMatchingParts(FileUtil.listFiles(parentUri), anchorInfo, paths)
        }
        if (paths.size < 2) {
            collectPartsFromGameDirs(anchorPath, anchorInfo, paths)
        }

        paths.sortBy { it.first }
        val result = paths.map { it.second }.toTypedArray()
        if (result.size >= 2) {
            storePartListCache(result)
        }
        return result
    }

    fun resolvePart(anyPartPath: String, partIndex: Int): String {
        val anchorInfo = SplitXciNames.parseFilename(filenameForPath(anyPartPath)) ?: return ""
        val targetName = SplitXciNames.formatPartFilename(anchorInfo, partIndex)

        partListCache[anyPartPath]?.let { cached ->
            for (path in cached) {
                if (filenameForPath(path).equals(targetName, ignoreCase = true)) {
                    return path
                }
            }
            return ""
        }

        val parentUri = parentUriForSiblingLookup(anyPartPath.toUri()) ?: return ""
        for (file in FileUtil.listFiles(parentUri)) {
            if (!file.isDirectory && file.filename.equals(targetName, ignoreCase = true)) {
                return file.uri.toString()
            }
        }
        return ""
    }

    private fun storePartListCache(orderedParts: Array<String>) {
        for (path in orderedParts) {
            partListCache[path] = orderedParts
        }
    }

    fun parentDirectoryPath(path: String): String {
        val uri = path.toUri()
        return when {
            DocumentsTree.isNativePath(path) -> {
                YuzuApplication.documentsTree?.getParentDirectory(path) ?: path
            }
            uri.scheme == "content" -> {
                parentUriForSiblingLookup(uri)?.toString() ?: path
            }
            uri.scheme == "file" -> {
                File(uri.path ?: return path).parent ?: path
            }
            else -> path
        }
    }

    private fun collectMatchingParts(
        files: Array<MinimalDocumentFile>,
        anchorInfo: SplitXciNames.FileInfo,
        paths: MutableList<Pair<Int, String>>
    ) {
        for (file in files) {
            if (file.isDirectory) {
                continue
            }
            val info = SplitXciNames.parseFilename(file.filename) ?: continue
            if (!info.baseName.equals(anchorInfo.baseName, ignoreCase = true)) {
                continue
            }
            addPartPath(paths, info.partIndex, file.uri.toString())
        }
    }

    private fun collectPartsFromGameDirs(
        anchorPath: String,
        anchorInfo: SplitXciNames.FileInfo,
        paths: MutableList<Pair<Int, String>>
    ) {
        val anchorUri = anchorPath.toUri()
        val anchorFilename = filenameForPath(anchorPath)
        for (gameDir in NativeConfig.getGameDirs()) {
            val treeUri = gameDir.uriString.toUri()
            if (!FileUtil.isTreeUriValid(treeUri)) {
                continue
            }
            val depth = if (gameDir.deepScan) 4 else 2
            scanTreeForSplitSet(treeUri, anchorUri, anchorFilename, anchorInfo, depth, paths)
            if (paths.size >= 2) {
                break
            }
        }
    }

    private fun scanTreeForSplitSet(
        dirUri: Uri,
        anchorUri: Uri,
        anchorFilename: String,
        anchorInfo: SplitXciNames.FileInfo,
        depth: Int,
        paths: MutableList<Pair<Int, String>>
    ) {
        if (depth <= 0) {
            return
        }
        val children = FileUtil.listFiles(dirUri)
        val anchorInFolder = children.any { child ->
            !child.isDirectory && (
                child.uri == anchorUri ||
                    child.uri.toString() == anchorUri.toString() ||
                    child.filename.equals(anchorFilename, ignoreCase = true)
                )
        }
        if (anchorInFolder) {
            collectMatchingParts(children, anchorInfo, paths)
            return
        }
        for (file in children) {
            if (file.isDirectory) {
                scanTreeForSplitSet(file.uri, anchorUri, anchorFilename, anchorInfo, depth - 1, paths)
                if (paths.size >= 2) {
                    return
                }
            }
        }
    }

    private fun addPartPath(paths: MutableList<Pair<Int, String>>, partIndex: Int, uri: String) {
        if (paths.any { it.second == uri }) {
            return
        }
        paths.add(partIndex to uri)
    }

    private fun filenameForPath(path: String): String {
        return if (DocumentsTree.isNativePath(path)) {
            YuzuApplication.documentsTree!!.getFilename(path)
        } else {
            FileUtil.getFilename(path.toUri())
        }
    }

    private fun parentUriForSiblingLookup(uri: Uri): Uri? {
        if (uri.scheme != "content") {
            return null
        }
        return FileUtil.getParentDocumentUri(uri)
    }
}