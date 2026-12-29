// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.annotation.SuppressLint
import android.content.ContentValues
import android.content.Context
import android.graphics.*
import android.hardware.camera2.*
import android.hardware.camera2.params.MeteringRectangle
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.media.Image
import android.media.ImageReader
import android.media.MediaRecorder
import android.net.Uri
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.os.SystemProperties
import android.provider.MediaStore
import android.util.Log
import android.util.Range
import android.util.Size
import android.view.Surface
import androidx.exifinterface.media.ExifInterface
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

class CameraEngine(
    private val context: Context,
    private val prefs: CameraPrefs,
    private val listener: Listener,
) {
    interface Listener {
        fun onPreviewReady(previewSize: Size, sensorOrientation: Int, isFront: Boolean)
        fun onFirstFrameReady()
        fun onFocusLocked(locked: Boolean)
        fun onPhotoSaved(uri: Uri, label: String)
        fun onVideoStateChanged(recording: Boolean, savedUri: Uri?)
        fun onError(message: String)
    }

    companion object {
        private const val TAG = "OpenUICameraEngine"
        private const val RELATIVE_PATH = "DCIM/OpenUI"
        private const val NIGHT_BURST_FRAMES = 3
        private const val MAX_UNSAVED_SHOTS = 4
        private const val CLOSE_WAIT_MS = 6000L
        private const val OPMODE_SAT = 0x8001
        private const val OPMODE_DUAL_BOKEH = 0x8002
        private const val OPMODE_QCFA = 0x800B
        private const val OPMODE_HFR_120 = 0x8078

        // Copied from the captured JPEG to a processed photo
        private val EXIF_TAGS = arrayOf(
            ExifInterface.TAG_MAKE,
            ExifInterface.TAG_MODEL,
            ExifInterface.TAG_DATETIME,
            ExifInterface.TAG_DATETIME_ORIGINAL,
            ExifInterface.TAG_DATETIME_DIGITIZED,
            ExifInterface.TAG_SUBSEC_TIME,
            ExifInterface.TAG_SUBSEC_TIME_ORIGINAL,
            ExifInterface.TAG_SUBSEC_TIME_DIGITIZED,
            ExifInterface.TAG_OFFSET_TIME,
            ExifInterface.TAG_OFFSET_TIME_ORIGINAL,
            ExifInterface.TAG_OFFSET_TIME_DIGITIZED,
            ExifInterface.TAG_EXPOSURE_TIME,
            ExifInterface.TAG_EXPOSURE_PROGRAM,
            ExifInterface.TAG_EXPOSURE_MODE,
            ExifInterface.TAG_EXPOSURE_BIAS_VALUE,
            ExifInterface.TAG_PHOTOGRAPHIC_SENSITIVITY,
            ExifInterface.TAG_F_NUMBER,
            ExifInterface.TAG_APERTURE_VALUE,
            ExifInterface.TAG_MAX_APERTURE_VALUE,
            ExifInterface.TAG_SHUTTER_SPEED_VALUE,
            ExifInterface.TAG_BRIGHTNESS_VALUE,
            ExifInterface.TAG_METERING_MODE,
            ExifInterface.TAG_LIGHT_SOURCE,
            ExifInterface.TAG_WHITE_BALANCE,
            ExifInterface.TAG_FLASH,
            ExifInterface.TAG_FOCAL_LENGTH,
            ExifInterface.TAG_FOCAL_LENGTH_IN_35MM_FILM,
            ExifInterface.TAG_DIGITAL_ZOOM_RATIO,
            ExifInterface.TAG_SCENE_CAPTURE_TYPE,
            ExifInterface.TAG_SENSING_METHOD,
        )

        // Stock Xiaomi CamX vendor tags
        private val KEY_SOFTLIGHT_ENABLED = CaptureRequest.Key("xiaomi.softlightMode.enabled", Byte::class.java)
        private val KEY_DUAL_BOKEH = CaptureRequest.Key("xiaomi.bokeh.enabled", Boolean::class.java)
        private val KEY_SINGLE_BOKEH = CaptureRequest.Key("xiaomi.bokehrear.enabled", Boolean::class.java)
        private val KEY_BOKEH_FNUMBER = CaptureRequest.Key("xiaomi.bokeh.fNumberApplied", String::class.java)
        private val KEY_PORTRAIT_LIGHTING = CaptureRequest.Key("xiaomi.portrait.lighting", Int::class.java)
        private val KEY_SMOOTH_TRANSITION = CaptureRequest.Key("xiaomi.smoothTransition.enabled", Byte::class.java)
        private val KEY_HFR_PREVIEW = CaptureRequest.Key("xiaomi.hfrPreview.isHFRPreview", Byte::class.java)
        private val KEY_BEAUTY_SMOOTH = CaptureRequest.Key("xiaomi.beauty.skinSmoothRatio", Int::class.java)
    }

    /** A photo from the shutter to the file, with the settings it was taken with. */
    private class Shot(
        val mode: CameraMode,
        val lens: LensInfo,
        val aspectRatio: AspectRatio,
        val beautyLevel: Int,
        val softwarePortrait: Boolean,
        val apertureF: Float,
        val lightMode: StudioLightMode,
        val focusX: Float,
        val focusY: Float,
        val faces: List<PortraitProcessor.FaceHint>,
        var framesLeft: Int,
    ) {
        var jpegOrientation = 0
        var rawPending = false
        var rawImage: Image? = null
        var result: TotalCaptureResult? = null
        val timestamps = mutableListOf<Long>()
        val frames = mutableListOf<ByteArray>()
    }

    private val cameraManager = context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
    private val bgThread = HandlerThread("OpenUICameraBg").apply { start() }
    private val bgHandler = Handler(bgThread.looper)
    private val mainHandler = Handler(android.os.Looper.getMainLooper())
    private val sessionExecutor = Executors.newSingleThreadExecutor()
    private val ioExecutor = Executors.newSingleThreadExecutor()
    private val openGeneration = AtomicInteger(0)
    private val videoSnapshotInFlight = AtomicBoolean(false)
    private val shotsBeingSaved = AtomicInteger(0)

    private var cameraDevice: CameraDevice? = null
    private var captureSession: CameraCaptureSession? = null
    private var previewRequestBuilder: CaptureRequest.Builder? = null
    private var characteristics: CameraCharacteristics? = null

    private var jpegReader: ImageReader? = null
    private var videoSnapReader: ImageReader? = null
    private var activeRecorderSurface: Surface? = null
    private var rawReader: ImageReader? = null
    private var mediaRecorder: MediaRecorder? = null
    private var videoPfd: ParcelFileDescriptor? = null
    private var pendingVideoUri: Uri? = null

    private var surfaceTexture: SurfaceTexture? = null
    private var previewSurface: Surface? = null
    private var currentLens: LensInfo = TucanaLenses.REAR_MAIN
    private var currentMode: CameraMode = CameraMode.PHOTO
    private var flashMode: FlashMode = FlashMode.OFF
    private var flashStrengthPercent: Int = 60
    private var slowMoSpeed: SlowMoSpeed = SlowMoSpeed.SLOW_2X
    private var aspectRatio: AspectRatio = AspectRatio.RATIO_4_3
    private var studioLightMode: StudioLightMode = StudioLightMode.NATURAL
    private var beautyLevel: Int = 0
    private var hardwareBokehActive: Boolean = false
    private var proSettings: ProSettings = ProSettings()
    private var frontHiRes: Boolean = false
    private var portraitApertureF: Float = 2.0f
    private var lastFocusX: Float = 0.5f
    private var lastFocusY: Float = 0.42f
    private var zoomRatio: Float = 1.0f
    @Volatile
    private var isRecording: Boolean = false
    private var notifiedFirstFrame: Boolean = false

    // Tap-to-focus lock state
    private var afLockActive: Boolean = false
    private var afLockNotified: Boolean = false
    private var afRegion: MeteringRectangle? = null

    private val pendingShots = mutableListOf<Shot>() // only used on bgHandler
    @Volatile
    private var lastDetectedFaces: List<PortraitProcessor.FaceHint> = emptyList()

    private val softLedOffRunnable = Runnable {
        if (flashMode == FlashMode.SOFT_ON) {
            setSoftLedLevel(0)
        }
    }

    private val unlockAfRunnable = Runnable {
        afLockActive = false
        afLockNotified = false
        afRegion = null
        updateRepeatingPreview()
    }

    fun getAvailableMainZoomLenses(): List<LensInfo> {
        val ids = try {
            cameraManager.cameraIdList.toSet()
        } catch (_: Exception) {
            emptySet()
        }
        Log.i(TAG, "Enumerated camera IDs: $ids")
        val found = TucanaLenses.MAIN_ZOOM_LENSES.filter { it.cameraId in ids }
        return if (found.isNotEmpty()) found else listOf(TucanaLenses.REAR_MAIN)
    }

    fun hasMacroLens(): Boolean {
        return try {
            TucanaLenses.REAR_MACRO.cameraId in cameraManager.cameraIdList
        } catch (_: Exception) {
            false
        }
    }

    fun getIsoRange(): Range<Int> {
        return characteristics?.get(CameraCharacteristics.SENSOR_INFO_SENSITIVITY_RANGE)
            ?: Range(100, 3200)
    }

    fun getExposureRangeNs(): Range<Long> {
        return characteristics?.get(CameraCharacteristics.SENSOR_INFO_EXPOSURE_TIME_RANGE)
            ?: Range(100_000L, 4_000_000_000L)
    }

    fun getMinFocusDistance(): Float {
        return characteristics?.get(CameraCharacteristics.LENS_INFO_MINIMUM_FOCUS_DISTANCE) ?: 10f
    }

    fun getMaxDigitalZoom(): Float {
        if (currentLens.cameraId == TucanaLenses.REAR_SAT.cameraId) return 50f
        return (characteristics?.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 4f)
            .coerceAtMost(10f)
    }

    fun setFlashMode(mode: FlashMode) {
        flashMode = mode
        applyHardwareTorches()
        updateRepeatingPreview()
    }

    fun setFlashStrength(percent: Int) {
        flashStrengthPercent = percent.coerceIn(10, 100)
        applyHardwareTorches()
    }

    fun setSlowMoSpeed(speed: SlowMoSpeed) {
        slowMoSpeed = speed
    }

    private fun computeSafeNormalLed(isDual: Boolean): Int {
        val t = Math.pow(flashStrengthPercent.coerceIn(10, 100) / 100.0, 1.6)
        val minVal = if (isDual) 18.0 else 20.0
        val maxVal = if (isDual) 160.0 else 200.0 // Safe continuous thermal cap (max hw 500 mA)
        return (minVal + (maxVal - minVal) * t).toInt().coerceIn(18, 200)
    }

    private fun computeSafeSoftLed(isDual: Boolean): Int {
        val t = Math.pow(flashStrengthPercent.coerceIn(10, 100) / 100.0, 1.6)
        val minVal = 12.0
        val maxVal = if (isDual) 84.0 else 96.0 // Safe continuous thermal cap (max hw 127)
        return (minVal + (maxVal - minVal) * t).toInt().coerceIn(12, 96)
    }

    private fun applyHardwareTorches() {
        val allowRear = !currentLens.isFront
        val isDual = flashMode == FlashMode.DUAL_TORCH
        val normalOn = allowRear && (flashMode == FlashMode.TORCH || isDual)
        val softOn = allowRear && (flashMode == FlashMode.SOFT_TORCH || isDual)
        val normalVal = if (normalOn) computeSafeNormalLed(isDual) else 0
        val softVal = if (softOn) computeSafeSoftLed(isDual) else 0
        try {
            SystemProperties.set("sys.openui.flash_soft", softVal.toString())
            if (normalOn) {
                // Writing flash_normal_val pulses switch_2 (0 -> write torch -> 1) in init.target.rc
                // so the PMIC regulator latches the new current immediately on every slider move.
                SystemProperties.set("sys.openui.flash_normal_val", normalVal.toString())
            } else {
                SystemProperties.set("sys.openui.flash_normal_on", "0")
            }
        } catch (e: Exception) {
            Log.w(TAG, "Torch property update failed: ${e.message}")
        }
        writeLedSysfs("/sys/class/leds/softlight_torch_0/brightness", softVal)
        writeLedSysfs("/sys/class/leds/softlight_torch_1/brightness", softVal)
        if (normalOn) {
            writeLedSysfs("/sys/class/leds/led:switch_2/brightness", 0)
            writeLedSysfs("/sys/class/leds/led:torch_0/brightness", normalVal)
            writeLedSysfs("/sys/class/leds/led:torch_1/brightness", normalVal)
            writeLedSysfs("/sys/class/leds/led:switch_2/brightness", 1)
        } else {
            writeLedSysfs("/sys/class/leds/led:switch_2/brightness", 0)
            writeLedSysfs("/sys/class/leds/led:torch_0/brightness", 0)
            writeLedSysfs("/sys/class/leds/led:torch_1/brightness", 0)
        }
    }

    private fun turnOffAllTorches() {
        try {
            SystemProperties.set("sys.openui.flash_soft", "0")
            SystemProperties.set("sys.openui.flash_normal_on", "0")
        } catch (_: Exception) {}
        writeLedSysfs("/sys/class/leds/softlight_torch_0/brightness", 0)
        writeLedSysfs("/sys/class/leds/softlight_torch_1/brightness", 0)
        writeLedSysfs("/sys/class/leds/led:switch_2/brightness", 0)
        writeLedSysfs("/sys/class/leds/led:torch_0/brightness", 0)
        writeLedSysfs("/sys/class/leds/led:torch_1/brightness", 0)
    }

    private fun setSoftLedLevel(val0to127: Int) {
        val v = val0to127.coerceIn(0, 127)
        try {
            SystemProperties.set("sys.openui.flash_soft", v.toString())
        } catch (_: Exception) {}
        writeLedSysfs("/sys/class/leds/softlight_torch_0/brightness", v)
        writeLedSysfs("/sys/class/leds/softlight_torch_1/brightness", v)
    }

    private fun writeLedSysfs(path: String, value: Int) {
        try {
            File(path).writeText(value.toString())
        } catch (_: Exception) {
            // Expected in Enforcing when init.target.rc owns sysfs
        }
    }

    fun setAspectRatio(ratio: AspectRatio) {
        aspectRatio = ratio
    }

    fun setPortraitAperture(fValue: Float) {
        portraitApertureF = fValue.coerceIn(1.4f, 8.0f)
        if (hardwareBokehActive) updateRepeatingPreview()
    }

    fun setStudioLightMode(mode: StudioLightMode) {
        studioLightMode = mode
        if (hardwareBokehActive) updateRepeatingPreview()
    }

    fun setBeautyLevel(level: Int) {
        beautyLevel = level.coerceIn(0, 3)
        if (currentLens.isFront) updateRepeatingPreview()
    }

    fun setProSettings(settings: ProSettings) {
        val rawChanged = proSettings.saveRaw != settings.saveRaw
        proSettings = settings
        if (rawChanged && currentMode == CameraMode.PRO) {
            reopenCurrent()
        } else {
            updateRepeatingPreview()
        }
    }

    fun setFrontHiRes(hiRes: Boolean) {
        frontHiRes = hiRes
        if (currentLens.isFront) reopenCurrent()
    }

    fun setZoomRatio(ratio: Float) {
        val minZ = if (currentLens.cameraId == TucanaLenses.REAR_SAT.cameraId) 0.6f else 1.0f
        zoomRatio = ratio.coerceIn(minZ, getMaxDigitalZoom())
        updateRepeatingPreview()
    }

    @SuppressLint("MissingPermission")
    fun open(texture: SurfaceTexture, lens: LensInfo, mode: CameraMode, initialDigitalZoom: Float = 1.0f) {
        val gen = openGeneration.incrementAndGet()
        surfaceTexture = texture
        currentLens = lens
        currentMode = mode
        val minZ = if (lens.cameraId == TucanaLenses.REAR_SAT.cameraId) 0.6f else 1.0f
        val maxZ = if (lens.cameraId == TucanaLenses.REAR_SAT.cameraId) 50.0f else 10.0f
        zoomRatio = initialDigitalZoom.coerceIn(minZ, maxZ)
        notifiedFirstFrame = false
        hardwareBokehActive = false
        afLockActive = false
        afRegion = null
        applyHardwareTorches()

        afterPendingShots {
            if (gen != openGeneration.get()) return@afterPendingShots
            closeInternal(keepSoftLed = true)
            if (gen != openGeneration.get()) return@afterPendingShots
            try {
                val chars = cameraManager.getCameraCharacteristics(lens.cameraId)
                characteristics = chars
                cameraManager.openCamera(lens.cameraId, object : CameraDevice.StateCallback() {
                    override fun onOpened(camera: CameraDevice) {
                        if (gen != openGeneration.get()) {
                            try { camera.close() } catch (_: Exception) {}
                            return
                        }
                        cameraDevice = camera
                        createSessionInternal(gen)
                    }

                    override fun onDisconnected(camera: CameraDevice) {
                        try { camera.close() } catch (_: Exception) {}
                        if (cameraDevice == camera) {
                            cameraDevice = null
                            dropPendingShots()
                            endRecording()
                        }
                    }

                    override fun onError(camera: CameraDevice, error: Int) {
                        Log.e(TAG, "Camera ${lens.cameraId} error=$error (gen=$gen)")
                        try { camera.close() } catch (_: Exception) {}
                        if (cameraDevice == camera) {
                            cameraDevice = null
                            dropPendingShots()
                            endRecording()
                        }
                        if (gen == openGeneration.get()) {
                            listener.onError("Camera error $error")
                        }
                    }
                }, bgHandler)
            } catch (e: Exception) {
                Log.e(TAG, "openCamera(${lens.cameraId}) failed", e)
                if (gen == openGeneration.get()) {
                    listener.onError(e.message ?: "openCamera failed")
                }
            }
        }
    }

    private fun reopenCurrent() {
        val tex = surfaceTexture ?: return
        open(tex, currentLens, currentMode, zoomRatio)
    }

    fun close() = close {}

    private fun close(next: () -> Unit) {
        val gen = openGeneration.incrementAndGet()
        turnOffAllTorches()
        bgHandler.removeCallbacks(unlockAfRunnable)
        bgHandler.removeCallbacks(softLedOffRunnable)
        afterPendingShots {
            // A later open() or close() has taken over
            if (gen == openGeneration.get()) closeInternal(keepSoftLed = false)
            next()
        }
    }

    fun shutdown() {
        close {
            bgThread.quitSafely()
            sessionExecutor.shutdown()
            ioExecutor.shutdown()
        }
    }

    /** Runs [action] on bgHandler when the photos already taken have arrived, or after CLOSE_WAIT_MS. */
    private fun afterPendingShots(action: () -> Unit) {
        val deadline = SystemClock.uptimeMillis() + CLOSE_WAIT_MS
        bgHandler.post(object : Runnable {
            private var stopped = false

            override fun run() {
                if (pendingShots.isNotEmpty() && SystemClock.uptimeMillis() < deadline) {
                    if (!stopped) {
                        stopped = true
                        try { captureSession?.stopRepeating() } catch (_: Exception) {}
                    }
                    bgHandler.postDelayed(this, 50)
                    return
                }
                action()
            }
        })
    }

    private fun closeInternal(keepSoftLed: Boolean) {
        if (!keepSoftLed) turnOffAllTorches()
        endRecording()
        try { captureSession?.close() } catch (_: Exception) {}
        captureSession = null
        try { cameraDevice?.close() } catch (_: Exception) {}
        cameraDevice = null
        dropPendingShots()
        jpegReader?.close()
        jpegReader = null
        videoSnapReader?.close()
        videoSnapReader = null
        activeRecorderSurface = null
        videoSnapshotInFlight.set(false)
        rawReader?.close()
        rawReader = null
        previewSurface?.release()
        previewSurface = null
    }

    private fun choosePreviewSize(chars: CameraCharacteristics, targetRatio: Float): Size {
        val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
        val sizes = map?.getOutputSizes(SurfaceTexture::class.java) ?: arrayOf(Size(1920, 1440))
        val maxW = if (currentMode == CameraMode.SLOWMO) 1280 else 1920
        val maxH = if (currentMode == CameraMode.SLOWMO) 720 else 1440
        return sizes
            .filter { it.width <= maxW && it.height <= maxH }
            .minByOrNull { s ->
                val ratio = s.width.toFloat() / s.height.toFloat()
                kotlin.math.abs(ratio - targetRatio) * 100f - (s.width * s.height) / 1e7f
            } ?: Size(1440, 1080)
    }

    private fun chooseJpegSize(chars: CameraCharacteristics): Size {
        if (currentMode == CameraMode.MP108 && currentLens.hiResPhotoSize != null) {
            return currentLens.hiResPhotoSize!!
        }
        if (currentLens.isFront && frontHiRes && currentLens.hiResPhotoSize != null) {
            return currentLens.hiResPhotoSize!!
        }
        if (currentMode == CameraMode.NIGHT && currentLens.cameraId == TucanaLenses.REAR_MAIN.cameraId) {
            return Size(4032, 3024)
        }
        val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
        val regular = map?.getOutputSizes(ImageFormat.JPEG)?.toList() ?: emptyList()
        val hiRes = map?.getHighResolutionOutputSizes(ImageFormat.JPEG)?.toList() ?: emptyList()
        val allSupported = regular + hiRes
        if (allSupported.any { it.width == currentLens.defaultPhotoSize.width && it.height == currentLens.defaultPhotoSize.height }) {
            return currentLens.defaultPhotoSize
        }
        return allSupported.maxByOrNull { it.width * it.height } ?: currentLens.defaultPhotoSize
    }

    private fun isVideo60Fps(): Boolean {
        return (currentMode == CameraMode.VIDEO && prefs.videoQuality == 1 && !currentLens.isFront) ||
            currentMode == CameraMode.SLOWMO
    }

    private fun createSessionInternal(gen: Int = openGeneration.get()) {
        if (gen != openGeneration.get()) return
        val camera = cameraDevice ?: return
        val chars = characteristics ?: return
        val tex = surfaceTexture ?: return

        val targetRatio = if (currentMode == CameraMode.VIDEO || currentMode == CameraMode.SLOWMO) {
            16f / 9f
        } else {
            4f / 3f
        }
        val previewSize = choosePreviewSize(chars, targetRatio)
        tex.setDefaultBufferSize(previewSize.width, previewSize.height)
        val pSurface = Surface(tex)
        previewSurface = pSurface

        val sensorOrientation = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
        listener.onPreviewReady(previewSize, sensorOrientation, currentLens.isFront)

        val outputs = mutableListOf<OutputConfiguration>()
        outputs.add(OutputConfiguration(pSurface))

        val wantRemosaic = (currentMode == CameraMode.MP108 && currentLens.hiResPhotoSize != null) ||
            (currentLens.isFront && frontHiRes && currentLens.hiResPhotoSize != null)
        val wantDualBokeh = currentMode == CameraMode.PORTRAIT && currentLens.cameraId == TucanaLenses.REAR_BOKEH.cameraId
        val wantSat = currentLens.cameraId == TucanaLenses.REAR_SAT.cameraId

        if (currentMode != CameraMode.VIDEO && currentMode != CameraMode.SLOWMO) {
            val jpegSize = chooseJpegSize(chars)
            Log.i(TAG, "Configuring JPEG reader ${jpegSize.width}x${jpegSize.height} (mode=$currentMode, lens=${currentLens.cameraId})")
            val maxImages = if (currentMode == CameraMode.NIGHT) NIGHT_BURST_FRAMES + 1 else 2
            val jr = ImageReader.newInstance(jpegSize.width, jpegSize.height, ImageFormat.JPEG, maxImages)
            jr.setOnImageAvailableListener({ reader ->
                val img = reader.acquireNextImage() ?: return@setOnImageAvailableListener
                val timestamp = img.timestamp
                val buf = img.planes[0].buffer
                val bytes = ByteArray(buf.remaining())
                buf.get(bytes)
                img.close()
                val waiting = pendingShots.filter { it.framesLeft > 0 }
                val shot = waiting.firstOrNull { timestamp in it.timestamps } ?: waiting.firstOrNull()
                if (shot == null) {
                    Log.w(TAG, "JPEG without a pending shot")
                    return@setOnImageAvailableListener
                }
                shot.frames.add(bytes)
                onShotFrameDone(shot, jpegSize)
            }, bgHandler)
            jpegReader = jr
            outputs.add(OutputConfiguration(jr.surface))

            if (currentMode == CameraMode.PRO && proSettings.saveRaw && currentLens.supportsRaw) {
                val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
                val rawSize = map?.getOutputSizes(ImageFormat.RAW_SENSOR)?.maxByOrNull { it.width * it.height }
                if (rawSize != null) {
                    val rr = ImageReader.newInstance(rawSize.width, rawSize.height, ImageFormat.RAW_SENSOR, 2)
                    rr.setOnImageAvailableListener({ reader ->
                        val img = reader.acquireNextImage() ?: return@setOnImageAvailableListener
                        val waiting = pendingShots.filter { it.rawPending && it.rawImage == null }
                        val shot = waiting.firstOrNull { img.timestamp in it.timestamps } ?: waiting.singleOrNull()
                        if (shot == null) {
                            Log.w(TAG, "RAW image that matches no shot")
                            img.close()
                            waiting.firstOrNull()?.let { onShotRawDone(it) }
                            return@setOnImageAvailableListener
                        }
                        shot.rawImage = img
                        trySaveRaw(shot)
                    }, bgHandler)
                    rawReader = rr
                    outputs.add(OutputConfiguration(rr.surface))
                }
            }
        }

        val customOpMode = when {
            wantRemosaic -> OPMODE_QCFA
            wantDualBokeh -> OPMODE_DUAL_BOKEH
            wantSat -> OPMODE_SAT
            else -> 0
        }

        val stateCallback = object : CameraCaptureSession.StateCallback() {
            override fun onConfigured(session: CameraCaptureSession) {
                if (gen != openGeneration.get() || cameraDevice != camera) {
                    try { session.close() } catch (_: Exception) {}
                    return
                }
                captureSession = session
                hardwareBokehActive = wantDualBokeh && customOpMode == OPMODE_DUAL_BOKEH
                Log.i(TAG, "Session configured (cam=${currentLens.cameraId}, mode=$currentMode, opMode=0x${customOpMode.toString(16)}, hwBokeh=$hardwareBokehActive)")
                startRepeatingPreview(camera, session, pSurface)
            }

            override fun onConfigureFailed(session: CameraCaptureSession) {
                if (gen != openGeneration.get() || cameraDevice != camera) return
                Log.e(TAG, "Session configure failed (mode=$currentMode, lens=${currentLens.cameraId}, opMode=0x${customOpMode.toString(16)})")
                if (wantDualBokeh) {
                    Log.w(TAG, "Cam 7 Dual Bokeh (0x8002) failed; falling back to physical 2x Tele (Cam 2)")
                    val tex = surfaceTexture
                    if (tex != null) {
                        open(tex, TucanaLenses.REAR_TELE2X, CameraMode.PORTRAIT, 1.0f)
                    }
                    return
                }
                if (customOpMode != 0) {
                    hardwareBokehActive = false
                    Log.w(TAG, "Falling back to SESSION_REGULAR for cam=${currentLens.cameraId}")
                    try {
                        val fallbackCfg = SessionConfiguration(
                            SessionConfiguration.SESSION_REGULAR,
                            outputs,
                            sessionExecutor,
                            object : CameraCaptureSession.StateCallback() {
                                override fun onConfigured(s: CameraCaptureSession) {
                                    captureSession = s
                                    startRepeatingPreview(camera, s, pSurface)
                                }
                                override fun onConfigureFailed(s: CameraCaptureSession) {
                                    listener.onError("Session configuration failed")
                                }
                            }
                        )
                        camera.createCaptureSession(fallbackCfg)
                    } catch (e: Exception) {
                        listener.onError("Session configuration failed")
                    }
                } else {
                    listener.onError("Session configuration failed")
                }
            }
        }

        try {
            if (customOpMode != 0) {
                Log.i(TAG, "Creating SessionConfiguration (cam=${currentLens.cameraId}, opMode=0x${customOpMode.toString(16)}) with sessionParameters")
                val config = SessionConfiguration(
                    customOpMode,
                    outputs,
                    sessionExecutor,
                    stateCallback
                )
                if (wantDualBokeh) {
                    val sp = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
                        try {
                            set(KEY_DUAL_BOKEH, true)
                            set(KEY_BOKEH_FNUMBER, String.format(Locale.US, "%.1f", portraitApertureF))
                            set(KEY_PORTRAIT_LIGHTING, studioLightMode.miuiId)
                        } catch (_: Exception) {}
                    }.build()
                    config.sessionParameters = sp
                }
                camera.createCaptureSession(config)
            } else {
                val config = SessionConfiguration(
                    SessionConfiguration.SESSION_REGULAR,
                    outputs,
                    sessionExecutor,
                    stateCallback
                )
                camera.createCaptureSession(config)
            }
        } catch (e: Exception) {
            Log.e(TAG, "createCaptureSession failed", e)
            listener.onError(e.message ?: "createCaptureSession failed")
        }
    }

    private fun startRepeatingPreview(
        camera: CameraDevice,
        session: CameraCaptureSession,
        pSurface: Surface,
        extraTarget: Surface? = null,
    ) {
        try {
            val template = if (currentMode == CameraMode.VIDEO || currentMode == CameraMode.SLOWMO) {
                CameraDevice.TEMPLATE_RECORD
            } else {
                CameraDevice.TEMPLATE_PREVIEW
            }
            val builder = camera.createCaptureRequest(template)
            builder.addTarget(pSurface)
            if (extraTarget != null) builder.addTarget(extraTarget)
            applyCommonControls(builder, isCapture = false)
            previewRequestBuilder = builder
            session.setRepeatingRequest(builder.build(), previewCallback, bgHandler)
        } catch (e: Exception) {
            Log.e(TAG, "setRepeatingRequest failed", e)
        }
    }

    private val previewCallback = object : CameraCaptureSession.CaptureCallback() {
        override fun onCaptureCompleted(
            session: CameraCaptureSession,
            request: CaptureRequest,
            result: TotalCaptureResult
        ) {
            if (!notifiedFirstFrame) {
                notifiedFirstFrame = true
                listener.onFirstFrameReady()
            }
            if (afLockActive && !afLockNotified) {
                val afState = result.get(CaptureResult.CONTROL_AF_STATE)
                if (afState == CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED ||
                    afState == CaptureResult.CONTROL_AF_STATE_PASSIVE_FOCUSED) {
                    afLockNotified = true
                    Log.i(TAG, "AF locked=true (state=$afState)")
                    listener.onFocusLocked(true)
                } else if (afState == CaptureResult.CONTROL_AF_STATE_NOT_FOCUSED_LOCKED) {
                    afLockNotified = true
                    Log.i(TAG, "AF locked=false (state=$afState)")
                    listener.onFocusLocked(false)
                }
            }
            // Track hardware-detected faces for Portrait subject segmentation
            if (currentMode == CameraMode.PORTRAIT) {
                val faces = result.get(CaptureResult.STATISTICS_FACES)
                val active = characteristics?.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
                if (faces != null && faces.isNotEmpty() && active != null && active.width() > 0 && active.height() > 0) {
                    val isFront = currentLens.isFront
                    val aw = active.width().toFloat()
                    val ah = active.height().toFloat()
                    lastDetectedFaces = faces.map { f ->
                        val b = f.bounds
                        val sx = b.centerX() / aw
                        val sy = b.centerY() / ah
                        val srx = (b.width() / 2f) / aw
                        val sry = (b.height() / 2f) / ah
                        // Sensor is rotated 90 deg (rear) or 270 deg (front) relative to portrait screen
                        val px = if (isFront) (1f - sy) else (1f - sy)
                        val py = if (isFront) (1f - sx) else sx
                        PortraitProcessor.FaceHint(
                            cx = px.coerceIn(0.05f, 0.95f),
                            cy = py.coerceIn(0.05f, 0.95f),
                            rx = sry.coerceIn(0.06f, 0.45f),
                            ry = srx.coerceIn(0.08f, 0.45f),
                        )
                    }
                } else if (faces != null && faces.isEmpty()) {
                    lastDetectedFaces = emptyList()
                }
            }
        }
    }

    private fun updateRepeatingPreview() {
        bgHandler.post {
            val session = captureSession ?: return@post
            val builder = previewRequestBuilder ?: return@post
            try {
                applyCommonControls(builder, isCapture = false)
                session.setRepeatingRequest(builder.build(), previewCallback, bgHandler)
            } catch (e: Exception) {
                Log.w(TAG, "updateRepeatingPreview failed: ${e.message}")
            }
        }
    }

    private fun applyCommonControls(builder: CaptureRequest.Builder, isCapture: Boolean) {
        val chars = characteristics ?: return

        // Target FPS for true 60 fps / regular preview
        when {
            isVideo60Fps() -> {
                builder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(60, 60))
            }
            currentMode == CameraMode.VIDEO -> {
                builder.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(30, 30))
            }
        }

        // Stabilization: OIS on Main & 5x Tele, EIS in Video (disabled on 60fps/SlowMo if needed)
        val oisModes = chars.get(CameraCharacteristics.LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION)
        if (oisModes != null && oisModes.contains(CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_ON)) {
            builder.set(
                CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE,
                if ((currentMode == CameraMode.VIDEO || currentMode == CameraMode.SLOWMO) && !prefs.videoStabilization) {
                    CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_OFF
                } else {
                    CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_ON
                }
            )
        }
        if (currentMode == CameraMode.VIDEO) {
            val eisModes = chars.get(CameraCharacteristics.CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES)
            if (eisModes != null && eisModes.contains(CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON)) {
                builder.set(
                    CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE,
                    if (prefs.videoStabilization && !isVideo60Fps()) {
                        CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON
                    } else {
                        CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_OFF
                    }
                )
            }
        }

        // Zoom / SAT optical lens switching via Xiaomi HybridZoomingSystem crop math
        val activeArray = chars.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
        if (activeArray != null) {
            if (currentLens.cameraId == TucanaLenses.REAR_SAT.cameraId) {
                val cx = activeArray.width() / 2
                val cy = activeArray.height() / 2
                val halfW = (activeArray.width() / (2f * zoomRatio)).toInt()
                val halfH = (activeArray.height() / (2f * zoomRatio)).toInt()
                builder.set(CaptureRequest.SCALER_CROP_REGION, Rect(cx - halfW, cy - halfH, cx + halfW, cy + halfH))
                try {
                    builder.set(KEY_SMOOTH_TRANSITION, 1.toByte())
                } catch (_: Exception) {}
            } else if (zoomRatio > 1.01f) {
                val cropW = (activeArray.width() / zoomRatio).toInt()
                val cropH = (activeArray.height() / zoomRatio).toInt()
                val left = (activeArray.width() - cropW) / 2
                val top = (activeArray.height() - cropH) / 2
                builder.set(CaptureRequest.SCALER_CROP_REGION, Rect(left, top, left + cropW, top + cropH))
            } else {
                builder.set(CaptureRequest.SCALER_CROP_REGION, activeArray)
            }
        }

        // Hardware face detection for Portrait subject segmentation
        if (currentMode == CameraMode.PORTRAIT) {
            builder.set(CaptureRequest.STATISTICS_FACE_DETECT_MODE, CaptureRequest.STATISTICS_FACE_DETECT_MODE_SIMPLE)
        }

        // Hardware Dual / Single Bokeh + Studio Lighting tags
        if (currentMode == CameraMode.PORTRAIT && hardwareBokehActive) {
            try {
                if (currentLens.isFront) {
                    builder.set(KEY_SINGLE_BOKEH, true)
                } else {
                    builder.set(KEY_DUAL_BOKEH, true)
                }
                builder.set(KEY_BOKEH_FNUMBER, String.format(Locale.US, "%.1f", portraitApertureF))
                builder.set(KEY_PORTRAIT_LIGHTING, studioLightMode.miuiId)
            } catch (e: Exception) {
                Log.w(TAG, "Hardware bokeh tags warning: ${e.message}")
            }
        }

        // Hardware front beauty tag (supplements BeautyProcessor)
        if (currentLens.isFront && beautyLevel > 0) {
            try {
                builder.set(KEY_BEAUTY_SMOOTH, beautyLevel * 25)
            } catch (_: Exception) {}
        }

        // Burial-inspired ISP HIGH_QUALITY NR, Edge, Chromatic Aberration, Shading, Hot Pixel & Distortion
        if (isCapture) {
            builder.set(CaptureRequest.NOISE_REDUCTION_MODE, CaptureRequest.NOISE_REDUCTION_MODE_HIGH_QUALITY)
            builder.set(CaptureRequest.EDGE_MODE, CaptureRequest.EDGE_MODE_HIGH_QUALITY)
            builder.set(CaptureRequest.COLOR_CORRECTION_ABERRATION_MODE, CaptureRequest.COLOR_CORRECTION_ABERRATION_MODE_HIGH_QUALITY)
            builder.set(CaptureRequest.SHADING_MODE, CaptureRequest.SHADING_MODE_HIGH_QUALITY)
            builder.set(CaptureRequest.HOT_PIXEL_MODE, CaptureRequest.HOT_PIXEL_MODE_HIGH_QUALITY)
            builder.set(CaptureRequest.TONEMAP_MODE, CaptureRequest.TONEMAP_MODE_HIGH_QUALITY)
            if (currentLens.cameraId == TucanaLenses.REAR_UW.cameraId) {
                val distModes = chars.get(CameraCharacteristics.DISTORTION_CORRECTION_AVAILABLE_MODES)
                if (distModes != null && distModes.contains(CaptureRequest.DISTORTION_CORRECTION_MODE_HIGH_QUALITY)) {
                    builder.set(CaptureRequest.DISTORTION_CORRECTION_MODE, CaptureRequest.DISTORTION_CORRECTION_MODE_HIGH_QUALITY)
                }
            }
        }

        // Night scene mode
        if (currentMode == CameraMode.NIGHT) {
            builder.set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_USE_SCENE_MODE)
            builder.set(CaptureRequest.CONTROL_SCENE_MODE, CaptureRequest.CONTROL_SCENE_MODE_NIGHT)
            if (isCapture) {
                builder.set(CaptureRequest.NOISE_REDUCTION_MODE, CaptureRequest.NOISE_REDUCTION_MODE_HIGH_QUALITY)
                builder.set(CaptureRequest.EDGE_MODE, CaptureRequest.EDGE_MODE_HIGH_QUALITY)
            }
        } else {
            builder.set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
        }

        // PRO manual controls vs Auto
        if (currentMode == CameraMode.PRO) {
            builder.set(CaptureRequest.CONTROL_AWB_MODE, proSettings.awbMode)
            if (proSettings.iso != null || proSettings.exposureNs != null) {
                builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_OFF)
                builder.set(CaptureRequest.SENSOR_SENSITIVITY, proSettings.iso ?: 200)
                builder.set(CaptureRequest.SENSOR_EXPOSURE_TIME, proSettings.exposureNs ?: 16_666_666L)
            } else {
                applyFlashAndAe(builder, isCapture)
            }
            if (proSettings.focusDistance != null) {
                builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_OFF)
                builder.set(CaptureRequest.LENS_FOCUS_DISTANCE, proSettings.focusDistance!!)
            } else {
                applyAutoFocus(builder)
            }
        } else {
            builder.set(CaptureRequest.CONTROL_AWB_MODE, CaptureRequest.CONTROL_AWB_MODE_AUTO)
            applyFlashAndAe(builder, isCapture)
            applyAutoFocus(builder)
        }
    }

    private fun applyAutoFocus(builder: CaptureRequest.Builder) {
        val reg = afRegion
        if (afLockActive && reg != null) {
            builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_AUTO)
            builder.set(CaptureRequest.CONTROL_AF_REGIONS, arrayOf(reg))
            builder.set(CaptureRequest.CONTROL_AE_REGIONS, arrayOf(reg))
            builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE)
        } else {
            val afMode = when (currentMode) {
                CameraMode.VIDEO, CameraMode.SLOWMO -> CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO
                CameraMode.MACRO -> CaptureRequest.CONTROL_AF_MODE_MACRO
                else -> CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE
            }
            builder.set(CaptureRequest.CONTROL_AF_MODE, afMode)
            builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE)
        }
    }

    private fun applyFlashAndAe(builder: CaptureRequest.Builder, isCapture: Boolean) {
        val isSoftOn = !currentLens.isFront && flashMode == FlashMode.SOFT_ON
        try {
            builder.set(KEY_SOFTLIGHT_ENABLED, if (isSoftOn) 1.toByte() else 0.toByte())
        } catch (_: Exception) {}

        if (currentLens.isFront || currentMode == CameraMode.NIGHT) {
            builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
            builder.set(CaptureRequest.FLASH_MODE, CaptureRequest.FLASH_MODE_OFF)
            return
        }
        // Continuous torch modes are driven directly via LEDs (normal, soft, or both)
        if (flashMode == FlashMode.TORCH || flashMode == FlashMode.SOFT_TORCH || flashMode == FlashMode.DUAL_TORCH) {
            builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
            builder.set(CaptureRequest.FLASH_MODE, CaptureRequest.FLASH_MODE_OFF)
            return
        }
        if (currentMode == CameraMode.VIDEO || currentMode == CameraMode.SLOWMO) {
            builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
            builder.set(
                CaptureRequest.FLASH_MODE,
                if (flashMode == FlashMode.ON) CaptureRequest.FLASH_MODE_TORCH else CaptureRequest.FLASH_MODE_OFF
            )
            return
        }
        when (flashMode) {
            FlashMode.OFF, FlashMode.TORCH, FlashMode.SOFT_TORCH, FlashMode.DUAL_TORCH -> {
                builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
                builder.set(CaptureRequest.FLASH_MODE, CaptureRequest.FLASH_MODE_OFF)
            }
            FlashMode.AUTO -> {
                builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON_AUTO_FLASH)
            }
            FlashMode.ON, FlashMode.SOFT_ON -> {
                builder.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON_ALWAYS_FLASH)
                if (isCapture) builder.set(CaptureRequest.FLASH_MODE, CaptureRequest.FLASH_MODE_SINGLE)
            }
        }
    }

    fun triggerFocus(normX: Float, normY: Float) {
        val nx = normX.coerceIn(0.05f, 0.95f)
        val ny = normY.coerceIn(0.05f, 0.95f)
        lastFocusX = nx
        lastFocusY = ny

        bgHandler.removeCallbacks(unlockAfRunnable)
        bgHandler.post {
            val session = captureSession ?: return@post
            val builder = previewRequestBuilder ?: return@post
            val chars = characteristics ?: return@post
            val active = chars.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE) ?: return@post
            val crop = builder.get(CaptureRequest.SCALER_CROP_REGION) ?: active

            // Sensor is rotated 90 deg (rear) or 270 deg (front) relative to portrait screen
            val sensorX = if (currentLens.isFront) {
                crop.left + ((1f - ny) * crop.width()).toInt()
            } else {
                crop.left + (ny * crop.width()).toInt()
            }
            val sensorY = if (currentLens.isFront) {
                crop.top + ((1f - nx) * crop.height()).toInt()
            } else {
                crop.top + ((1f - nx) * crop.height()).toInt()
            }
            val halfW = (crop.width() * 0.08f).toInt().coerceAtLeast(120)
            val halfH = (crop.height() * 0.08f).toInt().coerceAtLeast(120)
            val rect = Rect(
                (sensorX - halfW).coerceIn(crop.left, crop.right - 2),
                (sensorY - halfH).coerceIn(crop.top, crop.bottom - 2),
                (sensorX + halfW).coerceIn(crop.left + 2, crop.right),
                (sensorY + halfH).coerceIn(crop.top + 2, crop.bottom)
            )
            val region = MeteringRectangle(rect, MeteringRectangle.METERING_WEIGHT_MAX - 1)
            afRegion = region
            afLockActive = true
            afLockNotified = false
            Log.i(TAG, "triggerFocus($nx, $ny) rect=$rect")

            try {
                if (flashMode == FlashMode.SOFT_ON && !currentLens.isFront) {
                    setSoftLedLevel(computeSafeSoftLed(isDual = false))
                    bgHandler.removeCallbacks(softLedOffRunnable)
                    bgHandler.postDelayed(softLedOffRunnable, 1200)
                }
                // Cancel any previous AF, switch to AUTO AF with explicit region, and trigger AF_START
                builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_AUTO)
                builder.set(CaptureRequest.CONTROL_AF_REGIONS, arrayOf(region))
                builder.set(CaptureRequest.CONTROL_AE_REGIONS, arrayOf(region))
                builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_CANCEL)
                session.capture(builder.build(), null, bgHandler)

                builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_START)
                session.capture(builder.build(), previewCallback, bgHandler)

                builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE)
                session.setRepeatingRequest(builder.build(), previewCallback, bgHandler)

                // Hold focus lock for 3.5 seconds, then smoothly return to CAF
                bgHandler.postDelayed(unlockAfRunnable, 3500)
            } catch (e: Exception) {
                Log.w(TAG, "triggerFocus failed: ${e.message}")
            }
        }
    }

    /**
     * Preview coordinates (0..1, phone upright) to those of the saved photo, which is turned
     * clockwise by [deg] to be upright.
     */
    private fun toPhotoCoords(x: Float, y: Float, deg: Int): Pair<Float, Float> = when (deg) {
        90 -> Pair(1f - y, x)
        180 -> Pair(1f - x, 1f - y)
        270 -> Pair(y, 1f - x)
        else -> Pair(x, y)
    }

    private fun toPhotoCoords(f: PortraitProcessor.FaceHint, deg: Int): PortraitProcessor.FaceHint {
        val (cx, cy) = toPhotoCoords(f.cx, f.cy, deg)
        val swap = deg % 180 != 0
        return PortraitProcessor.FaceHint(cx, cy, if (swap) f.ry else f.rx, if (swap) f.rx else f.ry)
    }

    /** [deviceRotationDeg]: 0, 90, 180 or 270, clockwise from upright, as in OrientationEventListener. */
    fun capturePhoto(deviceRotationDeg: Int) {
        val (focusX, focusY) = toPhotoCoords(lastFocusX, lastFocusY, deviceRotationDeg)
        val shot = Shot(
            mode = currentMode,
            lens = currentLens,
            aspectRatio = aspectRatio,
            beautyLevel = beautyLevel,
            softwarePortrait = currentMode == CameraMode.PORTRAIT && !hardwareBokehActive,
            apertureF = portraitApertureF,
            lightMode = studioLightMode,
            focusX = focusX,
            focusY = focusY,
            faces = lastDetectedFaces.map { toPhotoCoords(it, deviceRotationDeg) },
            framesLeft = if (currentMode == CameraMode.NIGHT) NIGHT_BURST_FRAMES else 1,
        )
        bgHandler.post {
            val camera = cameraDevice ?: return@post
            val session = captureSession ?: return@post
            val chars = characteristics ?: return@post
            if (pendingShots.size + shotsBeingSaved.get() >= MAX_UNSAVED_SHOTS) {
                listener.onError("Still saving the previous photos")
                return@post
            }

            val fireSoftShot = flashMode == FlashMode.SOFT_ON && !currentLens.isFront
            if (fireSoftShot) {
                setSoftLedLevel(computeSafeSoftLed(isDual = false))
                bgHandler.removeCallbacks(softLedOffRunnable)
                try { Thread.sleep(220) } catch (_: InterruptedException) {}
                bgHandler.postDelayed(softLedOffRunnable, 900)
            }

            try {
                val jr = jpegReader ?: return@post
                val sensorOrientation = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
                val jpegOrientation = if (currentLens.isFront) {
                    (sensorOrientation - deviceRotationDeg + 360) % 360
                } else {
                    (sensorOrientation + deviceRotationDeg) % 360
                }

                shot.jpegOrientation = jpegOrientation

                if (shot.mode == CameraMode.NIGHT) {
                    val burst = mutableListOf<CaptureRequest>()
                    val evOffsets = listOf(0, 2, -1)
                    for (ev in evOffsets) {
                        val b = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE)
                        b.addTarget(jr.surface)
                        applyCommonControls(b, isCapture = true)
                        b.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, ev)
                        b.set(CaptureRequest.JPEG_ORIENTATION, jpegOrientation)
                        b.set(CaptureRequest.JPEG_QUALITY, prefs.jpegQuality.toByte())
                        burst.add(b.build())
                    }
                    session.captureBurst(burst, ShotCallback(shot, jr), bgHandler)
                    pendingShots.add(shot)
                    return@post
                }

                val builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE)
                builder.addTarget(jr.surface)
                rawReader?.surface?.let {
                    builder.addTarget(it)
                    shot.rawPending = true
                }
                applyCommonControls(builder, isCapture = true)
                builder.set(CaptureRequest.JPEG_ORIENTATION, jpegOrientation)
                builder.set(CaptureRequest.JPEG_QUALITY, prefs.jpegQuality.toByte())

                session.capture(builder.build(), ShotCallback(shot, jr), bgHandler)
                pendingShots.add(shot)
            } catch (e: Exception) {
                Log.e(TAG, "capturePhoto failed", e)
                listener.onError("Capture failed: ${e.message}")
            }
        }
    }

    private inner class ShotCallback(
        private val shot: Shot,
        private val reader: ImageReader,
    ) : CameraCaptureSession.CaptureCallback() {
        override fun onCaptureStarted(
            session: CameraCaptureSession,
            request: CaptureRequest,
            timestamp: Long,
            frameNumber: Long
        ) {
            shot.timestamps.add(timestamp)
        }

        override fun onCaptureCompleted(
            session: CameraCaptureSession,
            request: CaptureRequest,
            result: TotalCaptureResult
        ) {
            shot.result = result
            trySaveRaw(shot)
        }

        override fun onCaptureFailed(
            session: CameraCaptureSession,
            request: CaptureRequest,
            failure: CaptureFailure
        ) {
            Log.w(TAG, "Photo capture failed (reason=${failure.reason})")
            // If the image was captured, it still arrives or is reported in onCaptureBufferLost
            if (!failure.wasImageCaptured()) onShotFrameDone(shot, Size(reader.width, reader.height))
            onShotRawDone(shot) // a DNG needs the result
        }

        override fun onCaptureBufferLost(
            session: CameraCaptureSession,
            request: CaptureRequest,
            target: Surface,
            frameNumber: Long
        ) {
            Log.w(TAG, "Photo buffer lost (frame=$frameNumber)")
            if (target == reader.surface) {
                onShotFrameDone(shot, Size(reader.width, reader.height))
            } else {
                onShotRawDone(shot)
            }
        }
    }

    /** Counts a frame that has arrived or that was lost; after the last one, the shot is processed. */
    private fun onShotFrameDone(shot: Shot, size: Size) {
        if (shot !in pendingShots || --shot.framesLeft > 0) return
        if (!shot.rawPending) pendingShots.remove(shot)
        if (shot.frames.isEmpty()) {
            listener.onError("Capture failed")
            return
        }
        shotsBeingSaved.incrementAndGet()
        ioExecutor.execute {
            try {
                processShot(shot, size)
            } catch (e: Throwable) {
                Log.e(TAG, "Cannot process the photo; saving it as captured", e)
                saveFinalBitmapOrBytes(shot.mode, null, shot.frames[0], size)
            } finally {
                shotsBeingSaved.decrementAndGet()
            }
        }
    }

    private fun onShotRawDone(shot: Shot) {
        shot.rawImage?.close()
        shot.rawImage = null
        shot.rawPending = false
        if (shot.framesLeft <= 0) pendingShots.remove(shot)
    }

    private fun dropPendingShots() {
        pendingShots.forEach { it.rawImage?.close() }
        pendingShots.clear()
    }

    private fun processShot(shot: Shot, size: Size) {
        if (shot.mode == CameraMode.NIGHT) {
            val merged = mergeNightBurst(shot.frames, mirror = shot.lens.isFront && prefs.mirrorFront)
            if (merged != null) {
                val cropped = cropToAspectRatio(merged, shot.aspectRatio)
                saveFinalBitmapOrBytes(shot.mode, cropped, shot.frames[0], Size(cropped.width, cropped.height))
                if (cropped != merged) cropped.recycle()
                merged.recycle()
            }
            return
        }

        val rawBytes = shot.frames[0]
        val needsPortrait = shot.softwarePortrait
        val needsBeauty = shot.lens.isFront && shot.beautyLevel > 0
        val needsTuning = prefs.imageProfile != 1 && shot.mode != CameraMode.MP108 && shot.mode != CameraMode.PRO
        val needsWatermark = prefs.watermarkDevice || prefs.watermarkTimestamp
        val needsMirror = shot.lens.isFront && prefs.mirrorFront
        val needsCrop = shot.aspectRatio != AspectRatio.RATIO_4_3 && shot.mode != CameraMode.MP108

        if (!needsPortrait && !needsBeauty && !needsTuning && !needsWatermark && !needsMirror && !needsCrop) {
            saveFinalBitmapOrBytes(shot.mode, null, rawBytes, size)
            return
        }

        val bmp = decodeUprightBitmap(rawBytes, mirror = needsMirror)
        if (bmp == null) {
            saveFinalBitmapOrBytes(shot.mode, null, rawBytes, size)
            return
        }
        var processed = bmp
        if (needsCrop) {
            val cropped = cropToAspectRatio(processed, shot.aspectRatio)
            if (cropped != processed) processed.recycle()
            processed = cropped
        }
        if (needsTuning) {
            val tuned = ImageTuner.applyTuning(processed, shot.lens.cameraId, prefs.imageProfile)
            if (tuned != processed) processed.recycle()
            processed = tuned
        }
        if (needsBeauty) {
            val beautified = BeautyProcessor.applyBeauty(processed, shot.beautyLevel)
            if (beautified != processed) processed.recycle()
            processed = beautified
        }
        if (needsPortrait) {
            val bokeh = PortraitProcessor.applyPortrait(
                context, processed, shot.apertureF, shot.lightMode, shot.focusX, shot.focusY, shot.faces
            )
            if (bokeh != processed) processed.recycle()
            processed = bokeh
        }
        if (needsWatermark) {
            val wm = WatermarkProcessor.drawWatermark(
                processed,
                prefs.defaultDeviceLabel,
                prefs.watermarkDevice,
                prefs.watermarkTimestamp,
                prefs.watermarkCustomText
            )
            if (wm != processed) processed.recycle()
            processed = wm
        }
        saveFinalBitmapOrBytes(shot.mode, processed, rawBytes, Size(processed.width, processed.height))
        processed.recycle()
    }

    private fun cropToAspectRatio(src: Bitmap, aspectRatio: AspectRatio): Bitmap {
        if (aspectRatio == AspectRatio.RATIO_4_3) return src
        val w = src.width
        val h = src.height
        val portraitRatio = aspectRatio.ratioW / aspectRatio.ratioH
        val targetRatio = if (w > h) 1f / portraitRatio else portraitRatio
        val curRatio = w.toFloat() / h.toFloat()
        if (kotlin.math.abs(curRatio - targetRatio) < 0.02f) return src
        val newW: Int
        val newH: Int
        if (curRatio > targetRatio) {
            newH = h
            newW = (h * targetRatio).toInt().coerceIn(1, w)
        } else {
            newW = w
            newH = (w / targetRatio).toInt().coerceIn(1, h)
        }
        val left = (w - newW) / 2
        val top = (h - newH) / 2
        return Bitmap.createBitmap(src, left, top, newW, newH)
    }

    private fun mergeNightBurst(frames: List<ByteArray>, mirror: Boolean): Bitmap? {
        if (frames.isEmpty()) return null
        var w = 0; var h = 0
        var accR: ShortArray? = null
        var accG: ShortArray? = null
        var accB: ShortArray? = null
        var row: IntArray? = null
        var mergedCount = 0

        for (raw in frames) {
            val b = decodeUprightBitmap(raw, mirror = mirror) ?: continue
            if (accR == null) {
                w = b.width; h = b.height
                accR = ShortArray(w * h)
                accG = ShortArray(w * h)
                accB = ShortArray(w * h)
                row = IntArray(w)
            }
            if (b.width == w && b.height == h) {
                val rArr = accR; val gArr = accG!!; val bArr = accB!!; val rBuf = row!!
                for (y in 0 until h) {
                    b.getPixels(rBuf, 0, w, 0, y, w, 1)
                    val base = y * w
                    for (x in 0 until w) {
                        val p = rBuf[x]
                        rArr[base + x] = (rArr[base + x].toInt() + ((p ushr 16) and 0xFF)).toShort()
                        gArr[base + x] = (gArr[base + x].toInt() + ((p ushr 8) and 0xFF)).toShort()
                        bArr[base + x] = (bArr[base + x].toInt() + (p and 0xFF)).toShort()
                    }
                }
                mergedCount++
            }
            b.recycle()
        }
        if (mergedCount == 0 || accR == null) return null
        val gArr = accG!!; val bArr = accB!!; val rBuf = row!!
        val out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        for (y in 0 until h) {
            val base = y * w
            for (x in 0 until w) {
                val r = liftShadow(accR[base + x].toInt() / mergedCount)
                val g = liftShadow(gArr[base + x].toInt() / mergedCount)
                val b = liftShadow(bArr[base + x].toInt() / mergedCount)
                rBuf[x] = (0xFF shl 24) or (r shl 16) or (g shl 8) or b
            }
            out.setPixels(rBuf, 0, w, 0, y, w, 1)
        }
        if (prefs.watermarkDevice || prefs.watermarkTimestamp) {
            WatermarkProcessor.drawWatermark(
                out, prefs.defaultDeviceLabel, prefs.watermarkDevice,
                prefs.watermarkTimestamp, prefs.watermarkCustomText
            )
        }
        return out
    }

    private fun liftShadow(v: Int): Int {
        return (Math.pow(v / 255.0, 0.88) * 255.0).toInt().coerceIn(0, 255)
    }

    private fun decodeUprightBitmap(bytes: ByteArray, mirror: Boolean): Bitmap? {
        return try {
            val exif = ExifInterface(ByteArrayInputStream(bytes))
            val orient = exif.getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL)
            val raw = BitmapFactory.decodeByteArray(bytes, 0, bytes.size) ?: return null
            val m = Matrix()
            when (orient) {
                ExifInterface.ORIENTATION_ROTATE_90 -> m.postRotate(90f)
                ExifInterface.ORIENTATION_ROTATE_180 -> m.postRotate(180f)
                ExifInterface.ORIENTATION_ROTATE_270 -> m.postRotate(270f)
            }
            if (mirror) m.postScale(-1f, 1f)
            if (m.isIdentity) raw else {
                val rotated = Bitmap.createBitmap(raw, 0, 0, raw.width, raw.height, m, true)
                raw.recycle()
                rotated
            }
        } catch (e: OutOfMemoryError) {
            Log.w(TAG, "OOM decoding bitmap; saving raw JPEG")
            null
        } catch (e: Exception) {
            Log.w(TAG, "decodeUprightBitmap failed: ${e.message}")
            null
        }
    }

    /** Compresses a processed photo and gives it the EXIF data of the JPEG it was made from. */
    private fun encodeJpeg(bitmap: Bitmap, source: ByteArray?): ByteArray {
        val baos = ByteArrayOutputStream()
        bitmap.compress(Bitmap.CompressFormat.JPEG, prefs.jpegQuality, baos)
        val jpeg = baos.toByteArray()
        if (source == null) return jpeg
        var tmp: File? = null
        try {
            tmp = File.createTempFile("photo", ".jpg", context.cacheDir)
            tmp.writeBytes(jpeg)
            val from = ExifInterface(ByteArrayInputStream(source))
            val to = ExifInterface(tmp)
            for (tag in EXIF_TAGS) {
                from.getAttribute(tag)?.let { to.setAttribute(tag, it) }
            }
            to.setAttribute(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL.toString())
            to.setAttribute(ExifInterface.TAG_PIXEL_X_DIMENSION, bitmap.width.toString())
            to.setAttribute(ExifInterface.TAG_PIXEL_Y_DIMENSION, bitmap.height.toString())
            to.saveAttributes()
            return tmp.readBytes()
        } catch (e: Exception) {
            Log.w(TAG, "Cannot copy the EXIF data: ${e.message}")
            return jpeg
        } finally {
            tmp?.delete()
        }
    }

    private fun saveFinalBitmapOrBytes(mode: CameraMode, bitmap: Bitmap?, rawBytes: ByteArray?, size: Size) {
        val finalBytes = if (bitmap != null) {
            encodeJpeg(bitmap, rawBytes)
        } else {
            rawBytes ?: return
        }
        val mp = kotlin.math.round((size.width.toDouble() * size.height.toDouble()) / 1_000_000.0).toInt()
        val timestamp = SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())
        val prefix = when (mode) {
            CameraMode.MP108 -> "IMG_108MP_"
            CameraMode.PORTRAIT -> "IMG_PORTRAIT_"
            CameraMode.NIGHT -> "IMG_NIGHT_"
            CameraMode.MACRO -> "IMG_MACRO_"
            CameraMode.PRO -> "IMG_PRO_"
            else -> "IMG_"
        }
        val uri = saveImage("${prefix}${timestamp}.jpg", "image/jpeg") { it.write(finalBytes) } ?: return
        listener.onPhotoSaved(uri, "${mp} MP")
    }

    /** Writes a new image. On an error it leaves no row behind, tells the user and returns null. */
    private fun saveImage(name: String, mimeType: String, write: (OutputStream) -> Unit): Uri? {
        val resolver = context.contentResolver
        var uri: Uri? = null
        try {
            val values = ContentValues().apply {
                put(MediaStore.Images.Media.DISPLAY_NAME, name)
                put(MediaStore.Images.Media.MIME_TYPE, mimeType)
                put(MediaStore.Images.Media.RELATIVE_PATH, RELATIVE_PATH)
                put(MediaStore.Images.Media.IS_PENDING, 1)
            }
            uri = resolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values)
                ?: throw IOException("No MediaStore row")
            val out = resolver.openOutputStream(uri) ?: throw IOException("No output stream")
            out.use(write)
            publishMedia(uri)
            return uri
        } catch (e: Exception) {
            Log.e(TAG, "Cannot save $name", e)
            uri?.let { deleteMedia(it) }
            listener.onError("Cannot save the photo")
            return null
        }
    }

    private fun chooseVideoSnapshotSize(chars: CameraCharacteristics, videoW: Int, videoH: Int): Size? {
        val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP) ?: return null
        val sizes = map.getOutputSizes(ImageFormat.JPEG)?.toList() ?: return null
        sizes.firstOrNull { it.width == videoW && it.height == videoH }?.let { return it }
        return sizes
            .filter {
                it.width <= videoW && it.height <= videoH &&
                    kotlin.math.abs(it.width.toFloat() / it.height.toFloat() - 16f / 9f) < 0.06f
            }
            .maxByOrNull { it.width * it.height }
    }

    fun captureVideoSnapshot(deviceRotationDeg: Int, fallbackFrameProvider: (() -> Bitmap?)? = null) {
        if (!isRecording) return
        if (!videoSnapshotInFlight.compareAndSet(false, true)) {
            Log.d(TAG, "Video snapshot already in flight; ignoring tap")
            return
        }
        val lensId = currentLens.cameraId
        val isFront = currentLens.isFront

        bgHandler.post {
            val camera = cameraDevice
            val session = captureSession
            val chars = characteristics
            val pSurface = previewSurface
            val recSurface = activeRecorderSurface
            val sr = videoSnapReader

            if (!isRecording || camera == null || session == null || chars == null) {
                videoSnapshotInFlight.set(false)
                return@post
            }

            if (sr != null && pSurface != null && recSurface != null) {
                try {
                    val sensorOrientation = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
                    val jpegOrientation = if (isFront) {
                        (sensorOrientation - deviceRotationDeg + 360) % 360
                    } else {
                        (sensorOrientation + deviceRotationDeg) % 360
                    }
                    val builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_VIDEO_SNAPSHOT)
                    // Include preview + recorder surfaces so the video stream drops zero frames!
                    builder.addTarget(pSurface)
                    builder.addTarget(recSurface)
                    builder.addTarget(sr.surface)
                    applyCommonControls(builder, isCapture = false)
                    builder.set(CaptureRequest.JPEG_ORIENTATION, jpegOrientation)
                    builder.set(CaptureRequest.JPEG_QUALITY, prefs.jpegQuality.toByte())

                    session.capture(builder.build(), object : CameraCaptureSession.CaptureCallback() {
                        override fun onCaptureFailed(
                            session: CameraCaptureSession,
                            request: CaptureRequest,
                            failure: CaptureFailure
                        ) {
                            Log.w(TAG, "Hardware TEMPLATE_VIDEO_SNAPSHOT failed (reason=${failure.reason}); using viewfinder fallback")
                            triggerFallbackVideoSnapshot(fallbackFrameProvider, lensId, isFront, deviceRotationDeg)
                        }
                    }, bgHandler)
                    return@post
                } catch (e: Exception) {
                    Log.w(TAG, "TEMPLATE_VIDEO_SNAPSHOT threw (${e.message}); using viewfinder fallback")
                }
            }
            triggerFallbackVideoSnapshot(fallbackFrameProvider, lensId, isFront, deviceRotationDeg)
        }
    }

    private fun triggerFallbackVideoSnapshot(
        fallbackFrameProvider: (() -> Bitmap?)?,
        lensId: String,
        isFront: Boolean,
        deviceRotationDeg: Int,
    ) {
        if (fallbackFrameProvider == null) {
            videoSnapshotInFlight.set(false)
            return
        }
        mainHandler.post {
            val frame = try {
                fallbackFrameProvider.invoke()
            } catch (_: Exception) {
                null
            }
            if (frame == null) {
                videoSnapshotInFlight.set(false)
                return@post
            }
            ioExecutor.execute {
                try {
                    val upright = if (deviceRotationDeg == 0) frame else {
                        val m = Matrix().apply { postRotate(deviceRotationDeg.toFloat()) }
                        Bitmap.createBitmap(frame, 0, 0, frame.width, frame.height, m, true)
                    }
                    processAndSaveVideoSnapshot(null, upright, lensId, isFront, Size(upright.width, upright.height))
                } catch (e: Exception) {
                    Log.e(TAG, "Fallback video snapshot failed", e)
                } finally {
                    videoSnapshotInFlight.set(false)
                }
            }
        }
    }

    private fun processAndSaveVideoSnapshot(
        rawBytes: ByteArray?,
        fallbackBmp: Bitmap?,
        lensId: String,
        isFront: Boolean,
        rawSize: Size,
    ) {
        try {
            val needsTuning = prefs.imageProfile != 1
            val needsWatermark = prefs.watermarkDevice || prefs.watermarkTimestamp
            val needsMirror = isFront && prefs.mirrorFront

            if (rawBytes != null) {
                if (!needsTuning && !needsWatermark && !needsMirror) {
                    saveSnapshotBytesToMediaStore(null, rawBytes, rawSize)
                    return
                }
                val decoded = decodeUprightBitmap(rawBytes, mirror = needsMirror)
                if (decoded == null) {
                    saveSnapshotBytesToMediaStore(null, rawBytes, rawSize)
                    return
                }
                var processed = decoded
                if (needsTuning) {
                    val tuned = ImageTuner.applyTuning(processed, lensId, prefs.imageProfile)
                    if (tuned != processed) processed.recycle()
                    processed = tuned
                }
                if (needsWatermark) {
                    val wm = WatermarkProcessor.drawWatermark(
                        processed,
                        prefs.defaultDeviceLabel,
                        prefs.watermarkDevice,
                        prefs.watermarkTimestamp,
                        prefs.watermarkCustomText
                    )
                    if (wm != processed) processed.recycle()
                    processed = wm
                }
                saveSnapshotBytesToMediaStore(processed, rawBytes, Size(processed.width, processed.height))
                processed.recycle()
            } else if (fallbackBmp != null) {
                // TextureView front preview is already visually mirrored; un-mirror only if mirrorFront is false
                var processed = if (isFront && !prefs.mirrorFront) {
                    val m = Matrix().apply { postScale(-1f, 1f) }
                    val unmirrored = Bitmap.createBitmap(fallbackBmp, 0, 0, fallbackBmp.width, fallbackBmp.height, m, true)
                    if (unmirrored != fallbackBmp) fallbackBmp.recycle()
                    unmirrored
                } else {
                    fallbackBmp
                }
                if (needsTuning) {
                    val tuned = ImageTuner.applyTuning(processed, lensId, prefs.imageProfile)
                    if (tuned != processed) processed.recycle()
                    processed = tuned
                }
                if (needsWatermark) {
                    val wm = WatermarkProcessor.drawWatermark(
                        processed,
                        prefs.defaultDeviceLabel,
                        prefs.watermarkDevice,
                        prefs.watermarkTimestamp,
                        prefs.watermarkCustomText
                    )
                    if (wm != processed) processed.recycle()
                    processed = wm
                }
                saveSnapshotBytesToMediaStore(processed, null, Size(processed.width, processed.height))
                processed.recycle()
            }
        } finally {
            videoSnapshotInFlight.set(false)
        }
    }

    private fun saveSnapshotBytesToMediaStore(bitmap: Bitmap?, rawBytes: ByteArray?, size: Size) {
        val finalBytes = if (bitmap != null) {
            encodeJpeg(bitmap, rawBytes)
        } else {
            rawBytes ?: return
        }
        val mp = kotlin.math.round((size.width.toDouble() * size.height.toDouble()) / 1_000_000.0).toInt().coerceAtLeast(1)
        val timestamp = SimpleDateFormat("yyyyMMdd_HHmmss_SSS", Locale.US).format(Date())
        val uri = saveImage("IMG_VID_${timestamp}.jpg", "image/jpeg") { it.write(finalBytes) } ?: return
        Log.i(TAG, "Saved video snapshot ${size.width}x${size.height} (${finalBytes.size} B): $uri")
        listener.onPhotoSaved(uri, "${mp} MP")
    }

    fun toggleVideoRecording(deviceRotationDeg: Int) {
        bgHandler.post {
            if (isRecording) {
                stopRecordingInternal(recreateSession = true)
            } else if (mediaRecorder != null) {
                Log.d(TAG, "Recording is starting; ignoring tap")
            } else {
                startRecordingInternal(deviceRotationDeg)
            }
        }
    }

    private fun startRecordingInternal(deviceRotationDeg: Int) {
        val camera = cameraDevice ?: return
        val chars = characteristics ?: return
        val pSurface = previewSurface ?: return

        val slowMo = currentMode == CameraMode.SLOWMO
        val q = prefs.videoQuality
        val can4k = currentLens.supports4kVideo && !currentLens.isFront
        val videoW = when {
            slowMo && slowMoSpeed.is720p -> 1280
            slowMo -> 1920
            q == 0 && can4k -> 3840
            else -> 1920
        }
        val videoH = when {
            slowMo && slowMoSpeed.is720p -> 720
            slowMo -> 1080
            q == 0 && can4k -> 2160
            else -> 1080
        }
        val captureFps = when {
            slowMo -> slowMoSpeed.captureFps
            q == 1 && !currentLens.isFront -> 60
            else -> 30
        }
        val playbackFps = if (slowMo) slowMoSpeed.playbackFps else captureFps
        val bitrate = when {
            slowMo -> 28_000_000
            videoW == 3840 -> 48_000_000
            captureFps == 60 -> 32_000_000
            else -> 20_000_000
        }

        val timestamp = SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())
        val prefix = if (slowMo) "VID_SLOWMO_" else "VID_"
        val values = ContentValues().apply {
            put(MediaStore.Video.Media.DISPLAY_NAME, "${prefix}${timestamp}.mp4")
            put(MediaStore.Video.Media.MIME_TYPE, "video/mp4")
            put(MediaStore.Video.Media.RELATIVE_PATH, RELATIVE_PATH)
            put(MediaStore.Video.Media.IS_PENDING, 1)
        }
        val uri = try {
            context.contentResolver.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, values)
        } catch (e: Exception) {
            Log.e(TAG, "Cannot create the video row", e)
            null
        }
        if (uri == null) {
            listener.onError("Cannot create video file")
            return
        }
        pendingVideoUri = uri
        val pfd = try {
            context.contentResolver.openFileDescriptor(uri, "rw")
        } catch (e: Exception) {
            Log.e(TAG, "Cannot open the video file", e)
            null
        }
        if (pfd == null) {
            failRecording("Cannot open video FD")
            return
        }
        videoPfd = pfd

        val sensorOrientation = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
        val hintDeg = if (currentLens.isFront) {
            (sensorOrientation - deviceRotationDeg + 360) % 360
        } else {
            (sensorOrientation + deviceRotationDeg) % 360
        }

        try {
            val rec = MediaRecorder(context).apply {
                if (!slowMo) setAudioSource(MediaRecorder.AudioSource.CAMCORDER)
                setVideoSource(MediaRecorder.VideoSource.SURFACE)
                setOutputFormat(MediaRecorder.OutputFormat.MPEG_4)
                setOutputFile(pfd.fileDescriptor)
                setVideoEncodingBitRate(bitrate)
                setVideoFrameRate(playbackFps)
                if (slowMo) setCaptureRate(captureFps.toDouble())
                setVideoSize(videoW, videoH)
                setVideoEncoder(
                    if (prefs.useHevc) MediaRecorder.VideoEncoder.HEVC else MediaRecorder.VideoEncoder.H264
                )
                if (!slowMo) {
                    setAudioEncoder(MediaRecorder.AudioEncoder.AAC)
                    setAudioEncodingBitRate(192_000)
                    setAudioSamplingRate(48_000)
                    setAudioChannels(2)
                }
                setOrientationHint(hintDeg)
                prepare()
            }
            mediaRecorder = rec
            val recSurface = rec.surface
            activeRecorderSurface = recSurface

            videoSnapReader?.close()
            videoSnapReader = null
            val snapSize = if (!slowMo) chooseVideoSnapshotSize(chars, videoW, videoH) else null
            if (snapSize != null) {
                val lensId = currentLens.cameraId
                val isFront = currentLens.isFront
                Log.i(TAG, "Configuring video snapshot JPEG reader ${snapSize.width}x${snapSize.height} for ${videoW}x${videoH}@${captureFps}fps")
                val sr = ImageReader.newInstance(snapSize.width, snapSize.height, ImageFormat.JPEG, 2)
                sr.setOnImageAvailableListener({ reader ->
                    val img = reader.acquireNextImage() ?: return@setOnImageAvailableListener
                    val buf = img.planes[0].buffer
                    val bytes = ByteArray(buf.remaining())
                    buf.get(bytes)
                    img.close()
                    ioExecutor.execute {
                        processAndSaveVideoSnapshot(bytes, null, lensId, isFront, snapSize)
                    }
                }, bgHandler)
                videoSnapReader = sr
            }

            val baseOutputs = listOf(OutputConfiguration(pSurface), OutputConfiguration(recSurface))
            val outputs = if (videoSnapReader != null) {
                baseOutputs + OutputConfiguration(videoSnapReader!!.surface)
            } else {
                baseOutputs
            }

            fun onRecordingSessionConfigured(session: CameraCaptureSession) {
                if (mediaRecorder !== rec) {
                    try { session.close() } catch (_: Exception) {}
                    return
                }
                captureSession = session
                if (slowMo && captureFps >= 120) {
                    try {
                        val b = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                            addTarget(pSurface)
                            addTarget(recSurface)
                            set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
                            set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
                            set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
                            set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(captureFps, captureFps))
                            try { set(KEY_HFR_PREVIEW, 1.toByte()) } catch (_: Exception) {}
                        }
                        previewRequestBuilder = b
                        session.setRepeatingRequest(b.build(), previewCallback, bgHandler)
                    } catch (e: Exception) {
                        Log.e(TAG, "HFR repeating request failed", e)
                    }
                } else {
                    startRepeatingPreview(camera, session, pSurface, recSurface)
                }
                try {
                    rec.start()
                    isRecording = true
                    listener.onVideoStateChanged(true, null)
                } catch (e: Exception) {
                    Log.e(TAG, "MediaRecorder.start failed", e)
                    failRecording("Video start failed: ${e.message}")
                }
            }

            fun onRecordingSessionFailed() {
                if (mediaRecorder !== rec) return
                if (videoSnapReader != null) {
                    Log.w(TAG, "3-stream video session rejected (fps=$captureFps); retrying 2-stream session")
                    videoSnapReader?.close()
                    videoSnapReader = null
                    try {
                        val retryCfg = SessionConfiguration(
                            SessionConfiguration.SESSION_REGULAR,
                            baseOutputs,
                            sessionExecutor,
                            object : CameraCaptureSession.StateCallback() {
                                override fun onConfigured(s: CameraCaptureSession) {
                                    bgHandler.post { onRecordingSessionConfigured(s) }
                                }
                                override fun onConfigureFailed(s: CameraCaptureSession) {
                                    bgHandler.post { onRecordingSessionFailed() }
                                }
                            }
                        )
                        if (captureFps >= 60) {
                            retryCfg.sessionParameters = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                                set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(60, 60))
                            }.build()
                        }
                        camera.createCaptureSession(retryCfg)
                        return
                    } catch (e: Exception) {
                        Log.e(TAG, "Retry 2-stream video session threw", e)
                    }
                }
                Log.e(TAG, "Video session configure failed (fps=$captureFps, slowMo=$slowMo)")
                failRecording("Video session failed")
            }

            val stateCb = object : CameraCaptureSession.StateCallback() {
                override fun onConfigured(session: CameraCaptureSession) {
                    bgHandler.post { onRecordingSessionConfigured(session) }
                }

                override fun onConfigureFailed(session: CameraCaptureSession) {
                    bgHandler.post { onRecordingSessionFailed() }
                }
            }

            if (slowMo && captureFps >= 120) {
                Log.i(TAG, "Creating Xiaomi HFR session (opMode=0x8078, ${videoW}x${videoH}@${captureFps}fps on cam ${currentLens.cameraId})")
                @Suppress("DEPRECATION")
                camera.createCustomCaptureSession(null, outputs, OPMODE_HFR_120, stateCb, bgHandler)
            } else {
                val config = SessionConfiguration(
                    SessionConfiguration.SESSION_REGULAR,
                    outputs,
                    sessionExecutor,
                    stateCb
                )
                if (captureFps >= 60) {
                    Log.i(TAG, "Creating 60fps regular session (${videoW}x${videoH}@${captureFps}fps, slowMo=$slowMo)")
                    val sessionParams = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                        set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(60, 60))
                    }.build()
                    config.sessionParameters = sessionParams
                }
                camera.createCaptureSession(config)
            }
        } catch (e: Exception) {
            Log.e(TAG, "startRecordingInternal failed", e)
            failRecording("Recorder setup failed: ${e.message}")
        }
    }

    private fun stopRecordingInternal(recreateSession: Boolean) {
        var savedUri = pendingVideoUri
        isRecording = false
        videoSnapshotInFlight.set(false)
        try {
            captureSession?.stopRepeating()
            captureSession?.abortCaptures()
        } catch (_: Exception) {}
        try { mediaRecorder?.stop() } catch (e: Exception) {
            // Nothing was recorded: the file is not valid
            Log.w(TAG, "MediaRecorder.stop warning: ${e.message}")
            savedUri?.let { deleteMedia(it) }
            savedUri = null
        }
        videoSnapReader?.close()
        videoSnapReader = null
        activeRecorderSurface = null
        releaseRecorder()
        try {
            savedUri?.let { publishMedia(it) }
        } catch (e: Exception) {
            Log.e(TAG, "Cannot publish the video", e)
        }
        listener.onVideoStateChanged(false, savedUri)
        if (recreateSession) createSessionInternal()
    }

    /** Ends a recording, or one that was still starting, when its camera goes away. */
    private fun endRecording() {
        if (isRecording) {
            stopRecordingInternal(recreateSession = false)
        } else if (mediaRecorder != null) {
            discardRecording()
        }
    }

    private fun failRecording(message: String) {
        discardRecording()
        listener.onError(message)
        createSessionInternal()
    }

    private fun discardRecording() {
        val uri = pendingVideoUri
        videoSnapReader?.close()
        videoSnapReader = null
        activeRecorderSurface = null
        releaseRecorder()
        uri?.let { deleteMedia(it) }
    }

    private fun publishMedia(uri: Uri) {
        val values = ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }
        context.contentResolver.update(uri, values, null, null)
    }

    private fun deleteMedia(uri: Uri) {
        try {
            context.contentResolver.delete(uri, null, null)
        } catch (e: Exception) {
            Log.w(TAG, "Cannot delete $uri: ${e.message}")
        }
    }

    private fun releaseRecorder() {
        try { mediaRecorder?.reset() } catch (_: Exception) {}
        try { mediaRecorder?.release() } catch (_: Exception) {}
        mediaRecorder = null
        try { videoPfd?.close() } catch (_: Exception) {}
        videoPfd = null
        pendingVideoUri = null
    }

    private fun trySaveRaw(shot: Shot) {
        val raw = shot.rawImage ?: return
        val result = shot.result ?: return
        val chars = characteristics ?: return
        val timestamp = SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())
        val uri = saveImage("IMG_RAW_${timestamp}.dng", "image/x-adobe-dng") { out ->
            DngCreator(chars, result).use { dng ->
                dng.setOrientation(
                    when (shot.jpegOrientation) {
                        90 -> ExifInterface.ORIENTATION_ROTATE_90
                        180 -> ExifInterface.ORIENTATION_ROTATE_180
                        270 -> ExifInterface.ORIENTATION_ROTATE_270
                        else -> ExifInterface.ORIENTATION_NORMAL
                    }
                )
                dng.writeImage(out, raw)
            }
        }
        if (uri != null) Log.i(TAG, "Saved RAW DNG: $uri")
        onShotRawDone(shot)
    }
}
