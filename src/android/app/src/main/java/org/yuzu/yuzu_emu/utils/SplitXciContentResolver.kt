// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.net.Uri
import androidx.core.net.toUri
import java.io.File
import org.yuzu.yuzu_emu.YuzuApplication
import org.yuzu.yuzu_emu.model.MinimalDocumentFile
import org.yuzu.yuzu_emu.model.SplitXciNames

/** Lists split `.xc#` siblings for SAF paths (used from native via [org.yuzu.yuzu_emu.NativeLibrary]). */
object SplitXciContentResolver {

  private var cachedAnchor: String? = null
  private var cachedParts: Array<String> = emptyArray()

  fun clearPartListCache() {
    cachedAnchor = null
    cachedParts = emptyArray()
  }

  fun listPartPaths(anchorPath: String): Array<String> {
    if (cachedAnchor != null && cachedParts.any { it == anchorPath }) {
      return cachedParts
    }

    val anchorInfo = SplitXciNames.parseFilename(filenameForPath(anchorPath)) ?: return emptyArray()
    val parentUri = FileUtil.getParentDocumentUri(anchorPath.toUri()) ?: return emptyArray()

    val paths = mutableListOf<Pair<Int, String>>()
    for (file in FileUtil.listFiles(parentUri)) {
      if (file.isDirectory) {
        continue
      }
      val info = SplitXciNames.parseFilename(file.filename) ?: continue
      if (!info.baseName.equals(anchorInfo.baseName, ignoreCase = true)) {
        continue
      }
      paths.add(info.partIndex to file.uri.toString())
    }

    paths.sortBy { it.first }
    val result = paths.map { it.second }.toTypedArray()
    if (result.size >= 2) {
      cachedAnchor = anchorPath
      cachedParts = result
    }
    return result
  }

  fun resolvePart(anyPartPath: String, partIndex: Int): String {
    val anchorInfo = SplitXciNames.parseFilename(filenameForPath(anyPartPath)) ?: return ""
    val targetName = SplitXciNames.formatPartFilename(anchorInfo, partIndex)

    for (path in listPartPaths(anyPartPath)) {
      if (filenameForPath(path).equals(targetName, ignoreCase = true)) {
        return path
      }
    }
    return ""
  }

  fun parentDirectoryPath(path: String): String {
    if (DocumentsTree.isNativePath(path)) {
      return YuzuApplication.documentsTree?.getParentDirectory(path) ?: path
    }
    val uri = path.toUri()
    return when (uri.scheme) {
      "content" -> FileUtil.getParentDocumentUri(uri)?.toString() ?: path
      "file" -> File(uri.path ?: return path).parent ?: path
      else -> path
    }
  }

  private fun filenameForPath(path: String): String {
    return if (DocumentsTree.isNativePath(path)) {
      YuzuApplication.documentsTree!!.getFilename(path)
    } else {
      FileUtil.getFilename(path.toUri())
    }
  }
}