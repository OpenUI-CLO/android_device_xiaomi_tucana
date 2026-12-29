// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.graphics.*
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Draws a crisp, resolution-independent device & timestamp watermark
 * matching the classic Mi Note 10 / 10 Pro 108MP Penta Camera layout.
 */
object WatermarkProcessor {

    fun drawWatermark(
        bitmap: Bitmap,
        deviceTitle: String,
        showDevice: Boolean,
        showTimestamp: Boolean,
        customText: String,
    ): Bitmap {
        if (!showDevice && !showTimestamp) return bitmap
        val out = if (bitmap.isMutable) bitmap else bitmap.copy(Bitmap.Config.ARGB_8888, true)
        val canvas = Canvas(out)
        val w = out.width.toFloat()
        val h = out.height.toFloat()
        val shortEdge = minOf(w, h)
        val margin = shortEdge * 0.036f

        if (showDevice) {
            val titleSize = shortEdge * 0.029f
            val subSize = shortEdge * 0.0175f
            val iconSize = shortEdge * 0.044f
            val baseY = h - margin

            // Minimal 5-dot penta camera emblem (clean vector, zero copyrighted logos)
            val iconPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.WHITE
                style = Paint.Style.FILL
                setShadowLayer(shortEdge * 0.004f, 0f, shortEdge * 0.002f, Color.argb(170, 0, 0, 0))
            }
            val rBig = iconSize * 0.14f
            val rSmall = iconSize * 0.09f
            val icX = margin + iconSize * 0.25f
            val icTop = baseY - iconSize * 0.95f
            canvas.drawCircle(icX, icTop + rBig, rBig, iconPaint)
            canvas.drawCircle(icX, icTop + rBig * 3.4f, rBig, iconPaint)
            canvas.drawCircle(icX, icTop + rBig * 5.8f, rBig, iconPaint)
            canvas.drawCircle(icX + rBig * 2.5f, icTop + rBig * 2.0f, rSmall, iconPaint)
            canvas.drawCircle(icX + rBig * 2.5f, icTop + rBig * 4.6f, rSmall, iconPaint)

            // Vertical divider
            val divX = margin + iconSize * 0.85f
            val divPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.argb(190, 255, 255, 255)
                strokeWidth = shortEdge * 0.0022f
            }
            canvas.drawLine(divX, baseY - iconSize * 0.92f, divX, baseY - iconSize * 0.04f, divPaint)

            val textX = divX + shortEdge * 0.018f
            val titlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.WHITE
                textSize = titleSize
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                letterSpacing = 0.06f
                setShadowLayer(shortEdge * 0.005f, 0f, shortEdge * 0.002f, Color.argb(190, 0, 0, 0))
            }
            val subPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.argb(230, 255, 255, 255)
                textSize = subSize
                typeface = Typeface.create("sans-serif", Typeface.NORMAL)
                letterSpacing = 0.12f
                setShadowLayer(shortEdge * 0.004f, 0f, shortEdge * 0.002f, Color.argb(180, 0, 0, 0))
            }

            val line1 = if (customText.isNotEmpty()) "$deviceTitle · $customText" else deviceTitle
            val line2 = "108MP PENTA CAMERA"
            canvas.drawText(line1, textX, baseY - subSize * 1.45f, titlePaint)
            canvas.drawText(line2, textX, baseY - subSize * 0.15f, subPaint)
        }

        if (showTimestamp) {
            val tsSize = shortEdge * 0.022f
            val tsText = SimpleDateFormat("yyyy/MM/dd HH:mm", Locale.US).format(Date())
            val tsPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.argb(235, 255, 255, 255)
                textSize = tsSize
                typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
                textAlign = Paint.Align.RIGHT
                setShadowLayer(shortEdge * 0.004f, 0f, shortEdge * 0.002f, Color.argb(190, 0, 0, 0))
            }
            canvas.drawText(tsText, w - margin, h - margin - tsSize * 0.15f, tsPaint)
        }
        return out
    }
}
