/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "OpenUIFpcEngine"

#include "FpcEngine.h"
#include "FpctucProtocol.h"

#include <cutils/properties.h>
#include <errno.h>
#include <log/log.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <cstring>

namespace openui::fpc {

namespace {

constexpr int kUiReadyTimeoutMs = 1800;
constexpr int kMaxAuthRetries = 3;
constexpr uint32_t kCaptureTypeEnroll = 0;
constexpr uint32_t kCaptureTypeAuth = 1;

}  // namespace

FpcEngine::~FpcEngine() {
    deinit();
}

void FpcEngine::setNotify(fingerprint_notify_t notify) {
    mNotify.store(notify);
}

void FpcEngine::notifyMsg(const fingerprint_msg_t& msg) {
    fingerprint_notify_t cb = mNotify.load();
    if (cb) cb(&msg);
}

void FpcEngine::notifyAcquired(int info) {
    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_ACQUIRED;
    msg.data.acquired.acquired_info = static_cast<fingerprint_acquired_info_t>(info);
    notifyMsg(msg);
}

void FpcEngine::notifyError(fingerprint_error_t err) {
    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_ERROR;
    msg.data.error = err;
    notifyMsg(msg);
}

int FpcEngine::init() {
    if (mInitialized) return 0;

    int rc = mTa.start();
    if (rc != 0) {
        return rc;
    }

    // 1. Sensor init (10, 0) + post-init (10, 5)
    {
        FpcCmdHeader cmd{kTargetSensor, kCmdSensorInit};
        rc = mTa.sendSensorCommand(&cmd, sizeof(cmd));
        if (rc < 0) {
            ALOGE("sensor init (10, 0) failed: %d", rc);
            mTa.stop();
            return -EIO;
        }
        FpcCmdHeader post{kTargetSensor, kCmdSensorPostInit};
        rc = mTa.sendSensorCommand(&post, sizeof(post));
        if (rc < 0) {
            ALOGE("sensor post-init (10, 5) failed: %d", rc);
            mTa.stop();
            return -EIO;
        }
    }

    // 2. Biometrics init (11, 0)
    {
        FpcCmdHeader cmd{kTargetBio, kCmdBioInit};
        rc = mTa.sendCommand(&cmd, sizeof(cmd));
        if (rc < 0) {
            ALOGE("bio init (11, 0) failed: %d", rc);
            mTa.stop();
            return -EIO;
        }
    }

    (void)property_set("persist.vendor.sys.fp.expolevel", "0x80");

    mStopWorker = false;
    mWorker = std::thread(&FpcEngine::workerLoop, this);
    mInitialized = true;
    ALOGI("FPC optical clean-room engine initialized");
    return 0;
}

void FpcEngine::deinit() {
    if (!mInitialized) return;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        mStopWorker = true;
        ++mOpGen;
        mCv.notify_all();
    }
    if (mWorker.joinable()) mWorker.join();
    mTa.stop();
    mInitialized = false;
}

void FpcEngine::refreshAuthenticatorId() {
    FpcGetDbIdCmd cmd{};
    cmd.hdr = {kTargetBio, kCmdGetTemplateDbId};
    if (mTa.sendCommand(&cmd, sizeof(cmd)) >= 0) {
        std::lock_guard<std::mutex> lock(mStateLock);
        mAuthId = cmd.db_id;
    }
}

