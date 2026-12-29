/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "FpctucTa.h"

#include <hardware/fingerprint.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace openui::fpc {

class FpcEngine {
  public:
    FpcEngine() = default;
    ~FpcEngine();

    FpcEngine(const FpcEngine&) = delete;
    FpcEngine& operator=(const FpcEngine&) = delete;

    int init();
    void deinit();
    void setNotify(fingerprint_notify_t notify);
    void setBoostCallback(std::function<void(bool)> cb) { mBoostCb = std::move(cb); }

    int setActiveGroup(uint32_t gid, const char* storePath);
    uint64_t preEnroll();
    int enroll(const hw_auth_token_t* hat, uint32_t gid, uint32_t timeoutSec);
    int postEnroll();
    uint64_t getAuthenticatorId();
    int cancel();
    int enumerate();
    int remove(uint32_t gid, uint32_t fid);
    int authenticate(uint64_t operationId, uint32_t gid);

    void onFingerDown();
    void onFingerUp();
    void setUiReady(uint8_t uiState);
    void clearUiReady();

  private:
    enum class Mode {
        Idle,
        Enroll,
        Authenticate,
    };

    void workerLoop();
    void runEnrollCapture(uint32_t op);
    void runAuthCapture(uint32_t op);
    bool isStale(uint32_t op);
    bool waitForUiReady(uint32_t op, int timeoutMs);
    int captureImage(uint32_t op, uint32_t captureType, uint32_t* outStatus);
    void refreshAuthenticatorId();

    void notifyMsg(const fingerprint_msg_t& msg);
    void notifyAcquired(int info);
    void notifyError(fingerprint_error_t err);

    FpctucTa mTa;

    std::atomic<fingerprint_notify_t> mNotify{nullptr};
    std::function<void(bool)> mBoostCb;
    std::mutex mStateLock;
    std::condition_variable mCv;
    std::thread mWorker;
    bool mStopWorker = false;
    bool mInitialized = false;

    Mode mMode = Mode::Idle;
    uint32_t mActiveGid = 0;
    uint64_t mActiveOpId = 0;
    uint64_t mAuthId = 0;
    std::string mDbPath;

    bool mFingerDown = false;
    bool mFingerDownPending = false;
    bool mUiReady = false;
    // Changes whenever an operation starts or is cancelled, so that a capture still running for the
    // previous one can tell. A flag would be cleared by the next start.
    uint32_t mOpGen = 0;
};

}  // namespace openui::fpc
