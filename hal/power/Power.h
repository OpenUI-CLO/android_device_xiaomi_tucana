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

// IPower V6 for tucana without ADPF: no hint sessions, no FMQ channel, no headroom. The
// boosts and modes write msm_performance and the kgsl power level.

#pragma once

#include <aidl/android/hardware/power/BnPower.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aidl {
namespace android {
namespace hardware {
namespace power {
namespace impl {
namespace tucana {

// A node the HAL writes, with the last value written. It starts empty, so that the defaults are
// written at start: a previous instance may have died with a boost or a limit applied.
struct Node {
    const char* path;
    std::string written;
    bool warned;
};

class Power : public BnPower {
  public:
    Power();
    ~Power();

    ndk::ScopedAStatus setMode(Mode type, bool enabled) override;
    ndk::ScopedAStatus isModeSupported(Mode type, bool* _aidl_return) override;
    ndk::ScopedAStatus setBoost(Boost type, int32_t durationMs) override;
    ndk::ScopedAStatus isBoostSupported(Boost type, bool* _aidl_return) override;
    ndk::ScopedAStatus createHintSession(int32_t tgid, int32_t uid,
                                         const std::vector<int32_t>& threadIds,
                                         int64_t durationNanos,
                                         std::shared_ptr<IPowerHintSession>* _aidl_return) override;
    ndk::ScopedAStatus getHintSessionPreferredRate(int64_t* _aidl_return) override;
    ndk::ScopedAStatus createHintSessionWithConfig(
            int32_t tgid, int32_t uid, const std::vector<int32_t>& threadIds, int64_t durationNanos,
            SessionTag tag, SessionConfig* config,
            std::shared_ptr<IPowerHintSession>* _aidl_return) override;
    ndk::ScopedAStatus getSessionChannel(int32_t tgid, int32_t uid,
                                         ChannelConfig* _aidl_return) override;
    ndk::ScopedAStatus closeSessionChannel(int32_t tgid, int32_t uid) override;
    ndk::ScopedAStatus getSupportInfo(SupportInfo* _aidl_return) override;
    ndk::ScopedAStatus getCpuHeadroom(const CpuHeadroomParams& params,
                                      CpuHeadroomResult* _aidl_return) override;
    ndk::ScopedAStatus getGpuHeadroom(const GpuHeadroomParams& params,
                                      GpuHeadroomResult* _aidl_return) override;
    ndk::ScopedAStatus sendCompositionData(const std::vector<CompositionData>& data) override;
    ndk::ScopedAStatus sendCompositionUpdate(const CompositionUpdate& update) override;

  private:
    void worker();
    void applyLocked(std::chrono::steady_clock::time_point now);
    void updateLocked(Node* node, const std::string& value);

    std::mutex mLock;
    std::condition_variable mCv;
    bool mStop = false;

    bool mLowPower = false;
    bool mSustained = false;
    bool mLaunch = false;
    bool mRendering = false;
    std::chrono::steady_clock::time_point mLaunchEnd;
    std::chrono::steady_clock::time_point mInteractionEnd;
    std::chrono::steady_clock::time_point mRenderingEnd;

    // cpuinfo_max_freq of the silver (cpu0-5) and gold (cpu6-7) clusters, 0 if unknown
    unsigned mLittleMaxFreq;
    unsigned mBigMaxFreq;

    Node mCpuMinFreq;
    Node mCpuMaxFreq;
    Node mGpuMaxPwrlevel;
    Node mGpuMinPwrlevel;
    Node mTopAppBoost;

    std::thread mThread;
};

}  // namespace tucana
}  // namespace impl
}  // namespace power
}  // namespace hardware
}  // namespace android
}  // namespace aidl
