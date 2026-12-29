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

#define LOG_TAG "OpenUIGoodixEngine"

#include "GoodixEngine.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <log/log.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

#include "GftucProtocol.h"

namespace openui::goodix {

namespace {

constexpr const char* kPanelInfoPath = "/sys/class/drm/card0-DSI-1/panel_info";
constexpr const char* kThermalZonePath = "/sys/class/thermal/thermal_zone69/temp";
constexpr uint64_t kSingleSensorMask = 1ULL;
constexpr int kUiReadyTimeoutMs = 600;
constexpr uint32_t kMaxAuthRetries = 3;

// Goodix TA error codes.
constexpr int32_t kGfErrPartial = 1013;
constexpr int32_t kGfErrDirty = 1014;
constexpr int32_t kGfErrDuplicateFinger = 1015;
constexpr int32_t kGfErrDuplicateArea = 1047;
constexpr int32_t kGfErrTooFast = 1096;
constexpr int32_t kGfErrAlgoDirty = 1103;
constexpr int32_t kGfErrCoverBroken = 1106;
constexpr int32_t kGfErrUiDisappear = 1154;

// The finger or its light was gone before the image was complete.
bool isTooFast(int32_t rc) {
    return rc == kGfErrTooFast || rc == kGfErrUiDisappear;
}

bool isDirty(int32_t rc) {
    return rc == kGfErrDirty || rc == kGfErrAlgoDirty || rc == kGfErrCoverBroken;
}

}  // namespace

GoodixEngine::~GoodixEngine() {
    deinit();
}

uint32_t GoodixEngine::detectDisplayVendor() {
    char buf[512] = {};
    const int fd = ::open(kPanelInfoPath, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
        ::close(fd);
        if (n > 0 && std::strstr(buf, "36") != nullptr) {
            ALOGI("Display panel detected: Samsung (vendor=%u)", kDisplayVendorSamsung);
            return kDisplayVendorSamsung;
        }
    }
    ALOGI("Display panel detected: Visionox/default (vendor=%u)", kDisplayVendorVisionox);
    return kDisplayVendorVisionox;
}

int GoodixEngine::readTemperature() {
    char buf[64] = {};
    const int fd = ::open(kThermalZonePath, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 30000;
    const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    return (n > 0) ? std::atoi(buf) : 30000;
}

void GoodixEngine::onNetlinkEvent(uint8_t msg) {
    ALOGV("Netlink event: %u", msg);
    if (msg == 2) {  // GF_NETLINK_IRQ
        GfSensorIrqCmd cmd{};
        cmd.hdr.target = kTargetSensor;
        cmd.hdr.cmd_id = kCmdSensorGetIrqType;
        (void)mTa.sendCommand(&cmd, sizeof(cmd));
    }
}

int GoodixEngine::init() {
    if (mInitialized) return 0;

    int rc = mDevice.open();
    if (rc != 0) return rc;

    (void)mDevice.enablePower();
    (void)mDevice.reset();
    rc = mDevice.enable([this](uint8_t msg) { onNetlinkEvent(msg); });
    if (rc != 0) {
        mDevice.close();
        return rc;
    }

    rc = mTa.start();
    if (rc != 0) {
        mDevice.close();
        return rc;
    }

    // 1. Wakeup sensor (1002, 9)
    {
        const int wakeRc = wakeupSensor();
        if (wakeRc != 0) ALOGW("sensor wakeup returned %d", wakeRc);
    }

    // 2. SensorDetector init (1002, 0) + detect (1002, 1)
    {
        GfCmdHeader cmd{};
        cmd.target = kTargetSensor;
        cmd.cmd_id = kCmdSensorDetectInit;
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) ALOGW("sensor detect init returned %d", rc);
    }
    {
        GfSensorDetectCmd cmd{};
        cmd.hdr.target = kTargetSensor;
        cmd.hdr.cmd_id = kCmdSensorDetect;
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) {
            ALOGE("sensor detect failed: %d", rc);
            mTa.stop();
            mDevice.close();
            return -ENODEV;
        }
    }

