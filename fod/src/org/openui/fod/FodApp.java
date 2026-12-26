/*
 * Copyright (C) 2026 The OpenUI Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package org.openui.fod;

import android.app.Application;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.hardware.display.BrightnessInfo;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Log;
import android.view.Choreographer;
import android.view.Display;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import vendor.openui.fod.IFodIllumination;
import vendor.openui.fod.IFodIlluminationCallback;

public class FodApp extends Application {
    private static final String TAG = "OpenUIFod";
    private static final String FOD_SERVICE =
            "vendor.openui.fod.IFodIllumination/default";

    private final Handler mMainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService mBgExecutor = Executors.newSingleThreadExecutor();
    private final Object mHalLock = new Object();

    // Factory FOD dim-scrim LUT (panel backlight 0..2047 -> scrim alpha 0..255).
    private static final int[][] DIM_LUT = {
        {   0, 0xFF}, {   4, 0xEB}, {   8, 0xEA}, {  12, 0xE9},
        {  13, 0xE8}, {  20, 0xE5}, {  24, 0xE3}, {  30, 0xE0},
        {  68, 0xD0}, { 133, 0xC0}, { 218, 0xB0}, { 328, 0xA0},
        { 486, 0x90}, { 642, 0x80}, { 832, 0x70}, {1043, 0x60},
        {1267, 0x50}, {1500, 0x40}, {1770, 0x30}, {2000, 0x24},
        {2047, 0x21},
    };

    private IFodIllumination mHal;
    private FodOverlayView mOverlayView;
    private WindowManager mWindowManager;
    private DisplayManager mDisplayManager;
    private boolean mOverlayAttached = false;
    private boolean mVisible = false;
    private long mRequestGen = 0;
    private int mLastDisplayState = Display.STATE_ON;
    private long mLastWakeFromOffMs = 0;
    private long mLastWakeFromSuspendMs = 0;

    private final DisplayManager.DisplayListener mDisplayListener =
            new DisplayManager.DisplayListener() {
                @Override
                public void onDisplayAdded(int displayId) {}

                @Override
                public void onDisplayRemoved(int displayId) {}

                @Override
                public void onDisplayChanged(int displayId) {
                    if (displayId != Display.DEFAULT_DISPLAY) return;
                    int st = getDisplayState();
                    if (st != mLastDisplayState) {
                        long now = SystemClock.uptimeMillis();
                        if (mLastDisplayState == Display.STATE_OFF && st != Display.STATE_OFF) {
                            mLastWakeFromOffMs = now;
                            mLastWakeFromSuspendMs = now;
                        } else if (mLastDisplayState == Display.STATE_DOZE_SUSPEND
                                && (st == Display.STATE_ON || st == Display.STATE_DOZE)) {
                            mLastWakeFromSuspendMs = now;
                        }
                        mLastDisplayState = st;
                    }
                }
            };

    private final IFodIlluminationCallback.Stub mCallback =
            new IFodIlluminationCallback.Stub() {
                @Override
                public void onIlluminationRequested(boolean enable, int x, int y, int radius) {
                    mMainHandler.post(() -> handleIlluminationRequest(enable, x, y, radius));
                }

                @Override
                public int getInterfaceVersion() {
                    return IFodIlluminationCallback.VERSION;
                }

                @Override
                public String getInterfaceHash() {
                    return IFodIlluminationCallback.HASH;
                }
            };

    @Override
    public void onCreate() {
        super.onCreate();
        mWindowManager = getSystemService(WindowManager.class);
        mDisplayManager = getSystemService(DisplayManager.class);
        if (mDisplayManager != null) {
            mLastDisplayState = getDisplayState();
            mDisplayManager.registerDisplayListener(mDisplayListener, mMainHandler);
        }
        mOverlayView = new FodOverlayView(this);
        attachOverlay();
        Thread connectThread = new Thread(this::connectLoop, "OpenUIFodConnect");
        connectThread.setDaemon(true);
        connectThread.start();
        Log.i(TAG, "OpenUIFod started");
    }

    private void attachOverlay() {
        if (mOverlayAttached || mWindowManager == null) {
            return;
        }
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.TYPE_SECURE_SYSTEM_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                        | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                        | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.LEFT;
        lp.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        lp.privateFlags |= WindowManager.LayoutParams.PRIVATE_FLAG_TRUSTED_OVERLAY;
        lp.setTitle("OpenUIFodIllumination");
        mOverlayView.setVisibility(View.GONE);
        try {
            mWindowManager.addView(mOverlayView, lp);
            mOverlayAttached = true;
        } catch (RuntimeException e) {
            Log.e(TAG, "Failed to attach FOD overlay view", e);
        }
    }

    private void connectLoop() {
        while (true) {
            try {
                IBinder binder = ServiceManager.waitForDeclaredService(FOD_SERVICE);
                if (binder == null) {
                    Thread.sleep(1000);
                    continue;
                }
                IFodIllumination hal = IFodIllumination.Stub.asInterface(binder);
                if (hal == null) {
                    Thread.sleep(1000);
                    continue;
                }
                final Object deathLock = new Object();
                final boolean[] dead = {false};
                binder.linkToDeath(() -> {
                    synchronized (deathLock) {
                        dead[0] = true;
                        deathLock.notifyAll();
                    }
                }, 0);

                synchronized (mHalLock) {
                    mHal = hal;
                }
                hal.registerCallback(mCallback);
                Log.i(TAG, "Connected to " + FOD_SERVICE);

                synchronized (deathLock) {
                    while (!dead[0]) {
                        deathLock.wait();
                    }
                }
                Log.w(TAG, FOD_SERVICE + " died; reconnecting");
                synchronized (mHalLock) {
                    mHal = null;
                }
                mMainHandler.post(() -> handleIlluminationRequest(false, 0, 0, 0));
            } catch (RemoteException | InterruptedException e) {
                Log.w(TAG, "Error connecting to FOD HAL: " + e.getMessage());
                try {
                    Thread.sleep(1000);
                } catch (InterruptedException ignored) {
                }
            }
        }
    }

    private int readBacklightLevel() {
        if (mDisplayManager != null) {
            Display display = mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY);
            if (display != null) {
                BrightnessInfo info = display.getBrightnessInfo();
                if (info != null && !Float.isNaN(info.brightness) && info.brightness >= 0.0f) {
                    float clamped = Math.max(0.0f, Math.min(1.0f, info.brightness));
                    return Math.round(clamped * 2047.0f);
                }
            }
        }
        int brightness = 128;
        try {
            brightness = Settings.System.getInt(
                    getContentResolver(), Settings.System.SCREEN_BRIGHTNESS, 128);
        } catch (Exception ignored) {
        }
        return Math.max(0, Math.min(2047, Math.round(brightness * 2047.0f / 255.0f)));
    }

    private int computeDimAlpha() {
        int bl = readBacklightLevel();
        if (bl <= DIM_LUT[0][0]) {
            return DIM_LUT[0][1];
        }
        int last = DIM_LUT.length - 1;
        if (bl >= DIM_LUT[last][0]) {
            return DIM_LUT[last][1];
        }
        for (int i = 1; i < DIM_LUT.length; i++) {
            int b1 = DIM_LUT[i][0];
            if (bl <= b1) {
                int b0 = DIM_LUT[i - 1][0];
                int a0 = DIM_LUT[i - 1][1];
                int a1 = DIM_LUT[i][1];
                float t = (float) (bl - b0) / (float) (b1 - b0);
                return Math.round(a0 + t * (a1 - a0));
            }
        }
        return DIM_LUT[last][1];
    }

    private int getDisplayState() {
        if (mDisplayManager != null) {
            Display display = mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY);
            if (display != null) {
                return display.getState();
            }
        }
        return Display.STATE_ON;
    }

    private boolean isAodEnabled() {
        try {
            return Settings.Secure.getInt(
                    getContentResolver(), Settings.Secure.DOZE_ALWAYS_ON, 0) != 0;
        } catch (Exception ignored) {
            return false;
        }
    }

    private void scheduleFrameCommitNotify(long gen, int waitAttemptsLeft) {
        if (!mVisible || mRequestGen != gen) {
            return;
        }
        int state = getDisplayState();
        if ((state == Display.STATE_OFF || state == Display.STATE_DOZE_SUSPEND)
                && waitAttemptsLeft > 0) {
            mMainHandler.postDelayed(
                    () -> scheduleFrameCommitNotify(gen, waitAttemptsLeft - 1), 15);
            return;
        }
        // After waking from OFF or DOZE_SUSPEND, give the DSI panel 220 ms to
        // complete power-on and initial backlight setup before applying FOD HBM.
        long sinceWake = SystemClock.uptimeMillis() - mLastWakeFromSuspendMs;
        if (mLastWakeFromSuspendMs > 0 && sinceWake < 220 && waitAttemptsLeft > 0) {
            mMainHandler.postDelayed(
                    () -> scheduleFrameCommitNotify(gen, waitAttemptsLeft - 1),
                    Math.max(15, 220 - sinceWake));
            return;
        }
        mOverlayView.invalidate();
        mOverlayView.getViewTreeObserver().registerFrameCommitCallback(() -> {
            if (mVisible && mRequestGen == gen) {
                Choreographer.getInstance().postFrameCallback(t -> {
                    if (mVisible && mRequestGen == gen) {
                        mBgExecutor.execute(() -> notifyShown(true));
                    }
                });
            }
        });
    }

    private void handleIlluminationRequest(boolean enable, int x, int y, int radius) {
        if (!mOverlayAttached) {
            attachOverlay();
        }
        final long gen = ++mRequestGen;
        if (enable) {
            mVisible = true;
            int state = getDisplayState();
            boolean wakingFromOff = (state == Display.STATE_OFF)
                    || (mLastWakeFromOffMs > 0
                            && (SystemClock.uptimeMillis() - mLastWakeFromOffMs) < 600);
            // When unlocking with screen off (AoD disabled), cover the brief pulse
            // clock with a solid black scrim so only the white FOD circle is visible.
            int dimAlpha = (!isAodEnabled() && (state != Display.STATE_ON || wakingFromOff))
                    ? 255
                    : computeDimAlpha();
            mOverlayView.update(x, y, radius, dimAlpha, true);
            mOverlayView.setVisibility(View.VISIBLE);
            mOverlayView.invalidate();
            scheduleFrameCommitNotify(gen, 20);
        } else {
            mVisible = false;
            mOverlayView.setShowCircle(false);
            mOverlayView.setVisibility(View.GONE);
        }
    }

    private void notifyShown(boolean shown) {
        IFodIllumination hal;
        synchronized (mHalLock) {
            hal = mHal;
        }
        if (hal == null) return;
        try {
            hal.onIlluminationShown(shown);
        } catch (RemoteException e) {
            Log.w(TAG, "onIlluminationShown failed: " + e.getMessage());
        }
    }

    private static final class FodOverlayView extends View {
        private final Paint mScrimPaint = new Paint();
        private final Paint mCirclePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int mCx = 540;
        private int mCy = 1810;
        private int mRadius = 95;
        private int mDimAlpha = 180;
        private boolean mShowCircle = false;

        FodOverlayView(Context context) {
            super(context);
            mScrimPaint.setStyle(Paint.Style.FILL);
            mCirclePaint.setStyle(Paint.Style.FILL);
            mCirclePaint.setColor(Color.WHITE);
        }

        void update(int cx, int cy, int radius, int dimAlpha, boolean showCircle) {
            mCx = cx;
            mCy = cy;
            mRadius = radius;
            mDimAlpha = dimAlpha;
            mShowCircle = showCircle;
        }

        void setShowCircle(boolean showCircle) {
            mShowCircle = showCircle;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            mScrimPaint.setColor(Color.argb(mDimAlpha, 0, 0, 0));
            canvas.drawRect(0, 0, getWidth(), getHeight(), mScrimPaint);
            if (mShowCircle) {
                canvas.drawCircle(mCx, mCy, mRadius, mCirclePaint);
            }
        }
    }
}
