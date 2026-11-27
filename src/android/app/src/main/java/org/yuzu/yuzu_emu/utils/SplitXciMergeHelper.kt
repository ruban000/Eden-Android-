// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.net.Uri
import android.provider.DocumentsContract
import androidx.core.content.edit
import androidx.core.net.toUri
import androidx.documentfile.provider.DocumentFile
import androidx.preference.PreferenceManager
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import org.yuzu.yuzu_emu.YuzuApplication
import org.yuzu.yuzu_emu.model.Game
import org.yuzu.yuzu_emu.model.SplitXciNames
import org.yuzu.yuzu_emu.model.TaskState

/** Merges split `.xc#` dumps into a single `.xci` beside the original parts. */
object SplitXciMergeHelper {

    private const val PREFS_MERGE_PREFIX = "split_xci_merged_path:"
    private const val COPY_BUFFER_BYTES = 1024 * 1024

    /** Set when [mergeParts] fails so UI can log or display a hint. */
    @Volatile
    var lastMergeFailureDetail: String? = null

    @Volatile
    private var lastMergeCancelled: Boolean = false

    fun isSplitPartPath(path: String): Boolean {
        return SplitXciNames.parseFilename(filenameFor(path)) != null
    }

    fun partPathsFor(path: String): Array<String> {
        if (!isSplitPartPath(path)) {
            return emptyArray()
        }
        return SplitXciContentResolver.listPartPaths(path)
    }

    fun requiresMergePrompt(anchorPath: String): Boolean {
        if (partPathsFor(anchorPath).size < 2) {
            return false
        }
        purgeIncompleteMergedSibling(anchorPath)
        discoverMergedInGameFolder(anchorPath)?.let { recordMergedPath(anchorPath, it) }
        return !isMergedReady(anchorPath)
    }

    fun isMergedReady(anchorPath: String): Boolean {
        val merged = readMergedPath(anchorPath) ?: discoverMergedInGameFolder(anchorPath)
        return merged != null && isCompleteMergedFile(merged, anchorPath)
    }

    /** Removes staging files and any incomplete merged `.xci` beside the split parts. */
    fun cleanupAfterAbortedMerge(anchorPath: String) {
        val info = SplitXciNames.parseFilename(filenameFor(anchorPath)) ?: return
        val fileName = mergeOutputFilename(info)
        stagingOutputFile(fileName).delete()
        for (sibling in listSiblingsInGameFolder(anchorPath)) {
            if (!sibling.isDirectory && sibling.filename.equals(fileName, ignoreCase = true)) {
                val path = sibling.uri.toString()
                if (!isCompleteMergedFile(path, anchorPath)) {
                    deletePartFile(path)
                }
            }
        }
        val recorded = readMergedPath(anchorPath)
        if (recorded != null && !isCompleteMergedFile(recorded, anchorPath)) {
            deletePartFile(recorded)
            clearMergedPath(anchorPath)
        }
    }

    fun gameForLaunch(game: Game): Game {
        val playPath = launchPathFor(game.path)
        return if (playPath == game.path) game else game.withPath(playPath)
    }

    fun launchPathFor(anchorPath: String): String {
        if (!isSplitPartPath(anchorPath)) {
            return anchorPath
        }
        val merged = readMergedPath(anchorPath) ?: discoverMergedInGameFolder(anchorPath)
        return if (merged != null && isCompleteMergedFile(merged, anchorPath)) {
            merged
        } else {
            anchorPath
        }
    }