    // 3. DelmarSensor init (1002, 2)
    {
        GfDelmarSensorInitCmd cmd{};
        cmd.hdr.target = kTargetSensor;
        cmd.hdr.cmd_id = kCmdSensorInit;
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) {
            ALOGE("DelmarSensor init failed: %d", rc);
            mTa.stop();
            mDevice.close();
            return -EIO;
        }
    }

    // 4. CustomizedSensor laterStageInit (1002, 110)
    {
        GfLaterStageInitCmd cmd{};
        cmd.hdr.target = kTargetSensor;
        cmd.hdr.cmd_id = kCmdSensorLaterStageInit;
        cmd.product_id = kProductIdTucana;
        cmd.display_type = detectDisplayVendor();
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) ALOGW("laterStageInit returned %d", rc);
    }

    // 5. DelmarAlgo init (1001, 0) + fake params (1001, 20)
    {
        GfAlgoInitCmd cmd{};
        cmd.hdr.target = kTargetAlgo;
        cmd.hdr.cmd_id = kCmdAlgoInit;
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) {
            ALOGE("DelmarAlgo init failed: %d", rc);
            mTa.stop();
            mDevice.close();
            return -EIO;
        }
    }
    {
        GfAlgoInitCmd cmd{};
        cmd.hdr.target = kTargetAlgo;
        cmd.hdr.cmd_id = kCmdAlgoInitFakeParams;
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) ALOGW("DelmarAlgo initFakeParams returned %d", rc);
    }

    // 6. InitFinish notification (1000, 13)
    {
        GfCmdHeader cmd{};
        cmd.target = kTargetCore;
        cmd.cmd_id = kCmdInitFinish;
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc != 0) ALOGW("InitFinish returned %d", rc);
    }

    // Put sensor to sleep until enroll/authenticate.
    sleepSensor();

    mStopWorker = false;
    mWorker = std::thread(&GoodixEngine::workerLoop, this);
    mInitialized = true;
    ALOGI("Goodix Delmar clean-room engine initialized");
    return 0;
}

void GoodixEngine::deinit() {
    if (!mInitialized) return;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        mStopWorker = true;
        ++mOpGen;
        mCv.notify_all();
    }
    if (mWorker.joinable()) mWorker.join();
    mTa.stop();
    mDevice.close();
    mInitialized = false;
}

void GoodixEngine::setNotify(fingerprint_notify_t notify) {
    mNotify = notify;
}

void GoodixEngine::notifyMsg(const fingerprint_msg_t& msg) {
    fingerprint_notify_t n = mNotify.load();
    if (n) n(&msg);
}

void GoodixEngine::notifyAcquired(int info) {
    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_ACQUIRED;
    msg.data.acquired.acquired_info = static_cast<fingerprint_acquired_info_t>(info);
    notifyMsg(msg);
}

void GoodixEngine::notifyError(fingerprint_error_t err) {
    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_ERROR;
    msg.data.error = err;
    notifyMsg(msg);
}

int GoodixEngine::setActiveGroup(uint32_t gid, const char* path) {
    if (!mInitialized || !path) return -EINVAL;
    GfSetActiveGroupCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdSetActiveGroup;
    cmd.gid = gid;
    std::strncpy(cmd.path, path, sizeof(cmd.path) - 1);
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc == 0) {
        std::lock_guard<std::mutex> lock(mStateLock);
        mActiveGid = gid;
    } else {
        ALOGE("setActiveGroup(gid=%u, %s) failed: %d", gid, path, rc);
    }
    return rc == 0 ? 0 : -EIO;
}

uint64_t GoodixEngine::preEnroll() {
    if (!mInitialized) return 0;
    GfPreEnrollCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdPreEnroll;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGE("preEnroll failed: %d", rc);
        return 0;
    }
    return cmd.challenge;
}

int GoodixEngine::enroll(const hw_auth_token_t* hat, uint32_t gid, uint32_t /*timeoutSec*/) {
    if (!mInitialized) return -ENODEV;
    GfEnrollCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdEnroll;
    cmd.gid = gid;
    cmd.system_auth_flg = 0;
    if (hat) {
        static_assert(sizeof(*hat) == sizeof(cmd.hat), "hw_auth_token_t size mismatch");
        std::memcpy(cmd.hat, hat, sizeof(cmd.hat));
    }
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGE("enroll(gid=%u) failed: %d", gid, rc);
        return -EIO;
    }
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        mActiveGid = gid;
        mMode = Mode::Enroll;
        ++mOpGen;
        mFingerDownPending = false;
    }
    return 0;
}

