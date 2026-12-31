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

import android.Manifest;
import android.app.Application;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.res.Resources;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.hardware.display.BrightnessInfo;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Log;
import android.view.AttachedSurfaceControl;
import android.view.Display;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.View;
import android.view.ViewTreeObserver;
import android.view.WindowManager;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import vendor.openui.fod.IFodIllumination;
import vendor.openui.fod.IFodIlluminationCallback;

public class FodApp extends Application {
    private static final String TAG = "OpenUIFod";
    private static final String FOD_SERVICE =
            "vendor.openui.fod.IFodIllumination/default";
    private static final String ACTION_AUTH_FAILED = "org.openui.fod.ACTION_AUTH_FAILED";
    private static final String ACTION_SHOW_AREA_HINT = "org.openui.fod.ACTION_SHOW_AREA_HINT";
    private static final String ACTION_HIDE_AREA_HINT = "org.openui.fod.ACTION_HIDE_AREA_HINT";
    private static final long ERROR_HINT_DURATION_MS = 3000;
    private static final long AREA_HINT_DURATION_MS = 3000;
    private static final long LATCH_TIMEOUT_MS = 100;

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
    // The composer knows the light of the sensor by its window, so hints have one of their own.
    private FodOverlayView mOverlayView;
    private FodOverlayView mHintView;
    private WindowManager mWindowManager;
    private DisplayManager mDisplayManager;
    private PowerManager mPowerManager;
    private boolean mOverlayAttached = false;
    private boolean mVisible = false;
    private long mRequestGen = 0;
    private long mShownGen = -1;
    private int mLastDisplayState = Display.STATE_ON;
    private int mLastRotation = Surface.ROTATION_0;
    private long mLastWakeFromOffMs = 0;
    private long mLastWakeFromSuspendMs = 0;
    private boolean mShowingErrorHint = false;
    private boolean mShowingAreaHint = false;
    private final Runnable mHideErrorHintRunnable = () -> {
        mShowingErrorHint = false;
        if (!mVisible && !mShowingAreaHint && mHintView != null) {
            mHintView.setErrorText(null);
            mHintView.setVisibility(View.GONE);
        } else if (mHintView != null) {
            mHintView.setErrorText(null);
            mHintView.invalidate();
        }
    };
    private final Runnable mHideAreaHintRunnable = () -> {
        mShowingAreaHint = false;
        if (!mVisible && !mShowingErrorHint && mHintView != null) {
            mHintView.setShowAreaHint(false);
            mHintView.setVisibility(View.GONE);
        } else if (mHintView != null) {
            mHintView.setShowAreaHint(false);
            mHintView.invalidate();
        }
    };

