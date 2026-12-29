// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.content.Context
import android.graphics.Bitmap
import android.util.Log
import org.tensorflow.lite.Interpreter
import java.io.FileInputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.MappedByteBuffer
import java.nio.channels.FileChannel

/**
 * On-device GCam-style neural portrait segmentation powered by
 * the DeepLab v3 model of TensorFlow Lite (MobileNetV2, Apache 2.0) on AOSP TFLite.
 */
object NeuralSegmenter {

    private const val TAG = "OpenUINeuralSeg"
    private const val MODEL_ASSET = "selfie_segmenter.tflite"
    private const val PERSON_CLASS_IDX = 15

    data class SegmentationResult(
        val mask: FloatArray,
        val width: Int,
        val height: Int,
        val personCoverage: Float,
    )

    @Volatile
    private var interpreter: Interpreter? = null
    private var inW = 256
    private var inH = 256
    private var outW = 256
    private var outH = 256
    private var outChannels = 1
    private val lock = Any()

    private fun ensureInterpreter(context: Context): Interpreter? {
        interpreter?.let { return it }
        synchronized(lock) {
            interpreter?.let { return it }
            return try {
                val modelBuf = loadModelFile(context, MODEL_ASSET)
                val opts = Interpreter.Options().apply {
                    setNumThreads(4)
                }
                val interp = Interpreter(modelBuf, opts)
                val inShape = interp.getInputTensor(0).shape() // [1, H, W, 3]
                val outShape = interp.getOutputTensor(0).shape() // [1, H, W, C]
                if (inShape.size >= 4) {
                    inH = inShape[1]
                    inW = inShape[2]
                }
                if (outShape.size >= 4) {
                    outH = outShape[1]
                    outW = outShape[2]
                    outChannels = outShape[3]
                }
                Log.i(TAG, "Loaded $MODEL_ASSET: input=${inW}x${inH}, output=${outW}x${outH}x${outChannels}")
                interpreter = interp
                interp
            } catch (e: Throwable) {
                Log.e(TAG, "Failed to initialize TFLite segmenter", e)
                null
            }
        }
    }

    private fun loadModelFile(context: Context, assetName: String): MappedByteBuffer {
        val afd = context.assets.openFd(assetName)
        FileInputStream(afd.fileDescriptor).use { fis ->
            return fis.channel.map(FileChannel.MapMode.READ_ONLY, afd.startOffset, afd.length)
        }
    }