int GoodixEngine::postEnroll() {
    if (!mInitialized) return -ENODEV;
    GfCmdHeader cmd{};
    cmd.target = kTargetCore;
    cmd.cmd_id = kCmdPostEnroll;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) ALOGW("postEnroll returned %d", rc);
    return rc == 0 ? 0 : -EIO;
}

uint64_t GoodixEngine::getAuthenticatorId() {
    if (!mInitialized) return 0;
    GfGetAuthIdCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdGetAuthenticatorId;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGE("getAuthenticatorId failed: %d", rc);
        return 0;
    }
    return cmd.auth_id;
}

int GoodixEngine::cancel() {
    if (!mInitialized) return -ENODEV;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        ++mOpGen;
        mMode = Mode::Idle;
        mFingerDownPending = false;
        mUiReady = false;
        mCv.notify_all();
    }
    GfCmdHeader cmd{};
    cmd.target = kTargetCore;
    cmd.cmd_id = kCmdCancel;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) ALOGW("cancel returned %d", rc);
    notifyError(FINGERPRINT_ERROR_CANCELED);
    return 0;
}

int GoodixEngine::enumerate() {
    if (!mInitialized) return -ENODEV;
    GfEnumerateCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdEnumerate;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGE("enumerate failed: %d", rc);
        return -EIO;
    }
    const uint32_t count = cmd.count > 10 ? 10 : cmd.count;
    if (count == 0) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_ENUMERATING;
        msg.data.enumerated.finger.gid = mActiveGid;
        msg.data.enumerated.finger.fid = 0;
        msg.data.enumerated.remaining_templates = 0;
        notifyMsg(msg);
        return 0;
    }
    for (uint32_t i = 0; i < count; ++i) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_ENUMERATING;
        msg.data.enumerated.finger.gid = cmd.gid[i];
        msg.data.enumerated.finger.fid = cmd.fid[i];
        msg.data.enumerated.remaining_templates = count - 1 - i;
        notifyMsg(msg);
    }
    return 0;
}

int GoodixEngine::remove(uint32_t gid, uint32_t fid) {
    if (!mInitialized) return -ENODEV;
    GfRemoveCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdRemove;
    cmd.gid = gid;
    cmd.fid = fid;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGE("remove(gid=%u, fid=%u) failed: %d", gid, fid, rc);
        notifyError(FINGERPRINT_ERROR_UNABLE_TO_REMOVE);
        return -EIO;
    }
    const uint32_t count = cmd.count > 20 ? 20 : cmd.count;
    if (count == 0) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_REMOVED;
        msg.data.removed.finger.gid = gid;
        msg.data.removed.finger.fid = fid;
        msg.data.removed.remaining_templates = 0;
        notifyMsg(msg);
        return 0;
    }
    for (uint32_t i = 0; i < count; ++i) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_REMOVED;
        msg.data.removed.finger.gid = gid;
        msg.data.removed.finger.fid = cmd.removed_fid[i];
        msg.data.removed.remaining_templates = count - 1 - i;
        notifyMsg(msg);
    }
    return 0;
}

int GoodixEngine::authenticate(uint64_t operationId, uint32_t gid) {
    if (!mInitialized) return -ENODEV;
    GfAuthenticateCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdAuthenticate;
    cmd.gid = gid;
    cmd.operation_id = operationId;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGE("authenticate(gid=%u) failed: %d", gid, rc);
        return -EIO;
    }
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        mActiveGid = gid;
        mActiveOpId = operationId;
        mMode = Mode::Authenticate;
        ++mOpGen;
        mFingerDownPending = false;
    }
    return 0;
}

void GoodixEngine::onFingerDown() {
    std::lock_guard<std::mutex> lock(mStateLock);
    mFingerDown = true;
    mUiTriggeredDown = false;
    if (mMode == Mode::Enroll || mMode == Mode::Authenticate) {
        mFingerDownPending = true;
        mCv.notify_all();
    }
}

void GoodixEngine::onFingerUp() {
    std::lock_guard<std::mutex> lock(mStateLock);
    mFingerDown = false;
    mFingerDownPending = false;
    mUiTriggeredDown = false;
    mCv.notify_all();
}