    fun mergedXciPresentInFolder(
        siblings: Array<org.yuzu.yuzu_emu.model.MinimalDocumentFile>,
        baseName: String
    ): Boolean {
        val mergedName = "${baseName.replace(Regex("""[\\/:*?"<>|]"""), "_").trim().take(180)}.xci"
        return siblings.any { !it.isDirectory && it.filename.equals(mergedName, ignoreCase = true) }
    }

    fun recordMergedPath(anchorPath: String, mergedPath: String) {
        PreferenceManager.getDefaultSharedPreferences(YuzuApplication.appContext).edit {
            putString(PREFS_MERGE_PREFIX + anchorPath, mergedPath)
        }
    }

    fun clearMergedPath(anchorPath: String) {
        PreferenceManager.getDefaultSharedPreferences(YuzuApplication.appContext).edit {
            remove(PREFS_MERGE_PREFIX + anchorPath)
        }
    }

    data class DeleteSplitPartsResult(val deleted: Int, val failed: Int)

    /** Deletes every split part for [anchorPath]; does not delete the merged `.xci`. */
    fun deleteSplitParts(anchorPath: String): DeleteSplitPartsResult {
        var deleted = 0
        var failed = 0
        for (partPath in partPathsFor(anchorPath)) {
            if (deletePartFile(partPath)) {
                deleted++
            } else {
                failed++
            }
        }
        if (deleted > 0) {
            SplitXciContentResolver.clearPartListCache()
        }
        return DeleteSplitPartsResult(deleted, failed)
    }

    private fun deletePartFile(path: String): Boolean {
        return runCatching {
            when {
                path.startsWith("content://") -> {
                    DocumentFile.fromSingleUri(YuzuApplication.appContext, path.toUri())
                        ?.delete() == true
                }
                DocumentsTree.isNativePath(path) -> {
                    File(path).delete()
                }
                path.startsWith("file://") -> {
                    File(requireNotNull(path.toUri().path)).delete()
                }
                else -> File(path).delete()
            }
        }.getOrDefault(false)
    }

    fun mergeParts(
        anchorPath: String,
        knownParts: Array<String>,
        progressCallback: (max: Long, progress: Long) -> Boolean,
        messageCallback: (message: String) -> Unit
    ): Pair<TaskState, String?> {
        lastMergeFailureDetail = null
        lastMergeCancelled = false
        return runCatching {
            mergePartsInternal(anchorPath, knownParts, progressCallback, messageCallback)
        }.getOrElse {
            lastMergeFailureDetail = it.message ?: "unexpected error"
            Log.error("[SplitXciMerge] Unexpected failure: ${it.message}")
            TaskState.Failed to null
        }
    }

    private fun mergePartsInternal(
        anchorPath: String,
        parts: Array<String>,
        progressCallback: (max: Long, progress: Long) -> Boolean,
        messageCallback: (message: String) -> Unit
    ): Pair<TaskState, String?> {
        val context = YuzuApplication.appContext
        val info = SplitXciNames.parseFilename(filenameFor(anchorPath))
            ?: run {
                lastMergeFailureDetail = "unrecognized split filename"
                return TaskState.Failed to null
            }
        if (parts.size < 2) {
            lastMergeFailureDetail = "found ${parts.size} part(s), need at least 2"
            Log.error("[SplitXciMerge] $lastMergeFailureDetail for $anchorPath")
            return TaskState.Failed to null
        }

        val fileName = mergeOutputFilename(info)
        val totalBytes = parts.sumOf { FileUtil.getFileSize(it).coerceAtLeast(0L) }
        val progressTotal = if (totalBytes > 0L) totalBytes else Long.MAX_VALUE / 4

        prepareDirectMergeOutputPath(anchorPath, fileName)?.let { directPath ->
            if (!checkFreeSpace(directPath, totalBytes)) {
                lastMergeFailureDetail = "not enough free space on storage"
                return TaskState.Failed to null
            }
            val written = streamPartsToFile(parts, directPath, progressTotal, progressCallback, messageCallback)
                ?: return if (lastMergeCancelled) TaskState.Cancelled to null else TaskState.Failed to null
            if (written == 0L) {
                lastMergeFailureDetail = "no bytes read from split parts"
                deleteMergeOutput(directPath)
                return TaskState.Failed to null
            }
            recordMergedPath(anchorPath, directPath)
            return TaskState.Completed to directPath
        }

        val staging = stagingOutputFile(fileName)
        staging.parentFile?.mkdirs()
        if (staging.exists()) {
            staging.delete()
        }
        if (!checkStagingSpace(totalBytes)) {
            return TaskState.Failed to null
        }

        val written = streamPartsToFile(parts, staging.absolutePath, progressTotal, progressCallback, messageCallback)
            ?: return if (lastMergeCancelled) TaskState.Cancelled to null else TaskState.Failed to null
        if (written == 0L) {
            lastMergeFailureDetail = "no bytes read from split parts (missing read permission?)"
            staging.delete()
            return TaskState.Failed to null
        }

        messageCallback(
            context.getString(org.yuzu.yuzu_emu.R.string.split_xci_merge_copy_to_folder)
        )
        val destUri = createOutputInGameFolder(anchorPath, fileName)
        if (destUri == null) {
            lastMergeFailureDetail =
                "could not create $fileName in game folder (re-add game directory with write access)"
            Log.error("[SplitXciMerge] $lastMergeFailureDetail")
            staging.delete()
            return TaskState.Failed to null
        }

        val copyTotal = if (totalBytes > 0L) totalBytes else staging.length()
        val copyState = FileUtil.copyToExternalStorage(
            staging.absolutePath,
            destUri,
            progressCallback = { max, progress ->
                progressCallback(max.coerceAtLeast(copyTotal), progress)
            }
        )
        staging.delete()
        when (copyState) {
            TaskState.Completed -> {
                val dest = destUri.toString()
                if (!isCompleteMergedFile(dest, anchorPath)) {
                    lastMergeFailureDetail = "merged file size mismatch"
                    deletePartFile(dest)
                    return TaskState.Failed to null
                }
                recordMergedPath(anchorPath, dest)
                return TaskState.Completed to dest
            }
            TaskState.Cancelled -> {
                deletePartFile(destUri.toString())
                return TaskState.Cancelled to null
            }
            TaskState.Failed -> {
                lastMergeFailureDetail = "copy to game folder failed"
                deletePartFile(destUri.toString())
                return TaskState.Failed to null
            }
        }
    }

    private fun streamPartsToFile(
        parts: Array<String>,
        outputPath: String,
        progressTotal: Long,
        progressCallback: (max: Long, progress: Long) -> Boolean,
        messageCallback: (message: String) -> Unit
    ): Long? {
        val context = YuzuApplication.appContext
        var written = 0L
        try {
            openMergeOutputStream(outputPath).use { output ->
                for ((index, partPath) in parts.withIndex()) {
                    messageCallback(
                        context.getString(
                            org.yuzu.yuzu_emu.R.string.split_xci_merge_part_progress,
                            index + 1,
                            parts.size
                        )
                    )
                    val input = openPartInputStream(partPath)
                    if (input == null) {
                        lastMergeFailureDetail = "cannot read part ${index + 1} ($partPath)"
                        Log.error("[SplitXciMerge] $lastMergeFailureDetail")
                        deleteMergeOutput(outputPath)
                        return null
                    }
                    BufferedInputStream(input).use { inputStream ->
                        val buffer = ByteArray(COPY_BUFFER_BYTES)
                        var read: Int
                        while (inputStream.read(buffer).also { read = it } != -1) {
                            if (progressCallback(progressTotal, written)) {
                                lastMergeCancelled = true
                                deleteMergeOutput(outputPath)
                                return null
                            }
                            output.write(buffer, 0, read)
                            written += read
                            progressCallback(progressTotal, written)
                        }
                    }
                }
                output.flush()
            }
        } catch (e: Exception) {
            lastMergeFailureDetail = e.message ?: "merge I/O failed"
            Log.error("[SplitXciMerge] Merge failed: ${e.message}")
            deleteMergeOutput(outputPath)
            return null
        }
        return written
    }

    private fun mergeOutputFilename(info: SplitXciNames.FileInfo): String {
        val safeBase = info.baseName.replace(Regex("""[\\/:*?"<>|]"""), "_").trim().take(180)
        return "$safeBase.xci"
    }

    private fun stagingOutputFile(fileName: String): File {
        return File(YuzuApplication.appContext.cacheDir, "split_xci_staging/$fileName")
    }

    private fun checkStagingSpace(totalBytes: Long): Boolean {
        if (totalBytes <= 0L) {
            return true
        }
        val margin = 64L * 1024 * 1024
        val dir = stagingOutputFile("probe").parentFile ?: return true
        dir.mkdirs()
        if (dir.usableSpace < totalBytes + margin) {
            lastMergeFailureDetail =
                "not enough temp space (~${totalBytes / (1024 * 1024)} MiB needed in app cache)"
            return false
        }
        return true
    }

    private fun prepareDirectMergeOutputPath(anchorPath: String, fileName: String): String? {
        if (DocumentsTree.isNativePath(anchorPath)) {
            val tree = YuzuApplication.documentsTree ?: return null
            val parent = tree.getParentDirectory(anchorPath)
            val outPath = if (parent.endsWith('/')) "$parent$fileName" else "$parent/$fileName"
            if (File(outPath).exists()) {
                File(outPath).delete()
            }
            return outPath
        }
        val anchorUri = anchorPath.toUri()
        if (anchorUri.scheme == "file") {
            val parent = File(anchorUri.path ?: return null).parentFile ?: return null
            val out = File(parent, fileName)
            if (out.exists()) {
                out.delete()
            }
            return out.absolutePath
        }
        return null
    }

    private fun createOutputInGameFolder(anchorPath: String, fileName: String): Uri? {
        val mimeType = "application/octet-stream"
        val context = YuzuApplication.appContext
        val resolver = context.contentResolver

        findContainingFolderDocumentFile(anchorPath)?.let { folder ->
            folder.findFile(fileName)?.let { existing ->
                if (existing.exists()) {
                    existing.delete()
                }
            }
            folder.createFile(mimeType, fileName)?.uri?.let { return it }
        }

        for (parentUri in resolveParentFolderUris(anchorPath)) {
            removeExistingInParent(parentUri, fileName)
            runCatching {
                DocumentsContract.createDocument(resolver, parentUri, mimeType, fileName)
            }.getOrNull()?.let { return it }

            DocumentFile.fromSingleUri(context, parentUri)
                ?.createFile(mimeType, fileName)
                ?.uri
                ?.let { return it }
        }
        return null
    }

    private fun findContainingFolderDocumentFile(anchorPath: String): DocumentFile? {
        val anchorFilename = filenameFor(anchorPath)
        val anchorUri = anchorPath.toUri()
        for (gameDir in NativeConfig.getGameDirs()) {
            val tree = DocumentFile.fromTreeUri(
                YuzuApplication.appContext,
                gameDir.uriString.toUri()
            ) ?: continue
            val depth = if (gameDir.deepScan) 6 else 3
            findContainingFolderDocumentFileRecursive(tree, anchorUri, anchorFilename, depth)?.let {
                return it
            }
        }
        return null
    }

    private fun findContainingFolderDocumentFileRecursive(
        dir: DocumentFile,
        anchorUri: Uri,
        anchorFilename: String,
        depth: Int
    ): DocumentFile? {
        if (depth <= 0) {
            return null
        }
        val files = dir.listFiles()
        val anchorHere = files.any { file ->
            !file.isDirectory && (
                file.uri == anchorUri ||
                    file.name?.equals(anchorFilename, ignoreCase = true) == true
                )
        }
        if (anchorHere) {
            return dir
        }
        for (file in files) {
            if (file.isDirectory) {
                findContainingFolderDocumentFileRecursive(file, anchorUri, anchorFilename, depth - 1)
                    ?.let { return it }
            }
        }
        return null
    }

    private fun discoverMergedInGameFolder(anchorPath: String): String? {
        val info = SplitXciNames.parseFilename(filenameFor(anchorPath)) ?: return null
        val targetName = mergeOutputFilename(info)
        listSiblingsInGameFolder(anchorPath).forEach { sibling ->
            if (!sibling.isDirectory && sibling.filename.equals(targetName, ignoreCase = true)) {
                val path = sibling.uri.toString()
                if (isCompleteMergedFile(path, anchorPath)) {
                    recordMergedPath(anchorPath, path)
                    return path
                }
                if (pathExistsAndNonEmpty(path)) {
                    deletePartFile(path)
                }
            }
        }
        return null
    }

    private fun purgeIncompleteMergedSibling(anchorPath: String) {
        val info = SplitXciNames.parseFilename(filenameFor(anchorPath)) ?: return
        val targetName = mergeOutputFilename(info)
        listSiblingsInGameFolder(anchorPath).forEach { sibling ->
            if (!sibling.isDirectory && sibling.filename.equals(targetName, ignoreCase = true)) {
                val path = sibling.uri.toString()
                if (!isCompleteMergedFile(path, anchorPath)) {
                    deletePartFile(path)
                }
            }
        }
    }

    private fun expectedMergedSize(anchorPath: String): Long {
        return partPathsFor(anchorPath).sumOf { FileUtil.getFileSize(it).coerceAtLeast(0L) }
    }

    private fun mergedFileSize(path: String): Long {
        return when {
            path.startsWith("content://") -> {
                DocumentFile.fromSingleUri(YuzuApplication.appContext, path.toUri())?.length() ?: 0L
            }
            path.startsWith("file://") -> File(requireNotNull(path.toUri().path)).length()
            DocumentsTree.isNativePath(path) -> File(path).length()
            else -> File(path).length()
        }
    }

    fun isCompleteMergedFile(path: String, anchorPath: String): Boolean {
        if (!pathExistsAndNonEmpty(path)) {
            return false
        }
        val expected = expectedMergedSize(anchorPath)
        if (expected <= 0L) {
            return true
        }
        val actual = mergedFileSize(path)
        return actual >= expected - 4096
    }

    private fun listSiblingsInGameFolder(anchorPath: String): Array<org.yuzu.yuzu_emu.model.MinimalDocumentFile> {
        if (DocumentsTree.isNativePath(anchorPath)) {
            val tree = YuzuApplication.documentsTree ?: return emptyArray()
            val parent = tree.getParentDirectory(anchorPath)
            return File(parent).listFiles()?.mapNotNull { file ->
                if (file.isDirectory) {
                    null
                } else {
                    org.yuzu.yuzu_emu.model.MinimalDocumentFile(
                        file.name,
                        "application/octet-stream",
                        Uri.fromFile(file)
                    )
                }
            }?.toTypedArray() ?: emptyArray()
        }
        val uri = anchorPath.toUri()
        if (uri.scheme == "file") {
            val parent = File(uri.path ?: return emptyArray()).parentFile ?: return emptyArray()
            return parent.listFiles()?.mapNotNull { file ->
                if (file.isDirectory) {
                    null
                } else {
                    org.yuzu.yuzu_emu.model.MinimalDocumentFile(
                        file.name,
                        "application/octet-stream",
                        Uri.fromFile(file)
                    )
                }
            }?.toTypedArray() ?: emptyArray()
        }
        resolveParentFolderUris(anchorPath).firstOrNull()?.let { return FileUtil.listFiles(it) }
        val parentUri = FileUtil.getParentDocumentUri(uri) ?: return emptyArray()
        return FileUtil.listFiles(parentUri)
    }

    private fun resolveParentFolderUris(anchorPath: String): List<Uri> {
        val anchorUri = anchorPath.toUri()
        val ordered = mutableListOf<Uri>()
        findContainingFolderUriViaGameDirs(anchorPath)?.let { ordered.add(it) }
        val extra = linkedSetOf<Uri>()
        FileUtil.getParentDocumentUri(anchorUri)?.let { extra.add(it) }
        val treeUri = FileUtil.treeUriForListing(anchorUri)
        FileUtil.getParentDocumentUri(anchorUri)?.let { parentUri ->
            runCatching {
                val parentId = DocumentsContract.getDocumentId(parentUri)
                extra.add(DocumentsContract.buildDocumentUriUsingTree(treeUri, parentId))
            }
        }
        for (uri in extra) {
            if (!ordered.contains(uri)) {
                ordered.add(uri)
            }
        }
        return ordered
    }

    private fun findContainingFolderUriViaGameDirs(anchorPath: String): Uri? {
        val anchorUri = anchorPath.toUri()
        val anchorFilename = filenameFor(anchorPath)
        for (gameDir in NativeConfig.getGameDirs()) {
            val treeUri = gameDir.uriString.toUri()
            if (!FileUtil.isTreeUriValid(treeUri)) {
                continue
            }
            val depth = if (gameDir.deepScan) 4 else 2
            findContainingFolderUri(treeUri, anchorUri, anchorFilename, depth)?.let { return it }
        }
        return null
    }

    private fun findContainingFolderUri(
        dirUri: Uri,
        anchorUri: Uri,
        anchorFilename: String,
        depth: Int
    ): Uri? {
        if (depth <= 0) {
            return null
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
            return dirUri
        }
        for (child in children) {
            if (child.isDirectory) {
                findContainingFolderUri(child.uri, anchorUri, anchorFilename, depth - 1)?.let {
                    return it
                }
            }
        }
        return null
    }

    private fun removeExistingInParent(parentUri: Uri, fileName: String) {
        for (child in FileUtil.listFiles(parentUri)) {
            if (child.isDirectory || !child.filename.equals(fileName, ignoreCase = true)) {
                continue
            }
            DocumentFile.fromSingleUri(YuzuApplication.appContext, child.uri)?.delete()
        }
    }

    private fun openPartInputStream(partPath: String): java.io.InputStream? {
        return runCatching {
            if (partPath.startsWith("content://")) {
                val context = YuzuApplication.appContext
                val uri = partPath.toUri()
                context.contentResolver.openInputStream(uri)
                    ?: context.contentResolver.openFileDescriptor(uri, "r")
                        ?.use { android.os.ParcelFileDescriptor.AutoCloseInputStream(it) }
            } else {
                FileUtil.getInputStream(partPath)
            }
        }.getOrElse {
            Log.error("[SplitXciMerge] openPartInputStream($partPath): ${it.message}")
            null
        }
    }

    private fun openMergeOutputStream(outputPath: String): BufferedOutputStream {
        val context = YuzuApplication.appContext
        return if (outputPath.startsWith("content://")) {
            val uri = outputPath.toUri()
            val stream = context.contentResolver.openOutputStream(uri, "wt")
                ?: context.contentResolver.openOutputStream(uri)
                ?: throw java.io.IOException("Cannot open output stream for $outputPath")
            BufferedOutputStream(stream)
        } else {
            val file = if (outputPath.startsWith("file://")) {
                File(requireNotNull(outputPath.toUri().path))
            } else {
                File(outputPath)
            }
            BufferedOutputStream(FileOutputStream(file))
        }
    }

    private fun deleteMergeOutput(outputPath: String) {
        runCatching {
            if (outputPath.startsWith("content://")) {
                DocumentFile.fromSingleUri(YuzuApplication.appContext, outputPath.toUri())?.delete()
            } else {
                val file = if (outputPath.startsWith("file://")) {
                    File(requireNotNull(outputPath.toUri().path))
                } else {
                    File(outputPath)
                }
                file.delete()
            }
        }
    }

    private fun checkFreeSpace(outputPath: String, totalBytes: Long): Boolean {
        if (totalBytes <= 0L) {
            return true
        }
        val margin = 64L * 1024 * 1024
        val dir = when {
            outputPath.startsWith("content://") -> return true
            outputPath.startsWith("file://") -> File(requireNotNull(outputPath.toUri().path)).parentFile
            else -> File(outputPath).parentFile
        } ?: return true
        return dir.usableSpace >= totalBytes + margin
    }

    fun pathExistsAndNonEmpty(path: String): Boolean {
        return when {
            path.startsWith("content://") -> {
                val doc = DocumentFile.fromSingleUri(YuzuApplication.appContext, path.toUri())
                doc != null && doc.exists() && doc.length() > 0L
            }
            DocumentsTree.isNativePath(path) -> File(path).isFile && File(path).length() > 0L
            path.startsWith("file://") -> {
                val file = File(requireNotNull(path.toUri().path))
                file.isFile && file.length() > 0L
            }
            else -> {
                val file = File(path)
                file.isFile && file.length() > 0L
            }
        }
    }

    private fun readMergedPath(anchorPath: String): String? {
        return PreferenceManager.getDefaultSharedPreferences(YuzuApplication.appContext)
            .getString(PREFS_MERGE_PREFIX + anchorPath, null)
    }

    private fun filenameFor(path: String): String {
        return if (DocumentsTree.isNativePath(path)) {
            YuzuApplication.documentsTree?.getFilename(path)
                ?: File(path).name
        } else {
            FileUtil.getFilename(path.toUri())
        }
    }
}