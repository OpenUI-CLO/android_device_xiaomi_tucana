// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.graphics.*
import kotlin.math.pow

/**
 * Burial GCam-inspired per-sensor tone curve, color balance, and luma-only
 * micro-detail sharpening tuned specifically for Xiaomi Mi Note 10 / 10 Pro (tucana).
 *
 * Profiles:
 *  0 = OpenUI Burial (balanced S-curve, per-lens luma micro-detail, natural color)
 *  1 = Natural (pure ISP output, minimal processing)
 *  2 = Vivid (deeper contrast + richer color)
 */
object ImageTuner {

    private data class LensTuning(
        val shadowLift: Float,
        val contrast: Float,
        val saturation: Float,
        val warmth: Float,
        val lumaSharpness: Float,
    )

    private fun tuningFor(cameraId: String, profile: Int): LensTuning {
        if (profile == 1) {
            return LensTuning(0f, 1.0f, 1.0f, 0f, 0f)
        }
        val base = when (cameraId) {
            // Cam 0: s5khmx 8P/7P 108MP (27MP bin) — Burial deep blacks + crisp 8P micro-detail
            TucanaLenses.REAR_MAIN.cameraId -> LensTuning(shadowLift = -2f, contrast = 1.05f, saturation = 1.06f, warmth = 1.0f, lumaSharpness = 0.20f)
            // Cam 2: s5k2l7 2x 50mm Portrait — organic filmic sharpening + warm natural skin tones
            TucanaLenses.REAR_TELE2X.cameraId -> LensTuning(shadowLift = 0f, contrast = 1.03f, saturation = 1.04f, warmth = 1.5f, lumaSharpness = 0.13f)
            // Cam 3: imx350 0.6x Ultra-Wide — shadow lift + crispness + saturation match to Main
            TucanaLenses.REAR_UW.cameraId -> LensTuning(shadowLift = 3f, contrast = 1.05f, saturation = 1.09f, warmth = 0.5f, lumaSharpness = 0.24f)
            // Cam 5: ov08a10 5x Tele OIS — Burial telephoto dehaze + stronger luma clarity
            TucanaLenses.REAR_TELE5X.cameraId -> LensTuning(shadowLift = -4f, contrast = 1.09f, saturation = 1.08f, warmth = 0.5f, lumaSharpness = 0.30f)
            // Cam 4: ov02a10 Macro — clean micro-contrast
            TucanaLenses.REAR_MACRO.cameraId -> LensTuning(shadowLift = 0f, contrast = 1.06f, saturation = 1.06f, warmth = 0f, lumaSharpness = 0.22f)
            // Cam 1: s5kgd1 Front — skin-friendly soft curve, minimal sharpening
            else -> LensTuning(shadowLift = 2f, contrast = 1.02f, saturation = 1.02f, warmth = 1.0f, lumaSharpness = 0.08f)
        }
        return if (profile == 2) {
            base.copy(
                contrast = base.contrast + 0.05f,
                saturation = base.saturation + 0.10f,
                lumaSharpness = (base.lumaSharpness + 0.06f).coerceAtMost(0.38f)
            )
        } else {
            base
        }
    }

    fun applyTuning(src: Bitmap, cameraId: String, profile: Int): Bitmap {
        if (profile == 1) return src
        val w = src.width
        val h = src.height
        // Skip pixel-level passes on 108 MP to keep capture fast & memory-safe
        if (w.toLong() * h.toLong() > 36_000_000L) return src

        val t = tuningFor(cameraId, profile)

        // 1. Color matrix (contrast, saturation, subtle warmth) via GPU/Skia Canvas
        val out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(out)
        val cm = ColorMatrix()
        cm.setSaturation(t.saturation)
        val c = t.contrast
        val offset = (-0.5f * c + 0.5f) * 255f + t.shadowLift
        cm.postConcat(ColorMatrix(floatArrayOf(
            c, 0f, 0f, 0f, offset + t.warmth,
            0f, c, 0f, 0f, offset + t.warmth * 0.4f,
            0f, 0f, c, 0f, offset - t.warmth * 0.6f,
            0f, 0f, 0f, 1f, 0f
        )))
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            colorFilter = ColorMatrixColorFilter(cm)
        }
        canvas.drawBitmap(src, 0f, 0f, paint)

        // 2. Gentle luma-only unsharp mask (enhances micro-detail without adding chroma noise)
        // Skip on >28 MP (32MP front) to keep RAM/latency low
        if (t.lumaSharpness > 0.05f && w.toLong() * h.toLong() <= 28_000_000L) {
            applyLumaUnsharpMask(out, t.lumaSharpness)
        }
        return out
    }

    /**
     * Fast 3-row streaming luma-only unsharp mask (radius 1) with noise-floor threshold
     * (Burial Sabre/sharpness threshold concept: sharpens real edges, ignores flat shadow grain).
     */
    private fun applyLumaUnsharpMask(bmp: Bitmap, amount: Float) {
        val w = bmp.width
        val h = bmp.height
        if (w < 4 || h < 4) return

        var prev = IntArray(w)
        var curr = IntArray(w)
        var next = IntArray(w)
        val outRow = IntArray(w)

        bmp.getPixels(prev, 0, w, 0, 0, w, 1)
        bmp.getPixels(curr, 0, w, 0, 1, w, 1)

        // Noise floor threshold: ignore tiny +/- 4 luma ripples so shadows stay silky clean
        val noiseThreshold = 4

        for (y in 1 until h - 1) {
            bmp.getPixels(next, 0, w, 0, y + 1, w, 1)
            outRow[0] = curr[0]
            outRow[w - 1] = curr[w - 1]
            for (x in 1 until w - 1) {
                val p = curr[x]
                val r = (p ushr 16) and 0xFF
                val g = (p ushr 8) and 0xFF
                val b = p and 0xFF
                val yc = (r * 77 + g * 150 + b * 29) ushr 8

                val yAvg = (
                    luma(prev[x]) + luma(next[x]) +
                    luma(curr[x - 1]) + luma(curr[x + 1])
                ) ushr 2

                val diff = yc - yAvg
                if (diff > noiseThreshold || diff < -noiseThreshold) {
                    val delta = (diff * amount).toInt().coerceIn(-24, 24)
                    val nr = (r + delta).coerceIn(0, 255)
                    val ng = (g + delta).coerceIn(0, 255)
                    val nb = (b + delta).coerceIn(0, 255)
                    outRow[x] = (0xFF shl 24) or (nr shl 16) or (ng shl 8) or nb
                } else {
                    outRow[x] = p
                }
            }
            bmp.setPixels(outRow, 0, w, 0, y, w, 1)
            val tmp = prev
            prev = curr
            curr = next
            next = tmp
        }
    }

    private fun luma(p: Int): Int {
        return (((p ushr 16) and 0xFF) * 77 + ((p ushr 8) and 0xFF) * 150 + (p and 0xFF) * 29) ushr 8
    }
}
