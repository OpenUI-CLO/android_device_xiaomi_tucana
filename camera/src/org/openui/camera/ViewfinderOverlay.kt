// Copyright (C) 2026 The OpenUI Project
// SPDX-License-Identifier: Apache-2.0

package org.openui.camera

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.util.AttributeSet
import android.view.View
import android.view.animation.DecelerateInterpolator

class ViewfinderOverlay @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
) : View(context, attrs) {

    var showGrid: Boolean = false
        set(value) {
            field = value
            invalidate()
        }

    private val gridPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.argb(90, 255, 255, 255)
        strokeWidth = 1.5f
    }

    private val focusPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.parseColor("#FFD60A")
        style = Paint.Style.STROKE
        strokeWidth = 4.5f
    }

    private var focusX = -1f
    private var focusY = -1f
    private var focusRadius = 0f
    private var focusAlpha = 0
    private var animator: ValueAnimator? = null

    fun showFocusRing(x: Float, y: Float) {
        focusX = x
        focusY = y
        focusPaint.color = Color.parseColor("#FFD60A")
        animator?.cancel()
        animator = ValueAnimator.ofFloat(1.38f, 1.0f).apply {
            duration = 220
            interpolator = DecelerateInterpolator()
            addUpdateListener {
                focusRadius = 70f * (it.animatedValue as Float)
                focusAlpha = 255
                invalidate()
            }
            start()
        }
        removeCallbacks(hideRunnable)
        postDelayed(hideRunnable, 2200)
    }

    fun setFocusLocked(locked: Boolean) {
        if (focusAlpha <= 0) return
        focusPaint.color = if (locked) Color.parseColor("#34C759") else Color.parseColor("#FFD60A")
        invalidate()
        removeCallbacks(hideRunnable)
        postDelayed(hideRunnable, 1200)
    }

    private val hideRunnable = Runnable {
        focusAlpha = 0
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (showGrid) {
            val w = width.toFloat()
            val h = height.toFloat()
            canvas.drawLine(w / 3f, 0f, w / 3f, h, gridPaint)
            canvas.drawLine(2f * w / 3f, 0f, 2f * w / 3f, h, gridPaint)
            canvas.drawLine(0f, h / 3f, w, h / 3f, gridPaint)
            canvas.drawLine(0f, 2f * h / 3f, w, 2f * h / 3f, gridPaint)
        }
        if (focusAlpha > 0 && focusX >= 0f && focusY >= 0f) {
            focusPaint.alpha = focusAlpha
            canvas.drawCircle(focusX, focusY, focusRadius, focusPaint)
        }
    }
}
