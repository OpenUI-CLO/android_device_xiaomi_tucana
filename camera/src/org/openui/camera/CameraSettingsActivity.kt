// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.os.Bundle
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.Switch
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity

class CameraSettingsActivity : AppCompatActivity() {

    private lateinit var prefs: CameraPrefs
    private lateinit var etCustom: EditText

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_camera_settings)
        prefs = CameraPrefs(this)

        findViewById<TextView>(R.id.btnBack).setOnClickListener { finish() }

        val swWmDev = findViewById<Switch>(R.id.swWatermarkDevice)
        val swWmTime = findViewById<Switch>(R.id.swWatermarkTime)
        etCustom = findViewById(R.id.etWatermarkCustom)
        val rowVideoQuality = findViewById<LinearLayout>(R.id.rowVideoQuality)
        val txtVideoQualityVal = findViewById<TextView>(R.id.txtVideoQualityVal)
        val rowImageProfile = findViewById<LinearLayout>(R.id.rowImageProfile)
        val txtImageProfileVal = findViewById<TextView>(R.id.txtImageProfileVal)
        val swHevc = findViewById<Switch>(R.id.swHevc)
        val swStab = findViewById<Switch>(R.id.swVideoStab)
        val swMirror = findViewById<Switch>(R.id.swMirrorFront)
        val swGrid = findViewById<Switch>(R.id.swGrid)
        val swSound = findViewById<Switch>(R.id.swShutterSound)

        swWmDev.text = "${getString(R.string.settings_watermark_device)} (${prefs.defaultDeviceLabel})"
        swWmDev.isChecked = prefs.watermarkDevice
        swWmTime.isChecked = prefs.watermarkTimestamp
        etCustom.setText(prefs.watermarkCustomText)
        swHevc.isChecked = prefs.useHevc
        swStab.isChecked = prefs.videoStabilization
        swMirror.isChecked = prefs.mirrorFront
        swGrid.isChecked = prefs.showGrid
        swSound.isChecked = prefs.shutterSound

        fun updateQualityLabel() {
            txtVideoQualityVal.text = when (prefs.videoQuality) {
                0 -> "4K 30 fps"
                1 -> "1080p 60 fps"
                else -> "1080p 30 fps"
            }
        }
        updateQualityLabel()

        fun updateProfileLabel() {
            txtImageProfileVal.text = when (prefs.imageProfile) {
                0 -> "OpenUI Burial"
                1 -> "Natural"
                else -> "Vivid"
            }
        }
        updateProfileLabel()

        swWmDev.setOnCheckedChangeListener { _, checked -> prefs.watermarkDevice = checked }
        swWmTime.setOnCheckedChangeListener { _, checked -> prefs.watermarkTimestamp = checked }
        rowVideoQuality.setOnClickListener {
            prefs.videoQuality = (prefs.videoQuality + 1) % 3
            updateQualityLabel()
        }
        rowImageProfile.setOnClickListener {
            prefs.imageProfile = (prefs.imageProfile + 1) % 3
            updateProfileLabel()
        }
        swHevc.setOnCheckedChangeListener { _, checked -> prefs.useHevc = checked }
        swStab.setOnCheckedChangeListener { _, checked -> prefs.videoStabilization = checked }
        swMirror.setOnCheckedChangeListener { _, checked -> prefs.mirrorFront = checked }
        swGrid.setOnCheckedChangeListener { _, checked -> prefs.showGrid = checked }
        swSound.setOnCheckedChangeListener { _, checked -> prefs.shutterSound = checked }
    }

    override fun onPause() {
        prefs.watermarkCustomText = etCustom.text?.toString() ?: ""
        super.onPause()
    }
}
