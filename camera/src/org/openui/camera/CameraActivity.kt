// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Matrix
import android.graphics.SurfaceTexture
import android.hardware.camera2.CaptureRequest
import android.media.MediaActionSound
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.MediaStore
import android.util.Size
import android.view.*
import android.widget.*
import androidx.appcompat.app.AppCompatActivity
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import java.util.Locale
import java.util.concurrent.Executors

class CameraActivity : AppCompatActivity(), CameraEngine.Listener {

    companion object {
        private const val REQ_PERMISSIONS = 1001
        private val REQUIRED_PERMISSIONS = arrayOf(
            Manifest.permission.CAMERA,
            Manifest.permission.RECORD_AUDIO,
        )
    }

    private lateinit var prefs: CameraPrefs
    private lateinit var engine: CameraEngine
    private val shutterSound = MediaActionSound()

    private lateinit var viewfinder: TextureView
    private lateinit var transitionSnapshot: ImageView
    private lateinit var overlay: ViewfinderOverlay
    private lateinit var shutterFlash: View
    private lateinit var btnFlash: ImageButton
    private lateinit var btnTimer: ImageButton
    private lateinit var txtTimerBadge: TextView
    private lateinit var btnAspect: TextView
    private lateinit var btnResolution: TextView
    private lateinit var btnGrid: ImageButton
    private lateinit var btnSettings: ImageButton
    private lateinit var txtStatusPill: TextView
    private lateinit var txtCountdown: TextView
    private lateinit var flashStrengthPanel: LinearLayout
    private lateinit var txtFlashStrength: TextView
    private lateinit var flashStrengthSeek: SeekBar
    private lateinit var proPanel: LinearLayout
    private lateinit var proTabIso: TextView
    private lateinit var proTabShutter: TextView
    private lateinit var proTabWb: TextView
    private lateinit var proTabFocus: TextView
    private lateinit var proBtnRaw: TextView
    private lateinit var proSeekBar: SeekBar
    private lateinit var portraitPanel: LinearLayout
    private lateinit var studioLightBar: LinearLayout
    private lateinit var txtApertureVal: TextView
    private lateinit var portraitSeekBar: SeekBar
    private lateinit var btnBeauty: TextView
    private lateinit var lensBar: LinearLayout
    private lateinit var modeBar: LinearLayout
    private lateinit var btnGallery: ImageView
    private lateinit var shutterContainer: FrameLayout
    private lateinit var shutterInner: View
    private lateinit var btnFlip: ImageButton
    private lateinit var btnVideoSnap: ImageButton

    private val uiHandler = Handler(Looper.getMainLooper())
    private val thumbExecutor = Executors.newSingleThreadExecutor()
    private var availableZoomLenses: List<LensInfo> = listOf(TucanaLenses.REAR_MAIN)
    private var activeLens: LensInfo = TucanaLenses.REAR_MAIN
    private var lastRearLens: LensInfo = TucanaLenses.REAR_MAIN
    private var activeMode: CameraMode = CameraMode.PHOTO
    private var flashMode: FlashMode = FlashMode.OFF
    private var flashStrengthPercent: Int = 60
    private var slowMoSpeed: SlowMoSpeed = SlowMoSpeed.SLOW_2X
    private var aspectRatio: AspectRatio = AspectRatio.RATIO_4_3
    private var studioLightMode: StudioLightMode = StudioLightMode.NATURAL
    private var beautyLevel: Int = 0
    private var timerSeconds: Int = 0
    private var frontHiRes: Boolean = false
    private var isRecording: Boolean = false
    private var recordStartMs: Long = 0L
    private var videoSnapToastLabel: String? = null
    private var videoSnapToastUntilMs: Long = 0L
    private var lastSavedUri: Uri? = null
    private var lastPreviewSize: Size = Size(1920, 1440)

    private var activeProParam: ProParam = ProParam.ISO
    private var proSettings: ProSettings = ProSettings()
    private var totalZoom: Float = 1.0f
    private lateinit var scaleDetector: ScaleGestureDetector

    // The activity is locked to portrait: how the phone is held, for the photos and videos
    private var deviceRotationDeg: Int = 0
    private val orientationListener by lazy {
        object : OrientationEventListener(this) {
            override fun onOrientationChanged(orientation: Int) {
                if (orientation == ORIENTATION_UNKNOWN) return
                deviceRotationDeg = (orientation + 45) / 90 * 90 % 360
            }
        }
    }

    private val wbModes = listOf(
        CaptureRequest.CONTROL_AWB_MODE_AUTO to "AUTO",
        CaptureRequest.CONTROL_AWB_MODE_DAYLIGHT to "5500K",
        CaptureRequest.CONTROL_AWB_MODE_CLOUDY_DAYLIGHT to "6500K",
        CaptureRequest.CONTROL_AWB_MODE_INCANDESCENT to "3200K",
        CaptureRequest.CONTROL_AWB_MODE_FLUORESCENT to "4200K",
    )

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(R.layout.activity_camera)

        prefs = CameraPrefs(this)
        engine = CameraEngine(this, prefs, this)
        shutterSound.load(MediaActionSound.SHUTTER_CLICK)
        shutterSound.load(MediaActionSound.START_VIDEO_RECORDING)
        shutterSound.load(MediaActionSound.STOP_VIDEO_RECORDING)

        bindViews()
        setupInteractions()
        setupStudioLightBar()
        setupModeBar()
        loadLatestGalleryThumb()

