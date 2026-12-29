// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.content.Context
import android.graphics.*
import kotlin.math.exp
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sqrt

/**
 * Portrait processor for OpenUI Camera.
 *
 * - Builds the subject matte from the segmentation model or, without a person in it, from the
 *   hardware face detection boxes (or the tapped focus point for objects), and refines its
 *   boundaries with a joint-bilateral edge filter.
 * - Memory-safe for 32 MP front portraits: never allocates full-resolution intermediate
 *   blur or alpha bitmaps (scales directly via Canvas/BitmapShader).
 */
object PortraitProcessor {

    data class FaceHint(
        val cx: Float, // normalized 0..1 portrait X
        val cy: Float, // normalized 0..1 portrait Y
        val rx: Float, // normalized half-width
        val ry: Float, // normalized half-height
    )

    fun applyPortrait(
        context: Context,
        src: Bitmap,
        apertureF: Float = 2.0f,
        lightMode: StudioLightMode = StudioLightMode.NATURAL,
        focusX: Float = 0.5f,
        focusY: Float = 0.42f,
        faces: List<FaceHint> = emptyList(),
    ): Bitmap {
        val w = src.width
        val h = src.height
        val strength = ((8.0f - apertureF.coerceIn(1.4f, 8.0f)) / 6.6f).coerceIn(0.18f, 1.0f)

        // 0. Run GCam-style on-device neural portrait segmentation (MediaPipe TFLite, ~35 ms)
        val neural = NeuralSegmenter.segment(context, src)
        val useNeural = neural != null && neural.personCoverage in 0.025f..0.96f

        // 1. Downscaled working matte (matches neural 256x256 when active, or max 220px)
        val mw: Int
        val mh: Int
        if (useNeural) {
            mw = neural!!.width
            mh = neural.height
        } else {
            val mScale = 220f / max(w, h).toFloat()
            mw = (w * mScale).toInt().coerceAtLeast(32)
            mh = (h * mScale).toInt().coerceAtLeast(32)
        }
        val small = Bitmap.createScaledBitmap(src, mw, mh, true)
        val smallPx = IntArray(mw * mh)
        small.getPixels(smallPx, 0, mw, 0, 0, mw, mh)
        small.recycle()

        // 2. Build subject foreground matte: neural person mask first, else face/object fallback
        val matte: FloatArray
        if (useNeural) {
            matte = neural!!.mask
        } else {
            matte = FloatArray(mw * mh)
            val hasFaces = faces.isNotEmpty()
            if (hasFaces) {
                for (y in 0 until mh) {
                    val ny = y.toFloat() / mh
                    for (x in 0 until mw) {
                        val nx = x.toFloat() / mw
                        var best = 0f
                        for (f in faces) {
                            val hdx = (nx - f.cx) / (f.rx * 1.45f).coerceAtLeast(0.10f)
                            val hdy = (ny - (f.cy - f.ry * 0.12f)) / (f.ry * 1.55f).coerceAtLeast(0.12f)
                            val headDist = hypot(hdx.toDouble(), hdy.toDouble()).toFloat()
                            val headProb = smoothstep(1.35f, 0.72f, headDist)

                            val torsoTop = f.cy + f.ry * 0.55f
                            var torsoProb = 0f
                            if (ny >= torsoTop - f.ry * 0.4f) {
                                val tdx = (nx - f.cx) / (f.rx * 2.85f).coerceAtLeast(0.22f)
                                val tdy = if (ny < torsoTop) (torsoTop - ny) / (f.ry * 0.8f) else 0f
                                val torsoDist = hypot(tdx.toDouble(), tdy.toDouble()).toFloat()
                                torsoProb = smoothstep(1.25f, 0.65f, torsoDist)
                            }
                            best = max(best, max(headProb, torsoProb))
                        }
                        val idx = y * mw + x
                        matte[idx] = best
                    }
                }
            } else {
                val fx = (focusX * mw).toInt().coerceIn(2, mw - 3)
                val fy = (focusY * mh).toInt().coerceAtLeast(2).coerceAtMost(mh - 3)
                var sr = 0f; var sg = 0f; var sb = 0f; var cnt = 0
                for (dy in -2..2) {
                    for (dx in -2..2) {
                        val p = smallPx[(fy + dy) * mw + (fx + dx)]
                        sr += (p ushr 16) and 0xFF
                        sg += (p ushr 8) and 0xFF
                        sb += p and 0xFF
                        cnt++
                    }
                }
                sr /= cnt; sg /= cnt; sb /= cnt

                var br = 0f; var bg = 0f; var bb = 0f; var bcnt = 0
                for (x in 0 until mw step 4) {
                    for (y in intArrayOf(2, mh - 3)) {
                        val p = smallPx[y * mw + x]
                        br += (p ushr 16) and 0xFF
                        bg += (p ushr 8) and 0xFF
                        bb += p and 0xFF
                        bcnt++
                    }
                }
                br /= bcnt; bg /= bcnt; bb /= bcnt

                for (y in 0 until mh) {
                    val ny = y.toFloat() / mh
                    for (x in 0 until mw) {
                        val nx = x.toFloat() / mw
                        val d = hypot(((nx - focusX) / 0.34f).toDouble(), ((ny - focusY) / 0.42f).toDouble()).toFloat()
                        val spatial = smoothstep(1.35f, 0.55f, d)
                        val p = smallPx[y * mw + x]
                        val r = ((p ushr 16) and 0xFF).toFloat()
                        val g = ((p ushr 8) and 0xFF).toFloat()
                        val b = (p and 0xFF).toFloat()
                        val dSub = sqrt((r - sr) * (r - sr) + (g - sg) * (g - sg) + (b - sb) * (b - sb))
                        val dBg = sqrt((r - br) * (r - br) + (g - bg) * (g - bg) + (b - bb) * (b - bb))
                        val colorAffinity = (dBg / (dSub + dBg + 1f)).coerceIn(0f, 1f)
                        val singlePrior = (spatial * 0.68f + colorAffinity * spatial * 0.42f).coerceIn(0f, 1f)
                        val idx = y * mw + x
                        matte[idx] = singlePrior
                    }
                }
            }
        }

        // 4. Edge-preserving joint bilateral refinement (light radius=2 on neural matte to keep hair crisp!)
        val refined = refineMatteJointBilateral(matte, smallPx, mw, mh, radius = if (useNeural) 2 else 4)

        // 5. Multi-scale creamy optical bokeh (deep optical falloff + specular highlight bloom)
        val blurLongSide = (240 - (strength * 140).toInt()).coerceIn(96, 240)
        val bScale = blurLongSide.toFloat() / max(w, h).toFloat()
        val bw = (w * bScale).toInt().coerceAtLeast(36)
        val bh = (h * bScale).toInt().coerceAtLeast(36)
        val tiny = Bitmap.createScaledBitmap(src, bw, bh, true)
        val radius = (6 + (strength * 15).toInt()).coerceIn(6, 21)
        var blurredSmall = boxBlur(tiny, radius)
        tiny.recycle()
        val pass2 = boxBlur(blurredSmall, (radius * 0.8f).toInt().coerceAtLeast(4))
        blurredSmall.recycle()
        blurredSmall = boxBlur(pass2, (radius * 0.55f).toInt().coerceAtLeast(3))
        pass2.recycle()
        boostBokehHighlights(blurredSmall, strength)

        // 6. Small alpha matte bitmap (drawn stretched directly via Canvas — zero full-res allocation!)
        val matteBmpSmall = Bitmap.createBitmap(mw, mh, Bitmap.Config.ARGB_8888)
        val mattePx = IntArray(mw * mh)
        for (i in mattePx.indices) {
            val a = (refined[i].coerceIn(0f, 1f) * 255f).toInt()
            mattePx[i] = (a shl 24)
        }
        matteBmpSmall.setPixels(mattePx, 0, mw, 0, 0, mw, mh)

        // 7. Composite background + sharp foreground in-place on a single full-res output bitmap
        val out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(out)
        val dstRect = Rect(0, 0, w, h)

        val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
        when (lightMode) {
            StudioLightMode.NATURAL -> {
                val cm = ColorMatrix()
                cm.setSaturation(0.92f)
                cm.postConcat(ColorMatrix().apply { setScale(0.95f, 0.95f, 0.96f, 1f) })
                bgPaint.colorFilter = ColorMatrixColorFilter(cm)
            }
            StudioLightMode.STUDIO -> {
                bgPaint.colorFilter = ColorMatrixColorFilter(ColorMatrix().apply {
                    setScale(0.84f, 0.84f, 0.86f, 1f)
                })
            }
            StudioLightMode.CONTOUR -> {
                val cm = ColorMatrix()
                cm.setSaturation(0.45f)
                cm.postConcat(ColorMatrix().apply { setScale(0.42f, 0.42f, 0.46f, 1f) })
                bgPaint.colorFilter = ColorMatrixColorFilter(cm)
            }
            StudioLightMode.STAGE -> {
                val cm = ColorMatrix()
                cm.setSaturation(0.10f)
                cm.postConcat(ColorMatrix().apply { setScale(0.08f, 0.08f, 0.10f, 1f) })
                bgPaint.colorFilter = ColorMatrixColorFilter(cm)
            }
        }
        canvas.drawBitmap(blurredSmall, null, dstRect, bgPaint)
        blurredSmall.recycle()

        // Cut sharp foreground using stretched matteBmpSmall (saves >120 MB on 32 MP front!)
        val saveCount = canvas.saveLayer(0f, 0f, w.toFloat(), h.toFloat(), null)
        val fgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        when (lightMode) {
            StudioLightMode.STUDIO -> {
                fgPaint.colorFilter = ColorMatrixColorFilter(ColorMatrix().apply {
                    setScale(1.07f, 1.06f, 1.04f, 1f)
                })
            }
            StudioLightMode.CONTOUR -> {
                fgPaint.colorFilter = ColorMatrixColorFilter(ColorMatrix(floatArrayOf(
                    1.12f, 0f, 0f, 0f, -8f,
                    0f, 1.11f, 0f, 0f, -8f,
                    0f, 0f, 1.09f, 0f, -8f,
                    0f, 0f, 0f, 1f, 0f
                )))
            }
            StudioLightMode.STAGE -> {
                fgPaint.colorFilter = ColorMatrixColorFilter(ColorMatrix(floatArrayOf(
                    1.14f, 0f, 0f, 0f, -6f,
                    0f, 1.13f, 0f, 0f, -6f,
                    0f, 0f, 1.10f, 0f, -6f,
                    0f, 0f, 0f, 1f, 0f
                )))
            }
            StudioLightMode.NATURAL -> {
                fgPaint.colorFilter = ColorMatrixColorFilter(ColorMatrix(floatArrayOf(
                    1.04f, 0f, 0f, 0f, 2f,
                    0f, 1.03f, 0f, 0f, 1f,
                    0f, 0f, 1.01f, 0f, 0f,
                    0f, 0f, 0f, 1f, 0f
                )))
            }
        }
        canvas.drawBitmap(src, 0f, 0f, fgPaint)
        val maskPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG).apply {
            xfermode = PorterDuffXfermode(PorterDuff.Mode.DST_IN)
        }
        canvas.drawBitmap(matteBmpSmall, null, dstRect, maskPaint)
        canvas.restoreToCount(saveCount)
        matteBmpSmall.recycle()

