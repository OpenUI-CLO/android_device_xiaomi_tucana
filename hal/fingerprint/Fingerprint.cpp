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

#define LOG_TAG "OpenUIFingerprint"

#include "Fingerprint.h"

#include <android-base/file.h>
#include <android-base/properties.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <android/binder_ibinder.h>

namespace aidl::android::hardware::biometrics::fingerprint {

namespace {

constexpr int32_t kSensorId = 0;
constexpr int32_t kSensorX = 540;
constexpr int32_t kSensorY = 1810;
constexpr int32_t kSensorRadius = 95;
constexpr int32_t kMaxEnrollments = 5;

constexpr int32_t kCmdNit = 10;
constexpr int32_t kParamNitOn = 1;
constexpr int32_t kParamNitOff = 0;

constexpr const char* kDispParamPath = "/sys/class/drm/card0-DSI-1/disp_param";
constexpr const char* kDispParamHbmFodOn = "0x20000";
constexpr const char* kDispParamHbmFodOff = "0xE0000";
constexpr uid_t kSystemUid = 1000;  // OpenUIFod runs as android.uid.system

constexpr const char* kTouchDevPath = "/dev/xiaomi-touch";
constexpr unsigned int kTouchIocSetMode = 0x5400;
constexpr size_t kTouchArgs = 256;  // The driver copies its whole buffer, in and out.
constexpr int32_t kTouchFodEnable = 10;
constexpr int32_t kTouchFodOn = 1;
// Value 100 disables FOD in both FTS521 (requires >= 0) and Goodix GT9886.
constexpr int32_t kTouchFodOff = 100;

constexpr const char* kGoodixModulePath = "/vendor/lib64/hw/fingerprint.goodix_fod.so";
constexpr const char* kFpcModulePath = "/vendor/lib64/hw/fingerprint.fpc_fod.so";

constexpr int kEnumerateAttempts = 3;
constexpr auto kOverlayRemovalTimeout = std::chrono::milliseconds(100);
constexpr auto kLockoutPoll = std::chrono::seconds(1);

int64_t boottimeMs() {
    timespec ts{};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

// ============================================================================
// FodController
// ============================================================================

FodController::FodController()
    : mDeathRecipient(AIBinder_DeathRecipient_new(FodController::onCallbackDied)) {
    mTouchFd = open(kTouchDevPath, O_RDWR | O_CLOEXEC);
    if (mTouchFd < 0) {
        ALOGW("Failed to open %s: %s", kTouchDevPath, strerror(errno));
    }
    // A previous instance may have died with FOD HBM on, and mHbmActive starts false.
    if (!::android::base::WriteStringToFile(kDispParamHbmFodOff, kDispParamPath)) {
        ALOGW("Failed to reset FOD HBM in %s: %s", kDispParamPath, strerror(errno));
    }
    // Same for the FOD mode of the touch controller, which the driver keeps.
    setTouchFod(false);
    mWorker = std::thread(&FodController::workerLoop, this);
}

FodController::~FodController() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        turnOffLocked();
        setHbmLocked(false);
        mStopWorker = true;
        mCv.notify_all();
    }
    if (mWorker.joinable()) {
        mWorker.join();
    }
    if (mTouchFd >= 0) {
        close(mTouchFd);
        mTouchFd = -1;
    }
}

void FodController::setDevice(fingerprint_device_t* dev) {
    std::lock_guard<std::mutex> lock(mLock);
    mDevice = dev;
}

void FodController::onCallbackDied(void* cookie) {
    auto* self = static_cast<FodController*>(cookie);
    if (!self) return;
    ALOGW("OpenUIFod overlay callback died; clearing illumination state");
    std::lock_guard<std::mutex> lock(self->mLock);
    self->mCallback.reset();  // HBM goes off at once: there is no overlay to wait for.
    self->turnOffLocked();
    self->mCv.notify_all();
}

ndk::ScopedAStatus FodController::registerCallback(
        const std::shared_ptr<openui_fod::IFodIlluminationCallback>& cb) {
    const uid_t uid = AIBinder_getCallingUid();
    if (uid != kSystemUid) {
        ALOGW("registerCallback refused for uid %u", static_cast<unsigned>(uid));
        return ndk::ScopedAStatus::fromExceptionCode(EX_SECURITY);
    }
    std::lock_guard<std::mutex> lock(mLock);
    if (mCallback) {
        AIBinder_unlinkToDeath(mCallback->asBinder().get(), mDeathRecipient.get(), this);
    }
    mCallback = cb;
    if (mCallback) {
        AIBinder_linkToDeath(mCallback->asBinder().get(), mDeathRecipient.get(), this);
        ALOGI("Registered OpenUIFod overlay callback");
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus FodController::onIlluminationShown(bool shown) {
    const uid_t uid = AIBinder_getCallingUid();
    if (uid != kSystemUid) {
        ALOGW("onIlluminationShown refused for uid %u", static_cast<unsigned>(uid));
        return ndk::ScopedAStatus::fromExceptionCode(EX_SECURITY);
    }
    std::lock_guard<std::mutex> lock(mLock);
    mOverlayShown = shown;
    mCv.notify_all();
    return ndk::ScopedAStatus::ok();
}

void FodController::setTouchFod(bool enable) {
    std::lock_guard<std::mutex> lock(mLock);
    if (mTouchFd < 0) {
        mTouchFd = open(kTouchDevPath, O_RDWR | O_CLOEXEC);
        if (mTouchFd < 0) return;
    }
    int32_t arg[kTouchArgs] = {kTouchFodEnable, enable ? kTouchFodOn : kTouchFodOff};
    if (ioctl(mTouchFd, kTouchIocSetMode, &arg) != 0) {
        ALOGW("Touch FOD ioctl(%d) failed: %s", arg[1], strerror(errno));
    }
}

void FodController::setHbmLocked(bool enable) {
    if (mHbmActive == enable) return;
    const char* val = enable ? kDispParamHbmFodOn : kDispParamHbmFodOff;
    if (!::android::base::WriteStringToFile(val, kDispParamPath)) {
        ALOGE("Failed to write %s to %s: %s", val, kDispParamPath, strerror(errno));
        return;
    }
    mHbmActive = enable;
}

void FodController::sendOverlayLocked(bool enable) {
    if (!mCallback) return;
    auto cb = mCallback;
    auto status = cb->onIlluminationRequested(enable, kSensorX, kSensorY, kSensorRadius);
    if (!status.isOk()) {
        ALOGW("onIlluminationRequested(%d) failed: %s", enable, status.getDescription().c_str());
    }
}

void FodController::turnOffLocked() {
    mFingerDown = false;
    mOverlayShown = false;
    ++mGeneration;
    if (mNitActive && mDevice) {
        callExtCmd(mDevice, kCmdNit, kParamNitOff);
        mNitActive = false;
    }
    // The display driver leaves HBM with the first frame without the overlay, so that the brightness
    // does not jump. The worker makes sure that it happened.
    mHbmOffPending = mHbmActive && mCallback != nullptr;
    if (!mHbmOffPending) setHbmLocked(false);
    sendOverlayLocked(false);
}

void FodController::onFingerDown() {
    std::lock_guard<std::mutex> lock(mLock);
    if (mFingerDown) return;
    mFingerDown = true;
    mOverlayShown = false;
    ++mGeneration;
    sendOverlayLocked(true);
    mCv.notify_all();
}

void FodController::onFingerUp() {
    std::lock_guard<std::mutex> lock(mLock);
    // A match reports the end of the touch several times. Already turning off, another one would cut
    // the wait of the worker short, and HBM would go off before the overlay.
    if (!mFingerDown && (mHbmOffPending || (!mHbmActive && !mNitActive))) return;
    turnOffLocked();
    mCv.notify_all();
}

void FodController::workerLoop() {
    std::unique_lock<std::mutex> lock(mLock);
    while (!mStopWorker) {
        mCv.wait(lock, [&] { return mStopWorker || mFingerDown || mHbmOffPending; });
        if (mHbmOffPending) {
            const uint64_t offGen = mGeneration;
            mCv.wait_for(lock, kOverlayRemovalTimeout,
                         [&] { return mStopWorker || mGeneration != offGen; });
            // Off is written even if the driver was first, and also before a new press: from here on
            // mHbmActive tells the state of the panel again.
            mHbmOffPending = false;
            setHbmLocked(false);
        }
        if (mStopWorker) break;
        if (!mFingerDown) continue;

        const uint64_t gen = mGeneration;

        // Wait up to 550 ms for OpenUIFod to commit and scan out the dim scrim + white circle
        // (includes panel wake-up settle time when unlocking from screen-off or DOZE_SUSPEND).
        if (mCallback) {
            mCv.wait_for(lock, std::chrono::milliseconds(550), [&] {
                return mStopWorker || mGeneration != gen || mOverlayShown;
            });
        }
        if (mStopWorker || mGeneration != gen || !mFingerDown) continue;

        // Without the dim scrim on screen, FOD HBM would light the whole panel at peak level.
        if (!mOverlayShown) {
            ALOGW("FOD overlay not shown; HBM left off for now");
            mCv.wait(lock, [&] { return mStopWorker || mGeneration != gen || mOverlayShown; });
            continue;
        }

        // Enable panel FOD HBM once the circle + dim scrim are on screen.
        setHbmLocked(true);

        // Give the OLED panel ~20 ms (~1 frame) to reach peak FOD luminance.
        mCv.wait_for(lock, std::chrono::milliseconds(20),
                     [&] { return mStopWorker || mGeneration != gen; });
        if (mStopWorker || mGeneration != gen || !mFingerDown) continue;

        // Tell the Goodix/FPC TA module that optical illumination is ready.
        if (mDevice && !mNitActive) {
            mNitActive = true;
            fingerprint_device_t* dev = mDevice;
            lock.unlock();
            callExtCmd(dev, kCmdNit, kParamNitOn);
            lock.lock();
            // A lift while unlocked may have sent NIT_OFF before this NIT_ON.
            if (mGeneration != gen && !mNitActive && mDevice == dev) {
                callExtCmd(dev, kCmdNit, kParamNitOff);
            }
        }
        if (mStopWorker || mGeneration != gen || !mFingerDown) continue;

        // Safety watchdog: never leave OLED stuck in HBM for more than 4 seconds.
        bool lifted = mCv.wait_for(lock, std::chrono::milliseconds(4000),
                                   [&] { return mStopWorker || mGeneration != gen; });
        if (!lifted && !mStopWorker && mGeneration == gen) {
            ALOGW("FOD illumination watchdog triggered; turning off HBM");
            turnOffLocked();
        }
    }
}

// ============================================================================
// CancellationSignal
// ============================================================================

ndk::ScopedAStatus CancellationSignal::cancel() {
    if (auto s = mSession.lock()) {
        s->cancelOperation();
    }
    return ndk::ScopedAStatus::ok();
}

// ============================================================================
// Session
// ============================================================================

Session::Session(int32_t sensorId, int32_t userId, std::shared_ptr<ISessionCallback> cb,
                 fingerprint_device_t* device, std::shared_ptr<FodController> fod,
                 std::shared_ptr<LockoutTracker> lockout, std::function<void()> onTimedLockout)
    : mSensorId(sensorId),
      mUserId(userId),
      mCb(std::move(cb)),
      mDevice(device),
      mFod(std::move(fod)),
      mLockout(std::move(lockout)),
      mOnTimedLockout(std::move(onTimedLockout)) {
    mStorePath = "/data/vendor_de/" + std::to_string(mUserId) + "/fpdata";
    mLockout->load(mUserId, mStorePath + "/lockout");
    if (selectGroup()) {
        ALOGI("Session created for sensor=%d user=%d path=%s", mSensorId, mUserId,
              mStorePath.c_str());
    }
}

// Without its group selected, the TA would work on no templates or on those of another user.
bool Session::selectGroup() {
    if (mGroupSelected) return true;
    const int rc = mDevice->set_active_group(mDevice, static_cast<uint32_t>(mUserId),
                                             mStorePath.c_str());
    if (rc != 0) {
        ALOGE("set_active_group(%d, %s) failed: %d", mUserId, mStorePath.c_str(), rc);
        return false;
    }
    mGroupSelected = true;
    return true;
}

Session::~Session() {
    // close() already turned FOD off, and a newer session may own it by now.
    if (mClosed) return;
    mFod->onFingerUp();
    mFod->setTouchFod(false);
}

void Session::toLegacyHat(const keymaster::HardwareAuthToken& in, hw_auth_token_t* out) {
    std::memset(out, 0, sizeof(*out));
    out->version = HW_AUTH_TOKEN_VERSION;
    out->challenge = static_cast<uint64_t>(in.challenge);
    out->user_id = static_cast<uint64_t>(in.userId);
    out->authenticator_id = static_cast<uint64_t>(in.authenticatorId);
    out->authenticator_type = htonl(static_cast<uint32_t>(in.authenticatorType));
    out->timestamp = htobe64(static_cast<uint64_t>(in.timestamp.milliSeconds));
    const size_t n = std::min(in.mac.size(), sizeof(out->hmac));
    if (n > 0) {
        std::memcpy(out->hmac, in.mac.data(), n);
    }
}

void Session::fromLegacyHat(const hw_auth_token_t& in, keymaster::HardwareAuthToken* out) {
    out->challenge = static_cast<int64_t>(in.challenge);
    out->userId = static_cast<int64_t>(in.user_id);
    out->authenticatorId = static_cast<int64_t>(in.authenticator_id);
    out->authenticatorType =
            static_cast<keymaster::HardwareAuthenticatorType>(ntohl(in.authenticator_type));
    out->timestamp.milliSeconds = static_cast<int64_t>(be64toh(in.timestamp));
    out->mac.assign(in.hmac, in.hmac + sizeof(in.hmac));
}

Error Session::mapError(fingerprint_error_t err, int32_t* vendorCode) {
    *vendorCode = 0;
    if (err >= FINGERPRINT_ERROR_VENDOR_BASE) {
        *vendorCode = static_cast<int32_t>(err) - FINGERPRINT_ERROR_VENDOR_BASE;
        return Error::VENDOR;
    }
    switch (err) {
        case FINGERPRINT_ERROR_HW_UNAVAILABLE:
            return Error::HW_UNAVAILABLE;
        case FINGERPRINT_ERROR_UNABLE_TO_PROCESS:
            return Error::UNABLE_TO_PROCESS;
        case FINGERPRINT_ERROR_TIMEOUT:
            return Error::TIMEOUT;
        case FINGERPRINT_ERROR_NO_SPACE:
            return Error::NO_SPACE;
        case FINGERPRINT_ERROR_CANCELED:
            return Error::CANCELED;
        case FINGERPRINT_ERROR_UNABLE_TO_REMOVE:
            return Error::UNABLE_TO_REMOVE;
        default:
            return Error::UNKNOWN;
    }
}

AcquiredInfo Session::mapAcquired(fingerprint_acquired_info_t info, int32_t* vendorCode) {
    *vendorCode = 0;
    if (info >= FINGERPRINT_ACQUIRED_VENDOR_BASE) {
        *vendorCode = static_cast<int32_t>(info) - FINGERPRINT_ACQUIRED_VENDOR_BASE;
        return AcquiredInfo::VENDOR;
    }
    switch (info) {
        case FINGERPRINT_ACQUIRED_GOOD:
            return AcquiredInfo::GOOD;
        case FINGERPRINT_ACQUIRED_PARTIAL:
            return AcquiredInfo::PARTIAL;
        case FINGERPRINT_ACQUIRED_INSUFFICIENT:
            return AcquiredInfo::INSUFFICIENT;
        case FINGERPRINT_ACQUIRED_IMAGER_DIRTY:
            return AcquiredInfo::SENSOR_DIRTY;
        case FINGERPRINT_ACQUIRED_TOO_SLOW:
            return AcquiredInfo::TOO_SLOW;
        case FINGERPRINT_ACQUIRED_TOO_FAST:
            return AcquiredInfo::TOO_FAST;
        case FINGERPRINT_ACQUIRED_DETECTED:
            return AcquiredInfo::START;
        default:
            return AcquiredInfo::UNKNOWN;
    }
}

void Session::onLegacyNotify(const fingerprint_msg_t* msg) {
    if (!msg) return;
    std::shared_ptr<ISessionCallback> cb;
    {
        std::lock_guard<std::mutex> lock(mLock);
        if (mClosed) return;
        cb = mCb;
    }
    if (!cb) return;

    switch (msg->type) {
        case FINGERPRINT_ERROR: {
            mFod->onFingerUp();
            mFod->setTouchFod(false);
            {
                std::lock_guard<std::mutex> lock(mLock);
                // The operation has already ended (lockout) and the framework may have started
                // another client, which must not get this one's cancellation.
                if (!mOpActive && msg->data.error == FINGERPRINT_ERROR_CANCELED) break;
                mOpActive = false;
            }
            int32_t vendorCode = 0;
            Error err = mapError(msg->data.error, &vendorCode);
            cb->onError(err, vendorCode);
            break;
        }
        case FINGERPRINT_ACQUIRED: {
            int32_t vendorCode = 0;
            AcquiredInfo info = mapAcquired(msg->data.acquired.acquired_info, &vendorCode);
            if (info == AcquiredInfo::GOOD) {
                mFod->onFingerUp();
                mFod->setTouchFod(false);
            } else if (info == AcquiredInfo::VENDOR && (vendorCode == 21 || vendorCode == 23)) {
                mFod->setTouchFod(true);
            }
            // Internal Xiaomi/Goodix FOD vendor codes (20..23) are consumed by the HAL;
            // forwarding VENDOR (6) to framework causes UdfpsController to treat it as
            // acquisition complete and call tryAodSendFingerUp() mid-capture.
            if (info == AcquiredInfo::VENDOR && vendorCode >= 20 && vendorCode <= 23) {
                break;
            }
            cb->onAcquired(info, vendorCode);
            break;
        }
        case FINGERPRINT_TEMPLATE_ENROLLING: {
            mFod->onFingerUp();
            const int32_t fid = static_cast<int32_t>(msg->data.enroll.finger.fid);
            const int32_t remaining = static_cast<int32_t>(msg->data.enroll.samples_remaining);
            if (remaining == 0) {
                mFod->setTouchFod(false);
                std::lock_guard<std::mutex> lock(mLock);
                mOpActive = false;
            }
            cb->onEnrollmentProgress(fid, remaining);
            break;
        }
        case FINGERPRINT_AUTHENTICATED: {
            {
                // The operation was cancelled while the TA compared the finger.
                std::lock_guard<std::mutex> lock(mLock);
                if (!mOpActive) break;
            }
            mFod->onFingerUp();
            const int32_t fid = static_cast<int32_t>(msg->data.authenticated.finger.fid);
            if (fid != 0) {
                mFod->setTouchFod(false);
                {
                    std::lock_guard<std::mutex> lock(mLock);
                    mOpActive = false;
                }
                keymaster::HardwareAuthToken hat;
                fromLegacyHat(msg->data.authenticated.hat, &hat);
                cb->onAuthenticationSucceeded(fid, hat);
                mLockout->reset(mUserId);
            } else {
                const bool locked = mLockout->addFailure(mUserId) != LockoutTracker::Mode::None;
                cb->onAuthenticationFailed();
                if (locked) {
                    {
                        std::lock_guard<std::mutex> lock(mLock);
                        mOpActive = false;
                    }
                    // Stop before reporting: the lockout ends the operation for the framework.
                    mDevice->cancel(mDevice);
                    mFod->setTouchFod(false);
                    reportLockout();
                }
            }
            break;
        }
        case FINGERPRINT_TEMPLATE_ENUMERATING: {
            std::vector<int32_t> ready;
            bool done = false;
            {
                std::lock_guard<std::mutex> lock(mLock);
                const int32_t fid = static_cast<int32_t>(msg->data.enumerated.finger.fid);
                if (fid != 0) {
                    mEnumIds.push_back(fid);
                }
                if (msg->data.enumerated.remaining_templates == 0) {
                    ready = std::move(mEnumIds);
                    mEnumIds.clear();
                    done = true;
                }
            }
            if (done) {
                cb->onEnrollmentsEnumerated(ready);
            }
            break;
        }
        case FINGERPRINT_TEMPLATE_REMOVED: {
            std::lock_guard<std::mutex> lock(mLock);
            const int32_t fid = static_cast<int32_t>(msg->data.removed.finger.fid);
            if (fid != 0) {
                mRemovedIds.push_back(fid);
            }
            if (msg->data.removed.remaining_templates == 0 ||
                (mRemovingFid != 0 && fid == mRemovingFid)) {
                mRemoveDone = true;
                mOpCv.notify_all();
            }
            break;
        }
        default:
            ALOGW("Unhandled fingerprint_msg_type: %d", msg->type);
            break;
    }
}

bool Session::reportLockout() {
    int64_t leftMs = 0;
    switch (mLockout->getMode(mUserId, &leftMs)) {
        case LockoutTracker::Mode::None:
            return false;
        case LockoutTracker::Mode::Timed:
            ALOGW("Fingerprint locked for %lld ms", static_cast<long long>(leftMs));
            mCb->onLockoutTimed(leftMs);
            mOnTimedLockout();
            return true;
        case LockoutTracker::Mode::Permanent:
            ALOGW("Fingerprint locked until the device credential is used");
            mCb->onLockoutPermanent();
            return true;
    }
    return false;
}

bool Session::pollTimedLockout() {
    {
        std::lock_guard<std::mutex> lock(mLock);
        if (mClosed) return false;
    }
    if (mLockout->takeExpired(mUserId)) {
        ALOGI("Timed fingerprint lockout is over");
        mCb->onLockoutCleared();
    }
    return mLockout->getMode(mUserId) == LockoutTracker::Mode::Timed;
}

void Session::cancelOperation() {
    mFod->onFingerUp();
    mFod->setTouchFod(false);
    bool wasActive = false;
    {
        std::lock_guard<std::mutex> lock(mLock);
        wasActive = mOpActive;
    }
    int rc = mDevice->cancel(mDevice);
    if (rc != 0 && wasActive) {
        std::lock_guard<std::mutex> lock(mLock);
        mOpActive = false;
        if (!mClosed && mCb) {
            mCb->onError(Error::CANCELED, 0);
        }
    }
}

ndk::ScopedAStatus Session::generateChallenge() {
    const int64_t challenge = static_cast<int64_t>(mDevice->pre_enroll(mDevice));
    mCb->onChallengeGenerated(challenge);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::revokeChallenge(int64_t challenge) {
    mDevice->post_enroll(mDevice);
    mCb->onChallengeRevoked(challenge);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::enroll(const keymaster::HardwareAuthToken& hat,
                                   std::shared_ptr<common::ICancellationSignal>* out) {
    hw_auth_token_t legacyHat;
    toLegacyHat(hat, &legacyHat);
    {
        std::lock_guard<std::mutex> lock(mLock);
        mOpActive = true;
    }
    mFod->setTouchFod(true);
    int rc = -EIO;
    if (selectGroup()) {
        rc = mDevice->enroll(mDevice, &legacyHat, static_cast<uint32_t>(mUserId), 60);
    }
    if (rc != 0) {
        ALOGE("enroll() failed: %d", rc);
        mFod->setTouchFod(false);
        {
            std::lock_guard<std::mutex> lock(mLock);
            mOpActive = false;
        }
        mCb->onError(Error::UNABLE_TO_PROCESS, 0);
    }
    *out = ndk::SharedRefBase::make<CancellationSignal>(std::weak_ptr<Session>(ref<Session>()));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::authenticate(int64_t operationId,
                                         std::shared_ptr<common::ICancellationSignal>* out) {
    pollTimedLockout();
    if (reportLockout()) {
        *out = ndk::SharedRefBase::make<CancellationSignal>(std::weak_ptr<Session>(ref<Session>()));
        return ndk::ScopedAStatus::ok();
    }
    {
        std::lock_guard<std::mutex> lock(mLock);
        mOpActive = true;
    }
    mFod->setTouchFod(true);
    int rc = -EIO;
    if (selectGroup()) {
        rc = mDevice->authenticate(mDevice, static_cast<uint64_t>(operationId),
                                   static_cast<uint32_t>(mUserId));
    }
    if (rc != 0) {
        ALOGE("authenticate() failed: %d", rc);
        mFod->setTouchFod(false);
        {
            std::lock_guard<std::mutex> lock(mLock);
            mOpActive = false;
        }
        mCb->onError(Error::UNABLE_TO_PROCESS, 0);
    }
    *out = ndk::SharedRefBase::make<CancellationSignal>(std::weak_ptr<Session>(ref<Session>()));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::detectInteraction(std::shared_ptr<common::ICancellationSignal>* out) {
    mCb->onError(Error::UNABLE_TO_PROCESS, 0);
    *out = ndk::SharedRefBase::make<CancellationSignal>(std::weak_ptr<Session>(ref<Session>()));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::enumerateEnrollments() {
    for (int attempt = 0; attempt < kEnumerateAttempts; ++attempt) {
        if (attempt > 0) usleep(100000);
        {
            std::lock_guard<std::mutex> lock(mLock);
            mEnumIds.clear();
        }
        if (!selectGroup()) continue;
        const int rc = mDevice->enumerate(mDevice);
        if (rc == 0) return ndk::ScopedAStatus::ok();
        ALOGE("enumerate() failed: %d", rc);
    }
    // An empty list would make the framework delete the enrollments it knows. A failed call ends
    // the client (RemoteException) without touching them.
    return ndk::ScopedAStatus::fromExceptionCode(EX_TRANSACTION_FAILED);
}

ndk::ScopedAStatus Session::removeEnrollments(const std::vector<int32_t>& enrollmentIds) {
    std::vector<int32_t> removed;
    for (int32_t fid : enrollmentIds) {
        if (!selectGroup()) break;
        std::unique_lock<std::mutex> lock(mLock);
        mRemovedIds.clear();
        mRemovingFid = fid;
        mRemoveDone = false;
        lock.unlock();

        int rc = mDevice->remove(mDevice, static_cast<uint32_t>(mUserId),
                                 static_cast<uint32_t>(fid));
        if (rc != 0) {
            ALOGE("remove(fid=%d) failed: %d", fid, rc);
            continue;
        }
        lock.lock();
        mOpCv.wait_for(lock, std::chrono::milliseconds(2000), [&] { return mRemoveDone; });
        removed.insert(removed.end(), mRemovedIds.begin(), mRemovedIds.end());
    }
    mCb->onEnrollmentsRemoved(removed);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::getAuthenticatorId() {
    const int64_t id = static_cast<int64_t>(mDevice->get_authenticator_id(mDevice));
    mCb->onAuthenticatorIdRetrieved(id);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::invalidateAuthenticatorId() {
    const int64_t id = static_cast<int64_t>(mDevice->get_authenticator_id(mDevice));
    mCb->onAuthenticatorIdInvalidated(id);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::resetLockout(const keymaster::HardwareAuthToken& hat) {
    // The TA has no command to check the MAC. The age is not checked either: without the MAC it
    // proves nothing, and a TEE clock that differs from ours would leave the user locked out.
    if (hat.mac.empty()) {
        ALOGE("resetLockout() without an auth token");
        mCb->onError(Error::UNABLE_TO_PROCESS, 0);
        return ndk::ScopedAStatus::ok();
    }
    mLockout->reset(mUserId);
    mCb->onLockoutCleared();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::close() {
    mFod->onFingerUp();
    mFod->setTouchFod(false);
    mDevice->cancel(mDevice);
    std::shared_ptr<ISessionCallback> cb;
    {
        std::lock_guard<std::mutex> lock(mLock);
        mClosed = true;
        mOpActive = false;
        cb = mCb;
    }
    if (cb) {
        cb->onSessionClosed();
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerDown(int32_t /*pointerId*/, int32_t /*x*/, int32_t /*y*/,
                                          float /*minor*/, float /*major*/) {
    bool active = false;
    {
        std::lock_guard<std::mutex> lock(mLock);
        active = mOpActive && !mClosed;
    }
    if (active) {
        mFod->onFingerDown();
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerUp(int32_t /*pointerId*/) {
    mFod->onFingerUp();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onUiReady() {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::authenticateWithContext(
        int64_t operationId, const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return authenticate(operationId, out);
}

ndk::ScopedAStatus Session::enrollWithContext(
        const keymaster::HardwareAuthToken& hat, const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return enroll(hat, out);
}

ndk::ScopedAStatus Session::detectInteractionWithContext(
        const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return detectInteraction(out);
}

ndk::ScopedAStatus Session::onPointerDownWithContext(const PointerContext& context) {
    return onPointerDown(context.pointerId, static_cast<int32_t>(context.x),
                         static_cast<int32_t>(context.y), context.minor, context.major);
}

ndk::ScopedAStatus Session::onPointerUpWithContext(const PointerContext& context) {
    return onPointerUp(context.pointerId);
}

ndk::ScopedAStatus Session::onContextChanged(const common::OperationContext& /*context*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerCancelWithContext(const PointerContext& context) {
    return onPointerUp(context.pointerId);
}

ndk::ScopedAStatus Session::setIgnoreDisplayTouches(bool /*shouldIgnore*/) {
    return ndk::ScopedAStatus::ok();
}

// ============================================================================
// Fingerprint
// ============================================================================

Fingerprint* Fingerprint::sInstance = nullptr;

Fingerprint::Fingerprint(std::shared_ptr<FodController> fod)
    : mFod(std::move(fod)), mLockout(std::make_shared<LockoutTracker>(boottimeMs)) {
    sInstance = this;
    mLockoutThread = std::thread(&Fingerprint::lockoutLoop, this);
}

Fingerprint::~Fingerprint() {
    {
        std::lock_guard<std::mutex> lock(mLockoutLock);
        mStopLockout = true;
        mLockoutCv.notify_all();
    }
    mLockoutThread.join();
    if (mDevice) {
        mFod->setDevice(nullptr);
        mDevice->common.close(&mDevice->common);
        mDevice = nullptr;
    }
    if (mLibHandle) {
        dlclose(mLibHandle);
        mLibHandle = nullptr;
    }
    if (sInstance == this) {
        sInstance = nullptr;
    }
}

void Fingerprint::watchLockout() {
    std::lock_guard<std::mutex> lock(mLockoutLock);
    mWatchLockout = true;
    mLockoutCv.notify_all();
}

// Ends the timed lockouts of the current user. It polls because the lockout also runs while the
// device is suspended, and the wait does not.
void Fingerprint::lockoutLoop() {
    std::unique_lock<std::mutex> lock(mLockoutLock);
    while (!mStopLockout) {
        if (!mWatchLockout) {
            mLockoutCv.wait(lock);
            continue;
        }
        if (mLockoutCv.wait_for(lock, kLockoutPoll, [this] { return mStopLockout; })) break;
        mWatchLockout = false;
        lock.unlock();
        std::shared_ptr<Session> session;
        {
            std::lock_guard<std::mutex> sessionLock(mSessionLock);
            session = mActiveSession.lock();
        }
        const bool running = session && session->pollTimedLockout();
        session.reset();
        lock.lock();
        if (running) mWatchLockout = true;
    }
}

void Fingerprint::legacyNotifyTrampoline(const fingerprint_msg_t* msg) {
    Fingerprint* inst = sInstance;
    if (!inst) return;
    std::shared_ptr<Session> session;
    {
        std::lock_guard<std::mutex> lock(inst->mSessionLock);
        session = inst->mActiveSession.lock();
    }
    if (session) {
        session->onLegacyNotify(msg);
    }
}

bool Fingerprint::openLegacyModule(const char* path, const char* tag) {
    void* handle = dlopen(path, RTLD_NOW);
    if (!handle) {
        ALOGW("dlopen(%s) failed: %s", path, dlerror());
        return false;
    }
    auto* hmi = reinterpret_cast<hw_module_t*>(dlsym(handle, HAL_MODULE_INFO_SYM_AS_STR));
    if (!hmi || !hmi->methods || !hmi->methods->open) {
        ALOGW("Invalid HMI in %s", path);
        dlclose(handle);
        return false;
    }
    hw_device_t* raw = nullptr;
    int rc = hmi->methods->open(hmi, FINGERPRINT_HARDWARE_MODULE_ID, &raw);
    if (rc != 0 || !raw) {
        ALOGW("open(%s) failed: rc=%d", path, rc);
        dlclose(handle);
        return false;
    }
    auto* dev = reinterpret_cast<fingerprint_device_t*>(raw);
    if (dev->set_notify(dev, &Fingerprint::legacyNotifyTrampoline) != 0) {
        ALOGE("set_notify(%s) failed", path);
        raw->close(raw);
        dlclose(handle);
        return false;
    }
    mLibHandle = handle;
    mDevice = dev;
    mVendorName = tag;
    mFod->setDevice(dev);
    ALOGI("Opened %s optical fingerprint module (%s)", tag, path);
    return true;
}

bool Fingerprint::init() {
    // Wait up to 10s for qseecomd listeners so TA loading succeeds at cold boot.
    if (!::android::base::WaitForProperty("vendor.sys.listeners.registered", "true",
                                          std::chrono::seconds(10))) {
        ALOGW("qseecomd listeners not registered after 10 s; opening the TA module anyway");
    }

    if (openLegacyModule(kGoodixModulePath, "goodix_fod")) {
        return true;
    }
    if (openLegacyModule(kFpcModulePath, "fpc_fod")) {
        return true;
    }
    ALOGE("Failed to open any optical fingerprint module");
    return false;
}

ndk::ScopedAStatus Fingerprint::getSensorProps(std::vector<SensorProps>* out) {
    common::ComponentInfo comp;
    comp.componentId = "fingerprintSensor";
    comp.hardwareVersion = mVendorName;
    comp.firmwareVersion = "";
    comp.serialNumber = "";
    comp.softwareVersion = "1.0";

    common::CommonProps commonProps;
    commonProps.sensorId = kSensorId;
    commonProps.sensorStrength = common::SensorStrength::STRONG;
    commonProps.maxEnrollmentsPerUser = kMaxEnrollments;
    commonProps.componentInfo = {comp};

    SensorLocation loc;
    loc.display = "";
    loc.sensorLocationX = kSensorX;
    loc.sensorLocationY = kSensorY;
    loc.sensorRadius = kSensorRadius;
    loc.sensorShape = SensorShape::CIRCLE;

    SensorProps props;
    props.commonProps = commonProps;
    props.sensorType = FingerprintSensorType::UNDER_DISPLAY_OPTICAL;
    props.sensorLocations = {loc};
    props.supportsNavigationGestures = false;
    props.supportsDetectInteraction = false;
    props.halHandlesDisplayTouches = false;
    props.halControlsIllumination = true;

    *out = {props};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Fingerprint::createSession(int32_t sensorId, int32_t userId,
                                              const std::shared_ptr<ISessionCallback>& cb,
                                              std::shared_ptr<ISession>* out) {
    if (!mDevice || !cb) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    auto session = ndk::SharedRefBase::make<Session>(sensorId, userId, cb, mDevice, mFod, mLockout,
                                                     [this] { watchLockout(); });
    {
        std::lock_guard<std::mutex> lock(mSessionLock);
        mActiveSession = session;
    }
    // A lockout left by another session or HAL process still has to be ended.
    watchLockout();
    *out = session;
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
