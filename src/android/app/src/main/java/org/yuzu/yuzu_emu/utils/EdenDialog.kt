// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.content.Context
import android.graphics.Color
import android.graphics.drawable.Drawable
import android.graphics.drawable.InsetDrawable
import android.view.View
import android.view.ViewTreeObserver
import androidx.appcompat.app.AlertDialog
import androidx.core.content.ContextCompat
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.R as MaterialR
import org.yuzu.yuzu_emu.R

/**
 * Material alert dialogs with EdenCard chrome on every color preset; synthwave
 * [eden_dialog_background] when the Eden static color theme is selected.
 */
object EdenDialog {
    private const val CHROME_APPLIED_TAG_KEY = 0x07E00001

    fun builder(context: Context): MaterialAlertDialogBuilder =
        EdenMaterialAlertDialogBuilder(context)

    private class EdenMaterialAlertDialogBuilder(context: Context) :
        MaterialAlertDialogBuilder(context) {

        override fun create(): AlertDialog =
            super.create().also(::scheduleEdenCardChromeBeforeDraw)
    }

    /**
     * Apply card chrome before the first frame. Master uses stock Material backgrounds with no
     * post-show mutations; [android.content.DialogInterface.OnShowListener] ran after the
     * dialog was visible and re-laid out the window, which caused a shake.
     */
    private fun scheduleEdenCardChromeBeforeDraw(dialog: AlertDialog) {
        val decor = dialog.window?.decorView ?: return
        if (decor.getTag(CHROME_APPLIED_TAG_KEY) == true) return
        decor.viewTreeObserver.addOnPreDrawListener(object : ViewTreeObserver.OnPreDrawListener {
            override fun onPreDraw(): Boolean {
                if (decor.getTag(CHROME_APPLIED_TAG_KEY) == true) return true
                applyEdenCardChrome(dialog)
                decor.setTag(CHROME_APPLIED_TAG_KEY, true)
                return false
            }
        })
    }

    private fun applyEdenCardChrome(dialog: AlertDialog) {
        val window = dialog.window ?: return
        val context = window.context
        val frameRes = if (ThemeHelper.usesEdenSynthwaveDialogBorder()) {
            R.drawable.eden_dialog_background
        } else {
            R.drawable.theme_card_background
        }
        val frame = ContextCompat.getDrawable(context, frameRes)?.mutate() ?: return
        window.setBackgroundDrawable(dialogInsets(context, frame))

        val strokePx = context.resources.getDimensionPixelSize(R.dimen.eden_card_stroke_width)
        val panel = dialog.findViewById<View>(MaterialR.id.parentPanel) ?: return
        panel.setPadding(strokePx, strokePx, strokePx, strokePx)
        panel.setBackgroundColor(Color.TRANSPARENT)
        clearPanelOverlays(dialog)
    }

    private fun clearPanelOverlays(dialog: AlertDialog) {
        val ids = intArrayOf(
            MaterialR.id.contentPanel,
            MaterialR.id.customPanel,
            androidx.appcompat.R.id.topPanel,
        )
        for (id in ids) {
            dialog.findViewById<View>(id)?.setBackgroundColor(Color.TRANSPARENT)
        }
    }

    private fun dialogInsets(context: Context, frame: Drawable): InsetDrawable {
        val res = context.resources
        return InsetDrawable(
            frame,
            res.getDimensionPixelSize(MaterialR.dimen.mtrl_alert_dialog_background_inset_start),
            res.getDimensionPixelSize(MaterialR.dimen.mtrl_alert_dialog_background_inset_top),
            res.getDimensionPixelSize(MaterialR.dimen.mtrl_alert_dialog_background_inset_end),
            res.getDimensionPixelSize(MaterialR.dimen.mtrl_alert_dialog_background_inset_bottom),
        )
    }
}