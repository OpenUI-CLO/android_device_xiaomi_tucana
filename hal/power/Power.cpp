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

// What the HAL does on tucana (sm6150, silver cpu0-5 and gold cpu6-7; msm-4.14 with WALT):
// - INTERACTION: silver min 1248000 for durationMs (at least 100 ms, at most 5 s), on top of the
//   40 ms touch boost of cpu_boost that post_boot sets to the same frequency.
// - Mode LAUNCH: both clusters at their cpuinfo_max_freq as min, until setMode(LAUNCH, false) or
//   3 s. No sched_boost: /proc/sys/kernel/sched_boost is a root 0644 sysctl, procfs refuses chown
//   and chmod on it (proc_sys_setattr) and only root passes its write check (test_perm), so a HAL
//   running as system cannot write it.
// - Mode SUSTAINED_PERFORMANCE: silver max 1248000, gold max 1555200, kgsl max_pwrlevel 3.
// - Mode LOW_POWER: gold max 1555200, and no INTERACTION, LAUNCH or EXPENSIVE_RENDERING boosts.
// - Mode EXPENSIVE_RENDERING (SurfaceFlinger, while it draws a blur) and LAUNCH: kgsl min_pwrlevel
//   2 (565 MHz). The governor takes several frames to ramp up from idle, and an animation with
//   blur runs at 30 fps meanwhile; 430 MHz is not enough to hold 60. INTERACTION: min_pwrlevel 3.
//   The GPU still collapses when idle, so the floor only counts while something is being drawn.
// - Always, except in LOW_POWER and SUSTAINED_PERFORMANCE: schedtune boost of 20 for top-app. It
//   makes the tasks of the app in front look bigger, and they reach the gold cores in time. In the
//   notification shade, the 90th percentile of the frame time goes from 38 to 22 ms.
// The limits go through msm_performance (cpu_min_freq/cpu_max_freq, "cpu:kHz" pairs, applied to
// the policy of that cpu's cluster), which adds its own min/max to the cpufreq policy instead of
// overwriting scaling_min/max_freq. Values from the LineageOS powerhint.json of tucana.
//
// getSupportInfo always returns a complete object: HintManagerService dereferences it in its
// constructor, so a null SupportInfo keeps system_server restarting. Sessions are not supported:
// getHintSessionPreferredRate fails with EX_UNSUPPORTED_OPERATION, so the framework keeps the
// rate at -1 and treats hint sessions as unsupported.

#define LOG_TAG "android.hardware.power-service.tucana"

#include "Power.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <climits>