int FpcEngine::setActiveGroup(uint32_t gid, const char* storePath) {
    if (!mInitialized || !storePath) return -EINVAL;

    std::string dbPath = std::string(storePath) + "/user.db";
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        mActiveGid = gid;
        mDbPath = dbPath;
    }

    FpcBioU32Cmd setGid{};
    setGid.hdr = {kTargetBio, kCmdSetGid};
    setGid.value = gid;
    int rc = mTa.sendCommand(&setGid, sizeof(setGid));
    if (rc < 0) {
        ALOGE("setGid(%u) failed: %d", gid, rc);
        return -EIO;
    }

    rc = mTa.loadTemplateDb(dbPath);
    if (rc < 0) {
        ALOGE("loadTemplateDb(%s) failed: %d", dbPath.c_str(), rc);
        return -EIO;
    }

    FpcCmdHeader loadInst{kTargetBio, kCmdLoadInstanceData};
    rc = mTa.sendCommand(&loadInst, sizeof(loadInst));
    if (rc < 0) {
        ALOGW("loadInstanceData returned %d", rc);
    }

    refreshAuthenticatorId();
    return 0;
}

uint64_t FpcEngine::preEnroll() {
    if (!mInitialized) return 0;
    FpcChallengeCmd cmd{};
    cmd.hdr = {kTargetHwAuth, kCmdGetEnrolChallenge};
    if (mTa.sendCommand(&cmd, sizeof(cmd)) < 0) {
        ALOGE("getEnrolChallenge failed");
        return 0;
    }
    return cmd.challenge;
}

int FpcEngine::enroll(const hw_auth_token_t* hat, uint32_t gid, uint32_t /*timeoutSec*/) {
    if (!mInitialized || !hat) return -EINVAL;

    int rc = mTa.sendBlobCommand(kTargetHwAuth, kCmdAuthorizeEnrol,
                                 hat, sizeof(hw_auth_token_t), nullptr, 0);
    if (rc < 0) {
        ALOGE("authorizeEnrol failed: %d", rc);
        return -EPERM;
    }

    FpcCmdHeader begin{kTargetBio, kCmdBeginEnrol};
    rc = mTa.sendCommand(&begin, sizeof(begin));
    if (rc < 0) {
        ALOGE("beginEnrol failed: %d", rc);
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

int FpcEngine::postEnroll() {
    if (!mInitialized) return -ENODEV;
    // Generate a fresh challenge to invalidate the previous one.
    (void)preEnroll();
    return 0;
}

uint64_t FpcEngine::getAuthenticatorId() {
    if (!mInitialized) return 0;
    refreshAuthenticatorId();
    std::lock_guard<std::mutex> lock(mStateLock);
    return mAuthId;
}

int FpcEngine::cancel() {
    if (!mInitialized) return -ENODEV;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        ++mOpGen;
        mMode = Mode::Idle;
        mFingerDownPending = false;
        mCv.notify_all();
    }
    notifyError(FINGERPRINT_ERROR_CANCELED);
    return 0;
}

int FpcEngine::enumerate() {
    if (!mInitialized) return -ENODEV;

    uint32_t gid = 0;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        gid = mActiveGid;
    }

    FpcGetFingerIdsCmd cmd{};
    cmd.hdr = {kTargetBio, kCmdGetFingerIds};
    cmd.count = kMaxTemplates;
    if (mTa.sendCommand(&cmd, sizeof(cmd)) < 0) {
        ALOGE("getFingerIds failed");
        return -EIO;
    }

    const uint32_t count = cmd.count > kMaxTemplates ? kMaxTemplates : cmd.count;
    if (count == 0) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_ENUMERATING;
        msg.data.enumerated.finger.gid = gid;
        msg.data.enumerated.finger.fid = 0;
        msg.data.enumerated.remaining_templates = 0;
        notifyMsg(msg);
        return 0;
    }

    for (uint32_t i = 0; i < count; ++i) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_ENUMERATING;
        msg.data.enumerated.finger.gid = gid;
        msg.data.enumerated.finger.fid = cmd.fids[i];
        msg.data.enumerated.remaining_templates = count - 1 - i;
        notifyMsg(msg);
    }
    return 0;
}

