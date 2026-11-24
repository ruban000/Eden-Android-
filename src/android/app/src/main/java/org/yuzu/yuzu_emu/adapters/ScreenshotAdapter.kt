// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.adapters

import android.net.Uri
import android.view.LayoutInflater
import android.view.ViewGroup
import org.yuzu.yuzu_emu.databinding.CardScreenshotBinding
import org.yuzu.yuzu_emu.model.Screenshot
import org.yuzu.yuzu_emu.viewholder.AbstractViewHolder

class ScreenshotAdapter(
    screenshots: List<Screenshot>,
    // Items below card_screenshot
    private val onShareClick: (Screenshot) -> Unit,
    private val onExportClick: (Screenshot) -> Unit,
    private val onDeleteClick: (Screenshot) -> Unit
) : AbstractListAdapter<Screenshot, ScreenshotAdapter.ScreenshotViewHolder>(screenshots) {

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): ScreenshotViewHolder {
        val binding = CardScreenshotBinding.inflate(LayoutInflater.from(parent.context), parent, false)
        return ScreenshotViewHolder(binding)
    }

    inner class ScreenshotViewHolder(val binding: CardScreenshotBinding) : AbstractViewHolder<Screenshot>(binding) {
        override fun bind(model: Screenshot) {
            binding.textTitle.text = model.gameTitle
            binding.textTimestamp.text = "${model.formattedDate} • ${model.programIdHex}"

            binding.imageScreenshot.setImageURI(Uri.fromFile(model.file))

            binding.buttonShare.setOnClickListener { onShareClick(model) }
            binding.buttonExport.setOnClickListener { onExportClick(model) }
            binding.buttonDelete.setOnClickListener { onDeleteClick(model) }
        }
    }
}