    fun segment(context: Context, src: Bitmap): SegmentationResult? {
        val interp = ensureInterpreter(context) ?: return null
        val t0 = System.currentTimeMillis()
        val scaled = Bitmap.createScaledBitmap(src, inW, inH, true)
        val pixels = IntArray(inW * inH)
        scaled.getPixels(pixels, 0, inW, 0, 0, inW, inH)
        scaled.recycle()

        val inputBuf = ByteBuffer.allocateDirect(4 * inW * inH * 3).order(ByteOrder.nativeOrder())
        if (outChannels > 2) {
            // MobileNetV2 DeepLabV3 expects [-1.0, 1.0] RGB normalization (mean=127.5, std=127.5)
            for (p in pixels) {
                inputBuf.putFloat((((p ushr 16) and 0xFF) - 127.5f) / 127.5f)
                inputBuf.putFloat((((p ushr 8) and 0xFF) - 127.5f) / 127.5f)
                inputBuf.putFloat(((p and 0xFF) - 127.5f) / 127.5f)
            }
        } else {
            for (p in pixels) {
                inputBuf.putFloat(((p ushr 16) and 0xFF) / 255.0f)
                inputBuf.putFloat(((p ushr 8) and 0xFF) / 255.0f)
                inputBuf.putFloat((p and 0xFF) / 255.0f)
            }
        }
        inputBuf.rewind()

        val outputBuf = ByteBuffer.allocateDirect(4 * outW * outH * outChannels).order(ByteOrder.nativeOrder())
        synchronized(lock) {
            try {
                interp.run(inputBuf, outputBuf)
            } catch (e: Throwable) {
                Log.e(TAG, "TFLite inference failed", e)
                return null
            }
        }
        outputBuf.rewind()

        val mask: FloatArray
        val coverage: Float
        if (outChannels == 1) {
            mask = FloatArray(outW * outH)
            var fgCount = 0
            for (i in mask.indices) {
                val prob = outputBuf.float.coerceIn(0f, 1f)
                mask[i] = prob
                if (prob > 0.5f) fgCount++
            }
            coverage = fgCount.toFloat() / mask.size.toFloat()
            Log.i(TAG, "Segmented ${outW}x${outH} in ${System.currentTimeMillis() - t0} ms (personCoverage=${String.format("%.1f", coverage * 100f)}%)")
        } else if (outChannels == 2) {
            // 2-channel [bg, fg] softmax/logits
            mask = FloatArray(outW * outH)
            var fgCount = 0
            for (i in mask.indices) {
                val bg = outputBuf.float
                val fg = outputBuf.float
                val prob = if (fg in 0f..1f && bg in 0f..1f && kotlin.math.abs((bg + fg) - 1f) < 0.05f) {
                    fg
                } else {
                    val ef = kotlin.math.exp(fg.toDouble())
                    val eb = kotlin.math.exp(bg.toDouble())
                    (ef / (ef + eb)).toFloat()
                }
                mask[i] = prob.coerceIn(0f, 1f)
                if (prob > 0.5f) fgCount++
            }
            coverage = fgCount.toFloat() / mask.size.toFloat()
            Log.i(TAG, "Segmented ${outW}x${outH} in ${System.currentTimeMillis() - t0} ms (personCoverage=${String.format("%.1f", coverage * 100f)}%)")
        } else {
            // Multi-class segmentation (e.g. 21 PASCAL VOC classes: 0=background, 15=person)
            val total = outW * outH
            val personMask = FloatArray(total)
            val objectMask = FloatArray(total)
            val rowLogits = FloatArray(outChannels)
            var personCount = 0
            var objectCount = 0
            for (i in 0 until total) {
                var maxLogit = Float.NEGATIVE_INFINITY
                var minLogit = Float.POSITIVE_INFINITY
                var sumRaw = 0f
                for (c in 0 until outChannels) {
                    val v = outputBuf.float
                    rowLogits[c] = v
                    if (v > maxLogit) maxLogit = v
                    if (v < minLogit) minLogit = v
                    sumRaw += v
                }
                val isProb = minLogit >= -0.001f && maxLogit <= 1.001f && kotlin.math.abs(sumRaw - 1.0f) < 0.05f
                val pBg: Float
                val pPersonRaw: Float
                if (isProb) {
                    pBg = rowLogits[0]
                    pPersonRaw = if (PERSON_CLASS_IDX < outChannels) rowLogits[PERSON_CLASS_IDX] else (1.0f - pBg)
                } else {
                    var sumExp = 0.0
                    for (c in 0 until outChannels) {
                        sumExp += kotlin.math.exp((rowLogits[c] - maxLogit).toDouble())
                    }
                    pBg = (kotlin.math.exp((rowLogits[0] - maxLogit).toDouble()) / sumExp).toFloat()
                    pPersonRaw = if (PERSON_CLASS_IDX < outChannels) {
                        (kotlin.math.exp((rowLogits[PERSON_CLASS_IDX] - maxLogit).toDouble()) / sumExp).toFloat()
                    } else {
                        1.0f - pBg
                    }
                }
                val pPer = pPersonRaw.coerceIn(0f, 1f)
                val pObj = (1.0f - pBg).coerceIn(0f, 1f)
                personMask[i] = pPer
                objectMask[i] = pObj
                if (pPer > 0.45f) personCount++
                if (pObj > 0.50f) objectCount++
            }
            val personCov = personCount.toFloat() / total.toFloat()
            val objectCov = objectCount.toFloat() / total.toFloat()
            val mode: String
            if (personCov >= 0.025f) {
                mask = personMask
                coverage = personCov
                mode = "person"
            } else if (objectCov in 0.025f..0.92f) {
                mask = objectMask
                coverage = objectCov
                mode = "object"
            } else {
                mask = personMask
                coverage = personCov
                mode = "none"
            }
            Log.i(
                TAG,
                "Segmented ${outW}x${outH} in ${System.currentTimeMillis() - t0} ms " +
                    "(mode=$mode, personCov=${String.format("%.1f", personCov * 100f)}%, " +
                    "objectCov=${String.format("%.1f", objectCov * 100f)}%)"
            )
        }
        return SegmentationResult(mask, outW, outH, coverage)
    }
}
