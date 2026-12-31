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
class PocketGate {
  public:
    static constexpr float kDarkLux = 20.0f;
    static constexpr float kBrightLux = 30.0f;
    static constexpr int64_t kLightWaitMs = 400;
    static constexpr int64_t kRecheckMinMs = 10000;
    static constexpr int64_t kRecheckMaxMs = 60000;

    struct Result {
        bool measure = false;
        bool report = false;
        bool near = false;
    };

    void start(int64_t nowMs) {
        *this = PocketGate();
        mTimerMs = nowMs + kLightWaitMs;
    }

    Result onLight(float lux) {
        if (lux > kBrightLux) {
            mLight = Light::BRIGHT;
            mTimerMs = -1;
            return report(false);
        }
        if (mLight == Light::DARK || (mLight == Light::BRIGHT && lux >= kDarkLux)) return {};
        mLight = Light::DARK;
        return measure();
    }

    Result onMotion() { return dark() ? measure() : Result{}; }

    // Without a reading of the light it goes on as in the dark.
    Result onTimer(int64_t nowMs) {
        if (mTimerMs < 0 || nowMs < mTimerMs) return {};
        mLight = Light::DARK;
        return measure();
    }

    Result onMeasured(bool near, int64_t nowMs) {
        if (!dark()) return {};
        if (near) {
            mRecheckMs = mReported && mNear ? std::min(mRecheckMs * 2, kRecheckMaxMs) : kRecheckMinMs;
            mTimerMs = nowMs + mRecheckMs;
        }
        return report(near);
    }

    // Time until onTimer() has work, or -1.
    int64_t timeoutMs(int64_t nowMs) const {
        return mTimerMs < 0 ? -1 : std::max<int64_t>(mTimerMs - nowMs, 0);
    }

    // The motion sensor is only needed in the dark.
    bool dark() const { return mLight == Light::DARK; }

  private:
    enum class Light { UNKNOWN, DARK, BRIGHT };

    Result measure() {
        mTimerMs = -1;
        return {.measure = true};
    }

    Result report(bool near) {
        if (mReported && near == mNear) return {};
        mReported = true;
        mNear = near;
        return {.report = true, .near = near};
    }

    Light mLight = Light::UNKNOWN;
    bool mReported = false;
    bool mNear = false;
    int64_t mTimerMs = -1;
    int64_t mRecheckMs = kRecheckMinMs;
};

}  // namespace openui::sensors