int FpcEngine::remove(uint32_t gid, uint32_t fid) {
    if (!mInitialized) return -ENODEV;

    uint32_t activeGid = 0;
    std::string dbPath;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        activeGid = mActiveGid;
        dbPath = mDbPath;
    }

    if (gid != activeGid) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_TEMPLATE_REMOVED;
        msg.data.removed.finger.gid = gid;
        msg.data.removed.finger.fid = fid;
        msg.data.removed.remaining_templates = 0;
        notifyMsg(msg);
        return 0;
    }

    // fid == 0 deletes all templates in the active group.
    if (fid == 0) {
        FpcGetFingerIdsCmd list{};
        list.hdr = {kTargetBio, kCmdGetFingerIds};
        list.count = kMaxTemplates;
        if (mTa.sendCommand(&list, sizeof(list)) < 0) {
            notifyError(FINGERPRINT_ERROR_UNABLE_TO_REMOVE);
            return -EIO;
        }
        const uint32_t count = list.count > kMaxTemplates ? kMaxTemplates : list.count;
        for (uint32_t i = 0; i < count; ++i) {
            FpcBioU32Cmd del{};
            del.hdr = {kTargetBio, kCmdDeleteTemplate};
            del.value = list.fids[i];
            (void)mTa.sendCommand(&del, sizeof(del));

            fingerprint_msg_t msg{};
            msg.type = FINGERPRINT_TEMPLATE_REMOVED;
            msg.data.removed.finger.gid = gid;
            msg.data.removed.finger.fid = list.fids[i];
            msg.data.removed.remaining_templates = count - 1 - i;
            notifyMsg(msg);
        }
        if (count == 0) {
            fingerprint_msg_t msg{};
            msg.type = FINGERPRINT_TEMPLATE_REMOVED;
            msg.data.removed.finger.gid = gid;
            msg.data.removed.finger.fid = 0;
            msg.data.removed.remaining_templates = 0;
            notifyMsg(msg);
        }
        if (!dbPath.empty()) (void)mTa.storeTemplateDb(dbPath);
        refreshAuthenticatorId();
        return 0;
    }

    FpcBioU32Cmd del{};
    del.hdr = {kTargetBio, kCmdDeleteTemplate};
    del.value = fid;
    if (mTa.sendCommand(&del, sizeof(del)) < 0) {
        ALOGE("deleteTemplate(fid=%u) failed", fid);
        notifyError(FINGERPRINT_ERROR_UNABLE_TO_REMOVE);
        return -EIO;
    }

    if (!dbPath.empty() && mTa.storeTemplateDb(dbPath) < 0) {
        ALOGE("storeTemplateDb failed after remove; reloading DB");
        (void)mTa.loadTemplateDb(dbPath);
        notifyError(FINGERPRINT_ERROR_UNABLE_TO_REMOVE);
        return -EIO;
    }

    refreshAuthenticatorId();

    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_TEMPLATE_REMOVED;
    msg.data.removed.finger.gid = gid;
    msg.data.removed.finger.fid = fid;
    msg.data.removed.remaining_templates = 0;
    notifyMsg(msg);
    return 0;
}