        if (intent?.action == MediaStore.ACTION_VIDEO_CAPTURE ||
            intent?.action == MediaStore.INTENT_ACTION_VIDEO_CAMERA) {
            activeMode = CameraMode.VIDEO
        }
    }

    private fun bindViews() {
        viewfinder = findViewById(R.id.viewfinder)
        transitionSnapshot = findViewById(R.id.transitionSnapshot)
        overlay = findViewById(R.id.viewfinderOverlay)
        shutterFlash = findViewById(R.id.shutterFlash)
        btnFlash = findViewById(R.id.btnFlash)
        btnTimer = findViewById(R.id.btnTimer)
        txtTimerBadge = findViewById(R.id.txtTimerBadge)
        btnAspect = findViewById(R.id.btnAspect)
        btnResolution = findViewById(R.id.btnResolution)
        btnGrid = findViewById(R.id.btnGrid)
        btnSettings = findViewById(R.id.btnSettings)
        txtStatusPill = findViewById(R.id.txtStatusPill)
        txtCountdown = findViewById(R.id.txtCountdown)
        flashStrengthPanel = findViewById(R.id.flashStrengthPanel)
        txtFlashStrength = findViewById(R.id.txtFlashStrength)
        flashStrengthSeek = findViewById(R.id.flashStrengthSeek)
        proPanel = findViewById(R.id.proPanel)
        proTabIso = findViewById(R.id.proTabIso)
        proTabShutter = findViewById(R.id.proTabShutter)
        proTabWb = findViewById(R.id.proTabWb)
        proTabFocus = findViewById(R.id.proTabFocus)
        proBtnRaw = findViewById(R.id.proBtnRaw)
        proSeekBar = findViewById(R.id.proSeekBar)
        portraitPanel = findViewById(R.id.portraitPanel)
        studioLightBar = findViewById(R.id.studioLightBar)
        txtApertureVal = findViewById(R.id.txtApertureVal)
        portraitSeekBar = findViewById(R.id.portraitSeekBar)
        btnBeauty = findViewById(R.id.btnBeauty)
        lensBar = findViewById(R.id.lensBar)
        modeBar = findViewById(R.id.modeBar)
        btnGallery = findViewById(R.id.btnGallery)
        shutterContainer = findViewById(R.id.shutterContainer)
        shutterInner = findViewById(R.id.shutterInner)
        btnFlip = findViewById(R.id.btnFlip)
        btnVideoSnap = findViewById(R.id.btnVideoSnap)
    }

    private fun setupInteractions() {
        scaleDetector = ScaleGestureDetector(this, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
            override fun onScale(detector: ScaleGestureDetector): Boolean {
                val isSat = activeLens.cameraId == TucanaLenses.REAR_SAT.cameraId
                val minZ = if (!activeLens.isFront && activeMode != CameraMode.MP108 && activeMode != CameraMode.MACRO) 0.6f else 1.0f
                val maxZ = if (!activeLens.isFront && activeMode != CameraMode.MP108 && activeMode != CameraMode.MACRO) 50.0f else engine.getMaxDigitalZoom()
                totalZoom = (totalZoom * detector.scaleFactor).coerceIn(minZ, maxZ)

                if (isSat) {
                    engine.setZoomRatio(totalZoom)
                    refreshLensBar()
                    showStatusToast(String.format(Locale.US, "%.1f×", totalZoom))
                    return true
                }
                if (!activeLens.isFront && !isRecording &&
                    (activeMode == CameraMode.PHOTO || activeMode == CameraMode.VIDEO || activeMode == CameraMode.NIGHT)) {
                    val targetLens = selectBestZoomLens(totalZoom)
                    if (targetLens.cameraId != activeLens.cameraId) {
                        val digital = (totalZoom / targetLens.baseZoom).coerceAtLeast(1.0f)
                        switchLensSmooth(targetLens, digital)
                        showStatusToast(String.format(Locale.US, "%.1f×", totalZoom))
                        return true
                    }
                }
                val digital = (totalZoom / activeLens.baseZoom).coerceIn(1.0f, engine.getMaxDigitalZoom())
                engine.setZoomRatio(digital)
                showStatusToast(String.format(Locale.US, "%.1f×", totalZoom))
                return true
            }
        })

        viewfinder.setOnTouchListener { v, event ->
            scaleDetector.onTouchEvent(event)
            if (event.action == MotionEvent.ACTION_UP && !scaleDetector.isInProgress && event.pointerCount == 1) {
                overlay.showFocusRing(event.x, event.y)
                val nx = (event.x / v.width.coerceAtLeast(1)).coerceIn(0f, 1f)
                val ny = (event.y / v.height.coerceAtLeast(1)).coerceIn(0f, 1f)
                engine.triggerFocus(nx, ny)
                v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
            }
            true
        }

        // Flash cycles: OFF -> AUTO -> ON -> SOFT_ON -> TORCH -> SOFT_TORCH -> DUAL_TORCH
        btnFlash.setOnClickListener {
            val vals = FlashMode.values()
            flashMode = vals[(flashMode.ordinal + 1) % vals.size]
            btnFlash.setImageResource(
                when (flashMode) {
                    FlashMode.OFF -> R.drawable.ic_flash_off
                    FlashMode.AUTO -> R.drawable.ic_flash_auto
                    else -> R.drawable.ic_flash_on
                }
            )
            btnFlash.setColorFilter(
                when (flashMode) {
                    FlashMode.OFF -> ContextCompat.getColor(this, R.color.cam_text_primary)
                    FlashMode.SOFT_ON, FlashMode.SOFT_TORCH -> android.graphics.Color.parseColor("#FF9F0A")
                    FlashMode.DUAL_TORCH -> android.graphics.Color.parseColor("#FF375F")
                    else -> ContextCompat.getColor(this, R.color.cam_accent)
                }
            )
            when (flashMode) {
                FlashMode.SOFT_ON -> showStatusToast(getString(R.string.flash_soft_led))
                FlashMode.TORCH -> showStatusToast(getString(R.string.flash_torch))
                FlashMode.SOFT_TORCH -> showStatusToast(getString(R.string.flash_soft_torch))
                FlashMode.DUAL_TORCH -> showStatusToast(getString(R.string.flash_dual_torch))
                else -> {}
            }
            val showStrength = !activeLens.isFront &&
                (flashMode == FlashMode.SOFT_ON || flashMode == FlashMode.TORCH ||
                    flashMode == FlashMode.SOFT_TORCH || flashMode == FlashMode.DUAL_TORCH)
            flashStrengthPanel.visibility = if (showStrength) View.VISIBLE else View.GONE
            engine.setFlashMode(flashMode)
            it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
        }

        flashStrengthSeek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                flashStrengthPercent = 10 + progress
                txtFlashStrength.text = "${getString(R.string.flash_strength)} ${flashStrengthPercent}%"
                engine.setFlashStrength(flashStrengthPercent)
            }
            override fun onStartTrackingTouch(seekBar: SeekBar?) {}
            override fun onStopTrackingTouch(seekBar: SeekBar?) {}
        })

        btnTimer.setOnClickListener {
            timerSeconds = when (timerSeconds) {
                0 -> 3
                3 -> 10
                else -> 0
            }
            txtTimerBadge.visibility = if (timerSeconds > 0) View.VISIBLE else View.GONE
            txtTimerBadge.text = "${timerSeconds}s"
            it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
        }

        btnAspect.setOnClickListener {
            if (activeMode == CameraMode.VIDEO || activeMode == CameraMode.SLOWMO || activeMode == CameraMode.MP108) {
                return@setOnClickListener
            }
            val vals = AspectRatio.values()
            aspectRatio = vals[(aspectRatio.ordinal + 1) % vals.size]
            btnAspect.text = aspectRatio.label
            engine.setAspectRatio(aspectRatio)
            updateResolutionBadge()
            applyLockedViewfinderLayout(lastPreviewSize)
            it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
        }

        btnGrid.setOnClickListener {
            prefs.showGrid = !prefs.showGrid
            overlay.showGrid = prefs.showGrid
            btnGrid.alpha = if (prefs.showGrid) 1.0f else 0.55f
            it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
        }

        btnSettings.setOnClickListener {
            if (isRecording) return@setOnClickListener
            startActivity(Intent(this, CameraSettingsActivity::class.java))
        }

        btnResolution.setOnClickListener {
            if (activeMode == CameraMode.SLOWMO && !isRecording) {
                val speeds = SlowMoSpeed.values()
                slowMoSpeed = speeds[(slowMoSpeed.ordinal + 1) % speeds.size]
                engine.setSlowMoSpeed(slowMoSpeed)
                val targetLens = if (slowMoSpeed == SlowMoSpeed.SLOW_2X) TucanaLenses.REAR_MAIN else TucanaLenses.REAR_UW
                updateResolutionBadge()
                if (targetLens.cameraId != activeLens.cameraId) {
                    switchLensSmooth(targetLens, 1.0f)
                }
                it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
            } else if (activeMode == CameraMode.VIDEO && !isRecording && !activeLens.isFront && activeLens.supports4kVideo) {
                prefs.videoQuality = (prefs.videoQuality + 1) % 3
                updateResolutionBadge()
                openCameraIfReady(1.0f)
                it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
            } else if (activeLens.isFront && activeMode != CameraMode.VIDEO && activeMode != CameraMode.SLOWMO) {
                frontHiRes = !frontHiRes
                engine.setFrontHiRes(frontHiRes)
                updateResolutionBadge()
                it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
            }
        }

        btnBeauty.setOnClickListener {
            beautyLevel = (beautyLevel + 1) % 4
            engine.setBeautyLevel(beautyLevel)
            updateBeautyPill()
            it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
        }

        portraitSeekBar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                val fVal = 8.0f - (progress / 10.0f)
                txtApertureVal.text = String.format(Locale.US, "f/%.1f", fVal)
                engine.setPortraitAperture(fVal)
            }
            override fun onStartTrackingTouch(seekBar: SeekBar?) {}
            override fun onStopTrackingTouch(seekBar: SeekBar?) {}
        })

        shutterContainer.setOnClickListener {
            it.performHapticFeedback(HapticFeedbackConstants.CONFIRM)
            shutterInner.animate().scaleX(0.86f).scaleY(0.86f).setDuration(80).withEndAction {
                shutterInner.animate().scaleX(1f).scaleY(1f).setDuration(120).start()
            }.start()

            if (activeMode == CameraMode.VIDEO || activeMode == CameraMode.SLOWMO) {
                if (prefs.shutterSound) {
                    shutterSound.play(
                        if (isRecording) MediaActionSound.STOP_VIDEO_RECORDING else MediaActionSound.START_VIDEO_RECORDING
                    )
                }
                engine.toggleVideoRecording(deviceRotationDeg)
            } else if (timerSeconds > 0) {
                runCountdownAndCapture(timerSeconds)
            } else {
                triggerPhotoCapture()
            }
        }

        btnFlip.setOnClickListener {
            if (isRecording) return@setOnClickListener
            it.animate().rotationBy(180f).setDuration(240).start()
            it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
            if (activeLens.isFront) {
                switchLensSmooth(lastRearLens, 1.0f)
            } else {
                lastRearLens = activeLens
                if (activeMode == CameraMode.MP108 || activeMode == CameraMode.MACRO || activeMode == CameraMode.SLOWMO) {
                    activeMode = CameraMode.PHOTO
                }
                switchLensSmooth(TucanaLenses.FRONT, 1.0f)
            }
            refreshModeBar()
            updateBeautyPill()
        }

        btnVideoSnap.setOnClickListener {
            if (!isRecording) return@setOnClickListener
            // Silent haptic + visual confirmation only (never blast shutter sound into the recording mic!)
            it.performHapticFeedback(HapticFeedbackConstants.CONFIRM)
            it.animate().scaleX(0.84f).scaleY(0.84f).setDuration(70).withEndAction {
                it.animate().scaleX(1f).scaleY(1f).setDuration(110).start()
            }.start()
            shutterFlash.visibility = View.VISIBLE
            shutterFlash.alpha = 0.28f
            shutterFlash.animate().alpha(0f).setDuration(95).withEndAction {
                shutterFlash.visibility = View.GONE
            }.start()
            engine.captureVideoSnapshot(deviceRotationDeg) {
                if (viewfinder.isAvailable) viewfinder.bitmap else null
            }
        }

        btnGallery.setOnClickListener {
            val uri = lastSavedUri ?: MediaStore.Images.Media.EXTERNAL_CONTENT_URI
            val intent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, if (uri.toString().contains("video")) "video/*" else "image/*")
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            try { startActivity(intent) } catch (_: Exception) {
                Toast.makeText(this, "DCIM/OpenUI", Toast.LENGTH_SHORT).show()
            }
        }

        setupProControls()
    }

    private fun setupStudioLightBar() {
        studioLightBar.removeAllViews()
        val isEs = Locale.getDefault().language == "es"
        for (mode in StudioLightMode.values()) {
            val tv = TextView(this).apply {
                text = if (isEs) mode.labelEs else mode.labelEn
                tag = mode
                textSize = 11.5f
                gravity = Gravity.CENTER
                layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f)
                setOnClickListener {
                    studioLightMode = mode
                    engine.setStudioLightMode(mode)
                    refreshStudioLightBar()
                    it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
                }
            }
            studioLightBar.addView(tv)
        }
        refreshStudioLightBar()
    }

    private fun refreshStudioLightBar() {
        val accent = ContextCompat.getColor(this, R.color.cam_accent)
        val dim = ContextCompat.getColor(this, R.color.cam_text_secondary)
        for (i in 0 until studioLightBar.childCount) {
            val tv = studioLightBar.getChildAt(i) as TextView
            val sel = tv.tag == studioLightMode
            tv.setTextColor(if (sel) accent else dim)
            tv.setTypeface(null, if (sel) android.graphics.Typeface.BOLD else android.graphics.Typeface.NORMAL)
        }
    }

    private fun updateBeautyPill() {
        val show = activeLens.isFront && (activeMode == CameraMode.PHOTO || activeMode == CameraMode.PORTRAIT)
        btnBeauty.visibility = if (show) View.VISIBLE else View.GONE
        btnBeauty.text = when (beautyLevel) {
            1 -> getString(R.string.beauty_soft)
            2 -> getString(R.string.beauty_med)
            3 -> getString(R.string.beauty_high)
            else -> getString(R.string.beauty_off)
        }
        btnBeauty.setTextColor(
            ContextCompat.getColor(this, if (beautyLevel > 0) R.color.cam_accent else R.color.cam_text_primary)
        )
    }

    private fun selectBestZoomLens(z: Float): LensInfo {
        return when {
            z < 0.95f -> availableZoomLenses.find { it.cameraId == TucanaLenses.REAR_UW.cameraId } ?: TucanaLenses.REAR_MAIN
            z < 1.95f -> TucanaLenses.REAR_MAIN
            z < 4.90f -> availableZoomLenses.find { it.cameraId == TucanaLenses.REAR_TELE2X.cameraId } ?: TucanaLenses.REAR_MAIN
            else -> availableZoomLenses.find { it.cameraId == TucanaLenses.REAR_TELE5X.cameraId } ?: TucanaLenses.REAR_MAIN
        }
    }

    private fun switchLensSmooth(newLens: LensInfo, digitalZoom: Float) {
        val oldZoom = activeLens.baseZoom
        val newZoom = newLens.baseZoom * digitalZoom
        if (viewfinder.isAvailable) {
            val bmp = viewfinder.bitmap
            if (bmp != null) {
                transitionSnapshot.animate().cancel()
                transitionSnapshot.layoutParams = viewfinder.layoutParams
                transitionSnapshot.setImageBitmap(bmp)
                transitionSnapshot.scaleX = 1f
                transitionSnapshot.scaleY = 1f
                transitionSnapshot.alpha = 1f
                transitionSnapshot.visibility = View.VISIBLE
                if (!newLens.isFront && !activeLens.isFront && newLens.cameraId != activeLens.cameraId) {
                    val targetScale = if (newZoom > oldZoom) 1.24f else 0.86f
                    transitionSnapshot.animate()
                        .scaleX(targetScale)
                        .scaleY(targetScale)
                        .setDuration(180)
                        .start()
                }
            }
        }
        activeLens = newLens
        if (!newLens.isFront && newLens.cameraId != TucanaLenses.REAR_MACRO.cameraId) {
            lastRearLens = newLens
        }
        totalZoom = newLens.baseZoom * digitalZoom
        refreshLensBar()
        updateResolutionBadge()
        updateBeautyPill()
        openCameraIfReady(digitalZoom)
    }

    private fun setupProControls() {
        proTabIso.setOnClickListener { selectProParam(ProParam.ISO) }
        proTabShutter.setOnClickListener { selectProParam(ProParam.SHUTTER) }
        proTabWb.setOnClickListener { selectProParam(ProParam.WB) }
        proTabFocus.setOnClickListener { selectProParam(ProParam.FOCUS) }
        proBtnRaw.setOnClickListener {
            if (!activeLens.supportsRaw) {
                Toast.makeText(this, "RAW not supported on this lens", Toast.LENGTH_SHORT).show()
                return@setOnClickListener
            }
            proSettings = proSettings.copy(saveRaw = !proSettings.saveRaw)
            proBtnRaw.text = if (proSettings.saveRaw) getString(R.string.pro_raw) else getString(R.string.pro_jpg)
            proBtnRaw.setTextColor(
                ContextCompat.getColor(
                    this,
                    if (proSettings.saveRaw) R.color.cam_accent else R.color.cam_text_secondary
                )
            )
            engine.setProSettings(proSettings)
        }

        proSeekBar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                if (!fromUser) return
                when (activeProParam) {
                    ProParam.ISO -> {
                        if (progress == 0) {
                            proSettings = proSettings.copy(iso = null)
                            proTabIso.text = "ISO AUTO"
                        } else {
                            val r = engine.getIsoRange()
                            val iso = r.lower + ((r.upper - r.lower) * progress / 100)
                            val rounded = ((iso + 25) / 50) * 50
                            proSettings = proSettings.copy(iso = rounded)
                            proTabIso.text = "ISO $rounded"
                        }
                    }
                    ProParam.SHUTTER -> {
                        if (progress == 0) {
                            proSettings = proSettings.copy(exposureNs = null)
                            proTabShutter.text = "S AUTO"
                        } else {
                            val minLog = kotlin.math.ln(250_000.0)
                            val maxLog = kotlin.math.ln(2_000_000_000.0)
                            val ns = kotlin.math.exp(minLog + (maxLog - minLog) * (progress / 100.0)).toLong()
                            val r = engine.getExposureRangeNs()
                            val clamped = ns.coerceIn(r.lower, r.upper)
                            proSettings = proSettings.copy(exposureNs = clamped)
                            proTabShutter.text = if (clamped >= 500_000_000L) {
                                String.format(Locale.US, "%.1fs", clamped / 1e9)
                            } else {
                                "1/${(1_000_000_000L / clamped).coerceAtLeast(1)}"
                            }
                        }
                    }
                    ProParam.WB -> {
                        val idx = (progress * (wbModes.size - 1)) / 100
                        val (mode, label) = wbModes[idx]
                        proSettings = proSettings.copy(awbMode = mode)
                        proTabWb.text = "WB $label"
                    }
                    ProParam.FOCUS -> {
                        if (progress == 0) {
                            proSettings = proSettings.copy(focusDistance = null)
                            proTabFocus.text = "AF"
                        } else {
                            val d = engine.getMinFocusDistance() * (progress / 100f)
                            proSettings = proSettings.copy(focusDistance = d)
                            proTabFocus.text = String.format(Locale.US, "MF %.1f", d)
                        }
                    }
                }
                engine.setProSettings(proSettings)
            }
            override fun onStartTrackingTouch(seekBar: SeekBar?) {}
            override fun onStopTrackingTouch(seekBar: SeekBar?) {}
        })
    }

    private fun selectProParam(param: ProParam) {
        activeProParam = param
        val accent = ContextCompat.getColor(this, R.color.cam_accent)
        val dim = ContextCompat.getColor(this, R.color.cam_text_secondary)
        proTabIso.setTextColor(if (param == ProParam.ISO) accent else dim)
        proTabShutter.setTextColor(if (param == ProParam.SHUTTER) accent else dim)
        proTabWb.setTextColor(if (param == ProParam.WB) accent else dim)
        proTabFocus.setTextColor(if (param == ProParam.FOCUS) accent else dim)
        proSeekBar.progress = when (param) {
            ProParam.ISO -> if (proSettings.iso == null) 0 else 40
            ProParam.SHUTTER -> if (proSettings.exposureNs == null) 0 else 50
            ProParam.WB -> wbModes.indexOfFirst { it.first == proSettings.awbMode }.coerceAtLeast(0) * 25
            ProParam.FOCUS -> if (proSettings.focusDistance == null) 0 else 50
        }
    }

    private fun setupModeBar() {
        modeBar.removeAllViews()
        val modes = mutableListOf(
            CameraMode.PRO to getString(R.string.mode_pro),
            CameraMode.NIGHT to getString(R.string.mode_night),
            CameraMode.PORTRAIT to getString(R.string.mode_portrait),
            CameraMode.PHOTO to getString(R.string.mode_photo),
            CameraMode.MP108 to getString(R.string.mode_108mp),
            CameraMode.VIDEO to getString(R.string.mode_video),
            CameraMode.SLOWMO to getString(R.string.mode_slowmo),
        )
        if (engine.hasMacroLens()) {
            modes.add(CameraMode.MACRO to getString(R.string.mode_macro))
        }
        for ((mode, label) in modes) {
            val tv = TextView(this).apply {
                text = label
                tag = mode
                textSize = 13f
                setPadding(22, 8, 22, 8)
                setOnClickListener {
                    if (isRecording || activeMode == mode) return@setOnClickListener
                    switchMode(mode)
                    it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
                }
            }
            modeBar.addView(tv)
        }
        refreshModeBar()
    }

    private fun switchMode(mode: CameraMode) {
        activeMode = mode
        val targetLens = when (mode) {
            CameraMode.PHOTO -> {
                if (activeLens.isFront) activeLens
                else if (activeLens.cameraId == TucanaLenses.REAR_MACRO.cameraId) lastRearLens
                else activeLens
            }
            CameraMode.MP108 -> TucanaLenses.REAR_MAIN
            CameraMode.SLOWMO -> {
                engine.setSlowMoSpeed(slowMoSpeed)
                if (slowMoSpeed == SlowMoSpeed.SLOW_2X) TucanaLenses.REAR_MAIN else TucanaLenses.REAR_UW
            }
            CameraMode.MACRO -> {
                showStatusToast(getString(R.string.macro_hint))
                TucanaLenses.REAR_MACRO
            }
            CameraMode.PORTRAIT -> {
                if (activeLens.isFront) activeLens
                else availableZoomLenses.find { it.cameraId == TucanaLenses.REAR_TELE2X.cameraId } ?: TucanaLenses.REAR_MAIN
            }
            else -> {
                if (activeLens.cameraId == TucanaLenses.REAR_MACRO.cameraId) lastRearLens else activeLens
            }
        }
        refreshModeBar()
        switchLensSmooth(targetLens, 1.0f)
    }

    private fun refreshModeBar() {
        val accent = ContextCompat.getColor(this, R.color.cam_accent)
        val dim = ContextCompat.getColor(this, R.color.cam_text_secondary)
        for (i in 0 until modeBar.childCount) {
            val tv = modeBar.getChildAt(i) as TextView
            val isSelected = tv.tag == activeMode
            tv.setTextColor(if (isSelected) accent else dim)
            tv.setTypeface(null, if (isSelected) android.graphics.Typeface.BOLD else android.graphics.Typeface.NORMAL)
        }
        proPanel.visibility = if (activeMode == CameraMode.PRO) View.VISIBLE else View.GONE
        portraitPanel.visibility = if (activeMode == CameraMode.PORTRAIT) View.VISIBLE else View.GONE
        btnAspect.visibility = if (activeMode == CameraMode.VIDEO || activeMode == CameraMode.SLOWMO || activeMode == CameraMode.MP108) {
            View.GONE
        } else {
            View.VISIBLE
        }
        shutterInner.setBackgroundResource(
            when {
                isRecording -> R.drawable.bg_shutter_stop
                activeMode == CameraMode.VIDEO || activeMode == CameraMode.SLOWMO -> R.drawable.bg_shutter_video
                else -> R.drawable.bg_shutter_photo
            }
        )
        btnFlip.visibility = if (isRecording) View.GONE else View.VISIBLE
        btnVideoSnap.visibility = if (isRecording) View.VISIBLE else View.GONE
        updateBeautyPill()
    }

    private fun refreshLensBar() {
        lensBar.removeAllViews()
        if (activeLens.isFront || activeMode == CameraMode.MP108 || activeMode == CameraMode.MACRO || activeMode == CameraMode.SLOWMO) {
            lensBar.visibility = View.GONE
            return
        }
        lensBar.visibility = View.VISIBLE
        val lenses = if (activeMode == CameraMode.PORTRAIT) {
            availableZoomLenses.filter { it.cameraId == "0" || it.cameraId == "2" }
        } else {
            availableZoomLenses
        }
        val isSat = activeLens.cameraId == TucanaLenses.REAR_SAT.cameraId
        for (lens in lenses) {
            val selected = if (isSat) {
                when (lens.cameraId) {
                    TucanaLenses.REAR_UW.cameraId -> totalZoom < 0.95f
                    TucanaLenses.REAR_MAIN.cameraId -> totalZoom in 0.95f..1.94f
                    TucanaLenses.REAR_TELE2X.cameraId -> totalZoom in 1.95f..4.89f
                    TucanaLenses.REAR_TELE5X.cameraId -> totalZoom >= 4.90f
                    else -> false
                }
            } else {
                lens.cameraId == activeLens.cameraId
            }
            val tv = TextView(this).apply {
                text = lens.label
                textSize = 12f
                gravity = Gravity.CENTER
                setTextColor(
                    ContextCompat.getColor(
                        this@CameraActivity,
                        if (selected) R.color.cam_accent else R.color.cam_text_primary
                    )
                )
                setTypeface(null, if (selected) android.graphics.Typeface.BOLD else android.graphics.Typeface.NORMAL)
                if (selected) setBackgroundResource(R.drawable.bg_lens_selected)
                val sizePx = (34 * resources.displayMetrics.density).toInt()
                layoutParams = LinearLayout.LayoutParams(sizePx, sizePx).apply {
                    marginStart = 4
                    marginEnd = 4
                }
                setOnClickListener {
                    if (isRecording) return@setOnClickListener
                    it.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
                    if (isSat) {
                        totalZoom = lens.baseZoom
                        engine.setZoomRatio(totalZoom)
                        refreshLensBar()
                        updateResolutionBadge()
                    } else if (activeLens.cameraId != lens.cameraId) {
                        switchLensSmooth(lens, 1.0f)
                    }
                }
            }
            lensBar.addView(tv)
        }
    }

    private fun updateResolutionBadge() {
        btnResolution.text = when {
            activeMode == CameraMode.SLOWMO -> slowMoSpeed.label
            activeMode == CameraMode.VIDEO -> {
                val can4k = !activeLens.isFront && activeLens.supports4kVideo
                when {
                    prefs.videoQuality == 0 && can4k -> getString(R.string.video_4k)
                    prefs.videoQuality == 1 && !activeLens.isFront -> getString(R.string.video_1080p60)
                    else -> getString(R.string.video_1080p)
                }
            }
            activeMode == CameraMode.MP108 -> "108 MP"
            activeMode == CameraMode.MACRO -> "2 MP"
            activeMode == CameraMode.NIGHT -> "NIGHT"
            activeLens.isFront -> {
                val baseSize = if (frontHiRes) TucanaLenses.FRONT.hiResPhotoSize!! else TucanaLenses.FRONT.defaultPhotoSize
                "${computeCroppedMp(baseSize)} MP"
            }
            else -> {
                val baseSize = if (activeLens.cameraId == TucanaLenses.REAR_SAT.cameraId) {
                    selectBestZoomLens(totalZoom).defaultPhotoSize
                } else {
                    activeLens.defaultPhotoSize
                }
                "${computeCroppedMp(baseSize)} MP"
            }
        }
    }

    private fun computeCroppedMp(baseSize: Size): Int {
        // baseSize is landscape (w > h); portrait crop ratio is aspectRatio.ratioW / aspectRatio.ratioH
        val portraitW = baseSize.height.toDouble()
        val portraitH = baseSize.width.toDouble()
        if (aspectRatio == AspectRatio.RATIO_4_3) {
            return kotlin.math.round((portraitW * portraitH) / 1e6).toInt().coerceAtLeast(1)
        }
        val targetRatio = aspectRatio.ratioW.toDouble() / aspectRatio.ratioH.toDouble()
        val curRatio = portraitW / portraitH
        val croppedPixels = if (curRatio > targetRatio) {
            portraitH * (portraitH * targetRatio)
        } else {
            portraitW * (portraitW / targetRatio)
        }
        return kotlin.math.round(croppedPixels / 1e6).toInt().coerceAtLeast(1)
    }

    /**
     * Locks TextureView bounds to the chosen aspect ratio (4:3, 16:9, 1:1, FULL) so switching
     * between lenses NEVER jumps/resizes the viewfinder frame, and center-crops the buffer cleanly.
     */
    private fun applyLockedViewfinderLayout(previewSize: Size) {
        val root = findViewById<FrameLayout>(R.id.rootContainer)
        val screenW = root.width.takeIf { it > 0 } ?: resources.displayMetrics.widthPixels
        val screenH = root.height.takeIf { it > 0 } ?: resources.displayMetrics.heightPixels

        val targetRatio = when {
            activeMode == CameraMode.VIDEO || activeMode == CameraMode.SLOWMO -> 9f / 16f
            activeMode == CameraMode.MP108 -> 3f / 4f
            else -> aspectRatio.ratioW / aspectRatio.ratioH
        }
        val targetW = screenW
        val targetH = if (aspectRatio == AspectRatio.RATIO_FULL && activeMode != CameraMode.VIDEO && activeMode != CameraMode.SLOWMO && activeMode != CameraMode.MP108) {
            screenH
        } else {
            (screenW / targetRatio).toInt().coerceAtMost(screenH)
        }

        val lp = (viewfinder.layoutParams as FrameLayout.LayoutParams).apply {
            width = targetW
            height = targetH
            gravity = Gravity.CENTER
        }
        viewfinder.layoutParams = lp
        overlay.layoutParams = FrameLayout.LayoutParams(targetW, targetH, Gravity.CENTER)

        // Center-crop preview buffer inside locked targetW x targetH
        val bufPortraitW = previewSize.height.toFloat()
        val bufPortraitH = previewSize.width.toFloat()
        val scale = maxOf(targetW / bufPortraitW, targetH / bufPortraitH)
        val scaledW = bufPortraitW * scale
        val scaledH = bufPortraitH * scale

        val matrix = Matrix()
        matrix.setScale(scaledW / targetW, scaledH / targetH, targetW / 2f, targetH / 2f)
        viewfinder.setTransform(matrix)
    }

    private fun runCountdownAndCapture(seconds: Int) {
        txtCountdown.visibility = View.VISIBLE
        fun tick(rem: Int) {
            if (rem <= 0) {
                txtCountdown.visibility = View.GONE
                triggerPhotoCapture()
            } else {
                txtCountdown.text = rem.toString()
                uiHandler.postDelayed({ tick(rem - 1) }, 1000)
            }
        }
        tick(seconds)
    }

    private fun triggerPhotoCapture() {
        if (prefs.shutterSound) shutterSound.play(MediaActionSound.SHUTTER_CLICK)
        shutterFlash.visibility = View.VISIBLE
        shutterFlash.alpha = 0.65f
        shutterFlash.animate().alpha(0f).setDuration(140).withEndAction {
            shutterFlash.visibility = View.GONE
        }.start()
        when (activeMode) {
            CameraMode.MP108 -> showStatusToast(getString(R.string.capture_108mp_hint))
            CameraMode.NIGHT -> showStatusToast(getString(R.string.capture_night_hint))
            else -> {}
        }
        engine.capturePhoto(deviceRotationDeg)
    }

    private fun showStatusToast(text: String) {
        txtStatusPill.text = text
        txtStatusPill.visibility = View.VISIBLE
        uiHandler.removeCallbacks(hideStatusRunnable)
        uiHandler.postDelayed(hideStatusRunnable, 1600)
    }

    private val hideStatusRunnable = Runnable {
        if (!isRecording) txtStatusPill.visibility = View.GONE
    }

    private val recordingTimerRunnable = object : Runnable {
        override fun run() {
            if (!isRecording) return
            val now = SystemClock.elapsedRealtime()
            val elapsedSec = ((now - recordStartMs) / 1000).toInt()
            val baseTimer = String.format(Locale.US, "● %02d:%02d", elapsedSec / 60, elapsedSec % 60)
            val snapInfo = videoSnapToastLabel?.takeIf { now < videoSnapToastUntilMs }
            txtStatusPill.text = if (snapInfo != null) "$baseTimer · $snapInfo" else baseTimer
            uiHandler.postDelayed(this, 500)
        }
    }

    override fun onResume() {
        super.onResume()
        orientationListener.enable()
        overlay.showGrid = prefs.showGrid
        btnGrid.alpha = if (prefs.showGrid) 1.0f else 0.55f

        if (!hasPermissions()) {
            ActivityCompat.requestPermissions(this, REQUIRED_PERMISSIONS, REQ_PERMISSIONS)
            return
        }
        availableZoomLenses = engine.getAvailableMainZoomLenses()
        refreshLensBar()
        refreshModeBar()
        updateResolutionBadge()
        updateBeautyPill()

        if (viewfinder.isAvailable) {
            openCameraIfReady(1.0f)
        } else {
            viewfinder.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                override fun onSurfaceTextureAvailable(surface: SurfaceTexture, w: Int, h: Int) {
                    openCameraIfReady(1.0f)
                }
                override fun onSurfaceTextureSizeChanged(surface: SurfaceTexture, w: Int, h: Int) {}
                override fun onSurfaceTextureDestroyed(surface: SurfaceTexture): Boolean = true
                override fun onSurfaceTextureUpdated(surface: SurfaceTexture) {}
            }
        }
    }

    override fun onPause() {
        orientationListener.disable()
        engine.close()
        super.onPause()
    }

    override fun onDestroy() {
        shutterSound.release()
        engine.shutdown()
        thumbExecutor.shutdown()
        super.onDestroy()
    }

    private fun openCameraIfReady(digitalZoom: Float = 1.0f) {
        val tex = viewfinder.surfaceTexture ?: return
        engine.open(tex, activeLens, activeMode, digitalZoom)
    }

    private fun hasPermissions(): Boolean = REQUIRED_PERMISSIONS.all {
        ContextCompat.checkSelfPermission(this, it) == PackageManager.PERMISSION_GRANTED
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_PERMISSIONS && grantResults.all { it == PackageManager.PERMISSION_GRANTED }) {
            onResume()
        } else {
            Toast.makeText(this, R.string.camera_permission_needed, Toast.LENGTH_LONG).show()
        }
    }

    // ---- CameraEngine.Listener ----

    override fun onPreviewReady(previewSize: Size, sensorOrientation: Int, isFront: Boolean) {
        lastPreviewSize = previewSize
        uiHandler.post { applyLockedViewfinderLayout(previewSize) }
    }

    override fun onFirstFrameReady() {
        uiHandler.post {
            if (transitionSnapshot.visibility == View.VISIBLE) {
                transitionSnapshot.animate().alpha(0f).setDuration(110).withEndAction {
                    transitionSnapshot.visibility = View.GONE
                    transitionSnapshot.setImageDrawable(null)
                }.start()
            }
        }
    }

    override fun onFocusLocked(locked: Boolean) {
        uiHandler.post {
            overlay.setFocusLocked(locked)
            if (locked) viewfinder.performHapticFeedback(HapticFeedbackConstants.CONFIRM)
        }
    }

    override fun onPhotoSaved(uri: Uri, label: String) {
        lastSavedUri = uri
        uiHandler.post {
            if (isRecording) {
                videoSnapToastLabel = "${getString(R.string.capture_saved)} ($label)"
                videoSnapToastUntilMs = SystemClock.elapsedRealtime() + 1400L
            } else {
                showStatusToast("${getString(R.string.capture_saved)} · $label")
            }
            loadThumbFromUri(uri)
        }
    }

    override fun onVideoStateChanged(recording: Boolean, savedUri: Uri?) {
        uiHandler.post {
            isRecording = recording
            if (recording) {
                recordStartMs = SystemClock.elapsedRealtime()
                videoSnapToastLabel = null
                videoSnapToastUntilMs = 0L
                txtStatusPill.visibility = View.VISIBLE
                uiHandler.post(recordingTimerRunnable)
            } else {
                uiHandler.removeCallbacks(recordingTimerRunnable)
                videoSnapToastLabel = null
                videoSnapToastUntilMs = 0L
                if (savedUri != null) {
                    lastSavedUri = savedUri
                    showStatusToast(getString(R.string.capture_saved))
                } else {
                    txtStatusPill.visibility = View.GONE
                }
            }
            refreshModeBar()
        }
    }

    override fun onError(message: String) {
        uiHandler.post {
            Toast.makeText(this, "${getString(R.string.camera_error)}: $message", Toast.LENGTH_SHORT).show()
        }
    }

    private fun loadLatestGalleryThumb() {
        val projection = arrayOf(MediaStore.Images.Media._ID)
        try {
            contentResolver.query(
                MediaStore.Images.Media.EXTERNAL_CONTENT_URI,
                projection,
                null,
                null,
                "${MediaStore.Images.Media.DATE_ADDED} DESC"
            )?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val id = cursor.getLong(0)
                    val uri = Uri.withAppendedPath(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, id.toString())
                    lastSavedUri = uri
                    loadThumbFromUri(uri)
                }
            }
        } catch (_: Exception) {}
    }

    private fun loadThumbFromUri(uri: Uri) {
        if (isDestroyed) return
        thumbExecutor.execute {
            val bmp = try {
                contentResolver.loadThumbnail(uri, Size(256, 256), null)
            } catch (_: Exception) {
                return@execute
            }
            uiHandler.post { btnGallery.setImageBitmap(bmp) }
        }
    }
}
