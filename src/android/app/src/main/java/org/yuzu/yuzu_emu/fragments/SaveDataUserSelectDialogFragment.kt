// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.fragments

import android.app.Dialog
import android.content.DialogInterface
import android.os.Bundle
import androidx.appcompat.app.AlertDialog as AppCompatAlertDialog
import androidx.core.os.bundleOf
import androidx.fragment.app.DialogFragment
import androidx.fragment.app.setFragmentResult
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.io.File
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.model.Game
import org.yuzu.yuzu_emu.model.ProfileUtils
import org.yuzu.yuzu_emu.utils.SaveDataUserUtil
import org.yuzu.yuzu_emu.utils.SerializableHelper.parcelable

class SaveDataUserSelectDialogFragment : DialogFragment() {
    private var selectedPosition = 0
    private lateinit var userIndices: IntArray
    private lateinit var saveExists: BooleanArray

    override fun onCreateDialog(savedInstanceState: Bundle?): Dialog {
        val game = requireArguments().parcelable<Game>(GAME) ?: return emptyUsersDialog()
        val action = requireArguments().getString(RESULT_ACTION).orEmpty()
        val entries = ProfileUtils.loadRegisteredProfiles().mapNotNull { profile ->
            val index = SaveDataUserUtil.userIndexForUuid(profile.uuid)
            if (index < 0) null else profile.username to index
        }
        if (entries.isEmpty()) {
            return emptyUsersDialog()
        }

        userIndices = IntArray(entries.size) { entries[it].second }
        saveExists = BooleanArray(entries.size) { i ->
            action == ACTION_IMPORT || File(game.saveDir(userIndices[i])).exists()
        }

        val defaultIndex = requireArguments().getInt(DEFAULT_USER_INDEX)
        selectedPosition = userIndices.indexOf(defaultIndex).takeIf { it >= 0 } ?: 0
        if (action != ACTION_IMPORT) {
            saveExists.indices.firstOrNull { saveExists[it] }?.let { selectedPosition = it }
            userIndices.indexOf(defaultIndex).takeIf {
                it >= 0 && saveExists[it]
            }?.let { selectedPosition = it }
        }
        if (savedInstanceState != null) {
            selectedPosition = savedInstanceState.getInt(SELECTED_POSITION, selectedPosition)
        }

        val dialog = MaterialAlertDialogBuilder(requireContext())
            .setTitle(requireArguments().getInt(TITLE_ID))
            .setPositiveButton(android.R.string.ok) { _: DialogInterface, _: Int ->
                setFragmentResult(
                    REQUEST_KEY,
                    bundleOf(
                        RESULT_USER_INDEX to userIndices[selectedPosition],
                        RESULT_ACTION to action
                    )
                )
            }
            .setSingleChoiceItems(
                entries.map { it.first }.toTypedArray(),
                selectedPosition
            ) { dialogInterface, position ->
                if (!saveExists[position]) {
                    (dialogInterface as? AppCompatAlertDialog)?.listView?.let { listView ->
                        listView.setItemChecked(position, false)
                        listView.setItemChecked(selectedPosition, true)
                    }
                    return@setSingleChoiceItems
                }
                selectedPosition = position
            }
            .setNegativeButton(android.R.string.cancel, null)
            .create()

        dialog.setOnShowListener {
            val alert = dialog as AppCompatAlertDialog
            alert.getButton(DialogInterface.BUTTON_POSITIVE)?.isEnabled = saveExists[selectedPosition]
            val listView = alert.listView ?: return@setOnShowListener
            listView.post {
                for (i in saveExists.indices) {
                    if (saveExists[i]) {
                        continue
                    }
                    val child = listView.getChildAt(i) ?: continue
                    child.isEnabled = false
                    child.alpha = 0.38f
                }
            }
        }
        return dialog
    }

    private fun emptyUsersDialog() =
        MaterialAlertDialogBuilder(requireContext())
            .setMessage(R.string.profile_no_users_message)
            .setPositiveButton(android.R.string.ok, null)
            .create()

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(SELECTED_POSITION, selectedPosition)
    }

    companion object {
        const val TAG = "SaveDataUserSelectDialogFragment"
        const val REQUEST_KEY = "save_data_user_select"

        const val RESULT_USER_INDEX = "user_index"
        const val RESULT_ACTION = "action"

        const val ACTION_EXPORT = "export"
        const val ACTION_IMPORT = "import"
        const val ACTION_DELETE = "delete"

        private const val TITLE_ID = "title_id"
        private const val GAME = "game"
        private const val DEFAULT_USER_INDEX = "default_user_index"
        private const val SELECTED_POSITION = "selected_position"

        fun newInstance(titleId: Int, defaultUserIndex: Int, action: String, game: Game) =
            SaveDataUserSelectDialogFragment().apply {
                arguments = bundleOf(
                    TITLE_ID to titleId,
                    GAME to game,
                    DEFAULT_USER_INDEX to defaultUserIndex,
                    RESULT_ACTION to action
                )
            }
    }
}