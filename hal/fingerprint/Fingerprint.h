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

#include <aidl/android/hardware/biometrics/common/BnCancellationSignal.h>
#include <aidl/android/hardware/biometrics/fingerprint/BnFingerprint.h>
#include <aidl/android/hardware/biometrics/fingerprint/BnSession.h>
#include <aidl/vendor/openui/fod/BnFodIllumination.h>
#include <hardware/fingerprint.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "LockoutTracker.h"

namespace aidl::android::hardware::biometrics::fingerprint {

namespace openui_fod = ::aidl::vendor::openui::fod;
using ::openui::fingerprint::LockoutTracker;

// Xiaomi optical FOD extension: extCmd sits in fingerprint_device_t::reserved[0].
inline int callExtCmd(fingerprint_device_t* dev, int32_t cmd, int32_t param) {
    if (!dev) return -1;
    auto* fn = reinterpret_cast<int (*)(struct fingerprint_device*, int32_t, int32_t)>(
            dev->reserved[0]);
    if (!fn) return 0;
    return fn(dev, cmd, param);
}

class FodController : public openui_fod::BnFodIllumination {
  public:
    FodController();
    ~FodController() override;

    ndk::ScopedAStatus registerCallback(
            const std::shared_ptr<openui_fod::IFodIlluminationCallback>& cb) override;
    ndk::ScopedAStatus onIlluminationShown(bool shown) override;

    void setDevice(fingerprint_device_t* dev);
    void setTouchFod(bool enable);
    void onFingerDown();
    void onFingerUp();

  private:
    static void onCallbackDied(void* cookie);
    void workerLoop();
    void setHbmLocked(bool enable);
    void sendOverlayLocked(bool enable);
    void turnOffLocked();

    std::mutex mLock;
    std::condition_variable mCv;
    fingerprint_device_t* mDevice = nullptr;
    std::shared_ptr<openui_fod::IFodIlluminationCallback> mCallback;
    ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;

    bool mStopWorker = false;
    bool mFingerDown = false;
    bool mOverlayShown = false;
    bool mHbmActive = false;
    bool mHbmOffPending = false;
    bool mNitActive = false;
    uint64_t mGeneration = 0;

    int mTouchFd = -1;
    std::thread mWorker;
};

class Session;

class CancellationSignal : public common::BnCancellationSignal {
  public:
    explicit CancellationSignal(std::weak_ptr<Session> session) : mSession(std::move(session)) {}
    ndk::ScopedAStatus cancel() override;

  private:
    std::weak_ptr<Session> mSession;
};

class Session : public BnSession {
  public:
    Session(int32_t sensorId, int32_t userId, std::shared_ptr<ISessionCallback> cb,
            fingerprint_device_t* device, std::shared_ptr<FodController> fod,
            std::shared_ptr<LockoutTracker> lockout, std::function<void()> onTimedLockout);
    ~Session() override;

    void onLegacyNotify(const fingerprint_msg_t* msg);
    void cancelOperation();

    // Tells the framework when a timed lockout is over. Returns false once none is running.
    bool pollTimedLockout();

    ndk::ScopedAStatus generateChallenge() override;
    ndk::ScopedAStatus revokeChallenge(int64_t challenge) override;
    ndk::ScopedAStatus enroll(const keymaster::HardwareAuthToken& hat,
                              std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus authenticate(int64_t operationId,
                                    std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus detectInteraction(
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus enumerateEnrollments() override;
    ndk::ScopedAStatus removeEnrollments(const std::vector<int32_t>& enrollmentIds) override;
    ndk::ScopedAStatus getAuthenticatorId() override;
    ndk::ScopedAStatus invalidateAuthenticatorId() override;
    ndk::ScopedAStatus resetLockout(const keymaster::HardwareAuthToken& hat) override;
    ndk::ScopedAStatus close() override;
    ndk::ScopedAStatus onPointerDown(int32_t pointerId, int32_t x, int32_t y, float minor,
                                     float major) override;
    ndk::ScopedAStatus onPointerUp(int32_t pointerId) override;
    ndk::ScopedAStatus onUiReady() override;
    ndk::ScopedAStatus authenticateWithContext(
            int64_t operationId, const common::OperationContext& context,
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus enrollWithContext(
            const keymaster::HardwareAuthToken& hat, const common::OperationContext& context,
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus detectInteractionWithContext(
            const common::OperationContext& context,
            std::shared_ptr<common::ICancellationSignal>* out) override;
    ndk::ScopedAStatus onPointerDownWithContext(const PointerContext& context) override;
    ndk::ScopedAStatus onPointerUpWithContext(const PointerContext& context) override;
    ndk::ScopedAStatus onContextChanged(const common::OperationContext& context) override;
    ndk::ScopedAStatus onPointerCancelWithContext(const PointerContext& context) override;
    ndk::ScopedAStatus setIgnoreDisplayTouches(bool shouldIgnore) override;

  private:
    static void toLegacyHat(const keymaster::HardwareAuthToken& in, hw_auth_token_t* out);
    static void fromLegacyHat(const hw_auth_token_t& in, keymaster::HardwareAuthToken* out);
    static Error mapError(fingerprint_error_t err, int32_t* vendorCode);
    static AcquiredInfo mapAcquired(fingerprint_acquired_info_t info, int32_t* vendorCode);
    bool reportLockout();
    bool selectGroup();

    int32_t mSensorId;
    int32_t mUserId;
    std::string mStorePath;
    std::atomic<bool> mGroupSelected{false};
    std::shared_ptr<ISessionCallback> mCb;
    fingerprint_device_t* mDevice;
    std::shared_ptr<FodController> mFod;
    std::shared_ptr<LockoutTracker> mLockout;
    std::function<void()> mOnTimedLockout;

    std::mutex mLock;
    std::condition_variable mOpCv;
    bool mClosed = false;
    bool mOpActive = false;

    std::vector<int32_t> mEnumIds;
    std::vector<int32_t> mRemovedIds;
    int32_t mRemovingFid = 0;
    bool mRemoveDone = false;
};

class Fingerprint : public BnFingerprint {
  public:
    explicit Fingerprint(std::shared_ptr<FodController> fod);
    ~Fingerprint() override;

    bool init();

    ndk::ScopedAStatus getSensorProps(std::vector<SensorProps>* out) override;
    ndk::ScopedAStatus createSession(int32_t sensorId, int32_t userId,
                                     const std::shared_ptr<ISessionCallback>& cb,
                                     std::shared_ptr<ISession>* out) override;

  private:
    static void legacyNotifyTrampoline(const fingerprint_msg_t* msg);
    bool openLegacyModule(const char* path, const char* tag);
    void watchLockout();
    void lockoutLoop();

    std::shared_ptr<FodController> mFod;
    void* mLibHandle = nullptr;
    fingerprint_device_t* mDevice = nullptr;
    std::string mVendorName;

    std::mutex mSessionLock;
    std::weak_ptr<Session> mActiveSession;

    std::shared_ptr<LockoutTracker> mLockout;
    std::mutex mLockoutLock;
    std::condition_variable mLockoutCv;
    bool mWatchLockout = false;
    bool mStopLockout = false;
    std::thread mLockoutThread;

    static Fingerprint* sInstance;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
