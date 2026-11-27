// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import androidx.core.net.toUri
import androidx.fragment.app.FragmentActivity
import androidx.fragment.app.FragmentManager
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.lifecycleScope
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.yuzu.yuzu_emu.NativeLibrary
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.YuzuApplication
import org.yuzu.yuzu_emu.fragments.ProgressDialogFragment
import org.yuzu.yuzu_emu.model.Game
import org.yuzu.yuzu_emu.model.GamesViewModel
import org.yuzu.yuzu_emu.model.TaskState
import org.yuzu.yuzu_emu.model.TaskViewModel

object SplitXciActions {

    /**
     * If [game] is a multi-part split dump, prompt to merge (or use an existing merge) before [onReady].
     * [onCancelled] runs when the user dismisses the prompt or merge fails.
     */
    fun ensureMergedForLaunch(
        activity: FragmentActivity,
        fragmentManager: FragmentManager,
        game: Game,
        onReady: (Game) -> Unit,
        onCancelled: () -> Unit = {}
    ) {
        activity.lifecycleScope.launch {
            val launchGame = withContext(Dispatchers.IO) {
                if (!SplitXciMergeHelper.requiresMergePrompt(game.path)) {
                    SplitXciMergeHelper.gameForLaunch(game)
                } else {
                    null
                }
            }
            if (launchGame != null) {
                onReady(launchGame)
                return@launch
            }

            val partCount = withContext(Dispatchers.IO) {
                SplitXciMergeHelper.partPathsFor(game.path).size
            }
            val sizeGb = withContext(Dispatchers.IO) {
                SplitXciMergeHelper.partPathsFor(game.path).sumOf { FileUtil.getFileSize(it) }
                    .coerceAtLeast(0L) / (1024.0 * 1024.0 * 1024.0)
            }

            MaterialAlertDialogBuilder(activity)
                .setTitle(R.string.split_xci_merge_title)
                .setMessage(
                    activity.getString(
                        R.string.split_xci_merge_message,
                        partCount,
                        String.format("%.1f", sizeGb)
                    )
                )
                .setPositiveButton(R.string.split_xci_merge_confirm) { _, _ ->
                    activity.window?.decorView?.post {
                        runMerge(activity, fragmentManager, game, onReady) {
                            onCancelled()
                            activity.lifecycleScope.launch(Dispatchers.IO) {
                                SplitXciMergeHelper.cleanupAfterAbortedMerge(game.path)
                            }
                        }
                    }
                }
                .setNegativeButton(android.R.string.cancel) { _, _ -> onCancelled() }
                .setOnCancelListener { onCancelled() }
                .show()
        }
    }

    private fun runMerge(
        activity: FragmentActivity,
        fragmentManager: FragmentManager,
        game: Game,
        onReady: (Game) -> Unit,
        onCancelled: () -> Unit
    ) {
        if (fragmentManager.isStateSaved) {
            Log.error("[SplitXciActions] Cannot show merge progress: fragment state saved")
            onCancelled()
            return
        }

        activity.lifecycleScope.launch {
            val knownParts = withContext(Dispatchers.IO) {
                SplitXciMergeHelper.partPathsFor(game.path)
            }
            if (knownParts.size < 2) {
                SplitXciMergeHelper.lastMergeFailureDetail =
                    "found ${knownParts.size} part(s), need at least 2"
                Log.error("[SplitXciActions] ${SplitXciMergeHelper.lastMergeFailureDetail}")
                showMergeFailedToast(activity)
                onCancelled()
                return@launch
            }
            withContext(Dispatchers.Main) {
                startMergeProgress(activity, fragmentManager, game, knownParts, onReady, onCancelled)
            }
        }
    }

    private fun startMergeProgress(
        activity: FragmentActivity,
        fragmentManager: FragmentManager,
        game: Game,
        knownParts: Array<String>,
        onReady: (Game) -> Unit,
        onCancelled: () -> Unit
    ) {
        val taskViewModel = ViewModelProvider(activity)[TaskViewModel::class.java]
        taskViewModel.clear()

        val dialog = ProgressDialogFragment.newInstance(
            activity,
            R.string.split_xci_merge_progress_title,
            cancellable = true
        ) { progressCallback, messageCallback ->
            try {
                val (state, mergedPath) = SplitXciMergeHelper.mergeParts(
                    game.path,
                    knownParts,
                    progressCallback,
                    messageCallback
                )
                when (state) {
                    TaskState.Completed -> {
                        val path = mergedPath ?: return@newInstance TaskState.Failed
                        withContext(Dispatchers.IO) {
                            runCatching { NativeLibrary.addFileToFilesystemProvider(path) }
                                .onFailure {
                                    Log.error(
                                        "[SplitXciActions] addFileToFilesystemProvider: ${it.message}"
                                    )
                                }
                            messageCallback(
                                YuzuApplication.appContext.getString(
                                    R.string.split_xci_merge_removing_parts
                                )
                            )
                            val deleteResult = SplitXciMergeHelper.deleteSplitParts(game.path)
                            if (deleteResult.failed > 0) {
                                Log.warning(
                                    "[SplitXciActions] Split part cleanup: " +
                                        "${deleteResult.deleted} deleted, ${deleteResult.failed} failed"
                                )
                            }
                        }
                        withContext(Dispatchers.Main) {
                            ViewModelProvider(activity)[GamesViewModel::class.java].reloadGames(true)
                            onReady(game.withPath(path))
                        }
                    }
                    TaskState.Cancelled -> withContext(Dispatchers.IO) {
                        SplitXciMergeHelper.cleanupAfterAbortedMerge(game.path)
                        withContext(Dispatchers.Main) { onCancelled() }
                    }
                    TaskState.Failed -> withContext(Dispatchers.IO) {
                        SplitXciMergeHelper.cleanupAfterAbortedMerge(game.path)
                        withContext(Dispatchers.Main) {
                            showMergeFailedToast(activity)
                            onCancelled()
                        }
                    }
                }
                state
            } catch (t: Throwable) {
                Log.error("[SplitXciActions] merge task failed: ${t.message}")
                SplitXciMergeHelper.lastMergeFailureDetail = t.message
                withContext(Dispatchers.IO) {
                    SplitXciMergeHelper.cleanupAfterAbortedMerge(game.path)
                }
                withContext(Dispatchers.Main) {
                    showMergeFailedToast(activity)
                    onCancelled()
                }
                TaskState.Failed
            }
        }

        if (fragmentManager.findFragmentByTag(ProgressDialogFragment.TAG) != null) {
            fragmentManager.beginTransaction()
                .remove(fragmentManager.findFragmentByTag(ProgressDialogFragment.TAG)!!)
                .commitNowAllowingStateLoss()
        }
        runCatching {
            dialog.showNow(fragmentManager, ProgressDialogFragment.TAG)
        }.onFailure {
            Log.error("[SplitXciActions] Failed to show merge dialog: ${it.message}")
            onCancelled()
        }
    }

    private fun showMergeFailedToast(activity: FragmentActivity) {
        val detail = SplitXciMergeHelper.lastMergeFailureDetail
        val message = if (detail.isNullOrBlank()) {
            activity.getString(R.string.split_xci_merge_failed)
        } else {
            "${activity.getString(R.string.split_xci_merge_failed)} ($detail)"
        }
        android.widget.Toast.makeText(activity, message, android.widget.Toast.LENGTH_LONG).show()
    }
}