    private final BroadcastReceiver mAuthFailedReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            String action = intent.getAction();
            if (ACTION_AUTH_FAILED.equals(action)) {
                final String msg = intent.getStringExtra("message");
                mMainHandler.post(() -> showErrorHint(msg));
            } else if (ACTION_SHOW_AREA_HINT.equals(action)) {
                mMainHandler.post(() -> showAreaHint());
            } else if (ACTION_HIDE_AREA_HINT.equals(action)) {
                mMainHandler.post(() -> hideAreaHint());
            }
        }
    };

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
                    // A half turn keeps the size of the view, which would not draw again by itself.
                    Display display = mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY);
                    if (display != null && display.getRotation() != mLastRotation) {
                        mLastRotation = display.getRotation();
                        mOverlayView.invalidate();
                        mHintView.invalidate();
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
        mPowerManager = getSystemService(PowerManager.class);
        if (mDisplayManager != null) {
            mLastDisplayState = getDisplayState();
            mDisplayManager.registerDisplayListener(mDisplayListener, mMainHandler);
        }
        mOverlayView = new FodOverlayView(this);
        mHintView = new FodOverlayView(this);
        attachOverlay();
        IntentFilter filter = new IntentFilter();
        filter.addAction(ACTION_AUTH_FAILED);
        filter.addAction(ACTION_SHOW_AREA_HINT);
        filter.addAction(ACTION_HIDE_AREA_HINT);
        registerReceiver(
                mAuthFailedReceiver,
                filter,
                Manifest.permission.STATUS_BAR_SERVICE,
                null,
                Context.RECEIVER_EXPORTED);
        Thread connectThread = new Thread(this::connectLoop, "OpenUIFodConnect");
        connectThread.setDaemon(true);
        connectThread.start();
        Log.i(TAG, "OpenUIFod started");
    }

    private void attachOverlay() {
        if (mOverlayAttached || mWindowManager == null) {
            return;
        }
        mOverlayAttached = addWindow(mHintView, "OpenUIFodHint")
                && addWindow(mOverlayView, "OpenUIFodIllumination");
    }

    private boolean addWindow(FodOverlayView view, String title) {
        if (view.isAttachedToWindow()) {
            return true;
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
        lp.setFitInsetsTypes(0);
        lp.privateFlags |= WindowManager.LayoutParams.PRIVATE_FLAG_TRUSTED_OVERLAY;
        lp.setTitle(title);
        view.setVisibility(View.GONE);
        try {
            mWindowManager.addView(view, lp);
            return true;
        } catch (RuntimeException e) {
            Log.e(TAG, "Failed to attach " + title, e);
            return false;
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

    private void scheduleFrameCommitNotify(
            long gen, int waitAttemptsLeft, boolean startedFromLowPower, long wakeDetectedMs) {
        if (!mVisible || mRequestGen != gen) {
            return;
        }
        int state = getDisplayState();
        if (state == Display.STATE_OFF || state == Display.STATE_DOZE_SUSPEND) {
            if (waitAttemptsLeft > 0) {
                mMainHandler.postDelayed(
                        () -> scheduleFrameCommitNotify(gen, waitAttemptsLeft - 1, true, 0), 15);
                return;
            }
        }
        // After waking from OFF or DOZE_SUSPEND, wait 260 ms from the moment the
        // display leaves low-power so SurfaceFlinger finishes power mode 2 (~190 ms)
        // and initial backlight setup before FOD HBM is applied.
        long now = SystemClock.uptimeMillis();
        long wakeMs = wakeDetectedMs;
        if (startedFromLowPower && wakeMs == 0) {
            wakeMs = now;
        } else if (!startedFromLowPower && mLastWakeFromSuspendMs > 0
                && (now - mLastWakeFromSuspendMs) < 260) {
            wakeMs = mLastWakeFromSuspendMs;
        }
        if (wakeMs > 0 && waitAttemptsLeft > 0) {
            long elapsed = now - wakeMs;
            if (elapsed < 260) {
                final long nextWakeMs = wakeMs;
                mMainHandler.postDelayed(
                        () -> scheduleFrameCommitNotify(
                                gen, waitAttemptsLeft - 1, startedFromLowPower, nextWakeMs),
                        Math.max(15, 260 - elapsed));
                return;
            }
        }
        // The window can only take a transaction once its surface is back, right before drawing.
        mOverlayView.getViewTreeObserver().addOnPreDrawListener(
                new ViewTreeObserver.OnPreDrawListener() {
                    @Override
                    public boolean onPreDraw() {
                        mOverlayView.getViewTreeObserver().removeOnPreDrawListener(this);
                        notifyWhenLatched(gen);
                        return true;
                    }
                });
        mOverlayView.invalidate();
    }

    /**
     * Tells the HAL when SurfaceFlinger takes the frame of the scrim, not when the app hands it
     * over: the first one takes longer, and the high brightness would be on screen before it.
     */
    private void notifyWhenLatched(long gen) {
        AttachedSurfaceControl root = mOverlayView.getRootSurfaceControl();
        if (root != null) {
            root.applyTransactionOnDraw(new SurfaceControl.Transaction()
                    .addTransactionCommittedListener(getMainExecutor(), () -> notifyShownOnce(gen)));
        }
        mMainHandler.postDelayed(() -> notifyShownOnce(gen), LATCH_TIMEOUT_MS);
    }

    private void notifyShownOnce(long gen) {
        if (!mVisible || mRequestGen != gen || mShownGen == gen) {
            return;
        }
        mShownGen = gen;
        mBgExecutor.execute(() -> notifyShown(true));
    }

    private String resolveNotRecognizedText() {
        return getString(R.string.fod_not_recognized);
    }

    private void showErrorHint(String customMessage) {
        if (mVisible) {
            return;
        }
        if (!mOverlayAttached) {
            attachOverlay();
        }
        mMainHandler.removeCallbacks(mHideErrorHintRunnable);
        mMainHandler.removeCallbacks(mHideAreaHintRunnable);
        mShowingAreaHint = true;
        mShowingErrorHint = true;
        mHintView.setShowAreaHint(true);
        mHintView.setErrorText(
                (customMessage != null && !customMessage.isEmpty())
                        ? customMessage
                        : resolveNotRecognizedText());
        mHintView.updateDimAndCircle(255, false);
        mHintView.setVisibility(View.VISIBLE);
        mHintView.invalidate();
        mMainHandler.postDelayed(mHideErrorHintRunnable, ERROR_HINT_DURATION_MS);
        mMainHandler.postDelayed(mHideAreaHintRunnable, AREA_HINT_DURATION_MS);
    }

    private void showAreaHint() {
        if (mVisible) {
            return;
        }
        if (!mOverlayAttached) {
            attachOverlay();
        }
        mMainHandler.removeCallbacks(mHideAreaHintRunnable);
        mMainHandler.removeCallbacks(mHideErrorHintRunnable);
        mShowingErrorHint = false;
        mShowingAreaHint = true;
        mHintView.setErrorText(null);
        mHintView.setShowAreaHint(true);
        mHintView.updateDimAndCircle(255, false);
        mHintView.setVisibility(View.VISIBLE);
        mHintView.invalidate();
        mMainHandler.postDelayed(mHideAreaHintRunnable, AREA_HINT_DURATION_MS);
    }

    private void hideAreaHint() {
        mMainHandler.removeCallbacks(mHideAreaHintRunnable);
        if (!mShowingAreaHint) {
            return;
        }
        mShowingAreaHint = false;
        if (mHintView != null) {
            mHintView.setShowAreaHint(false);
            if (!mVisible && !mShowingErrorHint) {
                mHintView.setVisibility(View.GONE);
            } else {
                mHintView.invalidate();
            }
        }
    }

    private void handleIlluminationRequest(boolean enable, int x, int y, int radius) {
        if (!mOverlayAttached) {
            attachOverlay();
        }
        final long gen = ++mRequestGen;
        if (enable) {
            mMainHandler.removeCallbacks(mHideErrorHintRunnable);
            mMainHandler.removeCallbacks(mHideAreaHintRunnable);
            mShowingErrorHint = false;
            mShowingAreaHint = false;
            mHintView.setErrorText(null);
            mHintView.setShowAreaHint(false);
            mHintView.setVisibility(View.GONE);
            mVisible = true;
            long now = SystemClock.uptimeMillis();
            int state = getDisplayState();
            if (state != mLastDisplayState) {
                if (mLastDisplayState == Display.STATE_OFF && state != Display.STATE_OFF) {
                    mLastWakeFromOffMs = now;
                    mLastWakeFromSuspendMs = now;
                } else if (mLastDisplayState == Display.STATE_DOZE_SUSPEND
                        && (state == Display.STATE_ON || state == Display.STATE_DOZE)) {
                    mLastWakeFromSuspendMs = now;
                }
                mLastDisplayState = state;
            }
            boolean startedFromLowPower =
                    (state == Display.STATE_OFF || state == Display.STATE_DOZE_SUSPEND)
                            || (mLastWakeFromSuspendMs > 0 && (now - mLastWakeFromSuspendMs) < 260);
            boolean nonInteractive = (mPowerManager != null && !mPowerManager.isInteractive());
            // Only use solid black scrim when unlocking from a non-interactive off screen
            // (AoD disabled); pressing Power to wake lockscreen sets isInteractive()=true.
            int dimAlpha = (!isAodEnabled() && nonInteractive)
                    ? 255
                    : computeDimAlpha();
            mOverlayView.update(x, y, radius, dimAlpha, true);
            mOverlayView.setVisibility(View.VISIBLE);
            mOverlayView.invalidate();
            scheduleFrameCommitNotify(gen, 25, startedFromLowPower,
                    (state == Display.STATE_OFF || state == Display.STATE_DOZE_SUSPEND)
                            ? 0
                            : mLastWakeFromSuspendMs);
        } else {
            mVisible = false;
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
        private final Paint mTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Drawable mHintIcon;
        private int mCx = 540;
        private int mCy = 1810;
        private int mRadius = 95;
        private int mDimAlpha = 180;
        private boolean mShowCircle = false;
        private boolean mShowAreaHint = false;
        private String mErrorText = null;

        FodOverlayView(Context context) {
            super(context);
            mScrimPaint.setStyle(Paint.Style.FILL);
            mCirclePaint.setStyle(Paint.Style.FILL);
            mCirclePaint.setColor(Color.WHITE);
            float density = context.getResources().getDisplayMetrics().density;
            mTextPaint.setColor(0xE6FFFFFF);
            mTextPaint.setTextSize(14f * density);
            mTextPaint.setTextAlign(Paint.Align.CENTER);
            mTextPaint.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            mHintIcon = context.getDrawable(R.drawable.ic_openui_fod_hint);
        }

        void update(int cx, int cy, int radius, int dimAlpha, boolean showCircle) {
            mCx = cx;
            mCy = cy;
            mRadius = radius;
            mDimAlpha = dimAlpha;
            mShowCircle = showCircle;
        }

        void updateDimAndCircle(int dimAlpha, boolean showCircle) {
            mDimAlpha = dimAlpha;
            mShowCircle = showCircle;
        }

        void setShowAreaHint(boolean showAreaHint) {
            mShowAreaHint = showAreaHint;
        }

        void setErrorText(String text) {
            mErrorText = text;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            mScrimPaint.setColor(Color.argb(mDimAlpha, 0, 0, 0));
            canvas.drawRect(0, 0, getWidth(), getHeight(), mScrimPaint);
            // The HAL gives the sensor in panel coordinates; the canvas rotates with the display.
            int cx = mCx;
            int cy = mCy;
            Display display = getDisplay();
            if (display != null) {
                int rotation = display.getRotation();
                int width = display.getMode().getPhysicalWidth();
                int height = display.getMode().getPhysicalHeight();
                cx = FodGeometry.displayX(rotation, mCx, mCy, width, height);
                cy = FodGeometry.displayY(rotation, mCx, mCy, width, height);
            }
            if (mShowCircle) {
                canvas.drawCircle(cx, cy, mRadius, mCirclePaint);
            } else if (mShowAreaHint && mHintIcon != null) {
                int half = mRadius;
                mHintIcon.setBounds(cx - half, cy - half, cx + half, cy + half);
                mHintIcon.draw(canvas);
            }
            if (mErrorText != null) {
                canvas.drawText(mErrorText, getWidth() / 2f, cy - mRadius - 96f, mTextPaint);
            }
        }
    }
}
