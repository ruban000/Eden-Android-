// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.SweepGradient
import android.graphics.drawable.Drawable
import android.graphics.drawable.InsetDrawable
import android.view.View
import android.view.animation.LinearInterpolator
import android.view.ViewTreeObserver
import androidx.appcompat.app.AlertDialog
import androidx.core.content.ContextCompat
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.R as MaterialR
import org.yuzu.yuzu_emu.R

/**
 * Material alert dialogs with EdenCard chrome on every color preset; synthwave
 * [R.drawable.eden_dialog_background] when the Eden static color theme is selected.
 */
object EdenDialog {
    private const val CHROME_APPLIED_TAG_KEY = 0x07E00001
    private const val SYNTHWAVE_ROTATION_MS = 7_000L

    fun builder(context: Context): MaterialAlertDialogBuilder =
        EdenMaterialAlertDialogBuilder(context)

    private class EdenMaterialAlertDialogBuilder(context: Context) :
        MaterialAlertDialogBuilder(context) {

        override fun create(): AlertDialog =
            super.create().also(::scheduleEdenCardChromeBeforeDraw)
    }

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
        val decor = window.decorView

        val frame: Drawable
        if (ThemeHelper.usesEdenSynthwaveDialogBorder()) {
            val synthwave = SynthwaveDialogFrameDrawable(context, decor)
            synthwave.start()
            dialog.setOnDismissListener { synthwave.stop() }
            frame = synthwave
        } else {
            frame = ContextCompat.getDrawable(context, R.drawable.theme_card_background)?.mutate()
                ?: return
        }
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

    /**
     * Programmatic [eden_dialog_background] with a continuous 360° sweep gradient rotation.
     */
    private class SynthwaveDialogFrameDrawable(
        context: Context,
        private val decor: View,
    ) : Drawable() {
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = ContextCompat.getColor(context, R.color.eden_card_background)
        }
        private val outer = RectF()
        private val inner = RectF()
        private val shaderMatrix = Matrix()
        private val gradientColors = intArrayOf(
            ContextCompat.getColor(context, R.color.eden_border_gradient_start),
            ContextCompat.getColor(context, R.color.eden_accent_purple),
            ContextCompat.getColor(context, R.color.eden_border_gradient_end),
            ContextCompat.getColor(context, R.color.eden_border_gradient_start),
        )
        private val gradientStops = floatArrayOf(0f, 1f / 3f, 2f / 3f, 1f)
        private val cornerRadius = context.resources.getDimension(R.dimen.eden_card_corner_radius)
        private val innerCornerRadius =
            context.resources.getDimension(R.dimen.eden_card_inner_corner_radius)
        private val inset = context.resources.getDimension(R.dimen.eden_card_stroke_width)

        private var sweep: SweepGradient? = null
        private var centerX = 0f
        private var centerY = 0f
        private var rotation = 0f
        private var rotationAnimator: ValueAnimator? = null

        init {
            callback = object : Callback {
                override fun invalidateDrawable(who: Drawable) = decor.invalidate()
                override fun scheduleDrawable(who: Drawable, what: Runnable, atTime: Long) {
                    decor.postDelayed(what, atTime - android.os.SystemClock.uptimeMillis())
                }
                override fun unscheduleDrawable(who: Drawable, what: Runnable) {
                    decor.removeCallbacks(what)
                }
            }
        }

        fun start() {
            if (rotationAnimator?.isStarted == true) return
            rotationAnimator = ValueAnimator.ofFloat(0f, 360f).apply {
                duration = SYNTHWAVE_ROTATION_MS
                repeatCount = ValueAnimator.INFINITE
                repeatMode = ValueAnimator.RESTART
                interpolator = LinearInterpolator()
                addUpdateListener {
                    rotation = it.animatedValue as Float
                    invalidateSelf()
                }
                start()
            }
        }

        fun stop() {
            rotationAnimator?.cancel()
            rotationAnimator = null
            rotation = 0f
        }

        override fun onBoundsChange(bounds: Rect) {
            outer.set(bounds)
            inner.set(
                bounds.left + inset,
                bounds.top + inset,
                bounds.right - inset,
                bounds.bottom - inset,
            )
            centerX = bounds.exactCenterX()
            centerY = bounds.exactCenterY()
            sweep = SweepGradient(centerX, centerY, gradientColors, gradientStops).also {
                borderPaint.shader = it
            }
        }

        override fun draw(canvas: Canvas) {
            val shader = sweep ?: return
            shaderMatrix.setRotate(rotation, centerX, centerY)
            shader.setLocalMatrix(shaderMatrix)
            canvas.drawRoundRect(outer, cornerRadius, cornerRadius, borderPaint)
            if (inner.width() > 0f && inner.height() > 0f) {
                canvas.drawRoundRect(inner, innerCornerRadius, innerCornerRadius, fillPaint)
            }
        }

        override fun setAlpha(alpha: Int) {
            borderPaint.alpha = alpha
            fillPaint.alpha = alpha
        }

        override fun setColorFilter(colorFilter: android.graphics.ColorFilter?) {
            borderPaint.colorFilter = colorFilter
            fillPaint.colorFilter = colorFilter
        }

        @Deprecated("Deprecated in Java")
        override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
    }
}