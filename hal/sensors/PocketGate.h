// Copyright (C) 2026 The OpenUI Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <algorithm>
#include <cstdint>

namespace openui::sensors {

// Decides when the pocket sensor needs the ultrasound, which keeps the ADSP, the earpiece and a
// microphone running. With light the phone is not in a pocket. In the dark one short measurement
// is enough until the phone moves; while something covers it, it is also repeated now and then.
// Loose cloth gives no echo, so a phone that stays in complete darkness and does not lie face up
// is in a pocket or a bag too.
class PocketGate {
  public:
    static constexpr float kDarkLux = 20.0f;
    static constexpr float kBrightLux = 30.0f;
    static constexpr float kPitchDarkLux = 3.0f;
    static constexpr float kNotPitchDarkLux = 10.0f;
    static constexpr float kFaceUpZ = 8.0f;  // m/s2, about 35 degrees
    static constexpr int64_t kLightWaitMs = 400;
    static constexpr int64_t kPitchDarkMs = 5000;
    static constexpr int64_t kRecheckMinMs = 10000;
    static constexpr int64_t kRecheckMaxMs = 60000;

    struct Result {
        bool measure = false;  // Start the ultrasound.
        bool posture = false;  // Read the gravity once.
        bool report = false;
        bool near = false;
    };

    void start(int64_t nowMs) {
        *this = PocketGate();
        mTimerMs = nowMs + kLightWaitMs;
    }

    Result onLight(float lux, int64_t nowMs) {
        if (lux > kBrightLux) {
            mLight = Light::BRIGHT;
            mTimerMs = -1;
            mCovered = false;
            leavePitchDark();
            return report();
        }
        Result r;
        if (lux < kPitchDarkLux && !mPitchDark) {
            enterPitchDark(nowMs);
        } else if (lux >= kNotPitchDarkLux && mPitchDark) {
            leavePitchDark();
            if (mReported) r = report();
        }
        if (mLight == Light::DARK || (mLight == Light::BRIGHT && lux >= kDarkLux)) return r;
        mLight = Light::DARK;
        measure(&r);
        return r;
    }

    Result onMotion() {
        Result r;
        if (!dark()) return r;
        r.posture = mSettled;
        if (!mHidden) measure(&r);
        return r;
    }

    // Without a reading of the light it goes on as in the dark.
    Result onTimer(int64_t nowMs) {
        Result r;
        if (mPitchDarkMs >= 0 && nowMs >= mPitchDarkMs) {
            mPitchDarkMs = -1;
            mSettled = true;
            r.posture = true;
        }
        if (mTimerMs >= 0 && nowMs >= mTimerMs) {
            if (mLight == Light::UNKNOWN) enterPitchDark(nowMs);
            mLight = Light::DARK;
            measure(&r);
        }
        return r;
    }

    Result onPosture(float z) {
        if (!mSettled) return {};
        mHidden = z < kFaceUpZ;
        return mReported || mHidden ? report() : Result{};
    }

    Result onMeasured(bool near, int64_t nowMs) {
        if (!dark()) return {};
        if (near) {
            mRecheckMs = mCovered ? std::min(mRecheckMs * 2, kRecheckMaxMs) : kRecheckMinMs;
            mTimerMs = nowMs + mRecheckMs;
        }
        mCovered = near;
        return report();
    }

    // Time until onTimer() has work, or -1.
    int64_t timeoutMs(int64_t nowMs) const {
        const int64_t next = mTimerMs < 0       ? mPitchDarkMs
                             : mPitchDarkMs < 0 ? mTimerMs
                                                : std::min(mTimerMs, mPitchDarkMs);
        return next < 0 ? -1 : std::max<int64_t>(next - nowMs, 0);
    }

    // The motion sensor is only needed in the dark.
    bool dark() const { return mLight == Light::DARK; }

    // It is waiting to see if the darkness lasts, and the clock of the timer stops in suspend.
    bool settling() const { return mPitchDarkMs >= 0; }

  private:
    enum class Light { UNKNOWN, DARK, BRIGHT };

    void enterPitchDark(int64_t nowMs) {
        mPitchDark = true;
        mPitchDarkMs = nowMs + kPitchDarkMs;
    }

    void leavePitchDark() {
        mPitchDark = false;
        mPitchDarkMs = -1;
        mSettled = false;
        mHidden = false;
    }

    void measure(Result* r) {
        mTimerMs = -1;
        r->measure = true;
    }

    Result report() {
        const bool near = mCovered || mHidden;
        if (mReported && near == mNear) return {};
        mReported = true;
        mNear = near;
        return {.report = true, .near = near};
    }

    Light mLight = Light::UNKNOWN;
    bool mReported = false;
    bool mNear = false;
    bool mCovered = false;    // The ultrasound sees something.
    bool mPitchDark = false;  // Darker than kPitchDarkLux.
    bool mSettled = false;    // For at least kPitchDarkMs.
    bool mHidden = false;     // And not lying face up.
    int64_t mTimerMs = -1;
    int64_t mPitchDarkMs = -1;
    int64_t mRecheckMs = kRecheckMinMs;
};

}  // namespace openui::sensors