        return out
    }

    private fun refineMatteJointBilateral(
        matte: FloatArray,
        rgb: IntArray,
        w: Int,
        h: Int,
        radius: Int,
    ): FloatArray {
        val out = FloatArray(w * h)
        val sigmaColor2 = 2f * 32f * 32f
        val sigmaSpace2 = 2f * radius * radius.toFloat()
        for (y in 0 until h) {
            for (x in 0 until w) {
                val idx = y * w + x
                val cp = rgb[idx]
                val cr = (cp ushr 16) and 0xFF
                val cg = (cp ushr 8) and 0xFF
                val cb = cp and 0xFF
                var wSum = 0f
                var vSum = 0f
                val y0 = max(0, y - radius)
                val y1 = min(h - 1, y + radius)
                val x0 = max(0, x - radius)
                val x1 = min(w - 1, x + radius)
                for (ny in y0..y1) {
                    val dy = ny - y
                    for (nx in x0..x1) {
                        val dx = nx - x
                        val nIdx = ny * w + nx
                        val np = rgb[nIdx]
                        val dr = ((np ushr 16) and 0xFF) - cr
                        val dg = ((np ushr 8) and 0xFF) - cg
                        val db = (np and 0xFF) - cb
                        val cDist2 = (dr * dr + dg * dg + db * db).toFloat()
                        val sDist2 = (dx * dx + dy * dy).toFloat()
                        val weight = exp((-cDist2 / sigmaColor2 - sDist2 / sigmaSpace2).toDouble()).toFloat()
                        wSum += weight
                        vSum += weight * matte[nIdx]
                    }
                }
                val v = if (wSum > 0f) vSum / wSum else matte[idx]
                out[idx] = smoothstep(0.26f, 0.74f, v)
            }
        }
        return out
    }

    private fun boostBokehHighlights(bmp: Bitmap, strength: Float) {
        val w = bmp.width
        val h = bmp.height
        val px = IntArray(w * h)
        bmp.getPixels(px, 0, w, 0, 0, w, h)
        val boost = 1f + 0.16f * strength
        for (i in px.indices) {
            val p = px[i]
            val r = (p ushr 16) and 0xFF
            val g = (p ushr 8) and 0xFF
            val b = p and 0xFF
            val lum = (r * 77 + g * 150 + b * 29) ushr 8
            if (lum > 185) {
                val nr = (r * boost).toInt().coerceAtMost(255)
                val ng = (g * boost).toInt().coerceAtMost(255)
                val nb = (b * boost).toInt().coerceAtMost(255)
                px[i] = (0xFF shl 24) or (nr shl 16) or (ng shl 8) or nb
            }
        }
        bmp.setPixels(px, 0, w, 0, 0, w, h)
    }

    private fun smoothstep(edge0: Float, edge1: Float, x: Float): Float {
        val t = ((x - edge0) / (edge1 - edge0)).coerceIn(0f, 1f)
        return t * t * (3f - 2f * t)
    }

    private fun boxBlur(src: Bitmap, radius: Int): Bitmap {
        val w = src.width
        val h = src.height
        val pixels = IntArray(w * h)
        src.getPixels(pixels, 0, w, 0, 0, w, h)
        val tmp = IntArray(w * h)
        val out = IntArray(w * h)
        val div = radius * 2 + 1

        for (y in 0 until h) {
            var rSum = 0; var gSum = 0; var bSum = 0
            val row = y * w
            for (i in -radius..radius) {
                val p = pixels[row + i.coerceIn(0, w - 1)]
                rSum += (p ushr 16) and 0xFF
                gSum += (p ushr 8) and 0xFF
                bSum += p and 0xFF
            }
            for (x in 0 until w) {
                tmp[row + x] = (0xFF shl 24) or ((rSum / div) shl 16) or ((gSum / div) shl 8) or (bSum / div)
                val pOut = pixels[row + (x - radius).coerceIn(0, w - 1)]
                val pIn = pixels[row + (x + radius + 1).coerceIn(0, w - 1)]
                rSum += ((pIn ushr 16) and 0xFF) - ((pOut ushr 16) and 0xFF)
                gSum += ((pIn ushr 8) and 0xFF) - ((pOut ushr 8) and 0xFF)
                bSum += (pIn and 0xFF) - (pOut and 0xFF)
            }
        }

        for (x in 0 until w) {
            var rSum = 0; var gSum = 0; var bSum = 0
            for (i in -radius..radius) {
                val p = tmp[i.coerceIn(0, h - 1) * w + x]
                rSum += (p ushr 16) and 0xFF
                gSum += (p ushr 8) and 0xFF
                bSum += p and 0xFF
            }
            for (y in 0 until h) {
                out[y * w + x] = (0xFF shl 24) or ((rSum / div) shl 16) or ((gSum / div) shl 8) or (bSum / div)
                val pOut = tmp[(y - radius).coerceIn(0, h - 1) * w + x]
                val pIn = tmp[(y + radius + 1).coerceIn(0, h - 1) * w + x]
                rSum += ((pIn ushr 16) and 0xFF) - ((pOut ushr 16) and 0xFF)
                gSum += ((pIn ushr 8) and 0xFF) - ((pOut ushr 8) and 0xFF)
                bSum += (pIn and 0xFF) - (pOut and 0xFF)
            }
        }

        val res = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        res.setPixels(out, 0, w, 0, 0, w, h)
        return res
    }
}