int FpcEngine::authenticate(uint64_t operationId, uint32_t gid) {
    if (!mInitialized) return -ENODEV;

    FpcChallengeCmd chal{};
    chal.hdr = {kTargetHwAuth, kCmdSetAuthChallenge};
    chal.challenge = operationId;
    if (mTa.sendCommand(&chal, sizeof(chal)) < 0) {
        ALOGE("setAuthChallenge failed");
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

void FpcEngine::onFingerDown() {
    std::lock_guard<std::mutex> lock(mStateLock);
    mFingerDown = true;
    if (mMode == Mode::Enroll || mMode == Mode::Authenticate) {
        mFingerDownPending = true;
        mCv.notify_all();
    }
}

void FpcEngine::onFingerUp() {
    std::lock_guard<std::mutex> lock(mStateLock);
    mFingerDown = false;
    mFingerDownPending = false;
    mCv.notify_all();
}

void FpcEngine::setUiReady(uint8_t /*uiState*/) {
    std::lock_guard<std::mutex> lock(mStateLock);
    mUiReady = true;
    if (!mFingerDown && (mMode == Mode::Enroll || mMode == Mode::Authenticate)) {
        mFingerDown = true;
        mFingerDownPending = true;
    }
    mCv.notify_all();
}

void FpcEngine::clearUiReady() {
    std::lock_guard<std::mutex> lock(mStateLock);
    mUiReady = false;
    mFingerDown = false;
    mFingerDownPending = false;
    mCv.notify_all();
}

bool FpcEngine::isStale(uint32_t op) {
    std::lock_guard<std::mutex> lock(mStateLock);
    return mOpGen != op;
}

bool FpcEngine::waitForUiReady(uint32_t op, int timeoutMs) {
    std::unique_lock<std::mutex> lock(mStateLock);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    return mCv.wait_until(lock, deadline, [this, op] {
        return mUiReady || !mFingerDown || mOpGen != op || mStopWorker;
    }) && mUiReady && mFingerDown && mOpGen == op;
}

int FpcEngine::captureImage(uint32_t op, uint32_t captureType, uint32_t* outStatus) {
    FpcCmdHeader pwrOn{kTargetSensor, kCmdSensorCapturePowerOn};
    const int pwrRc = mTa.sendSensorCommand(&pwrOn, sizeof(pwrOn));
    if (pwrRc < 0) {
        ALOGW("capturePowerOn failed: %d", pwrRc);
        return pwrRc;
    }

    if (!waitForUiReady(op, kUiReadyTimeoutMs)) {
        return -EAGAIN;
    }

    FpcSensorCaptureCmd cap{};
    cap.hdr = {kTargetSensor, kCmdSensorCaptureImage};
    cap.flags = 0;
    cap.capture_type = captureType;
    const int rc = mTa.sendSensorCommand(&cap, sizeof(cap));
    if (outStatus) *outStatus = cap.capture_status;
    return rc;
}

void FpcEngine::runEnrollCapture(uint32_t op) {
    uint32_t activeGid = 0;
    std::string dbPath;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        activeGid = mActiveGid;
        dbPath = mDbPath;
    }

    uint32_t capStatus = 0;
    const int capRc = captureImage(op, kCaptureTypeEnroll, &capStatus);
    if (capRc < 0) {
        if (capRc != -EAGAIN && !isStale(op)) {
            notifyAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
        }
        return;
    }

    if (isStale(op)) return;
    if (capStatus != kCaptureStatusOk) {
        if (capStatus == kCaptureStatusFingerLost) {
            notifyAcquired(FINGERPRINT_ACQUIRED_TOO_FAST);
        } else if (capStatus == kCaptureStatusLowCoverage) {
            notifyAcquired(FINGERPRINT_ACQUIRED_PARTIAL);
        } else {
            notifyAcquired(FINGERPRINT_ACQUIRED_INSUFFICIENT);
        }
        return;
    }

    FpcBioU32Cmd enrol{};
    enrol.hdr = {kTargetBio, kCmdEnrol};
    const int rc = mTa.sendCommand(&enrol, sizeof(enrol));
    if (isStale(op)) return;
    if (rc < 0) {
        notifyAcquired(FINGERPRINT_ACQUIRED_INSUFFICIENT);
        return;
    }

    notifyAcquired(FINGERPRINT_ACQUIRED_GOOD);

    uint32_t remaining = enrol.value;
    uint32_t fid = 0;
    if (remaining == 0) {
        FpcBioU32Cmd endCmd{};
        endCmd.hdr = {kTargetBio, kCmdEndEnrol};
        if (mTa.sendCommand(&endCmd, sizeof(endCmd)) < 0) {
            ALOGE("endEnrol failed");
            notifyError(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
            return;
        }
        fid = endCmd.value;
        if (!dbPath.empty() && mTa.storeTemplateDb(dbPath) < 0) {
            ALOGE("storeTemplateDb failed after enroll");
            notifyError(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
            return;
        }
        refreshAuthenticatorId();
        std::lock_guard<std::mutex> lock(mStateLock);
        if (mOpGen != op) return;
        mMode = Mode::Idle;
    }

    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_TEMPLATE_ENROLLING;
    msg.data.enroll.finger.gid = activeGid;
    msg.data.enroll.finger.fid = fid;
    msg.data.enroll.samples_remaining = remaining;
    notifyMsg(msg);
}

void FpcEngine::runAuthCapture(uint32_t op) {
    uint32_t activeGid = 0;
    std::string dbPath;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        activeGid = mActiveGid;
        dbPath = mDbPath;
    }

    bool matched = false;
    bool rejected = false;
    int poorInfo = FINGERPRINT_ACQUIRED_TOO_FAST;
    for (int retry = 0; retry < kMaxAuthRetries; ++retry) {
        {
            std::lock_guard<std::mutex> lock(mStateLock);
            if (mOpGen != op) break;
            if (!mFingerDown) break;
        }

        uint32_t capStatus = 0;
        const int capRc = captureImage(op, kCaptureTypeAuth, &capStatus);
        if (capRc < 0 || capStatus != kCaptureStatusOk) {
            if (capRc >= 0 && capStatus == kCaptureStatusFingerLost) {
                poorInfo = FINGERPRINT_ACQUIRED_TOO_FAST;
            } else if (capRc >= 0 && capStatus == kCaptureStatusLowCoverage) {
                poorInfo = FINGERPRINT_ACQUIRED_PARTIAL;
            } else {
                poorInfo = FINGERPRINT_ACQUIRED_INSUFFICIENT;
            }
            continue;
        }

        FpcIdentifyCmd id{};
        id.hdr = {kTargetBio, kCmdIdentify};
        const int rc = mTa.sendCommand(&id, sizeof(id));
        if (isStale(op)) break;
        if (rc >= 0 && id.fid != 0) {
            matched = true;
            notifyAcquired(FINGERPRINT_ACQUIRED_GOOD);

            fingerprint_msg_t msg{};
            msg.type = FINGERPRINT_AUTHENTICATED;
            msg.data.authenticated.finger.gid = activeGid;
            msg.data.authenticated.finger.fid = id.fid;

            const int hatRc = mTa.sendBlobCommand(kTargetHwAuth, kCmdGetAuthResult,
                                                  nullptr, 0,
                                                  &msg.data.authenticated.hat,
                                                  sizeof(msg.data.authenticated.hat));

            {
                std::lock_guard<std::mutex> lock(mStateLock);
                if (mOpGen != op) break;
                mMode = Mode::Idle;
            }
            if (hatRc < 0) {
                ALOGE("getAuthResult failed: %d", hatRc);
                notifyError(FINGERPRINT_ERROR_UNABLE_TO_PROCESS);
                break;
            }
            notifyMsg(msg);

            FpcBioU32Cmd upd{};
            upd.hdr = {kTargetBio, kCmdUpdateTemplate};
            if (mTa.sendCommand(&upd, sizeof(upd)) >= 0 && upd.value != 0 && !dbPath.empty()) {
                (void)mTa.storeTemplateDb(dbPath);
            }
            break;
        }
        if (rc >= 0) {
            rejected = true;
        } else {
            poorInfo = FINGERPRINT_ACQUIRED_INSUFFICIENT;
        }
    }

    // Only a finger that was compared counts for the lockout.
    if (!matched && !rejected && !isStale(op)) {
        notifyAcquired(poorInfo);
    } else if (!matched && !isStale(op)) {
        fingerprint_msg_t msg{};
        msg.type = FINGERPRINT_AUTHENTICATED;
        msg.data.authenticated.finger.gid = activeGid;
        msg.data.authenticated.finger.fid = 0;
        notifyMsg(msg);
    }
}

void FpcEngine::workerLoop() {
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

}  // namespace openui::fpc