namespace aidl {
namespace android {
namespace hardware {
namespace power {
namespace impl {
namespace tucana {

using namespace std::chrono_literals;
using ::android::base::ParseUint;
using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::unique_fd;
using ::android::base::WriteStringToFd;
using ::ndk::ScopedAStatus;
using std::chrono::steady_clock;

namespace {

constexpr char kTouchDevPath[] = "/dev/xiaomi-touch";
constexpr unsigned int kTouchIocSetMode = 0x5400;
constexpr int32_t kTouchDoubleTap = 14;
constexpr size_t kTouchArgs = 256;  // The driver copies its whole buffer.

constexpr char kCpuMinFreqPath[] = "/sys/module/msm_performance/parameters/cpu_min_freq";
constexpr char kCpuMaxFreqPath[] = "/sys/module/msm_performance/parameters/cpu_max_freq";
constexpr char kGpuMaxPwrlevelPath[] = "/sys/class/kgsl/kgsl-3d0/max_pwrlevel";
constexpr char kGpuMinPwrlevelPath[] = "/sys/class/kgsl/kgsl-3d0/min_pwrlevel";
constexpr char kTopAppBoostPath[] = "/dev/stune/top-app/schedtune.boost";
constexpr char kLittleMaxFreqPath[] = "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq";
constexpr char kBigMaxFreqPath[] = "/sys/devices/system/cpu/cpu6/cpufreq/cpuinfo_max_freq";

// msm_performance starts with min 0 and max UINT_MAX on every cpu: no limit.
constexpr unsigned kNoMin = 0;
constexpr unsigned kNoMax = UINT_MAX;
constexpr unsigned kInteractionLittleMin = 1248000;
constexpr unsigned kSustainedLittleMax = 1248000;
constexpr unsigned kCappedBigMax = 1555200;
constexpr char kSustainedGpuLevel[] = "3";
constexpr char kDefaultGpuLevel[] = "0";
constexpr char kRenderingGpuFloor[] = "2";
constexpr char kInteractionGpuFloor[] = "3";
constexpr char kDefaultGpuFloor[] = "6";
constexpr char kTopAppBoost[] = "20";
constexpr char kNoBoost[] = "0";

constexpr auto kInteractionMin = 100ms;
constexpr auto kInteractionMax = 5000ms;
constexpr auto kLaunchMax = 3000ms;
// The blur comes and goes between the frames of chained animations: do not drop the floor at once.
constexpr auto kRenderingTail = 250ms;

constexpr int64_t kSupportedModes = (1LL << static_cast<int32_t>(Mode::LOW_POWER)) |
                                    (1LL << static_cast<int32_t>(Mode::SUSTAINED_PERFORMANCE)) |
                                    (1LL << static_cast<int32_t>(Mode::LAUNCH)) |
                                    (1LL << static_cast<int32_t>(Mode::EXPENSIVE_RENDERING));
constexpr int64_t kSupportedBoosts = 1LL << static_cast<int32_t>(Boost::INTERACTION);

// "0:<silver> 6:<gold>", without a trailing space or newline: msm_performance counts the
// separators to find the pairs.
std::string clusterPair(unsigned little, unsigned big) {
    return "0:" + std::to_string(little) + " 6:" + std::to_string(big);
}

unsigned readFreq(const char* path) {
    std::string value;
    unsigned freq = 0;

    if (!ReadFileToString(path, &value, true) || !ParseUint(Trim(value), &freq)) {
        PLOG(ERROR) << "Cannot read " << path;
        return 0;
    }
    return freq;
}

bool isSupportedMode(Mode type) {
    return type == Mode::LOW_POWER || type == Mode::SUSTAINED_PERFORMANCE ||
           type == Mode::LAUNCH || type == Mode::EXPENSIVE_RENDERING ||
           type == Mode::DOUBLE_TAP_TO_WAKE;
}

// The touch controller looks for the gesture while the panel is off.
void setDoubleTapToWake(bool enabled) {
    unique_fd fd(open(kTouchDevPath, O_RDWR | O_CLOEXEC));
    int32_t arg[kTouchArgs] = {kTouchDoubleTap, enabled ? 1 : 0};
    if (fd < 0 || ioctl(fd.get(), kTouchIocSetMode, arg) != 0) {
        PLOG(ERROR) << "Double tap to wake " << enabled;
    }
}

}  // namespace

Power::Power()
    : mLittleMaxFreq(readFreq(kLittleMaxFreqPath)),
      mBigMaxFreq(readFreq(kBigMaxFreqPath)),
      mCpuMinFreq{kCpuMinFreqPath, "", false},
      mCpuMaxFreq{kCpuMaxFreqPath, "", false},
      mGpuMaxPwrlevel{kGpuMaxPwrlevelPath, "", false},
      mGpuMinPwrlevel{kGpuMinPwrlevelPath, "", false},
      mTopAppBoost{kTopAppBoostPath, "", false} {
    LOG(INFO) << "cpuinfo_max_freq: silver " << mLittleMaxFreq << ", gold " << mBigMaxFreq;
    mThread = std::thread(&Power::worker, this);
}

Power::~Power() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        mStop = true;
    }
    mCv.notify_all();
    if (mThread.joinable()) mThread.join();
}

void Power::updateLocked(Node* node, const std::string& value) {
    if (node->written == value) return;

    unique_fd fd(TEMP_FAILURE_RETRY(open(node->path, O_WRONLY | O_CLOEXEC)));
    if (fd < 0 || !WriteStringToFd(value, fd)) {
        // Logged once per node; the write is retried on the next change.
        if (!node->warned) PLOG(ERROR) << "Cannot write " << value << " to " << node->path;
        node->warned = true;
        return;
    }
    node->written = value;
}

void Power::applyLocked(steady_clock::time_point now) {
    if (mLaunch && now >= mLaunchEnd) mLaunch = false;
    bool launch = mLaunch && !mLowPower;
    bool interaction = now < mInteractionEnd && !mLowPower;
    bool rendering = (mRendering || now < mRenderingEnd) && !mLowPower;

    std::string minFreq;
    if (launch && mLittleMaxFreq != 0 && mBigMaxFreq != 0)
        minFreq = clusterPair(mLittleMaxFreq, mBigMaxFreq);
    else if (interaction)
        minFreq = clusterPair(kInteractionLittleMin, kNoMin);
    else
        minFreq = clusterPair(kNoMin, kNoMin);

    std::string maxFreq = clusterPair(mSustained ? kSustainedLittleMax : kNoMax,
                                      (mSustained || mLowPower) ? kCappedBigMax : kNoMax);

    updateLocked(&mCpuMinFreq, minFreq);
    updateLocked(&mCpuMaxFreq, maxFreq);
    updateLocked(&mGpuMaxPwrlevel, mSustained ? kSustainedGpuLevel : kDefaultGpuLevel);

    const char* gpuFloor = kDefaultGpuFloor;
    if ((launch || rendering) && !mSustained)
        gpuFloor = kRenderingGpuFloor;
    else if (launch || rendering || interaction)
        gpuFloor = kInteractionGpuFloor;
    updateLocked(&mGpuMinPwrlevel, gpuFloor);
    updateLocked(&mTopAppBoost, (mLowPower || mSustained) ? kNoBoost : kTopAppBoost);
}

void Power::worker() {
    std::unique_lock<std::mutex> lock(mLock);

    while (!mStop) {
        steady_clock::time_point now = steady_clock::now();
        applyLocked(now);

        steady_clock::time_point next = steady_clock::time_point::max();
        if (mInteractionEnd > now) next = std::min(next, mInteractionEnd);
        if (mLaunch) next = std::min(next, mLaunchEnd);
        if (!mRendering && mRenderingEnd > now) next = std::min(next, mRenderingEnd);

        if (next == steady_clock::time_point::max())
            mCv.wait(lock);
        else
            mCv.wait_until(lock, next);
    }
}

ScopedAStatus Power::setMode(Mode type, bool enabled) {
    LOG(VERBOSE) << "setMode " << toString(type) << " " << enabled;
    if (type == Mode::DOUBLE_TAP_TO_WAKE) {
        setDoubleTapToWake(enabled);
        return ScopedAStatus::ok();
    }
    {
        std::lock_guard<std::mutex> lock(mLock);
        switch (type) {
            case Mode::LOW_POWER:
                mLowPower = enabled;
                break;
            case Mode::SUSTAINED_PERFORMANCE:
                mSustained = enabled;
                break;
            case Mode::LAUNCH:
                mLaunch = enabled;
                if (enabled) mLaunchEnd = steady_clock::now() + kLaunchMax;
                break;
            case Mode::EXPENSIVE_RENDERING:
                if (mRendering && !enabled) mRenderingEnd = steady_clock::now() + kRenderingTail;
                mRendering = enabled;
                break;
            default:
                return ScopedAStatus::ok();
        }
    }
    mCv.notify_all();
    return ScopedAStatus::ok();
}

ScopedAStatus Power::isModeSupported(Mode type, bool* _aidl_return) {
    *_aidl_return = isSupportedMode(type);
    return ScopedAStatus::ok();
}

ScopedAStatus Power::setBoost(Boost type, int32_t durationMs) {
    LOG(VERBOSE) << "setBoost " << toString(type) << " " << durationMs;
    if (type != Boost::INTERACTION) return ScopedAStatus::ok();

    auto duration = std::clamp(std::chrono::milliseconds(durationMs),
                               std::chrono::milliseconds(kInteractionMin),
                               std::chrono::milliseconds(kInteractionMax));
    {
        std::lock_guard<std::mutex> lock(mLock);
        mInteractionEnd = std::max(mInteractionEnd, steady_clock::now() + duration);
    }
    mCv.notify_all();
    return ScopedAStatus::ok();
}

ScopedAStatus Power::isBoostSupported(Boost type, bool* _aidl_return) {
    *_aidl_return = type == Boost::INTERACTION;
    return ScopedAStatus::ok();
}

ScopedAStatus Power::createHintSession(int32_t /*tgid*/, int32_t /*uid*/,
                                       const std::vector<int32_t>& /*threadIds*/,
                                       int64_t /*durationNanos*/,
                                       std::shared_ptr<IPowerHintSession>* _aidl_return) {
    *_aidl_return = nullptr;
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::getHintSessionPreferredRate(int64_t* /*_aidl_return*/) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::createHintSessionWithConfig(int32_t /*tgid*/, int32_t /*uid*/,
                                                 const std::vector<int32_t>& /*threadIds*/,
                                                 int64_t /*durationNanos*/, SessionTag /*tag*/,
                                                 SessionConfig* /*config*/,
                                                 std::shared_ptr<IPowerHintSession>* _aidl_return) {
    *_aidl_return = nullptr;
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::getSessionChannel(int32_t /*tgid*/, int32_t /*uid*/,
                                       ChannelConfig* /*_aidl_return*/) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::closeSessionChannel(int32_t /*tgid*/, int32_t /*uid*/) {
    return ScopedAStatus::ok();
}

ScopedAStatus Power::getSupportInfo(SupportInfo* _aidl_return) {
    SupportInfo info;

    info.usesSessions = false;
    info.boosts = kSupportedBoosts;
    info.modes = kSupportedModes;
    info.sessionHints = 0;
    info.sessionModes = 0;
    info.sessionTags = 0;
    info.compositionData.isSupported = false;
    info.compositionData.disableGpuFences = false;
    info.compositionData.maxBatchSize = 1;
    info.compositionData.alwaysBatch = false;
    info.headroom.isCpuSupported = false;
    info.headroom.isGpuSupported = false;
    info.headroom.cpuMinIntervalMillis = 0;
    info.headroom.gpuMinIntervalMillis = 0;

    *_aidl_return = info;
    return ScopedAStatus::ok();
}

ScopedAStatus Power::getCpuHeadroom(const CpuHeadroomParams& /*params*/,
                                    CpuHeadroomResult* /*_aidl_return*/) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::getGpuHeadroom(const GpuHeadroomParams& /*params*/,
                                    GpuHeadroomResult* /*_aidl_return*/) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::sendCompositionData(const std::vector<CompositionData>& /*data*/) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Power::sendCompositionUpdate(const CompositionUpdate& /*update*/) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace tucana
}  // namespace impl
}  // namespace power
}  // namespace hardware
}  // namespace android
}  // namespace aidl
