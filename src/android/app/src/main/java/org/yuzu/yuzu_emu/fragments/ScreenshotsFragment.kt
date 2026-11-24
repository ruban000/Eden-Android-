// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.fragments

import android.content.Intent
import android.media.MediaScannerConnection
import android.os.Environment
import android.os.Bundle
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.Toast
import androidx.core.content.FileProvider
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import androidx.fragment.app.Fragment
import androidx.preference.PreferenceManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.transition.MaterialSharedAxis
import kotlinx.serialization.json.Json
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.YuzuApplication
import org.yuzu.yuzu_emu.adapters.ScreenshotAdapter
import org.yuzu.yuzu_emu.databinding.FragmentScreenshotsBinding
import org.yuzu.yuzu_emu.layout.AutofitGridLayoutManager
import org.yuzu.yuzu_emu.model.Game
import org.yuzu.yuzu_emu.model.Screenshot
import org.yuzu.yuzu_emu.utils.DirectoryInitialization
import org.yuzu.yuzu_emu.utils.GameHelper
import org.yuzu.yuzu_emu.utils.ViewUtils.setVisible
import org.yuzu.yuzu_emu.utils.ViewUtils.updateMargins
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class ScreenshotsFragment : Fragment() {
    private var _binding: FragmentScreenshotsBinding? = null
    private val binding get() = _binding!!

    private var allScreenshots = listOf<Screenshot>()
    private var selectedFilterTitle: String? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enterTransition = MaterialSharedAxis(MaterialSharedAxis.X, true)
        returnTransition = MaterialSharedAxis(MaterialSharedAxis.X, false)
        reenterTransition = MaterialSharedAxis(MaterialSharedAxis.X, false)
    }

    override fun onCreateView(
        inflater: LayoutInflater,
        container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View {
        _binding = FragmentScreenshotsBinding.inflate(inflater, container, false)
        return binding.root
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)

        binding.toolbarScreenshots.setNavigationOnClickListener {
            requireActivity().onBackPressedDispatcher.onBackPressed()
        }

        binding.toolbarScreenshots.inflateMenu(R.menu.menu_screenshots)
        binding.toolbarScreenshots.setOnMenuItemClickListener { item ->
            when (item.itemId) {
                R.id.action_filter -> {
                    showFilterDialog()
                    true
                }
                R.id.action_export_all -> {
                    confirmExportAllScreenshots()
                    true
                }
                else -> false
            }
        }

        val columnWidth = resources.getDimensionPixelSize(R.dimen.screenshot_column_width)
        binding.listScreenshots.layoutManager = AutofitGridLayoutManager(requireContext(), columnWidth)

        loadScreenshots()
        setInsets()
    }

    private fun loadScreenshots() {
        val gameTitleMap = buildGameTitleMap()
        val dir = File(DirectoryInitialization.screenshotsDirectory)
        val files = dir.listFiles { _, name -> name.endsWith(".png", ignoreCase = true) }
            ?.sortedByDescending { it.lastModified() }
            ?: emptyList()

        val dateFormat = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.getDefault())
        allScreenshots = files.map { file ->
            val parts = file.nameWithoutExtension.split("_")
            val programIdHex = if (parts.isNotEmpty()) parts[0].uppercase(Locale.US) else "0000000000000000"
            val gameTitle = gameTitleMap[programIdHex] ?: getString(R.string.unknown)
            val formattedDate = dateFormat.format(Date(file.lastModified()))
            Screenshot(file, programIdHex, gameTitle, formattedDate)
        }

        applyCurrentFilter()
    }

    private fun applyCurrentFilter() {
        val filteredList = getFilteredScreenshots()

        if (filteredList.isEmpty()) {
            binding.listScreenshots.setVisible(false)
            binding.layoutEmpty.setVisible(true)
        } else {
            binding.listScreenshots.setVisible(true)
            binding.layoutEmpty.setVisible(false)
            binding.listScreenshots.adapter = ScreenshotAdapter(
                filteredList,
                onShareClick = { screenshot -> shareScreenshot(screenshot) },
                onExportClick = {screenshot -> exportScreenshot(screenshot) },
                onDeleteClick = { screenshot -> confirmDeleteScreenshot(screenshot) }
            )
        }
    }

    private fun getFilteredScreenshots(): List<Screenshot> {
        return if (selectedFilterTitle != null) {
            allScreenshots.filter { it.gameTitle == selectedFilterTitle }
        } else {
            allScreenshots
        }
    }

    private fun getExportDirectory(): File {
        // This will locate sdcard/Pictures and save it to Eden folder
        val picturesDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES)
            ?: File(Environment.getExternalStorageDirectory(), "Pictures")
        val edenDir = File(picturesDir, "Eden")
        if (!edenDir.exists()) {
            edenDir.mkdirs()
        }
        return edenDir
    }

    private fun exportScreenshot(screenshot: Screenshot) {
        try {
            val targetDir = getExportDirectory()
            val targetFile = File(targetDir, screenshot.file.name)
            screenshot.file.copyTo(targetFile, overwrite = true)
            MediaScannerConnection.scanFile(
                requireContext(),
                arrayOf(targetFile.absolutePath),
                arrayOf("image/png"),
                null
            )
            Toast.makeText(requireContext(), R.string.screenshot_exported, Toast.LENGTH_SHORT).show()
        } catch (e: Exception) {
            Toast.makeText(requireContext(), R.string.export_failed, Toast.LENGTH_SHORT).show()
        }
    }

    private fun confirmExportAllScreenshots() {
        val filteredList = getFilteredScreenshots()
        if (filteredList.isEmpty()) return

        MaterialAlertDialogBuilder(requireContext())
            .setTitle(R.string.export_all_screenshots)
            .setMessage(R.string.export_all_screenshots_confirmation)
            .setPositiveButton(R.string.export) { _, _ ->
                exportAllScreenshots()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun exportAllScreenshots() {
        // Just download what is filtered right now
        val filteredList = getFilteredScreenshots()
        if (filteredList.isEmpty()) return

        try {
            val targetDir = getExportDirectory()
            var count = 0
            filteredList.forEach { screenshot ->
                val targetFile = File(targetDir, screenshot.file.name)
                screenshot.file.copyTo(targetFile, overwrite = true)
                MediaScannerConnection.scanFile(
                    requireContext(),
                    arrayOf(targetFile.absolutePath),
                    arrayOf("image/png"),
                    null
                )
                count++
            }
            Toast.makeText(
                requireContext(),
                getString(R.string.all_screenshots_exported, count),
                Toast.LENGTH_SHORT
            ).show()
        } catch (e: Exception) {
            Toast.makeText(requireContext(), R.string.export_failed, Toast.LENGTH_SHORT).show()
        }
    }

    private fun showFilterDialog() {
        if (allScreenshots.isEmpty()) return

        val uniqueTitles = allScreenshots.map { it.gameTitle }.distinct().sorted()
        val filterOptions = listOf(getString(R.string.all_games)) + uniqueTitles

        val selectedIndex = if (selectedFilterTitle == null) {
            0
        } else {
            val idx = uniqueTitles.indexOf(selectedFilterTitle)
            if (idx >= 0) idx + 1 else 0
        }

        MaterialAlertDialogBuilder(requireContext())
            .setTitle(R.string.filter)
            .setSingleChoiceItems(filterOptions.toTypedArray(), selectedIndex) { dialog, which ->
                selectedFilterTitle = if (which == 0) null else filterOptions[which]
                applyCurrentFilter()
                dialog.dismiss()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun buildGameTitleMap(): Map<String, String> {
        val games = if (GameHelper.cachedGameList.isNotEmpty()) {
            GameHelper.cachedGameList
        } else {
            val context = YuzuApplication.appContext
            val preferences = PreferenceManager.getDefaultSharedPreferences(context)
            val storedGames = preferences.getStringSet(GameHelper.KEY_GAMES, emptySet()) ?: emptySet()
            storedGames.mapNotNull {
                try {
                    Json.decodeFromString<Game>(it)
                } catch (_: Exception) {
                    null
                }
            }
        }

        val map = mutableMapOf<String, String>()
        games.forEach { game ->
            if (game.title.isNotBlank()) {
                val parsed = game.programId.toULongOrNull()
                    ?: game.programId.toULongOrNull(16)
                    ?: runCatching { java.lang.Long.parseUnsignedLong(game.programId) }.getOrNull()?.toULong()
                if (parsed != null && parsed != 0UL) {
                    val hex = String.format(Locale.US, "%016X", parsed.toLong())
                    map[hex] = game.title
                }
            }
        }
        return map
    }

    private fun shareScreenshot(screenshot: Screenshot) {
        try {
            val authority = "${requireContext().packageName}.provider"
            val uri = FileProvider.getUriForFile(requireContext(), authority, screenshot.file)
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = "image/png"
                putExtra(Intent.EXTRA_STREAM, uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            startActivity(Intent.createChooser(intent, getString(R.string.share)))
        } catch (e: Exception) {
            Toast.makeText(requireContext(), R.string.error_unknown, Toast.LENGTH_SHORT).show()
        }
    }

    private fun confirmDeleteScreenshot(screenshot: Screenshot) {
        MaterialAlertDialogBuilder(requireContext())
            .setTitle(R.string.delete_screenshot)
            .setMessage(R.string.delete_screenshot_confirmation)
            .setPositiveButton(R.string.delete) { _, _ ->
                if (screenshot.file.delete()) {
                    MediaScannerConnection.scanFile(
                        requireContext(),
                        arrayOf(screenshot.file.absolutePath),
                        arrayOf("image/png"),
                        null
                    )
                    Toast.makeText(requireContext(), R.string.screenshot_deleted, Toast.LENGTH_SHORT).show()
                    loadScreenshots()
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun setInsets() {
        ViewCompat.setOnApplyWindowInsetsListener(binding.root) { _, windowInsets ->
            val barInsets = windowInsets.getInsets(WindowInsetsCompat.Type.systemBars())
            val cutoutInsets = windowInsets.getInsets(WindowInsetsCompat.Type.displayCutout())

            val leftInsets = barInsets.left + cutoutInsets.left
            val rightInsets = barInsets.right + cutoutInsets.right

            binding.toolbarScreenshots.updateMargins(left = leftInsets, right = rightInsets)
            binding.listScreenshots.updateMargins(left = leftInsets, right = rightInsets)
            binding.listScreenshots.updatePadding(bottom = barInsets.bottom)
            windowInsets
        }
    }

    override fun onDestroyView() {
        super.onDestroyView()
        _binding = null
    }
}