void GoodixEngine::setUiReady(uint8_t uiState) {
    std::lock_guard<std::mutex> lock(mStateLock);
    mUiState = uiState;
    mUiReady = true;
    // Off-center UDFPS touches (e.g. enrollment edge steps) may not emit
    // BTN_INFO from the touch driver even though the overlay illuminated the
    // sensor zone. Treat UI ready as an implicit finger-down when idle.
    if (!mFingerDown && (mMode == Mode::Enroll || mMode == Mode::Authenticate)) {
        mFingerDown = true;
        mFingerDownPending = true;
        mUiTriggeredDown = true;
    }
    mCv.notify_all();
}

void GoodixEngine::clearUiReady() {
    std::lock_guard<std::mutex> lock(mStateLock);
    mUiReady = false;
    if (mUiTriggeredDown) {
        mFingerDown = false;
        mFingerDownPending = false;
        mUiTriggeredDown = false;
    }
    mCv.notify_all();
}

bool GoodixEngine::isStale(uint32_t op) {
    std::lock_guard<std::mutex> lock(mStateLock);
    return mOpGen != op;
}

bool GoodixEngine::waitForUiReady(uint32_t op, int timeoutMs) {
    std::unique_lock<std::mutex> lock(mStateLock);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    return mCv.wait_until(lock, deadline, [this, op] {
        return mUiReady || !mFingerDown || mOpGen != op || mStopWorker;
    }) && mUiReady && mFingerDown && mOpGen == op;
}

int GoodixEngine::updateSensorIds(uint64_t mask) {
    GfUpdateSensorIdsCmd cmd{};
    cmd.hdr.target = kTargetAlgo;
    cmd.hdr.cmd_id = kCmdAlgoUpdateSensorIds;
    cmd.sensor_ids = mask;
    return mTa.sendCommand(&cmd, sizeof(cmd));
}

int GoodixEngine::wakeupSensor() {
    if (mSensorAwake) return 0;
    GfSensorWakeupCmd cmd{};
    cmd.hdr.target = kTargetSensor;
    cmd.hdr.cmd_id = kCmdSensorWakeup;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGW("wakeupSensor failed: %d", rc);
        return rc;
    }
    if ((cmd.flag & 0xffu) != 0) {
        (void)mDevice.reset();
    }
    mSensorAwake = true;
    return 0;
}

void GoodixEngine::sleepSensor() {
    if (!mSensorAwake) return;
    GfCmdHeader cmd{};
    cmd.target = kTargetSensor;
    cmd.cmd_id = kCmdSensorSleep;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (rc != 0) {
        ALOGW("sleepSensor failed: %d", rc);
    }
    mSensorAwake = false;
}

int GoodixEngine::captureAndRead(uint32_t op, int32_t captureOp, uint32_t retry) {
    // Wake the optical sensor while waiting for HBM illumination to stabilize.
    const int wakeRc = wakeupSensor();
    if (wakeRc != 0) {
        return wakeRc;
    }

    if (!waitForUiReady(op, kUiReadyTimeoutMs)) {
        ALOGD("captureAndRead(op=%d, retry=%u): aborted waiting for UI ready", captureOp, retry);
        return -EAGAIN;
    }

    uint8_t uiState = 0;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        uiState = mUiState;
    }

    GfCaptureImageCmd cap{};
    cap.hdr.target = kTargetSensor;
    cap.hdr.cmd_id = kCmdSensorCaptureImage;
    cap.retry = retry;
    cap.op = captureOp;
    cap.sensor_ids = kSingleSensorMask;
    cap.ui_state = uiState;
    int rc = mTa.sendCommand(&cap, sizeof(cap));
    if (rc != 0) {
        ALOGW("captureImage(op=%d, retry=%u) failed: %d", captureOp, retry, rc);
        return rc;
    }

    GfReadImageCmd rd{};
    rd.hdr.target = kTargetSensor;
    rd.hdr.cmd_id = kCmdSensorReadImage;
    rd.sensor_ids = kSingleSensorMask;
    rc = mTa.sendCommand(&rd, sizeof(rd));
    if (rc != 0) {
        ALOGW("readImage(op=%d, retry=%u) failed: %d", captureOp, retry, rc);
        return rc;
    }
    return 0;
}

