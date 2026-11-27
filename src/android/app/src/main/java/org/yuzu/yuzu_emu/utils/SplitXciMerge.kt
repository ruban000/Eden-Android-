// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.net.Uri
import android.provider.DocumentsContract
import android.widget.Toast
import androidx.core.net.toUri
import androidx.documentfile.provider.DocumentFile
import androidx.fragment.app.FragmentActivity
import androidx.fragment.app.FragmentManager
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.lifecycleScope
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.yuzu.yuzu_emu.NativeLibrary
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.YuzuApplication
import org.yuzu.yuzu_emu.fragments.MessageDialogFragment
import org.yuzu.yuzu_emu.fragments.ProgressDialogFragment
import org.yuzu.yuzu_emu.model.Game
import org.yuzu.yuzu_emu.model.GamesViewModel
import org.yuzu.yuzu_emu.model.SplitXciNames
import org.yuzu.yuzu_emu.model.TaskState
import org.yuzu.yuzu_emu.model.TaskViewModel

/** Optional merge of split `.xc#` dumps into one `.xci` (game info only). */
object SplitXciMerge {

    private const val BUFFER = 1024 * 1024

    fun shouldShowButton(gamePath: String): Boolean {
        val parts = partsFor(gamePath)
        if (parts.size < 2) return false
        val out = outputName(gamePath)
        val total = parts.sumOf { FileUtil.getFileSize(it).coerceAtLeast(0L) }
        return siblings(gamePath).none {
            !it.isDirectory && it.filename.equals(out, true) &&
                FileUtil.getFileSize(it.uri.toString()) >= total - 4096
        }
    }

