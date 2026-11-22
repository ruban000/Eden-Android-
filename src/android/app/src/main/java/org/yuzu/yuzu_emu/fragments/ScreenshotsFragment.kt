// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.fragments

import android.content.Intent
import android.media.MediaScannerConnection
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
import androidx.recyclerview.widget.LinearLayoutManager
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.transition.MaterialSharedAxis
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.adapters.ScreenshotAdapter
import org.yuzu.yuzu_emu.databinding.FragmentScreenshotsBinding
import org.yuzu.yuzu_emu.model.Screenshot
import org.yuzu.yuzu_emu.utils.DirectoryInitialization
import org.yuzu.yuzu_emu.utils.NativeConfig
import org.yuzu.yuzu_emu.utils.ViewUtils.setVisible
import org.yuzu.yuzu_emu.utils.ViewUtils.updateMargins
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class ScreenshotsFragment : Fragment() {
    private var _binding: FragmentScreenshotsBinding? = null
    private val binding get() = _binding!!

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

        binding.listScreenshots.layoutManager = LinearLayoutManager(requireContext())
        loadScreenshots()
        setInsets()
    }

    private fun loadScreenshots() {
        val dir = File(DirectoryInitialization.screenshotsDirectory)
        val files = dir.listFiles { _, name -> name.endsWith(".png", ignoreCase = true) }
            ?.sortedByDescending { it.lastModified() }
            ?: emptyList()

        if (files.isEmpty()) {
            binding.listScreenshots.setVisible(false)
            binding.layoutEmpty.setVisible(true)
            return
        }

        binding.listScreenshots.setVisible(true)
        binding.layoutEmpty.setVisible(false)

        val dateFormat = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.getDefault())
        val screenshots = files.map { file ->
            val parts = file.nameWithoutExtension.split("_")
            val programId = if (parts.isNotEmpty()) parts[0].uppercase(Locale.US) else "0000000000000000"
            val formattedDate = dateFormat.format(Date(file.lastModified()))
            Screenshot(file, programId, formattedDate)
        }

        binding.listScreenshots.adapter = ScreenshotAdapter(
            screenshots,
            onShareClick = { screenshot -> shareScreenshot(screenshot) },
            onDeleteClick = { screenshot -> confirmDeleteScreenshot(screenshot) }
        )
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