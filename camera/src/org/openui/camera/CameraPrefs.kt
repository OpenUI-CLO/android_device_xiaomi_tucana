// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.app.ActivityManager
import android.content.Context
import android.content.SharedPreferences

class CameraPrefs(context: Context) {
    private val prefs: SharedPreferences =
        context.getSharedPreferences("openui_camera_prefs", Context.MODE_PRIVATE)

    val isProModel: Boolean = run {
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
        val mi = ActivityManager.MemoryInfo()
        am.getMemoryInfo(mi)
        // Mi Note 10 Pro has 8 GB RAM (7.x GiB); Mi Note 10 has 6 GB RAM
        mi.totalMem > 6_800_000_000L
    }

    val defaultDeviceLabel: String
        get() = if (isProModel) "MI NOTE 10 PRO" else "MI NOTE 10"

    var watermarkDevice: Boolean
        get() = prefs.getBoolean("watermark_device", false)
        set(v) = prefs.edit().putBoolean("watermark_device", v).apply()

    var watermarkTimestamp: Boolean
        get() = prefs.getBoolean("watermark_timestamp", false)
        set(v) = prefs.edit().putBoolean("watermark_timestamp", v).apply()

    var watermarkCustomText: String
        get() = prefs.getString("watermark_custom", "") ?: ""
        set(v) = prefs.edit().putString("watermark_custom", v.trim()).apply()

    // 0 = 4K 30, 1 = 1080p 60, 2 = 1080p 30
    var videoQuality: Int
        get() = prefs.getInt("video_quality", 0)
        set(v) = prefs.edit().putInt("video_quality", v).apply()

    var useHevc: Boolean
        get() = prefs.getBoolean("video_hevc", false)
        set(v) = prefs.edit().putBoolean("video_hevc", v).apply()

    var videoStabilization: Boolean
        get() = prefs.getBoolean("video_stabilization", true)
        set(v) = prefs.edit().putBoolean("video_stabilization", v).apply()

    var mirrorFront: Boolean
        get() = prefs.getBoolean("mirror_front", true)
        set(v) = prefs.edit().putBoolean("mirror_front", v).apply()

    var showGrid: Boolean
        get() = prefs.getBoolean("show_grid", false)
        set(v) = prefs.edit().putBoolean("show_grid", v).apply()

    var shutterSound: Boolean
        get() = prefs.getBoolean("shutter_sound", true)
        set(v) = prefs.edit().putBoolean("shutter_sound", v).apply()

    var jpegQuality: Int
        get() = prefs.getInt("jpeg_quality", 96)
        set(v) = prefs.edit().putInt("jpeg_quality", v).apply()

    // 0 = OpenUI Burial (balanced), 1 = Natural, 2 = Vivid
    var imageProfile: Int
        get() = prefs.getInt("image_profile", 0)
        set(v) = prefs.edit().putInt("image_profile", v).apply()
}