void GoodixEngine::runEnrollCapture(uint32_t op) {
    (void)updateSensorIds(kSingleSensorMask);
    const int capRc = captureAndRead(op, kOpEnroll, 0);
    sleepSensor();
    if (capRc != 0) {
        if (capRc != -EAGAIN && !isStale(op)) {
            notifyAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
        }
        return;
    }

    GfEnrollImageCmd cmd{};
    cmd.hdr.target = kTargetAlgo;
    cmd.hdr.cmd_id = kCmdAlgoEnrollImage;
    cmd.temperature = readTemperature();
    if (isStale(op)) return;
    const int rc = mTa.sendCommand(&cmd, sizeof(cmd));
    if (isStale(op)) return;
    if (rc != 0) {
        ALOGD("enrollImage returned %d", rc);
        if (rc == kGfErrDuplicateFinger || rc == kGfErrDuplicateArea || isDirty(rc)) {
            notifyAcquired(FINGERPRINT_ACQUIRED_IMAGER_DIRTY);
        } else if (isTooFast(rc)) {
            notifyAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
        } else if (rc == kGfErrPartial) {
            notifyAcquired(FINGERPRINT_ACQUIRED_PARTIAL);
        } else {
            notifyAcquired(FINGERPRINT_ACQUIRED_INSUFFICIENT);
        }
        return;
    }

    notifyAcquired(FINGERPRINT_ACQUIRED_GOOD);

    if (cmd.remaining == 0) {
        GfSaveTemplatesCmd save{};
        save.hdr.target = kTargetCore;
        save.hdr.cmd_id = kCmdSaveTemplates;
        save.gid = cmd.gid;
        save.fid = cmd.fid;
        const int saveRc = mTa.sendCommand(&save, sizeof(save));
        if (saveRc != 0) {
            ALOGE("saveTemplates(gid=%u, fid=%u) failed: %d", cmd.gid, cmd.fid, saveRc);
            notifyError(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
            return;
        }
        GfAlgoInitCmd progParam{};
        progParam.hdr.target = kTargetAlgo;
        progParam.hdr.cmd_id = kCmdAlgoEnrollProgressParam;
        (void)mTa.sendCommand(&progParam, sizeof(progParam));

        std::lock_guard<std::mutex> lock(mStateLock);
        if (mOpGen != op) return;
        mMode = Mode::Idle;
    }

    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_TEMPLATE_ENROLLING;
    msg.data.enroll.finger.gid = cmd.gid;
    msg.data.enroll.finger.fid = cmd.fid;
    msg.data.enroll.samples_remaining = cmd.remaining;
    notifyMsg(msg);
}

void GoodixEngine::runAuthCapture(uint32_t op) {
    uint64_t opId = 0;
    uint32_t activeGid = 0;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        opId = mActiveOpId;
        activeGid = mActiveGid;
    }

    const auto tStart = std::chrono::steady_clock::now();
    uint32_t matchedFid = 0;
    bool matched = false;
    bool rejected = false;
    bool liftedEarly = false;
    int lastAlgoRc = 0;

    for (uint32_t retry = 0; retry < kMaxAuthRetries; ++retry) {
        {
            std::lock_guard<std::mutex> lock(mStateLock);
            if (mOpGen != op) break;
            if (!mFingerDown) {
                liftedEarly = (retry == 0);
                break;
            }
        }

        (void)updateSensorIds(kSingleSensorMask);
        const auto tCapStart = std::chrono::steady_clock::now();
        const int capRc = captureAndRead(op, kOpAuthenticate, retry);
        if (capRc != 0) {
            bool down = false;
            {
                std::lock_guard<std::mutex> lock(mStateLock);
                down = mFingerDown;
            }
            if (!down && retry == 0) {
                liftedEarly = true;
                break;
            }
            continue;
        }
        const auto tAuthStart = std::chrono::steady_clock::now();

        GfAuthImageCmd auth{};
        auth.hdr.target = kTargetAlgo;
        auth.hdr.cmd_id = kCmdAlgoAuthImage;
        auth.retry = retry;
        auth.auth_type = 0;
        auth.sensor_ids = kSingleSensorMask;
        const int rc = mTa.sendCommand(&auth, sizeof(auth));
        lastAlgoRc = rc;
        const auto tAuthEnd = std::chrono::steady_clock::now();
        if (isStale(op)) break;
        if (rc == 0 && auth.fid != 0) {
            matched = true;
            matchedFid = auth.fid;
            const auto capMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       tAuthStart - tCapStart)
                                       .count();
            const auto authMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        tAuthEnd - tAuthStart)
                                        .count();
            const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         tAuthEnd - tStart)
                                         .count();
            ALOGI("auth matched retry=%u cap+rd=%lldms algo=%lldms total=%lldms",
                  retry, static_cast<long long>(capMs), static_cast<long long>(authMs),
                  static_cast<long long>(totalMs));
            notifyAcquired(FINGERPRINT_ACQUIRED_GOOD);

            fingerprint_msg_t msg{};
            msg.type = FINGERPRINT_AUTHENTICATED;
            msg.data.authenticated.finger.gid = auth.gid;
            msg.data.authenticated.finger.fid = auth.fid;
            static_assert(sizeof(msg.data.authenticated.hat) == sizeof(auth.hat));
            std::memcpy(&msg.data.authenticated.hat, auth.hat, sizeof(auth.hat));
            {
                std::lock_guard<std::mutex> lock(mStateLock);
                if (mOpGen != op) break;
                mMode = Mode::Idle;
            }
            notifyMsg(msg);

            GfAfterAuthSuccessCmd after{};
            after.hdr.target = kTargetCore;
            after.hdr.cmd_id = kCmdAfterAuthSuccess;
            after.gid = auth.gid;
            after.operation_id = opId;
            after.fid = auth.fid;
            if (mTa.sendCommand(&after, sizeof(after)) == 0 && after.save_template != 0) {
                GfSaveTemplatesCmd save{};
                save.hdr.target = kTargetCore;
                save.hdr.cmd_id = kCmdSaveTemplates;
                save.gid = auth.gid;
                save.fid = auth.fid;
                (void)mTa.sendCommand(&save, sizeof(save));
            }
            break;
        }
        ALOGD("authImage retry=%u returned %d (fid=%u)", retry, rc, auth.fid);
        // A negative value is a transport error. Every other code counts as a wrong finger, partial
        // and dirty images too: only a first touch that was too short does not.
        if (rc >= 0 && !(retry == 0 && isTooFast(rc))) rejected = true;
        {
            std::lock_guard<std::mutex> lock(mStateLock);
            if (!mFingerDown && retry == 0) {
                liftedEarly = true;
                break;
            }
        }
    }

    sleepSensor();

    // Only a finger that was compared counts for the lockout, even if it was lifted at once.
    if (!matched && !rejected && !isStale(op)) {
        if (liftedEarly || isTooFast(lastAlgoRc)) {
            notifyAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
            return;
        }
        notifyAcquired(FINGERPRINT_ACQUIRED_INSUFFICIENT);
    } else if (!matched && !isStale(op)) {
        if (lastAlgoRc == kGfErrPartial) {
            notifyAcquired(FINGERPRINT_ACQUIRED_PARTIAL);
        } else if (isDirty(lastAlgoRc)) {
            notifyAcquired(FINGERPRINT_ACQUIRED_IMAGER_DIRTY);
        }
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_AUTHENTICATED;
        msg.data.authenticated.finger.gid = activeGid;
        msg.data.authenticated.finger.fid = 0;
        notifyMsg(msg);
    }

    GfAuthStopCmd stop{};
    stop.hdr.target = kTargetAlgo;
    stop.hdr.cmd_id = kCmdAlgoAuthStop;
    stop.fid = matchedFid;
    (void)mTa.sendCommand(&stop, sizeof(stop));
}

void GoodixEngine::workerLoop() {
    // Pin the TA worker to the big Cortex-A76 cores (CPU 6-7 on sm6150) and
    // raise priority so TrustZone image processing runs at peak IPC/frequency.
    if (sysconf(_SC_NPROCESSORS_CONF) >= 8) {
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(6, &cpuset);
        CPU_SET(7, &cpuset);
        (void)sched_setaffinity(0, sizeof(cpuset), &cpuset);
    }
    (void)setpriority(PRIO_PROCESS, 0, -8);

    for (;;) {
        Mode mode = Mode::Idle;
        uint32_t op = 0;
        {
            std::unique_lock<std::mutex> lock(mStateLock);
            mCv.wait(lock, [this] { return mStopWorker || mFingerDownPending; });
            if (mStopWorker) break;
            mFingerDownPending = false;
            mode = mMode;
            op = mOpGen;
        }
        if (mode == Mode::Enroll) {
            runEnrollCapture(op);
            if (mBoostCb) mBoostCb(false);
        } else if (mode == Mode::Authenticate) {
            runAuthCapture(op);
            if (mBoostCb) mBoostCb(false);
        }
    }
}

}  // namespace openui::goodix
