// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.fragments

import android.app.Dialog
import android.content.DialogInterface
import android.os.Bundle
import android.text.SpannableStringBuilder
import android.text.style.ForegroundColorSpan
import android.text.style.RelativeSizeSpan
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.TextView
import androidx.appcompat.app.AlertDialog as AppCompatAlertDialog
import androidx.core.os.bundleOf
import androidx.fragment.app.DialogFragment
import androidx.fragment.app.setFragmentResult
import com.google.android.material.color.MaterialColors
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
    private lateinit var userNames: Array<String>
    private var showNoSaveSubtext = false
    private var alertDialog: AppCompatAlertDialog? = null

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
        userNames = Array(entries.size) { entries[it].first }
        saveExists = BooleanArray(entries.size) { i ->
            action == ACTION_IMPORT || File(game.saveDir(userIndices[i])).exists()
        }
        showNoSaveSubtext = action != ACTION_IMPORT

        val defaultIndex = requireArguments().getInt(DEFAULT_USER_INDEX)
        selectedPosition = initialSelectedPosition(action, defaultIndex)
        if (savedInstanceState != null) {
            selectedPosition = savedInstanceState.getInt(SELECTED_POSITION, selectedPosition)
        }

        val adapter = UserChoiceAdapter(action)
        val checkedItem = selectedPosition.takeIf { it >= 0 } ?: -1

        alertDialog = MaterialAlertDialogBuilder(requireContext())
            .setTitle(requireArguments().getInt(TITLE_ID))
            .setPositiveButton(android.R.string.ok) { _: DialogInterface, _: Int ->
                if (selectedPosition < 0) {
                    return@setPositiveButton
                }
                setFragmentResult(
                    REQUEST_KEY,
                    bundleOf(
                        RESULT_USER_INDEX to userIndices[selectedPosition],
                        RESULT_ACTION to action
                    )
                )
            }
            .setSingleChoiceItems(adapter, checkedItem) { dialogInterface, position ->
                if (!saveExists[position] && action != ACTION_IMPORT) {
                    (dialogInterface as? AppCompatAlertDialog)?.listView?.let { listView ->
                        val checked = selectedPosition.takeIf { it >= 0 } ?: -1
                        listView.setItemChecked(position, false)
                        if (checked >= 0) {
                            listView.setItemChecked(checked, true)
                        }
                    }
                    return@setSingleChoiceItems
                }
                selectedPosition = position
                updatePositiveButton()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .create()

        alertDialog?.setOnShowListener {
            updatePositiveButton()
            styleUnavailableRows()
        }
        return alertDialog!!
    }

    private fun styleUnavailableRows() {
        val listView = alertDialog?.listView ?: return
        listView.post {
            for (i in saveExists.indices) {
                if (saveExists[i] || !showNoSaveSubtext) {
                    continue
                }
                val child = listView.getChildAt(i) ?: continue
                child.isEnabled = false
                child.alpha = 0.38f
            }
        }
    }

    private fun updatePositiveButton() {
        val canConfirm =
            selectedPosition >= 0 &&
                (saveExists.getOrNull(selectedPosition) == true || !showNoSaveSubtext)
        alertDialog?.getButton(DialogInterface.BUTTON_POSITIVE)?.isEnabled = canConfirm
    }

    private fun initialSelectedPosition(action: String, defaultIndex: Int): Int {
        if (action == ACTION_IMPORT) {
            return userIndices.indexOf(defaultIndex).takeIf { it >= 0 } ?: 0
        }
        val defaultPos = userIndices.indexOf(defaultIndex).takeIf { it >= 0 } ?: 0
        if (defaultPos in saveExists.indices && saveExists[defaultPos]) {
            return defaultPos
        }
        return saveExists.indices.firstOrNull { saveExists[it] } ?: -1
    }

    private inner class UserChoiceAdapter(
        private val action: String
    ) : ArrayAdapter<String>(requireContext(), R.layout.dialog_save_data_user_choice, userNames) {
        override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
            val view = super.getView(position, convertView, parent)
            val text = view.findViewById<TextView>(android.R.id.text1)
            val username = userNames[position]
            if (showNoSaveSubtext && !saveExists[position]) {
                val subtitle = getString(R.string.save_data_user_no_save_data)
                val variantColor = MaterialColors.getColor(
                    view,
                    com.google.android.material.R.attr.colorOnSurfaceVariant
                )
                text.text = SpannableStringBuilder().apply {
                    append(username)
                    append('\n')
                    val start = length
                    append(subtitle)
                    setSpan(RelativeSizeSpan(0.92f), start, length, 0)
                    setSpan(ForegroundColorSpan(variantColor), start, length, 0)
                }
            } else {
                text.text = username
            }
            val enabled = saveExists[position] || action == ACTION_IMPORT
            view.isEnabled = enabled
            return view
        }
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