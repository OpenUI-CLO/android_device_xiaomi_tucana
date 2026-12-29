// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.graphics.*
import kotlin.math.abs

/**
 * Clean edge-preserving skin smoothing & gentle tone lift for Front camera retouch.
 * level: 0 = Off, 1 = Soft, 2 = Medium, 3 = High
 */
object BeautyProcessor {

    fun applyBeauty(src: Bitmap, level: Int): Bitmap {
        if (level <= 0) return src
        val strength = when (level) {
            1 -> 0.28f
            2 -> 0.48f
            else -> 0.68f
        }
        val w = src.width
        val h = src.height

        // Fast smooth layer via 25% downscale + upscale
        val sw = (w * 0.22f).toInt().coerceAtLeast(64)
        val sh = (h * 0.22f).toInt().coerceAtLeast(64)
        val down = Bitmap.createScaledBitmap(src, sw, sh, true)
        val smooth = Bitmap.createScaledBitmap(down, w, h, true)
        down.recycle()

        val out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val srcRow = IntArray(w)
        val smRow = IntArray(w)
        val outRow = IntArray(w)
        val edgeThreshold = 28

        for (y in 0 until h) {
            src.getPixels(srcRow, 0, w, 0, y, w, 1)
            smooth.getPixels(smRow, 0, w, 0, y, w, 1)
            for (x in 0 until w) {
                val sp = srcRow[x]
                val bp = smRow[x]
                val sr = (sp ushr 16) and 0xFF
                val sg = (sp ushr 8) and 0xFF
                val sb = sp and 0xFF
                val br = (bp ushr 16) and 0xFF
                val bg = (bp ushr 8) and 0xFF
                val bb = bp and 0xFF

                // Only smooth low-contrast skin tones (preserves eyes, hair, lashes)
                val diff = (abs(sr - br) + abs(sg - bg) + abs(sb - bb)) / 3
                val isSkin = sr > 80 && sg > 40 && sb > 25 && sr > sg && sr > sb && (sr - minOf(sg, sb)) > 12
                val blend = if (isSkin && diff < edgeThreshold) {
                    strength * (1f - diff.toFloat() / edgeThreshold)
                } else {
                    0f
                }
                val r = (sr * (1f - blend) + br * blend + (level * 2.5f)).toInt().coerceIn(0, 255)
                val g = (sg * (1f - blend) + bg * blend + (level * 2.0f)).toInt().coerceIn(0, 255)
                val b = (sb * (1f - blend) + bb * blend + (level * 1.5f)).toInt().coerceIn(0, 255)
                outRow[x] = (0xFF shl 24) or (r shl 16) or (g shl 8) or b
            }
            out.setPixels(outRow, 0, w, 0, y, w, 1)
        }
        smooth.recycle()
        return out
    }
}