    fun prompt(activity: FragmentActivity, fm: FragmentManager, game: Game, onDone: () -> Unit) {
        activity.lifecycleScope.launch {
            val parts = withContext(Dispatchers.IO) { partsFor(game.path) }
            if (parts.size < 2) return@launch
            val gb = parts.sumOf { FileUtil.getFileSize(it).coerceAtLeast(0L) } / (1 shl 30).toDouble()
            MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.split_xci_merge_title)
                .setMessage(activity.getString(R.string.split_xci_merge_message, parts.size, "%.1f".format(gb)))
                .setPositiveButton(R.string.split_xci_merge_confirm) { _, _ ->
                    run(activity, fm, game, parts, onDone)
                }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    private fun run(
        activity: FragmentActivity,
        fm: FragmentManager,
        game: Game,
        parts: Array<String>,
        onDone: () -> Unit,
    ) {
        ViewModelProvider(activity)[TaskViewModel::class.java].clear()
        ProgressDialogFragment.newInstance(activity, R.string.split_xci_merge_progress_title, true) { prog, msg ->
            val result = withContext(Dispatchers.IO) { merge(game.path, parts, prog, msg) }
            when (result.first) {
                TaskState.Completed -> {
                    result.second?.let { NativeLibrary.addFileToFilesystemProvider(it) }
                    msg(activity.getString(R.string.split_xci_merge_removing_parts))
                    withContext(Dispatchers.IO) { deleteParts(parts) }
                    withContext(Dispatchers.Main) {
                        ViewModelProvider(activity)[GamesViewModel::class.java].reloadGames(true)
                        onDone()
                    }
                    MessageDialogFragment.newInstance(
                        titleId = R.string.split_xci_merge_success,
                        descriptionId = R.string.operation_completed_successfully,
                    )
                }

                TaskState.Cancelled -> TaskState.Cancelled

                TaskState.Failed -> {
                    withContext(Dispatchers.Main) {
                        Toast.makeText(activity, R.string.split_xci_merge_failed, Toast.LENGTH_LONG).show()
                    }
                    TaskState.Failed
                }
            }
        }.show(fm, ProgressDialogFragment.TAG)
    }

    private fun merge(
        anchor: String,
        parts: Array<String>,
        progress: (Long, Long) -> Boolean,
        message: (String) -> Unit,
    ): Pair<TaskState, String?> {
        val ctx = YuzuApplication.appContext
        val outName = outputName(anchor)
        val max = parts.sumOf { FileUtil.getFileSize(it).coerceAtLeast(0L) }.coerceAtLeast(1L)
        localOut(anchor, outName)?.let { path -> return stream(parts, path, max, progress, message) }
        val staging = File(ctx.cacheDir, outName)
        staging.delete()
        if (stream(parts, staging.absolutePath, max, progress, message).first != TaskState.Completed) {
            staging.delete()
            return TaskState.Failed to null
        }
        message(ctx.getString(R.string.split_xci_merge_copy_to_folder))
        val parent = FileUtil.getParentDocumentUri(anchor.toUri()) ?: return TaskState.Failed to null
        siblings(anchor).forEach { c ->
            if (!c.isDirectory && c.filename.equals(outName, true)) {
                DocumentFile.fromSingleUri(ctx, c.uri)?.delete()
            }
        }
        val dest = DocumentsContract.createDocument(ctx.contentResolver, parent, "application/octet-stream", outName)
            ?: return TaskState.Failed to null
        return when (FileUtil.copyToExternalStorage(staging.absolutePath, dest, progress)) {
            TaskState.Completed -> TaskState.Completed to dest.toString()
            TaskState.Cancelled -> TaskState.Cancelled to null
            TaskState.Failed -> TaskState.Failed to null
        }.also { staging.delete() }
    }

    private fun stream(
        parts: Array<String>,
        outPath: String,
        max: Long,
        progress: (Long, Long) -> Boolean,
        message: (String) -> Unit,
    ): Pair<TaskState, String?> {
        val ctx = YuzuApplication.appContext
        var written = 0L
        try {
            openOut(outPath).use { out ->
                parts.forEachIndexed { i, part ->
                    message(ctx.getString(R.string.split_xci_merge_part_progress, i + 1, parts.size))
                    BufferedInputStream(FileUtil.getInputStream(part)).use { input ->
                        val buf = ByteArray(BUFFER)
                        var n: Int
                        while (input.read(buf).also { n = it } != -1) {
                            if (progress(max, written)) return TaskState.Cancelled to null
                            out.write(buf, 0, n)
                            written += n
                            progress(max, written)
                        }
                    }
                }
            }
        } catch (_: Exception) {
            delete(outPath)
            return TaskState.Failed to null
        }
        return if (written > 0) TaskState.Completed to outPath else TaskState.Failed to null
    }

    private fun partsFor(path: String): Array<String> {
        if (SplitXciNames.parseFilename(nameOf(path)) == null) return emptyArray()
        return SplitXciContentResolver.listPartPaths(path)
    }

    private fun deleteParts(parts: Array<String>) {
        val ctx = YuzuApplication.appContext
        parts.forEach { p ->
            when {
                p.startsWith("content://") -> DocumentFile.fromSingleUri(ctx, p.toUri())?.delete()
                p.startsWith("file://") -> File(checkNotNull(p.toUri().path)).delete()
                else -> File(p).delete()
            }
        }
        SplitXciContentResolver.clearPartListCache()
    }

    private fun siblings(anchor: String) =
        FileUtil.getParentDocumentUri(anchor.toUri())?.let { FileUtil.listFiles(it) } ?: emptyArray()

    private fun outputName(anchor: String): String {
        val base = SplitXciNames.parseFilename(nameOf(anchor))?.baseName ?: "merged"
        return "${base.replace(Regex("""[\\/:*?"<>|]"""), "_").trim().take(180)}.xci"
    }

    private fun localOut(anchor: String, outName: String): String? {
        if (DocumentsTree.isNativePath(anchor)) {
            val parent = YuzuApplication.documentsTree?.getParentDirectory(anchor) ?: return null
            return File(if (parent.endsWith('/')) "$parent$outName" else "$parent/$outName").apply {
                if (exists()) delete()
            }.path
        }
        val uri = anchor.toUri()
        if (uri.scheme == "file") {
            val parent = File(uri.path ?: return null).parentFile ?: return null
            return File(parent, outName).apply { if (exists()) delete() }.absolutePath
        }
        return null
    }

    private fun nameOf(path: String) =
        if (DocumentsTree.isNativePath(path)) YuzuApplication.documentsTree?.getFilename(path) ?: File(path).name
        else FileUtil.getFilename(path.toUri())

    private fun openOut(path: String): BufferedOutputStream {
        if (path.startsWith("content://")) {
            val s = YuzuApplication.appContext.contentResolver.openOutputStream(path.toUri(), "wt")
                ?: throw java.io.IOException()
            return BufferedOutputStream(s)
        }
        val file = if (path.startsWith("file://")) File(checkNotNull(path.toUri().path)) else File(path)
        return BufferedOutputStream(FileOutputStream(file))
    }

    private fun delete(path: String) {
        when {
            path.startsWith("content://") -> DocumentFile.fromSingleUri(YuzuApplication.appContext, path.toUri())?.delete()
            path.startsWith("file://") -> File(checkNotNull(path.toUri().path)).delete()
            else -> File(path).delete()
        }
    }
}