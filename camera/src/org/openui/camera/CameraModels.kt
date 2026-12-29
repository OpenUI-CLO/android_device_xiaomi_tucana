// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.hardware.camera2.CaptureRequest
import android.util.Size

enum class CameraMode {
    PRO,
    NIGHT,
    PORTRAIT,
    PHOTO,
    MP108,
    VIDEO,
    SLOWMO,
    MACRO,
}

enum class FlashMode {
    OFF,
    AUTO,
    ON,
    SOFT_ON,
    TORCH,
    SOFT_TORCH,
    DUAL_TORCH,
}

enum class SlowMoSpeed(val captureFps: Int, val label: String, val playbackFps: Int = 30, val is720p: Boolean = false) {
    SLOW_2X(60, "FHD 2×", 30, false),
    SLOW_4X(60, "HD 4×", 15, true),
}

enum class AspectRatio(val label: String, val ratioW: Float, val ratioH: Float) {
    RATIO_4_3("4:3", 3f, 4f),
    RATIO_16_9("16:9", 9f, 16f),
    RATIO_1_1("1:1", 1f, 1f),
    RATIO_FULL("FULL", 9f, 19.5f),
}

enum class StudioLightMode(val labelEn: String, val labelEs: String, val miuiId: Int) {
    NATURAL("Natural", "Natural", 0),
    STUDIO("Studio", "Estudio", 1),
    CONTOUR("Contour", "Contorno", 2),
    STAGE("Stage", "Escenario", 3),
}

enum class ProParam {
    ISO,
    SHUTTER,
    WB,
    FOCUS,
}

data class LensInfo(
    val cameraId: String,
    val label: String,
    val baseZoom: Float,
    val isFront: Boolean,
    val defaultPhotoSize: Size,
    val hiResPhotoSize: Size? = null,
    val supportsRaw: Boolean = false,
    val supports4kVideo: Boolean = true,
)

data class ProSettings(
    val iso: Int? = null,
    val exposureNs: Long? = null,
    val awbMode: Int = CaptureRequest.CONTROL_AWB_MODE_AUTO,
    val focusDistance: Float? = null,
    val saveRaw: Boolean = false,
)

object TucanaLenses {
    val REAR_UW = LensInfo("3", "0.6×", 0.6f, false, Size(5184, 3880), null, supportsRaw = true, supports4kVideo = true)
    val REAR_MAIN = LensInfo("0", "1×", 1.0f, false, Size(6016, 4512), Size(12032, 9024), supportsRaw = true, supports4kVideo = true)
    val REAR_TELE2X = LensInfo("2", "2×", 2.0f, false, Size(4032, 3024), null, supportsRaw = false, supports4kVideo = true)
    val REAR_TELE5X = LensInfo("5", "5×", 5.0f, false, Size(3264, 2448), null, supportsRaw = false, supports4kVideo = true)
    val REAR_MACRO = LensInfo("4", "Macro", 1.0f, false, Size(1600, 1200), null, supportsRaw = true, supports4kVideo = false)
    val REAR_SAT = LensInfo("6", "1×", 1.0f, false, Size(6016, 4512), null, supportsRaw = false, supports4kVideo = false)
    val REAR_BOKEH = LensInfo("7", "2×", 2.0f, false, Size(4032, 3024), null, supportsRaw = false, supports4kVideo = false)
    val FRONT = LensInfo("1", "1×", 1.0f, true, Size(3280, 2464), Size(6560, 4920), supportsRaw = true, supports4kVideo = false)

    val MAIN_ZOOM_LENSES = listOf(REAR_UW, REAR_MAIN, REAR_TELE2X, REAR_TELE5X)
}
